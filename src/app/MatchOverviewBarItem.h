// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QColor>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>

namespace qlogg::app {

class LogTabController;

class MatchOverviewBarItem : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_MOC_INCLUDE("LogTabController.h")

    Q_PROPERTY(qlogg::app::LogTabController* tabController READ tabController WRITE setTabController
                   NOTIFY tabControllerChanged)
    Q_PROPERTY(qint64 topLine READ topLine WRITE setTopLine NOTIFY topLineChanged)
    Q_PROPERTY(qint64 totalLines READ totalLines WRITE setTotalLines NOTIFY totalLinesChanged)
    Q_PROPERTY(int visibleLineCount READ visibleLineCount WRITE setVisibleLineCount NOTIFY
                   visibleLineCountChanged)
    Q_PROPERTY(QColor barBackgroundColor READ barBackgroundColor WRITE setBarBackgroundColor NOTIFY
                   colorsChanged)
    Q_PROPERTY(QColor matchColor READ matchColor WRITE setMatchColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor bookmarkColor READ bookmarkColor WRITE setBookmarkColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor viewportBorderColor READ viewportBorderColor WRITE setViewportBorderColor
                   NOTIFY colorsChanged)
    Q_PROPERTY(QColor outlineColor READ outlineColor WRITE setOutlineColor NOTIFY colorsChanged)

public:
    explicit MatchOverviewBarItem(QQuickItem* parent = nullptr);

    LogTabController* tabController() const noexcept {
        return m_tab;
    }
    void setTabController(LogTabController* tab);

    qint64 topLine() const noexcept {
        return m_topLine;
    }
    void setTopLine(qint64 line);

    qint64 totalLines() const noexcept {
        return m_totalLines;
    }
    void setTotalLines(qint64 lines);

    int visibleLineCount() const noexcept {
        return m_visibleLineCount;
    }
    void setVisibleLineCount(int count);

    QColor barBackgroundColor() const noexcept {
        return m_barBgColor;
    }
    void setBarBackgroundColor(const QColor& c);

    QColor matchColor() const noexcept {
        return m_matchColor;
    }
    void setMatchColor(const QColor& c);

    QColor bookmarkColor() const noexcept {
        return m_bookmarkColor;
    }
    void setBookmarkColor(const QColor& c);

    QColor viewportBorderColor() const noexcept {
        return m_viewportBorderColor;
    }
    void setViewportBorderColor(const QColor& c);

    QColor outlineColor() const noexcept {
        return m_outlineColor;
    }
    void setOutlineColor(const QColor& c);

    void paint(QPainter* painter) override;

signals:
    void tabControllerChanged();
    void topLineChanged();
    void totalLinesChanged();
    void visibleLineCountChanged();
    void colorsChanged();
    void jumpLineRequested(qint64 zeroBasedLine);

protected:
    void updatePolish() override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    void emitJumpForY(double y);

    LogTabController* m_tab = nullptr;
    qint64 m_topLine = 0;
    qint64 m_totalLines = 0;
    int m_visibleLineCount = 40;

    QColor m_barBgColor = QColor(QStringLiteral("#081C33"));
    QColor m_matchColor = QColor(QStringLiteral("#94CCFF"));
    QColor m_bookmarkColor = QColor(QStringLiteral("#FFB4AB"));
    QColor m_viewportBorderColor = QColor(QStringLiteral("#E5E7EB"));
    QColor m_outlineColor = QColor(QStringLiteral("#243B55"));
};

} // namespace qlogg::app
