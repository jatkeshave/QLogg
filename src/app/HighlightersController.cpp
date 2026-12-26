// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "HighlightersController.h"

#include "ConfigStore.h"

#include "qlogg/core/HighlighterEngine.h"

#include <QColor>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>

namespace qlogg::app {

namespace {

constexpr int kImportSchemaVersion = 1;

QString scopeToQml(HighlighterRuleScope scope) {
    return scope == HighlighterRuleScope::WholeLine ? QStringLiteral("WholeLine")
                                                    : QStringLiteral("MatchSpan");
}

bool parseScope(const QString& text, HighlighterRuleScope& out) {
    const QString lowered = text.trimmed().toLower();
    if (lowered == QLatin1String("wholeline")) {
        out = HighlighterRuleScope::WholeLine;
        return true;
    }
    if (lowered == QLatin1String("matchspan")) {
        out = HighlighterRuleScope::MatchSpan;
        return true;
    }
    return false;
}

qlogg::core::HighlighterRule toCoreRule(const HighlighterRuleConfig& rule) {
    qlogg::core::HighlighterRule core;
    core.id = rule.id.toStdString();
    core.enabled = rule.enabled;
    core.pattern = rule.pattern.toStdString();
    core.isRegex = rule.isRegex;
    core.caseSensitive = rule.caseSensitive;
    core.scope = rule.scope == HighlighterRuleScope::WholeLine
                     ? qlogg::core::HighlighterScope::WholeLine
                     : qlogg::core::HighlighterScope::MatchSpan;
    core.fgColorHex = rule.fgColorHex.toStdString();
    core.bgColorHex = rule.bgColorHex.toStdString();
    return core;
}

qlogg::core::HighlighterRuleSet toCoreSet(const HighlighterRuleSetConfig& set) {
    qlogg::core::HighlighterRuleSet core;
    core.id = set.id.toStdString();
    core.name = set.name.toStdString();
    core.rules.reserve(static_cast<std::size_t>(set.rules.size()));
    for (const HighlighterRuleConfig& rule : set.rules) {
        core.rules.push_back(toCoreRule(rule));
    }
    return core;
}

QString rgbaToHex(std::uint32_t rgba) {
    if (rgba == 0U) {
        return {};
    }
    return QColor::fromRgba(rgba).name(QColor::HexRgb).toUpper();
}

// Converts a UTF-8 byte offset within `utf8` into a QString (UTF-16) offset.
qsizetype utf16Offset(const QByteArray& utf8, std::uint32_t byteOffset) {
    const qsizetype clamped = std::min<qsizetype>(static_cast<qsizetype>(byteOffset), utf8.size());
    return QString::fromUtf8(utf8.constData(), clamped).size();
}

QString colorField(const QJsonObject& obj, const QString& key, const QString& alias) {
    if (obj.contains(key)) {
        return obj.value(key).toString();
    }
    return obj.value(alias).toString();
}

} // namespace

HighlightersController* HighlightersController::s_instance = nullptr;

HighlightersController::HighlightersController(QObject* parent) : QObject(parent) {
    setRuleSets({AppConfig::defaultSeverityHighlighterSet()});
}

HighlightersController::HighlightersController(ConfigStore& configStore, QObject* parent)
    : QObject(parent), m_configStore(&configStore) {
    reloadFromStore();
}

HighlightersController::~HighlightersController() {
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void HighlightersController::setInstance(HighlightersController* instance) {
    s_instance = instance;
}

HighlightersController* HighlightersController::create(QQmlEngine* qmlEngine,
                                                       // cppcheck-suppress constParameterPointer
                                                       QJSEngine* jsEngine) {
    if (s_instance != nullptr) {
        if (jsEngine != nullptr) {
            QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
        }
        return s_instance;
    }
    return new HighlightersController(qmlEngine);
}

void HighlightersController::reloadFromStore() {
    if (m_configStore == nullptr) {
        return;
    }
    setRuleSets(m_configStore->currentConfig().highlighterSets);
}

void HighlightersController::setRuleSets(const QList<HighlighterRuleSetConfig>& sets) {
    m_sets = sets;
    m_activeSetIndex = m_sets.isEmpty() ? -1 : 0;
    m_dirty = false;
    emitAllChanged();
    emit dirtyChanged();
}

QVariantList HighlightersController::ruleSets() const {
    QVariantList list;
    list.reserve(m_sets.size());
    for (const HighlighterRuleSetConfig& set : m_sets) {
        list.append(QVariantMap{
            {QStringLiteral("id"), set.id},
            {QStringLiteral("name"), set.name},
            {QStringLiteral("ruleCount"), static_cast<int>(set.rules.size())},
        });
    }
    return list;
}

QString HighlightersController::activeSetName() const {
    if (m_activeSetIndex < 0 || m_activeSetIndex >= m_sets.size()) {
        return {};
    }
    return m_sets.at(m_activeSetIndex).name;
}

QVariantList HighlightersController::activeSetRules() const {
    QVariantList list;
    if (m_activeSetIndex < 0 || m_activeSetIndex >= m_sets.size()) {
        return list;
    }
    const HighlighterRuleSetConfig& set = m_sets.at(m_activeSetIndex);
    list.reserve(set.rules.size());
    for (const HighlighterRuleConfig& rule : set.rules) {
        list.append(QVariantMap{
            {QStringLiteral("id"), rule.id},
            {QStringLiteral("enabled"), rule.enabled},
            {QStringLiteral("pattern"), rule.pattern},
            {QStringLiteral("isRegex"), rule.isRegex},
            {QStringLiteral("caseSensitive"), rule.caseSensitive},
            {QStringLiteral("scope"), scopeToQml(rule.scope)},
            {QStringLiteral("fgColor"), rule.fgColorHex},
            {QStringLiteral("bgColor"), rule.bgColorHex},
        });
    }
    return list;
}

HighlighterRuleSetConfig* HighlightersController::activeSet() {
    if (m_activeSetIndex < 0 || m_activeSetIndex >= m_sets.size()) {
        return nullptr;
    }
    return &m_sets[m_activeSetIndex];
}

QString HighlightersController::uniqueId(const QString& prefix) const {
    QSet<QString> used;
    for (const HighlighterRuleSetConfig& set : m_sets) {
        used.insert(set.id);
        for (const HighlighterRuleConfig& rule : set.rules) {
            used.insert(rule.id);
        }
    }
    for (int n = 1;; ++n) {
        const QString candidate = QStringLiteral("%1-%2").arg(prefix).arg(n);
        if (!used.contains(candidate)) {
            return candidate;
        }
    }
}

bool HighlightersController::addSet(const QString& name) {
    if (m_sets.size() >= kMaxRuleSets) {
        setValidationError(tr("At most %1 rule sets are allowed.").arg(kMaxRuleSets));
        return false;
    }
    HighlighterRuleSetConfig set;
    set.id = uniqueId(QStringLiteral("set"));
    const QString trimmed = name.trimmed();
    set.name = trimmed.isEmpty() ? tr("New Rule Set") : trimmed;
    m_sets.append(std::move(set));
    m_activeSetIndex = static_cast<int>(m_sets.size()) - 1;
    clearValidationError();
    markDirty();
    emitAllChanged();
    return true;
}

bool HighlightersController::deleteSet(int index) {
    if (index < 0 || index >= m_sets.size()) {
        return false;
    }
    m_sets.removeAt(index);
    if (m_sets.isEmpty()) {
        m_activeSetIndex = -1;
    } else if (m_activeSetIndex >= m_sets.size()) {
        m_activeSetIndex = static_cast<int>(m_sets.size()) - 1;
    } else if (m_activeSetIndex > index) {
        --m_activeSetIndex;
    }
    clearValidationError();
    markDirty();
    emitAllChanged();
    return true;
}

void HighlightersController::selectSet(int index) {
    if (index < 0 || index >= m_sets.size() || index == m_activeSetIndex) {
        return;
    }
    m_activeSetIndex = index;
    emit activeSetChanged();
    rebuildPreview();
}

bool HighlightersController::renameSet(int index, const QString& name) {
    const QString trimmed = name.trimmed();
    if (index < 0 || index >= m_sets.size() || trimmed.isEmpty()) {
        return false;
    }
    if (m_sets[index].name == trimmed) {
        return true;
    }
    m_sets[index].name = trimmed;
    markDirty();
    emit ruleSetsChanged();
    emit activeSetChanged();
    return true;
}

bool HighlightersController::addRule() {
    HighlighterRuleSetConfig* set = activeSet();
    if (set == nullptr) {
        setValidationError(tr("Create or select a rule set first."));
        return false;
    }
    if (set->rules.size() >= kMaxRulesPerSet) {
        setValidationError(tr("At most %1 rules per set are allowed.").arg(kMaxRulesPerSet));
        return false;
    }
    HighlighterRuleConfig rule;
    rule.id = uniqueId(QStringLiteral("rule"));
    rule.enabled = true;
    rule.pattern = QStringLiteral("ERROR");
    rule.isRegex = false;
    rule.caseSensitive = true;
    rule.scope = HighlighterRuleScope::MatchSpan;
    rule.fgColorHex = QStringLiteral("#FCA5A5");
    set->rules.append(std::move(rule));
    clearValidationError();
    markDirty();
    emitAllChanged();
    return true;
}

bool HighlightersController::updateRule(int row, const QVariantMap& fields) {
    HighlighterRuleSetConfig* set = activeSet();
    if (set == nullptr || row < 0 || row >= set->rules.size()) {
        return false;
    }
    HighlighterRuleConfig updated = set->rules.at(row);
    if (fields.contains(QStringLiteral("enabled"))) {
        updated.enabled = fields.value(QStringLiteral("enabled")).toBool();
    }
    if (fields.contains(QStringLiteral("pattern"))) {
        updated.pattern = fields.value(QStringLiteral("pattern")).toString();
    }
    if (fields.contains(QStringLiteral("isRegex"))) {
        updated.isRegex = fields.value(QStringLiteral("isRegex")).toBool();
    }
    if (fields.contains(QStringLiteral("caseSensitive"))) {
        updated.caseSensitive = fields.value(QStringLiteral("caseSensitive")).toBool();
    }
    if (fields.contains(QStringLiteral("scope"))) {
        HighlighterRuleScope scope = updated.scope;
        if (!parseScope(fields.value(QStringLiteral("scope")).toString(), scope)) {
            setValidationError(tr("Scope must be WholeLine or MatchSpan."));
            return false;
        }
        updated.scope = scope;
    }
    if (fields.contains(QStringLiteral("fgColor"))) {
        updated.fgColorHex = fields.value(QStringLiteral("fgColor")).toString().trimmed();
    }
    if (fields.contains(QStringLiteral("bgColor"))) {
        updated.bgColorHex = fields.value(QStringLiteral("bgColor")).toString().trimmed();
    }

    // Always store the edit so the user can keep typing; surface validation inline.
    set->rules[row] = updated;
    const QString error = validateRule(updated);
    if (error.isEmpty()) {
        clearValidationError();
    } else {
        setValidationError(tr("Rule %1: %2").arg(row + 1).arg(error));
    }
    markDirty();
    emit ruleSetsChanged();
    emit activeSetChanged();
    rebuildPreview();
    return error.isEmpty();
}

bool HighlightersController::moveRuleUp(int row) {
    HighlighterRuleSetConfig* set = activeSet();
    if (set == nullptr || row <= 0 || row >= set->rules.size()) {
        return false;
    }
    set->rules.swapItemsAt(row, row - 1);
    markDirty();
    emit activeSetChanged();
    rebuildPreview();
    return true;
}

bool HighlightersController::moveRuleDown(int row) {
    HighlighterRuleSetConfig* set = activeSet();
    if (set == nullptr || row < 0 || row + 1 >= set->rules.size()) {
        return false;
    }
    set->rules.swapItemsAt(row, row + 1);
    markDirty();
    emit activeSetChanged();
    rebuildPreview();
    return true;
}

bool HighlightersController::deleteRule(int row) {
    HighlighterRuleSetConfig* set = activeSet();
    if (set == nullptr || row < 0 || row >= set->rules.size()) {
        return false;
    }
    set->rules.removeAt(row);
    clearValidationError();
    markDirty();
    emitAllChanged();
    return true;
}

bool HighlightersController::saveRuleSet() {
    const QString error = validateRuleSets(m_sets);
    if (!error.isEmpty()) {
        setValidationError(error);
        return false;
    }
    if (m_configStore != nullptr) {
        AppConfig cfg = m_configStore->currentConfig();
        cfg.highlighterSets = m_sets;
        QString saveError;
        if (!m_configStore->saveConfig(cfg, &saveError)) {
            setValidationError(tr("Failed to save rule sets: %1").arg(saveError));
            return false;
        }
    }
    clearValidationError();
    if (m_dirty) {
        m_dirty = false;
        emit dirtyChanged();
    }
    emit ruleSetsSaved();
    return true;
}

bool HighlightersController::importJson(const QUrl& fileUrl) {
    const QString path = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        setValidationError(tr("Cannot open %1: %2").arg(path, file.errorString()));
        return false;
    }
    if (file.size() > kMaxImportBytes) {
        setValidationError(tr("Import file exceeds the 1 MiB limit."));
        return false;
    }
    const QByteArray data = file.read(kMaxImportBytes + 1);
    if (data.size() > kMaxImportBytes) {
        setValidationError(tr("Import file exceeds the 1 MiB limit."));
        return false;
    }

    QList<HighlighterRuleSetConfig> parsed;
    const QString error = parseRuleSetsJson(data, parsed);
    if (!error.isEmpty()) {
        setValidationError(error);
        return false;
    }
    m_sets = std::move(parsed);
    m_activeSetIndex = m_sets.isEmpty() ? -1 : 0;
    clearValidationError();
    markDirty();
    emitAllChanged();
    return true;
}

bool HighlightersController::exportJson(const QUrl& fileUrl) {
    const QString path = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        setValidationError(tr("Cannot write %1: %2").arg(path, file.errorString()));
        return false;
    }
    const QByteArray json = serializeRuleSetsJson(m_sets);
    if (file.write(json) != json.size() || !file.commit()) {
        setValidationError(tr("Failed to export rule sets: %1").arg(file.errorString()));
        return false;
    }
    clearValidationError();
    return true;
}

