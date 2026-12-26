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
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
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

private:
    QTemporaryDir m_xdgRoot;
    QByteArray m_prevCacheHome;
    QByteArray m_prevConfigHome;
    QByteArray m_prevStateHome;
    bool m_hadCacheHome = false;
    bool m_hadConfigHome = false;
    bool m_hadStateHome = false;
};

void TstAppPowerWorkflows::initTestCase() {
    QVERIFY(m_xdgRoot.isValid());
    const QString cacheDir = m_xdgRoot.filePath(QStringLiteral("cache"));
    const QString configDir = m_xdgRoot.filePath(QStringLiteral("config"));
    const QString stateDir = m_xdgRoot.filePath(QStringLiteral("state"));
    QVERIFY(QDir().mkpath(cacheDir));
    QVERIFY(QDir().mkpath(configDir));
    QVERIFY(QDir().mkpath(stateDir));

    m_hadCacheHome = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
    m_hadConfigHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
    m_hadStateHome = qEnvironmentVariableIsSet("XDG_STATE_HOME");
    m_prevCacheHome = qgetenv("XDG_CACHE_HOME");
    m_prevConfigHome = qgetenv("XDG_CONFIG_HOME");
    m_prevStateHome = qgetenv("XDG_STATE_HOME");

    qputenv("XDG_CACHE_HOME", cacheDir.toUtf8());
    qputenv("XDG_CONFIG_HOME", configDir.toUtf8());
    qputenv("XDG_STATE_HOME", stateDir.toUtf8());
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
        ScratchpadPipelineController ctrl;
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
        ScratchpadPipelineController ctrl;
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

QTEST_MAIN(TstAppPowerWorkflows)
#include "tst_app_power_workflows.moc"
