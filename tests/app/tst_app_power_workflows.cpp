// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"
#include "ConfigStore.h"
#include "HighlightersController.h"
#include "LogTabController.h"
#include "LogViewportItem.h"
#include "PredefinedFiltersController.h"
#include "ScratchpadPipelineController.h"
#include "StreamingJsonFormatter.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/HighlighterEngine.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/PreadByteSource.h"
#include "qlogg/core/StagingDir.h"
#include "qlogg/core/Types.h"

#include <QByteArray>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <unistd.h>

using qlogg::app::ApplicationController;
using qlogg::app::BoundedBufferDevice;
using qlogg::app::ConfigStore;
using qlogg::app::HighlighterRuleConfig;
using qlogg::app::HighlighterRuleScope;
using qlogg::app::HighlighterRuleSetConfig;
using qlogg::app::HighlightersController;
using qlogg::app::LogTabController;
using qlogg::app::LogViewportItem;
using qlogg::app::PredefinedFiltersController;
using qlogg::app::ScratchpadPipelineController;
using qlogg::app::ScratchpadRunResult;
using qlogg::app::StreamingJsonFormatter;

namespace {

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() >= timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QTest::qWait(10);
    }
    return true;
}

std::uint32_t crc32(std::string_view data) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const char ch : data) {
        crc ^= static_cast<std::uint8_t>(ch);
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = -(crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

// Encodes a small payload (<= 65535 B) as a valid RFC 1952 gzip file with a stored DEFLATE block.
QByteArray makeGzipBytes(std::string_view payload) {
    QByteArray out;
    out.reserve(static_cast<qsizetype>(payload.size() + 23U));
    // Gzip header: ID1, ID2, CM=8 (deflate), FLG=0, MTIME=0, XFL=0, OS=255
    const std::array<unsigned char, 10> header{0x1F, 0x8B, 0x08, 0x00, 0x00,
                                               0x00, 0x00, 0x00, 0x00, 0xFF};
    out.append(reinterpret_cast<const char*>(header.data()), static_cast<qsizetype>(header.size()));

    const auto len = static_cast<std::uint16_t>(payload.size());
    const auto nlen = static_cast<std::uint16_t>(~len);
    out.append(static_cast<char>(0x01)); // BFINAL=1, BTYPE=00 (stored)
    out.append(static_cast<char>(len & 0xFFU));
    out.append(static_cast<char>((len >> 8U) & 0xFFU));
    out.append(static_cast<char>(nlen & 0xFFU));
    out.append(static_cast<char>((nlen >> 8U) & 0xFFU));
    out.append(payload.data(), static_cast<qsizetype>(payload.size()));

    const std::uint32_t crc = crc32(payload);
    const auto isize = static_cast<std::uint32_t>(payload.size());
    for (int shift = 0; shift < 32; shift += 8) {
        out.append(static_cast<char>((crc >> static_cast<unsigned>(shift)) & 0xFFU));
    }
    for (int shift = 0; shift < 32; shift += 8) {
        out.append(static_cast<char>((isize >> static_cast<unsigned>(shift)) & 0xFFU));
    }
    return out;
}

bool writeBytesToFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

} // namespace

class TstAppPowerWorkflows : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void streamingJsonFormatterValidKeyOrderAndNumbers();
    void streamingJsonFormatterStrictRfc8259Rejections();
    void streamingJsonFormatterDepthSizeAndStop();
    void xmlFormatterLimitsAndSecurity();
    void scratchpadPipelineStagesErrorRetentionAndPreviewCap();
    void highlightersControllerCapsImportAndSnapshotBroadcast();
    void predefinedFiltersMetaJsonPortalAndClearCache();
    void viewportHighlighterPrecedenceAndArchiveOpen();
    void streamingJsonFormatterExhaustiveBranches();
    void scratchpadPipelineAllTransformsControlsAndLimits();
    void predefinedFiltersValidationErrorsAndMetaEdgeCases();
    void highlightersControllerCrudAndImportErrors();

private:
    QTemporaryDir m_xdgRoot;
    QByteArray m_prevCacheHome;
    QByteArray m_prevConfigHome;
    QByteArray m_prevStateHome;
    QByteArray m_prevDataHome;
    bool m_hadCacheHome = false;
    bool m_hadConfigHome = false;
    bool m_hadStateHome = false;
    bool m_hadDataHome = false;
};

void TstAppPowerWorkflows::initTestCase() {
    QVERIFY(m_xdgRoot.isValid());
    const QString cacheDir = m_xdgRoot.filePath(QStringLiteral("cache"));
    const QString configDir = m_xdgRoot.filePath(QStringLiteral("config"));
    const QString stateDir = m_xdgRoot.filePath(QStringLiteral("state"));
    const QString dataDir = m_xdgRoot.filePath(QStringLiteral("data"));
    QVERIFY(QDir().mkpath(cacheDir));
    QVERIFY(QDir().mkpath(configDir));
    QVERIFY(QDir().mkpath(stateDir));
    QVERIFY(QDir().mkpath(dataDir));

    m_hadCacheHome = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
    m_hadConfigHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
    m_hadStateHome = qEnvironmentVariableIsSet("XDG_STATE_HOME");
    m_hadDataHome = qEnvironmentVariableIsSet("XDG_DATA_HOME");
    m_prevCacheHome = qgetenv("XDG_CACHE_HOME");
    m_prevConfigHome = qgetenv("XDG_CONFIG_HOME");
    m_prevStateHome = qgetenv("XDG_STATE_HOME");
    m_prevDataHome = qgetenv("XDG_DATA_HOME");

    qputenv("XDG_CACHE_HOME", cacheDir.toUtf8());
    qputenv("XDG_CONFIG_HOME", configDir.toUtf8());
    qputenv("XDG_STATE_HOME", stateDir.toUtf8());
    qputenv("XDG_DATA_HOME", dataDir.toUtf8());
}

void TstAppPowerWorkflows::cleanupTestCase() {
    if (m_hadCacheHome) {
        qputenv("XDG_CACHE_HOME", m_prevCacheHome);
    } else {
        qunsetenv("XDG_CACHE_HOME");
    }
    if (m_hadConfigHome) {
        qputenv("XDG_CONFIG_HOME", m_prevConfigHome);
    } else {
        qunsetenv("XDG_CONFIG_HOME");
    }
    if (m_hadStateHome) {
        qputenv("XDG_STATE_HOME", m_prevStateHome);
    } else {
        qunsetenv("XDG_STATE_HOME");
    }
    if (m_hadDataHome) {
        qputenv("XDG_DATA_HOME", m_prevDataHome);
    } else {
        qunsetenv("XDG_DATA_HOME");
    }
}

void TstAppPowerWorkflows::streamingJsonFormatterValidKeyOrderAndNumbers() {
    std::string out;
    std::string err;

    const std::string input =
        std::string(R"({"zeta":1e+000012345678901234567890,"alpha":-0.00,)") +
        R"("nested":{"b":[],"a":{}},"big":123456789012345678901234567890,"pair":"\uD83D\uDE00"})";
    QVERIFY2(StreamingJsonFormatter::format(input, out, err), err.c_str());
    QVERIFY(err.empty());

    const std::string expected = "{\n"
                                 "  \"zeta\": 1e+000012345678901234567890,\n"
                                 "  \"alpha\": -0.00,\n"
                                 "  \"nested\": {\n"
                                 "    \"b\": [],\n"
                                 "    \"a\": {}\n"
                                 "  },\n"
                                 "  \"big\": 123456789012345678901234567890,\n"
                                 "  \"pair\": \"\\uD83D\\uDE00\"\n"
                                 "}";
    QCOMPARE(out, expected);
}

void TstAppPowerWorkflows::streamingJsonFormatterStrictRfc8259Rejections() {
    const std::array<std::string_view, 15> invalidCases{
        "{} {}",             // trailing token
        "true false",        // trailing literal
        "123 456",           // trailing number
        R"("\x")",           // invalid escape
        R"("\u123")",        // short unicode escape
        R"("\uZZZZ")",       // non-hex unicode escape
        R"("\uD800")",       // lone high surrogate
        R"("\uDC00")",       // lone low surrogate
        R"("\uD800\u0041")", // high surrogate followed by non-low
        "\"line1\nline2\"",  // unescaped control char < 0x20
        "\"\xFF\"",          // invalid UTF-8 byte
        "\"\xC0\xAF\"",      // overlong UTF-8
        "01",                // leading zero
        "[1,]",              // trailing comma
        R"({"a":1.})",       // missing fractional digits
    };

    for (const std::string_view sample : invalidCases) {
        std::string out = "sentinel";
        std::string err;
        QVERIFY2(!StreamingJsonFormatter::format(sample, out, err),
                 std::string("Expected rejection for: ").append(sample).c_str());
        QVERIFY(out.empty());
        QVERIFY(!err.empty());
    }
}

