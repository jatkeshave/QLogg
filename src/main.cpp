// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QSysInfo>
#include <QTextStream>

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("QLogg"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("io.github.jatkeshave"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Read-only Linux Material 3 large log viewer (Phase 0 bootstrap)"));
    const QCommandLineOption versionOption = parser.addVersionOption();
    const QCommandLineOption helpOption = parser.addHelpOption();
    const QCommandLineOption diagnosticsOption(
        QStringLiteral("diagnostics"),
        QStringLiteral("Print build and Qt runtime diagnostics to stdout and exit."));
    parser.addOption(diagnosticsOption);

    QTextStream out(stdout);
    QTextStream err(stderr);

    if (!parser.parse(QCoreApplication::arguments())) {
        err << parser.errorText() << '\n';
        return 2;
    }

    if (parser.isSet(helpOption)) {
        out << parser.helpText();
        return 0;
    }

    if (parser.isSet(versionOption)) {
        out << QCoreApplication::applicationName() << ' ' << QCoreApplication::applicationVersion()
            << '\n';
        return 0;
    }

    if (parser.isSet(diagnosticsOption)) {
        out << "QLogg Diagnostics (Phase 0 bootstrap)\n";
        out << "App Version: " << QCoreApplication::applicationVersion() << '\n';
        out << "Qt Compile Version: " << QStringLiteral(QT_VERSION_STR) << '\n';
        out << "Qt Runtime Version: " << QString::fromLatin1(qVersion()) << '\n';
        out << "Build ABI: " << QSysInfo::buildAbi() << '\n';
        out << "CPU Architecture: " << QSysInfo::currentCpuArchitecture() << '\n';
        out << "Kernel: " << QSysInfo::kernelType() << ' ' << QSysInfo::kernelVersion() << '\n';
        out.flush();
        return 0;
    }

    out << QCoreApplication::applicationName() << ' ' << QCoreApplication::applicationVersion()
        << " (Phase 0 bootstrap)\n";
    out.flush();
    return 0;
}
