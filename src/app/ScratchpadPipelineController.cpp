// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ScratchpadPipelineController.h"

#include "ApplicationController.h"
#include "StreamingJsonFormatter.h"

#include "qlogg/core/ScratchpadDecoders.h"
#include "qlogg/core/StagingDir.h"
#include "qlogg/core/Types.h"

#include <QByteArray>
#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QMetaObject>
#include <QSaveFile>
#include <QVariantMap>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <optional>
#include <string>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace qlogg::app {

namespace {

using qlogg::core::DecoderStepKind;

struct DecoderInfo {
    std::string_view id;
    std::string_view label;
    DecoderStepKind kind = DecoderStepKind::JsonFormat;
};

constexpr std::array<DecoderInfo, 9> kDecoders{{
    {"json", "JSON", DecoderStepKind::JsonFormat},
    {"xml", "XML", DecoderStepKind::XmlFormat},
    {"base64", "Base64", DecoderStepKind::Base64Decode},
    {"url", "URL", DecoderStepKind::UrlDecode},
    {"hex", "Hex/UTF-8", DecoderStepKind::HexToUtf8},
    {"jwt", "JWT", DecoderStepKind::JwtSplit},
    {"html", "HTML Entities", DecoderStepKind::HtmlEntityDecode},
    {"timestamp", "Unix Timestamp", DecoderStepKind::UnixTimestampFormat},
    {"gzip", "Gzip/Zlib", DecoderStepKind::GzipZlibInflate},
}};

constexpr int kMaxXmlDepth = 512;
constexpr qsizetype kMaxXmlAttributes = 256;
constexpr int kXmlEntityExpansionLimit = 2;
constexpr std::uint32_t kXmlStopCheckTokenMask = 0xFFU;
constexpr std::size_t kHexBytesPerRow = 16;

[[nodiscard]] const DecoderInfo* findDecoder(std::string_view decoderId) noexcept {
    for (const DecoderInfo& info : kDecoders) {
        if (decoderId == info.id) {
            return &info;
        }
    }
    return nullptr;
}

[[nodiscard]] const DecoderInfo* findDecoder(const QString& decoderId) noexcept {
    for (const DecoderInfo& info : kDecoders) {
        const QLatin1StringView idView(info.id.data(), static_cast<qsizetype>(info.id.size()));
        if (decoderId == idView) {
            return &info;
        }
    }
    return nullptr;
}

[[nodiscard]] std::string_view decoderLabelView(std::string_view decoderId) noexcept {
    const DecoderInfo* info = findDecoder(decoderId);
    return info != nullptr ? info->label : decoderId;
}

[[nodiscard]] const DecoderInfo* findDecoder(DecoderStepKind kind) noexcept {
    for (const DecoderInfo& info : kDecoders) {
        if (info.kind == kind) {
            return &info;
        }
    }
    return nullptr;
}

[[nodiscard]] QString toQString(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

[[nodiscard]] std::string xmlPosition(const QXmlStreamReader& reader) {
    return " (line " + std::to_string(reader.lineNumber()) + ", column " +
           std::to_string(reader.columnNumber()) + ")";
}

// Trims trailing CR/LF/space/tab from [begin, end) and returns the new end.
[[nodiscard]] std::size_t trimSectionEnd(const std::string& text, std::size_t begin,
                                         std::size_t end) noexcept {
    while (end > begin) {
        const char c = text[end - 1];
        if (c != '\n' && c != '\r' && c != ' ' && c != '\t') {
            break;
        }
        --end;
    }
    return end;
}

// Pretty-prints the HEADER / PAYLOAD JSON sections of qlogg_core JwtSplit output in place.
// Sections that do not parse as JSON are left untouched.
void prettyPrintJwtSections(std::string& text, const std::stop_token& stopToken) {
    constexpr std::string_view kHeaderMarker = "HEADER:\n";
    constexpr std::string_view kPayloadMarker = "PAYLOAD:\n";
    constexpr std::string_view kSignatureMarker = "SIGNATURE (UNVERIFIED):\n";

    const auto findMarker = [&text](std::string_view marker, std::size_t from) -> std::size_t {
        std::size_t pos = text.find(marker, from);
        while (pos != std::string::npos && pos != 0 && text[pos - 1] != '\n') {
            pos = text.find(marker, pos + 1);
        }
        return pos;
    };

    const std::size_t headerPos = findMarker(kHeaderMarker, 0);
    if (headerPos == std::string::npos) {
        return;
    }
    const std::size_t headerBegin = headerPos + kHeaderMarker.size();
    const std::size_t payloadPos = findMarker(kPayloadMarker, headerBegin);
    if (payloadPos == std::string::npos) {
        return;
    }
    const std::size_t payloadBegin = payloadPos + kPayloadMarker.size();
    std::size_t payloadEnd = findMarker(kSignatureMarker, payloadBegin);
    if (payloadEnd == std::string::npos) {
        payloadEnd = text.size();
    }

    struct Section {
        std::size_t begin;
        std::size_t end;
    };
    // Back to front so earlier offsets stay valid.
    const std::array<Section, 2> sections{{
        {payloadBegin, trimSectionEnd(text, payloadBegin, payloadEnd)},
        {headerBegin, trimSectionEnd(text, headerBegin, payloadPos)},
    }};
    for (const Section& section : sections) {
        if (stopToken.stop_requested()) {
            return;
        }
        if (section.end <= section.begin) {
            continue;
        }
        std::string formatted;
        std::string error;
        const std::string_view body =
            std::string_view(text).substr(section.begin, section.end - section.begin);
        if (StreamingJsonFormatter::format(body, formatted, error, stopToken)) {
            text.replace(section.begin, section.end - section.begin, formatted);
        }
    }
}

[[nodiscard]] bool writeAllToFd(int fd, const char* data, std::size_t length) noexcept {
    while (length > 0) {
        const ssize_t written = ::write(fd, data, length);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (written == 0) {
            return false;
        }
        const auto count = static_cast<std::size_t>(written);
        data += count;
        length -= count;
    }
    return true;
}

[[nodiscard]] QClipboard* applicationClipboard() {
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) == nullptr) {
        return nullptr;
    }
    return QGuiApplication::clipboard();
}