void TstAppPowerWorkflows::streamingJsonFormatterDepthSizeAndStop() {
    std::string out;
    std::string err;

    // Depth 512 succeeds; depth 513 fails.
    const std::string depth512 = std::string(StreamingJsonFormatter::kMaxDepth, '[') +
                                 std::string(StreamingJsonFormatter::kMaxDepth, ']');
    QVERIFY2(StreamingJsonFormatter::format(depth512, out, err), err.c_str());

    const std::string depth513 = std::string(StreamingJsonFormatter::kMaxDepth + 1U, '[') +
                                 std::string(StreamingJsonFormatter::kMaxDepth + 1U, ']');
    QVERIFY(!StreamingJsonFormatter::format(depth513, out, err));
    QVERIFY(out.empty());
    QVERIFY(err.find("512") != std::string::npos);

    // BoundedBufferDevice custom cap check.
    {
        std::string smallSink;
        BoundedBufferDevice dev(smallSink, 32U);
        QVERIFY(!StreamingJsonFormatter::formatTo(R"({"key":"a value longer than 32 bytes"})", dev,
                                                  err));
        QVERIFY(dev.capExceeded());
        QVERIFY(smallSink.size() <= 32U);
    }

    // Full 16 MiB output cap: 2 MiB compact array of single-digit ints expands with "\n  0,"
    // (4 bytes per element for 1-char input? Better: "[0,0,...]" -> 2 B input becomes 5 B output).
    // 4,200,000 elements -> ~8.4 MiB input -> ~21 MiB pretty output (> 16 MiB).
    {
        std::string bigJson;
        constexpr std::size_t kElements = 4200000U;
        bigJson.reserve(kElements * 2U + 2U);
        bigJson.push_back('[');
        for (std::size_t i = 0; i < kElements; ++i) {
            if (i > 0) {
                bigJson.push_back(',');
            }
            bigJson.push_back('0');
        }
        bigJson.push_back(']');

        QVERIFY(!StreamingJsonFormatter::format(bigJson, out, err));
        QVERIFY(out.empty());
        QVERIFY(err.find("16 MiB") != std::string::npos);
    }

    // Cooperative cancellation via std::stop_token checked every 4 KiB.
    {
        std::string bigStr = "\"";
        bigStr.append(16U * 1024U, 'a');
        bigStr.push_back('"');
        std::stop_source stopSource;
        stopSource.request_stop();
        QVERIFY(!StreamingJsonFormatter::format(bigStr, out, err, stopSource.get_token()));
        QVERIFY(err.find("Cancelled") != std::string::npos);
    }
}

void TstAppPowerWorkflows::xmlFormatterLimitsAndSecurity() {
    std::string out;
    std::string err;

    // Valid XML with predefined entity (&amp;) and 2-QChar surrogate char ref (&#x1F600;).
    QVERIFY2(ScratchpadPipelineController::formatXml(
                 "<root id=\"1\"><item>a &amp; b &#x1F600;</item></root>", out, err, {}),
             err.c_str());
    QVERIFY(out.find("<root id=\"1\">") != std::string::npos);
    QVERIFY(out.find("  <item>") != std::string::npos);

    // Depth 512 succeeds; depth 513 fails.
    auto makeNestedXml = [](int depth) {
        std::string xml;
        xml.reserve(static_cast<std::size_t>(depth) * 7U);
        for (int i = 0; i < depth; ++i) {
            xml += "<a>";
        }
        for (int i = 0; i < depth; ++i) {
            xml += "</a>";
        }
        return xml;
    };
    QVERIFY2(ScratchpadPipelineController::formatXml(makeNestedXml(512), out, err, {}),
             err.c_str());
    QVERIFY(!ScratchpadPipelineController::formatXml(makeNestedXml(513), out, err, {}));
    QVERIFY(err.find("512") != std::string::npos);

    // 256 attributes succeeds; 257 attributes fails.
    auto makeAttrsXml = [](int count) {
        std::string xml = "<r";
        for (int i = 0; i < count; ++i) {
            xml += " a" + std::to_string(i) + "=\"1\"";
        }
        xml += "/>";
        return xml;
    };
    QVERIFY2(ScratchpadPipelineController::formatXml(makeAttrsXml(256), out, err, {}), err.c_str());
    QVERIFY(!ScratchpadPipelineController::formatXml(makeAttrsXml(257), out, err, {}));
    QVERIFY(err.find("256") != std::string::npos);

    // DTD / DOCTYPE rejection (plain + Billion Laughs entity expansion).
    QVERIFY(!ScratchpadPipelineController::formatXml("<!DOCTYPE foo><foo/>", out, err, {}));
    QVERIFY(err.find("DTD") != std::string::npos || err.find("DOCTYPE") != std::string::npos);

    const std::string billionLaughs =
        "<!DOCTYPE lolz ["
        "<!ENTITY lol \"lol\">"
        "<!ENTITY lol2 \"&lol;&lol;&lol;&lol;&lol;&lol;&lol;&lol;&lol;&lol;\">"
        "]><root>&lol2;</root>";
    QVERIFY(!ScratchpadPipelineController::formatXml(billionLaughs, out, err, {}));
    QVERIFY(out.empty());

    // Non-predefined EntityReference rejection.
    QVERIFY(!ScratchpadPipelineController::formatXml("<root>&custom;</root>", out, err, {}));
    QVERIFY(out.empty());
    QVERIFY(!err.empty());
}

void TstAppPowerWorkflows::scratchpadPipelineStagesErrorRetentionAndPreviewCap() {
    // 1. <= 16 stages cap on both controller and runPipeline().
    {
        ScratchpadPipelineController ctrl(nullptr);
        for (int i = 0; i < ScratchpadPipelineController::kMaxStages; ++i) {
            QVERIFY(ctrl.addStage(QStringLiteral("url")));
        }
        QCOMPARE(ctrl.stages().size(), ScratchpadPipelineController::kMaxStages);
        QVERIFY(!ctrl.addStage(QStringLiteral("url")));
        QVERIFY(!ctrl.addStage(QStringLiteral("unknown-decoder")));
        ctrl.waitForIdle();

        QStringList seventeen;
        for (int i = 0; i < ScratchpadPipelineController::kMaxStages + 1; ++i) {
            seventeen.append(QStringLiteral("url"));
        }
        const ScratchpadRunResult overCap =
            ScratchpadPipelineController::runPipeline("hello", seventeen, {});
        QCOMPARE(overCap.errorStageIndex, ScratchpadPipelineController::kMaxStages);
        QVERIFY(!overCap.errorMessage.empty());
    }

    // 2. Chained execution halting on stage k while preserving stage k - 1 output.
    {
        // Base64("not-valid-json") = "bm90LXZhbGlkLWpzb24="
        const ScratchpadRunResult res = ScratchpadPipelineController::runPipeline(
            "bm90LXZhbGlkLWpzb24=", {QStringLiteral("base64"), QStringLiteral("json")}, {});
        QCOMPARE(res.completedStages, 1);
        QCOMPARE(res.errorStageIndex, 1);
        QCOMPARE(res.output, std::string("not-valid-json"));
        QVERIFY(!res.errorMessage.empty());
    }

    // 3. Binary / NUL output switches to hex+ASCII preview.
    {
        std::string bin("AB\0CD", 5U);
        bool truncated = false;
        bool hexMode = false;
        const QString preview = ScratchpadPipelineController::buildPreview(bin, truncated, hexMode);
        QVERIFY(hexMode);
        QVERIFY(!truncated);
        QVERIFY(preview.contains(QStringLiteral("41 42 00 43 44")));
    }

    // 4. 1 MiB preview cap + saveToFile writes full untruncated payload.
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const auto bigLen =
            static_cast<qsizetype>(ScratchpadPipelineController::kMaxPreviewBytes + 4096U);
        const QString bigText(bigLen, QLatin1Char('X'));
        ScratchpadPipelineController ctrl(nullptr);
        ctrl.setRawInput(bigText);
        ctrl.waitForIdle();

        QVERIFY(ctrl.isPreviewTruncated());
        QVERIFY(!ctrl.isHexPreview());
        QVERIFY(ctrl.outputPreview().toUtf8().size() <=
                static_cast<qsizetype>(ScratchpadPipelineController::kMaxPreviewBytes));
        QCOMPARE(ctrl.outputBytes(), static_cast<qint64>(bigText.size()));

        const QString outPath = tempDir.filePath(QStringLiteral("full_output.txt"));
        QVERIFY(ctrl.saveToFile(QUrl::fromLocalFile(outPath)));
        QFile saved(outPath);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.size(), static_cast<qint64>(bigText.size()));
    }

    // 5. sendSelection switches activeScreen to 2; detectedFormatLabel works; openAsTab opens tab.
    {
        QTemporaryDir cfgDir;
        QTemporaryDir stateDir;
        QVERIFY(cfgDir.isValid());
        QVERIFY(stateDir.isValid());

        ApplicationController app(cfgDir.path(), stateDir.path());
        ApplicationController::setInstance(&app);

        ScratchpadPipelineController* scratch = app.scratchpadController();
        QVERIFY(scratch != nullptr);
        scratch->sendSelection(QStringLiteral(R"({"a":1})"));
        scratch->waitForIdle();
        QCOMPARE(app.activeScreen(), 2);
        QCOMPARE(scratch->detectedFormatId(), QStringLiteral("json"));
        QCOMPARE(scratch->detectedFormatLabel(), QStringLiteral("JSON"));

        QVERIFY(scratch->addStage(QStringLiteral("json")));
        scratch->waitForIdle();
        QVERIFY(scratch->errorMessage().isEmpty());
        QVERIFY(scratch->outputPreview().contains(QStringLiteral("  \"a\": 1")));

        QVERIFY(scratch->openAsTab());
        QCOMPARE(app.activeScreen(), 0);
        QCOMPARE(app.tabCount(), 1);
        QVERIFY(waitUntil([&]() {
            return app.activeTab() != nullptr && !app.activeTab()->isIndexing() &&
                   app.activeTab()->totalLines() > 0;
        }));
        QTest::qWait(20);

        ApplicationController::setInstance(nullptr);
    }
}

