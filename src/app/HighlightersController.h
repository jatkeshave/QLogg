// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "AppConfig.h"

#include <QJSEngine>
#include <QList>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace qlogg::app {

class ConfigStore;

// Screen 2 controller. Edits a working copy of AppConfig::highlighterSets; saveRuleSet() persists
// it to ConfigStore and emits ruleSetsSaved() (ApplicationController rebuilds its
// HighlighterEngine snapshot and broadcasts highlighterSnapshotChanged()).
class HighlightersController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    // [{ id, name, ruleCount }]
    Q_PROPERTY(QVariantList ruleSets READ ruleSets NOTIFY ruleSetsChanged)
    Q_PROPERTY(int activeSetIndex READ activeSetIndex WRITE selectSet NOTIFY activeSetChanged)
    Q_PROPERTY(QString activeSetName READ activeSetName NOTIFY activeSetChanged)
    // [{ id, enabled, pattern, isRegex, caseSensitive, scope ("WholeLine"|"MatchSpan"),
    //    fgColor ("#RRGGBB" or ""), bgColor ("#RRGGBB" or "") }]
    Q_PROPERTY(QVariantList activeSetRules READ activeSetRules NOTIFY activeSetChanged)
    // 4 fixed lines: [{ text, level, baseFg, baseBg,
    //                   spans: [{ start, length, fg, bg }] }] (start/length in QString units)
    Q_PROPERTY(QVariantList previewLines READ previewLines NOTIFY previewLinesChanged)
    Q_PROPERTY(QString validationError READ validationError NOTIFY validationErrorChanged)
    Q_PROPERTY(bool dirty READ isDirty NOTIFY dirtyChanged)
    Q_PROPERTY(int maxRuleSets READ maxRuleSets CONSTANT)
    Q_PROPERTY(int maxRulesPerSet READ maxRulesPerSet CONSTANT)
    Q_PROPERTY(int maxPatternBytes READ maxPatternBytes CONSTANT)

public:
    static constexpr int kMaxRuleSets = 16;
    static constexpr int kMaxRulesPerSet = 16;
    static constexpr int kMaxPatternBytes = 512;
    static constexpr qint64 kMaxImportBytes = 1024 * 1024;

    // No default argument: Qt 6.8 QML_SINGLETON ignores create() if default-constructible.
    explicit HighlightersController(QObject* parent);
    explicit HighlightersController(ConfigStore& configStore, QObject* parent = nullptr);
    ~HighlightersController() override;

    HighlightersController(const HighlightersController&) = delete;
    HighlightersController& operator=(const HighlightersController&) = delete;
    HighlightersController(HighlightersController&&) = delete;
    HighlightersController& operator=(HighlightersController&&) = delete;

    static void setInstance(HighlightersController* instance);
    static HighlightersController* instance() noexcept {
        return s_instance;
    }
    static HighlightersController* create(QQmlEngine* qmlEngine, QJSEngine* jsEngine);

    // Replaces the working copy (e.g. after ConfigStore load) and clears dirty state.
    void reloadFromStore();
    void setRuleSets(const QList<HighlighterRuleSetConfig>& sets);
    const QList<HighlighterRuleSetConfig>& ruleSetConfigs() const noexcept {
        return m_sets;
    }

    QVariantList ruleSets() const;
    int activeSetIndex() const noexcept {
        return m_activeSetIndex;
    }
    QString activeSetName() const;
    QVariantList activeSetRules() const;
    QVariantList previewLines() const {
        return m_previewLines;
    }
    QString validationError() const {
        return m_validationError;
    }
    bool isDirty() const noexcept {
        return m_dirty;
    }
    static int maxRuleSets() noexcept {
        return kMaxRuleSets;
    }
    static int maxRulesPerSet() noexcept {
        return kMaxRulesPerSet;
    }
    static int maxPatternBytes() noexcept {
        return kMaxPatternBytes;
    }

    Q_INVOKABLE bool addSet(const QString& name);
    Q_INVOKABLE bool deleteSet(int index);
    Q_INVOKABLE void selectSet(int index);
    Q_INVOKABLE bool renameSet(int index, const QString& name);
    Q_INVOKABLE bool addRule();
    // fields keys (all optional): enabled, pattern, isRegex, caseSensitive, scope, fgColor, bgColor
    Q_INVOKABLE bool updateRule(int row, const QVariantMap& fields);
    Q_INVOKABLE bool moveRuleUp(int row);
    Q_INVOKABLE bool moveRuleDown(int row);
    Q_INVOKABLE bool deleteRule(int row);
    Q_INVOKABLE bool saveRuleSet();
    Q_INVOKABLE bool importJson(const QUrl& fileUrl);
    Q_INVOKABLE bool exportJson(const QUrl& fileUrl);
    Q_INVOKABLE void clearValidationError();

    // Validation helpers (also used by tests).
    static bool isValidHexColor(const QString& color);
    static QString validateRule(const HighlighterRuleConfig& rule);
    static QString validateRuleSets(const QList<HighlighterRuleSetConfig>& sets);
    // Parses `{ schemaVersion: 1, ruleSets: [...] }`; returns empty error string on success.
    static QString parseRuleSetsJson(const QByteArray& json, QList<HighlighterRuleSetConfig>& out);
    static QByteArray serializeRuleSetsJson(const QList<HighlighterRuleSetConfig>& sets);
    static QStringList previewSampleLines();

signals:
    void ruleSetsChanged();
    void activeSetChanged();
    void previewLinesChanged();
    void validationErrorChanged();
    void dirtyChanged();
    void ruleSetsSaved();

private:
    void setValidationError(const QString& message);
    void markDirty();
    void emitAllChanged();
    void rebuildPreview();
    HighlighterRuleSetConfig* activeSet();
    QString uniqueId(const QString& prefix) const;

    static HighlightersController* s_instance;

    ConfigStore* m_configStore = nullptr;
    QList<HighlighterRuleSetConfig> m_sets;
    int m_activeSetIndex = -1;
    QVariantList m_previewLines;
    QString m_validationError;
    bool m_dirty = false;
};

} // namespace qlogg::app