void appendHexRow(std::string& out, const std::string& data, std::size_t offset) {
    static constexpr std::array<char, 16> kHexDigits{'0', '1', '2', '3', '4', '5', '6', '7',
                                                     '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    for (int shift = 28; shift >= 0; shift -= 4) {
        out.push_back(kHexDigits[(offset >> static_cast<unsigned>(shift)) & 0xFU]);
    }
    out.append("  ");
    const std::size_t rowEnd = std::min(offset + kHexBytesPerRow, data.size());
    for (std::size_t i = 0; i < kHexBytesPerRow; ++i) {
        if (i > 0) {
            out.push_back(' ');
        }
        if (offset + i < rowEnd) {
            const auto byte = static_cast<unsigned char>(data[offset + i]);
            out.push_back(kHexDigits[static_cast<std::size_t>(byte >> 4U)]);
            out.push_back(kHexDigits[static_cast<std::size_t>(byte & 0xFU)]);
        } else {
            out.append("  ");
        }
    }
    out.append("  |");
    for (std::size_t i = offset; i < rowEnd; ++i) {
        const auto byte = static_cast<unsigned char>(data[i]);
        out.push_back(byte >= 0x20U && byte < 0x7FU ? static_cast<char>(byte) : '.');
    }
    out.append("|\n");
}

[[nodiscard]] bool applyStageUtf8(std::string_view decoderId, std::string_view input,
                                  std::string& output, std::string& error,
                                  std::stop_token stopToken) {
    output.clear();
    error.clear();
    const DecoderInfo* info = findDecoder(decoderId);
    if (info == nullptr) {
        error = "Unknown decoder";
        return false;
    }

    bool ok = false;
    switch (info->kind) {
    case DecoderStepKind::JsonFormat:
        ok = StreamingJsonFormatter::format(input, output, error, stopToken);
        break;
    case DecoderStepKind::XmlFormat:
        ok = ScratchpadPipelineController::formatXml(input, output, error, stopToken);
        break;
    case DecoderStepKind::Base64Decode:
    case DecoderStepKind::UrlDecode:
    case DecoderStepKind::HexToUtf8:
    case DecoderStepKind::JwtSplit:
    case DecoderStepKind::HtmlEntityDecode:
    case DecoderStepKind::UnixTimestampFormat:
    case DecoderStepKind::GzipZlibInflate: {
        auto transformed = qlogg::core::applyTransform(info->kind, input, stopToken);
        if (!qlogg::core::isOk(transformed)) {
            error = qlogg::core::getError(transformed).message;
            if (error.empty()) {
                error = "Decoding failed";
            }
            break;
        }
        output = std::move(std::get<std::string>(transformed));
        if (info->kind == DecoderStepKind::JwtSplit) {
            prettyPrintJwtSections(output, stopToken);
            if (stopToken.stop_requested()) {
                error = "Cancelled";
                break;
            }
        }
        ok = true;
        break;
    }
    }

    if (ok && output.size() > ScratchpadPipelineController::kMaxStageBytes) {
        ok = false;
        error = "Output exceeds 16 MiB limit";
    }
    if (!ok) {
        output.clear();
    }
    return ok;
}