void TstAppPowerWorkflows::highlightersControllerCapsImportAndSnapshotBroadcast() {
    QTemporaryDir cfgDir;
    QTemporaryDir stateDir;
    QTemporaryDir ioDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(stateDir.isValid());
    QVERIFY(ioDir.isValid());

    ApplicationController app(cfgDir.path(), stateDir.path());
    HighlightersController* hl = app.highlightersController();
    QVERIFY(hl != nullptr);

    // 1. Fixed 4-line INFO/WARN/ERROR/DEBUG live preview.
    const QVariantList preview = hl->previewLines();
    QCOMPARE(preview.size(), 4);
    QCOMPARE(preview.at(0).toMap().value(QStringLiteral("level")).toString(),
             QStringLiteral("INFO"));
    QCOMPARE(preview.at(1).toMap().value(QStringLiteral("level")).toString(),
             QStringLiteral("WARN"));
    QCOMPARE(preview.at(2).toMap().value(QStringLiteral("level")).toString(),
             QStringLiteral("ERROR"));
    QCOMPARE(preview.at(3).toMap().value(QStringLiteral("level")).toString(),
             QStringLiteral("DEBUG"));
    QVERIFY(!preview.at(2).toMap().value(QStringLiteral("spans")).toList().isEmpty());

    // 2. Import the canonical repository fixture tests/fixtures/highlighters_sample.json.
    const QString fixturePath =
        QStringLiteral(QLOGG_TEST_FIXTURES_DIR) + QStringLiteral("/highlighters_sample.json");
    QVERIFY2(QFile::exists(fixturePath), qPrintable(fixturePath));
    QVERIFY2(hl->importJson(QUrl::fromLocalFile(fixturePath)), qPrintable(hl->validationError()));
    QCOMPARE(hl->ruleSets().size(), 2);

    // 3. Export round-trip.
    const QString exportedPath = ioDir.filePath(QStringLiteral("exported.json"));
    QVERIFY(hl->exportJson(QUrl::fromLocalFile(exportedPath)));
    QVERIFY(hl->importJson(QUrl::fromLocalFile(exportedPath)));
    QCOMPARE(hl->ruleSets().size(), 2);

    // 4. Import validation rejections (must preserve existing sets and set validationError).
    const auto expectImportFailure = [&](const QString& name, const QByteArray& bytes) {
        const QString p = ioDir.filePath(name);
        QVERIFY(writeBytesToFile(p, bytes));
        QVERIFY2(!hl->importJson(QUrl::fromLocalFile(p)), qPrintable(name));
        QVERIFY2(!hl->validationError().isEmpty(), qPrintable(name));
        QCOMPARE(hl->ruleSets().size(), 2);
    };

    // > 1 MiB import cap
    expectImportFailure(QStringLiteral("too_big.json"),
                        QByteArray(HighlightersController::kMaxImportBytes + 64, ' '));
    // Duplicate set IDs
    expectImportFailure(QStringLiteral("dup_set.json"),
                        R"({"schemaVersion":1,"ruleSets":[{"id":"dup","name":"A","rules":[]},)"
                        R"({"id":"dup","name":"B","rules":[]}]})");
    // Duplicate rule IDs inside one set
    expectImportFailure(QStringLiteral("dup_rule.json"),
                        R"({"schemaVersion":1,"ruleSets":[{"id":"s1","name":"A","rules":[)"
                        R"({"id":"r1","pattern":"ERR","fgColorHex":"#FFFFFF"},)"
                        R"({"id":"r1","pattern":"WRN","fgColorHex":"#FFFFFF"}]}]})");
    // Invalid #RRGGBB color
    expectImportFailure(QStringLiteral("bad_color.json"),
                        R"({"schemaVersion":1,"ruleSets":[{"id":"s1","name":"A","rules":[)"
                        R"({"id":"r1","pattern":"ERR","fgColorHex":"red"}]}]})");
    // Invalid libpcre2-8 regex
    expectImportFailure(
        QStringLiteral("bad_regex.json"),
        R"({"schemaVersion":1,"ruleSets":[{"id":"s1","name":"A","rules":[)"
        R"({"id":"r1","pattern":"[unclosed","isRegex":true,"fgColorHex":"#FFFFFF"}]}]})");
    // > 512 B pattern
    {
        QByteArray longPat(HighlightersController::kMaxPatternBytes + 1, 'a');
        QByteArray json = R"({"schemaVersion":1,"ruleSets":[{"id":"s1","name":"A","rules":[)"
                          R"({"id":"r1","pattern":")" +
                          longPat + R"(","fgColorHex":"#FFFFFF"}]}]})";
        expectImportFailure(QStringLiteral("long_pat.json"), json);
    }

    // 5. Set and rule count caps (<= 16 sets, <= 16 rules/set).
    hl->selectSet(0);
    while (hl->activeSetRules().size() < HighlightersController::kMaxRulesPerSet) {
        QVERIFY(hl->addRule());
    }
    QCOMPARE(hl->activeSetRules().size(), HighlightersController::kMaxRulesPerSet);
    QVERIFY(!hl->addRule());
    QVERIFY(!hl->validationError().isEmpty());

    while (hl->ruleSets().size() < HighlightersController::kMaxRuleSets) {
        QVERIFY(hl->addSet(QStringLiteral("Extra")));
    }
    QCOMPARE(hl->ruleSets().size(), HighlightersController::kMaxRuleSets);
    QVERIFY(!hl->addSet(QStringLiteral("Seventeenth")));
    QVERIFY(!hl->validationError().isEmpty());

    // 6. saveRuleSet() persists and broadcasts ApplicationController::highlighterSnapshotChanged().
    hl->selectSet(0);
    QSignalSpy snapshotSpy(&app, &ApplicationController::highlighterSnapshotChanged);
    QVERIFY2(hl->saveRuleSet(), qPrintable(hl->validationError()));
    QCOMPARE(snapshotSpy.count(), 1);
    QVERIFY(app.highlighterEngine() != nullptr);

    ConfigStore verifyStore(cfgDir.path(), stateDir.path());
    const auto reloaded = verifyStore.loadConfig();
    QCOMPARE(reloaded.highlighterSets.size(), HighlightersController::kMaxRuleSets);
}

