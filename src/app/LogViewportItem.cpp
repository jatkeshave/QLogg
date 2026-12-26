// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "LogViewportItem.h"

#include "LogTabController.h"

#include "qlogg/core/LineMarks.h"

#include <QAccessible>
#include <QAccessibleInterface>
#include <QAccessibleTextInterface>
#include <QClipboard>
#include <QDateTime>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QQuickWindow>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace qlogg::app {

namespace {

// Minimal UTF-8 decoder returning next code point and byte length.
char32_t nextUtf8CodePoint(std::string_view text, std::size_t pos, std::size_t& outLen) noexcept {
    if (pos >= text.size()) {
        outLen = 0;
        return 0;
    }
    const auto b0 = static_cast<std::uint8_t>(text[pos]);
    if (b0 < 0x80U) {
        outLen = 1;
        return b0;
    }
    if ((b0 & 0xE0U) == 0xC0U && pos + 1 < text.size()) {
        const auto b1 = static_cast<std::uint8_t>(text[pos + 1]);
        if ((b1 & 0xC0U) == 0x80U) {
            outLen = 2;
            return ((static_cast<char32_t>(b0 & 0x1FU)) << 6U) | static_cast<char32_t>(b1 & 0x3FU);
        }
    }
    if ((b0 & 0xF0U) == 0xE0U && pos + 2 < text.size()) {
        const auto b1 = static_cast<std::uint8_t>(text[pos + 1]);
        const auto b2 = static_cast<std::uint8_t>(text[pos + 2]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U) {
            outLen = 3;
            return ((static_cast<char32_t>(b0 & 0x0FU)) << 12U) |
                   ((static_cast<char32_t>(b1 & 0x3FU)) << 6U) | static_cast<char32_t>(b2 & 0x3FU);
        }
    }
    if ((b0 & 0xF8U) == 0xF0U && pos + 3 < text.size()) {
        const auto b1 = static_cast<std::uint8_t>(text[pos + 1]);
        const auto b2 = static_cast<std::uint8_t>(text[pos + 2]);
        const auto b3 = static_cast<std::uint8_t>(text[pos + 3]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
            outLen = 4;
            return ((static_cast<char32_t>(b0 & 0x07U)) << 18U) |
                   ((static_cast<char32_t>(b1 & 0x3FU)) << 12U) |
                   ((static_cast<char32_t>(b2 & 0x3FU)) << 6U) | static_cast<char32_t>(b3 & 0x3FU);
        }
    }
    outLen = 1;
    return 0xFFFD;
}

bool isWordChar(char32_t cp) noexcept {
    if (cp < 0x80U) {
        return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') ||
               cp == '_';
    }
    return cp != 0x3000U; // Ideographic space
}

class LogViewportAccessible final : public QAccessibleInterface, public QAccessibleTextInterface {
public:
    explicit LogViewportAccessible(LogViewportItem* item) : m_item(item) {}

    bool isValid() const override {
        return m_item != nullptr;
    }
    QObject* object() const override {
        return m_item;
    }
    QWindow* window() const override {
        return m_item ? m_item->window() : nullptr;
    }
    QAccessibleInterface* parent() const override {
        return m_item && m_item->parentItem()
                   ? QAccessible::queryAccessibleInterface(m_item->parentItem())
                   : nullptr;
    }
    int childCount() const override {
        return 0;
    }
    int indexOfChild(const QAccessibleInterface*) const override {
        return -1;
    }
    QAccessibleInterface* child(int) const override {
        return nullptr;
    }
    QAccessibleInterface* childAt(int, int) const override {
        return nullptr;
    }
    QString text(QAccessible::Text t) const override {
        if (!m_item) {
            return {};
        }
        if (t == QAccessible::Name) {
            return m_item->filteredMode() ? QStringLiteral("Search results log viewport")
                                          : QStringLiteral("Log viewport");
        }
        if (t == QAccessible::Value) {
            return m_item->accessibleText();
        }
        return {};
    }
    void setText(QAccessible::Text, const QString&) override {}
    QRect rect() const override {
        if (!m_item) {
            return {};
        }
        const QPointF topLeft = m_item->mapToGlobal(QPointF(0.0, 0.0));
        return QRect(topLeft.toPoint(),
                     QSize(static_cast<int>(m_item->width()), static_cast<int>(m_item->height())));
    }
    QAccessible::Role role() const override {
        return QAccessible::EditableText;
    }
    QAccessible::State state() const override {
        QAccessible::State s;
        s.readOnly = true;
        s.focusable = true;
        s.focused = m_item && m_item->hasActiveFocus();
        s.multiLine = true;
        return s;
    }
    void* interface_cast(QAccessible::InterfaceType t) override {
        if (t == QAccessible::TextInterface) {
            return static_cast<QAccessibleTextInterface*>(this);
        }
        return nullptr;
    }

    // QAccessibleTextInterface (read-only exposure)
    void selection(int, int* startOffset, int* endOffset) const override {
        *startOffset = 0;
        *endOffset = 0;
    }
    int selectionCount() const override {
        return 0;
    }
    void addSelection(int, int) override {}
    void removeSelection(int) override {}
    void setSelection(int, int, int) override {}
    int cursorPosition() const override {
        return 0;
    }
    void setCursorPosition(int) override {}
    QString text(int startOffset, int endOffset) const override {
        const QString full = m_item ? m_item->accessibleText() : QString();
        const int s = std::clamp(startOffset, 0, static_cast<int>(full.size()));
        const int e = std::clamp(endOffset, s, static_cast<int>(full.size()));
        return full.mid(s, e - s);
    }
    int characterCount() const override {
        return m_item ? static_cast<int>(m_item->accessibleText().size()) : 0;
    }
    QRect characterRect(int) const override {
        return rect();
    }
    int offsetAtPoint(const QPoint&) const override {
        return 0;
    }
    void scrollToSubstring(int, int) override {}
    QString attributes(int, int* startOffset, int* endOffset) const override {
        *startOffset = 0;
        *endOffset = 0;
        return {};
    }

private:
    LogViewportItem* m_item = nullptr;
};

QAccessibleInterface* logViewportAccessibleFactory(const QString& /*className*/, QObject* obj) {
    if (auto* item = qobject_cast<LogViewportItem*>(obj)) {
        return new LogViewportAccessible(item);
    }
    return nullptr;
}

} // namespace

// ---------------------------------------------------------------------------
// ViewportRowCache
// ---------------------------------------------------------------------------

const ViewportRowCache::RowEntry* ViewportRowCache::find(qlogg::core::LineNumber fileLine,
                                                         qlogg::core::ContentGeneration gen) {
    auto it = m_entries.find(fileLine);
    if (it == m_entries.end()) {
        return nullptr;
    }
    if (it->second.first.generation != gen) {
        m_totalBytes -= it->second.first.accountedBytes();
        m_lru.erase(it->second.second);
        m_entries.erase(it);
        return nullptr;
    }
    m_lru.splice(m_lru.begin(), m_lru, it->second.second);
    return &it->second.first;
}

const ViewportRowCache::RowEntry* ViewportRowCache::insert(RowEntry entry) {
    const std::size_t bytes = entry.accountedBytes();
    if (bytes > kMaxBytes) {
        // Single row exceeds entire 8 MiB cache budget; keep transient.
        return nullptr;
    }

    auto existing = m_entries.find(entry.fileLine);
    if (existing != m_entries.end()) {
        m_totalBytes -= existing->second.first.accountedBytes();
        m_lru.erase(existing->second.second);
        m_entries.erase(existing);
    }

    const qlogg::core::LineNumber key = entry.fileLine;
    m_lru.push_front(key);
    auto [it, inserted] = m_entries.emplace(key, std::make_pair(std::move(entry), m_lru.begin()));
    Q_UNUSED(inserted);
    m_totalBytes += it->second.first.accountedBytes();
    evictIfNeeded();
    auto check = m_entries.find(key);
    return (check != m_entries.end()) ? &check->second.first : nullptr;
}

void ViewportRowCache::clear() {
    m_entries.clear();
    m_lru.clear();
    m_totalBytes = 0;
}

