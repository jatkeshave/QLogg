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
#include <QSGNode>
#include <QSGSimpleRectNode>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QSGTransformNode>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>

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

// Merges highlighter MatchSpan intervals (already flattened last-wins) with SearchMatch intervals
// into sorted, disjoint ResolvedSpans where SearchMatch overrides overlapping highlights.
void buildResolvedSpans(const std::vector<qlogg::core::HighlightSpan>& rawSpans,
                        std::size_t lineLen, std::vector<ViewportRowCache::ResolvedSpan>& out) {
    out.clear();
    if (rawSpans.empty() || lineLen == 0) {
        return;
    }

    std::vector<ViewportRowCache::ResolvedSpan> hl;
    std::vector<ViewportRowCache::ResolvedSpan> srch;
    hl.reserve(rawSpans.size());
    srch.reserve(rawSpans.size());

    for (const auto& sp : rawSpans) {
        if (sp.lengthBytes == 0) {
            continue;
        }
        const std::uint64_t s = sp.startByte;
        if (s >= lineLen) {
            continue;
        }
        const std::uint64_t e = std::min<std::uint64_t>(s + sp.lengthBytes, lineLen);
        if (e <= s) {
            continue;
        }
        if (sp.source == qlogg::core::SpanSource::SearchMatch) {
            srch.push_back(ViewportRowCache::ResolvedSpan{
                static_cast<std::uint32_t>(s), static_cast<std::uint32_t>(e), 0U, 0U, true});
        } else {
            hl.push_back(ViewportRowCache::ResolvedSpan{static_cast<std::uint32_t>(s),
                                                        static_cast<std::uint32_t>(e), sp.fgRgba,
                                                        sp.bgRgba, false});
        }
    }

    auto sortAndCoalesceSearch = [](std::vector<ViewportRowCache::ResolvedSpan>& v) {
        if (v.size() <= 1U) {
            return;
        }
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
            return a.startByte < b.startByte ||
                   (a.startByte == b.startByte && a.endByte < b.endByte);
        });
        std::size_t write = 0;
        for (std::size_t i = 1; i < v.size(); ++i) {
            if (v[i].startByte <= v[write].endByte) {
                v[write].endByte = std::max(v[write].endByte, v[i].endByte);
            } else {
                v[++write] = v[i];
            }
        }
        v.resize(write + 1);
    };

    sortAndCoalesceSearch(srch);
    if (hl.size() > 1U) {
        std::sort(hl.begin(), hl.end(),
                  [](const auto& a, const auto& b) { return a.startByte < b.startByte; });
    }

    if (srch.empty()) {
        out = std::move(hl);
        return;
    }
    if (hl.empty()) {
        out = std::move(srch);
        return;
    }

    out.reserve(hl.size() + srch.size() * 2U);
    std::size_t hi = 0;
    std::size_t si = 0;
    std::uint32_t cur = 0;
    while (hi < hl.size() || si < srch.size()) {
        if (si >= srch.size()) {
            const auto& h = hl[hi++];
            if (h.endByte > cur) {
                auto seg = h;
                seg.startByte = std::max(seg.startByte, cur);
                out.push_back(seg);
                cur = seg.endByte;
            }
            continue;
        }
        if (hi >= hl.size()) {
            const auto& s = srch[si++];
            if (s.endByte > cur) {
                auto seg = s;
                seg.startByte = std::max(seg.startByte, cur);
                out.push_back(seg);
                cur = seg.endByte;
            }
            continue;
        }

        const auto& h = hl[hi];
        const auto& s = srch[si];
        const std::uint32_t hStart = std::max(h.startByte, cur);
        const std::uint32_t sStart = std::max(s.startByte, cur);

        if (h.endByte <= cur) {
            ++hi;
            continue;
        }
        if (s.endByte <= cur) {
            ++si;
            continue;
        }

        if (sStart <= hStart) {
            auto seg = s;
            seg.startByte = sStart;
            out.push_back(seg);
            cur = seg.endByte;
            ++si;
        } else {
            // Highlighter segment strictly before next search match
            const std::uint32_t segEnd = std::min(h.endByte, sStart);
            if (segEnd > hStart) {
                auto seg = h;
                seg.startByte = hStart;
                seg.endByte = segEnd;
                out.push_back(seg);
                cur = segEnd;
            }
            if (h.endByte <= sStart) {
                ++hi;
            }
        }
    }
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

class ViewportRootNode final : public QSGTransformNode {
public:
    ViewportRootNode() {
        bgLayer = new QSGNode();
        wholeLineBgLayer = new QSGNode();
        overlayLayer = new QSGNode();
        rowTextureLayer = new QSGNode();
        cursorGutterNode = new QSGSimpleTextureNode();
        cursorGutterNode->setFiltering(QSGTexture::Nearest);
        cursorGutterNode->setOwnsTexture(false);
        cursorGutterLayer = new QSGNode();

        appendChildNode(bgLayer);
        appendChildNode(wholeLineBgLayer);
        appendChildNode(overlayLayer);
        appendChildNode(rowTextureLayer);
        appendChildNode(cursorGutterLayer);
    }

    ~ViewportRootNode() override {
        // Detach texture nodes before destroying owned QSGTexture objects (ownsTexture == false).
        while (QSGNode* child = rowTextureLayer->firstChild()) {
            rowTextureLayer->removeChildNode(child);
            delete child;
        }
        if (cursorGutterNodeAttached) {
            cursorGutterLayer->removeChildNode(cursorGutterNode);
            cursorGutterNodeAttached = false;
        }
        delete cursorGutterNode;
        texturesByTileId.clear();
        cursorGutterTexture.reset();
    }

    QSGNode* bgLayer = nullptr;
    QSGNode* wholeLineBgLayer = nullptr;
    QSGNode* overlayLayer = nullptr;
    QSGNode* rowTextureLayer = nullptr;
    QSGNode* cursorGutterLayer = nullptr;
    QSGSimpleTextureNode* cursorGutterNode = nullptr;
    bool cursorGutterNodeAttached = false;

    std::uint64_t lastPoolGeneration = 0;
    std::unordered_map<std::uint64_t, std::unique_ptr<QSGTexture>> texturesByTileId;
    std::uint64_t lastCursorGutterTileId = 0;
    std::unique_ptr<QSGTexture> cursorGutterTexture;
};

