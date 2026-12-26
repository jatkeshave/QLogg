// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"
#include "LoggingCategories.h"
#include "SingleInstanceService.h"

#include "qlogg/core/StdinSpooler.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QSysInfo>
#include <QTextStream>
#include <QUrl>

#include <cstdlib>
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

void printDiagnostics(QTextStream& out) {
    out << "QLogg Diagnostics (Phase 1)\n";
    out << "App Version: " << QCoreApplication::applicationVersion() << '\n';
    out << "Qt Compile Version: " << QStringLiteral(QT_VERSION_STR) << '\n';
    out << "Qt Runtime Version: " << QString::fromLatin1(qVersion()) << '\n';
    out << "QPA Platform: " << QGuiApplication::platformName() << '\n';
    out << "Build ABI: " << QSysInfo::buildAbi() << '\n';
    out << "CPU Architecture: " << QSysInfo::currentCpuArchitecture() << '\n';
    out << "Kernel: " << QSysInfo::kernelType() << ' ' << QSysInfo::kernelVersion() << '\n';
    out << "Search Engine: PCRE2-JIT (Vectorscan Phase 2)\n";
    out << "Flatpak Info Present: "
        << (QFileInfo::exists(QStringLiteral("/.flatpak-info")) ? "yes" : "no") << '\n';
    out.flush();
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
        printDiagnostics(out);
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

    const bool skipIpc = parser.isSet(newWindowOption) || stdinMode;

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

    loadBundledFontsAndCjkFallbacks();

    qlogg::app::ApplicationController appController;
    qlogg::app::ApplicationController::setInstance(&appController);

    if (!skipIpc) {
        QObject::connect(&ipcService, &qlogg::app::SingleInstanceService::openFilesRequested,
                         &appController, &qlogg::app::ApplicationController::handleIpcOpenFiles);
    }

    QQmlApplicationEngine engine;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        []() { QCoreApplication::exit(1); }, Qt::QueuedConnection);

    engine.loadFromModule(QStringLiteral("QLogg.Ui"), QStringLiteral("Main"));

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
    ipcService.stopListening();
    qlogg::app::ApplicationController::setInstance(nullptr);
    return rc;
}