void ViewportRowCache::evictIfNeeded() {
    while ((m_entries.size() > kMaxRows || m_totalBytes > kMaxBytes) && !m_lru.empty()) {
        const qlogg::core::LineNumber oldest = m_lru.back();
        m_lru.pop_back();
        auto it = m_entries.find(oldest);
        if (it != m_entries.end()) {
            m_totalBytes -= it->second.first.accountedBytes();
            m_entries.erase(it);
        }
    }
}

// ---------------------------------------------------------------------------
// LogViewportItem
// ---------------------------------------------------------------------------

LogViewportItem::LogViewportItem(QQuickItem* parent) : QQuickPaintedItem(parent) {
    registerAccessibilityFactory();
    setRenderTarget(QQuickPaintedItem::Image);
    setOpaquePainting(true);
    setFlag(QQuickItem::ItemAcceptsInputMethod, false);
    setAcceptedMouseButtons(Qt::LeftButton);
    setActiveFocusOnTab(true);
    recomputeMetrics();
}

LogViewportItem::~LogViewportItem() = default;

void LogViewportItem::registerAccessibilityFactory() {
    static bool registered = false;
    if (!registered) {
        registered = true;
        QAccessible::installFactory(logViewportAccessibleFactory);
    }
}

int LogViewportItem::charDisplayWidth(char32_t cp) noexcept {
    // Control chars and combining marks
    if (cp < 0x20U || (cp >= 0x7FU && cp < 0xA0U)) {
        return 0;
    }
    if ((cp >= 0x0300U && cp <= 0x036FU) || (cp >= 0x1AB0U && cp <= 0x1AFFU) ||
        (cp >= 0x1DC0U && cp <= 0x1DFFU) || (cp >= 0x20D0U && cp <= 0x20FFU) ||
        (cp >= 0xFE20U && cp <= 0xFE2FU)) {
        return 0;
    }
    // East Asian Wide / Fullwidth ranges (UAX #11)
    if (cp >= 0x1100U &&
        (cp <= 0x115FU || cp == 0x2329U || cp == 0x232AU ||
         (cp >= 0x2E80U && cp <= 0xA4CFU && cp != 0x303FU) || (cp >= 0xAC00U && cp <= 0xD7A3U) ||
         (cp >= 0xF900U && cp <= 0xFAFFU) || (cp >= 0xFE10U && cp <= 0xFE19U) ||
         (cp >= 0xFE30U && cp <= 0xFE6FU) || (cp >= 0xFF00U && cp <= 0xFF60U) ||
         (cp >= 0xFFE0U && cp <= 0xFFE6U) || (cp >= 0x1F300U && cp <= 0x1F64FU) ||
         (cp >= 0x1F900U && cp <= 0x1F9FFU) || (cp >= 0x20000U && cp <= 0x2FFFDU) ||
         (cp >= 0x30000U && cp <= 0x3FFFDU))) {
        return 2;
    }
    return 1;
}

std::int64_t LogViewportItem::advanceColumn(std::int64_t col, char32_t cp) noexcept {
    if (cp == U'\t') {
        return ((col / kTabStopColumns) + 1) * kTabStopColumns;
    }
    return col + charDisplayWidth(cp);
}

std::vector<std::size_t> LogViewportItem::computeWrapBreaks(const std::string& utf8,
                                                            int maxColumns) noexcept {
    std::vector<std::size_t> breaks;
    breaks.push_back(0);
    if (maxColumns <= 0 || utf8.empty() || utf8.size() > qlogg::core::kSoftWrapMaxLineBytes) {
        return breaks;
    }
    std::int64_t col = 0;
    std::size_t pos = 0;
    while (pos < utf8.size()) {
        std::size_t len = 0;
        const char32_t cp = nextUtf8CodePoint(utf8, pos, len);
        if (len == 0) {
            break;
        }
        const std::int64_t nextCol = advanceColumn(col, cp);
        if (nextCol > maxColumns && pos > breaks.back()) {
            breaks.push_back(pos);
            col = advanceColumn(0, cp);
        } else {
            col = nextCol;
        }
        pos += len;
    }
    return breaks;
}

void LogViewportItem::setTabController(LogTabController* tab) {
    if (m_tab == tab) {
        return;
    }
    if (m_tab) {
        disconnect(m_tab, nullptr, this, nullptr);
    }
    m_tab = tab;
    m_rowCache.clear();
    invalidateScrollBlitCache(true);
    m_lastGeneration = 0;
    clearSelection();

    if (m_tab) {
        connect(m_tab, &LogTabController::documentReset, this, [this]() {
            m_rowCache.clear();
            invalidateScrollBlitCache(false);
            m_topLine = 0;
            m_topSubRow = 0;
            m_leftColumn = 0;
            clearSelection();
            refreshFromTab();
        });
        connect(m_tab, &LogTabController::snapshotUpdated, this, [this]() { refreshFromTab(); });
        connect(m_tab, &LogTabController::matchSetUpdated, this, [this]() {
            m_rowCache.clear();
            invalidateScrollBlitCache(false);
            refreshFromTab();
        });
        connect(m_tab, &LogTabController::bookmarksChanged, this, [this]() {
            ++m_appearanceRevision;
            invalidateScrollBlitCache(false);
            update();
        });
        connect(m_tab, &LogTabController::encodingChanged, this, [this]() {
            m_rowCache.clear();
            ++m_appearanceRevision;
            invalidateScrollBlitCache(false);
            update();
        });
        connect(m_tab, &LogTabController::activeChanged, this, [this](bool active) {
            if (!active) {
                clearRowCache();
            }
        });
        connect(m_tab, &LogTabController::highlighterChanged, this, [this]() {
            m_rowCache.clear();
            ++m_appearanceRevision;
            invalidateScrollBlitCache(false);
            update();
        });
    }
    emit tabControllerChanged();
    refreshFromTab();
}

void LogViewportItem::setTopLine(qint64 line) {
    const qint64 maxTop = std::max<qint64>(0, m_totalLines - 1);
    const qint64 clamped = (m_totalLines > 0) ? std::clamp<qint64>(line, 0, maxTop) : 0;
    if (m_topLine == clamped) {
        return;
    }
    m_topLine = clamped;
    m_topSubRow = 0;
    updateScrollRatioFromTopLine();
    emit topLineChanged();
    emit topSubRowChanged();
    if (m_tab && !m_filteredMode) {
        m_tab->setTopLine(m_topLine);
    }
    update();
}

void LogViewportItem::setTopSubRow(int subRow) {
    const int clamped = std::max(0, subRow);
    if (m_topSubRow == clamped) {
        return;
    }
    m_topSubRow = clamped;
    emit topSubRowChanged();
    update();
}

void LogViewportItem::setCursorLine(qint64 line) {
    const qint64 maxLine = std::max<qint64>(0, m_totalLines - 1);
    const qint64 clamped = (m_totalLines > 0) ? std::clamp<qint64>(line, 0, maxLine) : 0;
    if (m_cursorLine == clamped) {
        return;
    }
    m_cursorLine = clamped;
    emit cursorLineChanged();
    if (m_tab && !m_filteredMode) {
        const auto ctx = resolveContext();
        const auto fileLine = resolveFileLine(ctx, m_cursorLine);
        if (fileLine >= 0) {
            m_tab->setCursorLine(fileLine);
        }
    }
    update();
}

void LogViewportItem::setLeftColumn(int col) {
    const int clamped = std::max(0, col);
    if (m_leftColumn == clamped) {
        return;
    }
    m_leftColumn = clamped;
    emit leftColumnChanged();
    if (m_tab && !m_filteredMode) {
        m_tab->setLeftColumn(m_leftColumn);
    }
    update();
}

void LogViewportItem::setScrollRatio(double ratio) {
    const double clamped = std::clamp(ratio, 0.0, 1.0);
    if (qFuzzyCompare(m_scrollRatio, clamped)) {
        return;
    }
    m_scrollRatio = clamped;
    emit scrollRatioChanged();
    if (m_totalLines > 1) {
        const auto target =
            static_cast<qint64>(std::llround(clamped * static_cast<double>(m_totalLines - 1)));
        if (target != m_topLine) {
            m_topLine = std::clamp<qint64>(target, 0, m_totalLines - 1);
            m_topSubRow = 0;
            emit topLineChanged();
            emit topSubRowChanged();
            update();
        }
    }
}

