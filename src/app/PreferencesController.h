// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "AppConfig.h"

#include <QJSEngine>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <functional>

namespace qlogg::app {

class ConfigStore;

class PreferencesController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    // Category 1: Engine & Performance
    Q_PROPERTY(
        int perTabCacheMiB READ perTabCacheMiB WRITE setPerTabCacheMiB NOTIFY settingsChanged)
    Q_PROPERTY(
        int globalCacheMiB READ globalCacheMiB WRITE setGlobalCacheMiB NOTIFY settingsChanged)
    Q_PROPERTY(bool enableVectorscan READ enableVectorscan WRITE setEnableVectorscan NOTIFY
                   settingsChanged)
    Q_PROPERTY(int workerThreads READ workerThreads WRITE setWorkerThreads NOTIFY settingsChanged)
    Q_PROPERTY(int effectiveWorkerThreads READ effectiveWorkerThreads NOTIFY settingsChanged)

    // Category 2: View & Typography
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    Q_PROPERTY(bool isDarkTheme READ isDarkTheme NOTIFY themeChanged)
    Q_PROPERTY(
        int monoFontSizePx READ monoFontSizePx WRITE setMonoFontSizePx NOTIFY settingsChanged)
    Q_PROPERTY(bool wrapLines READ wrapLines WRITE setWrapLines NOTIFY settingsChanged)
    Q_PROPERTY(
        bool showLineNumbers READ showLineNumbers WRITE setShowLineNumbers NOTIFY settingsChanged)
    Q_PROPERTY(
        bool showOverviewBar READ showOverviewBar WRITE setShowOverviewBar NOTIFY settingsChanged)
    Q_PROPERTY(double splitRatio READ splitRatio WRITE setSplitRatio NOTIFY settingsChanged)

    // Category 3: Encoding & Tail
    Q_PROPERTY(QString defaultFallbackEncoding READ defaultFallbackEncoding WRITE
                   setDefaultFallbackEncoding NOTIFY settingsChanged)
    Q_PROPERTY(QStringList availableEncodings READ availableEncodings CONSTANT)
    Q_PROPERTY(
        int pollIntervalMs READ pollIntervalMs WRITE setPollIntervalMs NOTIFY settingsChanged)

    // Category 4: Archives & Cache
    Q_PROPERTY(QString stagingDirectoryPath READ stagingDirectoryPath CONSTANT)
    Q_PROPERTY(int cacheQuotaGiB READ cacheQuotaGiB WRITE setCacheQuotaGiB NOTIFY settingsChanged)

    // Category 5: Keyboard Shortcuts
    Q_PROPERTY(QVariantList shortcutEntries READ shortcutEntries NOTIFY shortcutsChanged)
    Q_PROPERTY(int shortcutsRevision READ shortcutsRevision NOTIFY shortcutsChanged)

    // Category 6: About & Licenses / Config status
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString appId READ appId CONSTANT)
    Q_PROPERTY(QString licenseId READ licenseId CONSTANT)
    Q_PROPERTY(QString configFilePath READ configFilePath CONSTANT)
    Q_PROPERTY(int configSchemaVersion READ configSchemaVersion NOTIFY settingsChanged)
    Q_PROPERTY(bool configReadOnly READ configReadOnly NOTIFY configStatusChanged)
    Q_PROPERTY(QString configWarningMessage READ configWarningMessage NOTIFY configStatusChanged)
    Q_PROPERTY(QString thirdPartyNoticesText READ thirdPartyNoticesText CONSTANT)