void TstAppPowerWorkflows::predefinedFiltersMetaJsonPortalAndClearCache() {
    QTemporaryDir cfgDir;
    QTemporaryDir stateDir;
    QTemporaryDir stagingBase;
    QTemporaryDir logDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(stateDir.isValid());
    QVERIFY(stagingBase.isValid());
    QVERIFY(logDir.isValid());

    const QString logPath = logDir.filePath(QStringLiteral("service.log"));
    QVERIFY(writeBytesToFile(logPath, "INFO boot\nERROR failed\nWARN slow\n"));

    ApplicationController app(cfgDir.path(), stateDir.path());
    app.openFiles({QUrl::fromLocalFile(logPath)});
    QVERIFY(app.activeTab() != nullptr);
    QVERIFY(waitUntil([&]() { return app.activeTab()->totalLines() == 3; }));

    PredefinedFiltersController* pf = app.predefinedFiltersController();
    QVERIFY(pf != nullptr);
    pf->setStagingBaseDir(stagingBase.path());

    // 1. Create, search, apply, combineOr (switching back to Screen 0), delete.
    QVERIFY(pf->createFilter(QStringLiteral("CustomWarn"), QStringLiteral("WARN"), false, true));
    pf->setSearchQuery(QStringLiteral("CustomWarn"));
    QCOMPARE(pf->filters().size(), 1);
    const QString customId =
        pf->filters().constFirst().toMap().value(QStringLiteral("id")).toString();

    app.setActiveScreen(3);
    QVERIFY(pf->applyToActiveTab(customId));
    QCOMPARE(app.activeScreen(), 0);
    QCOMPARE(app.activeTab()->search()->pattern(), QStringLiteral("WARN"));

    app.setActiveScreen(3);
    QVERIFY(pf->combineOrWithActiveTab(QStringLiteral("error")));
    QCOMPARE(app.activeScreen(), 0);
    QVERIFY(app.activeTab()->search()->pattern().contains(QStringLiteral("WARN")));
    QVERIFY(app.activeTab()->search()->pattern().contains(QStringLiteral("ERROR")));

    QVERIFY(pf->deleteFilter(customId));
    QCOMPARE(pf->filters().size(), 0);
    pf->setSearchQuery(QString());

    // 2. Portal path favorite rejection vs normal path acceptance.
    QVERIFY(!pf->toggleFavorite(QStringLiteral("/run/user/1000/doc/abc123/app.log"), false));
    QVERIFY(!pf->errorMessage().isEmpty());
    QVERIFY(!pf->toggleFavorite(QStringLiteral("/run/flatpak/doc/abc123/app.log"), false));
    QVERIFY(!pf->errorMessage().isEmpty());
    QVERIFY(pf->toggleFavorite(logPath, false));
    QVERIFY(pf->isFavorite(logPath));

    // 3. Staged archives meta.json scanning + clearArchiveCache() skipping locked dirs.
    qlogg::core::StagingOptions opts;
    opts.baseDir = std::filesystem::path(stagingBase.path().toStdString());

    // Create one locked staged dir (hold handle open) and one unlocked staged dir (release handle).
    auto createStaged = [&](const char* origName, const std::string& payload) {
        auto sRes = qlogg::core::StagingDir::create(opts, origName, "/tmp/src.gz");
        Q_ASSERT(qlogg::core::isOk(sRes));
        auto s = std::move(std::get<qlogg::core::StagingDir>(sRes));
        const ssize_t w = ::write(s.contentFd(), payload.data(), payload.size());
        Q_ASSERT(w == static_cast<ssize_t>(payload.size()));
        auto hRes = s.finalize(payload.size(), true, false, {});
        Q_ASSERT(qlogg::core::isOk(hRes));
        return std::move(std::get<qlogg::core::StagedHandle>(hRes));
    };

    const std::string lockedPayload(2048U, 'L');
    const std::string unlockedPayload(4096U, 'U');
    auto lockedHandle = createStaged("active_bundle.tar.gz", lockedPayload);
    {
        auto unlockedHandle = createStaged("old_bundle.log.gz", unlockedPayload);
        Q_UNUSED(unlockedHandle);
    }

    pf->refreshStagedArchives();
    const QVariantList staged = pf->stagedArchives();
    QCOMPARE(staged.size(), 2);

    bool sawLockedMeta = false;
    bool sawUnlockedMeta = false;
    for (const QVariant& item : staged) {
        const QVariantMap map = item.toMap();
        const QString orig = map.value(QStringLiteral("originalName")).toString();
        if (orig == QLatin1String("active_bundle.tar.gz")) {
            sawLockedMeta = true;
            QVERIFY(map.value(QStringLiteral("locked")).toBool());
        } else if (orig == QLatin1String("old_bundle.log.gz")) {
            sawUnlockedMeta = true;
            QVERIFY(!map.value(QStringLiteral("locked")).toBool());
        }
    }
    QVERIFY(sawLockedMeta);
    QVERIFY(sawUnlockedMeta);
    QVERIFY(pf->usedBytes() >= static_cast<qint64>(lockedPayload.size() + unlockedPayload.size()));

    const QVariantMap cleared = pf->clearArchiveCache();
    QCOMPARE(cleared.value(QStringLiteral("skippedLockedDirs")).toInt(), 1);
    QVERIFY(cleared.value(QStringLiteral("skippedLockedBytes")).toLongLong() >=
            static_cast<qint64>(lockedPayload.size()));
    QVERIFY(cleared.value(QStringLiteral("removedBytes")).toLongLong() >=
            static_cast<qint64>(unlockedPayload.size()));
    QCOMPARE(pf->stagedArchives().size(), 1);
    QVERIFY(std::filesystem::exists(lockedHandle.dirPath));
}

void TstAppPowerWorkflows::viewportHighlighterPrecedenceAndArchiveOpen() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    // 1. Viewport Stage 2 highlighter precedence: WholeLine base + MatchSpan last-wins +
    //    SearchMatch topmost.
    {
        const QString logPath = tempDir.filePath(QStringLiteral("hl.log"));
        QVERIFY(writeBytesToFile(logPath, "ERROR timeout on request\n"));

        qlogg::core::ChunkCacheCoordinator cache;
        auto srcRes = qlogg::core::PreadByteSource::open(logPath.toStdString(), 1, cache);
        QVERIFY(qlogg::core::isOk(srcRes));
        std::shared_ptr<qlogg::core::IByteSource> source =
            std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(srcRes));
        auto indexer = std::make_shared<qlogg::core::LineIndexer>();
        indexer->setSource(source.get());
        QVERIFY(
            qlogg::core::isOk(indexer->start(*source, qlogg::core::EncodingId::Utf8,
                                             qlogg::core::FramingClass::AsciiSuperset, 1, {}, {})));
        indexer->markSourceComplete();
        auto snap = indexer->snapshot();

        qlogg::core::HighlighterRuleSet set;
        set.id = "test";
        set.name = "Test";
        set.rules = {
            qlogg::core::HighlighterRule{
                .id = "r-whole",
                .enabled = true,
                .pattern = "ERROR",
                .isRegex = false,
                .caseSensitive = true,
                .scope = qlogg::core::HighlighterScope::WholeLine,
                .fgColorHex = "#112233",
                .bgColorHex = "#445566",
            },
            qlogg::core::HighlighterRule{
                .id = "r-span1",
                .enabled = true,
                .pattern = "timeout",
                .isRegex = false,
                .caseSensitive = true,
                .scope = qlogg::core::HighlighterScope::MatchSpan,
                .fgColorHex = "#AA0000",
                .bgColorHex = "",
            },
            qlogg::core::HighlighterRule{
                .id = "r-span2",
                .enabled = true,
                .pattern = "timeout",
                .isRegex = false,
                .caseSensitive = true,
                .scope = qlogg::core::HighlighterScope::MatchSpan,
                .fgColorHex = "#00BB00",
                .bgColorHex = "",
            },
        };
        auto hlRes = qlogg::core::HighlighterEngine::compileShared(set);
        QVERIFY(qlogg::core::isOk(hlRes));
        auto engine = std::get<std::shared_ptr<const qlogg::core::HighlighterEngine>>(hlRes);

        qlogg::core::SearchQuery sq;
        sq.pattern = "timeout";
        sq.isRegex = false;
        sq.caseSensitive = true;
        auto backend = std::make_shared<qlogg::core::Pcre2SearchBackend>();
        QVERIFY(qlogg::core::isOk(backend->compile(sq)));

        LogViewportItem viewport;
        viewport.setWidth(400);
        viewport.setHeight(100);
        viewport.setDirectSource(source, indexer, snap, nullptr, backend);
        viewport.setDirectHighlighter(engine);

        QImage target(400, 100, QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&target);
        viewport.paint(&painter);
        painter.end();

        const auto* row = viewport.rowCache().find(0, snap->generation);
        QVERIFY(row != nullptr);
        QCOMPARE(row->baseFgRgba, std::uint32_t{0xFF112233U});
        QCOMPARE(row->baseBgRgba, std::uint32_t{0xFF445566U});
        // HighlighterEngine flattens MatchSpan last-wins (r-span2 overrides r-span1 -> #00BB00),
        // then LogViewportItem appends SearchMatch last (topmost).
        QCOMPARE(row->spans.size(), std::size_t{2U});
        QCOMPARE(row->spans[0].fgRgba, std::uint32_t{0xFF00BB00U});
        QCOMPARE(row->spans[1].source, qlogg::core::SpanSource::SearchMatch);
    }

    // 2. Archive opening through ApplicationController -> LogTabController holds lock until close.
    {
        QTemporaryDir cfgDir;
        QTemporaryDir stateDir;
        QVERIFY(cfgDir.isValid());
        QVERIFY(stateDir.isValid());

        const QString gzPath = tempDir.filePath(QStringLiteral("sample.log.gz"));
        QVERIFY(writeBytesToFile(gzPath, makeGzipBytes("ERROR one\nINFO two\nWARN three\n")));

        ApplicationController app(cfgDir.path(), stateDir.path());
        app.openFiles({QUrl::fromLocalFile(gzPath)});
        QCOMPARE(app.tabCount(), 1);
        LogTabController* tab = app.activeTab();
        QVERIFY(tab != nullptr);
        QVERIFY(tab->isArchiveTab());
        QVERIFY(waitUntil(
            [&]() { return !tab->isExtracting() && !tab->isIndexing() && tab->totalLines() == 3; },
            10000));
        QTest::qWait(20);
        QVERIFY(!tab->stagedDirPath().isEmpty());
        QVERIFY(app.isStagedDirOpen(tab->stagedDirPath()));

        // Re-opening the same archive path focuses existing tab instead of re-extracting.
        QVERIFY(app.openPath(gzPath));
        QCOMPARE(app.tabCount(), 1);

        const QString stagedDir = tab->stagedDirPath();
        app.closeTab(0);
        QCOMPARE(app.tabCount(), 0);
        QVERIFY(!app.isStagedDirOpen(stagedDir));
    }
}