[[nodiscard]] ScratchpadRunResult runPipelineUtf8(const std::string& rawInput,
                                                  const std::vector<std::string>& stages,
                                                  std::stop_token stopToken) {
    ScratchpadRunResult result;
    if (stages.size() > static_cast<std::size_t>(ScratchpadPipelineController::kMaxStages)) {
        result.output = rawInput;
        result.errorStageIndex = ScratchpadPipelineController::kMaxStages;
        result.errorMessage = "Pipeline exceeds ";
        result.errorMessage += std::to_string(ScratchpadPipelineController::kMaxStages);
        result.errorMessage += " stages";
        return result;
    }

    // Only the raw input and the latest valid stage buffer are retained.
    std::string current;
    bool haveStageOutput = false;
    for (std::size_t i = 0; i < stages.size(); ++i) {
        if (stopToken.stop_requested()) {
            result.cancelled = true;
            break;
        }
        const std::string_view input =
            haveStageOutput ? std::string_view(current) : std::string_view(rawInput);
        std::string next;
        std::string error;
        const std::string& stageId = stages[i];
        if (!applyStageUtf8(stageId, input, next, error, stopToken)) {
            if (stopToken.stop_requested()) {
                result.cancelled = true;
                break;
            }
            const int stageIndex = static_cast<int>(i);
            result.errorStageIndex = stageIndex;
            result.errorMessage = "Stage ";
            result.errorMessage += std::to_string(stageIndex + 1);
            result.errorMessage += " (";
            result.errorMessage += decoderLabelView(stageId);
            result.errorMessage += "): ";
            result.errorMessage += error;
            break;
        }
        current = std::move(next);
        haveStageOutput = true;
        result.completedStages = static_cast<int>(i) + 1;
    }

    result.output = haveStageOutput ? std::move(current) : rawInput;
    return result;
}

template <typename Signal>
void updateFlag(bool& field, bool value, ScratchpadPipelineController* self, Signal signal) {
    if (field != value) {
        field = value;
        (self->*signal)();
    }
}

} // namespace

ScratchpadPipelineController* ScratchpadPipelineController::s_instance = nullptr;

ScratchpadPipelineController::ScratchpadPipelineController(QObject* parent) : QObject(parent) {}

