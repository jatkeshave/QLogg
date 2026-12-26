// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/DocumentSnapshot.h"
#include "qlogg/core/HighlighterEngine.h"
#include "qlogg/core/IByteSource.h"
#include "qlogg/core/ISearchBackend.h"
#include "qlogg/core/ITextDecoder.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/MatchSet.h"
#include "qlogg/core/Types.h"

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPointF>
#include <QQuickPaintedItem>
#include <QSize>
#include <QtQml/qqmlregistration.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace qlogg::app {

class LogTabController;

// Tier 2 decoded-row LRU cache owned by each LogViewportItem pane.
// Capped at <= 256 rows AND <= 8 MiB decoded bytes.
class ViewportRowCache {
public:
    static constexpr std::size_t kMaxRows = 256;
    static constexpr std::size_t kMaxBytes = 8ULL * 1024ULL * 1024ULL;

    struct RowEntry {
        qlogg::core::ContentGeneration generation = 0;
        qlogg::core::LineNumber fileLine = 0;
        std::string utf8Text;
        std::vector<qlogg::core::HighlightSpan> spans;
        std::vector<std::uint32_t> utf8ToRawOffsetMap; // Lazily populated
        std::size_t rawByteLength = 0;
        std::uint32_t baseFgRgba = 0; // Phase 3 WholeLine highlighter base colors (0 = unset)
        std::uint32_t baseBgRgba = 0;
        bool hasSpans = false;
        bool hasOffsetMap = false;
        bool windowedFallback = false;

        [[nodiscard]] std::size_t accountedBytes() const noexcept {
            return utf8Text.size() + spans.size() * sizeof(qlogg::core::HighlightSpan) +
                   utf8ToRawOffsetMap.size() * sizeof(std::uint32_t);
        }
    };

    const RowEntry* find(qlogg::core::LineNumber fileLine, qlogg::core::ContentGeneration gen);
    const RowEntry* insert(RowEntry entry);
    void clear();

    [[nodiscard]] std::size_t size() const noexcept {
        return m_entries.size();
    }
    [[nodiscard]] std::size_t totalBytes() const noexcept {
        return m_totalBytes;
    }

private:
    void evictIfNeeded();

    std::list<qlogg::core::LineNumber> m_lru;
    std::unordered_map<qlogg::core::LineNumber,
                       std::pair<RowEntry, std::list<qlogg::core::LineNumber>::iterator>>
        m_entries;
    std::size_t m_totalBytes = 0;
};

struct TextPosition {
    qlogg::core::LineNumber line = 0;
    std::int64_t utf8ByteCol = 0;

    bool operator==(const TextPosition&) const = default;
    auto operator<=>(const TextPosition&) const = default;
};

class LogViewportItem : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_MOC_INCLUDE("LogTabController.h")

    Q_PROPERTY(qlogg::app::LogTabController* tabController READ tabController WRITE setTabController
                   NOTIFY tabControllerChanged)
    Q_PROPERTY(qint64 topLine READ topLine WRITE setTopLine NOTIFY topLineChanged)
    Q_PROPERTY(int topSubRow READ topSubRow WRITE setTopSubRow NOTIFY topSubRowChanged)
    Q_PROPERTY(qint64 totalLines READ totalLines NOTIFY totalLinesChanged)
    Q_PROPERTY(qint64 cursorLine READ cursorLine WRITE setCursorLine NOTIFY cursorLineChanged)
    Q_PROPERTY(int leftColumn READ leftColumn WRITE setLeftColumn NOTIFY leftColumnChanged)
    Q_PROPERTY(double scrollRatio READ scrollRatio WRITE setScrollRatio NOTIFY scrollRatioChanged)
    Q_PROPERTY(bool wrapLines READ wrapLines WRITE setWrapLines NOTIFY wrapLinesChanged)
    Q_PROPERTY(bool showGutter READ showGutter WRITE setShowGutter NOTIFY showGutterChanged)
    Q_PROPERTY(bool filteredMode READ filteredMode WRITE setFilteredMode NOTIFY filteredModeChanged)
    Q_PROPERTY(
        bool isWindowedFallbackActive READ isWindowedFallbackActive NOTIFY windowedFallbackChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(
        int monoFontSizePx READ monoFontSizePx WRITE setMonoFontSizePx NOTIFY appearanceChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY appearanceChanged)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY
                   appearanceChanged)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY appearanceChanged)
    Q_PROPERTY(QColor secondaryTextColor READ secondaryTextColor WRITE setSecondaryTextColor NOTIFY
                   appearanceChanged)
    Q_PROPERTY(
        QColor gutterBgColor READ gutterBgColor WRITE setGutterBgColor NOTIFY appearanceChanged)
    Q_PROPERTY(QColor gutterTextColor READ gutterTextColor WRITE setGutterTextColor NOTIFY
                   appearanceChanged)
    Q_PROPERTY(QColor outlineColor READ outlineColor WRITE setOutlineColor NOTIFY appearanceChanged)
    Q_PROPERTY(QColor selectionBgColor READ selectionBgColor WRITE setSelectionBgColor NOTIFY
                   appearanceChanged)
    Q_PROPERTY(QColor cursorLineBgColor READ cursorLineBgColor WRITE setCursorLineBgColor NOTIFY
                   appearanceChanged)
    Q_PROPERTY(QColor matchHighlightBg READ matchHighlightBg WRITE setMatchHighlightBg NOTIFY
                   appearanceChanged)
    Q_PROPERTY(QColor matchHighlightFg READ matchHighlightFg WRITE setMatchHighlightFg NOTIFY
                   appearanceChanged)
    Q_PROPERTY(
        QColor bookmarkColor READ bookmarkColor WRITE setBookmarkColor NOTIFY appearanceChanged)