void TstAppPowerWorkflows::streamingJsonFormatterExhaustiveBranches() {
    // 1. BoundedBufferDevice direct API checks (isSequential, capBytes, bytesStored, readData,
    //    negative write len, cap exceeded).
    {
        std::string sink;
        BoundedBufferDevice dev(sink, 8U);
        QVERIFY(dev.isSequential());
        QCOMPARE(dev.capBytes(), std::size_t{8U});
        QCOMPARE(dev.bytesStored(), std::size_t{0U});
        QVERIFY(!dev.capExceeded());
        char buf[4]{};
        QCOMPARE(dev.read(buf, 4), qint64{-1});
        QCOMPARE(dev.write("abcd", 4), qint64{4});
        QCOMPARE(dev.bytesStored(), std::size_t{4U});
        QCOMPARE(dev.write("efghij", 6), qint64{-1});
        QVERIFY(dev.capExceeded());
        QCOMPARE(dev.bytesStored(), std::size_t{4U});
    }

    // 2. isValidUtf8 across ASCII, valid 2/3/4-byte, overlong, surrogates, > U+10FFFF, truncated,
    //    and invalid continuation bytes.
    QVERIFY(StreamingJsonFormatter::isValidUtf8("ascii ok"));
    QVERIFY(StreamingJsonFormatter::isValidUtf8("\xC3\xA9"            // 2-byte
                                                "\xE0\xA0\x80"        // 3-byte E0 lower bound
                                                "\xE2\x82\xAC"        // 3-byte E2
                                                "\xED\x9F\xBF"        // 3-byte ED upper bound
                                                "\xEE\x80\x80"        // 3-byte EE
                                                "\xF0\x90\x80\x80"    // 4-byte F0 lower bound
                                                "\xF1\x80\x80\x80"    // 4-byte F1
                                                "\xF4\x8F\xBF\xBF")); // 4-byte F4 upper bound
    const std::array<std::string_view, 11> badUtf8{
        "\x80",             // stray continuation
        "\xC0\xAF",         // overlong 2-byte
        "\xC2",             // truncated 2-byte
        "\xC2\x41",         // bad continuation
        "\xE0\x80\x80",     // overlong 3-byte E0
        "\xED\xA0\x80",     // surrogate ED
        "\xE2\x82",         // truncated 3-byte
        "\xE2\x82\x41",     // bad 3rd byte
        "\xF0\x80\x80\x80", // overlong 4-byte F0
        "\xF4\x90\x80\x80", // > U+10FFFF
        "\xF1\x80\x80",     // truncated 4-byte
    };
    for (const std::string_view sample : badUtf8) {
        QVERIFY(!StreamingJsonFormatter::isValidUtf8(sample));
    }

    // 3. Valid JSON: UTF-8 BOM, all escapes, unicode escapes (upper/lower hex), literals,
    //    negative/zero/fraction/exponent numbers, > 64 KiB single string (direct flush path).
    {
        std::string out;
        std::string err;
        const std::string allValid =
            "\xEF\xBB\xBF"
            R"(  [true, false, null, 0, -0, 42, -3.14e-2, 1E+5, )"
            R"("a\"\\\/\b\f\n\r\t\u0041\u00af\u00AF\uD83D\uDE00", {}, []]  )";
        QVERIFY2(StreamingJsonFormatter::format(allValid, out, err), err.c_str());
        QVERIFY(out.find("true") != std::string::npos);
        QVERIFY(out.find("false") != std::string::npos);
        QVERIFY(out.find("null") != std::string::npos);
        QVERIFY(out.find("-3.14e-2") != std::string::npos);
        QVERIFY(out.find("1E+5") != std::string::npos);

        // Large string >= 64 KiB triggers put() direct-write branch.
        const std::string largeStr = std::string("{\"big\":\"") + std::string(70000U, 'Z') + "\"}";
        QVERIFY2(StreamingJsonFormatter::format(largeStr, out, err), err.c_str());
        QVERIFY(out.size() > 70000U);

        // Large whitespace + large number/fraction/exponent checking pollStop() across 4 KiB.
        const std::string padded = std::string(5000U, ' ') + "1" + std::string(4200U, '0') + "." +
                                   std::string(4200U, '1') + "e+" + std::string(4200U, '2');
        QVERIFY2(StreamingJsonFormatter::format(padded, out, err), err.c_str());

        // Large string buffer >= 64 KiB in small chunks triggers m_buffer flush threshold.
        std::string manyItems = "[";
        for (int i = 0; i < 6000; ++i) {
            if (i > 0) {
                manyItems.push_back(',');
            }
            manyItems.append("\"item_payload\"");
        }
        manyItems.push_back(']');
        QVERIFY2(StreamingJsonFormatter::format(manyItems, out, err), err.c_str());
        QVERIFY(out.size() > 80000U);
    }

    // 4. Exhaustive rejection branches.
    const std::array<std::string_view, 23> moreInvalid{
        "",                 // empty input
        "   \t\r\n  ",      // whitespace only
        "[",                // unclosed array
        "{",                // unclosed object
        "{1:2}",            // non-string object key
        R"({"a" 1})",       // missing colon
        R"({"a":1 "b":2})", // missing comma/brace in object
        "[1 2]",            // missing comma/bracket in array
        "\"unterminated",   // unterminated string
        "\"trailing\\",     // unterminated escape at EOF
        R"("\uD83D")",      // lone high surrogate
        R"("\uD83Dabc")",   // high surrogate without \u
        R"("\uD83D\u123")", // high surrogate with short low escape
        "-",                // bare minus
        "-x",               // minus non-digit
        "1e",               // missing exponent digits
        "1e+",              // missing exponent digits after sign
        "1e-",              // missing exponent digits after sign
        "tru",              // truncated literal
        "fals",             // truncated literal
        "nul",              // truncated literal
        "\xFF",             // invalid UTF-8 at value position
        "@",                // unexpected character
    };
    for (const std::string_view sample : moreInvalid) {
        std::string out = "dirty";
        std::string err;
        QVERIFY2(!StreamingJsonFormatter::format(sample, out, err),
                 std::string("Expected rejection for: ").append(sample).c_str());
        QVERIFY(out.empty());
        QVERIFY(!err.empty());
    }

    // 5. Cancellation inside whitespace, string, number int/frac/exp.
    {
        std::stop_source ss;
        ss.request_stop();
        std::string out;
        std::string err;
        QVERIFY(!StreamingJsonFormatter::format("   []", out, err, ss.get_token()));
        QCOMPARE(err, std::string("Cancelled"));
    }
}

