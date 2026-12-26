// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "PreferencesController.h"

#include "ApplicationController.h"
#include "ConfigStore.h"

#include "qlogg/core/StagingDir.h"

#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QKeyCombination>
#include <QKeySequence>
#include <QStyleHints>
#include <QVariantMap>

#include <utility>

namespace qlogg::app {

namespace {

[[nodiscard]] bool isStandaloneModifierKey(int key) noexcept {
    switch (key) {
    case 0:
    case Qt::Key_unknown:
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Meta:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_CapsLock:
    case Qt::Key_NumLock:
    case Qt::Key_ScrollLock:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_Hyper_L:
    case Qt::Key_Hyper_R:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] QKeySequence parseSequence(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    QKeySequence seq = QKeySequence::fromString(trimmed, QKeySequence::PortableText);
    if (seq.isEmpty()) {
        seq = QKeySequence::fromString(trimmed, QKeySequence::NativeText);
    }
    return seq;
}

} // namespace

PreferencesController* PreferencesController::s_instance = nullptr;

PreferencesController::PreferencesController(QObject* parent)
    : QObject(parent), m_config(AppConfig::defaults()),
      m_stagingDirectoryPath(
          QString::fromStdString(qlogg::core::StagingDir::defaultBaseDir().string())),
      m_thirdPartyNoticesText(loadThirdPartyNoticesText()) {
    if (const QStyleHints* hints = QGuiApplication::styleHints(); hints != nullptr) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (m_config.view.theme == QLatin1String("system")) {
                emit themeChanged();
            }
        });
    }
}

PreferencesController::PreferencesController(ConfigStore& configStore,
                                             ApplySettingsFn applyCallback, QObject* parent)
    : QObject(parent), m_configStore(&configStore), m_applyCallback(std::move(applyCallback)),
      m_config(configStore.currentConfig()), m_configReadOnly(configStore.isReadOnly()),
      m_configWarningMessage(configStore.lastLoadStatus().warningMessage),
      m_stagingDirectoryPath(
          QString::fromStdString(qlogg::core::StagingDir::defaultBaseDir().string())),
      m_thirdPartyNoticesText(loadThirdPartyNoticesText()) {
    if (const QStyleHints* hints = QGuiApplication::styleHints(); hints != nullptr) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (m_config.view.theme == QLatin1String("system")) {
                emit themeChanged();
            }
        });
    }
}

