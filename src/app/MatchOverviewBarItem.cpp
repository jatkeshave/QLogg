// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "MatchOverviewBarItem.h"

#include "LogTabController.h"

#include "qlogg/core/LineMarks.h"
#include "qlogg/core/MatchSet.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <vector>

namespace qlogg::app {

MatchOverviewBarItem::MatchOverviewBarItem(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setOpaquePainting(true);
    setRenderTarget(QQuickPaintedItem::Image);
    setAcceptedMouseButtons(Qt::LeftButton);
    setImplicitWidth(24.0);
}

void MatchOverviewBarItem::setTabController(LogTabController* tab) {
    if (m_tab == tab) {
        return;
    }
    if (m_tab) {
        disconnect(m_tab, nullptr, this, nullptr);
    }
    m_tab = tab;
    if (m_tab) {
        connect(m_tab, &LogTabController::matchSetUpdated, this, [this]() { polish(); });
        connect(m_tab, &LogTabController::bookmarksChanged, this, [this]() { polish(); });
        connect(m_tab, &LogTabController::totalLinesChanged, this, [this]() { polish(); });
    }
    emit tabControllerChanged();
    polish();
}

void MatchOverviewBarItem::setTopLine(qint64 line) {
    if (m_topLine == line) {
        return;
    }
    m_topLine = std::max<qint64>(0, line);
    emit topLineChanged();
    polish();
}

void MatchOverviewBarItem::setTotalLines(qint64 lines) {
    if (m_totalLines == lines) {
        return;
    }
    m_totalLines = std::max<qint64>(0, lines);
    emit totalLinesChanged();
    polish();
}

void MatchOverviewBarItem::setVisibleLineCount(int count) {
    if (m_visibleLineCount == count) {
        return;
    }
    m_visibleLineCount = std::max(1, count);
    emit visibleLineCountChanged();
    polish();
}

void MatchOverviewBarItem::setBarBackgroundColor(const QColor& c) {
    if (m_barBgColor == c) {
        return;
    }
    m_barBgColor = c;
    emit colorsChanged();
    polish();
}

void MatchOverviewBarItem::setMatchColor(const QColor& c) {
    if (m_matchColor == c) {
        return;
    }
    m_matchColor = c;
    emit colorsChanged();
    polish();
}

void MatchOverviewBarItem::setBookmarkColor(const QColor& c) {
    if (m_bookmarkColor == c) {
        return;
    }
    m_bookmarkColor = c;
    emit colorsChanged();
    polish();
}

void MatchOverviewBarItem::setViewportBorderColor(const QColor& c) {
    if (m_viewportBorderColor == c) {
        return;
    }
    m_viewportBorderColor = c;
    emit colorsChanged();
    polish();
}

void MatchOverviewBarItem::setOutlineColor(const QColor& c) {
    if (m_outlineColor == c) {
        return;
    }
    m_outlineColor = c;
    emit colorsChanged();
    polish();
}

void MatchOverviewBarItem::updatePolish() {
    update();
}

void MatchOverviewBarItem::paint(QPainter* painter) {
    if (!painter) {
        return;
    }
    const double w = width();
    const double h = height();
    if (w <= 0.0 || h <= 0.0) {
        return;
    }

    painter->fillRect(QRectF(0.0, 0.0, w, h), m_barBgColor);

    // Left hairline divider
    painter->setPen(m_outlineColor);
    painter->drawLine(QPointF(0.5, 0.0), QPointF(0.5, h));

    if (!m_tab || m_totalLines <= 0) {
        return;
    }

    const int bins = std::clamp(static_cast<int>(h / 4.0), 16, 512);
    const double binHeight = h / static_cast<double>(bins);

    if (const auto matchSet = m_tab->latestMatchSet()) {
        std::vector<float> heights(static_cast<std::size_t>(bins), 0.0f);
        // Defensive null check on SearchController* accessor.
        // cppcheck-suppress knownConditionTrueFalse
        const bool inverted = m_tab->search() && m_tab->search()->invertMatch();
        matchSet->populateOverviewBins(static_cast<std::size_t>(bins), inverted, heights);

        const double usableWidth = std::max(2.0, w - 6.0);
        for (int i = 0; i < bins; ++i) {
            const float ratio = heights[static_cast<std::size_t>(i)];
            if (ratio <= 0.0f) {
                continue;
            }
            const double capsuleWidth = std::max(2.0, static_cast<double>(ratio) * usableWidth);
            const double y = static_cast<double>(i) * binHeight;
            const double capsuleHeight = std::max(1.5, binHeight - 1.0);
            painter->fillRect(QRectF(3.0, y, capsuleWidth, capsuleHeight), m_matchColor);
        }
    }

    // Bookmark indicators
    if (const auto marks = m_tab->lineMarks(); marks && !marks->empty()) {
        const auto allMarks = marks->all();
        for (const qlogg::core::LineNumber line : allMarks) {
            const double norm =
                static_cast<double>(line) / static_cast<double>(std::max<qint64>(1, m_totalLines));
            const double y = std::clamp(norm, 0.0, 1.0) * (h - 3.0);
            painter->fillRect(QRectF(2.0, y, std::max(4.0, w - 4.0), 3.0), m_bookmarkColor);
        }
    }

    // Viewport indicator box
    const double totalD = static_cast<double>(std::max<qint64>(1, m_totalLines));
    const double boxTop = std::clamp(static_cast<double>(m_topLine) / totalD, 0.0, 1.0) * h;
    const double boxHeight =
        std::clamp(static_cast<double>(m_visibleLineCount) / totalD * h, 8.0, h);
    const double clampedTop = std::min(boxTop, std::max(0.0, h - boxHeight));
    QPen pen(m_viewportBorderColor);
    pen.setWidth(1);
    painter->setPen(pen);
    painter->setBrush(QColor(m_viewportBorderColor.red(), m_viewportBorderColor.green(),
                             m_viewportBorderColor.blue(), 36));
    painter->drawRect(QRectF(1.5, clampedTop + 0.5, std::max(1.0, w - 3.0), boxHeight - 1.0));
}

void MatchOverviewBarItem::emitJumpForY(double y) {
    if (m_totalLines <= 0 || height() <= 0.0) {
        return;
    }
    const double ratio = std::clamp(y / height(), 0.0, 1.0);
    const auto target =
        static_cast<qint64>(std::llround(ratio * static_cast<double>(m_totalLines - 1)));
    emit jumpLineRequested(std::clamp<qint64>(target, 0, m_totalLines - 1));
}

void MatchOverviewBarItem::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emitJumpForY(event->position().y());
        event->accept();
        return;
    }
    QQuickPaintedItem::mousePressEvent(event);
}

void MatchOverviewBarItem::mouseMoveEvent(QMouseEvent* event) {
    if (event->buttons() & Qt::LeftButton) {
        emitJumpForY(event->position().y());
        event->accept();
        return;
    }
    QQuickPaintedItem::mouseMoveEvent(event);
}

} // namespace qlogg::app