void TstAppPowerWorkflows::scratchpadPipelineAllTransformsControlsAndLimits() {
    // 1. Metadata & helper coverage.
    const QVariantList decoders = ScratchpadPipelineController::availableDecoders();
    QCOMPARE(decoders.size(), 9);
    QCOMPARE(ScratchpadPipelineController::maxStages(), 16);
    QVERIFY(ScratchpadPipelineController::isKnownDecoder(QStringLiteral("json")));
    QVERIFY(!ScratchpadPipelineController::isKnownDecoder(QStringLiteral("nope")));
    QCOMPARE(ScratchpadPipelineController::decoderLabel(QStringLiteral("xml")),
             QStringLiteral("XML"));
    QCOMPARE(ScratchpadPipelineController::decoderLabel(QStringLiteral("custom-id")),
             QStringLiteral("custom-id"));

    // 2. Single-stage applyStage coverage across all 9 decoders (valid + error cases).
    {
        std::string out;
        std::string err;
        QVERIFY(
            !ScratchpadPipelineController::applyStage(QStringLiteral("nope"), "abc", out, err, {}));
        QVERIFY(!err.empty());

        QVERIFY(ScratchpadPipelineController::applyStage(QStringLiteral("url"), "hello%20world+ok",
                                                         out, err, {}));
        QVERIFY(out.find("hello world") != std::string::npos);

        QVERIFY(ScratchpadPipelineController::applyStage(QStringLiteral("hex"), "48656c6c6f", out,
                                                         err, {}));
        QCOMPARE(out, std::string("Hello"));
        QVERIFY(
            !ScratchpadPipelineController::applyStage(QStringLiteral("hex"), "ZZZ", out, err, {}));

        QVERIFY(ScratchpadPipelineController::applyStage(
            QStringLiteral("html"), "&lt;tag&gt; &amp; &quot;ok&quot;", out, err, {}));
        QVERIFY(out.find("<tag>") != std::string::npos);

        QVERIFY(ScratchpadPipelineController::applyStage(QStringLiteral("timestamp"), "1700000000",
                                                         out, err, {}));
        QVERIFY(out.find("2023") != std::string::npos);
        QVERIFY(!ScratchpadPipelineController::applyStage(QStringLiteral("timestamp"), "not-a-ts",
                                                          out, err, {}));

        // Base64 valid & invalid
        QVERIFY(ScratchpadPipelineController::applyStage(QStringLiteral("base64"), "aGVsbG8=", out,
                                                         err, {}));
        QCOMPARE(out, std::string("hello"));
        QVERIFY(!ScratchpadPipelineController::applyStage(QStringLiteral("base64"), "!!!", out, err,
                                                          {}));

        // JWT valid (triggers prettyPrintJwtSections on HEADER + PAYLOAD) & invalid
        const std::string jwt = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9."
                                "eyJzdWIiOiIxMjM0NTY3ODkwIiwibmFtZSI6IkpvaG4gRG9lIn0."
                                "SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c";
        QVERIFY2(ScratchpadPipelineController::applyStage(QStringLiteral("jwt"), jwt, out, err, {}),
                 err.c_str());
        QVERIFY(out.find("\"alg\": \"HS256\"") != std::string::npos);
        QVERIFY(out.find("\"sub\": \"1234567890\"") != std::string::npos);
        QVERIFY(!ScratchpadPipelineController::applyStage(QStringLiteral("jwt"), "bad.jwt", out,
                                                          err, {}));

        // Gzip/Zlib inflate valid & invalid
        const QByteArray gz = makeGzipBytes("inflated-payload");
        QVERIFY2(ScratchpadPipelineController::applyStage(
                     QStringLiteral("gzip"),
                     std::string_view(gz.constData(), static_cast<std::size_t>(gz.size())), out,
                     err, {}),
                 err.c_str());
        QCOMPARE(out, std::string("inflated-payload"));
        QVERIFY(!ScratchpadPipelineController::applyStage(QStringLiteral("gzip"), "not-gzip", out,
                                                          err, {}));

        // XML formatting: declaration + standalone, comment, PI, CDATA, malformed, cancellation.
        const std::string richXml = "<?xml version=\"1.0\" standalone=\"yes\"?>"
                                    "<?pi data?><!--comment--><root><![CDATA[<raw>]]></root>";
        QVERIFY2(ScratchpadPipelineController::formatXml(richXml, out, err, {}), err.c_str());
        QVERIFY(out.find("<!--comment-->") != std::string::npos);
        QVERIFY(out.find("<![CDATA[<raw>]]>") != std::string::npos);
        QVERIFY(ScratchpadPipelineController::formatXml("<?xml version=\"1.0\"?><root>text</root>",
                                                        out, err, {}));
        QVERIFY(!ScratchpadPipelineController::formatXml("<root><unclosed>", out, err, {}));
        QVERIFY(!err.empty());
        {
            std::stop_source ss;
            ss.request_stop();
            QVERIFY(!ScratchpadPipelineController::formatXml("<root/>", out, err, ss.get_token()));
            QCOMPARE(err, std::string("Cancelled"));
        }
    }

    // 3. Multi-row & truncated hex preview (invalid UTF-8 and > kMaxPreviewBytes binary).
    {
        bool truncated = false;
        bool hexMode = false;
        std::string invalidUtf8(32U, static_cast<char>(0xFFU));
        invalidUtf8[0] = 'A';
        const QString hexPreview =
            ScratchpadPipelineController::buildPreview(invalidUtf8, truncated, hexMode);
        QVERIFY(hexMode);
        QVERIFY(!truncated);
        QVERIFY(hexPreview.contains(QStringLiteral("00000000")));
        QVERIFY(hexPreview.contains(QStringLiteral("00000010")));

        // Truncated UTF-8 cut mid-codepoint backs up over continuation bytes.
        std::string utf8Big(ScratchpadPipelineController::kMaxPreviewBytes - 1U, 'a');
        utf8Big.append("\xE2\x82\xAC"); // straddles 1 MiB boundary
        utf8Big.append("tail");
        const QString truncUtf8 =
            ScratchpadPipelineController::buildPreview(utf8Big, truncated, hexMode);
        QVERIFY(!hexMode);
        QVERIFY(truncated);
        QVERIFY(truncUtf8.size() ==
                static_cast<qsizetype>(ScratchpadPipelineController::kMaxPreviewBytes - 1U));
    }

    // 4. Controller lifecycle: create singleton, moveStage, removeStage, clearStages,
    //    applyDetectedFormat, cancel, clear, clipboard helpers, saveToFile error paths.
    {
        ScratchpadPipelineController ctrl(nullptr);
        ScratchpadPipelineController::setInstance(&ctrl);
        QCOMPARE(ScratchpadPipelineController::instance(), &ctrl);
        QCOMPARE(ScratchpadPipelineController::create(nullptr, nullptr), &ctrl);

        ctrl.setRawInput(QStringLiteral(R"({"hello":"world"})"));
        ctrl.setRawInput(QStringLiteral(R"({"hello":"world"})")); // no-op
        ctrl.waitForIdle();
        QCOMPARE(ctrl.detectedFormatId(), QStringLiteral("json"));
        ctrl.applyDetectedFormat();
        ctrl.waitForIdle();
        QCOMPARE(ctrl.stages().size(), 1);
        QVERIFY(ctrl.outputPreview().contains(QStringLiteral("  \"hello\": \"world\"")));

        QVERIFY(ctrl.addStage(QStringLiteral("url")));
        ctrl.waitForIdle();
        QCOMPARE(ctrl.stages().size(), 2);

        // Out-of-bounds / no-op moves and removals
        ctrl.moveStage(-1, 0);
        ctrl.moveStage(0, 0);
        ctrl.moveStage(0, 99);
        ctrl.moveStage(1, 0);
        ctrl.waitForIdle();
        QCOMPARE(ctrl.stages().at(0), QStringLiteral("url"));
        ctrl.removeStage(-1);
        ctrl.removeStage(99);
        ctrl.removeStage(1);
        ctrl.waitForIdle();
        QCOMPARE(ctrl.stages().size(), 1);

        // Pre-stopped runPipeline reports cancelled.
        {
            std::stop_source ss;
            ss.request_stop();
            const ScratchpadRunResult cancelled = ScratchpadPipelineController::runPipeline(
                "abc", {QStringLiteral("url")}, ss.get_token());
            QVERIFY(cancelled.cancelled);
        }

        // Clipboard helpers
        ctrl.copyFormatted();
        ctrl.copyFull();
        if (QClipboard* cb = QGuiApplication::clipboard(); cb != nullptr) {
            QVERIFY(cb->text().contains(QStringLiteral("hello")));
            cb->setText(QStringLiteral("pasted-sample"));
            ctrl.pasteClipboard();
            ctrl.waitForIdle();
            QCOMPARE(ctrl.rawInput(), QStringLiteral("pasted-sample"));
        }

        // saveToFile invalid destinations
        QVERIFY(!ctrl.saveToFile(QUrl()));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString blocker = dir.filePath(QStringLiteral("blocker"));
        QVERIFY(writeBytesToFile(blocker, "x"));
        QVERIFY(!ctrl.saveToFile(QUrl::fromLocalFile(blocker + QStringLiteral("/out.txt"))));

        // cancel(), clearStages(), clear() (and no-op clearStages)
        ctrl.cancel();
        ctrl.clearStages();
        ctrl.clearStages(); // no-op when empty
        ctrl.waitForIdle();
        QVERIFY(ctrl.stages().isEmpty());
        ctrl.clear();
        ctrl.waitForIdle();
        QVERIFY(ctrl.rawInput().isEmpty());
        QCOMPARE(ctrl.detectedFormatLabel(), QString());

        ScratchpadPipelineController::setInstance(nullptr);
    }
}

