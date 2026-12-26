// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "LogTabController.h"
#include "LogViewportItem.h"
#include "MatchOverviewBarItem.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/HighlighterEngine.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/PreadByteSource.h"

#include <QAccessible>
#include <QAccessibleInterface>
#include <QAccessibleTextInterface>
#include <QClipboard>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPoint>
#include <QPointF>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>

#include <functional>
#include <stop_token>
#include <string>
#include <vector>

using qlogg::app::LogTabController;
using qlogg::app::LogViewportItem;
using qlogg::app::MatchOverviewBarItem;
using qlogg::app::TextPosition;
using qlogg::app::ViewportRowCache;

namespace {

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 4000) {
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

} // namespace

class LogViewport64BitTest : public QObject {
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
    void supports64BitTopLine99Million() {
        LogViewportItem viewport;
        viewport.setWidth(800);
        viewport.setHeight(600);
        viewport.setVirtualTotalLinesForTesting(120000000LL);
        QCOMPARE(viewport.totalLines(), 120000000LL);

        constexpr qint64 kTarget = 99999999LL;
        viewport.setTopLine(kTarget);
        QCOMPARE(viewport.topLine(), kTarget);
        QVERIFY(viewport.scrollRatio() > 0.8 && viewport.scrollRatio() < 0.85);

        QImage img(800, 600, QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&img);
        viewport.paint(&painter);
        painter.end();

        // Scroll ratio round-trip stays accurate at ~100M lines.
        viewport.setScrollRatio(0.5);
        QVERIFY(viewport.topLine() > 59000000LL && viewport.topLine() < 61000000LL);
    }

    void eastAsianWideAndTabStopMetrics() {
        QCOMPARE(LogViewportItem::charDisplayWidth(U'A'), 1);
        QCOMPARE(LogViewportItem::charDisplayWidth(U'中'), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(U'Ａ'), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x0301U), 0); // combining acute

