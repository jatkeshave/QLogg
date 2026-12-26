// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QJSEngine>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <cstddef>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

namespace qlogg::app {

// Result of one pipeline run (exposed for tests).
struct ScratchpadRunResult {
    std::string output;      // latest valid stage output (stage k - 1 on error)
    int completedStages = 0; // number of stages that succeeded
    int errorStageIndex = -1;
    std::string errorMessage;
    bool cancelled = false;
};

// Screen 3 controller: cancellable worker-thread chained decoder pipeline.
// Stage ids: "json", "xml", "base64", "url", "hex", "jwt", "html", "timestamp", "gzip".
class ScratchpadPipelineController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString rawInput READ rawInput WRITE setRawInput NOTIFY rawInputChanged)
    // Ordered stage ids.
    Q_PROPERTY(QStringList stages READ stages NOTIFY stagesChanged)
    // [{ id, label }] for all 9 decoders.
    Q_PROPERTY(QVariantList availableDecoders READ availableDecoders CONSTANT)
    Q_PROPERTY(int maxStages READ maxStages CONSTANT)
    Q_PROPERTY(QString outputPreview READ outputPreview NOTIFY outputChanged)
    Q_PROPERTY(bool isPreviewTruncated READ isPreviewTruncated NOTIFY outputChanged)
    Q_PROPERTY(bool isHexPreview READ isHexPreview NOTIFY outputChanged)
    Q_PROPERTY(qint64 outputBytes READ outputBytes NOTIFY outputChanged)
    Q_PROPERTY(bool running READ isRunning NOTIFY runningChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorChanged)
    Q_PROPERTY(int errorStageIndex READ errorStageIndex NOTIFY errorChanged)
    Q_PROPERTY(QString detectedFormatId READ detectedFormatId NOTIFY detectedFormatChanged)
    Q_PROPERTY(QString detectedFormatLabel READ detectedFormatLabel NOTIFY detectedFormatChanged)

public:
    static constexpr int kMaxStages = 16;
    static constexpr std::size_t kMaxStageBytes = 16U * 1024U * 1024U;
    static constexpr std::size_t kMaxPreviewBytes = 1024U * 1024U;

    // No default argument: Qt 6.8 QML_SINGLETON ignores create() if default-constructible.
    explicit ScratchpadPipelineController(QObject* parent);
    ~ScratchpadPipelineController() override;

    ScratchpadPipelineController(const ScratchpadPipelineController&) = delete;
    ScratchpadPipelineController& operator=(const ScratchpadPipelineController&) = delete;
    ScratchpadPipelineController(ScratchpadPipelineController&&) = delete;
    ScratchpadPipelineController& operator=(ScratchpadPipelineController&&) = delete;

    static void setInstance(ScratchpadPipelineController* instance);
    static ScratchpadPipelineController* instance() noexcept {
        return s_instance;
    }
    static ScratchpadPipelineController* create(QQmlEngine* qmlEngine, QJSEngine* jsEngine);

    QString rawInput() const {
        return m_rawInput;
    }
    void setRawInput(const QString& text);
    QStringList stages() const {
        return m_stages;
    }
    static QVariantList availableDecoders();
    static int maxStages() noexcept {
        return kMaxStages;
    }
    QString outputPreview() const {
        return m_outputPreview;
    }
    bool isPreviewTruncated() const noexcept {
        return m_previewTruncated;
    }
    bool isHexPreview() const noexcept {
        return m_hexPreview;
    }
    qint64 outputBytes() const noexcept {
        return static_cast<qint64>(m_fullOutput.size());
    }
    bool isRunning() const noexcept {
        return m_running;
    }
    QString errorMessage() const {
        return m_errorMessage;
    }
    int errorStageIndex() const noexcept {
        return m_errorStageIndex;
    }
    QString detectedFormatId() const {
        return m_detectedFormatId;
    }
    QString detectedFormatLabel() const;
    const std::string& fullOutput() const noexcept {
        return m_fullOutput;
    }

    Q_INVOKABLE bool addStage(const QString& decoderId);
    Q_INVOKABLE void removeStage(int index);
    Q_INVOKABLE void moveStage(int from, int to);
    Q_INVOKABLE void clearStages();
    Q_INVOKABLE void applyDetectedFormat();
    Q_INVOKABLE void run();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clear();
    Q_INVOKABLE void sendSelection(const QString& text);
    Q_INVOKABLE void pasteClipboard();
    Q_INVOKABLE void copyFormatted();
    Q_INVOKABLE void copyFull();
    Q_INVOKABLE bool saveToFile(const QUrl& fileUrl);
    Q_INVOKABLE bool openAsTab();

    // Synchronous pipeline evaluation (used by worker thread and tests). Retains only the raw
    // input and the latest valid stage buffer.
    static ScratchpadRunResult runPipeline(const std::string& rawInput, const QStringList& stages,
                                           std::stop_token stopToken);
    // Applies a single stage. Returns false and sets error on failure.
    static bool applyStage(const QString& decoderId, std::string_view input, std::string& output,
                           std::string& error, std::stop_token stopToken);
    // XML pretty-printer with depth/attribute/entity/DTD limits.
    static bool formatXml(std::string_view input, std::string& output, std::string& error,
                          std::stop_token stopToken);
    // Builds UI preview; returns true if truncated. hexMode set when NUL/invalid UTF-8.
    static QString buildPreview(const std::string& output, bool& truncated, bool& hexMode);
    static QString decoderLabel(const QString& decoderId);
    static bool isKnownDecoder(const QString& decoderId);

    // Blocks until the current worker run finishes (tests).
    void waitForIdle();

signals:
    void rawInputChanged();
    void stagesChanged();
    void outputChanged();
    void runningChanged();
    void errorChanged();
    void detectedFormatChanged();
    void openAsTabRequested(const QString& path);

private:
    void scheduleRun();
    void detectFormat();
    void applyResult(ScratchpadRunResult result, quint64 generation);
    void stopWorker();

    static ScratchpadPipelineController* s_instance;

    QString m_rawInput;
    QStringList m_stages;
    std::string m_fullOutput;
    QString m_outputPreview;
    bool m_previewTruncated = false;
    bool m_hexPreview = false;
    bool m_running = false;
    QString m_errorMessage;
    int m_errorStageIndex = -1;
    QString m_detectedFormatId;
    quint64 m_generation = 0;
    std::jthread m_worker;
};

} // namespace qlogg::app