void HighlightersController::clearValidationError() {
    setValidationError(QString());
}

bool HighlightersController::isValidHexColor(const QString& color) {
    if (color.isEmpty()) {
        return true;
    }
    static const QRegularExpression kHex(QStringLiteral("^#[0-9A-Fa-f]{6}$"));
    return kHex.match(color).hasMatch();
}

QString HighlightersController::validateRule(const HighlighterRuleConfig& rule) {
    if (rule.id.trimmed().isEmpty()) {
        return tr("Rule ID must not be empty.");
    }
    if (rule.pattern.isEmpty()) {
        return tr("Pattern must not be empty.");
    }
    if (rule.pattern.toUtf8().size() > kMaxPatternBytes) {
        return tr("Pattern exceeds %1 bytes.").arg(kMaxPatternBytes);
    }
    if (!isValidHexColor(rule.fgColorHex)) {
        return tr("Foreground color '%1' must be #RRGGBB.").arg(rule.fgColorHex);
    }
    if (!isValidHexColor(rule.bgColorHex)) {
        return tr("Background color '%1' must be #RRGGBB.").arg(rule.bgColorHex);
    }
    const auto res = qlogg::core::HighlighterEngine::validateRule(toCoreRule(rule));
    if (!qlogg::core::isOk(res)) {
        return QString::fromStdString(qlogg::core::getError(res).message);
    }
    return {};
}