void LogViewportItem::setWrapLines(bool wrap) {
    if (m_wrapLines == wrap) {
        return;
    }
    m_wrapLines = wrap;
    m_topSubRow = 0;
    emit wrapLinesChanged();
    emit topSubRowChanged();
    update();
}

void LogViewportItem::setShowGutter(bool show) {
    if (m_showGutter == show) {
        return;
    }
    m_showGutter = show;
    emit showGutterChanged();
    update();
}

void LogViewportItem::setFilteredMode(bool filtered) {
    if (m_filteredMode == filtered) {
        return;
    }
    m_filteredMode = filtered;
    m_rowCache.clear();
    emit filteredModeChanged();
    refreshFromTab();
}

void LogViewportItem::setMonoFontSizePx(int px) {
    const int clamped = std::clamp(px, 9, 28);
    if (m_monoFontSizePx == clamped) {
        return;
    }
    m_monoFontSizePx = clamped;
    recomputeMetrics();
    emit appearanceChanged();
    update();
}

void LogViewportItem::setFontFamily(const QString& family) {
    if (m_fontFamily == family) {
        return;
    }
    m_fontFamily = family;
    recomputeMetrics();
    emit appearanceChanged();
    update();
}

#define QLOGG_COLOR_SETTER(Name, Member)                                                           \
    void LogViewportItem::set##Name(const QColor& c) {                                             \
        if (Member == c) {                                                                         \
            return;                                                                                \
        }                                                                                          \
        Member = c;                                                                                \
        ++m_appearanceRevision;                                                                    \
        invalidateScrollBlitCache(false);                                                          \
        emit appearanceChanged();                                                                  \
        update();                                                                                  \
    }

QLOGG_COLOR_SETTER(BackgroundColor, m_bgColor)
QLOGG_COLOR_SETTER(TextColor, m_textColor)
QLOGG_COLOR_SETTER(SecondaryTextColor, m_secondaryTextColor)
QLOGG_COLOR_SETTER(GutterBgColor, m_gutterBgColor)
QLOGG_COLOR_SETTER(GutterTextColor, m_gutterTextColor)
QLOGG_COLOR_SETTER(OutlineColor, m_outlineColor)
QLOGG_COLOR_SETTER(SelectionBgColor, m_selectionBgColor)
QLOGG_COLOR_SETTER(CursorLineBgColor, m_cursorLineBgColor)
QLOGG_COLOR_SETTER(MatchHighlightBg, m_matchHighlightBg)
QLOGG_COLOR_SETTER(MatchHighlightFg, m_matchHighlightFg)
QLOGG_COLOR_SETTER(BookmarkColor, m_bookmarkColor)

#undef QLOGG_COLOR_SETTER

void LogViewportItem::recomputeMetrics() {
    m_monoFont = QFont(m_fontFamily);
    m_monoFont.setPixelSize(m_monoFontSizePx);
    m_monoFont.setStyleHint(QFont::Monospace);
    const QFontMetricsF fm(m_monoFont);
    m_cellWidth = std::max(4.0, fm.horizontalAdvance(QLatin1Char('M')));
    m_rowHeight = std::max(14.0, std::ceil(fm.height()) + 4.0);
    m_ascent = std::ceil(fm.ascent()) + 2.0;
}

int LogViewportItem::gutterWidthPx() const noexcept {
    if (!m_showGutter) {
        return 0;
    }
    const qint64 maxShown = std::max<qint64>(1, m_totalLines);
    const int digits = std::max(4, static_cast<int>(std::to_string(maxShown).size()));
    return static_cast<int>(std::ceil(static_cast<double>(digits + 2) * m_cellWidth)) + 16;
}

int LogViewportItem::visibleTextColumns() const noexcept {
    const double textW = std::max(1.0, width() - static_cast<double>(gutterWidthPx()) - 12.0);
    return std::max(1, static_cast<int>(std::floor(textW / m_cellWidth)));
}

int LogViewportItem::visibleRowCapacity() const noexcept {
    return std::max(1, static_cast<int>(std::ceil(height() / m_rowHeight)));
}

void LogViewportItem::updateTotalLines(qint64 newTotal) {
    const qint64 clamped = std::max<qint64>(0, newTotal);
    if (m_totalLines == clamped) {
        return;
    }
    m_totalLines = clamped;
    emit totalLinesChanged();
    if (m_totalLines == 0) {
        m_topLine = 0;
        m_topSubRow = 0;
        m_cursorLine = 0;
    } else {
        m_topLine = std::min(m_topLine, m_totalLines - 1);
        m_cursorLine = std::min(m_cursorLine, m_totalLines - 1);
    }
    updateScrollRatioFromTopLine();
}

void LogViewportItem::updateScrollRatioFromTopLine() {
    const double next =
        (m_totalLines > 1)
            ? std::clamp(static_cast<double>(m_topLine) / static_cast<double>(m_totalLines - 1),
                         0.0, 1.0)
            : 0.0;
    if (!qFuzzyCompare(m_scrollRatio, next)) {
        m_scrollRatio = next;
        emit scrollRatioChanged();
    }
}

void LogViewportItem::setWindowedFallback(bool active) {
    if (m_windowedFallbackActive == active) {
        return;
    }
    m_windowedFallbackActive = active;
    emit windowedFallbackChanged();
    if (m_tab && !m_filteredMode) {
        m_tab->setWindowedFallbackIndicator(active);
    }
}

LogViewportItem::ActiveContext LogViewportItem::resolveContext() const {
    ActiveContext ctx;
    if (m_tab) {
        ctx.source = m_tab->byteSource();
        ctx.indexer = m_tab->lineIndexer();
        ctx.snapshot = m_tab->latestSnapshot();
        ctx.matchSet = m_tab->latestMatchSet();
        ctx.backend = m_tab->activeSearchBackend();
        ctx.decoder = m_tab->textDecoder();
        ctx.highlighter = m_tab->highlighterEngine();
        // Defensive null check on SearchController* accessor.
        // cppcheck-suppress knownConditionTrueFalse
        ctx.inverted = m_tab->search() && m_tab->search()->invertMatch();
    }
    if (m_directSource) {
        ctx.source = m_directSource;
    }
    if (m_directIndexer) {
        ctx.indexer = m_directIndexer;
    }
    if (m_directSnapshot) {
        ctx.snapshot = m_directSnapshot;
    }
    if (m_directMatchSet) {
        ctx.matchSet = m_directMatchSet;
    }
    if (m_directBackend) {
        ctx.backend = m_directBackend;
    }
    if (m_directHighlighter) {
        ctx.highlighter = m_directHighlighter;
    }
    if (!ctx.decoder) {
        static const auto s_fallbackDecoder =
            std::make_shared<qlogg::core::AsciiUtf8Utf16Decoder>();
        ctx.decoder = s_fallbackDecoder;
    }
    return ctx;
}

void LogViewportItem::refreshFromTab() {
    const auto ctx = resolveContext();
    if (m_virtualTotalLinesOverride >= 0) {
        updateTotalLines(m_virtualTotalLinesOverride);
        update();
        return;
    }
    if (m_filteredMode) {
        updateTotalLines(ctx.matchSet ? ctx.matchSet->totalMatches(ctx.inverted) : 0);
    } else if (ctx.snapshot) {
        if (ctx.snapshot->generation != m_lastGeneration) {
            m_rowCache.clear();
            m_lastGeneration = ctx.snapshot->generation;
        }
        updateTotalLines(ctx.snapshot->totalLines);
    } else {
        updateTotalLines(0);
    }
    update();
}

void LogViewportItem::setDirectSource(std::shared_ptr<qlogg::core::IByteSource> source,
                                      std::shared_ptr<qlogg::core::LineIndexer> indexer,
                                      std::shared_ptr<const qlogg::core::DocumentSnapshot> snapshot,
                                      std::shared_ptr<const qlogg::core::MatchSet> matchSet,
                                      std::shared_ptr<const qlogg::core::ISearchBackend> backend) {
    m_directSource = std::move(source);
    m_directIndexer = std::move(indexer);
    m_directSnapshot = std::move(snapshot);
    m_directMatchSet = std::move(matchSet);
    m_directBackend = std::move(backend);
    m_rowCache.clear();
    invalidateScrollBlitCache(false);
    refreshFromTab();
}

