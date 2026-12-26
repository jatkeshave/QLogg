// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "LogViewportItem.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/PreadByteSource.h"

#include <QAccessible>
#include <QAccessibleInterface>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <stop_token>

using qlogg::app::LogViewportItem;
using qlogg::app::TextPosition;
using qlogg::app::ViewportRowCache;

class LogViewport64BitTest : public QObject {
    Q_OBJECT

private slots:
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
        LogViewportItem::registerAccessibilityFactory();
        LogViewportItem viewport;
        QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(&viewport);
        QVERIFY(iface != nullptr);
        QCOMPARE(iface->role(), QAccessible::EditableText);
        QVERIFY(iface->state().readOnly);
        QVERIFY(iface->interface_cast(QAccessible::TextInterface) != nullptr);
    }
};

QTEST_MAIN(LogViewport64BitTest)
#include "tst_log_viewport_64bit.moc"
