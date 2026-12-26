// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ConfigStore.h"
#include "QtTextDecoder.h"

#include "qlogg/core/ITextDecoder.h"
#include "qlogg/core/Types.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

using qlogg::app::AppConfig;
using qlogg::app::ConfigLoadStatus;
using qlogg::app::ConfigStore;
using qlogg::app::FavoriteEntryConfig;
using qlogg::app::QtTextDecoder;
using qlogg::app::SessionState;
using qlogg::app::SessionTabState;
using qlogg::core::DecodeState;
using qlogg::core::EncodingId;

namespace {

std::vector<std::byte> toBytes(std::initializer_list<unsigned int> vals) {
    std::vector<std::byte> out;
    out.reserve(vals.size());
    for (unsigned int v : vals) {
        out.push_back(static_cast<std::byte>(v & 0xFFU));
    }
    return out;
}

std::vector<std::byte> toBytesFromString(const std::string& s) {
    std::vector<std::byte> out(s.size());
    if (!s.empty()) {
        std::memcpy(out.data(), s.data(), s.size());
    }
    return out;
}

} // namespace

class ConfigStoreAndDecoderTest : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_xdgRoot;
    QByteArray m_prevConfigHome;
    QByteArray m_prevCacheHome;
    QByteArray m_prevStateHome;
    QByteArray m_prevDataHome;
    bool m_hadConfigHome = false;
    bool m_hadCacheHome = false;
    bool m_hadStateHome = false;
    bool m_hadDataHome = false;