void LogViewportItem::setDirectHighlighter(
    std::shared_ptr<const qlogg::core::HighlighterEngine> highlighter) {
    m_directHighlighter = std::move(highlighter);
    m_rowCache.clear();
    ++m_appearanceRevision;
    invalidateScrollBlitCache(false);
    update();
}

void LogViewportItem::setVirtualTotalLinesForTesting(qint64 total) {
    m_virtualTotalLinesOverride = total;
    updateTotalLines(std::max<qint64>(0, total));
    update();
}

void LogViewportItem::setSelectionForTesting(TextPosition anchor, TextPosition active) {
    m_selAnchor = anchor;
    m_selActive = active;
    m_hasSelection = (anchor != active);
    emit selectionChanged();
    update();
}

void LogViewportItem::clearRowCache() {
    m_rowCache.clear();
    invalidateScrollBlitCache(true);
}

void LogViewportItem::invalidateScrollBlitCache(bool releaseBuffer) {
    m_blitValid = false;
    m_blitTopLine = -1;
    m_blitTopSubRow = -1;
    m_blitRowWindowed.clear();
    if (releaseBuffer) {
        m_scrollBlitCache = QImage();
    }
}

qlogg::core::LineNumber LogViewportItem::resolveFileLine(const ActiveContext& ctx,
                                                         qlogg::core::LineNumber displayRow) const {
    if (displayRow < 0) {
        return -1;
    }
    if (!m_filteredMode) {
        return displayRow;
    }
    if (!ctx.matchSet) {
        return -1;
    }
    return ctx.matchSet->lineAtDisplayRow(displayRow, ctx.inverted).value_or(-1);
}

std::string
LogViewportItem::readRawLineSlice(const ActiveContext& ctx, qlogg::core::LineNumber fileLine,
                                  std::size_t& fullRawBytesOut, bool& truncatedToWindowOut,
                                  std::size_t windowStartByte, std::size_t windowMaxBytes) const {
    fullRawBytesOut = 0;
    truncatedToWindowOut = false;
    if (!ctx.source || !ctx.indexer || !ctx.snapshot) {
        return {};
    }
    if (fileLine < 0 || fileLine >= ctx.snapshot->totalLines) {
        return {};
    }

    auto [startByte, endByte] = ctx.indexer->lineByteRange(*ctx.snapshot, fileLine);
    if (endByte <= startByte) {
        return {};
    }
    std::uint64_t rawLen = endByte - startByte;
    fullRawBytesOut = static_cast<std::size_t>(rawLen);

    std::uint64_t readStart = startByte;
    std::uint64_t readLen = rawLen;

    if (rawLen > qlogg::core::kStage2FullLineMaxBytes && windowMaxBytes > 0) {
        truncatedToWindowOut = true;
        const std::uint64_t clampedStart = std::min<std::uint64_t>(windowStartByte, rawLen);
        readStart = startByte + clampedStart;
        readLen = std::min<std::uint64_t>(windowMaxBytes, rawLen - clampedStart);
    }

    std::vector<std::byte> rawBuf(static_cast<std::size_t>(readLen));
    auto res = ctx.source->readSpan(readStart, rawBuf);
    if (!qlogg::core::isOk(res)) {
        return {};
    }
    const std::size_t got = std::get<std::size_t>(res);
    rawBuf.resize(got);

    // Strip trailing LF (and single trailing CR on CRLF lines)
    std::size_t effective = got;
    if (!truncatedToWindowOut) {
        if (ctx.snapshot->framing == qlogg::core::FramingClass::AsciiSuperset) {
            if (effective > 0 && static_cast<char>(rawBuf[effective - 1]) == '\n') {
                --effective;
            }
            if (effective > 0 && static_cast<char>(rawBuf[effective - 1]) == '\r') {
                --effective;
            }
        }
    }

    std::string utf8;
    qlogg::core::DecodeState state;
    auto decRes = ctx.decoder->decodeChunkToUtf8(
        ctx.snapshot->encoding, std::span<const std::byte>(rawBuf.data(), effective), true, state,
        utf8, nullptr);
    if (!qlogg::core::isOk(decRes)) {
        utf8.assign(reinterpret_cast<const char*>(rawBuf.data()), effective);
    }
    return utf8;
}

const ViewportRowCache::RowEntry* LogViewportItem::fetchRow(const ActiveContext& ctx,
                                                            qlogg::core::LineNumber fileLine,
                                                            bool needOffsetMap) {
    if (!ctx.snapshot) {
        return nullptr;
    }
    const auto gen = ctx.snapshot->generation;
    if (const auto* cached = m_rowCache.find(fileLine, gen)) {
        if (!needOffsetMap || cached->hasOffsetMap || !cached->hasSpans) {
            return cached;
        }
    }

    std::size_t fullRawBytes = 0;
    bool windowed = false;
    const std::size_t maxWindow = qlogg::core::kStage2FullLineMaxBytes + kWindowContextBytes;
    const std::size_t winStart = (m_leftColumn > 0) ? static_cast<std::size_t>(m_leftColumn) : 0U;
    const std::size_t offsetBefore = std::min(winStart, kWindowContextBytes);
    std::string utf8 =
        readRawLineSlice(ctx, fileLine, fullRawBytes, windowed,
                         winStart > offsetBefore ? winStart - offsetBefore : 0, maxWindow);

    ViewportRowCache::RowEntry entry;
    entry.generation = gen;
    entry.fileLine = fileLine;
    entry.rawByteLength = fullRawBytes;
    entry.windowedFallback = windowed;

    // Stage 2 span assembly (Phase 3): highlighter MatchSpan spans first (top-to-bottom, last
    // matching rule wins on overlap), then search spans appended last so DesignTokens search
    // highlight colors are painted topmost. WholeLine rules provide row base colors.
    if (ctx.highlighter && !utf8.empty()) {
        qlogg::core::LineHighlightResult hl = ctx.highlighter->evaluateLine(utf8);
        entry.baseFgRgba = hl.baseFgRgba.value_or(0U);
        entry.baseBgRgba = hl.baseBgRgba.value_or(0U);
        if (!hl.spans.empty()) {
            entry.spans = std::move(hl.spans);
            entry.hasSpans = true;
        }
    }

    if (ctx.backend && !utf8.empty()) {
        std::vector<qlogg::core::HighlightSpan> spans;
        auto spRes = ctx.backend->extractVisibleSpans(utf8, spans);
        if (qlogg::core::isOk(spRes) && !spans.empty()) {
            for (auto& sp : spans) {
                sp.source = qlogg::core::SpanSource::SearchMatch;
            }
            entry.spans.insert(entry.spans.end(), spans.begin(), spans.end());
            entry.hasSpans = true;
        }
    }

    // Lazily populate utf8ToRawOffsetMap only for rows with active spans or pointer selection.
    if ((needOffsetMap || entry.hasSpans) && !utf8.empty() &&
        ctx.snapshot->encoding == qlogg::core::EncodingId::Utf8) {
        entry.utf8ToRawOffsetMap.resize(utf8.size() + 1);
        for (std::size_t i = 0; i <= utf8.size(); ++i) {
            entry.utf8ToRawOffsetMap[i] = static_cast<std::uint32_t>(i);
        }
        entry.hasOffsetMap = true;
    }

    entry.utf8Text = std::move(utf8);
    return m_rowCache.insert(std::move(entry));
}

