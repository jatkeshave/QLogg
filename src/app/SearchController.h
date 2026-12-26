// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/ISearchBackend.h"
#include "qlogg/core/Types.h"

#include <QObject>
#include <QString>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <functional>

namespace qlogg::app {

class LogTabController;

class SearchController : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString pattern READ pattern WRITE setPattern NOTIFY patternChanged)
    Q_PROPERTY(bool isRegex READ isRegex WRITE setIsRegex NOTIFY isRegexChanged)
    Q_PROPERTY(
        bool caseSensitive READ caseSensitive WRITE setCaseSensitive NOTIFY caseSensitiveChanged)
    Q_PROPERTY(bool invertMatch READ invertMatch WRITE setInvertMatch NOTIFY invertMatchChanged)
    Q_PROPERTY(qint64 matchCount READ matchCount NOTIFY resultsChanged)
    Q_PROPERTY(qint64 limitExceededCount READ limitExceededCount NOTIFY resultsChanged)
    Q_PROPERTY(qint64 oversizedLinesSkipped READ oversizedLinesSkipped NOTIFY resultsChanged)
    Q_PROPERTY(double elapsedMs READ elapsedMs NOTIFY resultsChanged)
    Q_PROPERTY(QString engineBadgeText READ engineBadgeText NOTIFY engineStateChanged)
    Q_PROPERTY(bool isFallbackActive READ isFallbackActive NOTIFY engineStateChanged)
    Q_PROPERTY(bool isSearching READ isSearching NOTIFY searchingChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit SearchController(QObject* parent = nullptr);

    void attachTabController(LogTabController* owner);

    QString pattern() const {
        return m_pattern;
    }
    void setPattern(const QString& pattern);

    bool isRegex() const noexcept {
        return m_isRegex;
    }
    void setIsRegex(bool isRegex);

    bool caseSensitive() const noexcept {
        return m_caseSensitive;
    }
    void setCaseSensitive(bool caseSensitive);

    bool invertMatch() const noexcept {
        return m_invertMatch;
    }
    void setInvertMatch(bool invertMatch);

    qint64 matchCount() const noexcept {
        return m_matchCount;
    }
    qint64 limitExceededCount() const noexcept {
        return m_limitExceededCount;
    }
    qint64 oversizedLinesSkipped() const noexcept {
        return m_oversizedLinesSkipped;
    }
    double elapsedMs() const noexcept {
        return m_elapsedMs;
    }
    QString engineBadgeText() const {
        return m_engineBadgeText;
    }
    bool isFallbackActive() const noexcept {
        return m_isFallbackActive;
    }
    bool isSearching() const noexcept {
        return m_isSearching;
    }
    QString errorMessage() const {
        return m_errorMessage;
    }

    Q_INVOKABLE bool combineOrWith(const QString& patternB, bool isRegexB);
    Q_INVOKABLE void runSearch();
    Q_INVOKABLE void cancelSearch();
    Q_INVOKABLE void nextMatch();
    Q_INVOKABLE void prevMatch();
    Q_INVOKABLE void exportMatches(const QUrl& fileUrl);

    void updateResults(qint64 matchCount, qint64 limitExceeded, qint64 oversizedSkipped,
                       double elapsedMs);
    void updateEngineState(qlogg::core::SearchEngineKind engine,
                           qlogg::core::FallbackReason fallback);
    void setSearching(bool searching);
    void setErrorMessage(const QString& message);

    qlogg::core::SearchQuery buildQuery(bool preferVectorscan = true) const;

    static QString formatEngineBadge(qlogg::core::SearchEngineKind engine,
                                     qlogg::core::FallbackReason fallback);
    static QString escapeRegexLiteral(const QString& literal);
    static bool containsNumberedBackref(const QString& regex);
    static bool endsWithExtendedHashComment(const QString& regex);

signals:
    void patternChanged();
    void isRegexChanged();
    void caseSensitiveChanged();
    void invertMatchChanged();
    void resultsChanged();
    void engineStateChanged();
    void searchingChanged();
    void errorMessageChanged();
    void navigateToLineRequested(qint64 zeroBasedLine);

private:
    LogTabController* m_owner = nullptr;
    QString m_pattern;
    bool m_isRegex = true;
    bool m_caseSensitive = true;
    bool m_invertMatch = false;

    qint64 m_matchCount = 0;
    qint64 m_limitExceededCount = 0;
    qint64 m_oversizedLinesSkipped = 0;
    double m_elapsedMs = 0.0;
    QString m_engineBadgeText = QStringLiteral("PCRE2-JIT");
    bool m_isFallbackActive = false;
    bool m_isSearching = false;
    QString m_errorMessage;
};

} // namespace qlogg::app