public:
    using ApplySettingsFn = std::function<void(const AppConfig&)>;

    // No default argument: Qt 6.8 QML_SINGLETON ignores create() if default-constructible.
    explicit PreferencesController(QObject* parent);
    explicit PreferencesController(ConfigStore& configStore, ApplySettingsFn applyCallback = {},
                                   QObject* parent = nullptr);
    ~PreferencesController() override;

    PreferencesController(const PreferencesController&) = delete;
    PreferencesController& operator=(const PreferencesController&) = delete;
    PreferencesController(PreferencesController&&) = delete;
    PreferencesController& operator=(PreferencesController&&) = delete;

    static void setInstance(PreferencesController* instance);
    static PreferencesController* instance() noexcept {
        return s_instance;
    }
    static PreferencesController* create(QQmlEngine* qmlEngine, QJSEngine* jsEngine);

    void setApplyCallback(ApplySettingsFn callback);
    void reloadFromStore();

    int perTabCacheMiB() const noexcept {
        return m_config.engine.perTabCacheMiB;
    }
    void setPerTabCacheMiB(int mib);

    int globalCacheMiB() const noexcept {
        return m_config.engine.globalCacheMiB;
    }
    void setGlobalCacheMiB(int mib);

    bool enableVectorscan() const noexcept {
        return m_config.engine.enableVectorscan;
    }
    void setEnableVectorscan(bool enabled);

    int workerThreads() const noexcept {
        return m_config.engine.workerThreads;
    }
    void setWorkerThreads(int count);

    int effectiveWorkerThreads() const noexcept;

    QString theme() const {
        return m_config.view.theme;
    }
    void setTheme(const QString& theme);

    bool isDarkTheme() const noexcept;

    int monoFontSizePx() const noexcept {
        return m_config.view.monoFontSizePx;
    }
    void setMonoFontSizePx(int px);

    bool wrapLines() const noexcept {
        return m_config.view.wrapLines;
    }
    void setWrapLines(bool wrap);

    bool showLineNumbers() const noexcept {
        return m_config.view.showLineNumbers;
    }
    void setShowLineNumbers(bool show);

    bool showOverviewBar() const noexcept {
        return m_config.view.showOverviewBar;
    }
    void setShowOverviewBar(bool show);

    double splitRatio() const noexcept {
        return m_config.view.splitRatio;
    }
    void setSplitRatio(double ratio);

    QString defaultFallbackEncoding() const {
        return m_config.encoding.defaultFallback;
    }
    void setDefaultFallbackEncoding(const QString& encodingName);

    static QStringList availableEncodings();

    int pollIntervalMs() const noexcept {
        return m_config.encoding.pollIntervalMs;
    }
    void setPollIntervalMs(int intervalMs);

    QString stagingDirectoryPath() const {
        return m_stagingDirectoryPath;
    }

    int cacheQuotaGiB() const noexcept {
        return m_config.archives.cacheQuotaGiB;
    }
    void setCacheQuotaGiB(int gib);

    QVariantList shortcutEntries() const;
    int shortcutsRevision() const noexcept {
        return m_shortcutsRevision;
    }

    QString appVersion() const;
    QString appId() const;
    QString licenseId() const;
    QString configFilePath() const;
    int configSchemaVersion() const noexcept {
        return m_config.schemaVersion;
    }
    bool configReadOnly() const noexcept {
        return m_configReadOnly;
    }
    QString configWarningMessage() const {
        return m_configWarningMessage;
    }
    QString thirdPartyNoticesText() const {
        return m_thirdPartyNoticesText;
    }

    const AppConfig& config() const noexcept {
        return m_config;
    }

    Q_INVOKABLE QString shortcutForAction(const QString& actionId) const;
    Q_INVOKABLE QString formatKeyCombination(int key, int modifiers) const;
    Q_INVOKABLE QString recordShortcut(const QString& actionId, const QString& sequence);
    Q_INVOKABLE void removeShortcut(const QString& actionId);
    Q_INVOKABLE void restoreDefaultShortcuts();
    Q_INVOKABLE void resetAllToDefaults();

    static QString actionDisplayName(const QString& actionId);
    static QStringList orderedShortcutActionIds();
    static QString loadThirdPartyNoticesText(
        const QString& resourcePath = QStringLiteral(":/legal/THIRD_PARTY_NOTICES.md"));

signals:
    void themeChanged();
    void settingsChanged();
    void shortcutsChanged();
    void configStatusChanged();

private:
    void persistAndApply();

    static PreferencesController* s_instance;

    ConfigStore* m_configStore = nullptr;
    ApplySettingsFn m_applyCallback;
    AppConfig m_config;
    bool m_configReadOnly = false;
    QString m_configWarningMessage;
    QString m_stagingDirectoryPath;
    QString m_thirdPartyNoticesText;
    int m_shortcutsRevision = 0;
};

} // namespace qlogg::app