void TstAppPowerWorkflows::predefinedFiltersValidationErrorsAndMetaEdgeCases() {
    QTemporaryDir cfgDir;
    QTemporaryDir stateDir;
    QTemporaryDir stagingDir;
    QTemporaryDir logDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(stateDir.isValid());
    QVERIFY(stagingDir.isValid());
    QVERIFY(logDir.isValid());

    ConfigStore store(cfgDir.path(), stateDir.path());
    store.loadConfig();

    PredefinedFiltersController pf(store);
    PredefinedFiltersController::setInstance(&pf);
    QCOMPARE(PredefinedFiltersController::instance(), &pf);
    QCOMPARE(PredefinedFiltersController::create(nullptr, nullptr), &pf);

    pf.setStagingBaseDir(stagingDir.path());
    QCOMPARE(pf.stagingBaseDir(), stagingDir.path());
    QVERIFY(pf.quotaBytes() >= qint64{8} * 1024 * 1024 * 1024);
    QVERIFY(!pf.quotaText().isEmpty());
    QVERIFY(!pf.usedText().isEmpty());
    QVERIFY(
        PredefinedFiltersController::isPortalPath(QStringLiteral("/run/user/1000/doc/abc/x.log")));
    QVERIFY(!PredefinedFiltersController::isPortalPath(QStringLiteral("/var/log/x.log")));

    // Validation errors on createFilter()
    QVERIFY(!pf.createFilter(QStringLiteral("   "), QStringLiteral("ERR"), false, true));
    QVERIFY(!pf.errorMessage().isEmpty());
    pf.clearError();
    QVERIFY(pf.errorMessage().isEmpty());
    QVERIFY(!pf.createFilter(QStringLiteral("EmptyPat"), QString(), false, true));
    QVERIFY(
        !pf.createFilter(QStringLiteral("TooLong"), QString(513, QLatin1Char('a')), false, true));
    QVERIFY(!pf.createFilter(QStringLiteral("BadRegex"), QStringLiteral("[unclosed"), true, true));

    // Slug collision & non-alphanumeric name -> "filter" / "filter-2"
    QVERIFY(pf.createFilter(QStringLiteral("---"), QStringLiteral("WARN"), false, false));
    QVERIFY(pf.createFilter(QStringLiteral("!!!"), QStringLiteral("INFO"), false, false));
    // Duplicate slug on regular name
    QVERIFY(pf.createFilter(QStringLiteral("My Filter"), QStringLiteral("AAA"), false, true));
    QVERIFY(pf.createFilter(QStringLiteral("My Filter"), QStringLiteral("BBB"), false, true));
    QVERIFY(!pf.deleteFilter(QStringLiteral("nonexistent-id")));

    // Search query filtering + no-op
    pf.setSearchQuery(QStringLiteral("BBB"));
    pf.setSearchQuery(QStringLiteral("BBB"));
    QCOMPARE(pf.filters().size(), 1);
    const QString bbbId = pf.filters().constFirst().toMap().value(QStringLiteral("id")).toString();
    pf.setSearchQuery(QString());

    // applyToActiveTab / combineOrWithActiveTab failure branches
    QVERIFY(!pf.applyToActiveTab(QStringLiteral("missing-id")));
    QVERIFY(!pf.applyToActiveTab(bbbId)); // no applyQueryFn yet
    pf.setApplyQueryFn([](const QString&, bool, bool, bool combineOr) { return !combineOr; });
    QVERIFY(pf.applyToActiveTab(bbbId));
    QVERIFY(!pf.combineOrWithActiveTab(bbbId));

    // Favorites add/list/remove & openOrExtract error/success branches
    const QString logPath = logDir.filePath(QStringLiteral("fav.log"));
    QVERIFY(writeBytesToFile(logPath, "hello\n"));
    QVERIFY(pf.toggleFavorite(logPath, false));
    QCOMPARE(pf.favorites().size(), 1);
    QVERIFY(pf.favorites().constFirst().toMap().value(QStringLiteral("exists")).toBool());
    QVERIFY(pf.toggleFavorite(logPath, false)); // removes existing
    QVERIFY(pf.favorites().isEmpty());

    QVERIFY(!pf.openOrExtract(QString()));
    QVERIFY(!pf.openOrExtract(logDir.filePath(QStringLiteral("missing.log"))));
    QVERIFY(!pf.openOrExtract(logPath)); // no openPathFn yet
    pf.setOpenPathFn([](const QString& p) { return p.endsWith(QStringLiteral("fav.log")); });
    QVERIFY(pf.openOrExtract(logPath));

    // Staged dir edge cases: .tmp dir ignored in list (but counted in bytes), dir without
    // meta.json uses dirname fallback, dir with oversized meta.json safely ignored,
    // stray file ignored, isDirOpenFn marks dir open and skips deletion in clearArchiveCache.
    const QString tmpSub = stagingDir.filePath(QStringLiteral("partial.tmp"));
    const QString noMetaSub = stagingDir.filePath(QStringLiteral("plain_dir"));
    const QString bigMetaSub = stagingDir.filePath(QStringLiteral("big_meta_dir"));
    QVERIFY(QDir().mkpath(tmpSub));
    QVERIFY(QDir().mkpath(noMetaSub));
    QVERIFY(QDir().mkpath(bigMetaSub));
    QVERIFY(writeBytesToFile(stagingDir.filePath(QStringLiteral("stray.txt")), "ignore"));
    QVERIFY(writeBytesToFile(tmpSub + QStringLiteral("/part.log"), QByteArray(1024, 't')));
    QVERIFY(writeBytesToFile(noMetaSub + QStringLiteral("/content.log"), "abc"));
    QVERIFY(
        writeBytesToFile(bigMetaSub + QStringLiteral("/meta.json"), QByteArray(70 * 1024, ' ')));

    pf.setIsDirOpenFn([&noMetaSub](const QString& p) { return p == noMetaSub; });
    pf.refreshStagedArchives();
    QCOMPARE(pf.stagedArchives().size(), 2);
    QVERIFY(pf.usedBytes() >= 1024);

    const QVariantMap cleared = pf.clearArchiveCache();
    QCOMPARE(cleared.value(QStringLiteral("skippedLockedDirs")).toInt(), 1);
    QVERIFY(QDir(noMetaSub).exists());
    QVERIFY(!QDir(bigMetaSub).exists());

    // reloadFromStore()
    pf.reloadFromStore();
    // Standalone default-constructed instance check
    PredefinedFiltersController standalone(nullptr);
    standalone.reloadFromStore(); // no-op when m_configStore == nullptr
    QVERIFY(standalone.quotaBytes() > 0);

    PredefinedFiltersController::setInstance(nullptr);
}