PreferencesController::~PreferencesController() {
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void PreferencesController::setInstance(PreferencesController* instance) {
    s_instance = instance;
}

// cppcheck-suppress constParameterPointer
PreferencesController* PreferencesController::create(QQmlEngine* qmlEngine, QJSEngine* jsEngine) {
    if (s_instance != nullptr) {
        if (jsEngine != nullptr) {
            QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
        }
        return s_instance;
    }
    return new PreferencesController(qmlEngine);
}

void PreferencesController::setApplyCallback(ApplySettingsFn callback) {
    m_applyCallback = std::move(callback);
}

void PreferencesController::reloadFromStore() {
    if (m_configStore == nullptr) {
        return;
    }
    m_config = m_configStore->currentConfig();
    const bool newReadOnly = m_configStore->isReadOnly();
    const QString newWarning = m_configStore->lastLoadStatus().warningMessage;
    const bool statusChanged =
        (m_configReadOnly != newReadOnly) || (m_configWarningMessage != newWarning);
    m_configReadOnly = newReadOnly;
    m_configWarningMessage = newWarning;
    ++m_shortcutsRevision;

    emit themeChanged();
    emit settingsChanged();
    emit shortcutsChanged();
    if (statusChanged) {
        emit configStatusChanged();
    }
}

void PreferencesController::persistAndApply() {
    if (m_configStore != nullptr && !m_configStore->isReadOnly()) {
        static_cast<void>(m_configStore->saveConfig(m_config));
    }
    if (m_applyCallback) {
        m_applyCallback(m_config);
    }
}

void PreferencesController::setPerTabCacheMiB(int mib) {
    const int clamped = ConfigStore::clampPerTabCacheMiB(mib);
    if (m_config.engine.perTabCacheMiB == clamped) {
        return;
    }
    m_config.engine.perTabCacheMiB = clamped;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setGlobalCacheMiB(int mib) {
    const int clamped = ConfigStore::clampGlobalCacheMiB(mib);
    if (m_config.engine.globalCacheMiB == clamped) {
        return;
    }
    m_config.engine.globalCacheMiB = clamped;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setEnableVectorscan(bool enabled) {
    if (m_config.engine.enableVectorscan == enabled) {
        return;
    }
    m_config.engine.enableVectorscan = enabled;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setWorkerThreads(int count) {
    const int clamped = ConfigStore::clampWorkerThreads(count);
    if (m_config.engine.workerThreads == clamped) {
        return;
    }
    m_config.engine.workerThreads = clamped;
    persistAndApply();
    emit settingsChanged();
}

int PreferencesController::effectiveWorkerThreads() const noexcept {
    if (m_config.engine.workerThreads == 0) {
        return static_cast<int>(ApplicationController::autoWorkerThreadCount());
    }
    return m_config.engine.workerThreads;
}

void PreferencesController::setTheme(const QString& theme) {
    const QString normalized = ConfigStore::normalizeTheme(theme);
    if (m_config.view.theme == normalized) {
        return;
    }
    m_config.view.theme = normalized;
    persistAndApply();
    emit themeChanged();
    emit settingsChanged();
}

bool PreferencesController::isDarkTheme() const noexcept {
    if (m_config.view.theme == QLatin1String("light")) {
        return false;
    }
    if (m_config.view.theme == QLatin1String("system")) {
        if (const QStyleHints* hints = QGuiApplication::styleHints(); hints != nullptr) {
            if (hints->colorScheme() == Qt::ColorScheme::Light) {
                return false;
            }
        }
        return true;
    }
    return true;
}

void PreferencesController::setMonoFontSizePx(int px) {
    const int clamped = ConfigStore::clampMonoFontSizePx(px);
    if (m_config.view.monoFontSizePx == clamped) {
        return;
    }
    m_config.view.monoFontSizePx = clamped;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setWrapLines(bool wrap) {
    if (m_config.view.wrapLines == wrap) {
        return;
    }
    m_config.view.wrapLines = wrap;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setShowLineNumbers(bool show) {
    if (m_config.view.showLineNumbers == show) {
        return;
    }
    m_config.view.showLineNumbers = show;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setShowOverviewBar(bool show) {
    if (m_config.view.showOverviewBar == show) {
        return;
    }
    m_config.view.showOverviewBar = show;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setSplitRatio(double ratio) {
    const double clamped = ConfigStore::clampSplitRatio(ratio);
    if (qFuzzyCompare(m_config.view.splitRatio, clamped)) {
        return;
    }
    m_config.view.splitRatio = clamped;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setDefaultFallbackEncoding(const QString& encodingName) {
    const QString normalized = ConfigStore::normalizeEncodingName(encodingName);
    if (m_config.encoding.defaultFallback == normalized) {
        return;
    }
    m_config.encoding.defaultFallback = normalized;
    persistAndApply();
    emit settingsChanged();
}

QStringList PreferencesController::availableEncodings() {
    return {
        QStringLiteral("UTF-8"),        QStringLiteral("UTF-16LE"),  QStringLiteral("UTF-16BE"),
        QStringLiteral("UTF-32LE"),     QStringLiteral("UTF-32BE"),  QStringLiteral("ISO-8859-1"),
        QStringLiteral("windows-1252"), QStringLiteral("Shift_JIS"), QStringLiteral("GB18030"),
        QStringLiteral("EUC-KR"),
    };
}

void PreferencesController::setPollIntervalMs(int intervalMs) {
    const int clamped = ConfigStore::clampPollIntervalMs(intervalMs);
    if (m_config.encoding.pollIntervalMs == clamped) {
        return;
    }
    m_config.encoding.pollIntervalMs = clamped;
    persistAndApply();
    emit settingsChanged();
}

void PreferencesController::setCacheQuotaGiB(int gib) {
    const int clamped = ConfigStore::clampCacheQuotaGiB(gib);
    if (m_config.archives.cacheQuotaGiB == clamped) {
        return;
    }
    m_config.archives.cacheQuotaGiB = clamped;
    persistAndApply();
    emit settingsChanged();
}

QVariantList PreferencesController::shortcutEntries() const {
    const QMap<QString, QString> defaults = AppConfig::defaultShortcuts();
    const QStringList ordered = orderedShortcutActionIds();
    QVariantList result;
    result.reserve(ordered.size());
    for (const QString& actionId : ordered) {
        QVariantMap entry;
        entry.insert(QStringLiteral("actionId"), actionId);
        entry.insert(QStringLiteral("label"), actionDisplayName(actionId));
        entry.insert(QStringLiteral("sequence"), m_config.shortcuts.value(actionId));
        entry.insert(QStringLiteral("defaultSequence"), defaults.value(actionId));
        result.append(entry);
    }
    return result;
}

QString PreferencesController::appVersion() const {
    const QString version = QCoreApplication::applicationVersion();
    return version.isEmpty() ? QStringLiteral("0.1.0") : version;
}

QString PreferencesController::appId() const {
    return QStringLiteral("io.github.jatkeshave.QLogg");
}

QString PreferencesController::licenseId() const {
    return QStringLiteral("Apache-2.0");
}

QString PreferencesController::configFilePath() const {
    if (m_configStore != nullptr) {
        return m_configStore->configFilePath();
    }
    return ConfigStore::defaultConfigDir() + QStringLiteral("/config.json");
}

QString PreferencesController::shortcutForAction(const QString& actionId) const {
    return m_config.shortcuts.value(actionId);
}

QString PreferencesController::formatKeyCombination(int key, int modifiers) const {
    if (isStandaloneModifierKey(key)) {
        return {};
    }

    int normalizedKey = key;
    if (normalizedKey == Qt::Key_Backtab) {
        normalizedKey = Qt::Key_Tab;
    }

    const auto mods =
        Qt::KeyboardModifiers::fromInt(static_cast<Qt::KeyboardModifiers::Int>(modifiers)) &
        (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    const QKeyCombination combo(mods, static_cast<Qt::Key>(normalizedKey));
    return QKeySequence(combo).toString(QKeySequence::PortableText);
}

QString PreferencesController::recordShortcut(const QString& actionId, const QString& sequence) {
    if (!orderedShortcutActionIds().contains(actionId)) {
        return tr("Unknown shortcut action '%1'.").arg(actionId);
    }

    const QKeySequence candidate = parseSequence(sequence);
    if (candidate.isEmpty()) {
        return tr("Enter a valid key combination.");
    }

    const QString normalized = candidate.toString(QKeySequence::PortableText);
    for (auto it = m_config.shortcuts.cbegin(); it != m_config.shortcuts.cend(); ++it) {
        if (it.key() == actionId || it.value().trimmed().isEmpty()) {
            continue;
        }
        const QKeySequence existing = parseSequence(it.value());
        if (!existing.isEmpty() && existing == candidate) {
            return tr("Shortcut '%1' is already assigned to '%2'.")
                .arg(normalized, actionDisplayName(it.key()));
        }
    }

    if (m_config.shortcuts.value(actionId) == normalized) {
        return {};
    }

    m_config.shortcuts.insert(actionId, normalized);
    ++m_shortcutsRevision;
    persistAndApply();
    emit shortcutsChanged();
    return {};
}

void PreferencesController::removeShortcut(const QString& actionId) {
    if (!orderedShortcutActionIds().contains(actionId)) {
        return;
    }
    if (m_config.shortcuts.value(actionId).isEmpty()) {
        return;
    }
    m_config.shortcuts.insert(actionId, QString());
    ++m_shortcutsRevision;
    persistAndApply();
    emit shortcutsChanged();
}

void PreferencesController::restoreDefaultShortcuts() {
    m_config.shortcuts = AppConfig::defaultShortcuts();
    ++m_shortcutsRevision;
    persistAndApply();
    emit shortcutsChanged();
}

void PreferencesController::resetAllToDefaults() {
    const AppConfig defaults = AppConfig::defaults();
    m_config.engine = defaults.engine;
    m_config.view = defaults.view;
    m_config.encoding = defaults.encoding;
    m_config.archives = defaults.archives;
    m_config.shortcuts = defaults.shortcuts;
    ++m_shortcutsRevision;
    persistAndApply();
    emit themeChanged();
    emit settingsChanged();
    emit shortcutsChanged();
}

QString PreferencesController::actionDisplayName(const QString& actionId) {
    if (actionId == QLatin1String("open")) {
        return tr("Open File");
    }
    if (actionId == QLatin1String("closeTab")) {
        return tr("Close Tab");
    }
    if (actionId == QLatin1String("nextTab")) {
        return tr("Next Tab");
    }
    if (actionId == QLatin1String("search")) {
        return tr("Find / Search");
    }
    if (actionId == QLatin1String("nextMatch")) {
        return tr("Next Match");
    }
    if (actionId == QLatin1String("prevMatch")) {
        return tr("Previous Match");
    }
    if (actionId == QLatin1String("jumpToLine")) {
        return tr("Jump to Line");
    }
    if (actionId == QLatin1String("toggleBookmark")) {
        return tr("Toggle Bookmark");
    }
    if (actionId == QLatin1String("nextBookmark")) {
        return tr("Next Bookmark");
    }
    if (actionId == QLatin1String("prevBookmark")) {
        return tr("Previous Bookmark");
    }
    if (actionId == QLatin1String("sendToScratchpad")) {
        return tr("Send Selection to Scratchpad");
    }
    if (actionId == QLatin1String("preferences")) {
        return tr("Preferences");
    }
    if (actionId == QLatin1String("quit")) {
        return tr("Quit");
    }
    if (actionId == QLatin1String("toggleFollowTail")) {
        return tr("Toggle Follow Tail");
    }
    return actionId;
}

QStringList PreferencesController::orderedShortcutActionIds() {
    return {
        QStringLiteral("open"),
        QStringLiteral("closeTab"),
        QStringLiteral("nextTab"),
        QStringLiteral("search"),
        QStringLiteral("nextMatch"),
        QStringLiteral("prevMatch"),
        QStringLiteral("jumpToLine"),
        QStringLiteral("toggleBookmark"),
        QStringLiteral("nextBookmark"),
        QStringLiteral("prevBookmark"),
        QStringLiteral("sendToScratchpad"),
        QStringLiteral("preferences"),
        QStringLiteral("quit"),
        QStringLiteral("toggleFollowTail"),
    };
}

QString PreferencesController::loadThirdPartyNoticesText(const QString& resourcePath) {
    QFile resFile(resourcePath);
    if (resFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString::fromUtf8(resFile.readAll());
    }

    // Fallback when running unit tests that do not embed qlogg's legal_notices resource bundle.
    return QStringLiteral("QLogg — Apache-2.0 (io.github.jatkeshave.QLogg)\n\n"
                          "Third-Party Components:\n"
                          "- Qt 6 (LGPL-3.0-only, dynamically linked)\n"
                          "- Vectorscan (BSD-3-Clause)\n"
                          "- libpcre2-8 (BSD-3-Clause with PCRE2 exception)\n"
                          "- CRoaring (Apache-2.0)\n"
                          "- libarchive (BSD-2-Clause)\n"
                          "- uchardet (MPL-1.1 OR GPL-2.0-or-later OR LGPL-2.1-or-later)\n"
                          "- zlib, zstd, liblzma, libbz2\n"
                          "- Bundled fonts: Space Grotesk, Inter, JetBrains Mono (OFL-1.1)\n");
}

} // namespace qlogg::app