void LogViewportItem::paintUnwrappedRowRange(QPainter* painter, const ActiveContext& ctx, double w,
                                             double h, int gutterW, int startVisualRow,
                                             int endVisualRow) {
    if (!painter || endVisualRow <= startVisualRow) {
        return;
    }

    const int maxRows = visibleRowCapacity();
    const double bandTop = static_cast<double>(startVisualRow) * m_rowHeight;
    const double bandBottom = (endVisualRow >= maxRows)
                                  ? h
                                  : std::min(h, static_cast<double>(endVisualRow) * m_rowHeight);
    const double bandH = bandBottom - bandTop;
    if (bandH > 0.0) {
        painter->fillRect(QRectF(0.0, bandTop, w, bandH), m_bgColor);
        if (gutterW > 0) {
            painter->fillRect(QRectF(0.0, bandTop, static_cast<double>(gutterW), bandH),
                              m_gutterBgColor);
            painter->setPen(m_outlineColor);
            painter->drawLine(QPointF(static_cast<double>(gutterW) - 0.5, bandTop),
                              QPointF(static_cast<double>(gutterW) - 0.5, bandBottom));
        }
    }

    const double textX = static_cast<double>(gutterW) + 8.0;
    const TextPosition selStart =
        m_hasSelection ? std::min(m_selAnchor, m_selActive) : TextPosition{};
    const TextPosition selEnd =
        m_hasSelection ? std::max(m_selAnchor, m_selActive) : TextPosition{};
    const auto marks = m_tab ? m_tab->lineMarks() : nullptr;

    if (static_cast<int>(m_blitRowWindowed.size()) < maxRows) {
        m_blitRowWindowed.resize(static_cast<std::size_t>(maxRows), false);
    }

    for (int visualRow = startVisualRow; visualRow < endVisualRow && visualRow < maxRows;
         ++visualRow) {
        const qint64 displayRow = m_topLine + static_cast<qint64>(visualRow);
        if (displayRow < 0 || displayRow >= m_totalLines) {
            m_blitRowWindowed[static_cast<std::size_t>(visualRow)] = false;
            continue;
        }
        const auto fileLine = resolveFileLine(ctx, displayRow);
        if (fileLine < 0) {
            m_blitRowWindowed[static_cast<std::size_t>(visualRow)] = false;
            continue;
        }

        const bool isRowSelected =
            m_hasSelection && fileLine >= selStart.line && fileLine <= selEnd.line;
        const auto* row = fetchRow(ctx, fileLine, isRowSelected);
        const double y = static_cast<double>(visualRow) * m_rowHeight;

        if (!row) {
            m_blitRowWindowed[static_cast<std::size_t>(visualRow)] = false;
            if (displayRow == m_cursorLine) {
                painter->fillRect(QRectF(gutterW, y, w - gutterW, m_rowHeight),
                                  m_cursorLineBgColor);
            }
            if (gutterW > 0) {
                painter->setPen(m_gutterTextColor);
                painter->drawText(QRectF(6.0, y, gutterW - 14.0, m_rowHeight),
                                  Qt::AlignRight | Qt::AlignVCenter, QString::number(fileLine + 1));
            }
            continue;
        }

        m_blitRowWindowed[static_cast<std::size_t>(visualRow)] = row->windowedFallback;

        if (displayRow == m_cursorLine) {
            painter->fillRect(QRectF(gutterW, y, w - gutterW, m_rowHeight), m_cursorLineBgColor);
        }

        if (gutterW > 0) {
            if (marks && marks->contains(fileLine)) {
                painter->fillRect(QRectF(2.0, y + 3.0, 4.0, m_rowHeight - 6.0), m_bookmarkColor);
            }
            painter->setPen(displayRow == m_cursorLine ? m_textColor : m_gutterTextColor);
            painter->drawText(QRectF(8.0, y, gutterW - 16.0, m_rowHeight),
                              Qt::AlignRight | Qt::AlignVCenter, QString::number(fileLine + 1));
        }

        paintRowText(painter, *row, 0U, row->utf8Text.size(), textX, y + m_ascent, m_cellWidth,
                     m_rowHeight, isRowSelected, fileLine, selStart, selEnd);
    }
}

bool LogViewportItem::paintWrappedFull(QPainter* painter, const ActiveContext& ctx, double w,
                                       double h, int gutterW) {
    painter->fillRect(QRectF(0.0, 0.0, w, h), m_bgColor);
    if (gutterW > 0) {
        painter->fillRect(QRectF(0.0, 0.0, gutterW, h), m_gutterBgColor);
        painter->setPen(m_outlineColor);
        painter->drawLine(QPointF(static_cast<double>(gutterW) - 0.5, 0.0),
                          QPointF(static_cast<double>(gutterW) - 0.5, h));
    }

    const int maxRows = visibleRowCapacity();
    const int textCols = visibleTextColumns();
    const double textX = static_cast<double>(gutterW) + 8.0;
    bool anyWindowed = false;

    const TextPosition selStart =
        m_hasSelection ? std::min(m_selAnchor, m_selActive) : TextPosition{};
    const TextPosition selEnd =
        m_hasSelection ? std::max(m_selAnchor, m_selActive) : TextPosition{};
    const auto marks = m_tab ? m_tab->lineMarks() : nullptr;

    int visualRow = 0;
    qint64 displayRow = m_topLine;
    int subRowSkip = m_topSubRow;

    while (visualRow < maxRows && displayRow < m_totalLines) {
        const auto fileLine = resolveFileLine(ctx, displayRow);
        if (fileLine < 0) {
            break;
        }

        const bool isRowSelected =
            m_hasSelection && fileLine >= selStart.line && fileLine <= selEnd.line;
        const auto* row = fetchRow(ctx, fileLine, isRowSelected);

        if (!row) {
            const double y = static_cast<double>(visualRow) * m_rowHeight;
            if (displayRow == m_cursorLine) {
                painter->fillRect(QRectF(gutterW, y, w - gutterW, m_rowHeight),
                                  m_cursorLineBgColor);
            }
            if (gutterW > 0) {
                painter->setPen(m_gutterTextColor);
                painter->drawText(QRectF(6.0, y, gutterW - 14.0, m_rowHeight),
                                  Qt::AlignRight | Qt::AlignVCenter, QString::number(fileLine + 1));
            }
            ++visualRow;
            ++displayRow;
            subRowSkip = 0;
            continue;
        }

        if (row->windowedFallback) {
            anyWindowed = true;
        }

        const std::vector<std::size_t> breaks = computeWrapBreaks(row->utf8Text, textCols);
        for (std::size_t b = 0; b < breaks.size() && visualRow < maxRows; ++b) {
            if (subRowSkip > 0) {
                --subRowSkip;
                continue;
            }
            const double y = static_cast<double>(visualRow) * m_rowHeight;
            const std::size_t byteStart = breaks[b];
            const std::size_t byteEnd =
                (b + 1 < breaks.size()) ? breaks[b + 1] : row->utf8Text.size();

            if (displayRow == m_cursorLine) {
                painter->fillRect(QRectF(gutterW, y, w - gutterW, m_rowHeight),
                                  m_cursorLineBgColor);
            }

            if (gutterW > 0 && b == 0) {
                if (marks && marks->contains(fileLine)) {
                    painter->fillRect(QRectF(2.0, y + 3.0, 4.0, m_rowHeight - 6.0),
                                      m_bookmarkColor);
                }
                painter->setPen(displayRow == m_cursorLine ? m_textColor : m_gutterTextColor);
                painter->drawText(QRectF(8.0, y, gutterW - 16.0, m_rowHeight),
                                  Qt::AlignRight | Qt::AlignVCenter, QString::number(fileLine + 1));
            }

            paintRowText(painter, *row, byteStart, byteEnd, textX, y + m_ascent, m_cellWidth,
                         m_rowHeight, isRowSelected, fileLine, selStart, selEnd);
            ++visualRow;
        }

        ++displayRow;
        subRowSkip = 0;
    }

    return anyWindowed;
}