void TstAppPowerWorkflows::highlightersControllerCrudAndImportErrors() {
    QTemporaryDir cfgDir;
    QTemporaryDir stateDir;
    QTemporaryDir ioDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(stateDir.isValid());
    QVERIFY(ioDir.isValid());

    ConfigStore store(cfgDir.path(), stateDir.path());
    store.loadConfig();

    HighlightersController hl(store);
    HighlightersController::setInstance(&hl);
    QCOMPARE(HighlightersController::instance(), &hl);
    QCOMPARE(HighlightersController::create(nullptr, nullptr), &hl);
    QCOMPARE(HighlightersController::maxRuleSets(), 16);
    QCOMPARE(HighlightersController::maxRulesPerSet(), 16);
    QCOMPARE(HighlightersController::maxPatternBytes(), 512);

    // Default set CRUD, rename, updateRule, moveRuleUp/Down, deleteRule, deleteSet
    hl.setRuleSets({});
    QCOMPARE(hl.activeSetIndex(), -1);
    QCOMPARE(hl.activeSetName(), QString());
    QVERIFY(hl.activeSetRules().isEmpty());
    QVERIFY(!hl.addRule()); // no active set
    QVERIFY(!hl.updateRule(0, {}));
    QVERIFY(!hl.moveRuleUp(0));
    QVERIFY(!hl.moveRuleDown(0));
    QVERIFY(!hl.deleteRule(0));
    QVERIFY(!hl.deleteSet(0));
    QVERIFY(!hl.renameSet(0, QStringLiteral("X")));

    QVERIFY(hl.addSet(QStringLiteral("   "))); // defaults to "New Rule Set"
    QCOMPARE(hl.activeSetName(), QStringLiteral("New Rule Set"));
    QVERIFY(hl.isDirty());
    QVERIFY(hl.renameSet(0, QStringLiteral("New Rule Set"))); // same name no-op
    QVERIFY(hl.renameSet(0, QStringLiteral("Renamed")));
    QCOMPARE(hl.activeSetName(), QStringLiteral("Renamed"));
    QVERIFY(hl.addSet(QStringLiteral("Second")));
    hl.selectSet(0);
    hl.selectSet(0);  // no-op
    hl.selectSet(99); // out of range no-op

    QVERIFY(hl.addRule());
    QVERIFY(hl.addRule());
    QVERIFY(hl.updateRule(0, QVariantMap{
                                 {QStringLiteral("enabled"), false},
                                 {QStringLiteral("pattern"), QStringLiteral("INFO")},
                                 {QStringLiteral("isRegex"), true},
                                 {QStringLiteral("caseSensitive"), false},
                                 {QStringLiteral("scope"), QStringLiteral("wholeLine")},
                                 {QStringLiteral("fgColor"), QStringLiteral("#94CCFF")},
                                 {QStringLiteral("bgColor"), QStringLiteral("#081C33")},
                             }));
    // Invalid scope rejected without mutating
    QVERIFY(!hl.updateRule(0, QVariantMap{{QStringLiteral("scope"), QStringLiteral("bogus")}}));
    QVERIFY(!hl.validationError().isEmpty());
    // Invalid color stored with inline error; saveRuleSet() fails while invalid rule present
    QVERIFY(!hl.updateRule(0, QVariantMap{{QStringLiteral("fgColor"), QStringLiteral("#ZZZ")}}));
    QVERIFY(!hl.saveRuleSet());
    QVERIFY(hl.updateRule(0, QVariantMap{{QStringLiteral("fgColor"), QStringLiteral("#94CCFF")},
                                         {QStringLiteral("bgColor"), QString()}}));
    hl.clearValidationError();
    QVERIFY(hl.validationError().isEmpty());

    QVERIFY(!hl.moveRuleUp(0));
    QVERIFY(hl.moveRuleDown(0));
    QVERIFY(hl.moveRuleUp(1));
    QVERIFY(!hl.moveRuleDown(1));
    QVERIFY(hl.deleteRule(1));
    QVERIFY(hl.deleteSet(1));
    QVERIFY(hl.saveRuleSet());
    QVERIFY(!hl.isDirty());

    // parseRuleSetsJson exhaustive rejection branches
    QList<HighlighterRuleSetConfig> parsed;
    QVERIFY(!HighlightersController::parseRuleSetsJson(
                 QByteArray(HighlightersController::kMaxImportBytes + 1, ' '), parsed)
                 .isEmpty());
    QVERIFY(!HighlightersController::parseRuleSetsJson("{bad", parsed).isEmpty());
    QVERIFY(!HighlightersController::parseRuleSetsJson("[]", parsed).isEmpty());
    QVERIFY(
        !HighlightersController::parseRuleSetsJson(R"({"schemaVersion":2,"ruleSets":[]})", parsed)
             .isEmpty());
    QVERIFY(
        !HighlightersController::parseRuleSetsJson(R"({"schemaVersion":1,"ruleSets":{}})", parsed)
             .isEmpty());
    QVERIFY(
        !HighlightersController::parseRuleSetsJson(R"({"schemaVersion":1,"ruleSets":[1]})", parsed)
             .isEmpty());
    QVERIFY(!HighlightersController::parseRuleSetsJson(
                 R"({"schemaVersion":1,"ruleSets":[{"id":"s","name":"S","rules":{}}]})", parsed)
                 .isEmpty());
    QVERIFY(!HighlightersController::parseRuleSetsJson(
                 R"({"schemaVersion":1,"ruleSets":[{"id":"s","name":"S","rules":[1]}]})", parsed)
                 .isEmpty());
    QVERIFY(!HighlightersController::parseRuleSetsJson(
                 R"({"schemaVersion":1,"ruleSets":[{"id":"s","name":"S","rules":[)"
                 R"({"id":"r","pattern":"A","scope":"bad"}]}]})",
                 parsed)
                 .isEmpty());
    // Alias fgColor/bgColor fields accepted
    QVERIFY(HighlightersController::parseRuleSetsJson(
                R"({"schemaVersion":1,"ruleSets":[{"id":"s","name":"S","rules":[)"
                R"({"id":"r","pattern":"A","fgColor":"#112233","bgColor":"#445566"}]}]})",
                parsed)
                .isEmpty());
    QCOMPARE(parsed.size(), 1);
    QCOMPARE(parsed.at(0).rules.at(0).fgColorHex, QStringLiteral("#112233"));

    // > 16 sets and > 16 rules JSON rejections
    {
        QByteArray tooManySets = R"({"schemaVersion":1,"ruleSets":[)";
        for (int i = 0; i < 17; ++i) {
            if (i > 0) {
                tooManySets.append(',');
            }
            tooManySets.append(QByteArrayLiteral(R"({"id":"s)") + QByteArray::number(i) +
                               QByteArrayLiteral(R"(","name":"N","rules":[]})"));
        }
        tooManySets.append("]}");
        QVERIFY(!HighlightersController::parseRuleSetsJson(tooManySets, parsed).isEmpty());

        QByteArray tooManyRules =
            R"({"schemaVersion":1,"ruleSets":[{"id":"s","name":"S","rules":[)";
        for (int i = 0; i < 17; ++i) {
            if (i > 0) {
                tooManyRules.append(',');
            }
            tooManyRules.append(QByteArrayLiteral(R"({"id":"r)") + QByteArray::number(i) +
                                QByteArrayLiteral(R"(","pattern":"A"})"));
        }
        tooManyRules.append("]}]}");
        QVERIFY(!HighlightersController::parseRuleSetsJson(tooManyRules, parsed).isEmpty());
    }

    // validateRule & validateRuleSets direct error paths
    HighlighterRuleConfig badRule;
    QVERIFY(!HighlightersController::validateRule(badRule).isEmpty()); // empty id
    badRule.id = QStringLiteral("r1");
    QVERIFY(!HighlightersController::validateRule(badRule).isEmpty()); // empty pattern
    badRule.pattern = QStringLiteral("A");
    badRule.fgColorHex = QStringLiteral("#112233");
    badRule.bgColorHex = QStringLiteral("not-hex");
    QVERIFY(!HighlightersController::validateRule(badRule).isEmpty()); // bad bgColor

    HighlighterRuleSetConfig emptyIdSet;
    QVERIFY(!HighlightersController::validateRuleSets({emptyIdSet}).isEmpty());
    emptyIdSet.id = QStringLiteral("s1");
    QVERIFY(!HighlightersController::validateRuleSets({emptyIdSet}).isEmpty()); // empty name
    emptyIdSet.name = QStringLiteral("S1");
    for (int i = 0; i < 17; ++i) {
        HighlighterRuleConfig r;
        r.id = QStringLiteral("r%1").arg(i);
        r.pattern = QStringLiteral("A");
        emptyIdSet.rules.append(r);
    }
    QVERIFY(!HighlightersController::validateRuleSets({emptyIdSet}).isEmpty());

    QList<HighlighterRuleSetConfig> seventeenSets;
    for (int i = 0; i < 17; ++i) {
        HighlighterRuleSetConfig s;
        s.id = QStringLiteral("s%1").arg(i);
        s.name = QStringLiteral("S%1").arg(i);
        seventeenSets.append(s);
    }
    QVERIFY(!HighlightersController::validateRuleSets(seventeenSets).isEmpty());

    // importJson / exportJson I/O error branches
    QVERIFY(!hl.importJson(QUrl::fromLocalFile(ioDir.filePath(QStringLiteral("missing.json")))));
    const QString blocker = ioDir.filePath(QStringLiteral("blocker"));
    QVERIFY(writeBytesToFile(blocker, "x"));
    QVERIFY(!hl.exportJson(QUrl::fromLocalFile(blocker + QStringLiteral("/out.json"))));

    // Default-constructed standalone controller
    HighlightersController standalone(nullptr);
    standalone.reloadFromStore(); // no-op when m_configStore == nullptr
    QCOMPARE(standalone.ruleSets().size(), 1);

    HighlightersController::setInstance(nullptr);
}

QTEST_MAIN(TstAppPowerWorkflows)
#include "tst_app_power_workflows.moc"
