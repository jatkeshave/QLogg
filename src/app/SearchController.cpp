// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "SearchController.h"

#include "LogTabController.h"

#include <QRegularExpression>

namespace qlogg::app {

SearchController::SearchController(QObject* parent) : QObject(parent) {}

void SearchController::attachTabController(LogTabController* owner) {
    m_owner = owner;
}

void SearchController::setPattern(const QString& pattern) {
    if (m_pattern == pattern) {
        return;
    }
    m_pattern = pattern;
    emit patternChanged();
}

void SearchController::setIsRegex(bool isRegex) {
    if (m_isRegex == isRegex) {
        return;
    }
    m_isRegex = isRegex;
    emit isRegexChanged();
}

void SearchController::setCaseSensitive(bool caseSensitive) {
    if (m_caseSensitive == caseSensitive) {
        return;
    }
    m_caseSensitive = caseSensitive;
    emit caseSensitiveChanged();
}

void SearchController::setInvertMatch(bool invertMatch) {
    if (m_invertMatch == invertMatch) {
        return;
    }
    m_invertMatch = invertMatch;
    emit invertMatchChanged();
    if (m_owner) {
        m_owner->onInvertMatchToggled();
    }
}

QString SearchController::escapeRegexLiteral(const QString& literal) {
    return QRegularExpression::escape(literal);
}

bool SearchController::containsNumberedBackref(const QString& regex) {
    bool inCharClass = false;
    for (qsizetype i = 0; i < regex.size(); ++i) {
        const QChar ch = regex.at(i);
        if (ch == QLatin1Char('\\')) {
            if (i + 1 >= regex.size()) {
                break;
            }
            const QChar next = regex.at(i + 1);
            if (!inCharClass && next >= QLatin1Char('1') && next <= QLatin1Char('9')) {
                return true;
            }
            if (next == QLatin1Char('Q')) {
                const qsizetype endQ = regex.indexOf(QStringLiteral("\\E"), i + 2);
                if (endQ < 0) {
                    break;
                }
                i = endQ + 1;
                continue;
            }
            ++i;
            continue;
        }
        if (ch == QLatin1Char('[') && !inCharClass) {
            inCharClass = true;
            if (i + 1 < regex.size() && regex.at(i + 1) == QLatin1Char('^')) {
                ++i;
            }
            if (i + 1 < regex.size() && regex.at(i + 1) == QLatin1Char(']')) {
                ++i;
            }
        } else if (ch == QLatin1Char(']') && inCharClass) {
            inCharClass = false;
        }
    }
    return false;
}

bool SearchController::endsWithExtendedHashComment(const QString& regex) {
    // Check for (?x) or inline flag group enabling x without a closing (?-x)
    const bool hasExtendedFlag =
        regex.contains(QRegularExpression(QStringLiteral(R"(\(\?[imsU]*x[imsU]*\))")));
    if (!hasExtendedFlag) {
        return false;
    }

    // Look for an unescaped '#' outside a character class with no subsequent '\n'
    bool inCharClass = false;
    bool inComment = false;
    for (qsizetype i = 0; i < regex.size(); ++i) {
        const QChar ch = regex.at(i);
        if (inComment) {
            if (ch == QLatin1Char('\n')) {
                inComment = false;
            }
            continue;
        }
        if (ch == QLatin1Char('\\')) {
            ++i;
            continue;
        }
        if (ch == QLatin1Char('[') && !inCharClass) {
            inCharClass = true;
        } else if (ch == QLatin1Char(']') && inCharClass) {
            inCharClass = false;
        } else if (ch == QLatin1Char('#') && !inCharClass) {
            inComment = true;
        }
    }
    return inComment;
}

bool SearchController::combineOrWith(const QString& patternB, bool isRegexB) {
    if (patternB.isEmpty()) {
        setErrorMessage(tr("Cannot combine an empty pattern."));
        return false;
    }

    if (m_pattern.isEmpty()) {
        setErrorMessage({});
        setPattern(patternB);
        setIsRegex(isRegexB);
        return true;
    }

    if ((m_isRegex && containsNumberedBackref(m_pattern)) ||
        (isRegexB && containsNumberedBackref(patternB))) {
        setErrorMessage(
            tr("Cannot OR-combine patterns containing numbered backreferences (\\1..)."));
        return false;
    }

    if ((m_isRegex && endsWithExtendedHashComment(m_pattern)) ||
        (isRegexB && endsWithExtendedHashComment(patternB))) {
        setErrorMessage(tr("Cannot OR-combine (?x) patterns ending with a '#' comment."));
        return false;
    }

    const QString partA = m_isRegex ? m_pattern : escapeRegexLiteral(m_pattern);
    const QString partB = isRegexB ? patternB : escapeRegexLiteral(patternB);
    const QString combined =
        QStringLiteral("(?:") + partA + QStringLiteral(")|(?:") + partB + QStringLiteral(")");

    setErrorMessage({});
    setIsRegex(true);
    setPattern(combined);
    return true;
}

void SearchController::runSearch() {
    if (m_owner) {
        m_owner->runSearch();
    }
}

void SearchController::cancelSearch() {
    if (m_owner) {
        m_owner->cancelSearch();
    }
}

void SearchController::nextMatch() {
    if (m_owner) {
        m_owner->jumpToNextMatch();
    }
}

void SearchController::prevMatch() {
    if (m_owner) {
        m_owner->jumpToPrevMatch();
    }
}

void SearchController::exportMatches(const QUrl& fileUrl) {
    if (!m_owner) {
        return;
    }
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        setErrorMessage(tr("Invalid export destination."));
        return;
    }
    m_owner->exportMatchesToPath(localPath);
}