public:
    static constexpr qint64 kCopyConfirmBytes = 8LL * 1024LL * 1024LL;  // 8 MiB
    static constexpr qint64 kCopyCeilingBytes = 32LL * 1024LL * 1024LL; // 32 MiB
    static constexpr std::size_t kWindowContextBytes = 4096;            // +4 KiB context
    static constexpr int kTabStopColumns = 4;

    explicit LogViewportItem(QQuickItem* parent = nullptr);
    ~LogViewportItem() override;

    LogTabController* tabController() const noexcept {
        return m_tab;
    }
    void setTabController(LogTabController* tab);

    qint64 topLine() const noexcept {
        return m_topLine;
    }
    void setTopLine(qint64 line);

    int topSubRow() const noexcept {
        return m_topSubRow;
    }
    void setTopSubRow(int subRow);

    qint64 totalLines() const noexcept {
        return m_totalLines;
    }

    qint64 cursorLine() const noexcept {
        return m_cursorLine;
    }
    void setCursorLine(qint64 line);

    int leftColumn() const noexcept {
        return m_leftColumn;
    }
    void setLeftColumn(int col);

    double scrollRatio() const noexcept {
        return m_scrollRatio;
    }
    void setScrollRatio(double ratio);

    bool wrapLines() const noexcept {
        return m_wrapLines;
    }
    void setWrapLines(bool wrap);

    bool showGutter() const noexcept {
        return m_showGutter;
    }
    void setShowGutter(bool show);

    bool filteredMode() const noexcept {
        return m_filteredMode;
    }
    void setFilteredMode(bool filtered);

    bool isWindowedFallbackActive() const noexcept {
        return m_windowedFallbackActive;
    }
    bool hasSelection() const noexcept {
        return m_hasSelection;
    }

    int monoFontSizePx() const noexcept {
        return m_monoFontSizePx;
    }
    void setMonoFontSizePx(int px);

    QString fontFamily() const {
        return m_fontFamily;
    }
    void setFontFamily(const QString& family);

    QColor backgroundColor() const noexcept {
        return m_bgColor;
    }
    void setBackgroundColor(const QColor& c);
    QColor textColor() const noexcept {
        return m_textColor;
    }
    void setTextColor(const QColor& c);
    QColor secondaryTextColor() const noexcept {
        return m_secondaryTextColor;
    }
    void setSecondaryTextColor(const QColor& c);
    QColor gutterBgColor() const noexcept {
        return m_gutterBgColor;
    }
    void setGutterBgColor(const QColor& c);
    QColor gutterTextColor() const noexcept {
        return m_gutterTextColor;
    }
    void setGutterTextColor(const QColor& c);
    QColor outlineColor() const noexcept {
        return m_outlineColor;
    }
    void setOutlineColor(const QColor& c);
    QColor selectionBgColor() const noexcept {
        return m_selectionBgColor;
    }
    void setSelectionBgColor(const QColor& c);
    QColor cursorLineBgColor() const noexcept {
        return m_cursorLineBgColor;
    }
    void setCursorLineBgColor(const QColor& c);
    QColor matchHighlightBg() const noexcept {
        return m_matchHighlightBg;
    }
    void setMatchHighlightBg(const QColor& c);
    QColor matchHighlightFg() const noexcept {
        return m_matchHighlightFg;
    }
    void setMatchHighlightFg(const QColor& c);
    QColor bookmarkColor() const noexcept {
        return m_bookmarkColor;
    }
    void setBookmarkColor(const QColor& c);

    void paint(QPainter* painter) override;

    Q_INVOKABLE void jumpToLine(qint64 zeroBasedLine);
    Q_INVOKABLE void copySelection(bool confirmed = false);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE QString selectionOrCurrentLine();
    Q_INVOKABLE void refreshFromTab();

    // Test & benchmark helpers
    void setDirectSource(std::shared_ptr<qlogg::core::IByteSource> source,
                         std::shared_ptr<qlogg::core::LineIndexer> indexer,
                         std::shared_ptr<const qlogg::core::DocumentSnapshot> snapshot,
                         std::shared_ptr<const qlogg::core::MatchSet> matchSet = nullptr,
                         std::shared_ptr<const qlogg::core::ISearchBackend> backend = nullptr);
    void setDirectHighlighter(std::shared_ptr<const qlogg::core::HighlighterEngine> highlighter);
    void setVirtualTotalLinesForTesting(qint64 total);
    void setSelectionForTesting(TextPosition anchor, TextPosition active);
    void clearRowCache();
    ViewportRowCache& rowCache() noexcept {
        return m_rowCache;
    }
    const ViewportRowCache& rowCache() const noexcept {
        return m_rowCache;
    }
    [[nodiscard]] bool hasScrollBlitBuffer() const noexcept {
        return !m_scrollBlitCache.isNull();
    }
    qint64 estimateSelectionBytes() const;
    QString accessibleText() const;

    // Unicode East Asian Wide / Fullwidth display-cell width helper
    static int charDisplayWidth(char32_t cp) noexcept;
    static std::int64_t advanceColumn(std::int64_t col, char32_t cp) noexcept;
    static std::vector<std::size_t> computeWrapBreaks(const std::string& utf8,
                                                      int maxColumns) noexcept;

    // Ensures Qt's accessibility factory for LogViewportItem is registered.
    static void registerAccessibilityFactory();