QString HighlightersController::validateRuleSets(const QList<HighlighterRuleSetConfig>& sets) {
    if (sets.size() > kMaxRuleSets) {
        return tr("At most %1 rule sets are allowed (found %2).")
            .arg(kMaxRuleSets)
            .arg(sets.size());
    }
    QSet<QString> setIds;
    for (const HighlighterRuleSetConfig& set : sets) {
        if (set.id.trimmed().isEmpty()) {
            return tr("Rule set ID must not be empty.");
        }
        if (setIds.contains(set.id)) {
            return tr("Duplicate rule set ID '%1'.").arg(set.id);
        }
        setIds.insert(set.id);
        if (set.name.trimmed().isEmpty()) {
            return tr("Rule set '%1' must have a name.").arg(set.id);
        }
        if (set.rules.size() > kMaxRulesPerSet) {
            return tr("Rule set '%1' has more than %2 rules.").arg(set.name).arg(kMaxRulesPerSet);
        }
        QSet<QString> ruleIds;
        for (int i = 0; i < set.rules.size(); ++i) {
            const HighlighterRuleConfig& rule = set.rules.at(i);
            if (ruleIds.contains(rule.id)) {
                return tr("Duplicate rule ID '%1' in rule set '%2'.").arg(rule.id, set.name);
            }
            ruleIds.insert(rule.id);
            const QString error = validateRule(rule);
            if (!error.isEmpty()) {
                return tr("Rule set '%1', rule %2: %3").arg(set.name).arg(i + 1).arg(error);
            }
        }
    }
    return {};
}