ScratchpadPipelineController::~ScratchpadPipelineController() {
    stopWorker();
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void ScratchpadPipelineController::setInstance(ScratchpadPipelineController* instance) {
    s_instance = instance;
}

ScratchpadPipelineController*
ScratchpadPipelineController::create(QQmlEngine* qmlEngine,
                                     // cppcheck-suppress constParameterPointer
                                     QJSEngine* jsEngine) {
    if (s_instance != nullptr) {
        if (jsEngine != nullptr) {
            QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
        }
        return s_instance;
    }
    return new ScratchpadPipelineController(qmlEngine);
}

void ScratchpadPipelineController::setRawInput(const QString& text) {
    if (text == m_rawInput) {
        return;
    }
    m_rawInput = text;
    emit rawInputChanged();
    detectFormat();
    scheduleRun();
}

QVariantList ScratchpadPipelineController::availableDecoders() {
    QVariantList list;
    list.reserve(static_cast<qsizetype>(kDecoders.size()));
    for (const DecoderInfo& info : kDecoders) {
        QVariantMap entry;
        entry.insert(QStringLiteral("id"), toQString(info.id));
        entry.insert(QStringLiteral("label"), toQString(info.label));
        list.append(entry);
    }
    return list;
}

QString ScratchpadPipelineController::detectedFormatLabel() const {
    if (m_detectedFormatId.isEmpty()) {
        return {};
    }
    return decoderLabel(m_detectedFormatId);
}

bool ScratchpadPipelineController::addStage(const QString& decoderId) {
    if (!isKnownDecoder(decoderId) || m_stages.size() >= kMaxStages) {
        return false;
    }
    m_stages.append(decoderId);
    emit stagesChanged();
    detectFormat();
    scheduleRun();
    return true;
}

void ScratchpadPipelineController::removeStage(int index) {
    if (index < 0 || index >= m_stages.size()) {
        return;
    }
    m_stages.removeAt(index);
    emit stagesChanged();
    detectFormat();
    scheduleRun();
}

void ScratchpadPipelineController::moveStage(int from, int to) {
    const qsizetype count = m_stages.size();
    if (from < 0 || to < 0 || from >= count || to >= count || from == to) {
        return;
    }
    m_stages.move(from, to);
    emit stagesChanged();
    detectFormat();
    scheduleRun();
}

void ScratchpadPipelineController::clearStages() {
    if (m_stages.isEmpty()) {
        return;
    }
    m_stages.clear();
    emit stagesChanged();
    detectFormat();
    scheduleRun();
}

void ScratchpadPipelineController::applyDetectedFormat() {
    if (!m_detectedFormatId.isEmpty()) {
        addStage(m_detectedFormatId);
    }
}

void ScratchpadPipelineController::run() {
    stopWorker();
    const quint64 generation = ++m_generation;
    if (m_stages.isEmpty()) {
        ScratchpadRunResult result;
        result.output = m_rawInput.toStdString();
        applyResult(std::move(result), generation);
        return;
    }

    // Deep-copy stage ids into pure C++ std::vector<std::string> so no Qt COW container is ever
    // shared between the GUI thread and the worker thread.
    std::vector<std::string> stageIds;
    stageIds.reserve(static_cast<std::size_t>(m_stages.size()));
    for (const QString& stage : m_stages) {
        stageIds.push_back(stage.toStdString());
    }

    updateFlag(m_running, true, this, &ScratchpadPipelineController::runningChanged);
    m_worker = std::jthread([this, raw = m_rawInput.toStdString(), stages = std::move(stageIds),
                             generation](std::stop_token stopToken) {
        ScratchpadRunResult result = runPipelineUtf8(raw, stages, stopToken);
        QMetaObject::invokeMethod(
            this,
            [this, result = std::move(result), generation]() mutable {
                applyResult(std::move(result), generation);
            },
            Qt::QueuedConnection);
    });
}

void ScratchpadPipelineController::cancel() {
    if (m_worker.joinable()) {
        m_worker.request_stop();
    }
    // Any result still in flight belongs to the cancelled run.
    ++m_generation;
    updateFlag(m_running, false, this, &ScratchpadPipelineController::runningChanged);
}

void ScratchpadPipelineController::clear() {
    stopWorker();
    ++m_generation;
    const bool stagesWereSet = !m_stages.isEmpty();
    const bool inputWasSet = !m_rawInput.isEmpty();
    m_stages.clear();
    m_rawInput.clear();
    if (stagesWereSet) {
        emit stagesChanged();
    }
    if (inputWasSet) {
        emit rawInputChanged();
    }
    detectFormat();
    scheduleRun();
}

void ScratchpadPipelineController::sendSelection(const QString& text) {
    setRawInput(text);
    if (ApplicationController* app = ApplicationController::instance(); app != nullptr) {
        app->setActiveScreen(2);
    }
}

void ScratchpadPipelineController::pasteClipboard() {
    if (QClipboard* clipboard = applicationClipboard(); clipboard != nullptr) {
        setRawInput(clipboard->text());
    }
}

void ScratchpadPipelineController::copyFormatted() {
    if (QClipboard* clipboard = applicationClipboard(); clipboard != nullptr) {
        clipboard->setText(m_outputPreview);
    }
}

void ScratchpadPipelineController::copyFull() {
    if (QClipboard* clipboard = applicationClipboard(); clipboard != nullptr) {
        clipboard->setText(toQString(m_fullOutput));
    }
}

bool ScratchpadPipelineController::saveToFile(const QUrl& fileUrl) {
    const QString path = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (path.isEmpty()) {
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const auto length = static_cast<qint64>(m_fullOutput.size());
    if (file.write(m_fullOutput.data(), length) != length) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool ScratchpadPipelineController::openAsTab() {
    const qlogg::core::StagingOptions options;
    auto created = qlogg::core::StagingDir::create(options, "scratchpad-output.txt", "");
    if (!qlogg::core::isOk(created)) {
        return false;
    }
    qlogg::core::StagingDir staging = std::move(std::get<qlogg::core::StagingDir>(created));
    if (!writeAllToFd(staging.contentFd(), m_fullOutput.data(), m_fullOutput.size())) {
        staging.discard();
        return false;
    }
    const auto totalBytes = static_cast<std::uint64_t>(m_fullOutput.size());
    (void)staging.writeMetaJson("scratchpad-output.txt", "", totalBytes, true, false);
    auto finalized = staging.finalize(totalBytes, true, false, {});
    if (!qlogg::core::isOk(finalized)) {
        staging.discard();
        return false;
    }
    qlogg::core::StagedHandle handle = std::move(std::get<qlogg::core::StagedHandle>(finalized));
    const QString path = QString::fromStdString(handle.contentPath.string());
    if (ApplicationController* app = ApplicationController::instance(); app != nullptr) {
        app->openStagedHandle(std::move(handle), QStringLiteral("Scratchpad output"));
    }
    emit openAsTabRequested(path);
    return true;
}

ScratchpadRunResult ScratchpadPipelineController::runPipeline(const std::string& rawInput,
                                                              const QStringList& stages,
                                                              std::stop_token stopToken) {
    std::vector<std::string> stageIds;
    stageIds.reserve(static_cast<std::size_t>(stages.size()));
    for (const QString& stage : stages) {
        stageIds.push_back(stage.toStdString());
    }
    return runPipelineUtf8(rawInput, stageIds, std::move(stopToken));
}

bool ScratchpadPipelineController::applyStage(const QString& decoderId, std::string_view input,
                                              std::string& output, std::string& error,
                                              std::stop_token stopToken) {
    return applyStageUtf8(decoderId.toStdString(), input, output, error, std::move(stopToken));
}

bool ScratchpadPipelineController::formatXml(std::string_view input, std::string& output,
                                             std::string& error, std::stop_token stopToken) {
    output.clear();
    error.clear();

    const QByteArray data =
        QByteArray::fromRawData(input.data(), static_cast<qsizetype>(input.size()));
    QXmlStreamReader reader(data);
    reader.setNamespaceProcessing(false);
    reader.setEntityExpansionLimit(kXmlEntityExpansionLimit);

    bool ok = true;
    {
        BoundedBufferDevice device(output, kMaxStageBytes);
        QXmlStreamWriter writer(&device);
        writer.setAutoFormatting(true);
        writer.setAutoFormattingIndent(2);

        int depth = 0;
        std::uint32_t tokenCount = 0;
        while (ok && !reader.atEnd()) {
            const QXmlStreamReader::TokenType token = reader.readNext();
            if ((tokenCount++ & kXmlStopCheckTokenMask) == 0 && stopToken.stop_requested()) {
                error = "Cancelled";
                ok = false;
                break;
            }
            switch (token) {
            case QXmlStreamReader::StartDocument:
                if (!reader.documentVersion().isEmpty()) {
                    if (reader.isStandaloneDocument()) {
                        writer.writeStartDocument(reader.documentVersion(), true);
                    } else {
                        writer.writeStartDocument(reader.documentVersion());
                    }
                }
                break;
            case QXmlStreamReader::EndDocument:
                writer.writeEndDocument();
                break;
            case QXmlStreamReader::StartElement: {
                if (++depth > kMaxXmlDepth) {
                    error = "Element depth exceeds 512" + xmlPosition(reader);
                    ok = false;
                    break;
                }
                const QXmlStreamAttributes attributes = reader.attributes();
                if (attributes.size() > kMaxXmlAttributes) {
                    error = "Element has more than 256 attributes" + xmlPosition(reader);
                    ok = false;
                    break;
                }
                writer.writeStartElement(reader.qualifiedName());
                for (const QXmlStreamAttribute& attribute : attributes) {
                    writer.writeAttribute(attribute.qualifiedName(), attribute.value());
                }
                break;
            }
            case QXmlStreamReader::EndElement:
                --depth;
                writer.writeEndElement();
                break;
            case QXmlStreamReader::Characters:
                if (reader.isCDATA()) {
                    writer.writeCDATA(reader.text());
                } else if (!reader.isWhitespace()) {
                    writer.writeCharacters(reader.text());
                }
                break;
            case QXmlStreamReader::Comment:
                writer.writeComment(reader.text());
                break;
            case QXmlStreamReader::ProcessingInstruction:
                writer.writeProcessingInstruction(reader.processingInstructionTarget(),
                                                  reader.processingInstructionData());
                break;
            case QXmlStreamReader::DTD:
                error = "DOCTYPE/DTD not allowed" + xmlPosition(reader);
                ok = false;
                break;
            case QXmlStreamReader::EntityReference:
                error = "Entity reference '&" + reader.name().toString().toStdString() +
                        ";' not allowed" + xmlPosition(reader);
                ok = false;
                break;
            case QXmlStreamReader::NoToken:
            case QXmlStreamReader::Invalid:
                break;
            }
            if (ok && (writer.hasError() || device.capExceeded())) {
                error = "Output exceeds 16 MiB limit";
                ok = false;
            }
        }
    }

    if (ok && reader.hasError()) {
        error = "XML error: " + reader.errorString().toStdString() + xmlPosition(reader);
        ok = false;
    }
    if (!ok) {
        output.clear();
    }
    return ok;
}

QString ScratchpadPipelineController::buildPreview(const std::string& output, bool& truncated,
                                                   bool& hexMode) {
    truncated = false;
    hexMode =
        output.find('\0') != std::string::npos || !StreamingJsonFormatter::isValidUtf8(output);

    if (!hexMode) {
        if (output.size() <= kMaxPreviewBytes) {
            return toQString(output);
        }
        std::size_t cut = kMaxPreviewBytes;
        while (cut > 0 && (static_cast<unsigned char>(output[cut]) & 0xC0U) == 0x80U) {
            --cut;
        }
        truncated = true;
        return toQString(std::string_view(output.data(), cut));
    }

    // "%08x  xx xx ... xx  |ascii|\n" per 16 input bytes.
    constexpr std::size_t kRowChars = 8 + 2 + (kHexBytesPerRow * 3 - 1) + 3 + kHexBytesPerRow + 2;
    const std::size_t maxRows = kMaxPreviewBytes / kRowChars;
    const std::size_t totalRows = (output.size() + kHexBytesPerRow - 1) / kHexBytesPerRow;
    const std::size_t rows = std::min(totalRows, maxRows);
    truncated = rows < totalRows;

    std::string dump;
    dump.reserve(rows * kRowChars);
    for (std::size_t row = 0; row < rows; ++row) {
        appendHexRow(dump, output, row * kHexBytesPerRow);
    }
    return QString::fromLatin1(dump.data(), static_cast<qsizetype>(dump.size()));
}

QString ScratchpadPipelineController::decoderLabel(const QString& decoderId) {
    const DecoderInfo* info = findDecoder(decoderId);
    return info != nullptr ? toQString(info->label) : decoderId;
}

bool ScratchpadPipelineController::isKnownDecoder(const QString& decoderId) {
    return findDecoder(decoderId) != nullptr;
}

void ScratchpadPipelineController::waitForIdle() {
    if (m_worker.joinable()) {
        m_worker.join();
    }
    QCoreApplication::sendPostedEvents(this);
    QCoreApplication::processEvents();
}

void ScratchpadPipelineController::scheduleRun() {
    if (!m_stages.isEmpty()) {
        run();
        return;
    }
    stopWorker();
    const quint64 generation = ++m_generation;
    ScratchpadRunResult result;
    result.output = m_rawInput.toStdString();
    applyResult(std::move(result), generation);
}

void ScratchpadPipelineController::detectFormat() {
    QString detected;
    if (!m_rawInput.isEmpty()) {
        const std::string raw = m_rawInput.toStdString();
        if (const std::optional<DecoderStepKind> kind = qlogg::core::detectLikelyFormat(raw)) {
            if (const DecoderInfo* info = findDecoder(*kind); info != nullptr) {
                detected = toQString(info->id);
            }
        }
    }
    if (detected != m_detectedFormatId) {
        m_detectedFormatId = detected;
        emit detectedFormatChanged();
    }
}

void ScratchpadPipelineController::applyResult(ScratchpadRunResult result, quint64 generation) {
    if (generation != m_generation) {
        return;
    }
    if (result.cancelled) {
        updateFlag(m_running, false, this, &ScratchpadPipelineController::runningChanged);
        return;
    }

    m_fullOutput = std::move(result.output);
    m_outputPreview = buildPreview(m_fullOutput, m_previewTruncated, m_hexPreview);
    emit outputChanged();

    const QString errorText = toQString(result.errorMessage);
    if (errorText != m_errorMessage || result.errorStageIndex != m_errorStageIndex) {
        m_errorMessage = errorText;
        m_errorStageIndex = result.errorStageIndex;
        emit errorChanged();
    }
    updateFlag(m_running, false, this, &ScratchpadPipelineController::runningChanged);
}

void ScratchpadPipelineController::stopWorker() {
    if (m_worker.joinable()) {
        m_worker.request_stop();
        m_worker.join();
    }
}

} // namespace qlogg::app
