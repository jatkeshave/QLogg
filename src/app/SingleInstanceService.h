// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QLocalServer>
#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <memory>

namespace qlogg::app {

class SingleInstanceService : public QObject {
    Q_OBJECT

public:
    static constexpr std::uint32_t kMaxMessageBytes = 1024u * 1024u; // 1 MiB
    static constexpr int kIpcTimeoutMs = 1500;
    static constexpr const char* kFlatpakAppId = "io.github.jatkeshave.QLogg";

    explicit SingleInstanceService(QString socketPath = {}, QObject* parent = nullptr);
    ~SingleInstanceService() override;

    SingleInstanceService(const SingleInstanceService&) = delete;
    SingleInstanceService& operator=(const SingleInstanceService&) = delete;
    SingleInstanceService(SingleInstanceService&&) = delete;
    SingleInstanceService& operator=(SingleInstanceService&&) = delete;

    // Resolves socket path: Flatpak runtime dir if /.flatpak-info exists, host RuntimeLocation
    // otherwise.
    static QString defaultSocketPath();
    static QString socketPathForEnvironment(bool isFlatpak, const QString& xdgRuntimeDir,
                                            const QString& qtRuntimeLocation);

    // Canonicalizes relative CLI paths via std::filesystem::weakly_canonical().
    static QStringList canonicalizePaths(const QStringList& rawPaths);

    // Encodes a UTF-8 JSON payload with a 4-byte little-endian uint32_t length prefix.
    // Returns empty QByteArray if payload exceeds kMaxMessageBytes.
    static QByteArray frameMessage(const QByteArray& payload);

    // Attempts to bind and listen as the primary instance.
    // Probes and removes stale sockets, retrying once on concurrent listen() race.
    bool startListening();
    void stopListening();
    bool isListening() const noexcept {
        return m_isListening;
    }
    QString socketPath() const {
        return m_socketPath;
    }

    // Attempts to forward openFiles command to an already-running primary instance.
    // Returns true if the message was accepted and written within kIpcTimeoutMs.
    bool tryForwardOpenFiles(const QStringList& rawPaths, const QString& activationToken = {});

    // Raw frame send helper (also useful for testing oversized/malformed frames).
    bool sendRawFrame(const QByteArray& framedPayload);

signals:
    void openFilesRequested(const QStringList& paths, const QString& activationToken);

private slots:
    void onNewConnection();

private:
    bool probeActiveServer() const;
    void handleClientData(QLocalSocket* socket, QByteArray& buffer);
    void dispatchJsonMessage(const QByteArray& payload);

    QString m_socketPath;
    std::unique_ptr<QLocalServer> m_server;
    int m_lockFd = -1;
    bool m_isListening = false;
};

} // namespace qlogg::app