QString HighlightersController::parseRuleSetsJson(const QByteArray& json,
                                                  QList<HighlighterRuleSetConfig>& out) {
    out.clear();
    if (json.size() > kMaxImportBytes) {
        return tr("Import file exceeds the 1 MiB limit.");
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return tr("Invalid JSON at offset %1: %2")
            .arg(parseError.offset)
            .arg(parseError.errorString());
    }
    if (!doc.isObject()) {
        return tr("Import root must be a JSON object.");
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("schemaVersion")).toInt(-1) != kImportSchemaVersion) {
        return tr("Unsupported schemaVersion (expected %1).").arg(kImportSchemaVersion);
    }
    const QJsonValue setsVal = root.value(QStringLiteral("ruleSets"));
    if (!setsVal.isArray()) {
        return tr("'ruleSets' must be an array.");
    }
    const QJsonArray setsArr = setsVal.toArray();
    if (setsArr.size() > kMaxRuleSets) {
        return tr("At most %1 rule sets are allowed (found %2).")
            .arg(kMaxRuleSets)
            .arg(setsArr.size());
    }

    QList<HighlighterRuleSetConfig> sets;
    for (const QJsonValue& setVal : setsArr) {
        if (!setVal.isObject()) {
            return tr("Each rule set must be a JSON object.");
        }
        const QJsonObject setObj = setVal.toObject();
        HighlighterRuleSetConfig set;
        set.id = setObj.value(QStringLiteral("id")).toString();
        set.name = setObj.value(QStringLiteral("name")).toString();
        const QJsonValue rulesVal = setObj.value(QStringLiteral("rules"));
        if (!rulesVal.isUndefined() && !rulesVal.isArray()) {
            return tr("Rule set '%1': 'rules' must be an array.").arg(set.id);
        }
        const QJsonArray rulesArr = rulesVal.toArray();
        if (rulesArr.size() > kMaxRulesPerSet) {
            return tr("Rule set '%1' has more than %2 rules.").arg(set.id).arg(kMaxRulesPerSet);
        }
        for (const QJsonValue& ruleVal : rulesArr) {
            if (!ruleVal.isObject()) {
                return tr("Rule set '%1': each rule must be a JSON object.").arg(set.id);
            }
            const QJsonObject ruleObj = ruleVal.toObject();
            HighlighterRuleConfig rule;
            rule.id = ruleObj.value(QStringLiteral("id")).toString();
            rule.enabled = ruleObj.value(QStringLiteral("enabled")).toBool(true);
            rule.pattern = ruleObj.value(QStringLiteral("pattern")).toString();
            rule.isRegex = ruleObj.value(QStringLiteral("isRegex")).toBool(false);
            rule.caseSensitive = ruleObj.value(QStringLiteral("caseSensitive")).toBool(true);
            const QString scopeStr =
                ruleObj.value(QStringLiteral("scope")).toString(QStringLiteral("matchSpan"));
            if (!parseScope(scopeStr, rule.scope)) {
                return tr("Rule '%1': unknown scope '%2'.").arg(rule.id, scopeStr);
            }
            rule.fgColorHex =
                colorField(ruleObj, QStringLiteral("fgColorHex"), QStringLiteral("fgColor"));
            rule.bgColorHex =
                colorField(ruleObj, QStringLiteral("bgColorHex"), QStringLiteral("bgColor"));
            set.rules.append(std::move(rule));
        }
        sets.append(std::move(set));
    }

    const QString error = validateRuleSets(sets);
    if (!error.isEmpty()) {
        return error;
    }
    out = std::move(sets);
    return {};
}

