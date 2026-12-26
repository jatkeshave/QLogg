// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"
#include "ConfigStore.h"
#include "DiagnosticsReporter.h"
#include "HighlightersController.h"
#include "LoggingCategories.h"
#include "PredefinedFiltersController.h"
#include "PreferencesController.h"
#include "ScratchpadPipelineController.h"
#include "SingleInstanceService.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/StagingDir.h"
#include "qlogg/core/StdinSpooler.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QTextStream>
#include <QUrl>
#include <QWindow>

#include <string_view>

namespace {

bool isDiagnosticsInvocation(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--diagnostics") {
            return true;
        }
    }
    return false;
}

void loadBundledFontsAndCjkFallbacks() {
    static constexpr const char* kFontFiles[] = {
        ":/qt/qml/QLogg/Ui/assets/fonts/SpaceGrotesk-SemiBold.ttf",
        ":/qt/qml/QLogg/Ui/assets/fonts/SpaceGrotesk-Bold.ttf",
        ":/qt/qml/QLogg/Ui/assets/fonts/Inter-Regular.ttf",
        ":/qt/qml/QLogg/Ui/assets/fonts/Inter-Medium.ttf",
        ":/qt/qml/QLogg/Ui/assets/fonts/Inter-SemiBold.ttf",
        ":/qt/qml/QLogg/Ui/assets/fonts/JetBrainsMono-Regular.ttf",
        ":/qt/qml/QLogg/Ui/assets/fonts/JetBrainsMono-Medium.ttf",
    };

    for (const char* path : kFontFiles) {
        const QString fontPath = QString::fromLatin1(path);
        if (QFontDatabase::addApplicationFont(fontPath) < 0) {
            qCDebug(lcUi) << "Bundled font not present or failed to load:" << fontPath;
        }
    }

    QFont::insertSubstitutions(
        QStringLiteral("JetBrains Mono"),
        {QStringLiteral("Noto Sans Mono CJK SC"), QStringLiteral("Noto Sans CJK SC")});
    QFont::insertSubstitutions(QStringLiteral("Inter"), {QStringLiteral("Noto Sans CJK SC")});
    QFont::insertSubstitutions(QStringLiteral("Space Grotesk"),
                               {QStringLiteral("Noto Sans CJK SC")});
}

} // namespace