void LogViewportItem::paint(QPainter* painter) {
    if (!painter) {
        return;
    }
    const double w = width();
    const double h = height();
    if (w <= 0.0 || h <= 0.0) {
        return;
    }

    const auto ctx = resolveContext();
    const int gutterW = gutterWidthPx();

    const double devDpr = painter->device() ? painter->device()->devicePixelRatio() : 1.0;
    const double xformScale = std::hypot(painter->transform().m11(), painter->transform().m12());
    const double effectiveScale = std::max(1.0, devDpr * (xformScale > 0.01 ? xformScale : 1.0));
    const int pixelW = std::max(1, static_cast<int>(std::llround(w * effectiveScale)));
    const int pixelH = std::max(1, static_cast<int>(std::llround(h * effectiveScale)));
    const QSize pixelSize(pixelW, pixelH);

    ScrollBlitKey key;
    key.pixelSize = pixelSize;
    key.dprMilli = static_cast<int>(std::llround(effectiveScale * 1000.0));
    key.totalLines = m_totalLines;
    key.leftColumn = m_leftColumn;
    key.wrapLines = m_wrapLines;
    key.showGutter = m_showGutter;
    key.filteredMode = m_filteredMode;
    key.snapshotGeneration = ctx.snapshot ? ctx.snapshot->generation : 0;
    key.snapshotEpoch = ctx.snapshot ? ctx.snapshot->epoch : 0;
    key.matchSetPtr = ctx.matchSet.get();
    key.inverted = ctx.inverted;
    key.backendPtr = ctx.backend.get();
    key.highlighterPtr = ctx.highlighter.get();
    key.cursorLine = m_cursorLine;
    key.hasSelection = m_hasSelection;
    key.selAnchor = m_selAnchor;
    key.selActive = m_selActive;
    key.monoFontSizePx = m_monoFontSizePx;
    key.fontFamily = m_fontFamily;
    key.appearanceRevision = m_appearanceRevision;

    if (m_scrollBlitCache.size() != pixelSize ||
        m_scrollBlitCache.format() != QImage::Format_ARGB32_Premultiplied) {
        m_scrollBlitCache = QImage(pixelSize, QImage::Format_ARGB32_Premultiplied);
        m_blitValid = false;
    }
    if (!qFuzzyCompare(m_scrollBlitCache.devicePixelRatio(), effectiveScale)) {
        m_scrollBlitCache.setDevicePixelRatio(effectiveScale);
        m_blitValid = false;
    }

    bool handled = false;
    if (m_blitValid && key == m_blitKey) {
        if (m_topLine == m_blitTopLine && m_topSubRow == m_blitTopSubRow) {
            setWindowedFallback(m_blitAnyWindowed);
            handled = true;
        } else if (!m_wrapLines && m_totalLines > 0 && m_topSubRow == 0) {
            const qint64 deltaLines = m_topLine - m_blitTopLine;
            const double rowHeightScaled = m_rowHeight * effectiveScale;
            const bool exactRowPx = std::abs(rowHeightScaled - std::round(rowHeightScaled)) < 1e-4;
            const int rowHeightPx = static_cast<int>(std::llround(rowHeightScaled));
            const int maxRows = visibleRowCapacity();
            const int completeRows = (rowHeightPx > 0) ? (pixelH / rowHeightPx) : 0;

            if (exactRowPx && rowHeightPx > 0 && deltaLines != 0 &&
                std::abs(deltaLines) < completeRows) {
                uchar* bits = m_scrollBlitCache.bits();
                const auto bpl = static_cast<std::size_t>(m_scrollBlitCache.bytesPerLine());
                const int absDelta = static_cast<int>(std::abs(deltaLines));
                const int shiftPx = absDelta * rowHeightPx;

                if (static_cast<int>(m_blitRowWindowed.size()) < maxRows) {
                    m_blitRowWindowed.resize(static_cast<std::size_t>(maxRows), false);
                }

                int dirtyStart = 0;
                int dirtyEnd = 0;
                if (deltaLines > 0) {
                    const int preservedRows = completeRows - absDelta;
                    const int copyPx = preservedRows * rowHeightPx;
                    std::memmove(bits, bits + static_cast<std::size_t>(shiftPx) * bpl,
                                 static_cast<std::size_t>(copyPx) * bpl);
                    for (int r = 0; r < preservedRows; ++r) {
                        m_blitRowWindowed[static_cast<std::size_t>(r)] =
                            m_blitRowWindowed[static_cast<std::size_t>(r + absDelta)];
                    }
                    dirtyStart = preservedRows;
                    dirtyEnd = maxRows;
                } else {
                    const int copyPx = pixelH - shiftPx;
                    std::memmove(bits + static_cast<std::size_t>(shiftPx) * bpl, bits,
                                 static_cast<std::size_t>(copyPx) * bpl);
                    for (int r = maxRows - 1; r >= absDelta; --r) {
                        m_blitRowWindowed[static_cast<std::size_t>(r)] =
                            m_blitRowWindowed[static_cast<std::size_t>(r - absDelta)];
                    }
                    dirtyStart = 0;
                    dirtyEnd = absDelta;
                }

                QPainter cachePainter(&m_scrollBlitCache);
                cachePainter.setFont(m_monoFont);
                paintUnwrappedRowRange(&cachePainter, ctx, w, h, gutterW, dirtyStart, dirtyEnd);
                cachePainter.end();
                m_blitTopLine = m_topLine;
                m_blitTopSubRow = m_topSubRow;
                m_blitAnyWindowed = std::any_of(m_blitRowWindowed.begin(), m_blitRowWindowed.end(),
                                                [](bool b) { return b; });
                setWindowedFallback(m_blitAnyWindowed);
                handled = true;
            }
        }
    }

    if (!handled) {
        QPainter cachePainter(&m_scrollBlitCache);
        cachePainter.setFont(m_monoFont);
        if (m_totalLines <= 0) {
            cachePainter.fillRect(QRectF(0.0, 0.0, w, h), m_bgColor);
            if (gutterW > 0) {
                cachePainter.fillRect(QRectF(0.0, 0.0, gutterW, h), m_gutterBgColor);
                cachePainter.setPen(m_outlineColor);
                cachePainter.drawLine(QPointF(static_cast<double>(gutterW) - 0.5, 0.0),
                                      QPointF(static_cast<double>(gutterW) - 0.5, h));
            }
            m_blitRowWindowed.clear();
            m_blitAnyWindowed = false;
        } else if (!m_wrapLines) {
            const int maxRows = visibleRowCapacity();
            m_blitRowWindowed.assign(static_cast<std::size_t>(maxRows), false);
            paintUnwrappedRowRange(&cachePainter, ctx, w, h, gutterW, 0, maxRows);
            m_blitAnyWindowed = std::any_of(m_blitRowWindowed.begin(), m_blitRowWindowed.end(),
                                            [](bool b) { return b; });
        } else {
            m_blitRowWindowed.clear();
            m_blitAnyWindowed = paintWrappedFull(&cachePainter, ctx, w, h, gutterW);
        }
        cachePainter.end();

        m_blitKey = key;
        m_blitTopLine = m_topLine;
        m_blitTopSubRow = m_topSubRow;
        m_blitValid = true;
        setWindowedFallback(m_blitAnyWindowed);
    }

    painter->save();
    painter->setCompositionMode(QPainter::CompositionMode_Source);
    painter->drawImage(QPointF(0.0, 0.0), m_scrollBlitCache);
    painter->restore();
}