QByteArray
HighlightersController::serializeRuleSetsJson(const QList<HighlighterRuleSetConfig>& sets) {
    QJsonArray setsArr;
    for (const HighlighterRuleSetConfig& set : sets) {
        QJsonArray rulesArr;
        for (const HighlighterRuleConfig& rule : set.rules) {
            QJsonObject ruleObj;
            ruleObj.insert(QStringLiteral("id"), rule.id);
            ruleObj.insert(QStringLiteral("enabled"), rule.enabled);
            ruleObj.insert(QStringLiteral("pattern"), rule.pattern);
            ruleObj.insert(QStringLiteral("isRegex"), rule.isRegex);
            ruleObj.insert(QStringLiteral("caseSensitive"), rule.caseSensitive);
            ruleObj.insert(QStringLiteral("scope"), rule.scope == HighlighterRuleScope::WholeLine
                                                        ? QStringLiteral("wholeLine")
                                                        : QStringLiteral("matchSpan"));
            ruleObj.insert(QStringLiteral("fgColorHex"), rule.fgColorHex);
            ruleObj.insert(QStringLiteral("bgColorHex"), rule.bgColorHex);
            rulesArr.append(ruleObj);
        }
        QJsonObject setObj;
        setObj.insert(QStringLiteral("id"), set.id);
        setObj.insert(QStringLiteral("name"), set.name);
        setObj.insert(QStringLiteral("rules"), rulesArr);
        setsArr.append(setObj);
    }
    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), kImportSchemaVersion);
    root.insert(QStringLiteral("ruleSets"), setsArr);
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QStringList HighlightersController::previewSampleLines() {
    return {
        QStringLiteral("2026-12-19 10:15:02.114 INFO  [main] Server started on port 8080"),
        QStringLiteral("2026-12-19 10:15:03.552 WARN  [pool-1] Connection pool at 85% capacity"),
        QStringLiteral(
            "2026-12-19 10:15:04.019 ERROR [worker-3] Request failed: timeout after 30000 ms"),
        QStringLiteral("2026-12-19 10:15:04.200 DEBUG [cache] Evicted 128 entries (LRU)"),
    };
}

