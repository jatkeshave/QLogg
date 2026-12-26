// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"
#include "DiagnosticsReporter.h"
#include "HighlightersController.h"
#include "PredefinedFiltersController.h"
#include "PreferencesController.h"
#include "ScratchpadPipelineController.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QJSEngine>
#include <QObject>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QString>
#include <QTemporaryDir>
#include <QUrl>
#include <QtQuickTest/quicktest.h>

#include <memory>

#if defined(__SANITIZE_THREAD__)
#define QLOGG_TSAN_ENABLED 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define QLOGG_TSAN_ENABLED 1
#endif
#endif

#if defined(QLOGG_TSAN_ENABLED)
extern "C" const char* __tsan_default_suppressions();
extern "C" const char* __tsan_default_suppressions() {
    // Prebuilt Qt 6.8 shared libraries and GLib are not TSan-instrumented, so TSan cannot observe
    // internal synchronization inside QQmlThread and Qt Quick's internal software-rasterizer
    // thread pool. Keep libQt6Core and libglib synchronization interceptors active (never use
    // called_from_lib on them) so QMetaObject::invokeMethod remains properly synchronized.
    return "called_from_lib:libQt6Gui.so.6\n"
           "called_from_lib:libQt6Qml.so.6\n"
           "called_from_lib:libQt6Quick.so.6\n"
           "called_from_lib:libQt6QuickTemplates2.so.6\n"
           "race:libQt6Core.so.6\n"
           "race:libglib-2.0.so.0\n";
}
#endif

class QmlTestSetup : public QObject {
    Q_OBJECT

    Q_PROPERTY(QUrl sampleLogUrl READ sampleLogUrl CONSTANT)
    Q_PROPERTY(QString sampleLogPath READ sampleLogPath CONSTANT)

public:
    QmlTestSetup() = default;
    ~QmlTestSetup() override {
        teardown();
    }

    QmlTestSetup(const QmlTestSetup&) = delete;
    QmlTestSetup& operator=(const QmlTestSetup&) = delete;
    QmlTestSetup(QmlTestSetup&&) = delete;
    QmlTestSetup& operator=(QmlTestSetup&&) = delete;

    QUrl sampleLogUrl() const {
        return QUrl::fromLocalFile(m_sampleLogPath);
    }

    QString sampleLogPath() const {
        return m_sampleLogPath;
    }

public slots:
    void applicationAvailable() {
        QCoreApplication::setApplicationName(QStringLiteral("qlogg"));
        QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));
        QCoreApplication::setOrganizationName(QStringLiteral("QLogg"));
        QCoreApplication::setOrganizationDomain(QStringLiteral("io.github.jatkeshave"));
        QGuiApplication::setDesktopFileName(QStringLiteral("io.github.jatkeshave.QLogg"));
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        configureIsolatedXdgDirs();
        writeSampleLogFile();

        m_appController = std::make_unique<qlogg::app::ApplicationController>(nullptr);
        qlogg::app::ApplicationController::setInstance(m_appController.get());
        qlogg::app::PreferencesController::setInstance(m_appController->preferencesController());
        qlogg::app::HighlightersController::setInstance(m_appController->highlightersController());
        qlogg::app::ScratchpadPipelineController::setInstance(
            m_appController->scratchpadController());
        qlogg::app::PredefinedFiltersController::setInstance(
            m_appController->predefinedFiltersController());

        m_diagnosticsReporter = std::make_unique<qlogg::app::DiagnosticsReporter>(
            m_appController->chunkCache(), m_appController->configStore());
        m_diagnosticsReporter->setPortalStateProbe(
            [this]() { return m_appController != nullptr && m_appController->hasAnyPortalTab(); });
        m_diagnosticsReporter->refresh();
        qlogg::app::DiagnosticsReporter::setInstance(m_diagnosticsReporter.get());
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        if (engine == nullptr) {
            return;
        }
        engine->addImportPath(QStringLiteral(QLOGG_QML_IMPORT_DIR));
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        QJSEngine::setObjectOwnership(this, QJSEngine::CppOwnership);
        engine->rootContext()->setContextProperty(QStringLiteral("qloggTestSetup"), this);
    }

    void cleanupTestCase() {
        teardown();
    }