        QCOMPARE(LogViewportItem::advanceColumn(0, U'\t'), 4);
        QCOMPARE(LogViewportItem::advanceColumn(1, U'\t'), 4);
        QCOMPARE(LogViewportItem::advanceColumn(4, U'\t'), 8);
        QCOMPARE(LogViewportItem::advanceColumn(2, U'漢'), 4);
    }

    void softWrapCutoffAt16KiBAndTopSubRow() {
        // Line <= 16 KiB wraps into multiple visual sub-rows.
        const std::string shortLine(200, 'x');
        const auto wrapped = LogViewportItem::computeWrapBreaks(shortLine, 40);
        QVERIFY(wrapped.size() >= 5);

        // Line > 16 KiB stays unwrapped (horizontal scrolling).
        const std::string longLine(qlogg::core::kSoftWrapMaxLineBytes + 128, 'y');
        const auto unwrapped = LogViewportItem::computeWrapBreaks(longLine, 40);
        QCOMPARE(unwrapped.size(), std::size_t{1});

        LogViewportItem viewport;
        viewport.setWrapLines(true);
        viewport.setTopSubRow(3);
        QCOMPARE(viewport.topSubRow(), 3);
        viewport.setTopLine(0);
        QCOMPARE(viewport.topSubRow(), 3); // topLine unchanged
    }

    void stage2FullLineVsWindowedFallback() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("huge_line.log"));
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const QByteArray normalLine = "INFO short line\n";
        const QByteArray hugeLine(
            static_cast<qsizetype>(qlogg::core::kStage2FullLineMaxBytes) + 8192, 'Z');
        f.write(normalLine);
        f.write(hugeLine);
        f.write("\n");
        f.close();

        qlogg::core::ChunkCacheCoordinator cache;
        auto opened = qlogg::core::PreadByteSource::open(filePath.toStdString(), 1, cache);
        QVERIFY(qlogg::core::isOk(opened));
        std::shared_ptr<qlogg::core::IByteSource> source =
            std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(opened));

        auto indexer = std::make_shared<qlogg::core::LineIndexer>();
        indexer->setSource(source.get());
        std::stop_source ss;
        auto idxRes =
            indexer->start(*source, qlogg::core::EncodingId::Utf8,
                           qlogg::core::FramingClass::AsciiSuperset, 1, {}, ss.get_token());
        QVERIFY(qlogg::core::isOk(idxRes));
        indexer->markSourceComplete();
        const auto snap = indexer->snapshot();

        LogViewportItem viewport;
        viewport.setWidth(800);
        viewport.setHeight(200);
        viewport.setDirectSource(source, indexer, snap);

        QImage img(800, 200, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&img);
            viewport.paint(&p);
        }
        // Line 1 (> 256 KiB) is visible and triggers windowed fallback indicator.
        QVERIFY(viewport.isWindowedFallbackActive());

        // Exercise wrapped mode on the same >256 KiB line as well.
        viewport.setWrapLines(true);
        {
            QPainter p(&img);
            viewport.paint(&p);
        }
        QVERIFY(viewport.isWindowedFallbackActive());
        viewport.setWrapLines(false);

        // Single-row viewport on line 0 (<= 256 KiB) stays full-line mode.
        viewport.setHeight(18);
        viewport.clearRowCache();
        {
            QPainter p(&img);
            viewport.paint(&p);
        }
        QVERIFY(!viewport.isWindowedFallbackActive());
    }

    void rowCacheCapsAt256RowsAnd8MiB() {
        ViewportRowCache cache;

        // 1) Byte cap: insert 20 entries of 1 MiB each -> total must stay <= 8 MiB.
        for (int i = 0; i < 20; ++i) {
            ViewportRowCache::RowEntry e;
            e.generation = 1;
            e.fileLine = i;
            e.utf8Text.assign(1024 * 1024, 'a');
            cache.insert(std::move(e));
        }
        QVERIFY(cache.totalBytes() <= ViewportRowCache::kMaxBytes);
        QVERIFY(cache.size() <= 8);

        // 2) Row cap: insert 400 small rows -> count must stay <= 256.
        cache.clear();
        for (int i = 0; i < 400; ++i) {
            ViewportRowCache::RowEntry e;
            e.generation = 1;
            e.fileLine = i;
            e.utf8Text = "line";
            cache.insert(std::move(e));
        }
        QVERIFY(cache.size() <= ViewportRowCache::kMaxRows);
        QVERIFY(cache.totalBytes() <= ViewportRowCache::kMaxBytes);
    }

    void clipboardCopyThresholds() {
        LogViewportItem viewport;
        QSignalSpy confirmSpy(&viewport, &LogViewportItem::largeCopyConfirmationRequested);
        QSignalSpy limitSpy(&viewport, &LogViewportItem::copyLimitExceeded);

        // 9 MiB selection triggers confirmation prompt without copying.
        viewport.setSelectionForTesting(TextPosition{0, 0}, TextPosition{0, 9LL * 1024LL * 1024LL});
        viewport.copySelection(false);
        QCOMPARE(confirmSpy.count(), 1);
        QCOMPARE(limitSpy.count(), 0);

        // 33 MiB selection exceeds 32 MiB ceiling even with confirmed == true.
        viewport.setSelectionForTesting(TextPosition{0, 0},
                                        TextPosition{0, 33LL * 1024LL * 1024LL});
        viewport.copySelection(true);
        QCOMPARE(limitSpy.count(), 1);
    }

    void scrollBlitCacheParityAndRelease() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("scroll_blit.log"));
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        for (int i = 0; i < 200; ++i) {
            f.write(QStringLiteral("2026-12-20 INFO line=%1 payload=alpha_beta_gamma\n")
                        .arg(i, 4, 10, QLatin1Char('0'))
                        .toUtf8());
        }
        f.close();

        qlogg::core::ChunkCacheCoordinator cache;
        auto opened = qlogg::core::PreadByteSource::open(filePath.toStdString(), 1, cache);
        QVERIFY(qlogg::core::isOk(opened));
        std::shared_ptr<qlogg::core::IByteSource> source =
            std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(opened));

        auto indexer = std::make_shared<qlogg::core::LineIndexer>();
        indexer->setSource(source.get());
        std::stop_source ss;
        auto idxRes =
            indexer->start(*source, qlogg::core::EncodingId::Utf8,
                           qlogg::core::FramingClass::AsciiSuperset, 1, {}, ss.get_token());
        QVERIFY(qlogg::core::isOk(idxRes));
        indexer->markSourceComplete();
        const auto snap = indexer->snapshot();

        LogViewportItem viewport;
        viewport.setWidth(640);
        viewport.setHeight(300);
        viewport.setDirectSource(source, indexer, snap);

        QImage imgIncremental(640, 300, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&imgIncremental);
            viewport.paint(&p);
        }
        QVERIFY(viewport.hasScrollBlitBuffer());

        // Incremental scroll down by 5 lines, then up by 2 lines -> lands on line 3.
        viewport.setTopLine(5);
        {
            QPainter p(&imgIncremental);
            viewport.paint(&p);
        }
        viewport.setTopLine(3);
        {
            QPainter p(&imgIncremental);
            viewport.paint(&p);
        }

        // Compare against a clean full repaint at line 3.
        viewport.clearRowCache();
        QVERIFY(!viewport.hasScrollBlitBuffer());
        QImage imgFull(640, 300, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&imgFull);
            viewport.paint(&p);
        }
        QCOMPARE(imgIncremental, imgFull);
    }

    void accessibleInterfaceIsReadOnlyEditableText() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("a11y.log"));
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("Hello accessibility world\nSecond line\n");
        f.close();

        qlogg::core::ChunkCacheCoordinator cache;
        auto opened = qlogg::core::PreadByteSource::open(filePath.toStdString(), 1, cache);
        QVERIFY(qlogg::core::isOk(opened));
        std::shared_ptr<qlogg::core::IByteSource> source =
            std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(opened));
        auto indexer = std::make_shared<qlogg::core::LineIndexer>();
        indexer->setSource(source.get());
        QVERIFY(
            qlogg::core::isOk(indexer->start(*source, qlogg::core::EncodingId::Utf8,
                                             qlogg::core::FramingClass::AsciiSuperset, 1, {}, {})));
        indexer->markSourceComplete();
        const auto snap = indexer->snapshot();

        LogViewportItem::registerAccessibilityFactory();
        QQuickItem parentItem;
        LogViewportItem viewport(&parentItem);
        viewport.setWidth(500);
        viewport.setHeight(200);
        viewport.setDirectSource(source, indexer, snap);

        QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(&viewport);
        QVERIFY(iface != nullptr);
        QVERIFY(iface->isValid());
        QCOMPARE(iface->object(), static_cast<QObject*>(&viewport));
        QVERIFY(iface->window() == nullptr);
        static_cast<void>(iface->parent());
        QCOMPARE(iface->childCount(), 0);
        QCOMPARE(iface->indexOfChild(nullptr), -1);
        QVERIFY(iface->child(0) == nullptr);
        QVERIFY(iface->childAt(0, 0) == nullptr);
        QCOMPARE(iface->text(QAccessible::Name), QStringLiteral("Log viewport"));
        QCOMPARE(iface->text(QAccessible::Value), QStringLiteral("Hello accessibility world"));
        QCOMPARE(iface->text(QAccessible::Description), QString());
        iface->setText(QAccessible::Value, QStringLiteral("ignored"));
        QCOMPARE(iface->rect().size(), QSize(500, 200));
        QCOMPARE(iface->role(), QAccessible::EditableText);
        const QAccessible::State state = iface->state();
        QVERIFY(state.readOnly);
        QVERIFY(state.focusable);
        QVERIFY(state.multiLine);
        QVERIFY(iface->interface_cast(QAccessible::ValueInterface) == nullptr);

        viewport.setFilteredMode(true);
        QCOMPARE(iface->text(QAccessible::Name), QStringLiteral("Search results log viewport"));
        viewport.setFilteredMode(false);

        auto* textIface = static_cast<QAccessibleTextInterface*>(
            iface->interface_cast(QAccessible::TextInterface));
        QVERIFY(textIface != nullptr);
        int selStart = -1;
        int selEnd = -1;
        textIface->selection(0, &selStart, &selEnd);
        QCOMPARE(selStart, 0);
        QCOMPARE(selEnd, 0);
        QCOMPARE(textIface->selectionCount(), 0);
        textIface->addSelection(0, 2);
        textIface->removeSelection(0);
        textIface->setSelection(0, 0, 2);
        QCOMPARE(textIface->cursorPosition(), 0);
        textIface->setCursorPosition(3);
        QCOMPARE(textIface->text(0, 5), QStringLiteral("Hello"));
        QCOMPARE(textIface->characterCount(), 25);
        QCOMPARE(textIface->characterRect(0).size(), QSize(500, 200));
        QCOMPARE(textIface->offsetAtPoint(QPoint(5, 5)), 0);
        textIface->scrollToSubstring(0, 5);
        int attrStart = -1;
        int attrEnd = -1;
        QCOMPARE(textIface->attributes(0, &attrStart, &attrEnd), QString());
        QCOMPARE(attrStart, 0);
        QCOMPARE(attrEnd, 0);
    }

    void viewportPropertiesRowCacheAndDisplayMetrics() {
        // TextPosition comparison operators
        const TextPosition posA{1, 4};
        const TextPosition posB{1, 8};
        const TextPosition posC{2, 0};
        QVERIFY((posA == TextPosition{1, 4}));
        QVERIFY(posA < posB);
        QVERIFY(posB < posC);

        // charDisplayWidth across control chars, combining marks, wide/fullwidth, and ASCII
        QCOMPARE(LogViewportItem::charDisplayWidth(0x01U), 0);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x85U), 0);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x0301U), 0);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x1AB0U), 0);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x1DC0U), 0);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x20D0U), 0);
        QCOMPARE(LogViewportItem::charDisplayWidth(0xFE20U), 0);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x1100U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x2329U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0xAC00U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0xF900U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0xFE10U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0xFE30U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0xFF01U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0xFFE0U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x1F600U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x1F910U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x20000U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(0x30000U), 2);
        QCOMPARE(LogViewportItem::charDisplayWidth(U'z'), 1);

        // computeWrapBreaks edge cases: maxColumns <= 0, empty, UTF-8 multi-byte + tabs + invalid
        QCOMPARE(LogViewportItem::computeWrapBreaks("abc", 0).size(), std::size_t{1});
        QCOMPARE(LogViewportItem::computeWrapBreaks("", 40).size(), std::size_t{1});
        const std::string mixedUtf8 = "A\t\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80\xFF"
                                      "0123456789abcdefghijklmnopqrstuvwxyz";
        QVERIFY(LogViewportItem::computeWrapBreaks(mixedUtf8, 8).size() >= 4);

        // ViewportRowCache: stale generation eviction, overwrite key, >8MiB transient reject
        ViewportRowCache rowCache;
        {
            ViewportRowCache::RowEntry e1;
            e1.generation = 1;
            e1.fileLine = 7;
            e1.utf8Text = "first";
            QVERIFY(rowCache.insert(std::move(e1)) != nullptr);
            QVERIFY(rowCache.find(7, 1) != nullptr);
            // Generation mismatch evicts stale entry
            QVERIFY(rowCache.find(7, 2) == nullptr);
            QCOMPARE(rowCache.size(), std::size_t{0});
            QCOMPARE(rowCache.totalBytes(), std::size_t{0});

            ViewportRowCache::RowEntry e2;
            e2.generation = 2;
            e2.fileLine = 7;
            e2.utf8Text = "second";
            QVERIFY(rowCache.insert(std::move(e2)) != nullptr);

            ViewportRowCache::RowEntry e2Replace;
            e2Replace.generation = 2;
            e2Replace.fileLine = 7;
            e2Replace.utf8Text = "replaced_longer";
            const auto* replaced = rowCache.insert(std::move(e2Replace));
            QVERIFY(replaced != nullptr);
            QCOMPARE(replaced->utf8Text, std::string("replaced_longer"));
            QCOMPARE(rowCache.size(), std::size_t{1});

            ViewportRowCache::RowEntry giant;
            giant.generation = 2;
            giant.fileLine = 99;
            giant.utf8Text.assign(ViewportRowCache::kMaxBytes + 64U, 'G');
            QVERIFY(rowCache.insert(std::move(giant)) == nullptr);
        }

        // Exercise all LogViewportItem Q_PROPERTY getters, setters, clamps, and no-op early returns
        LogViewportItem viewport;
        viewport.setWidth(640);
        viewport.setHeight(320);
        viewport.setVirtualTotalLinesForTesting(100);
        QVERIFY(viewport.tabController() == nullptr);
        viewport.setTabController(nullptr); // no-op

        QSignalSpy appearanceSpy(&viewport, &LogViewportItem::appearanceChanged);
        viewport.setMonoFontSizePx(4);
        QCOMPARE(viewport.monoFontSizePx(), 9);
        viewport.setMonoFontSizePx(9); // no-op
        viewport.setMonoFontSizePx(50);
        QCOMPARE(viewport.monoFontSizePx(), 28);
        viewport.setMonoFontSizePx(14);
        QCOMPARE(viewport.monoFontSizePx(), 14);

        viewport.setFontFamily(QStringLiteral("Monospace"));
        QCOMPARE(viewport.fontFamily(), QStringLiteral("Monospace"));
        viewport.setFontFamily(QStringLiteral("Monospace")); // no-op

        const QColor c1(QStringLiteral("#112233"));
        const QColor c2(QStringLiteral("#223344"));
        const QColor c3(QStringLiteral("#334455"));
        const QColor c4(QStringLiteral("#445566"));
        const QColor c5(QStringLiteral("#556677"));
        const QColor c6(QStringLiteral("#667788"));
        const QColor c7(QStringLiteral("#778899"));
        const QColor c8(QStringLiteral("#8899AA"));
        const QColor c9(QStringLiteral("#99AABB"));
        const QColor c10(QStringLiteral("#AABBCC"));
        const QColor c11(QStringLiteral("#BBCCDD"));

        viewport.setBackgroundColor(c1);
        viewport.setBackgroundColor(c1);
        QCOMPARE(viewport.backgroundColor(), c1);
        viewport.setTextColor(c2);
        viewport.setTextColor(c2);
        QCOMPARE(viewport.textColor(), c2);
        viewport.setSecondaryTextColor(c3);
        viewport.setSecondaryTextColor(c3);
        QCOMPARE(viewport.secondaryTextColor(), c3);
        viewport.setGutterBgColor(c4);
        viewport.setGutterBgColor(c4);
        QCOMPARE(viewport.gutterBgColor(), c4);
        viewport.setGutterTextColor(c5);
        viewport.setGutterTextColor(c5);
        QCOMPARE(viewport.gutterTextColor(), c5);
        viewport.setOutlineColor(c6);
        viewport.setOutlineColor(c6);
        QCOMPARE(viewport.outlineColor(), c6);
        viewport.setSelectionBgColor(c7);
        viewport.setSelectionBgColor(c7);
        QCOMPARE(viewport.selectionBgColor(), c7);
        viewport.setCursorLineBgColor(c8);
        viewport.setCursorLineBgColor(c8);
        QCOMPARE(viewport.cursorLineBgColor(), c8);
        viewport.setMatchHighlightBg(c9);
        viewport.setMatchHighlightBg(c9);
        QCOMPARE(viewport.matchHighlightBg(), c9);
        viewport.setMatchHighlightFg(c10);
        viewport.setMatchHighlightFg(c10);
        QCOMPARE(viewport.matchHighlightFg(), c10);
        viewport.setBookmarkColor(c11);
        viewport.setBookmarkColor(c11);
        QCOMPARE(viewport.bookmarkColor(), c11);
        QCOMPARE(appearanceSpy.count(), 15);

        viewport.setCursorLine(12);
        QCOMPARE(viewport.cursorLine(), 12LL);
        viewport.setCursorLine(12); // no-op
        viewport.setCursorLine(-5);
        QCOMPARE(viewport.cursorLine(), 0LL);

        viewport.setLeftColumn(10);
        QCOMPARE(viewport.leftColumn(), 10);
        viewport.setLeftColumn(10); // no-op
        viewport.setLeftColumn(-3);
        QCOMPARE(viewport.leftColumn(), 0);

        viewport.setTopSubRow(2);
        QCOMPARE(viewport.topSubRow(), 2);
        viewport.setTopSubRow(2); // no-op
        viewport.setTopSubRow(-1);
        QCOMPARE(viewport.topSubRow(), 0);

        viewport.setShowGutter(false);
        QVERIFY(!viewport.showGutter());
        viewport.setShowGutter(false); // no-op
        viewport.setShowGutter(true);
        QVERIFY(viewport.showGutter());

        viewport.setWrapLines(true);
        QVERIFY(viewport.wrapLines());
        viewport.setWrapLines(true); // no-op

        viewport.setScrollRatio(0.5);
        viewport.setScrollRatio(viewport.scrollRatio()); // no-op
        viewport.setScrollRatio(-1.0);
        QVERIFY(qFuzzyCompare(viewport.scrollRatio(), 0.0));
        viewport.setScrollRatio(2.0);
        QVERIFY(qFuzzyCompare(viewport.scrollRatio(), 1.0));

        viewport.jumpToLine(25);
        QCOMPARE(viewport.cursorLine(), 25LL);
        QCOMPARE(viewport.topLine(), 25LL);

        // Paint wrapped virtual lines (row == nullptr path in paintWrappedFull)
        QImage img(640, 320, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&img);
            viewport.paint(&p);
        }
        // Const rowCache accessor
        const LogViewportItem& constViewport = viewport;
        QCOMPARE(constViewport.rowCache().size(), std::size_t{0});

        // Empty selection & multi-line selection estimate without source
        QVERIFY(!viewport.hasSelection());
        QCOMPARE(viewport.estimateSelectionBytes(), 0LL);
        viewport.copySelection(false); // no-op when !hasSelection
        viewport.clearSelection();     // no-op when !hasSelection
        viewport.setSelectionForTesting(TextPosition{2, 0}, TextPosition{5, 10});
        QVERIFY(viewport.hasSelection());
        QCOMPARE(viewport.estimateSelectionBytes(), 3LL * 64LL + 10LL);
        viewport.clearSelection();
        QVERIFY(!viewport.hasSelection());

        // Empty document paint (with gutter and without gutter) + nullptr / zero-size guards
        viewport.paint(nullptr);
        LogViewportItem zeroViewport;
        {
            QPainter p(&img);
            zeroViewport.paint(&p);
        }
        zeroViewport.setWidth(200);
        zeroViewport.setHeight(100);
        zeroViewport.jumpToLine(5); // totalLines == 0 no-op
        {
            QPainter p(&img);
            zeroViewport.paint(&p); // empty doc with gutter
        }
        zeroViewport.setShowGutter(false);
        {
            QPainter p(&img);
            zeroViewport.paint(&p); // empty doc without gutter
        }
    }

    void viewportPaintModesTabIntegrationAndInputEvents() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString logPath = dir.filePath(QStringLiteral("rich_viewport.log"));
        {
            QFile f(logPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("2026_12_20_ERROR_first_word_second_word\t\xC3\xA9 \xE4\xB8\xAD "
                    "\xF0\x9F\x98\x80\r\n");
            f.write("\r\n"); // empty line for double-click empty-line path
            const std::string wrapPayload =
                "2026-12-20 WARN\tlong_wrapping_line " + std::string(180, 'w') + " ERROR_end\n";
            f.write(wrapPayload.data(), static_cast<qsizetype>(wrapPayload.size()));
            f.write("2026-12-20 INFO invalid_utf8=\xFF trailing_token\n");
            for (int lineIdx = 4; lineIdx < 60; ++lineIdx) {
                const QString tag =
                    (lineIdx % 5 == 0) ? QStringLiteral("ERROR") : QStringLiteral("INFO");
                f.write(QStringLiteral("2026-12-20 %1\trow_%2 payload=alpha_beta_gamma_delta\n")
                            .arg(tag)
                            .arg(lineIdx)
                            .toUtf8());
            }
            f.close();
        }

        qlogg::core::ChunkCacheCoordinator cache;
        LogTabController tab(1, cache, 2);
        tab.openFile(logPath);
        QVERIFY(waitUntil([&tab]() { return !tab.isIndexing() && tab.totalLines() == 60; }));

        tab.toggleBookmark(0);
        tab.toggleBookmark(2);
        tab.toggleBookmark(10);

        qlogg::core::HighlighterRuleSet hlSet;
        hlSet.id = "vp-test";
        hlSet.name = "VP Test";
        hlSet.rules = {
            qlogg::core::HighlighterRule{
                .id = "r-err",
                .enabled = true,
                .pattern = "ERROR",
                .isRegex = false,
                .caseSensitive = true,
                .scope = qlogg::core::HighlighterScope::WholeLine,
                .fgColorHex = "#FCA5A5",
                .bgColorHex = "#3B0D11",
            },
            qlogg::core::HighlighterRule{
                .id = "r-warn",
                .enabled = true,
                .pattern = "WARN",
                .isRegex = false,
                .caseSensitive = true,
                .scope = qlogg::core::HighlighterScope::MatchSpan,
                .fgColorHex = "#FDE047",
                .bgColorHex = "#422006",
            },
        };
        auto hlRes = qlogg::core::HighlighterEngine::compileShared(hlSet);
        QVERIFY(qlogg::core::isOk(hlRes));
        auto hlEngine = std::get<std::shared_ptr<const qlogg::core::HighlighterEngine>>(hlRes);
        tab.setHighlighterEngine(hlEngine);

        tab.search()->setPattern(QStringLiteral("ERROR"));
        tab.search()->setIsRegex(false);
        tab.search()->setCaseSensitive(true);
        tab.search()->runSearch();
        QVERIFY(waitUntil(
            [&tab]() { return !tab.search()->isSearching() && tab.latestMatchSet() != nullptr; }));
        QVERIFY(tab.search()->matchCount() > 5);

        LogViewportItem viewport;
        viewport.setWidth(560);
        viewport.setHeight(240);
        viewport.setTabController(&tab);
        QCOMPARE(viewport.tabController(), &tab);
        QCOMPARE(viewport.totalLines(), 60LL);

        // 1. Dark theme 1x paint + exact blit cache hit + horizontal scroll + selection
        QImage img1x(560, 240, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&img1x);
            viewport.paint(&p);
        }
        {
            // Second identical paint hits m_blitValid exact cache fast path.
            QPainter p(&img1x);
            viewport.paint(&p);
        }

        // Single-line & multi-line selection paint + copySelection + selectionOrCurrentLine
        QVERIFY(viewport.selectionOrCurrentLine().startsWith(QStringLiteral("2026_12_20_ERROR")));
        viewport.setSelectionForTesting(TextPosition{0, 11}, TextPosition{2, 20});
        QVERIFY(viewport.estimateSelectionBytes() > 0);
        const QString selText = viewport.selectionOrCurrentLine();
        QVERIFY(selText.contains(QStringLiteral("ERROR")));
        QVERIFY(selText.contains(QStringLiteral("WARN")));
        viewport.copySelection(false);
        if (QClipboard* cb = QGuiApplication::clipboard(); cb != nullptr) {
            QCOMPARE(cb->text(), selText);
        }
        {
            QPainter p(&img1x);
            viewport.paint(&p);
        }

        // Light theme + horizontal scroll offset + 2x DPR + painter scale transform
        viewport.setBackgroundColor(QColor(QStringLiteral("#FFFFFF")));
        viewport.setTextColor(QColor(QStringLiteral("#111827")));
        viewport.setGutterBgColor(QColor(QStringLiteral("#F3F4F6")));
        viewport.setLeftColumn(8);
        // Qt 6.8's uninstrumented libQt6Gui.so.6 QThreadPoolPrivate::qtGuiInstance() parallel
        // rasterizer triggers false-positive TSan races and futex livelock on 2x-DPR / scaled
        // QPainter::drawImage blits; Release, ASan/UBSan, and Coverage execute these in full.