void HighlightersController::setValidationError(const QString& message) {
    if (m_validationError == message) {
        return;
    }
    m_validationError = message;
    emit validationErrorChanged();
}

void HighlightersController::markDirty() {
    if (!m_dirty) {
        m_dirty = true;
        emit dirtyChanged();
    }
}

void HighlightersController::emitAllChanged() {
    emit ruleSetsChanged();
    emit activeSetChanged();
    rebuildPreview();
}

void HighlightersController::rebuildPreview() {
    static const QStringList kLevels = {QStringLiteral("INFO"), QStringLiteral("WARN"),
                                        QStringLiteral("ERROR"), QStringLiteral("DEBUG")};
    const QStringList lines = previewSampleLines();

    // Compile only the valid enabled rules of the active (possibly unsaved) set so a single
    // invalid rule being edited does not blank the whole preview.
    std::shared_ptr<const qlogg::core::HighlighterEngine> engine;
    if (m_activeSetIndex >= 0 && m_activeSetIndex < m_sets.size()) {
        HighlighterRuleSetConfig previewSet = m_sets.at(m_activeSetIndex);
        previewSet.rules.removeIf(
            [](const HighlighterRuleConfig& rule) { return !validateRule(rule).isEmpty(); });
        auto compiled = qlogg::core::HighlighterEngine::compileShared(toCoreSet(previewSet));
        if (qlogg::core::isOk(compiled)) {
            engine = std::get<std::shared_ptr<const qlogg::core::HighlighterEngine>>(compiled);
        }
    }

    QVariantList preview;
    preview.reserve(lines.size());
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString& text = lines.at(i);
        QVariantMap entry{
            {QStringLiteral("text"), text},
            {QStringLiteral("level"), kLevels.value(i)},
            {QStringLiteral("baseFg"), QString()},
            {QStringLiteral("baseBg"), QString()},
            {QStringLiteral("spans"), QVariantList()},
        };
        if (engine) {
            const QByteArray utf8 = text.toUtf8();
            const qlogg::core::LineHighlightResult result = engine->evaluateLine(
                std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
            entry.insert(QStringLiteral("baseFg"), rgbaToHex(result.baseFgRgba.value_or(0U)));
            entry.insert(QStringLiteral("baseBg"), rgbaToHex(result.baseBgRgba.value_or(0U)));
            QVariantList spans;
            for (const qlogg::core::HighlightSpan& span : result.spans) {
                const qsizetype start = utf16Offset(utf8, span.startByte);
                const qsizetype end = utf16Offset(utf8, span.startByte + span.lengthBytes);
                spans.append(QVariantMap{
                    {QStringLiteral("start"), static_cast<int>(start)},
                    {QStringLiteral("length"), static_cast<int>(end - start)},
                    {QStringLiteral("fg"), rgbaToHex(span.fgRgba)},
                    {QStringLiteral("bg"), rgbaToHex(span.bgRgba)},
                });
            }
            entry.insert(QStringLiteral("spans"), spans);
        }
        preview.append(entry);
    }
    m_previewLines = std::move(preview);
    emit previewLinesChanged();
}

} // namespace qlogg::app
