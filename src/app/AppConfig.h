// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QList>
#include <QMap>
#include <QString>

namespace qlogg::app {

struct EngineConfig {
    int perTabCacheMiB = 64;
    int globalCacheMiB = 512;
    bool enableVectorscan = true;
    int workerThreads = 0; // 0 = auto (clamp(hw - 2, 1, 12))
};

struct ViewConfig {
    QString theme = QStringLiteral("dark");
    int monoFontSizePx = 13;
    bool wrapLines = false;
    bool showLineNumbers = true;
    bool showOverviewBar = true;
    double splitRatio = 0.65;
};

struct EncodingConfig {
    QString defaultFallback = QStringLiteral("UTF-8");
    int pollIntervalMs = 250;
};

struct ArchivesConfig {
    int cacheQuotaGiB = 8;
};

enum class HighlighterRuleScope {
    WholeLine,
    MatchSpan,
};

struct HighlighterRuleConfig {
    QString id;
    bool enabled = true;
    QString pattern;
    bool isRegex = false;
    bool caseSensitive = true;
    HighlighterRuleScope scope = HighlighterRuleScope::MatchSpan;
    QString fgColorHex;
    QString bgColorHex;
};

struct HighlighterRuleSetConfig {
    QString id;
    QString name;
    QList<HighlighterRuleConfig> rules;
};

struct PredefinedFilterConfig {
    QString id;
    QString name;
    QString pattern;
    bool isRegex = false;
    bool caseSensitive = false;
};

struct FavoriteEntryConfig {
    QString path;
    bool isArchive = false;
};

struct AppConfig {
    static constexpr int kCurrentSchemaVersion = 1;

    int schemaVersion = kCurrentSchemaVersion;
    EngineConfig engine;
    ViewConfig view;
    EncodingConfig encoding;
    ArchivesConfig archives;
    QMap<QString, QString> shortcuts;
    QList<HighlighterRuleSetConfig> highlighterSets;
    QString activeHighlighterId;
    bool highlighterDisabled = false;
    QList<PredefinedFilterConfig> predefinedFilters;
    QList<FavoriteEntryConfig> favorites;

    static QMap<QString, QString> defaultShortcuts() {
        return {
            {QStringLiteral("open"), QStringLiteral("Ctrl+O")},
            {QStringLiteral("closeTab"), QStringLiteral("Ctrl+W")},
            {QStringLiteral("nextTab"), QStringLiteral("Ctrl+Tab")},
            {QStringLiteral("search"), QStringLiteral("Ctrl+F")},
            {QStringLiteral("nextMatch"), QStringLiteral("F3")},
            {QStringLiteral("prevMatch"), QStringLiteral("Shift+F3")},
            {QStringLiteral("jumpToLine"), QStringLiteral("Ctrl+G")},
            {QStringLiteral("toggleBookmark"), QStringLiteral("Ctrl+B")},
            {QStringLiteral("nextBookmark"), QStringLiteral("F2")},
            {QStringLiteral("prevBookmark"), QStringLiteral("Shift+F2")},
            {QStringLiteral("sendToScratchpad"), QStringLiteral("Ctrl+Shift+D")},
            {QStringLiteral("preferences"), QStringLiteral("Ctrl+,")},
            {QStringLiteral("quit"), QStringLiteral("Ctrl+Q")},
            {QStringLiteral("toggleFollowTail"), QStringLiteral("Ctrl+Shift+T")},
        };
    }

    static HighlighterRuleSetConfig defaultSeverityHighlighterSet() {
        HighlighterRuleSetConfig set;
        set.id = QStringLiteral("default-severity");
        set.name = QStringLiteral("Default Severity");
        set.rules = {
            HighlighterRuleConfig{
                .id = QStringLiteral("sev-error"),
                .enabled = true,
                .pattern = QStringLiteral(R"(\b(ERROR|FATAL|CRITICAL)\b)"),
                .isRegex = true,
                .caseSensitive = true,
                .scope = HighlighterRuleScope::MatchSpan,
                .fgColorHex = QStringLiteral("#FCA5A5"),
                .bgColorHex = QString(),
            },
            HighlighterRuleConfig{
                .id = QStringLiteral("sev-warn"),
                .enabled = true,
                .pattern = QStringLiteral(R"(\b(WARN|WARNING)\b)"),
                .isRegex = true,
                .caseSensitive = true,
                .scope = HighlighterRuleScope::MatchSpan,
                .fgColorHex = QStringLiteral("#FCD34D"),
                .bgColorHex = QString(),
            },
            HighlighterRuleConfig{
                .id = QStringLiteral("sev-info"),
                .enabled = true,
                .pattern = QStringLiteral(R"(\bINFO\b)"),
                .isRegex = true,
                .caseSensitive = true,
                .scope = HighlighterRuleScope::MatchSpan,
                .fgColorHex = QStringLiteral("#7DD3FC"),
                .bgColorHex = QString(),
            },
            HighlighterRuleConfig{
                .id = QStringLiteral("sev-debug"),
                .enabled = true,
                .pattern = QStringLiteral(R"(\b(DEBUG|TRACE)\b)"),
                .isRegex = true,
                .caseSensitive = true,
                .scope = HighlighterRuleScope::MatchSpan,
                .fgColorHex = QStringLiteral("#94A3B8"),
                .bgColorHex = QString(),
            },
        };
        return set;
    }

    static QList<PredefinedFilterConfig> defaultPredefinedFilters() {
        return {
            {QStringLiteral("error"), QStringLiteral("ERROR"), QStringLiteral("ERROR"), false,
             true},
            {QStringLiteral("fatal"), QStringLiteral("FATAL"), QStringLiteral("FATAL"), false,
             true},
            {QStringLiteral("exception"), QStringLiteral("Exception"), QStringLiteral("Exception"),
             false, true},
            {QStringLiteral("timeout"), QStringLiteral("timeout"), QStringLiteral("timeout"), false,
             false},
            {QStringLiteral("http-5xx"), QStringLiteral("HTTP 5xx"),
             QStringLiteral(R"(\bHTTP/[12](?:\.\d)?\s+5\d\d\b|\bstatus[=: ]+5\d\d\b)"), true,
             false},
            {QStringLiteral("oom"), QStringLiteral("OOM"),
             QStringLiteral(R"(\b(OOM|OutOfMemory|Killed process)\b)"), true, false},
        };
    }

    static AppConfig defaults() {
        AppConfig cfg;
        cfg.schemaVersion = kCurrentSchemaVersion;
        cfg.shortcuts = defaultShortcuts();
        cfg.highlighterSets = {defaultSeverityHighlighterSet()};
        cfg.predefinedFilters = defaultPredefinedFilters();
        return cfg;
    }
};

} // namespace qlogg::app