private slots:
    void initTestCase() {
        QVERIFY(m_xdgRoot.isValid());
        const QString cfgDir = m_xdgRoot.filePath(QStringLiteral("config"));
        const QString cacheDir = m_xdgRoot.filePath(QStringLiteral("cache"));
        const QString stateDir = m_xdgRoot.filePath(QStringLiteral("state"));
        const QString dataDir = m_xdgRoot.filePath(QStringLiteral("data"));
        QVERIFY(QDir().mkpath(cfgDir));
        QVERIFY(QDir().mkpath(cacheDir));
        QVERIFY(QDir().mkpath(stateDir));
        QVERIFY(QDir().mkpath(dataDir));

        m_hadConfigHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
        m_hadCacheHome = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
        m_hadStateHome = qEnvironmentVariableIsSet("XDG_STATE_HOME");
        m_hadDataHome = qEnvironmentVariableIsSet("XDG_DATA_HOME");
        m_prevConfigHome = qgetenv("XDG_CONFIG_HOME");
        m_prevCacheHome = qgetenv("XDG_CACHE_HOME");
        m_prevStateHome = qgetenv("XDG_STATE_HOME");
        m_prevDataHome = qgetenv("XDG_DATA_HOME");

        qputenv("XDG_CONFIG_HOME", cfgDir.toUtf8());
        qputenv("XDG_CACHE_HOME", cacheDir.toUtf8());
        qputenv("XDG_STATE_HOME", stateDir.toUtf8());
        qputenv("XDG_DATA_HOME", dataDir.toUtf8());
    }

    void cleanupTestCase() {
        auto restoreEnv = [](const char* name, bool had, const QByteArray& prev) {
            if (had) {
                qputenv(name, prev);
            } else {
                qunsetenv(name);
            }
        };
        restoreEnv("XDG_CONFIG_HOME", m_hadConfigHome, m_prevConfigHome);
        restoreEnv("XDG_CACHE_HOME", m_hadCacheHome, m_prevCacheHome);
        restoreEnv("XDG_STATE_HOME", m_hadStateHome, m_prevStateHome);
        restoreEnv("XDG_DATA_HOME", m_hadDataHome, m_prevDataHome);
    }

    void mkpathAndAtomicSaveRoundTrip() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        const QString nestedCfg = root.filePath(QStringLiteral("nested/a/b/config"));
        const QString nestedState = root.filePath(QStringLiteral("nested/c/d/state"));
        QVERIFY(!QDir(nestedCfg).exists());
        QVERIFY(!QDir(nestedState).exists());

        ConfigStore store(nestedCfg, nestedState);
        AppConfig cfg = AppConfig::defaults();
        cfg.engine.perTabCacheMiB = 128;
        cfg.engine.globalCacheMiB = 1024;
        cfg.engine.enableVectorscan = false;
        cfg.engine.workerThreads = 6;
        cfg.view.theme = QStringLiteral("light");
        cfg.view.monoFontSizePx = 16;
        cfg.view.wrapLines = true;
        cfg.view.showLineNumbers = false;
        cfg.view.showOverviewBar = false;
        cfg.view.splitRatio = 0.45;
        cfg.encoding.defaultFallback = QStringLiteral("Shift_JIS");
        cfg.encoding.pollIntervalMs = 1000;
        cfg.archives.cacheQuotaGiB = 16;
        cfg.shortcuts.insert(QStringLiteral("open"), QStringLiteral("Ctrl+Shift+O"));
        cfg.activeHighlighterId = QStringLiteral("custom-set");
        cfg.highlighterDisabled = true;
        cfg.favorites.append(FavoriteEntryConfig{QStringLiteral("/var/log/syslog"), false});

        QString err;
        QVERIFY2(store.saveConfig(cfg, &err), qPrintable(err));
        QVERIFY(QFileInfo::exists(store.configFilePath()));

        ConfigStore reader(nestedCfg, nestedState);
        ConfigLoadStatus status;
        const AppConfig loaded = reader.loadConfig(&status);
        QVERIFY(status.existed);
        QVERIFY(!status.migrated);
        QVERIFY(!status.corruptQuarantined);
        QVERIFY(!status.readOnly);
        QCOMPARE(loaded.schemaVersion, AppConfig::kCurrentSchemaVersion);
        QCOMPARE(loaded.engine.perTabCacheMiB, 128);
        QCOMPARE(loaded.engine.globalCacheMiB, 1024);
        QCOMPARE(loaded.engine.enableVectorscan, false);
        QCOMPARE(loaded.engine.workerThreads, 6);
        QCOMPARE(loaded.view.theme, QStringLiteral("light"));
        QCOMPARE(loaded.view.monoFontSizePx, 16);
        QCOMPARE(loaded.view.wrapLines, true);
        QCOMPARE(loaded.view.showLineNumbers, false);
        QCOMPARE(loaded.view.showOverviewBar, false);
        QVERIFY(qFuzzyCompare(loaded.view.splitRatio, 0.45));
        QCOMPARE(ConfigStore::normalizeTheme(QStringLiteral("system")), QStringLiteral("system"));
        QCOMPARE(ConfigStore::normalizeTheme(QStringLiteral("SYSTEM")), QStringLiteral("system"));
        QCOMPARE(loaded.encoding.defaultFallback, QStringLiteral("Shift_JIS"));
        QCOMPARE(loaded.encoding.pollIntervalMs, 1000);
        QCOMPARE(loaded.archives.cacheQuotaGiB, 16);
        QCOMPARE(loaded.shortcuts.value(QStringLiteral("open")), QStringLiteral("Ctrl+Shift+O"));
        QCOMPARE(loaded.activeHighlighterId, QStringLiteral("custom-set"));
        QCOMPARE(loaded.highlighterDisabled, true);
        QCOMPARE(loaded.favorites.size(), 1);
        QCOMPARE(loaded.favorites.first().path, QStringLiteral("/var/log/syslog"));
    }

    void schemaMigrationV0ToV1WritesBackup() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        const QString cfgDir = root.filePath(QStringLiteral("cfg"));
        QVERIFY(QDir().mkpath(cfgDir));
        const QString cfgPath = QDir(cfgDir).filePath(QStringLiteral("config.json"));

        const QByteArray v0Bytes = QByteArrayLiteral(
            R"({"schemaVersion": 0, "view": {"theme": "light", "monoFontSizePx": 18}, )"
            R"("engine": {"perTabCacheMiB": 256}})");
        QFile f(cfgPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(v0Bytes), static_cast<qint64>(v0Bytes.size()));
        f.close();

        ConfigStore store(cfgDir, root.filePath(QStringLiteral("state")));
        ConfigLoadStatus status;
        const AppConfig migrated = store.loadConfig(&status);

        QVERIFY(status.existed);
        QVERIFY(status.migrated);
        QCOMPARE(status.migratedFromVersion, 0);
        QVERIFY(!status.readOnly);
        QCOMPARE(migrated.schemaVersion, 1);
        QCOMPARE(migrated.view.theme, QStringLiteral("light"));
        QCOMPARE(migrated.view.monoFontSizePx, 18);
        QCOMPARE(migrated.engine.perTabCacheMiB, 256);

        // Pre-migration backup config.v0.bak.json must contain original v0 contents.
        const QString expectedBackup = QDir(cfgDir).filePath(QStringLiteral("config.v0.bak.json"));
        QCOMPARE(status.backupPath, expectedBackup);
        QFile bak(expectedBackup);
        QVERIFY(bak.open(QIODevice::ReadOnly));
        QCOMPARE(bak.readAll(), v0Bytes);
        bak.close();

        // Upgraded config.json must now carry schemaVersion 1.
        QFile upgraded(cfgPath);
        QVERIFY(upgraded.open(QIODevice::ReadOnly));
        const QJsonDocument doc = QJsonDocument::fromJson(upgraded.readAll());
        QVERIFY(doc.isObject());
        QCOMPARE(doc.object().value(QStringLiteral("schemaVersion")).toInt(), 1);
    }

    void corruptJsonQuarantinedWithWarning() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        const QString cfgDir = root.filePath(QStringLiteral("cfg"));
        QVERIFY(QDir().mkpath(cfgDir));
        const QString cfgPath = QDir(cfgDir).filePath(QStringLiteral("config.json"));

        QFile f(cfgPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ definitely not valid JSON !!!");
        f.close();

        ConfigStore store(cfgDir, root.filePath(QStringLiteral("state")));
        ConfigLoadStatus status;
        const AppConfig loaded = store.loadConfig(&status);

        QVERIFY(status.existed);
        QVERIFY(status.corruptQuarantined);
        QVERIFY(!status.quarantinedPath.isEmpty());
        QVERIFY(QFileInfo::exists(status.quarantinedPath));
        QVERIFY(QFileInfo(status.quarantinedPath)
                    .fileName()
                    .startsWith(QLatin1String("config.corrupt.")));
        QVERIFY(!QFileInfo::exists(cfgPath));
        QVERIFY(!status.warningMessage.isEmpty());
        QCOMPARE(loaded.schemaVersion, AppConfig::kCurrentSchemaVersion);
        QCOMPARE(loaded.view.theme, QStringLiteral("dark"));
    }

    void futureSchemaVersion99ReadOnly() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        const QString cfgDir = root.filePath(QStringLiteral("cfg"));
        QVERIFY(QDir().mkpath(cfgDir));
        const QString cfgPath = QDir(cfgDir).filePath(QStringLiteral("config.json"));

        const QByteArray futureBytes =
            R"({"schemaVersion": 99, "futureFlag": true, "view": {"theme": "light"}})";
        QFile f(cfgPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(futureBytes);
        f.close();

        ConfigStore store(cfgDir, root.filePath(QStringLiteral("state")));
        ConfigLoadStatus status;
        const AppConfig loaded = store.loadConfig(&status);

        QVERIFY(status.existed);
        QVERIFY(status.readOnly);
        QVERIFY(store.isReadOnly());
        QCOMPARE(status.loadedSchemaVersion, 99);
        QCOMPARE(loaded.schemaVersion, 99);
        QCOMPARE(loaded.view.theme, QStringLiteral("light"));
        QVERIFY(!status.warningMessage.isEmpty());

        // Attempting to save must fail and leave the on-disk file untouched.
        AppConfig modified = loaded;
        modified.view.theme = QStringLiteral("dark");
        QString saveErr;
        QVERIFY(!store.saveConfig(modified, &saveErr));
        QVERIFY(!saveErr.isEmpty());

        QFile verifyFile(cfgPath);
        QVERIFY(verifyFile.open(QIODevice::ReadOnly));
        QCOMPARE(verifyFile.readAll(), futureBytes);
    }

    void favoritesRejectPortalPaths() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        ConfigStore store(root.filePath(QStringLiteral("cfg")),
                          root.filePath(QStringLiteral("state")));

        QString err;
        QVERIFY(ConfigStore::isPortalPath(QStringLiteral("/run/user/1000/doc/abc123/app.log")));
        QVERIFY(ConfigStore::isPortalPath(QStringLiteral("/run/flatpak/doc/deadbeef/sys.log")));
        QVERIFY(!ConfigStore::isPortalPath(QStringLiteral("/var/log/syslog")));

        QVERIFY(!store.addFavorite(
            FavoriteEntryConfig{QStringLiteral("/run/user/1000/doc/a1b2c3/app.log"), false}, &err));
        QVERIFY(!err.isEmpty());

        err.clear();
        QVERIFY(!store.addFavorite(
            FavoriteEntryConfig{QStringLiteral("/run/flatpak/doc/9876/archive.tar.gz"), true},
            &err));
        QVERIFY(!err.isEmpty());

        err.clear();
        QVERIFY(store.addFavorite(FavoriteEntryConfig{QStringLiteral("/var/log/app.log"), false},
                                  &err));
        QVERIFY(err.isEmpty());
        QCOMPARE(store.currentConfig().favorites.size(), 1);
        QCOMPARE(store.currentConfig().favorites.first().path, QStringLiteral("/var/log/app.log"));
    }

    void sessionJsonPersistsNonPortalTabsAndLineMarks() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        const QString stateDir = root.filePath(QStringLiteral("deep/state"));
        ConfigStore store(root.filePath(QStringLiteral("cfg")), stateDir);

        SessionState session;
        session.windowWidth = 1440;
        session.windowHeight = 900;
        session.maximized = true;
        session.activeTabIndex = 2; // points at the second non-portal tab below

        session.openTabs.append(SessionTabState{
            .path = QStringLiteral("/run/user/1000/doc/hash/portal.log"),
            .topLine = 10,
            .leftColumn = 0,
            .encoding = QStringLiteral("UTF-8"),
            .followTail = false,
            .bookmarks = {1, 2},
        });
        session.openTabs.append(SessionTabState{
            .path = QStringLiteral("/var/log/first.log"),
            .topLine = 1234,
            .leftColumn = 12,
            .encoding = QStringLiteral("UTF-16LE"),
            .followTail = true,
            .bookmarks = {42, 5, 42, 9999999LL},
        });
        session.openTabs.append(SessionTabState{
            .path = QStringLiteral("/var/log/second.log"),
            .topLine = 55,
            .leftColumn = 4,
            .encoding = QStringLiteral("Shift_JIS"),
            .followTail = false,
            .bookmarks = {7},
        });
        session.openTabs.append(SessionTabState{
            .path = QStringLiteral("/run/flatpak/doc/xyz/flatpak.log"),
            .topLine = 0,
            .leftColumn = 0,
            .encoding = QStringLiteral("UTF-8"),
            .followTail = false,
            .bookmarks = {},
        });
        session.openTabs.append(SessionTabState{
            .path = QStringLiteral("stdin"),
            .topLine = 0,
            .leftColumn = 0,
            .encoding = QStringLiteral("UTF-8"),
            .followTail = false,
            .bookmarks = {},
        });

        QString err;
        QVERIFY2(store.saveSession(session, &err), qPrintable(err));
        QVERIFY(QFileInfo::exists(store.sessionFilePath()));

        const SessionState loaded = store.loadSession();
        QCOMPARE(loaded.windowWidth, 1440);
        QCOMPARE(loaded.windowHeight, 900);
        QCOMPARE(loaded.maximized, true);
        QCOMPARE(loaded.openTabs.size(), 2);
        QCOMPARE(loaded.activeTabIndex, 1);

        QCOMPARE(loaded.openTabs.at(0).path, QStringLiteral("/var/log/first.log"));
        QCOMPARE(loaded.openTabs.at(0).topLine, 1234LL);
        QCOMPARE(loaded.openTabs.at(0).leftColumn, 12);
        QCOMPARE(loaded.openTabs.at(0).encoding, QStringLiteral("UTF-16LE"));
        QCOMPARE(loaded.openTabs.at(0).followTail, true);
        QCOMPARE(loaded.openTabs.at(0).bookmarks, (QList<qint64>{5LL, 42LL, 9999999LL}));

        QCOMPARE(loaded.openTabs.at(1).path, QStringLiteral("/var/log/second.log"));
        QCOMPARE(loaded.openTabs.at(1).encoding, QStringLiteral("Shift_JIS"));
        QCOMPARE(loaded.openTabs.at(1).bookmarks, (QList<qint64>{7LL}));
    }

    void qtTextDecoderAllEncodingsCarryoverAndOffsetMap() {
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Utf8)),
                 QStringLiteral("UTF-8"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Utf16Le)),
                 QStringLiteral("UTF-16LE"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Utf16Be)),
                 QStringLiteral("UTF-16BE"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Utf32Le)),
                 QStringLiteral("UTF-32LE"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Utf32Be)),
                 QStringLiteral("UTF-32BE"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Iso8859_1)),
                 QStringLiteral("ISO-8859-1"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Windows1252)),
                 QStringLiteral("windows-1252"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::ShiftJis)),
                 QStringLiteral("Shift_JIS"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::Gb18030)),
                 QStringLiteral("GB18030"));
        QCOMPARE(QString::fromLatin1(QtTextDecoder::icuNameForEncoding(EncodingId::EucKr)),
                 QStringLiteral("EUC-KR"));

        QtTextDecoder decoder;

        // 1. UTF-16LE with surrogate pair U+1F600 (D83D DE00) split across chunks (3 + 1 bytes).
        {
            const auto chunk1 = toBytes({0x41, 0x00, 0x3D, 0xD8, 0x00});
            const auto chunk2 = toBytes({0xDE, 0x42, 0x00});
            DecodeState state;
            std::string out1;
            std::vector<std::uint32_t> map1;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf16Le, chunk1, false, state, out1, &map1)));
            QCOMPARE(out1, std::string("A"));
            QCOMPARE(state.carryoverLen, std::uint8_t{3});
            QCOMPARE(map1, (std::vector<std::uint32_t>{0U, 5U}));

            std::string out2;
            std::vector<std::uint32_t> map2;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf16Le, chunk2, true, state, out2, &map2)));
            QCOMPARE(out2, std::string("\xF0\x9F\x98\x80"
                                       "B"));
            QCOMPARE(state.carryoverLen, std::uint8_t{0});
            QCOMPARE(map2, (std::vector<std::uint32_t>{0U, 0U, 0U, 0U, 1U, 3U}));
        }

        // 2. UTF-16BE basic + offset map.
        {
            const auto raw = toBytes({0x00, 0x48, 0x00, 0xE9}); // "Hé"
            DecodeState state;
            std::string out;
            std::vector<std::uint32_t> map;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf16Be, raw, true, state, out, &map)));
            QCOMPARE(out, std::string("H\xC3\xA9"));
            QCOMPARE(map, (std::vector<std::uint32_t>{0U, 2U, 2U, 4U}));
        }

        // 3. UTF-32LE and UTF-32BE with mid-unit carryover.
        {
            const auto c1 = toBytes({0x41, 0x00, 0x00, 0x00, 0x00, 0xF6});
            const auto c2 = toBytes({0x01, 0x00});
            DecodeState state;
            std::string out1;
            std::string out2;
            std::vector<std::uint32_t> map2;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf32Le, c1, false, state, out1, nullptr)));
            QCOMPARE(out1, std::string("A"));
            QCOMPARE(state.carryoverLen, std::uint8_t{2});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf32Le, c2, true, state, out2, &map2)));
            QCOMPARE(out2, std::string("\xF0\x9F\x98\x80"));
            QCOMPARE(map2, (std::vector<std::uint32_t>{0U, 0U, 0U, 0U, 2U}));

            const auto beRaw = toBytes({0x00, 0x00, 0x00, 0x5A});
            DecodeState beState;
            std::string beOut;
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(EncodingId::Utf32Be, beRaw, true,
                                                                beState, beOut, nullptr)));
            QCOMPARE(beOut, std::string("Z"));
        }

        // 4. ISO-8859-1 and windows-1252 (0x80 = Euro sign U+20AC, 0x93 = left double quote).
        {
            const auto isoRaw = toBytes({0x63, 0x61, 0x66, 0xE9});
            DecodeState st;
            std::string out;
            std::vector<std::uint32_t> map;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Iso8859_1, isoRaw, true, st, out, &map)));
            QCOMPARE(out, std::string("caf\xC3\xA9"));
            QCOMPARE(map, (std::vector<std::uint32_t>{0U, 1U, 2U, 3U, 3U, 4U}));

            const auto winRaw = toBytes({0x80, 0x41}); // "€A"
            st = DecodeState{};
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Windows1252, winRaw, true, st, out, &map)));
            QCOMPARE(out, std::string("\xE2\x82\xAC"
                                      "A"));
            QCOMPARE(map, (std::vector<std::uint32_t>{0U, 0U, 0U, 1U, 2U}));
        }

        // 5. Shift_JIS carryover across split 2-byte character: "Aあい" = 41 82 A0 82 A2.
        {
            const auto c1 = toBytes({0x41, 0x82});
            const auto c2 = toBytes({0xA0, 0x82, 0xA2});
            DecodeState st;
            std::string out1;
            std::string out2;
            std::vector<std::uint32_t> map2;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::ShiftJis, c1, false, st, out1, nullptr)));
            QCOMPARE(out1, std::string("A"));
            QCOMPARE(st.carryoverLen, std::uint8_t{1});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::ShiftJis, c2, true, st, out2, &map2)));
            QCOMPARE(out2, std::string("\xE3\x81\x82\xE3\x81\x84"));
            QCOMPARE(map2, (std::vector<std::uint32_t>{0U, 0U, 0U, 1U, 1U, 1U, 3U}));
        }

        // 6. GB18030 2-byte ("中" = D6 D0) + 4-byte (U+10000 = 90 30 81 30) split mid-4-byte.
        {
            const auto c1 = toBytes({0xD6, 0xD0, 0x90, 0x30});
            const auto c2 = toBytes({0x81, 0x30});
            DecodeState st;
            std::string out1;
            std::string out2;
            std::vector<std::uint32_t> map2;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Gb18030, c1, false, st, out1, nullptr)));
            QCOMPARE(out1, std::string("\xE4\xB8\xAD"));
            QCOMPARE(st.carryoverLen, std::uint8_t{2});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Gb18030, c2, true, st, out2, &map2)));
            QCOMPARE(out2, std::string("\xF0\x90\x80\x80"));
            QCOMPARE(map2, (std::vector<std::uint32_t>{0U, 0U, 0U, 0U, 2U}));
        }

        // 7. EUC-KR carryover across split 2-byte Hangul: "A가" = 41 B0 A1.
        {
            const auto c1 = toBytes({0x41, 0xB0});
            const auto c2 = toBytes({0xA1});
            DecodeState st;
            std::string out1;
            std::string out2;
            std::vector<std::uint32_t> map2;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::EucKr, c1, false, st, out1, nullptr)));
            QCOMPARE(out1, std::string("A"));
            QCOMPARE(st.carryoverLen, std::uint8_t{1});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::EucKr, c2, true, st, out2, &map2)));
            QCOMPARE(out2, std::string("\xEA\xB0\x80"));
            QCOMPARE(map2, (std::vector<std::uint32_t>{0U, 0U, 0U, 1U}));
        }

        QVERIFY(!decoder.hadDecoderFallback());

        // 8. !decoder.isValid() fallback -> UTF-8 with U+FFFD + warning flag.
        {
            decoder.setForceInvalidDecoderForTesting(true);
            const auto raw = toBytesFromString(std::string("ok") + static_cast<char>(0xFFU) + "!");
            DecodeState st;
            std::string out;
            std::vector<std::uint32_t> map;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::ShiftJis, raw, true, st, out, &map)));
            QVERIFY(decoder.hadDecoderFallback());
            QCOMPARE(decoder.lastFallbackEncoding(), EncodingId::ShiftJis);
            QCOMPARE(out, std::string("ok\xEF\xBF\xBD!"));
            QCOMPARE(map, (std::vector<std::uint32_t>{0U, 1U, 2U, 2U, 2U, 3U, 4U}));
            decoder.setForceInvalidDecoderForTesting(false);
            decoder.clearDecoderFallbackFlag();
            QVERIFY(!decoder.hadDecoderFallback());
        }
    }

    void qtTextDecoderExhaustiveCarryoverAndMalformedEdgeCases() {
        QtTextDecoder decoder;

        // Unknown EncodingId fallback returns "UTF-8".
        QCOMPARE(
            QString::fromLatin1(QtTextDecoder::icuNameForEncoding(static_cast<EncodingId>(255))),
            QStringLiteral("UTF-8"));

        // Empty input with and without offset map.
        {
            DecodeState st;
            std::string out = "stale";
            std::vector<std::uint32_t> map = {99U};
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf8, {}, true, st, out, nullptr)));
            QVERIFY(out.empty());
            QCOMPARE(st.carryoverLen, std::uint8_t{0});

            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf8, {}, false, st, out, &map)));
            QVERIFY(out.empty());
            QCOMPARE(map, (std::vector<std::uint32_t>{0U}));
        }

        // Bulk decode (utf8ToRawOffsetMap == nullptr) across all 10 encodings + non-final.
        {
            auto checkBulk = [&](EncodingId enc, std::initializer_list<unsigned int> bytes,
                                 bool isFinal, const std::string& expected) {
                const auto raw = toBytes(bytes);
                DecodeState st;
                std::string out;
                QVERIFY(qlogg::core::isOk(
                    decoder.decodeChunkToUtf8(enc, raw, isFinal, st, out, nullptr)));
                QCOMPARE(out, expected);
            };
            checkBulk(EncodingId::Utf8, {0x48, 0xC3, 0xA9}, true, "H\xC3\xA9");
            checkBulk(EncodingId::Utf16Le, {0x41, 0x00}, true, "A");
            checkBulk(EncodingId::Utf16Be, {0x00, 0x42}, false, "B");
            checkBulk(EncodingId::Utf32Le, {0x43, 0x00, 0x00, 0x00}, true, "C");
            checkBulk(EncodingId::Utf32Be, {0x00, 0x00, 0x00, 0x44}, false, "D");
            checkBulk(EncodingId::Iso8859_1, {0x63, 0xE9}, false, "c\xC3\xA9");
            checkBulk(EncodingId::Windows1252, {0x80, 0x93}, false, "\xE2\x82\xAC\xE2\x80\x9C");
            checkBulk(EncodingId::ShiftJis, {0x82, 0xA0}, true, "\xE3\x81\x82");
            checkBulk(EncodingId::Gb18030, {0xD6, 0xD0}, true, "\xE4\xB8\xAD");
            checkBulk(EncodingId::EucKr, {0xB0, 0xA1}, true, "\xEA\xB0\x80");
        }

        // UTF-8 trailing incomplete carryover across every 2/3/4-byte lead & invalid branch.
        {
            auto checkUtf8Carry = [&](std::initializer_list<unsigned int> c1Bytes,
                                      std::uint8_t expectedCarry,
                                      std::initializer_list<unsigned int> c2Bytes,
                                      const std::string& expectedOut2) {
                const auto c1 = toBytes(c1Bytes);
                const auto c2 = toBytes(c2Bytes);
                DecodeState st;
                std::string out1;
                std::string out2;
                QVERIFY(qlogg::core::isOk(
                    decoder.decodeChunkToUtf8(EncodingId::Utf8, c1, false, st, out1, nullptr)));
                QCOMPARE(st.carryoverLen, expectedCarry);
                if (!c2.empty() || expectedCarry > 0U) {
                    QVERIFY(qlogg::core::isOk(
                        decoder.decodeChunkToUtf8(EncodingId::Utf8, c2, true, st, out2, nullptr)));
                    if (!expectedOut2.empty()) {
                        QCOMPARE(out2, expectedOut2);
                    }
                    QCOMPARE(st.carryoverLen, std::uint8_t{0});
                }
            };

            // Pure ASCII, all-continuation bytes, invalid lead byte, complete 2/3/4-byte chars
            checkUtf8Carry({0x41, 0x42}, 0U, {}, "");
            checkUtf8Carry({0x80, 0x80}, 0U, {}, "");
            checkUtf8Carry({0xFF}, 0U, {}, "");
            checkUtf8Carry({0xC3, 0xA9}, 0U, {}, "");
            checkUtf8Carry({0xE2, 0x82, 0xAC}, 0U, {}, "");
            checkUtf8Carry({0xF0, 0x9F, 0x98, 0x80}, 0U, {}, "");

            // 2-byte split + empty final chunk flushing carryover
            checkUtf8Carry({0x41, 0xC3}, 1U, {0xA9}, "\xC3\xA9");
            checkUtf8Carry({0xC3}, 1U, {}, "");

            // 3-byte splits: lead alone, E0 valid/invalid, ED valid/invalid, E2 valid
            checkUtf8Carry({0xE2}, 1U, {0x82, 0xAC}, "\xE2\x82\xAC");
            checkUtf8Carry({0xE0, 0xA0}, 2U, {0x80}, "\xE0\xA0\x80");
            checkUtf8Carry({0xE0, 0x80}, 0U, {}, "");
            checkUtf8Carry({0xED, 0x9F}, 2U, {0xBF}, "\xED\x9F\xBF");
            checkUtf8Carry({0xED, 0xA0}, 0U, {}, "");
            checkUtf8Carry({0xE2, 0x82}, 2U, {0xAC}, "\xE2\x82\xAC");

            // 4-byte splits: lead alone, F0 valid(2,3)/invalid, F4 valid/invalid, F1 valid
            checkUtf8Carry({0xF0}, 1U, {0x9F, 0x98, 0x80}, "\xF0\x9F\x98\x80");
            checkUtf8Carry({0xF0, 0x90}, 2U, {0x80, 0x80}, "\xF0\x90\x80\x80");
            checkUtf8Carry({0xF0, 0x90, 0x80}, 3U, {0x80}, "\xF0\x90\x80\x80");
            checkUtf8Carry({0xF0, 0x80}, 0U, {}, "");
            checkUtf8Carry({0xF4, 0x8F}, 2U, {0xBF, 0xBF}, "\xF4\x8F\xBF\xBF");
            checkUtf8Carry({0xF4, 0x90}, 0U, {}, "");
            checkUtf8Carry({0xF1, 0x80, 0x80}, 3U, {0x80}, "\xF1\x80\x80\x80");
        }

        // UTF-8 with utf8ToRawOffsetMap != nullptr: all valid & invalid nextSequenceLength paths.
        {
            const auto validUtf8 = toBytes({
                0x41,                   // 'A' (1 B)
                0xC3, 0xA9,             // 'é' (2 B)
                0xE0, 0xA0, 0x80,       // U+0800 (3 B, E0)
                0xE2, 0x82, 0xAC,       // '€' (3 B, E2)
                0xED, 0x9F, 0xBF,       // U+D7FF (3 B, ED)
                0xF0, 0x90, 0x80, 0x80, // U+10000 (4 B, F0)
                0xF1, 0x80, 0x80, 0x80, // U+40000 (4 B, F1)
                0xF4, 0x8F, 0xBF, 0xBF, // U+10FFFF (4 B, F4)
            });
            DecodeState st;
            std::string out;
            std::vector<std::uint32_t> map;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf8, validUtf8, true, st, out, &map)));
            QCOMPARE(out.size(), validUtf8.size());
            QCOMPARE(map.size(), out.size() + 1U);
            QCOMPARE(map.back(), static_cast<std::uint32_t>(validUtf8.size()));

            // Malformed and truncated UTF-8 sequences trigger every error/short-seq branch.
            const std::vector<std::vector<std::byte>> malformedSamples = {
                toBytes({0xC3, 0x20}),             // bad 2-byte continuation
                toBytes({0xC3}),                   // truncated 2-byte
                toBytes({0xE0, 0x80, 0x80}),       // overlong E0
                toBytes({0xED, 0xA0, 0x80}),       // UTF-8 surrogate ED
                toBytes({0xE2, 0x82}),             // truncated 3-byte after valid b1
                toBytes({0xE2, 0x82, 0x20}),       // bad 3rd byte
                toBytes({0xE2}),                   // truncated 1-byte E2
                toBytes({0xF0, 0x80, 0x80, 0x80}), // overlong F0
                toBytes({0xF4, 0x90, 0x80, 0x80}), // > U+10FFFF
                toBytes({0xF0, 0x90}),             // truncated 4-byte at 2 bytes
                toBytes({0xF0, 0x90, 0x80}),       // truncated 4-byte at 3 bytes
                toBytes({0xF0, 0x90, 0x80, 0x20}), // bad 4th byte
                toBytes({0xF0}),                   // truncated 1-byte F0
                toBytes({0xFF, 0x80}),             // invalid lead & stray continuation
            };
            for (const auto& sample : malformedSamples) {
                DecodeState mst;
                std::string mout;
                std::vector<std::uint32_t> mmap;
                QVERIFY(qlogg::core::isOk(
                    decoder.decodeChunkToUtf8(EncodingId::Utf8, sample, true, mst, mout, &mmap)));
                QVERIFY(!mout.empty());
                QCOMPARE(mmap.size(), mout.size() + 1U);
                QCOMPARE(mmap.back(), static_cast<std::uint32_t>(sample.size()));
            }
        }

        // UTF-16BE split surrogate, UTF-16BE odd byte, UTF-16LE lone high surrogate & odd final.
        {
            const auto be1 = toBytes({0x00, 0x41, 0xD8, 0x3D, 0xDE});
            const auto be2 = toBytes({0x00});
            DecodeState st;
            std::string out1;
            std::string out2;
            std::vector<std::uint32_t> map2;
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf16Be, be1, false, st, out1, nullptr)));
            QCOMPARE(out1, std::string("A"));
            QCOMPARE(st.carryoverLen, std::uint8_t{3});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf16Be, be2, true, st, out2, &map2)));
            QCOMPARE(out2, std::string("\xF0\x9F\x98\x80"));

            // UTF-16BE odd 1-byte carryover
            st = DecodeState{};
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::Utf16Be, toBytes({0x00}), false, st, out1, nullptr)));
            QCOMPARE(st.carryoverLen, std::uint8_t{1});
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::Utf16Be, toBytes({0x42}), true, st, out2, &map2)));
            QCOMPARE(out2, std::string("B"));

            // UTF-16LE lone high surrogate + trailing odd byte on final chunk with map
            st = DecodeState{};
            const auto leOdd = toBytes({0x3D, 0xD8, 0x41, 0x00, 0x42});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Utf16Le, leOdd, true, st, out1, &map2)));
            QVERIFY(out1.find('A') != std::string::npos);
            QCOMPARE(map2.size(), out1.size() + 1U);

            // UTF-32BE carryover + UTF-32LE partial trailing bytes on final chunk with map
            st = DecodeState{};
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::Utf32Be, toBytes({0x00, 0x00, 0x00}), false, st, out1, nullptr)));
            QCOMPARE(st.carryoverLen, std::uint8_t{3});
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::Utf32Be, toBytes({0x5A}), true, st, out2, &map2)));
            QCOMPARE(out2, std::string("Z"));

            st = DecodeState{};
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::Utf32Le, toBytes({0x41, 0x00}), true, st, out1, &map2)));
            QCOMPARE(map2.size(), out1.size() + 1U);
        }

        // Shift_JIS edge cases: resync < 0x40, 0xE0..0xFC lead, bad trail, katakana, 0x5C/0x7E.
        {
            DecodeState st;
            std::string out1;
            std::string out2;
            std::vector<std::uint32_t> map;
            const auto sj1 = toBytes({0x20, 0x82, 0xA0, 0x82, 0x7F, 0xB1, 0xE0});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::ShiftJis, sj1, false, st, out1, nullptr)));
            QCOMPARE(st.carryoverLen, std::uint8_t{1});
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::ShiftJis, toBytes({0x40}), true, st, out2, &map)));
            QCOMPARE(map.size(), out2.size() + 1U);

            // Offset map: 0x5C, 0x7E, valid 0xE0 0x40, invalid 0x82 0x20, 0xB1, lone 0x82
            st = DecodeState{};
            const auto sjMap = toBytes({0x5C, 0x7E, 0xE0, 0x40, 0x82, 0x20, 0xB1, 0x82});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::ShiftJis, sjMap, true, st, out1, &map)));
            QCOMPARE(map.size(), out1.size() + 1U);
            QCOMPARE(map.back(), static_cast<std::uint32_t>(sjMap.size()));
        }

        // GB18030 edge cases: resync < 0x30, ASCII, 1/2/3-byte carry, full 4-byte, invalid bytes.
        {
            DecodeState st;
            std::string out1;
            std::string out2;
            std::vector<std::uint32_t> map;

            // 1-byte trailing lead
            const auto gb1 = toBytes({0x20, 0x41, 0xD6, 0xD0, 0x90, 0x30, 0x81, 0x30, 0x81});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Gb18030, gb1, false, st, out1, nullptr)));
            QCOMPARE(st.carryoverLen, std::uint8_t{1});
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::Gb18030, toBytes({0x40}), true, st, out2, &map)));
            QCOMPARE(map.size(), out2.size() + 1U);

            // 3-byte trailing 4-byte sequence
            st = DecodeState{};
            const auto gb3 = toBytes({0x90, 0x30, 0x81});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Gb18030, gb3, false, st, out1, nullptr)));
            QCOMPARE(st.carryoverLen, std::uint8_t{3});
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(
                EncodingId::Gb18030, toBytes({0x30}), true, st, out2, &map)));
            QCOMPARE(out2, std::string("\xF0\x90\x80\x80"));

            // Invalid GB18030 sequences (all bytes >= 0x30 so resync scans them all)
            st = DecodeState{};
            const auto gbInvalid =
                toBytes({0x90, 0x3A, 0x90, 0x30, 0x40, 0x90, 0x30, 0x81, 0x40, 0xFF});
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(EncodingId::Gb18030, gbInvalid,
                                                                false, st, out1, nullptr)));
            QCOMPARE(st.carryoverLen, std::uint8_t{0});

            st = DecodeState{};
            const auto gbMap = toBytes({0x41, 0x81, 0x40, 0x90, 0x30, 0x81, 0x30, 0x81, 0x20, 0x90,
                                        0x30, 0x20, 0x30, 0x81});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::Gb18030, gbMap, true, st, out1, &map)));
            QCOMPARE(map.size(), out1.size() + 1U);
            QCOMPARE(map.back(), static_cast<std::uint32_t>(gbMap.size()));
        }

        // EUC-KR edge cases: valid 2-byte, invalid 2nd byte, non-lead 0x80, lone lead.
        {
            DecodeState st;
            std::string out1;
            std::vector<std::uint32_t> map;
            const auto ekNonFinal = toBytes({0x41, 0xB0, 0xA1, 0xB0, 0x80, 0x80});
            QVERIFY(qlogg::core::isOk(decoder.decodeChunkToUtf8(EncodingId::EucKr, ekNonFinal,
                                                                false, st, out1, nullptr)));
            QCOMPARE(st.carryoverLen, std::uint8_t{0});

            st = DecodeState{};
            const auto ekMap = toBytes({0x41, 0xB0, 0xA1, 0xB0, 0x20, 0xB0});
            QVERIFY(qlogg::core::isOk(
                decoder.decodeChunkToUtf8(EncodingId::EucKr, ekMap, true, st, out1, &map)));
            QCOMPARE(map.size(), out1.size() + 1U);
            QCOMPARE(map.back(), static_cast<std::uint32_t>(ekMap.size()));
        }
    }
};

QTEST_GUILESS_MAIN(ConfigStoreAndDecoderTest)

#include "tst_config_store.moc"
