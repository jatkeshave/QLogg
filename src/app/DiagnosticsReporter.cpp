// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "DiagnosticsReporter.h"

#include "ConfigStore.h"
#include "LogTabController.h"

#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/StagingDir.h"
#include "qlogg/core/VectorscanSearchBackend.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStringList>
#include <QSysInfo>
#include <QTextStream>
#include <pcre2.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

namespace qlogg::app {

namespace {

[[nodiscard]] std::uint64_t computeDirectoryUsageBytes(const std::filesystem::path& root) {
    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || ec) {
        return 0ULL;
    }
    std::uint64_t total = 0ULL;
    for (std::filesystem::recursive_directory_iterator
             it(root, std::filesystem::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (it->is_regular_file(fileEc) && !fileEc) {
            const auto sz = it->file_size(fileEc);
            if (!fileEc) {
                total += static_cast<std::uint64_t>(sz);
            }
        }
    }
    return total;
}

[[nodiscard]] std::filesystem::path nearestExistingPath(std::filesystem::path path) {
    std::error_code ec;
    while (!path.empty() && !std::filesystem::exists(path, ec)) {
        const auto parent = path.parent_path();
        if (parent == path) {
            break;
        }
        path = parent;
        ec.clear();
    }
    return path;
}

[[nodiscard]] QString queryPcre2Version() {
    std::array<char, 128> buf{};
    const int rc = pcre2_config_8(PCRE2_CONFIG_VERSION, buf.data());
    if (rc > 0) {
        return QString::fromLatin1(buf.data()).trimmed();
    }
    return QStringLiteral("unknown");
}

} // namespace

DiagnosticsReporter* DiagnosticsReporter::s_instance = nullptr;

DiagnosticsReporter::DiagnosticsReporter(QObject* parent) : QObject(parent) {
    refresh();
}

DiagnosticsReporter::DiagnosticsReporter(qlogg::core::ChunkCacheCoordinator& chunkCache,
                                         const ConfigStore& configStore,
                                         SearchEngineProbeFn searchProbe, QObject* parent)
    : QObject(parent), m_chunkCache(&chunkCache), m_configStore(&configStore),
      m_searchProbe(std::move(searchProbe)) {
    refresh();
}

DiagnosticsReporter::~DiagnosticsReporter() {
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void DiagnosticsReporter::setInstance(DiagnosticsReporter* instance) {
    s_instance = instance;
}

// cppcheck-suppress constParameterPointer
DiagnosticsReporter* DiagnosticsReporter::create(QQmlEngine* qmlEngine, QJSEngine* jsEngine) {
    if (s_instance != nullptr) {
        if (jsEngine != nullptr) {
            QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
        }
        return s_instance;
    }
    return new DiagnosticsReporter(qmlEngine);
}

void DiagnosticsReporter::setChunkCache(const qlogg::core::ChunkCacheCoordinator* chunkCache) {
    m_chunkCache = chunkCache;
}

void DiagnosticsReporter::setConfigStore(const ConfigStore* configStore) {
    m_configStore = configStore;
}

void DiagnosticsReporter::setSearchProbe(SearchEngineProbeFn probe) {
    m_searchProbe = std::move(probe);
}

void DiagnosticsReporter::setPortalStateProbe(PortalStateProbeFn probe) {
    m_portalStateProbe = std::move(probe);
}

SearchEngineProbeResult DiagnosticsReporter::defaultSearchEngineProbe() {
    SearchEngineProbeResult res;
    res.vectorscanCompiled = qlogg::core::VectorscanSearchBackend::isCompiledIn();
    res.vectorscanPlatformSupported = qlogg::core::VectorscanSearchBackend::isPlatformSupported();
    res.vectorscanVersion =
        QString::fromStdString(qlogg::core::VectorscanSearchBackend::vectorscanVersion());
    res.pcre2Version = queryPcre2Version();

    qlogg::core::Pcre2SearchBackend pcre2Probe;
    qlogg::core::SearchQuery probeQuery;
    probeQuery.pattern = "qlogg_jit_probe";
    probeQuery.isRegex = true;
    probeQuery.caseSensitive = true;
    probeQuery.preferVectorscan = false;

    const auto planRes = pcre2Probe.compile(probeQuery);
    if (qlogg::core::isOk(planRes)) {
        const auto& plan = std::get<qlogg::core::CompiledSearchPlan>(planRes);
        res.pcre2JitAvailable = (plan.activeEngine == qlogg::core::SearchEngineKind::Pcre2Jit);
        res.pcre2JitStatus = res.pcre2JitAvailable
                                 ? QStringLiteral("JIT OK")
                                 : QStringLiteral("Interpreter fallback (JIT blocked by policy)");
    } else {
        res.pcre2JitAvailable = false;
        res.pcre2JitStatus =
            QStringLiteral("Probe error: %1")
                .arg(QString::fromStdString(qlogg::core::getError(planRes).message));
    }

    return res;
}

QString DiagnosticsReporter::detectCpuSimdCapabilities() {
    std::ifstream cpuInfo("/proc/cpuinfo");
    if (!cpuInfo.is_open()) {
        return QStringLiteral("unknown");
    }

    QStringList flagsLine;
    std::string rawLine;
    while (std::getline(cpuInfo, rawLine)) {
        const QString line =
            QString::fromLatin1(rawLine.data(), static_cast<qsizetype>(rawLine.size()));
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
        if (line.startsWith(QLatin1String("flags"))) {
            const qsizetype colon = line.indexOf(QLatin1Char(':'));
            if (colon >= 0) {
                flagsLine =
                    line.mid(colon + 1).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
                break;
            }
        }
#elif defined(__aarch64__) || defined(__arm__)
        if (line.startsWith(QLatin1String("Features"))) {
            const qsizetype colon = line.indexOf(QLatin1Char(':'));
            if (colon >= 0) {
                flagsLine =
                    line.mid(colon + 1).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
                break;
            }
        }
#else
        if (line.startsWith(QLatin1String("flags")) || line.startsWith(QLatin1String("Features"))) {
            const qsizetype colon = line.indexOf(QLatin1Char(':'));
            if (colon >= 0) {
                flagsLine =
                    line.mid(colon + 1).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
                break;
            }
        }
#endif
    }

    if (flagsLine.isEmpty()) {
        return QStringLiteral("unknown");
    }

    QStringList caps;
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
    // QLatin1String is a lightweight 2-word view type passed by value in Qt.
    // cppcheck-suppress passedByValue
    auto checkFlag = [&](QLatin1String flag, const QString& label) {
        if (flagsLine.contains(flag)) {
            caps.append(label);
        }
    };
    checkFlag(QLatin1String("sse4_2"), QStringLiteral("SSE4.2"));
    checkFlag(QLatin1String("popcnt"), QStringLiteral("POPCNT"));
    checkFlag(QLatin1String("avx"), QStringLiteral("AVX"));
    checkFlag(QLatin1String("avx2"), QStringLiteral("AVX2"));
    checkFlag(QLatin1String("bmi2"), QStringLiteral("BMI2"));
    checkFlag(QLatin1String("avx512f"), QStringLiteral("AVX-512F"));
    checkFlag(QLatin1String("avx512bw"), QStringLiteral("AVX-512BW"));
    checkFlag(QLatin1String("avx512vl"), QStringLiteral("AVX-512VL"));
    if (caps.isEmpty()) {
        return QStringLiteral("baseline x86_64 (no SSE4.2)");
    }
#elif defined(__aarch64__) || defined(__arm__)
    // QLatin1String is a lightweight 2-word view type passed by value in Qt.
    // cppcheck-suppress passedByValue
    auto checkFlag = [&](QLatin1String flag, const QString& label) {
        if (flagsLine.contains(flag)) {
            caps.append(label);
        }
    };
    checkFlag(QLatin1String("asimd"), QStringLiteral("ASIMD/NEON"));
    checkFlag(QLatin1String("neon"), QStringLiteral("NEON"));
    checkFlag(QLatin1String("crc32"), QStringLiteral("CRC32"));
    checkFlag(QLatin1String("sve"), QStringLiteral("SVE"));
    checkFlag(QLatin1String("sve2"), QStringLiteral("SVE2"));
    if (caps.isEmpty()) {
        return QStringLiteral("baseline ARMv8-A");
    }
#else
    caps = flagsLine.mid(0, 8);
#endif
    return caps.join(QStringLiteral(", "));
}

QString DiagnosticsReporter::buildSummaryText(const SearchEngineProbeResult& probe, bool isFlatpak,
                                              bool portalTabOpen) const {
    const QString qtPart = QStringLiteral("Qt %1").arg(QString::fromLatin1(qVersion()));
    const QString vsPart =
        probe.vectorscanCompiled
            ? QStringLiteral("Vectorscan %1 (%2)")
                  .arg(probe.vectorscanVersion, probe.vectorscanPlatformSupported
                                                    ? QStringLiteral("SIMD OK")
                                                    : QStringLiteral("CPU unsupported"))
            : QStringLiteral("Vectorscan unavailable");
    const QString pcrePart =
        probe.pcre2JitAvailable ? QStringLiteral("PCRE2-JIT OK") : QStringLiteral("PCRE2-Interp");
    const QString portalPart =
        isFlatpak
            ? (portalTabOpen ? QStringLiteral("Flatpak (Portal tab active)")
                             : QStringLiteral("Flatpak"))
            : (portalTabOpen ? QStringLiteral("Host (Portal tab active)") : QStringLiteral("Host"));

    return QStringLiteral("%1 · %2 · %3 · %4").arg(qtPart, vsPart, pcrePart, portalPart);
}

QString DiagnosticsReporter::formatPlainText() const {
    const SearchEngineProbeResult probe =
        m_searchProbe ? m_searchProbe() : defaultSearchEngineProbe();
    const bool isFlatpak = QFileInfo::exists(QStringLiteral("/.flatpak-info"));
    const bool portalTabOpen = m_portalStateProbe ? m_portalStateProbe() : false;
    return formatPlainTextWithProbe(probe, isFlatpak, portalTabOpen);
}

QString DiagnosticsReporter::formatPlainTextWithProbe(const SearchEngineProbeResult& probe,
                                                      bool isFlatpak, bool portalTabOpen) const {

    const QString appVersion = QCoreApplication::applicationVersion().isEmpty()
                                   ? QStringLiteral("0.1.0")
                                   : QCoreApplication::applicationVersion();
    const QString qpaPlatform = QGuiApplication::platformName().isEmpty()
                                    ? QStringLiteral("none")
                                    : QGuiApplication::platformName();

    const std::filesystem::path stagingDir = qlogg::core::StagingDir::defaultBaseDir();
    const std::uint64_t stagingUsedBytes = computeDirectoryUsageBytes(stagingDir);
    const auto freeRes =
        qlogg::core::StagingDir::queryFreeSpaceBytes(nearestExistingPath(stagingDir));

    QString outText;
    QTextStream out(&outText);
    out << "QLogg Diagnostics Report\n";
    out << "App Version: " << appVersion << " (io.github.jatkeshave.QLogg)\n";
    out << "Qt Compile Version: " << QStringLiteral(QT_VERSION_STR) << '\n';
    out << "Qt Runtime Version: " << QString::fromLatin1(qVersion()) << '\n';
    out << "QPA Platform: " << qpaPlatform << '\n';
    out << "Build ABI: " << QSysInfo::buildAbi() << '\n';
    out << "CPU Architecture: " << QSysInfo::currentCpuArchitecture() << '\n';
    out << "Kernel: " << QSysInfo::kernelType() << ' ' << QSysInfo::kernelVersion() << '\n';
    out << "CPU SIMD Capabilities: " << detectCpuSimdCapabilities() << '\n';
    out << "Vectorscan Compiled: " << (probe.vectorscanCompiled ? "yes" : "no") << '\n';
    out << "Vectorscan Version: " << probe.vectorscanVersion << '\n';
    out << "Vectorscan Platform Supported: " << (probe.vectorscanPlatformSupported ? "yes" : "no")
        << '\n';
    out << "libpcre2-8 Version: " << probe.pcre2Version << '\n';
    out << "libpcre2-8 JIT Probe: " << probe.pcre2JitStatus << '\n';
    out << "Flatpak Sandbox (/.flatpak-info): " << (isFlatpak ? "yes" : "no") << '\n';
    out << "Portal Mount State: "
        << (portalTabOpen ? "active portal tab(s)"
                          : (isFlatpak ? "Flatpak portal environment" : "host direct access"))
        << '\n';
    out << "Staging Cache Path: " << QString::fromStdString(stagingDir.string()) << '\n';
    out << "Staging Cache Used: " << LogTabController::formatFileSize(stagingUsedBytes) << " ("
        << static_cast<qulonglong>(stagingUsedBytes) << " bytes)\n";
    if (qlogg::core::isOk(freeRes)) {
        const std::uint64_t freeBytes = std::get<std::uint64_t>(freeRes);
        out << "Staging Cache Free Space: " << LogTabController::formatFileSize(freeBytes) << " ("
            << static_cast<qulonglong>(freeBytes) << " bytes)\n";
    } else {
        out << "Staging Cache Free Space: unavailable ("
            << QString::fromStdString(qlogg::core::getError(freeRes).message) << ")\n";
    }

    if (m_chunkCache != nullptr) {
        const std::size_t resident = m_chunkCache->residentBytes();
        out << "ChunkCache Resident: "
            << LogTabController::formatFileSize(static_cast<std::uint64_t>(resident)) << " ("
            << static_cast<qulonglong>(resident) << " bytes)\n";
        out << "ChunkCache Hits: " << static_cast<qulonglong>(m_chunkCache->hitCount()) << '\n';
        out << "ChunkCache Evictions: " << static_cast<qulonglong>(m_chunkCache->evictionCount())
            << '\n';
    } else {
        out << "ChunkCache Stats: unavailable\n";
    }

    if (m_configStore != nullptr) {
        const AppConfig& cfg = m_configStore->currentConfig();
        out << "Config Path: " << m_configStore->configFilePath() << '\n';
        out << "Config Schema Version: " << cfg.schemaVersion
            << (m_configStore->isReadOnly() ? " (read-only)" : "") << '\n';
        out << "Config Budgets: perTab=" << cfg.engine.perTabCacheMiB
            << " MiB, global=" << cfg.engine.globalCacheMiB
            << " MiB, archiveQuota=" << cfg.archives.cacheQuotaGiB << " GiB"
            << ", enableVectorscan=" << (cfg.engine.enableVectorscan ? "true" : "false")
            << ", workerThreads=" << cfg.engine.workerThreads << '\n';
    }

    return outText;
}

void DiagnosticsReporter::refresh() {
    const SearchEngineProbeResult probe =
        m_searchProbe ? m_searchProbe() : defaultSearchEngineProbe();
    const bool isFlatpak = QFileInfo::exists(QStringLiteral("/.flatpak-info"));
    const bool portalTabOpen = m_portalStateProbe ? m_portalStateProbe() : false;

    m_summaryText = buildSummaryText(probe, isFlatpak, portalTabOpen);
    m_reportText = formatPlainTextWithProbe(probe, isFlatpak, portalTabOpen);
    emit reportChanged();
}

void DiagnosticsReporter::copyToClipboard() {
    if (m_reportText.isEmpty()) {
        refresh();
    }
    if (QClipboard* clipboard = QGuiApplication::clipboard(); clipboard != nullptr) {
        clipboard->setText(m_reportText);
    }
    emit copiedToClipboard();
}

} // namespace qlogg::app