signals:
    void tabControllerChanged();
    void topLineChanged();
    void topSubRowChanged();
    void totalLinesChanged();
    void cursorLineChanged();
    void leftColumnChanged();
    void scrollRatioChanged();
    void wrapLinesChanged();
    void showGutterChanged();
    void filteredModeChanged();
    void windowedFallbackChanged();
    void selectionChanged();
    void appearanceChanged();
    void largeCopyConfirmationRequested(qint64 bytes);
    void copyLimitExceeded(qint64 bytes);
    void userScrolledUp();
    void lineActivated(qint64 zeroBasedLine);
    void bookmarkToggleRequested(qint64 zeroBasedLine);

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;

private:
    struct ActiveContext {
        std::shared_ptr<qlogg::core::IByteSource> source;
        std::shared_ptr<qlogg::core::LineIndexer> indexer;
        std::shared_ptr<const qlogg::core::DocumentSnapshot> snapshot;
        std::shared_ptr<const qlogg::core::MatchSet> matchSet;
        std::shared_ptr<const qlogg::core::ISearchBackend> backend;
        std::shared_ptr<const qlogg::core::ITextDecoder> decoder;
        std::shared_ptr<const qlogg::core::HighlighterEngine> highlighter;
        bool inverted = false;
    };

    struct ScrollBlitKey {
        QSize pixelSize;
        int dprMilli = 1000;
        qint64 totalLines = 0;
        int leftColumn = 0;
        bool wrapLines = false;
        bool showGutter = true;
        bool filteredMode = false;
        qlogg::core::ContentGeneration snapshotGeneration = 0;
        qlogg::core::SnapshotEpoch snapshotEpoch = 0;
        const qlogg::core::MatchSet* matchSetPtr = nullptr;
        bool inverted = false;
        const qlogg::core::ISearchBackend* backendPtr = nullptr;
        const qlogg::core::HighlighterEngine* highlighterPtr = nullptr;
        qint64 cursorLine = 0;
        bool hasSelection = false;
        TextPosition selAnchor{};
        TextPosition selActive{};
        int monoFontSizePx = 13;
        QString fontFamily;
        std::uint64_t appearanceRevision = 0;

        bool operator==(const ScrollBlitKey&) const = default;
    };

    ActiveContext resolveContext() const;
    void recomputeMetrics();
    void invalidateScrollBlitCache(bool releaseBuffer);
    void paintUnwrappedRowRange(QPainter* painter, const ActiveContext& ctx, double w, double h,
                                int gutterW, int startVisualRow, int endVisualRow);
    bool paintWrappedFull(QPainter* painter, const ActiveContext& ctx, double w, double h,
                          int gutterW);
    int gutterWidthPx() const noexcept;
    int visibleTextColumns() const noexcept;
    int visibleRowCapacity() const noexcept;
    void updateTotalLines(qint64 newTotal);
    void updateScrollRatioFromTopLine();
    void setWindowedFallback(bool active);
    std::string readRawLineSlice(const ActiveContext& ctx, qlogg::core::LineNumber fileLine,
                                 std::size_t& fullRawBytesOut, bool& truncatedToWindowOut,
                                 std::size_t windowStartByte = 0,
                                 std::size_t windowMaxBytes = 0) const;
    const ViewportRowCache::RowEntry*
    fetchRow(const ActiveContext& ctx, qlogg::core::LineNumber fileLine, bool needOffsetMap);
    qlogg::core::LineNumber resolveFileLine(const ActiveContext& ctx,
                                            qlogg::core::LineNumber displayRow) const;
    TextPosition hitTestPosition(const ActiveContext& ctx, const QPointF& pos);
    void paintRowText(QPainter* painter, const ViewportRowCache::RowEntry& row,
                      std::size_t byteStart, std::size_t byteEnd, double textX, double baselineY,
                      double cellW, double rowH, bool isSelectedRow,
                      qlogg::core::LineNumber fileLine, const TextPosition& selStart,
                      const TextPosition& selEnd);
    QString buildSelectionString(const ActiveContext& ctx, qint64 maxBytes,
                                 bool& exceededOut) const;
    void moveCursorBy(qint64 deltaLines, bool extendSelection);

    LogTabController* m_tab = nullptr;
    std::shared_ptr<qlogg::core::IByteSource> m_directSource;
    std::shared_ptr<qlogg::core::LineIndexer> m_directIndexer;
    std::shared_ptr<const qlogg::core::DocumentSnapshot> m_directSnapshot;
    std::shared_ptr<const qlogg::core::MatchSet> m_directMatchSet;
    std::shared_ptr<const qlogg::core::ISearchBackend> m_directBackend;
    std::shared_ptr<const qlogg::core::HighlighterEngine> m_directHighlighter;
    qint64 m_virtualTotalLinesOverride = -1;

    ViewportRowCache m_rowCache;
    qlogg::core::ContentGeneration m_lastGeneration = 0;

    QImage m_scrollBlitCache;
    ScrollBlitKey m_blitKey{};
    qint64 m_blitTopLine = -1;
    int m_blitTopSubRow = -1;
    bool m_blitValid = false;
    bool m_blitAnyWindowed = false;
    std::vector<bool> m_blitRowWindowed;
    std::uint64_t m_appearanceRevision = 0;

    qint64 m_topLine = 0;
    int m_topSubRow = 0;
    qint64 m_totalLines = 0;
    qint64 m_cursorLine = 0;
    int m_leftColumn = 0;
    double m_scrollRatio = 0.0;
    bool m_wrapLines = false;
    bool m_showGutter = true;
    bool m_filteredMode = false;
    bool m_windowedFallbackActive = false;

    bool m_hasSelection = false;
    bool m_draggingSelection = false;
    TextPosition m_selAnchor{};
    TextPosition m_selActive{};
    qint64 m_lastClickMs = 0;
    int m_clickCount = 0;

    QFont m_monoFont;
    double m_cellWidth = 8.0;
    double m_rowHeight = 20.0;
    double m_ascent = 15.0;

    QString m_fontFamily = QStringLiteral("JetBrains Mono");
    int m_monoFontSizePx = 13;

    QColor m_bgColor = QColor(QStringLiteral("#031427"));
    QColor m_textColor = QColor(QStringLiteral("#E5E7EB"));
    QColor m_secondaryTextColor = QColor(QStringLiteral("#9CA3AF"));
    QColor m_gutterBgColor = QColor(QStringLiteral("#081C33"));
    QColor m_gutterTextColor = QColor(QStringLiteral("#9CA3AF"));
    QColor m_outlineColor = QColor(QStringLiteral("#243B55"));
    QColor m_selectionBgColor = QColor(QStringLiteral("#1C3554"));
    QColor m_cursorLineBgColor = QColor(QStringLiteral("#081C33"));
    QColor m_matchHighlightBg = QColor(QStringLiteral("#854D0E"));
    QColor m_matchHighlightFg = QColor(QStringLiteral("#FEF9C3"));
    QColor m_bookmarkColor = QColor(QStringLiteral("#FFB4AB"));
};

} // namespace qlogg::app