private:
    void configureIsolatedXdgDirs() {
        if (m_envConfigured || !m_tempDir.isValid()) {
            return;
        }

        const QString configDir = m_tempDir.filePath(QStringLiteral("config"));
        const QString cacheDir = m_tempDir.filePath(QStringLiteral("cache"));
        const QString stateDir = m_tempDir.filePath(QStringLiteral("state"));
        QDir().mkpath(configDir);
        QDir().mkpath(cacheDir);
        QDir().mkpath(stateDir);

        m_hadConfigHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
        m_hadCacheHome = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
        m_hadStateHome = qEnvironmentVariableIsSet("XDG_STATE_HOME");
        m_prevConfigHome = qgetenv("XDG_CONFIG_HOME");
        m_prevCacheHome = qgetenv("XDG_CACHE_HOME");
        m_prevStateHome = qgetenv("XDG_STATE_HOME");

        qputenv("XDG_CONFIG_HOME", configDir.toUtf8());
        qputenv("XDG_CACHE_HOME", cacheDir.toUtf8());
        qputenv("XDG_STATE_HOME", stateDir.toUtf8());
        m_envConfigured = true;
    }

    void restoreXdgDirs() {
        if (!m_envConfigured) {
            return;
        }
        if (m_hadConfigHome) {
            qputenv("XDG_CONFIG_HOME", m_prevConfigHome);
        } else {
            qunsetenv("XDG_CONFIG_HOME");
        }
        if (m_hadCacheHome) {
            qputenv("XDG_CACHE_HOME", m_prevCacheHome);
        } else {
            qunsetenv("XDG_CACHE_HOME");
        }
        if (m_hadStateHome) {
            qputenv("XDG_STATE_HOME", m_prevStateHome);
        } else {
            qunsetenv("XDG_STATE_HOME");
        }
        m_envConfigured = false;
    }

    void writeSampleLogFile() {
        if (!m_tempDir.isValid()) {
            return;
        }
        m_sampleLogPath = m_tempDir.filePath(QStringLiteral("sample.log"));
        QFile file(m_sampleLogPath);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            static constexpr const char kSampleLog[] =
                "2026-12-20T10:00:00Z INFO  [auth] Service started\n"
                "2026-12-20T10:00:01Z ERROR [db] Connection refused to primary\n"
                "2026-12-20T10:00:02Z WARN  [cache] High eviction rate\n"
                "2026-12-20T10:00:03Z ERROR [worker] Request timeout after 30s\n"
                "2026-12-20T10:00:04Z FATAL [kernel] Out of memory killer invoked\n"
                "2026-12-20T10:00:05Z DEBUG [http] GET /healthz 200 OK\n";
            file.write(kSampleLog, static_cast<qint64>(sizeof(kSampleLog) - 1U));
            file.close();
        }
    }

    void teardown() {
        if (m_appController != nullptr) {
            while (m_appController->tabCount() > 0) {
                m_appController->closeTab(0);
            }
            if (auto* scratch = m_appController->scratchpadController(); scratch != nullptr) {
                scratch->waitForIdle();
            }
            if (QCoreApplication::instance() != nullptr) {
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            }
        }

        qlogg::app::DiagnosticsReporter::setInstance(nullptr);
        qlogg::app::PredefinedFiltersController::setInstance(nullptr);
        qlogg::app::ScratchpadPipelineController::setInstance(nullptr);
        qlogg::app::HighlightersController::setInstance(nullptr);
        qlogg::app::PreferencesController::setInstance(nullptr);
        qlogg::app::ApplicationController::setInstance(nullptr);

        m_diagnosticsReporter.reset();
        m_appController.reset();

        if (QCoreApplication::instance() != nullptr) {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }

        restoreXdgDirs();
    }

    QTemporaryDir m_tempDir;
    QString m_sampleLogPath;
    QByteArray m_prevConfigHome;
    QByteArray m_prevCacheHome;
    QByteArray m_prevStateHome;
    bool m_hadConfigHome = false;
    bool m_hadCacheHome = false;
    bool m_hadStateHome = false;
    bool m_envConfigured = false;

    std::unique_ptr<qlogg::app::ApplicationController> m_appController;
    std::unique_ptr<qlogg::app::DiagnosticsReporter> m_diagnosticsReporter;
};

QUICK_TEST_MAIN_WITH_SETUP(tst_qml_ui, QmlTestSetup)

#include "tst_qml_ui.moc"