int main(int argc, char* argv[]) {
    if (isDiagnosticsInvocation(argc, argv) && qEnvironmentVariableIsEmpty("DISPLAY") &&
        qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") &&
        qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("qlogg"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("io.github.jatkeshave"));
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.jatkeshave.QLogg"));

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Read-only Linux Material 3 large log viewer"));
    const QCommandLineOption versionOption = parser.addVersionOption();
    const QCommandLineOption helpOption = parser.addHelpOption();
    const QCommandLineOption newWindowOption(
        QStringLiteral("new-window"),
        QStringLiteral("Open a new independent QLogg window instead of reusing the existing one."));
    const QCommandLineOption diagnosticsOption(
        QStringLiteral("diagnostics"),
        QStringLiteral("Print build and Qt runtime diagnostics to stdout and exit."));
    parser.addOption(newWindowOption);
    parser.addOption(diagnosticsOption);
    parser.addPositionalArgument(QStringLiteral("files"),
                                 QStringLiteral("Log files to open, or '-' to read from stdin."),
                                 QStringLiteral("[file... | -]"));

    QTextStream out(stdout);
    QTextStream err(stderr);

    if (!parser.parse(QCoreApplication::arguments())) {
        err << parser.errorText() << '\n';
        err.flush();
        return 2;
    }

    if (parser.isSet(helpOption)) {
        out << parser.helpText();
        out.flush();
        return 0;
    }

    if (parser.isSet(versionOption)) {
        out << QStringLiteral("QLogg ") << QCoreApplication::applicationVersion() << '\n';
        out.flush();
        return 0;
    }

    if (parser.isSet(diagnosticsOption)) {
        qlogg::core::ChunkCacheCoordinator diagCache;
        qlogg::app::ConfigStore diagConfig;
        diagConfig.loadConfig();
        qlogg::app::DiagnosticsReporter reporter(diagCache, diagConfig);
        out << reporter.formatPlainText();
        out.flush();
        return 0;
    }

    const QStringList positional = parser.positionalArguments();
    const bool stdinMode = positional.contains(QStringLiteral("-"));
    if (stdinMode && positional.size() > 1) {
        err << QStringLiteral("Error: '-' (stdin) cannot be combined with file paths.\n");
        err.flush();
        return 2;
    }

    if (stdinMode && qlogg::core::StdinSpooler::isInteractiveTty()) {
        err << QStringLiteral("Error: refusing to read log data from an interactive terminal.\n");
        err.flush();
        return qlogg::core::StdinSpooler::kTtyExitCode;
    }

    const bool newWindowMode = parser.isSet(newWindowOption);
    const bool skipIpc = newWindowMode || stdinMode;

    qlogg::app::SingleInstanceService ipcService;
    if (!skipIpc) {
        if (!ipcService.startListening()) {
            if (ipcService.tryForwardOpenFiles(positional)) {
                return 0;
            }
            err << QStringLiteral("Warning: failed to contact existing QLogg instance; "
                                  "continuing in standalone window.\n");
            err.flush();
        }
    }

    static_cast<void>(qlogg::core::StagingDir::cleanupOrphans());
    loadBundledFontsAndCjkFallbacks();

    qlogg::app::ApplicationController appController(nullptr);
    qlogg::app::ApplicationController::setInstance(&appController);
    qlogg::app::PreferencesController::setInstance(appController.preferencesController());
    qlogg::app::HighlightersController::setInstance(appController.highlightersController());
    qlogg::app::ScratchpadPipelineController::setInstance(appController.scratchpadController());
    qlogg::app::PredefinedFiltersController::setInstance(
        appController.predefinedFiltersController());

    qlogg::app::DiagnosticsReporter diagnosticsReporter(appController.chunkCache(),
                                                        appController.configStore());
    diagnosticsReporter.setPortalStateProbe(
        [&appController]() { return appController.hasAnyPortalTab(); });
    diagnosticsReporter.refresh();
    qlogg::app::DiagnosticsReporter::setInstance(&diagnosticsReporter);

    if (!skipIpc) {
        QObject::connect(&ipcService, &qlogg::app::SingleInstanceService::openFilesRequested,
                         &appController, &qlogg::app::ApplicationController::handleIpcOpenFiles);
    }

    bool sessionFlushed = false;
    auto flushSessionOnce = [&]() {
        if (!sessionFlushed && !stdinMode && !newWindowMode) {
            appController.saveSession();
            sessionFlushed = true;
        }
    };
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, flushSessionOnce);

    QQmlApplicationEngine engine;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        []() { QCoreApplication::exit(1); }, Qt::QueuedConnection);

    engine.loadFromModule(QStringLiteral("QLogg.Ui"), QStringLiteral("Main"));

    if (!stdinMode && !newWindowMode) {
        const auto& savedSession = appController.sessionState();
        for (QObject* rootObj : engine.rootObjects()) {
            if (auto* win = qobject_cast<QWindow*>(rootObj); win != nullptr) {
                win->resize(savedSession.windowWidth, savedSession.windowHeight);
                if (savedSession.maximized) {
                    win->setWindowState(Qt::WindowMaximized);
                }
                break;
            }
        }
        appController.restoreSession();
    }

    if (stdinMode) {
        appController.openStdinTab();
    } else if (!positional.isEmpty()) {
        QList<QUrl> urls;
        urls.reserve(positional.size());
        for (const QString& path : positional) {
            urls.append(QUrl::fromLocalFile(path));
        }
        appController.openFiles(urls);
    }

    const int rc = app.exec();
    flushSessionOnce();
    ipcService.stopListening();
    qlogg::app::DiagnosticsReporter::setInstance(nullptr);
    qlogg::app::PredefinedFiltersController::setInstance(nullptr);
    qlogg::app::ScratchpadPipelineController::setInstance(nullptr);
    qlogg::app::HighlightersController::setInstance(nullptr);
    qlogg::app::PreferencesController::setInstance(nullptr);
    qlogg::app::ApplicationController::setInstance(nullptr);
    return rc;
}
