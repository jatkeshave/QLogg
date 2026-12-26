// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/ChunkCacheCoordinator.h"

#include <QJSEngine>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <functional>

namespace qlogg::app {

class ConfigStore;

struct SearchEngineProbeResult {
    bool vectorscanCompiled = false;
    bool vectorscanPlatformSupported = false;
    QString vectorscanVersion;
    QString pcre2Version;
    bool pcre2JitAvailable = false;
    QString pcre2JitStatus;
};

class DiagnosticsReporter : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString reportText READ reportText NOTIFY reportChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY reportChanged)

public:
    using SearchEngineProbeFn = std::function<SearchEngineProbeResult()>;
    using PortalStateProbeFn = std::function<bool()>;

    // No default argument: Qt 6.8 QML_SINGLETON ignores create() if default-constructible.
    explicit DiagnosticsReporter(QObject* parent);
    explicit DiagnosticsReporter(qlogg::core::ChunkCacheCoordinator& chunkCache,
                                 const ConfigStore& configStore,
                                 SearchEngineProbeFn searchProbe = {}, QObject* parent = nullptr);
    ~DiagnosticsReporter() override;

    DiagnosticsReporter(const DiagnosticsReporter&) = delete;
    DiagnosticsReporter& operator=(const DiagnosticsReporter&) = delete;
    DiagnosticsReporter(DiagnosticsReporter&&) = delete;
    DiagnosticsReporter& operator=(DiagnosticsReporter&&) = delete;

    static void setInstance(DiagnosticsReporter* instance);
    static DiagnosticsReporter* instance() noexcept {
        return s_instance;
    }
    static DiagnosticsReporter* create(QQmlEngine* qmlEngine, QJSEngine* jsEngine);

    void setChunkCache(const qlogg::core::ChunkCacheCoordinator* chunkCache);
    void setConfigStore(const ConfigStore* configStore);
    void setSearchProbe(SearchEngineProbeFn probe);
    void setPortalStateProbe(PortalStateProbeFn probe);

    QString reportText() const {
        return m_reportText;
    }
    QString summaryText() const {
        return m_summaryText;
    }

    Q_INVOKABLE QString formatPlainText() const;
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void copyToClipboard();

    static SearchEngineProbeResult defaultSearchEngineProbe();
    static QString detectCpuSimdCapabilities();

signals:
    void reportChanged();
    void copiedToClipboard();

private:
    QString buildSummaryText(const SearchEngineProbeResult& probe, bool isFlatpak,
                             bool portalTabOpen) const;
    QString formatPlainTextWithProbe(const SearchEngineProbeResult& probe, bool isFlatpak,
                                     bool portalTabOpen) const;

    static DiagnosticsReporter* s_instance;

    const qlogg::core::ChunkCacheCoordinator* m_chunkCache = nullptr;
    const ConfigStore* m_configStore = nullptr;
    SearchEngineProbeFn m_searchProbe;
    PortalStateProbeFn m_portalStateProbe;

    QString m_reportText;
    QString m_summaryText;
};

} // namespace qlogg::app