void LogViewportItem::paintRowText(QPainter* painter, const ViewportRowCache::RowEntry& row,
                                   std::size_t byteStart, std::size_t byteEnd, double textX,
                                   double baselineY, double cellW, double rowH, bool isSelectedRow,
                                   qlogg::core::LineNumber fileLine, const TextPosition& selStart,
                                   const TextPosition& selEnd) {
    const double rowTop = baselineY - m_ascent;
    const int textCols = visibleTextColumns();
    const std::int64_t skipCols = m_wrapLines ? 0 : static_cast<std::int64_t>(m_leftColumn);

    const std::string_view text = row.utf8Text;
    const QColor baseFg = (row.baseFgRgba != 0U) ? QColor::fromRgba(row.baseFgRgba) : m_textColor;

    // WholeLine highlighter base background (painted beneath selection and spans).
    if (row.baseBgRgba != 0U) {
        painter->fillRect(QRectF(textX, rowTop, static_cast<double>(textCols + 2) * cellW, rowH),
                          QColor::fromRgba(row.baseBgRgba));
    }
    // Selection highlight band
    if (isSelectedRow) {
        const std::int64_t sColByte = (fileLine == selStart.line) ? selStart.utf8ByteCol : 0;
        const std::int64_t eColByte =
            (fileLine == selEnd.line) ? selEnd.utf8ByteCol : static_cast<std::int64_t>(byteEnd);
        std::int64_t col = 0;
        std::size_t pos = byteStart;
        double selLeftX = -1.0;
        double selRightX = -1.0;
        while (pos < byteEnd) {
            std::size_t len = 0;
            const char32_t cp = nextUtf8CodePoint(text, pos, len);
            if (len == 0) {
                break;
            }
            const std::int64_t nextCol = advanceColumn(col, cp);
            if (static_cast<std::int64_t>(pos) >= sColByte &&
                static_cast<std::int64_t>(pos) < eColByte) {
                const double x0 =
                    textX + static_cast<double>(std::max<std::int64_t>(0, col - skipCols)) * cellW;
                const double x1 =
                    textX +
                    static_cast<double>(std::max<std::int64_t>(0, nextCol - skipCols)) * cellW;
                if (selLeftX < 0.0) {
                    selLeftX = x0;
                }
                selRightX = x1;
            }
            col = nextCol;
            pos += len;
        }
        if (selRightX > selLeftX && selLeftX >= 0.0) {
            painter->fillRect(QRectF(selLeftX, rowTop, selRightX - selLeftX, rowH),
                              m_selectionBgColor);
        }
    }

    // Draw visible glyph segments (with Stage 2 highlight/search spans)
    std::int64_t col = 0;
    std::size_t pos = byteStart;
    std::string run;
    double runStartX = textX;
    bool runHasSpan = false;
    QColor runBg;
    QColor runFg = baseFg;

    auto flushRun = [&]() {
        if (run.empty()) {
            return;
        }
        const QString qStr = QString::fromUtf8(run.data(), static_cast<qsizetype>(run.size()));
        if (runHasSpan && runBg.alpha() > 0) {
            const double runW = static_cast<double>(col - skipCols) * cellW - (runStartX - textX);
            painter->fillRect(QRectF(runStartX, rowTop, std::max(0.0, runW), rowH), runBg);
        }
        painter->setPen(runFg);
        painter->drawText(QPointF(runStartX, baselineY), qStr);
        run.clear();
    };

    while (pos < byteEnd) {
        std::size_t len = 0;
        const char32_t cp = nextUtf8CodePoint(text, pos, len);
        if (len == 0) {
            break;
        }
        const std::int64_t nextCol = advanceColumn(col, cp);
        if (nextCol <= skipCols) {
            col = nextCol;
            pos += len;
            continue;
        }
        if (col - skipCols >= textCols + 2) {
            break;
        }

        // Check active spans covering byte pos
        bool hasSpan = false;
        QColor fg = baseFg;
        QColor bg;
        for (const auto& sp : row.spans) {
            if (pos >= sp.startByte && pos < sp.startByte + sp.lengthBytes) {
                hasSpan = true;
                if (sp.source == qlogg::core::SpanSource::SearchMatch) {
                    bg = m_matchHighlightBg;
                    fg = m_matchHighlightFg;
                } else {
                    if (sp.bgRgba != 0) {
                        bg = QColor::fromRgba(sp.bgRgba);
                    }
                    if (sp.fgRgba != 0) {
                        fg = QColor::fromRgba(sp.fgRgba);
                    }
                }
            }
        }

        if (run.empty()) {
            runStartX = textX + static_cast<double>(col - skipCols) * cellW;
            runHasSpan = hasSpan;
            runBg = bg;
            runFg = fg;
        } else if (hasSpan != runHasSpan || bg != runBg || fg != runFg) {
            flushRun();
            runStartX = textX + static_cast<double>(col - skipCols) * cellW;
            runHasSpan = hasSpan;
            runBg = bg;
            runFg = fg;
        }

        if (cp == U'\t') {
            const std::int64_t spaces = nextCol - col;
            run.append(static_cast<std::size_t>(std::max<std::int64_t>(1, spaces)), ' ');
        } else {
            run.append(text.data() + pos, len);
        }

        col = nextCol;
        pos += len;
    }
    flushRun();
}

void LogViewportItem::jumpToLine(qint64 zeroBasedLine) {
    if (m_totalLines <= 0) {
        return;
    }
    const qint64 clamped = std::clamp<qint64>(zeroBasedLine, 0, m_totalLines - 1);
    setCursorLine(clamped);
    setTopLine(clamped);
}

void LogViewportItem::clearSelection() {
    if (!m_hasSelection && !m_draggingSelection) {
        return;
    }
    m_hasSelection = false;
    m_draggingSelection = false;
    emit selectionChanged();
    update();
}

qint64 LogViewportItem::estimateSelectionBytes() const {
    if (!m_hasSelection) {
        return 0;
    }
    const TextPosition start = std::min(m_selAnchor, m_selActive);
    const TextPosition end = std::max(m_selAnchor, m_selActive);
    if (start.line == end.line) {
        return std::max<qint64>(0, end.utf8ByteCol - start.utf8ByteCol);
    }

    const auto ctx = resolveContext();
    if (!ctx.indexer || !ctx.snapshot) {
        return (end.line - start.line) * 64 +
               std::max<qint64>(0, end.utf8ByteCol - start.utf8ByteCol);
    }
    auto [s0, e0] = ctx.indexer->lineByteRange(*ctx.snapshot, start.line);
    auto [s1, e1] = ctx.indexer->lineByteRange(*ctx.snapshot, end.line);
    Q_UNUSED(e0);
    Q_UNUSED(e1);
    const qint64 approxStart = static_cast<qint64>(s0) + start.utf8ByteCol;
    const qint64 approxEnd = static_cast<qint64>(s1) + end.utf8ByteCol;
    return std::max<qint64>(0, approxEnd - approxStart);
}

QString LogViewportItem::buildSelectionString(const ActiveContext& ctx, qint64 maxBytes,
                                              bool& exceededOut) const {
    exceededOut = false;
    if (!m_hasSelection) {
        return {};
    }
    const TextPosition start = std::min(m_selAnchor, m_selActive);
    const TextPosition end = std::max(m_selAnchor, m_selActive);

    std::string out;
    for (qint64 line = start.line; line <= end.line; ++line) {
        std::size_t fullRaw = 0;
        bool trunc = false;
        std::string text =
            readRawLineSlice(ctx, line, fullRaw, trunc, 0, static_cast<std::size_t>(maxBytes));
        const std::size_t b0 =
            (line == start.line) ? static_cast<std::size_t>(std::max<qint64>(0, start.utf8ByteCol))
                                 : 0U;
        const std::size_t b1 =
            (line == end.line)
                ? std::min(text.size(),
                           static_cast<std::size_t>(std::max<qint64>(0, end.utf8ByteCol)))
                : text.size();
        if (b0 < b1 && b0 < text.size()) {
            out.append(text.data() + b0, std::min(b1, text.size()) - b0);
        }
        if (line < end.line) {
            out.push_back('\n');
        }
        if (static_cast<qint64>(out.size()) > maxBytes) {
            exceededOut = true;
            return {};
        }
    }
    return QString::fromUtf8(out.data(), static_cast<qsizetype>(out.size()));
}

void LogViewportItem::copySelection(bool confirmed) {
    if (!m_hasSelection) {
        return;
    }
    const qint64 estBytes = estimateSelectionBytes();
    if (estBytes > kCopyCeilingBytes) {
        emit copyLimitExceeded(estBytes);
        return;
    }
    if (estBytes > kCopyConfirmBytes && !confirmed) {
        emit largeCopyConfirmationRequested(estBytes);
        return;
    }

    const auto ctx = resolveContext();
    bool exceeded = false;
    const QString text = buildSelectionString(ctx, kCopyCeilingBytes, exceeded);
    if (exceeded) {
        emit copyLimitExceeded(kCopyCeilingBytes + 1);
        return;
    }
    if (auto* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(text);
    }
}

QString LogViewportItem::selectionOrCurrentLine() {
    const auto ctx = resolveContext();
    if (m_hasSelection) {
        bool exceeded = false;
        return buildSelectionString(ctx, kCopyConfirmBytes, exceeded);
    }
    const auto fileLine = resolveFileLine(ctx, m_cursorLine);
    if (fileLine < 0) {
        return {};
    }
    std::size_t fullRaw = 0;
    bool trunc = false;
    return QString::fromStdString(
        readRawLineSlice(ctx, fileLine, fullRaw, trunc, 0, qlogg::core::kStage2FullLineMaxBytes));
}

QString LogViewportItem::accessibleText() const {
    const auto ctx = resolveContext();
    const auto fileLine = resolveFileLine(ctx, m_cursorLine);
    if (fileLine < 0) {
        return {};
    }
    std::size_t fullRaw = 0;
    bool trunc = false;
    return QString::fromStdString(readRawLineSlice(ctx, fileLine, fullRaw, trunc, 0, 1024));
}