void SearchController::updateResults(qint64 matchCount, qint64 limitExceeded,
                                     qint64 oversizedSkipped, double elapsedMs) {
    m_matchCount = matchCount;
    m_limitExceededCount = limitExceeded;
    m_oversizedLinesSkipped = oversizedSkipped;
    m_elapsedMs = elapsedMs;
    emit resultsChanged();
}

void SearchController::updateEngineState(qlogg::core::SearchEngineKind engine,
                                         qlogg::core::FallbackReason fallback) {
    const QString badge = formatEngineBadge(engine, fallback);
    const bool isFallback = (fallback != qlogg::core::FallbackReason::None);
    if (m_engineBadgeText == badge && m_isFallbackActive == isFallback) {
        return;
    }
    m_engineBadgeText = badge;
    m_isFallbackActive = isFallback;
    emit engineStateChanged();
}

void SearchController::setSearching(bool searching) {
    if (m_isSearching == searching) {
        return;
    }
    m_isSearching = searching;
    emit searchingChanged();
}

void SearchController::setErrorMessage(const QString& message) {
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    emit errorMessageChanged();
}

qlogg::core::SearchQuery SearchController::buildQuery(bool preferVectorscan) const {
    qlogg::core::SearchQuery query;
    query.pattern = m_pattern.toStdString();
    query.isRegex = m_isRegex;
    query.caseSensitive = m_caseSensitive;
    query.invertMatch = m_invertMatch;
    query.preferVectorscan = preferVectorscan;
    return query;
}

QString SearchController::formatEngineBadge(qlogg::core::SearchEngineKind engine,
                                            qlogg::core::FallbackReason fallback) {
    using qlogg::core::FallbackReason;
    using qlogg::core::SearchEngineKind;

    if (engine == SearchEngineKind::VectorscanSimd) {
        return QStringLiteral("Vectorscan SIMD");
    }
    if (engine == SearchEngineKind::Pcre2Interpreter) {
        return QStringLiteral("PCRE2-Interp (JIT blocked)");
    }
    switch (fallback) {
    case FallbackReason::DisabledByUser:
        return QStringLiteral("PCRE2-JIT (SIMD disabled)");
    case FallbackReason::UnsupportedVectorscanSyntax:
        return QStringLiteral("PCRE2-JIT (syntax fallback)");
    case FallbackReason::JitBlockedByPolicy:
        return QStringLiteral("PCRE2-Interp (JIT blocked)");
    case FallbackReason::None:
        return QStringLiteral("PCRE2-JIT");
    }
    return QStringLiteral("PCRE2-JIT");
}

} // namespace qlogg::app