#if !defined(__SANITIZE_THREAD__)
        QImage img2x(1120, 480, QImage::Format_ARGB32_Premultiplied);
        img2x.setDevicePixelRatio(2.0);
        {
            QPainter p(&img2x);
            viewport.paint(&p);
        }
        // Large scroll jump (exceeds completeRows -> full repaint) and small scrolls up/down
        viewport.setTopLine(40);
        {
            QPainter p(&img2x);
            viewport.paint(&p);
        }
        viewport.setTopLine(42);
        {
            QPainter p(&img2x);
            viewport.paint(&p);
        }
        viewport.setTopLine(41);
        {
            QPainter p(&img2x);
            viewport.paint(&p);
        }
        // Painter transform scale test
        QImage imgScaled(1120, 480, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&imgScaled);
            p.scale(2.0, 2.0);
            viewport.paint(&p);
        }
#endif

        // 2. Wrapped mode: topSubRow > 0, bookmarks, selection, with and without gutter
        viewport.setLeftColumn(0);
        viewport.setTopLine(0);
        viewport.setWrapLines(true);
        viewport.setTopSubRow(1);
        {
            QPainter p(&img1x);
            viewport.paint(&p);
        }
        viewport.setTopSubRow(0);
        viewport.setShowGutter(false);
        {
            QPainter p(&img1x);
            viewport.paint(&p);
        }
        viewport.setShowGutter(true);
        viewport.setWrapLines(false);
        viewport.clearSelection();

        // 3. Keyboard input events via QCoreApplication::sendEvent
        QSignalSpy scrollUpSpy(&viewport, &LogViewportItem::userScrolledUp);
        viewport.jumpToLine(5);
        auto sendKey = [&viewport](Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
            QKeyEvent ev(QEvent::KeyPress, key, mods);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &ev));
        };
        sendKey(Qt::Key_Down);
        QCOMPARE(viewport.cursorLine(), 6LL);
        sendKey(Qt::Key_Up);
        QCOMPARE(viewport.cursorLine(), 5LL);
        QVERIFY(scrollUpSpy.count() >= 1);
        sendKey(Qt::Key_Down, Qt::ShiftModifier);
        QVERIFY(viewport.hasSelection());
        sendKey(Qt::Key_C, Qt::ControlModifier);
        sendKey(Qt::Key_PageDown);
        QVERIFY(!viewport.hasSelection());
        QVERIFY(viewport.cursorLine() > 6LL);
        sendKey(Qt::Key_PageUp);
        sendKey(Qt::Key_Right);
        QCOMPARE(viewport.leftColumn(), 4);
        sendKey(Qt::Key_Left);
        QCOMPARE(viewport.leftColumn(), 0);
        sendKey(Qt::Key_Right);
        sendKey(Qt::Key_Home);
        QCOMPARE(viewport.leftColumn(), 0);
        sendKey(Qt::Key_End, Qt::ControlModifier);
        QCOMPARE(viewport.cursorLine(), 59LL);
        sendKey(Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(viewport.cursorLine(), 0LL);
        sendKey(Qt::Key_End); // without Ctrl
        sendKey(Qt::Key_A);   // unhandled fallback

        // 4. Wheel events: vertical down, vertical up, horizontal right, horizontal left, zero
        viewport.jumpToLine(10);
        {
            QWheelEvent wheelDown(QPointF(120.0, 50.0), QPointF(120.0, 50.0), QPoint(0, 0),
                                  QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                                  false);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &wheelDown));
            QCOMPARE(viewport.topLine(), 13LL);

            QWheelEvent wheelUp(QPointF(120.0, 50.0), QPointF(120.0, 50.0), QPoint(0, 0),
                                QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                                false);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &wheelUp));
            QCOMPARE(viewport.topLine(), 10LL);

            QWheelEvent wheelRight(QPointF(120.0, 50.0), QPointF(120.0, 50.0), QPoint(0, 0),
                                   QPoint(-120, 0), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                                   false);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &wheelRight));
            QCOMPARE(viewport.leftColumn(), 4);

            QWheelEvent wheelLeft(QPointF(120.0, 50.0), QPointF(120.0, 50.0), QPoint(0, 0),
                                  QPoint(120, 0), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                                  false);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &wheelLeft));
            QCOMPARE(viewport.leftColumn(), 0);

            QWheelEvent wheelZero(QPointF(120.0, 50.0), QPointF(120.0, 50.0), QPoint(0, 0),
                                  QPoint(0, 0), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                                  false);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &wheelZero));
        }

        // 5. Mouse events: gutter bookmark click, drag select, right-click fallback, double-click
        viewport.jumpToLine(0);
        QSignalSpy bookmarkSpy(&viewport, &LogViewportItem::bookmarkToggleRequested);
        {
            const QPointF gutterPt(10.0, 8.0);
            QMouseEvent gutterPress(QEvent::MouseButtonPress, gutterPt, gutterPt, gutterPt,
                                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &gutterPress));
            QCOMPARE(bookmarkSpy.count(), 1);
            QCOMPARE(bookmarkSpy.takeFirst().at(0).toLongLong(), 0LL);

            // Drag selection across text rows 0 -> lower row
            const QPointF startPt(140.0, 4.0);
            const QPointF dragPt(260.0, 80.0);
            QMouseEvent press(QEvent::MouseButtonPress, startPt, startPt, startPt, Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QMouseEvent move(QEvent::MouseMove, dragPt, dragPt, dragPt, Qt::NoButton,
                             Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, dragPt, dragPt, dragPt, Qt::LeftButton,
                                Qt::NoButton, Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &press));
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &move));
            QVERIFY(viewport.hasSelection());
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &release));

            // Non-dragging move & right-button fallbacks
            QMouseEvent hoverMove(QEvent::MouseMove, dragPt, dragPt, dragPt, Qt::NoButton,
                                  Qt::NoButton, Qt::NoModifier);
            QMouseEvent rightPress(QEvent::MouseButtonPress, startPt, startPt, startPt,
                                   Qt::RightButton, Qt::RightButton, Qt::NoModifier);
            QMouseEvent rightRelease(QEvent::MouseButtonRelease, startPt, startPt, startPt,
                                     Qt::RightButton, Qt::NoButton, Qt::NoModifier);
            QMouseEvent rightDbl(QEvent::MouseButtonDblClick, startPt, startPt, startPt,
                                 Qt::RightButton, Qt::RightButton, Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &hoverMove));
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &rightPress));
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &rightRelease));
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &rightDbl));

            // Double-click word selection on non-empty row 0 and empty row 1
            viewport.setTopLine(0);
            QMouseEvent dblWord(QEvent::MouseButtonDblClick, QPointF(160.0, 4.0),
                                QPointF(160.0, 4.0), QPointF(160.0, 4.0), Qt::LeftButton,
                                Qt::LeftButton, Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &dblWord));
            QVERIFY(viewport.hasSelection());

            // Row 1 is empty ("\r\n"); scroll topLine to 1 so y=4.0 deterministically hits row 1
            viewport.setTopLine(1);
            QMouseEvent dblEmpty(QEvent::MouseButtonDblClick, QPointF(160.0, 4.0),
                                 QPointF(160.0, 4.0), QPointF(160.0, 4.0), Qt::LeftButton,
                                 Qt::LeftButton, Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &dblEmpty));
            viewport.setTopLine(0);
        }

        // Triple-click full-line selection on fresh viewport attached to same tab
        {
            LogViewportItem tripleVp;
            tripleVp.setWidth(560);
            tripleVp.setHeight(240);
            tripleVp.setTabController(&tab);
            const QPointF pt(160.0, 8.0);
            for (int click = 0; click < 3; ++click) {
                QMouseEvent ev(QEvent::MouseButtonPress, pt, pt, pt, Qt::LeftButton, Qt::LeftButton,
                               Qt::NoModifier);
                static_cast<void>(QCoreApplication::sendEvent(&tripleVp, &ev));
            }
            QVERIFY(tripleVp.hasSelection());
            QVERIFY(tripleVp.selectionOrCurrentLine().contains(QStringLiteral("first_word")));
            tripleVp.setTabController(nullptr);
        }

        // 6. Filtered mode + inverted mode + double-click lineActivated + tab signals
        QSignalSpy activatedSpy(&viewport, &LogViewportItem::lineActivated);
        viewport.setFilteredMode(true);
        QCOMPARE(viewport.totalLines(), tab.search()->matchCount());
        {
            QPainter p(&img1x);
            viewport.paint(&p);
        }
        {
            QMouseEvent dblFiltered(QEvent::MouseButtonDblClick, QPointF(160.0, 8.0),
                                    QPointF(160.0, 8.0), QPointF(160.0, 8.0), Qt::LeftButton,
                                    Qt::LeftButton, Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&viewport, &dblFiltered));
            QCOMPARE(activatedSpy.count(), 1);
        }
        tab.search()->setInvertMatch(true);
        QCOMPARE(viewport.totalLines(), tab.search()->matchCount());
        {
            QPainter p(&img1x);
            viewport.paint(&p);
        }
        tab.search()->setInvertMatch(false);
        viewport.setFilteredMode(false);

        // Encoding change & activeTab(false) cache purge signals
        tab.setEncodingOverride(QStringLiteral("ISO-8859-1"));
        QVERIFY(waitUntil([&tab]() { return !tab.isIndexing() && tab.totalLines() == 60; }));
        tab.setActiveTab(false);
        QCOMPARE(viewport.rowCache().size(), std::size_t{0});
        QVERIFY(!viewport.hasScrollBlitBuffer());
        tab.setActiveTab(true);

        // Geometry change
        viewport.setWidth(480);
        viewport.setHeight(180);

        viewport.setTabController(nullptr);
        tab.shutdownDetached();
    }

    void matchOverviewBarPropertiesPaintAndMouseJump() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString logPath = dir.filePath(QStringLiteral("overview.log"));
        {
            QFile f(logPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            for (int lineIdx = 0; lineIdx < 120; ++lineIdx) {
                if (lineIdx % 10 == 0) {
                    f.write("ERROR match line\n");
                } else {
                    f.write("INFO normal line\n");
                }
            }
            f.close();
        }

        qlogg::core::ChunkCacheCoordinator cache;
        LogTabController tab(1, cache, 2);
        tab.openFile(logPath);
        QVERIFY(waitUntil([&tab]() { return !tab.isIndexing() && tab.totalLines() == 120; }));
        tab.toggleBookmark(15);
        tab.toggleBookmark(90);

        tab.search()->setPattern(QStringLiteral("ERROR"));
        tab.search()->setIsRegex(false);
        tab.search()->runSearch();
        QVERIFY(waitUntil(
            [&tab]() { return !tab.search()->isSearching() && tab.latestMatchSet() != nullptr; }));

        MatchOverviewBarItem bar;
        QVERIFY(bar.tabController() == nullptr);
        QCOMPARE(bar.topLine(), 0LL);
        QCOMPARE(bar.totalLines(), 0LL);
        QCOMPARE(bar.visibleLineCount(), 40);

        // Guards: nullptr painter, zero size, no tab / zero lines
        bar.paint(nullptr);
        QImage img(24, 240, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&img);
            bar.paint(&p); // width/height == 0
        }
        bar.setWidth(24);
        bar.setHeight(240);
        {
            QPainter p(&img);
            bar.paint(&p); // !m_tab || m_totalLines <= 0
        }

        // Click when totalLines == 0 must not emit jumpLineRequested
        QSignalSpy jumpSpy(&bar, &MatchOverviewBarItem::jumpLineRequested);
        {
            const QPointF pt(12.0, 120.0);
            QMouseEvent press(QEvent::MouseButtonPress, pt, pt, pt, Qt::LeftButton, Qt::LeftButton,
                              Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&bar, &press));
            QCOMPARE(jumpSpy.count(), 0);
        }

        // Exercise all property setters, clamps, signals, and no-op early returns
        QSignalSpy colorsSpy(&bar, &MatchOverviewBarItem::colorsChanged);
        bar.setTabController(&tab);
        bar.setTabController(&tab); // no-op
        QCOMPARE(bar.tabController(), &tab);

        bar.setTotalLines(120);
        bar.setTotalLines(120); // no-op
        QCOMPARE(bar.totalLines(), 120LL);

        bar.setTopLine(30);
        bar.setTopLine(30); // no-op
        QCOMPARE(bar.topLine(), 30LL);

        bar.setVisibleLineCount(0); // clamps to 1
        QCOMPARE(bar.visibleLineCount(), 1);
        bar.setVisibleLineCount(25);
        bar.setVisibleLineCount(25); // no-op
        QCOMPARE(bar.visibleLineCount(), 25);

        const QColor bg(QStringLiteral("#102030"));
        const QColor mc(QStringLiteral("#203040"));
        const QColor bm(QStringLiteral("#304050"));
        const QColor vb(QStringLiteral("#405060"));
        const QColor ol(QStringLiteral("#506070"));
        bar.setBarBackgroundColor(bg);
        bar.setBarBackgroundColor(bg);
        QCOMPARE(bar.barBackgroundColor(), bg);
        bar.setMatchColor(mc);
        bar.setMatchColor(mc);
        QCOMPARE(bar.matchColor(), mc);
        bar.setBookmarkColor(bm);
        bar.setBookmarkColor(bm);
        QCOMPARE(bar.bookmarkColor(), bm);
        bar.setViewportBorderColor(vb);
        bar.setViewportBorderColor(vb);
        QCOMPARE(bar.viewportBorderColor(), vb);
        bar.setOutlineColor(ol);
        bar.setOutlineColor(ol);
        QCOMPARE(bar.outlineColor(), ol);
        QCOMPARE(colorsSpy.count(), 5);

        // Paint with matches, bookmarks, and viewport box (normal & inverted)
        {
            QPainter p(&img);
            bar.paint(&p);
        }
        tab.search()->setInvertMatch(true);
        {
            QPainter p(&img);
            bar.paint(&p);
        }
        tab.search()->setInvertMatch(false);
        tab.toggleBookmark(60); // triggers connected bookmarksChanged slot

        // Mouse press + drag emits jumpLineRequested; right button & no-button move hit fallback
        {
            const QPointF midPt(12.0, 120.0);
            const QPointF botPt(12.0, 239.0);
            QMouseEvent leftPress(QEvent::MouseButtonPress, midPt, midPt, midPt, Qt::LeftButton,
                                  Qt::LeftButton, Qt::NoModifier);
            QMouseEvent leftDrag(QEvent::MouseMove, botPt, botPt, botPt, Qt::NoButton,
                                 Qt::LeftButton, Qt::NoModifier);
            QMouseEvent rightPress(QEvent::MouseButtonPress, midPt, midPt, midPt, Qt::RightButton,
                                   Qt::RightButton, Qt::NoModifier);
            QMouseEvent hoverMove(QEvent::MouseMove, midPt, midPt, midPt, Qt::NoButton,
                                  Qt::NoButton, Qt::NoModifier);
            static_cast<void>(QCoreApplication::sendEvent(&bar, &leftPress));
            static_cast<void>(QCoreApplication::sendEvent(&bar, &leftDrag));
            static_cast<void>(QCoreApplication::sendEvent(&bar, &rightPress));
            static_cast<void>(QCoreApplication::sendEvent(&bar, &hoverMove));
            QCOMPARE(jumpSpy.count(), 2);
            const qint64 midLine = jumpSpy.at(0).at(0).toLongLong();
            const qint64 botLine = jumpSpy.at(1).at(0).toLongLong();
            QVERIFY(midLine >= 50 && midLine <= 70);
            QCOMPARE(botLine, 119LL);
        }

        bar.setTabController(nullptr);
        tab.shutdownDetached();
    }

    void sceneGraphScrollParityAcrossDprAndFractionalScale() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("sg_dpi.log"));
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        for (int i = 0; i < 120; ++i) {
            f.write(QStringLiteral("2026-12-26 INFO line=%1 payload=alpha_beta_gamma_delta\n")
                        .arg(i, 4, 10, QLatin1Char('0'))
                        .toUtf8());
        }
        f.close();

        qlogg::core::ChunkCacheCoordinator cache;
        auto opened = qlogg::core::PreadByteSource::open(filePath.toStdString(), 1, cache);
        QVERIFY(qlogg::core::isOk(opened));
        std::shared_ptr<qlogg::core::IByteSource> source =
            std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(opened));
        auto indexer = std::make_shared<qlogg::core::LineIndexer>();
        indexer->setSource(source.get());
        std::stop_source ss;
        QVERIFY(qlogg::core::isOk(indexer->start(*source, qlogg::core::EncodingId::Utf8,
                                                 qlogg::core::FramingClass::AsciiSuperset, 1, {},
                                                 ss.get_token())));
        indexer->markSourceComplete();
        const auto snap = indexer->snapshot();

        const double scales[] = {1.0, 1.25, 1.5, 2.0};
        for (const double dpr : scales) {
            constexpr int kLogicalW = 640;
            constexpr int kLogicalH = 240;
            const int physW = static_cast<int>(std::llround(kLogicalW * dpr));
            const int physH = static_cast<int>(std::llround(kLogicalH * dpr));

            QQuickWindow win;
            win.setColor(QColor(QStringLiteral("#031427")));
            win.setGeometry(0, 0, physW, physH);
            win.show();

            LogViewportItem vp(win.contentItem());
            vp.setSize(QSizeF(kLogicalW, kLogicalH));
            vp.setTransformOrigin(QQuickItem::TopLeft);
            vp.setScale(dpr);
            vp.setDirectSource(source, indexer, snap);

            vp.setTopLine(0);
            QVERIFY(!win.grabWindow().isNull());
            const int rowPx = vp.snappedRowHeightPx();
            QVERIFY(rowPx > 0);
            QVERIFY(std::abs(vp.snappedRowHeightLogical() * dpr - static_cast<double>(rowPx)) <
                    1e-6);

            // Incremental scroll down by 5 lines, then up by 2 -> lands on line 3.
            vp.setTopLine(5);
            QVERIFY(!win.grabWindow().isNull());
            const std::uint64_t beforeRevisit = vp.rowTileRasterCount();
            vp.setTopLine(3);
            const QImage imgIncremental = win.grabWindow();
            QVERIFY(!imgIncremental.isNull());
            // Lines 5..end were already pooled; revisiting line 3 should rasterize at most 2 rows.
            QVERIFY((vp.rowTileRasterCount() - beforeRevisit) <= 2U);

            // Clean full render at line 3 must match incremental pooled render.
            vp.clearRowCache();
            vp.setTopLine(3);
            QTest::qWait(5);
            vp.polish();
            const QImage imgFull = win.grabWindow();
            QVERIFY(!imgFull.isNull());
            int diffPixels = 0;
            QPoint firstDiff(-1, -1);
            QRgb firstA = 0;
            QRgb firstB = 0;
            int nonBgInc = 0;
            int nonBgFull = 0;
            const QRgb bg = QColor(QStringLiteral("#031427")).rgb();
            const QRgb gbg = QColor(QStringLiteral("#081C33")).rgb();
            if (imgIncremental.size() == imgFull.size()) {
                for (int y = 0; y < imgFull.height(); ++y) {
                    for (int x = 0; x < imgFull.width(); ++x) {
                        const QRgb a = imgIncremental.pixel(x, y);
                        const QRgb b = imgFull.pixel(x, y);
                        if (a != bg && a != gbg) {
                            ++nonBgInc;
                        }
                        if (b != bg && b != gbg) {
                            ++nonBgFull;
                        }
                        if (a != b) {
                            if (firstDiff.x() < 0) {
                                firstDiff = QPoint(x, y);
                                firstA = a;
                                firstB = b;
                            }
                            ++diffPixels;
                        }
                    }
                }
            }
            QVERIFY2(imgIncremental == imgFull,
                     qPrintable(QStringLiteral("dpr=%1 sizeA=%2x%3 nonBgA=%4 nonBgB=%5 diff=%6 "
                                               "first=(%7,%8) A=%9 B=%10")
                                    .arg(dpr)
                                    .arg(imgIncremental.width())
                                    .arg(imgIncremental.height())
                                    .arg(nonBgInc)
                                    .arg(nonBgFull)
                                    .arg(diffPixels)
                                    .arg(firstDiff.x())
                                    .arg(firstDiff.y())
                                    .arg(firstA, 8, 16, QLatin1Char('0'))
                                    .arg(firstB, 8, 16, QLatin1Char('0'))));

            vp.setDirectSource(nullptr, nullptr, nullptr);
        }
    }

    void cursorSelectionAndThemeCoalescingPreserveRowTiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("overlays.log"));
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        for (int i = 0; i < 60; ++i) {
            f.write(QStringLiteral("2026-12-26 ERROR service=api code=500 line=%1\n")
                        .arg(i, 3, 10, QLatin1Char('0'))
                        .toUtf8());
        }
        f.close();

        qlogg::core::ChunkCacheCoordinator cache;
        auto opened = qlogg::core::PreadByteSource::open(filePath.toStdString(), 1, cache);
        QVERIFY(qlogg::core::isOk(opened));
        std::shared_ptr<qlogg::core::IByteSource> source =
            std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(opened));
        auto indexer = std::make_shared<qlogg::core::LineIndexer>();
        indexer->setSource(source.get());
        QVERIFY(
            qlogg::core::isOk(indexer->start(*source, qlogg::core::EncodingId::Utf8,
                                             qlogg::core::FramingClass::AsciiSuperset, 1, {}, {})));
        indexer->markSourceComplete();
        const auto snap = indexer->snapshot();

        QQuickWindow win;
        win.setGeometry(0, 0, 640, 240);
        win.show();
        LogViewportItem vp(win.contentItem());
        vp.setSize(QSizeF(640, 240));
        vp.setDirectSource(source, indexer, snap);
        QVERIFY(!win.grabWindow().isNull());

        const std::uint64_t rastersAfterInitial = vp.rowTileRasterCount();
        QVERIFY(rastersAfterInitial > 0U);

        // Moving cursor line and changing selection must NOT re-rasterize any row text tile.
        vp.setCursorLine(4);
        QVERIFY(!win.grabWindow().isNull());
        vp.setSelectionForTesting(TextPosition{1, 0}, TextPosition{3, 16});
        QVERIFY(!win.grabWindow().isNull());
        QCOMPARE(vp.rowTileRasterCount(), rastersAfterInitial);

        // Theme update setting all 11 colors back-to-back must coalesce into a single updatePolish.
        const std::uint64_t polishBeforeTheme = vp.polishCount();
        vp.setBackgroundColor(QColor(QStringLiteral("#FFFFFF")));
        vp.setTextColor(QColor(QStringLiteral("#111111")));
        vp.setSecondaryTextColor(QColor(QStringLiteral("#444444")));
        vp.setGutterBgColor(QColor(QStringLiteral("#EEEEEE")));
        vp.setGutterTextColor(QColor(QStringLiteral("#555555")));
        vp.setOutlineColor(QColor(QStringLiteral("#CCCCCC")));
        vp.setSelectionBgColor(QColor(QStringLiteral("#BBDDFF")));
        vp.setCursorLineBgColor(QColor(QStringLiteral("#F0F4F8")));
        vp.setMatchHighlightBg(QColor(QStringLiteral("#FFE066")));
        vp.setMatchHighlightFg(QColor(QStringLiteral("#222222")));
        vp.setBookmarkColor(QColor(QStringLiteral("#CC0000")));
        QVERIFY(!win.grabWindow().isNull());
        QCOMPARE(vp.polishCount() - polishBeforeTheme, std::uint64_t{1U});

        vp.setDirectSource(nullptr, nullptr, nullptr);
    }

    void unchangedRevisionMatchSetPreservesCaches() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("live_search.log"));
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        for (int i = 0; i < 80; ++i) {
            f.write((i % 2 == 0) ? "ERROR hit line\n" : "INFO normal line\n");
        }
        f.close();

        qlogg::core::ChunkCacheCoordinator cache;
        LogTabController tab(1, cache, 2);
        tab.openFile(filePath);
        QVERIFY(waitUntil([&tab]() { return !tab.isIndexing() && tab.totalLines() == 80; }));
        tab.search()->setPattern(QStringLiteral("ERROR"));
        tab.search()->setIsRegex(false);
        tab.search()->runSearch();
        QVERIFY(waitUntil(
            [&tab]() { return !tab.search()->isSearching() && tab.latestMatchSet() != nullptr; }));

        QQuickWindow win;
        win.setGeometry(0, 0, 640, 200);
        win.show();
        LogViewportItem vp(win.contentItem());
        vp.setSize(QSizeF(640, 200));
        vp.setTabController(&tab);
        QVERIFY(!win.grabWindow().isNull());
        const std::size_t cachedRowsBefore = vp.rowCache().size();
        const std::uint64_t rastersBefore = vp.rowTileRasterCount();
        const std::uint64_t polishBefore = vp.polishCount();
        QVERIFY(cachedRowsBefore > 0U);

        // Simulated 25 Hz progress snapshot with unchanged searchRevision must keep caches & skip
        // polish in unfiltered mode.
        emit tab.matchSetUpdated();
        QCOMPARE(vp.rowCache().size(), cachedRowsBefore);
        QCOMPARE(vp.rowTileRasterCount(), rastersBefore);
        QCOMPARE(vp.polishCount(), polishBefore);

        // Same check in filtered mode when visible file lines are unchanged.
        vp.setFilteredMode(true);
        QVERIFY(!win.grabWindow().isNull());
        const std::size_t filteredCached = vp.rowCache().size();
        const std::uint64_t filteredPolish = vp.polishCount();
        QVERIFY(filteredCached > 0U);
        emit tab.matchSetUpdated();
        QCOMPARE(vp.rowCache().size(), filteredCached);
        QCOMPARE(vp.polishCount(), filteredPolish);

        vp.setTabController(nullptr);
        tab.shutdownDetached();
    }

    void sortedCursorResolvedSpansOverlapParity() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("spans.log"));
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("2026-12-26 ERROR timeout connecting to upstream server\n");
        f.close();

        qlogg::core::ChunkCacheCoordinator cache;
        auto opened = qlogg::core::PreadByteSource::open(filePath.toStdString(), 1, cache);
        QVERIFY(qlogg::core::isOk(opened));
        std::shared_ptr<qlogg::core::IByteSource> source =
            std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(opened));
        auto indexer = std::make_shared<qlogg::core::LineIndexer>();
        indexer->setSource(source.get());
        QVERIFY(
            qlogg::core::isOk(indexer->start(*source, qlogg::core::EncodingId::Utf8,
                                             qlogg::core::FramingClass::AsciiSuperset, 1, {}, {})));
        indexer->markSourceComplete();
        const auto snap = indexer->snapshot();

        qlogg::core::HighlighterRuleSet set;
        set.id = "overlap";
        set.name = "Overlap";
        set.rules = {
            qlogg::core::HighlighterRule{
                .id = "w1",
                .enabled = true,
                .pattern = "ERROR",
                .isRegex = false,
                .caseSensitive = true,
                .scope = qlogg::core::HighlighterScope::WholeLine,
                .fgColorHex = "#E5E7EB",
                .bgColorHex = "#221111",
            },
            qlogg::core::HighlighterRule{
                .id = "m1",
                .enabled = true,
                .pattern = "ERROR timeout connecting",
                .isRegex = false,
                .caseSensitive = true,
                .scope = qlogg::core::HighlighterScope::MatchSpan,
                .fgColorHex = "#00FF00",
                .bgColorHex = "#003300",
            },
        };
        auto hlRes = qlogg::core::HighlighterEngine::compileShared(set);
        QVERIFY(qlogg::core::isOk(hlRes));
        auto engine = std::get<std::shared_ptr<const qlogg::core::HighlighterEngine>>(hlRes);

        qlogg::core::SearchQuery sq{"timeout", false, true, false, false};
        auto backend = std::make_shared<qlogg::core::Pcre2SearchBackend>();
        QVERIFY(qlogg::core::isOk(backend->compile(sq)));

        LogViewportItem vp;
        vp.setWidth(640);
        vp.setHeight(120);
        vp.setDirectSource(source, indexer, snap, nullptr, backend);
        vp.setDirectHighlighter(engine);

        QImage img(640, 120, QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&img);
            vp.paint(&p);
        }

        const auto* row = vp.rowCache().find(0, snap->generation);
        QVERIFY(row != nullptr);
        // Expected resolvedSpans: "ERROR " (hl) | "timeout" (search) | " connecting" (hl)
        QCOMPARE(row->resolvedSpans.size(), std::size_t{3U});
        QVERIFY(!row->resolvedSpans[0].isSearchMatch);
        QCOMPARE(row->resolvedSpans[0].fgRgba, std::uint32_t{0xFF00FF00U});
        QVERIFY(row->resolvedSpans[1].isSearchMatch);
        QVERIFY(!row->resolvedSpans[2].isSearchMatch);
        QCOMPARE(row->resolvedSpans[2].fgRgba, std::uint32_t{0xFF00FF00U});
        // Disjoint and strictly sorted.
        QVERIFY(row->resolvedSpans[0].endByte <= row->resolvedSpans[1].startByte);
        QVERIFY(row->resolvedSpans[1].endByte <= row->resolvedSpans[2].startByte);
    }
};

QTEST_MAIN(LogViewport64BitTest)
#include "tst_log_viewport_64bit.moc"