TextPosition LogViewportItem::hitTestPosition(const ActiveContext& ctx, const QPointF& pos) {
    const int rowIdx = std::max(0, static_cast<int>(std::floor(pos.y() / m_rowHeight)));
    const qint64 displayRow =
        std::clamp<qint64>(m_topLine + rowIdx, 0, std::max<qint64>(0, m_totalLines - 1));
    const qint64 fileLine = resolveFileLine(ctx, displayRow);
    if (fileLine < 0) {
        return {0, 0};
    }
    const double textX = static_cast<double>(gutterWidthPx()) + 8.0;
    const std::int64_t clickedCol =
        std::max<std::int64_t>(
            0, static_cast<std::int64_t>(std::floor((pos.x() - textX) / m_cellWidth))) +
        (m_wrapLines ? 0 : static_cast<std::int64_t>(m_leftColumn));

    const auto* row = fetchRow(ctx, fileLine, true);
    if (!row) {
        return {fileLine, 0};
    }
    std::int64_t col = 0;
    std::size_t bytePos = 0;
    while (bytePos < row->utf8Text.size() && col < clickedCol) {
        std::size_t len = 0;
        const char32_t cp = nextUtf8CodePoint(row->utf8Text, bytePos, len);
        if (len == 0) {
            break;
        }
        col = advanceColumn(col, cp);
        bytePos += len;
    }
    return {fileLine, static_cast<std::int64_t>(bytePos)};
}

void LogViewportItem::moveCursorBy(qint64 deltaLines, bool extendSelection) {
    if (m_totalLines <= 0) {
        return;
    }
    const qint64 oldCursor = m_cursorLine;
    const qint64 nextCursor = std::clamp<qint64>(oldCursor + deltaLines, 0, m_totalLines - 1);
    if (deltaLines < 0) {
        emit userScrolledUp();
    }
    setCursorLine(nextCursor);
    const int pageRows = std::max(1, visibleRowCapacity() - 2);
    if (nextCursor < m_topLine) {
        setTopLine(nextCursor);
    } else if (nextCursor >= m_topLine + pageRows) {
        setTopLine(nextCursor - pageRows + 1);
    }

    const auto ctx = resolveContext();
    const auto newFileLine = resolveFileLine(ctx, nextCursor);
    if (extendSelection && newFileLine >= 0) {
        if (!m_hasSelection) {
            const auto oldFileLine = resolveFileLine(ctx, oldCursor);
            m_selAnchor = {std::max<qint64>(0, oldFileLine), 0};
        }
        m_selActive = {newFileLine, 0};
        m_hasSelection = (m_selAnchor != m_selActive);
        emit selectionChanged();
        update();
    } else if (m_hasSelection) {
        clearSelection();
    }
}

void LogViewportItem::keyPressEvent(QKeyEvent* event) {
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    const bool ctrl = event->modifiers().testFlag(Qt::ControlModifier);

    if (ctrl && event->key() == Qt::Key_C) {
        copySelection(false);
        event->accept();
        return;
    }

    const int pageStep = std::max(1, visibleRowCapacity() - 2);
    switch (event->key()) {
    case Qt::Key_Up:
        moveCursorBy(-1, shift);
        event->accept();
        return;
    case Qt::Key_Down:
        moveCursorBy(1, shift);
        event->accept();
        return;
    case Qt::Key_PageUp:
        moveCursorBy(-pageStep, shift);
        event->accept();
        return;
    case Qt::Key_PageDown:
        moveCursorBy(pageStep, shift);
        event->accept();
        return;
    case Qt::Key_Home:
        if (ctrl) {
            moveCursorBy(-m_totalLines, shift);
        } else {
            setLeftColumn(0);
        }
        event->accept();
        return;
    case Qt::Key_End:
        if (ctrl) {
            moveCursorBy(m_totalLines, shift);
        }
        event->accept();
        return;
    case Qt::Key_Left:
        setLeftColumn(m_leftColumn - 4);
        event->accept();
        return;
    case Qt::Key_Right:
        setLeftColumn(m_leftColumn + 4);
        event->accept();
        return;
    default:
        break;
    }
    QQuickPaintedItem::keyPressEvent(event);
}

void LogViewportItem::wheelEvent(QWheelEvent* event) {
    const QPoint angle = event->angleDelta();
    if (angle.y() != 0) {
        const qint64 step = (angle.y() > 0) ? -3 : 3;
        if (step < 0) {
            emit userScrolledUp();
        }
        setTopLine(m_topLine + step);
        event->accept();
        return;
    }
    if (angle.x() != 0) {
        const int hStep = (angle.x() > 0) ? -4 : 4;
        setLeftColumn(m_leftColumn + hStep);
        event->accept();
        return;
    }
    QQuickPaintedItem::wheelEvent(event);
}

void LogViewportItem::mousePressEvent(QMouseEvent* event) {
    forceActiveFocus();
    if (event->button() != Qt::LeftButton) {
        QQuickPaintedItem::mousePressEvent(event);
        return;
    }

    const auto ctx = resolveContext();
    const int gutterW = gutterWidthPx();
    if (gutterW > 0 && event->position().x() < static_cast<double>(gutterW)) {
        const int rowIdx =
            std::max(0, static_cast<int>(std::floor(event->position().y() / m_rowHeight)));
        const qint64 displayRow =
            std::clamp<qint64>(m_topLine + rowIdx, 0, std::max<qint64>(0, m_totalLines - 1));
        const qint64 fileLine = resolveFileLine(ctx, displayRow);
        if (fileLine >= 0) {
            emit bookmarkToggleRequested(fileLine);
        }
        event->accept();
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastClickMs < 400) {
        ++m_clickCount;
    } else {
        m_clickCount = 1;
    }
    m_lastClickMs = now;

    const TextPosition pos = hitTestPosition(ctx, event->position());
    const int rowIdx =
        std::max(0, static_cast<int>(std::floor(event->position().y() / m_rowHeight)));
    const qint64 displayRow =
        std::clamp<qint64>(m_topLine + rowIdx, 0, std::max<qint64>(0, m_totalLines - 1));
    setCursorLine(displayRow);

    if (m_clickCount >= 3) {
        // Triple-click selects full line
        const auto* row = fetchRow(ctx, pos.line, true);
        const std::int64_t endByte = row ? static_cast<std::int64_t>(row->utf8Text.size()) : 0;
        m_selAnchor = {pos.line, 0};
        m_selActive = {pos.line, endByte};
        m_hasSelection = (endByte > 0);
        emit selectionChanged();
        update();
        event->accept();
        return;
    }

    m_selAnchor = pos;
    m_selActive = pos;
    m_hasSelection = false;
    m_draggingSelection = true;
    emit selectionChanged();
    update();
    event->accept();
}

void LogViewportItem::mouseMoveEvent(QMouseEvent* event) {
    if (!m_draggingSelection || !(event->buttons() & Qt::LeftButton)) {
        QQuickPaintedItem::mouseMoveEvent(event);
        return;
    }
    const auto ctx = resolveContext();
    m_selActive = hitTestPosition(ctx, event->position());
    m_hasSelection = (m_selAnchor != m_selActive);
    emit selectionChanged();
    update();
    event->accept();
}

void LogViewportItem::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_draggingSelection = false;
        event->accept();
        return;
    }
    QQuickPaintedItem::mouseReleaseEvent(event);
}

void LogViewportItem::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QQuickPaintedItem::mouseDoubleClickEvent(event);
        return;
    }
    const auto ctx = resolveContext();
    const TextPosition pos = hitTestPosition(ctx, event->position());
    if (m_filteredMode) {
        emit lineActivated(pos.line);
    }

    const auto* row = fetchRow(ctx, pos.line, true);
    if (!row || row->utf8Text.empty()) {
        event->accept();
        return;
    }
    const std::string_view text = row->utf8Text;
    std::size_t idx =
        std::min(static_cast<std::size_t>(std::max<std::int64_t>(0, pos.utf8ByteCol)), text.size());
    std::size_t start = idx;
    while (start > 0 &&
           isWordChar(static_cast<char32_t>(static_cast<unsigned char>(text[start - 1])))) {
        --start;
    }
    std::size_t end = idx;
    while (end < text.size() &&
           isWordChar(static_cast<char32_t>(static_cast<unsigned char>(text[end])))) {
        ++end;
    }
    m_selAnchor = {pos.line, static_cast<std::int64_t>(start)};
    m_selActive = {pos.line, static_cast<std::int64_t>(end)};
    m_hasSelection = (start < end);
    emit selectionChanged();
    update();
    event->accept();
}

void LogViewportItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        update();
    }
}

} // namespace qlogg::app