template <typename RectVec> bool reconcileFlatColorLayer(QSGNode* layer, const RectVec& rects) {
    bool added = false;
    QSGNode* node = layer->firstChild();
    for (const auto& entry : rects) {
        QSGSimpleRectNode* flat = nullptr;
        const bool isNew = (node == nullptr);
        if (!isNew) {
            flat = static_cast<QSGSimpleRectNode*>(node);
            node = node->nextSibling();
        } else {
            flat = new QSGSimpleRectNode();
        }
        if (flat->rect() != entry.rect) {
            flat->setRect(entry.rect);
        }
        if (flat->color() != entry.color) {
            flat->setColor(entry.color);
        }
        if (isNew) {
            layer->appendChildNode(flat);
            added = true;
        }
    }
    while (node != nullptr) {
        QSGNode* next = node->nextSibling();
        layer->removeChildNode(node);
        delete node;
        node = next;
    }
    return added;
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

LogViewportItem::LogViewportItem(QQuickItem* parent) : QQuickItem(parent) {
    registerAccessibilityFactory();
    setFlag(QQuickItem::ItemHasContents, true);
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
    invalidateRowTilePool();
    m_lastGeneration = 0;
    m_lastSearchRevision = 0;
    m_lastBackendPtr = nullptr;
    m_lastInverted = false;
    m_lastVisibleFileLines.clear();
    clearSelection();

    if (m_tab) {
        const auto initCtx = resolveContext();
        m_lastSearchRevision = initCtx.searchRevision;
        m_lastBackendPtr = initCtx.backend.get();
        m_lastInverted = initCtx.inverted;
        connect(m_tab, &LogTabController::documentReset, this, [this]() {
            m_rowCache.clear();
            invalidateRowTilePool();
            m_lastVisibleFileLines.clear();
            m_topLine = 0;
            m_topSubRow = 0;
            m_leftColumn = 0;
            clearSelection();
            refreshFromTab();
        });
        connect(m_tab, &LogTabController::snapshotUpdated, this, [this]() { refreshFromTab(); });
        connect(m_tab, &LogTabController::matchSetUpdated, this, [this]() {
            const auto ctx = resolveContext();
            const bool queryChanged = (ctx.searchRevision != m_lastSearchRevision) ||
                                      (ctx.backend.get() != m_lastBackendPtr) ||
                                      (m_filteredMode && ctx.inverted != m_lastInverted);
            if (queryChanged) {
                m_lastSearchRevision = ctx.searchRevision;
                m_lastBackendPtr = ctx.backend.get();
                m_lastInverted = ctx.inverted;
                m_rowCache.clear();
                invalidateRowTilePool();
                m_lastVisibleFileLines.clear();
                refreshFromTab();
                return;
            }
            if (!m_filteredMode) {
                // Unchanged query on 25 Hz progress snapshot: unfiltered viewport keeps all caches.
                return;
            }
            // Filtered mode: keep decoded row cache intact and re-polish only if visible lines
            // changed.
            const qint64 nextTotal = ctx.matchSet ? ctx.matchSet->totalMatches(ctx.inverted) : 0;
            const bool totalChanged = (nextTotal != m_totalLines);
            if (totalChanged) {
                updateTotalLines(nextTotal);
            }
            const int cap = visibleRowCapacity();
            std::vector<qlogg::core::LineNumber> nextVisible;
            nextVisible.reserve(static_cast<std::size_t>(cap));
            for (int r = 0; r < cap; ++r) {
                const qint64 displayRow = m_topLine + static_cast<qint64>(r);
                if (displayRow < 0 || displayRow >= m_totalLines) {
                    break;
                }
                const auto fl = resolveFileLine(ctx, displayRow);
                if (fl < 0) {
                    break;
                }
                nextVisible.push_back(fl);
            }
            if (totalChanged || nextVisible != m_lastVisibleFileLines) {
                m_lastVisibleFileLines = std::move(nextVisible);
                polish();
            }
        });
        connect(m_tab, &LogTabController::bookmarksChanged, this, [this]() { polish(); });
        connect(m_tab, &LogTabController::encodingChanged, this, [this]() {
            m_rowCache.clear();
            ++m_textAppearanceRevision;
            invalidateRowTilePool();
            polish();
        });
        connect(m_tab, &LogTabController::activeChanged, this, [this](bool active) {
            if (!active) {
                clearRowCache();
            }
        });
        connect(m_tab, &LogTabController::highlighterChanged, this, [this]() {
            m_rowCache.clear();
            ++m_textAppearanceRevision;
            invalidateRowTilePool();
            polish();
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
    polish();
}

void LogViewportItem::setTopSubRow(int subRow) {
    const int clamped = std::max(0, subRow);
    if (m_topSubRow == clamped) {
        return;
    }
    m_topSubRow = clamped;
    emit topSubRowChanged();
    polish();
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
    polish();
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
    polish();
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
            polish();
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
    polish();
}

void LogViewportItem::setShowGutter(bool show) {
    if (m_showGutter == show) {
        return;
    }
    m_showGutter = show;
    emit showGutterChanged();
    polish();
}

void LogViewportItem::setFilteredMode(bool filtered) {
    if (m_filteredMode == filtered) {
        return;
    }
    m_filteredMode = filtered;
    m_rowCache.clear();
    m_lastVisibleFileLines.clear();
    invalidateRowTilePool();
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
    polish();
}

void LogViewportItem::setFontFamily(const QString& family) {
    if (m_fontFamily == family) {
        return;
    }
    m_fontFamily = family;
    recomputeMetrics();
    emit appearanceChanged();
    polish();
}

// Overlay color setters do NOT bump m_textAppearanceRevision or invalidate row text tiles.
#define QLOGG_OVERLAY_COLOR_SETTER(Name, Member)                                                   \
    void LogViewportItem::set##Name(const QColor& c) {                                             \
        if (Member == c) {                                                                         \
            return;                                                                                \
        }                                                                                          \
        Member = c;                                                                                \
        emit appearanceChanged();                                                                  \
        polish();                                                                                  \
    }

// Text/pill color setters bump m_textAppearanceRevision so row tiles rebuild once in updatePolish.
#define QLOGG_TEXT_COLOR_SETTER(Name, Member)                                                      \
    void LogViewportItem::set##Name(const QColor& c) {                                             \
        if (Member == c) {                                                                         \
            return;                                                                                \
        }                                                                                          \
        Member = c;                                                                                \
        ++m_textAppearanceRevision;                                                                \
        emit appearanceChanged();                                                                  \
        polish();                                                                                  \
    }

QLOGG_OVERLAY_COLOR_SETTER(BackgroundColor, m_bgColor)
QLOGG_TEXT_COLOR_SETTER(TextColor, m_textColor)
QLOGG_TEXT_COLOR_SETTER(SecondaryTextColor, m_secondaryTextColor)
QLOGG_OVERLAY_COLOR_SETTER(GutterBgColor, m_gutterBgColor)
QLOGG_TEXT_COLOR_SETTER(GutterTextColor, m_gutterTextColor)
QLOGG_OVERLAY_COLOR_SETTER(OutlineColor, m_outlineColor)
QLOGG_OVERLAY_COLOR_SETTER(SelectionBgColor, m_selectionBgColor)
QLOGG_OVERLAY_COLOR_SETTER(CursorLineBgColor, m_cursorLineBgColor)
QLOGG_TEXT_COLOR_SETTER(MatchHighlightBg, m_matchHighlightBg)
QLOGG_TEXT_COLOR_SETTER(MatchHighlightFg, m_matchHighlightFg)
QLOGG_OVERLAY_COLOR_SETTER(BookmarkColor, m_bookmarkColor)

#undef QLOGG_OVERLAY_COLOR_SETTER
#undef QLOGG_TEXT_COLOR_SETTER

void LogViewportItem::recomputeMetrics() {
    m_monoFont = QFont(m_fontFamily);
    m_monoFont.setPixelSize(m_monoFontSizePx);
    m_monoFont.setStyleHint(QFont::Monospace);
    const QFontMetricsF fm(m_monoFont);
    m_cellWidth = std::max(4.0, fm.horizontalAdvance(QLatin1Char('M')));
    m_baseRowHeight = std::max(14.0, std::ceil(fm.height()) + 4.0);
    m_baseAscent = std::ceil(fm.ascent()) + 2.0;
    syncRowMetricsForScale(effectiveScaleForItem());
}

double LogViewportItem::effectiveScaleForItem() const noexcept {
    const double winDpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const double itemScale = (scale() > 0.01) ? scale() : 1.0;
    return std::max(1.0, winDpr * itemScale);
}

void LogViewportItem::syncRowMetricsForScale(double effectiveScale) {
    const double clampedScale = std::max(1.0, effectiveScale);
    m_rowHeightPx = std::max(1, static_cast<int>(std::ceil(m_baseRowHeight * clampedScale)));
    m_rowHeight = static_cast<double>(m_rowHeightPx) / clampedScale;
    m_ascent = std::min(m_baseAscent, m_rowHeight);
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
        ctx.searchRevision = m_tab->searchRevision();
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
        polish();
        return;
    }
    if (m_filteredMode) {
        updateTotalLines(ctx.matchSet ? ctx.matchSet->totalMatches(ctx.inverted) : 0);
    } else if (ctx.snapshot) {
        if (ctx.snapshot->generation != m_lastGeneration) {
            m_rowCache.clear();
            invalidateRowTilePool();
            m_lastGeneration = ctx.snapshot->generation;
        }
        updateTotalLines(ctx.snapshot->totalLines);
    } else {
        updateTotalLines(0);
    }
    polish();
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
    m_lastSearchRevision = 0;
    m_lastBackendPtr = m_directBackend.get();
    m_lastVisibleFileLines.clear();
    m_rowCache.clear();
    invalidateRowTilePool();
    refreshFromTab();
}

void LogViewportItem::setDirectHighlighter(
    std::shared_ptr<const qlogg::core::HighlighterEngine> highlighter) {
    m_directHighlighter = std::move(highlighter);
    m_rowCache.clear();
    ++m_textAppearanceRevision;
    invalidateRowTilePool();
    polish();
}

void LogViewportItem::setVirtualTotalLinesForTesting(qint64 total) {
    m_virtualTotalLinesOverride = total;
    updateTotalLines(std::max<qint64>(0, total));
    polish();
}

void LogViewportItem::setSelectionForTesting(TextPosition anchor, TextPosition active) {
    m_selAnchor = anchor;
    m_selActive = active;
    m_hasSelection = (anchor != active);
    emit selectionChanged();
    polish();
}

void LogViewportItem::clearRowCache() {
    m_rowCache.clear();
    invalidateRowTilePool();
    m_lastVisibleFileLines.clear();
}

void LogViewportItem::invalidateRowTilePool() {
    m_rowTiles.clear();
    m_rowTileLru.clear();
    m_rowTileBytes = 0;
    m_pendingEvictedTileIds.clear();
    m_tilePoolValid = false;
    ++m_tilePoolGeneration;
    m_cursorGutterFileLine = -1;
    m_cursorGutterImage = QImage();
    m_cursorGutterTileId = 0;
}

void LogViewportItem::evictRowTilesIfNeeded() {
    while ((m_rowTiles.size() > kMaxPooledRowTiles || m_rowTileBytes > kMaxPooledTileBytes) &&
           !m_rowTileLru.empty()) {
        const RowTileKey oldest = m_rowTileLru.back();
        m_rowTileLru.pop_back();
        auto it = m_rowTiles.find(oldest);
        if (it != m_rowTiles.end()) {
            m_rowTileBytes = (m_rowTileBytes >= it->second.first.imageBytes)
                                 ? (m_rowTileBytes - it->second.first.imageBytes)
                                 : 0;
            m_pendingEvictedTileIds.push_back(it->second.first.tileId);
            m_rowTiles.erase(it);
        }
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

    auto readRes =
        ctx.indexer->readLineRaw(*ctx.snapshot, fileLine, windowStartByte, windowMaxBytes);
    fullRawBytesOut = readRes.fullRawBytes;
    truncatedToWindowOut = readRes.truncatedToWindow;
    if (readRes.bytes.empty()) {
        return {};
    }

    // Strip trailing LF (and single trailing CR on CRLF lines)
    std::size_t effective = readRes.bytes.size();
    if (!truncatedToWindowOut) {
        if (ctx.snapshot->framing == qlogg::core::FramingClass::AsciiSuperset) {
            if (effective > 0 && static_cast<char>(readRes.bytes[effective - 1]) == '\n') {
                --effective;
            }
            if (effective > 0 && static_cast<char>(readRes.bytes[effective - 1]) == '\r') {
                --effective;
            }
        }
    }

    std::string utf8;
    qlogg::core::DecodeState state;
    auto decRes = ctx.decoder->decodeChunkToUtf8(
        ctx.snapshot->encoding, std::span<const std::byte>(readRes.bytes.data(), effective), true,
        state, utf8, nullptr);
    if (!qlogg::core::isOk(decRes)) {
        utf8.assign(reinterpret_cast<const char*>(readRes.bytes.data()), effective);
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

    if (entry.hasSpans && !utf8.empty()) {
        buildResolvedSpans(entry.spans, utf8.size(), entry.resolvedSpans);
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

double LogViewportItem::paintRowText(QPainter* painter, const ViewportRowCache::RowEntry& row,
                                     std::size_t byteStart, std::size_t byteEnd, double textX,
                                     double baselineY, double cellW, double rowH) {
    const double rowTop = baselineY - m_ascent;
    const int textCols = visibleTextColumns();
    const std::int64_t skipCols = m_wrapLines ? 0 : static_cast<std::int64_t>(m_leftColumn);

    const std::string_view text = row.utf8Text;
    const QColor baseFg = (row.baseFgRgba != 0U) ? QColor::fromRgba(row.baseFgRgba) : m_textColor;
    const auto& spans = row.resolvedSpans;

    double maxRightX = textX;
    std::int64_t col = 0;
    std::size_t pos = byteStart;
    std::size_t spanIdx = 0;
    while (spanIdx < spans.size() && spans[spanIdx].endByte <= pos) {
        ++spanIdx;
    }

    std::string run;
    run.reserve(256);
    double runStartX = textX;
    bool runHasSpan = false;
    QColor runBg;
    QColor runFg = baseFg;

    auto flushRun = [&]() {
        if (run.empty()) {
            return;
        }
        const double runEndX = textX + static_cast<double>(col - skipCols) * cellW;
        if (runHasSpan && runBg.alpha() > 0) {
            painter->fillRect(QRectF(runStartX, rowTop, std::max(0.0, runEndX - runStartX), rowH),
                              runBg);
        }
        const QString qStr = QString::fromUtf8(run.data(), static_cast<qsizetype>(run.size()));
        painter->setPen(runFg);
        painter->drawText(QPointF(runStartX, baselineY), qStr);
        maxRightX = std::max(maxRightX, runEndX);
        run.clear();
    };

    while (pos < byteEnd) {
        const std::int64_t remainingCols =
            static_cast<std::int64_t>(textCols + 2) - (col - skipCols);
        if (remainingCols <= 0) {
            break;
        }

        while (spanIdx < spans.size() && spans[spanIdx].endByte <= pos) {
            ++spanIdx;
        }

        bool hasSpan = false;
        QColor fg = baseFg;
        QColor bg;
        std::size_t styleEnd = byteEnd;
        if (spanIdx < spans.size()) {
            const auto& sp = spans[spanIdx];
            if (pos >= sp.startByte && pos < sp.endByte) {
                hasSpan = true;
                styleEnd = std::min<std::size_t>(byteEnd, sp.endByte);
                if (sp.isSearchMatch) {
                    bg = m_matchHighlightBg;
                    fg = m_matchHighlightFg;
                } else {
                    if (sp.bgRgba != 0U) {
                        bg = QColor::fromRgba(sp.bgRgba);
                    }
                    if (sp.fgRgba != 0U) {
                        fg = QColor::fromRgba(sp.fgRgba);
                    }
                }
            } else {
                styleEnd = std::min<std::size_t>(byteEnd, sp.startByte);
            }
        }

        // Fast path for contiguous plain ASCII runs without tabs or non-ASCII bytes.
        const auto ch = static_cast<std::uint8_t>(text[pos]);
        if (ch >= 0x20U && ch < 0x7FU) {
            std::size_t runEnd = pos + 1U;
            while (runEnd < styleEnd) {
                const auto b = static_cast<std::uint8_t>(text[runEnd]);
                if (b < 0x20U || b >= 0x7FU) {
                    break;
                }
                ++runEnd;
            }
            const std::size_t chunkLen = runEnd - pos;
            const std::int64_t nextCol = col + static_cast<std::int64_t>(chunkLen);
            if (nextCol <= skipCols) {
                col = nextCol;
                pos = runEnd;
                continue;
            }
            std::size_t visStart = pos;
            if (col < skipCols) {
                visStart += static_cast<std::size_t>(skipCols - col);
                col = skipCols;
            }
            const std::size_t maxChars = static_cast<std::size_t>(
                static_cast<std::int64_t>(textCols + 2) - (col - skipCols));
            const std::size_t visLen = std::min(runEnd - visStart, maxChars);
            if (visLen > 0) {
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
                run.append(text.data() + visStart, visLen);
                col += static_cast<std::int64_t>(visLen);
                pos = visStart + visLen;
                if (pos < runEnd) {
                    break; // Hit right edge of viewport
                }
                continue;
            }
        }

        // General UTF-8 / tab / control / wide code-point path.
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
    return maxRightX;
}

void LogViewportItem::computeSelectionRectForRow(
    const ViewportRowCache::RowEntry& row, std::size_t byteStart, std::size_t byteEnd, double textX,
    double rowTop, double cellW, double rowH, qlogg::core::LineNumber fileLine,
    const TextPosition& selStart, const TextPosition& selEnd, std::vector<ColorRect>& out) {
    const std::int64_t skipCols = m_wrapLines ? 0 : static_cast<std::int64_t>(m_leftColumn);
    const std::int64_t sColByte = (fileLine == selStart.line) ? selStart.utf8ByteCol : 0;
    const std::int64_t eColByte =
        (fileLine == selEnd.line) ? selEnd.utf8ByteCol : static_cast<std::int64_t>(byteEnd);
    const std::string_view text = row.utf8Text;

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
                textX + static_cast<double>(std::max<std::int64_t>(0, nextCol - skipCols)) * cellW;
            if (selLeftX < 0.0) {
                selLeftX = x0;
            }
            selRightX = x1;
        }
        col = nextCol;
        pos += len;
    }
    if (selRightX > selLeftX && selLeftX >= 0.0) {
        out.push_back(
            ColorRect{QRectF(selLeftX, rowTop, selRightX - selLeftX, rowH), m_selectionBgColor});
    }
}

const LogViewportItem::RowTile& LogViewportItem::acquireOrRasterRowTile(
    const ActiveContext& /*ctx*/, const ViewportRowCache::RowEntry* row,
    qlogg::core::LineNumber fileLine, std::size_t byteStart, std::size_t byteEnd,
    bool isFirstSubRow, int pixelW, int gutterW, double effectiveScale, bool& wasMiss) {
    const RowTileKey key{fileLine, static_cast<std::uint32_t>(byteStart),
                         static_cast<std::uint32_t>(byteEnd), isFirstSubRow};
    auto it = m_rowTiles.find(key);
    if (it != m_rowTiles.end()) {
        m_rowTileLru.splice(m_rowTileLru.begin(), m_rowTileLru, it->second.second);
        wasMiss = false;
        return it->second.first;
    }

    wasMiss = true;
    ++m_rowTileRasterCount;

    // Estimate tight tile width from text column count so short lines avoid full-4K allocation.
    const double textX = static_cast<double>(gutterW) + 8.0;
    double estEndX = static_cast<double>(gutterW) + 4.0;
    if (row != nullptr && byteEnd > byteStart) {
        const std::int64_t skipCols = m_wrapLines ? 0 : static_cast<std::int64_t>(m_leftColumn);
        const std::int64_t maxCols = static_cast<std::int64_t>(visibleTextColumns()) + 2;
        const std::size_t rawLen = byteEnd - byteStart;
        bool hasTabOrWide = false;
        for (std::size_t i = byteStart; i < byteEnd; ++i) {
            const auto b = static_cast<std::uint8_t>(row->utf8Text[i]);
            if (b == '\t' || b >= 0x80U) {
                hasTabOrWide = true;
                break;
            }
        }
        const std::int64_t rawCols = hasTabOrWide ? static_cast<std::int64_t>(rawLen) * 2
                                                  : static_cast<std::int64_t>(rawLen);
        const std::int64_t estCols =
            std::min<std::int64_t>(maxCols, std::max<std::int64_t>(0, rawCols - skipCols));
        estEndX = textX + static_cast<double>(estCols) * m_cellWidth + 4.0;
    }
    const int tilePixelW =
        std::clamp(static_cast<int>(std::ceil(estEndX * effectiveScale)) + 4, 1, pixelW);

    QImage img(tilePixelW, m_rowHeightPx, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(effectiveScale);
    img.fill(Qt::transparent);

    double actualRightX = static_cast<double>(gutterW);
    {
        QPainter p(&img);
        p.setFont(m_monoFont);
        if (gutterW > 0 && isFirstSubRow) {
            p.setPen(m_gutterTextColor);
            p.drawText(QRectF(8.0, 0.0, static_cast<double>(gutterW) - 16.0, m_rowHeight),
                       Qt::AlignRight | Qt::AlignVCenter, QString::number(fileLine + 1));
        }
        if (row != nullptr && byteEnd > byteStart) {
            actualRightX = paintRowText(&p, *row, byteStart, byteEnd, textX, m_ascent, m_cellWidth,
                                        m_rowHeight);
        }
    }

    // Shrink tile width tightly to painted content when significantly narrower than estimate.
    const int tightPixelW =
        std::clamp(static_cast<int>(std::ceil(actualRightX * effectiveScale)) + 4, 1, tilePixelW);
    if (tightPixelW + 64 < tilePixelW) {
        img = img.copy(0, 0, tightPixelW, m_rowHeightPx);
    }
    // Reset DPR to 1.0 before handing to QQuickWindow::createTextureFromImage() so Qt's software
    // pixmap texture does not apply an extra 1/effectiveScale scale factor inside
    // QSGSimpleTextureNode.
    img.setDevicePixelRatio(1.0);

    RowTile tile;
    tile.tileId = m_nextTileId++;
    tile.logicalWidth = static_cast<double>(img.width()) / effectiveScale;
    tile.imageBytes = static_cast<std::size_t>(img.sizeInBytes());
    tile.windowedFallback = (row != nullptr) && row->windowedFallback;
    tile.image = std::move(img);

    const std::size_t bytes = tile.imageBytes;
    m_rowTileLru.push_front(key);
    auto [insertedIt, ok] =
        m_rowTiles.emplace(key, std::make_pair(std::move(tile), m_rowTileLru.begin()));
    Q_UNUSED(ok);
    m_rowTileBytes += bytes;
    evictRowTilesIfNeeded();
    return insertedIt->second.first;
}

void LogViewportItem::updateCursorGutterTile(qlogg::core::LineNumber fileLine, int visualRow,
                                             int gutterW, double effectiveScale) {
    if (gutterW <= 0 || fileLine < 0) {
        m_frameSnapshot.hasCursorGutterTile = false;
        return;
    }
    const int gW = std::max(
        1, static_cast<int>(std::floor((gutterW - 1.0 / effectiveScale) * effectiveScale)));
    const int gH = m_rowHeightPx;
    if (m_cursorGutterFileLine != fileLine || m_cursorGutterWidthPx != gW ||
        m_cursorGutterHeightPx != gH || m_cursorGutterAppearanceRev != m_textAppearanceRevision ||
        m_cursorGutterBgColor != m_gutterBgColor || m_cursorGutterImage.isNull()) {
        QImage img(gW, gH, QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(effectiveScale);
        img.fill(m_gutterBgColor);
        {
            QPainter p(&img);
            p.setFont(m_monoFont);
            p.setPen(m_textColor);
            p.drawText(QRectF(8.0, 0.0, static_cast<double>(gutterW) - 16.0, m_rowHeight),
                       Qt::AlignRight | Qt::AlignVCenter, QString::number(fileLine + 1));
        }
        img.setDevicePixelRatio(1.0);
        m_cursorGutterImage = std::move(img);
        m_cursorGutterFileLine = fileLine;
        m_cursorGutterWidthPx = gW;
        m_cursorGutterHeightPx = gH;
        m_cursorGutterAppearanceRev = m_textAppearanceRevision;
        m_cursorGutterBgColor = m_gutterBgColor;
        m_cursorGutterTileId = m_nextTileId++;
    }
    const double y = static_cast<double>(visualRow) * m_rowHeight;
    const double logicalW = static_cast<double>(gW) / effectiveScale;
    m_frameSnapshot.hasCursorGutterTile = true;
    m_frameSnapshot.cursorGutterTileId = m_cursorGutterTileId;
    m_frameSnapshot.cursorGutterRect = QRectF(0.0, y, logicalW, m_rowHeight);
    m_frameSnapshot.cursorGutterImage = m_cursorGutterImage;
}

void LogViewportItem::prepareFrame(double w, double h, double effectiveScale) {
    m_frameSnapshot.valid = false;
    m_frameSnapshot.bgRects.clear();
    m_frameSnapshot.wholeLineBgRects.clear();
    m_frameSnapshot.overlayRects.clear();
    m_frameSnapshot.visibleSlots.clear();
    m_frameSnapshot.hasCursorGutterTile = false;

    if (w <= 0.0 || h <= 0.0) {
        return;
    }

    syncRowMetricsForScale(effectiveScale);

    const auto ctx = resolveContext();
    const int gutterW = gutterWidthPx();
    const int pixelW = std::max(1, static_cast<int>(std::llround(w * effectiveScale)));
    const int dprMilli = static_cast<int>(std::llround(effectiveScale * 1000.0));

    TilePoolKey poolKey;
    poolKey.pixelW = pixelW;
    poolKey.rowHeightPx = m_rowHeightPx;
    poolKey.dprMilli = dprMilli;
    poolKey.gutterW = gutterW;
    poolKey.leftColumn = m_leftColumn;
    poolKey.wrapLines = m_wrapLines;
    poolKey.showGutter = m_showGutter;
    poolKey.filteredMode = m_filteredMode;
    poolKey.snapshotGeneration = ctx.snapshot ? ctx.snapshot->generation : 0;
    poolKey.searchRevision = ctx.searchRevision;
    poolKey.backendPtr = ctx.backend.get();
    poolKey.highlighterPtr = ctx.highlighter.get();
    poolKey.monoFontSizePx = m_monoFontSizePx;
    poolKey.fontFamily = m_fontFamily;
    poolKey.textAppearanceRevision = m_textAppearanceRevision;

    if (!m_tilePoolValid || !(poolKey == m_tilePoolKey)) {
        invalidateRowTilePool();
        m_tilePoolKey = poolKey;
        m_tilePoolValid = true;
    }

    m_frameSnapshot.valid = true;
    m_frameSnapshot.width = w;
    m_frameSnapshot.height = h;
    m_frameSnapshot.rowHeight = m_rowHeight;
    m_frameSnapshot.effectiveScale = effectiveScale;
    m_frameSnapshot.poolGeneration = m_tilePoolGeneration;
    m_frameSnapshot.evictedTileIds = std::move(m_pendingEvictedTileIds);
    m_pendingEvictedTileIds.clear();

    // Layer 0: Background, gutter fill, and hairline divider.
    m_frameSnapshot.bgRects.push_back(ColorRect{QRectF(0.0, 0.0, w, h), m_bgColor});
    if (gutterW > 0) {
        const double dividerW = 1.0 / effectiveScale;
        m_frameSnapshot.bgRects.push_back(
            ColorRect{QRectF(0.0, 0.0, static_cast<double>(gutterW), h), m_gutterBgColor});
        m_frameSnapshot.bgRects.push_back(ColorRect{
            QRectF(static_cast<double>(gutterW) - dividerW, 0.0, dividerW, h), m_outlineColor});
    }

    if (m_totalLines <= 0) {
        m_lastVisibleFileLines.clear();
        setWindowedFallback(false);
        return;
    }

    const int maxRows = visibleRowCapacity();
    const double textX = static_cast<double>(gutterW) + 8.0;
    const int textCols = visibleTextColumns();
    const TextPosition selStart =
        m_hasSelection ? std::min(m_selAnchor, m_selActive) : TextPosition{};
    const TextPosition selEnd =
        m_hasSelection ? std::max(m_selAnchor, m_selActive) : TextPosition{};
    const auto marks = m_tab ? m_tab->lineMarks() : nullptr;

    m_lastVisibleFileLines.clear();
    m_lastVisibleFileLines.reserve(static_cast<std::size_t>(maxRows));
    bool anyWindowed = false;

    auto emitVisualRow = [&](int visualRow, qint64 displayRow, qlogg::core::LineNumber fileLine,
                             const ViewportRowCache::RowEntry* row, std::size_t byteStart,
                             std::size_t byteEnd, bool isFirstSubRow, bool isRowSelected) {
        const double y = static_cast<double>(visualRow) * m_rowHeight;

        if (row != nullptr && row->baseBgRgba != 0U) {
            m_frameSnapshot.wholeLineBgRects.push_back(
                ColorRect{QRectF(static_cast<double>(gutterW), y,
                                 std::max(0.0, w - static_cast<double>(gutterW)), m_rowHeight),
                          QColor::fromRgba(row->baseBgRgba)});
        }

        if (displayRow == m_cursorLine) {
            QColor cursorFill = m_cursorLineBgColor;
            if (row != nullptr && row->baseBgRgba != 0U) {
                cursorFill.setAlpha(64);
            }
            m_frameSnapshot.overlayRects.push_back(
                ColorRect{QRectF(static_cast<double>(gutterW), y,
                                 std::max(0.0, w - static_cast<double>(gutterW)), m_rowHeight),
                          cursorFill});
            if (gutterW > 0 && isFirstSubRow) {
                updateCursorGutterTile(fileLine, visualRow, gutterW, effectiveScale);
            }
        }

        if (row != nullptr && isRowSelected && byteEnd > byteStart) {
            computeSelectionRectForRow(*row, byteStart, byteEnd, textX, y, m_cellWidth, m_rowHeight,
                                       fileLine, selStart, selEnd, m_frameSnapshot.overlayRects);
        }

        if (gutterW > 0 && isFirstSubRow && marks && marks->contains(fileLine)) {
            m_frameSnapshot.overlayRects.push_back(ColorRect{
                QRectF(2.0, y + 3.0, 4.0, std::max(1.0, m_rowHeight - 6.0)), m_bookmarkColor});
        }

        bool wasMiss = false;
        const RowTile& tile =
            acquireOrRasterRowTile(ctx, row, fileLine, byteStart, byteEnd, isFirstSubRow, pixelW,
                                   gutterW, effectiveScale, wasMiss);
        Q_UNUSED(wasMiss);
        if (tile.windowedFallback) {
            anyWindowed = true;
        }
        m_frameSnapshot.visibleSlots.push_back(
            VisibleSlot{visualRow, tile.tileId, tile.image, tile.logicalWidth});
    };

    if (!m_wrapLines) {
        for (int visualRow = 0; visualRow < maxRows; ++visualRow) {
            const qint64 displayRow = m_topLine + static_cast<qint64>(visualRow);
            if (displayRow < 0 || displayRow >= m_totalLines) {
                break;
            }
            const auto fileLine = resolveFileLine(ctx, displayRow);
            if (fileLine < 0) {
                break;
            }
            m_lastVisibleFileLines.push_back(fileLine);
            const bool isRowSelected =
                m_hasSelection && fileLine >= selStart.line && fileLine <= selEnd.line;
            const auto* row = fetchRow(ctx, fileLine, isRowSelected);
            const std::size_t byteEnd = row ? row->utf8Text.size() : 0U;
            emitVisualRow(visualRow, displayRow, fileLine, row, 0U, byteEnd, true, isRowSelected);
        }
    } else {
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
                m_lastVisibleFileLines.push_back(fileLine);
                emitVisualRow(visualRow, displayRow, fileLine, nullptr, 0U, 0U, true, false);
                ++visualRow;
                ++displayRow;
                subRowSkip = 0;
                continue;
            }
            const std::vector<std::size_t> breaks = computeWrapBreaks(row->utf8Text, textCols);
            for (std::size_t b = 0; b < breaks.size() && visualRow < maxRows; ++b) {
                if (subRowSkip > 0) {
                    --subRowSkip;
                    continue;
                }
                const std::size_t byteStart = breaks[b];
                const std::size_t byteEnd =
                    (b + 1 < breaks.size()) ? breaks[b + 1] : row->utf8Text.size();
                if (b == 0) {
                    m_lastVisibleFileLines.push_back(fileLine);
                }
                emitVisualRow(visualRow, displayRow, fileLine, row, byteStart, byteEnd, b == 0,
                              isRowSelected);
                ++visualRow;
            }
            ++displayRow;
            subRowSkip = 0;
        }
    }

    setWindowedFallback(anyWindowed);
}

void LogViewportItem::updatePolish() {
    ++m_polishCount;
    prepareFrame(width(), height(), effectiveScaleForItem());
    update();
}

QSGNode* LogViewportItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*data*/) {
    if (!m_frameSnapshot.valid || m_frameSnapshot.width <= 0.0 || m_frameSnapshot.height <= 0.0) {
        delete oldNode;
        return nullptr;
    }

    auto* root = static_cast<ViewportRootNode*>(oldNode);
    if (root == nullptr) {
        root = new ViewportRootNode();
    }

    // Keep retired QSGTextures alive until every reused QSGSimpleTextureNode has been updated
    // to point at its new texture (or detached), so no live node references a freed texture.
    std::unordered_map<std::uint64_t, std::unique_ptr<QSGTexture>> retiredTextures;
    std::unique_ptr<QSGTexture> retiredCursorTexture;
    bool anyNodeAdded = false;

    if (m_releaseTexturesRequested) {
        retiredTextures = std::move(root->texturesByTileId);
        root->texturesByTileId.clear();
        retiredCursorTexture = std::move(root->cursorGutterTexture);
        root->lastCursorGutterTileId = 0;
        m_releaseTexturesRequested = false;
    }

    if (root->lastPoolGeneration != m_frameSnapshot.poolGeneration) {
        if (retiredTextures.empty()) {
            retiredTextures = std::move(root->texturesByTileId);
        } else {
            for (auto& [id, tex] : root->texturesByTileId) {
                retiredTextures.emplace(id, std::move(tex));
            }
        }
        root->texturesByTileId.clear();
        root->lastPoolGeneration = m_frameSnapshot.poolGeneration;
    } else if (!m_frameSnapshot.evictedTileIds.empty()) {
        for (const std::uint64_t evictedId : m_frameSnapshot.evictedTileIds) {
            auto it = root->texturesByTileId.find(evictedId);
            if (it != root->texturesByTileId.end()) {
                retiredTextures.emplace(evictedId, std::move(it->second));
                root->texturesByTileId.erase(it);
            }
        }
        m_frameSnapshot.evictedTileIds.clear();
    }

    anyNodeAdded |= reconcileFlatColorLayer(root->bgLayer, m_frameSnapshot.bgRects);
    anyNodeAdded |=
        reconcileFlatColorLayer(root->wholeLineBgLayer, m_frameSnapshot.wholeLineBgRects);
    anyNodeAdded |= reconcileFlatColorLayer(root->overlayLayer, m_frameSnapshot.overlayRects);

    QQuickWindow* win = window();
    QSGNode* texNodeCursor = root->rowTextureLayer->firstChild();
    for (const auto& slot : m_frameSnapshot.visibleSlots) {
        auto texIt = root->texturesByTileId.find(slot.tileId);
        if (texIt == root->texturesByTileId.end() && win != nullptr && !slot.image.isNull()) {
            std::unique_ptr<QSGTexture> created(
                win->createTextureFromImage(slot.image, QQuickWindow::TextureHasAlphaChannel));
            if (created) {
                created->setFiltering(QSGTexture::Nearest);
                texIt = root->texturesByTileId.emplace(slot.tileId, std::move(created)).first;
            }
        }
        if (texIt == root->texturesByTileId.end() || !texIt->second) {
            continue;
        }

        const bool isNew = (texNodeCursor == nullptr);
        QSGSimpleTextureNode* texNode = nullptr;
        if (!isNew) {
            texNode = static_cast<QSGSimpleTextureNode*>(texNodeCursor);
            texNodeCursor = texNodeCursor->nextSibling();
        } else {
            texNode = new QSGSimpleTextureNode();
            texNode->setOwnsTexture(false);
            texNode->setFiltering(QSGTexture::Nearest);
        }
        if (texNode->texture() != texIt->second.get()) {
            texNode->setTexture(texIt->second.get());
        }
        const QRectF dst(0.0, static_cast<double>(slot.visualRow) * m_frameSnapshot.rowHeight,
                         slot.logicalWidth, m_frameSnapshot.rowHeight);
        if (texNode->rect() != dst) {
            texNode->setRect(dst);
        }
        if (isNew) {
            root->rowTextureLayer->appendChildNode(texNode);
            anyNodeAdded = true;
        }
    }
    while (texNodeCursor != nullptr) {
        QSGNode* next = texNodeCursor->nextSibling();
        root->rowTextureLayer->removeChildNode(texNodeCursor);
        delete texNodeCursor;
        texNodeCursor = next;
    }

    if (m_frameSnapshot.hasCursorGutterTile && win != nullptr &&
        !m_frameSnapshot.cursorGutterImage.isNull()) {
        if (root->lastCursorGutterTileId != m_frameSnapshot.cursorGutterTileId ||
            !root->cursorGutterTexture) {
            std::unique_ptr<QSGTexture> nextTex(win->createTextureFromImage(
                m_frameSnapshot.cursorGutterImage, QQuickWindow::TextureHasAlphaChannel));
            if (nextTex) {
                nextTex->setFiltering(QSGTexture::Nearest);
                if (root->cursorGutterNodeAttached) {
                    root->cursorGutterNode->setTexture(nextTex.get());
                }
            } else if (root->cursorGutterNodeAttached) {
                root->cursorGutterLayer->removeChildNode(root->cursorGutterNode);
                root->cursorGutterNodeAttached = false;
            }
            if (root->cursorGutterTexture) {
                retiredCursorTexture = std::move(root->cursorGutterTexture);
            }
            root->cursorGutterTexture = std::move(nextTex);
            root->lastCursorGutterTileId = m_frameSnapshot.cursorGutterTileId;
        }
        if (root->cursorGutterTexture) {
            if (root->cursorGutterNode->texture() != root->cursorGutterTexture.get()) {
                root->cursorGutterNode->setTexture(root->cursorGutterTexture.get());
            }
            if (root->cursorGutterNode->rect() != m_frameSnapshot.cursorGutterRect) {
                root->cursorGutterNode->setRect(m_frameSnapshot.cursorGutterRect);
            }
            if (!root->cursorGutterNodeAttached) {
                root->cursorGutterLayer->appendChildNode(root->cursorGutterNode);
                root->cursorGutterNodeAttached = true;
                anyNodeAdded = true;
            }
        }
    } else if (root->cursorGutterNodeAttached) {
        root->cursorGutterLayer->removeChildNode(root->cursorGutterNode);
        root->cursorGutterNodeAttached = false;
    }

    if (anyNodeAdded) {
        // Ensure QSGSoftwareRenderer propagates parent QQuickItem::scale()/DPR to newly added
        // child nodes.
        root->markDirty(QSGNode::DirtyMatrix);
    }

    return root;
}

void LogViewportItem::releaseResources() {
    m_releaseTexturesRequested = true;
    invalidateRowTilePool();
}

void LogViewportItem::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) {
        syncRowMetricsForScale(effectiveScaleForItem());
        polish();
    }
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

    const double devDpr = painter->device() ? painter->device()->devicePixelRatio() : 1.0;
    const double xformScale = std::hypot(painter->transform().m11(), painter->transform().m12());
    const double effectiveScale = std::max(1.0, devDpr * (xformScale > 0.01 ? xformScale : 1.0));

    prepareFrame(w, h, effectiveScale);

    for (const auto& entry : m_frameSnapshot.bgRects) {
        painter->fillRect(entry.rect, entry.color);
    }
    for (const auto& entry : m_frameSnapshot.wholeLineBgRects) {
        painter->fillRect(entry.rect, entry.color);
    }
    for (const auto& entry : m_frameSnapshot.overlayRects) {
        painter->fillRect(entry.rect, entry.color);
    }
    for (const auto& slot : m_frameSnapshot.visibleSlots) {
        painter->drawImage(QRectF(0.0, static_cast<double>(slot.visualRow) * m_rowHeight,
                                  slot.logicalWidth, m_rowHeight),
                           slot.image);
    }
    if (m_frameSnapshot.hasCursorGutterTile && !m_frameSnapshot.cursorGutterImage.isNull()) {
        painter->drawImage(m_frameSnapshot.cursorGutterRect, m_frameSnapshot.cursorGutterImage);
    }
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
    polish();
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
        polish();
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
    QQuickItem::keyPressEvent(event);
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
    QQuickItem::wheelEvent(event);
}

void LogViewportItem::mousePressEvent(QMouseEvent* event) {
    forceActiveFocus();
    if (event->button() != Qt::LeftButton) {
        QQuickItem::mousePressEvent(event);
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
        polish();
        event->accept();
        return;
    }

    m_selAnchor = pos;
    m_selActive = pos;
    m_hasSelection = false;
    m_draggingSelection = true;
    emit selectionChanged();
    polish();
    event->accept();
}

void LogViewportItem::mouseMoveEvent(QMouseEvent* event) {
    if (!m_draggingSelection || !(event->buttons() & Qt::LeftButton)) {
        QQuickItem::mouseMoveEvent(event);
        return;
    }
    const auto ctx = resolveContext();
    m_selActive = hitTestPosition(ctx, event->position());
    m_hasSelection = (m_selAnchor != m_selActive);
    emit selectionChanged();
    polish();
    event->accept();
}

void LogViewportItem::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_draggingSelection = false;
        event->accept();
        return;
    }
    QQuickItem::mouseReleaseEvent(event);
}

void LogViewportItem::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QQuickItem::mouseDoubleClickEvent(event);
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
    polish();
    event->accept();
}

void LogViewportItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        polish();
    }
}

} // namespace qlogg::app
