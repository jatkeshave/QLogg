// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "SingleInstanceService.h"

#include "LoggingCategories.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>
#include <QtEndian>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>

namespace qlogg::app {

SingleInstanceService::SingleInstanceService(QString socketPath, QObject* parent)
    : QObject(parent),
      m_socketPath(socketPath.isEmpty() ? defaultSocketPath() : std::move(socketPath)) {}

SingleInstanceService::~SingleInstanceService() {
    stopListening();
}

QString SingleInstanceService::socketPathForEnvironment(bool isFlatpak,
                                                        const QString& xdgRuntimeDir,
                                                        const QString& qtRuntimeLocation) {
    if (isFlatpak) {
        const QString base = xdgRuntimeDir.isEmpty() ? qtRuntimeLocation : xdgRuntimeDir;
        if (!base.isEmpty()) {
            return base + QStringLiteral("/app/") + QString::fromLatin1(kFlatpakAppId) +
                   QStringLiteral("/qlogg.sock");
        }
        return QDir::tempPath() + QStringLiteral("/qlogg.sock");
    }

    if (!qtRuntimeLocation.isEmpty()) {
        return qtRuntimeLocation + QStringLiteral("/qlogg.sock");
    }
    if (!xdgRuntimeDir.isEmpty()) {
        return xdgRuntimeDir + QStringLiteral("/qlogg.sock");
    }
    return QDir::tempPath() + QStringLiteral("/qlogg.sock");
}

QString SingleInstanceService::defaultSocketPath() {
    const bool isFlatpak = QFileInfo::exists(QStringLiteral("/.flatpak-info"));
    const QString xdgRuntime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    const QString qtRuntime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    return socketPathForEnvironment(isFlatpak, xdgRuntime, qtRuntime);
}

QStringList SingleInstanceService::canonicalizePaths(const QStringList& rawPaths) {
    QStringList out;
    out.reserve(rawPaths.size());
    for (const QString& raw : rawPaths) {
        if (raw.isEmpty()) {
            continue;
        }
        const std::filesystem::path inputPath(raw.toStdString());
        std::error_code ec;
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(inputPath, ec);
        if (!ec && !canonical.empty()) {
            out.append(QString::fromStdString(canonical.string()));
        } else {
            out.append(QFileInfo(raw).absoluteFilePath());
        }
    }
    return out;
}

QByteArray SingleInstanceService::frameMessage(const QByteArray& payload) {
    if (payload.size() < 0 || static_cast<std::uint64_t>(payload.size()) > kMaxMessageBytes) {
        return {};
    }
    const auto len = static_cast<std::uint32_t>(payload.size());
    QByteArray framed;
    framed.resize(4 + payload.size());
    qToLittleEndian<std::uint32_t>(len, reinterpret_cast<uchar*>(framed.data()));
    if (!payload.isEmpty()) {
        std::memcpy(framed.data() + 4, payload.constData(),
                    static_cast<std::size_t>(payload.size()));
    }
    return framed;
}

bool SingleInstanceService::probeActiveServer() const {
    QLocalSocket probe;
    probe.connectToServer(m_socketPath, QIODevice::WriteOnly);
    if (probe.waitForConnected(kIpcTimeoutMs)) {
        probe.disconnectFromServer();
        if (probe.state() != QLocalSocket::UnconnectedState) {
            probe.waitForDisconnected(200);
        }
        return true;
    }
    return false;
}

bool SingleInstanceService::startListening() {
    if (m_isListening) {
        return true;
    }

    const QFileInfo sockInfo(m_socketPath);
    if (!QDir().mkpath(sockInfo.absolutePath())) {
        qCWarning(lcUi) << "Failed to create IPC socket directory:" << sockInfo.absolutePath();
        return false;
    }

    const QByteArray lockPath = QFile::encodeName(m_socketPath + QStringLiteral(".lock"));
    int fd = -1;
    do {
        fd = ::open(lockPath.constData(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        const int openErr = errno;
        qCWarning(lcUi) << "Failed to open IPC lock file:" << lockPath << "errno=" << openErr;
        return false;
    }

    int rc = 0;
    do {
        rc = ::flock(fd, LOCK_EX | LOCK_NB);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        const int lockErr = errno;
        if (lockErr == EWOULDBLOCK || lockErr == EAGAIN) {
            qCInfo(lcUi) << "Active primary instance already holds IPC lock for" << m_socketPath;
        } else {
            qCWarning(lcUi) << "Failed to lock IPC lock file:" << lockPath << "errno=" << lockErr;
        }
        ::close(fd);
        return false;
    }
    m_lockFd = fd;

    if (QFileInfo::exists(m_socketPath)) {
        if (probeActiveServer()) {
            qCInfo(lcUi) << "Active primary instance already listening on" << m_socketPath;
            ::close(m_lockFd);
            m_lockFd = -1;
            return false;
        }
        qCInfo(lcUi) << "Removing stale IPC socket at" << m_socketPath;
        QLocalServer::removeServer(m_socketPath);
    }

    m_server = std::make_unique<QLocalServer>();
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server.get(), &QLocalServer::newConnection, this,
            &SingleInstanceService::onNewConnection);

    if (m_server->listen(m_socketPath)) {
        m_isListening = true;
        qCInfo(lcUi) << "Single-instance IPC listening on" << m_socketPath;
        return true;
    }

    qCWarning(lcUi) << "IPC listen failed:" << m_server->errorString();
    m_server.reset();
    ::close(m_lockFd);
    m_lockFd = -1;
    return false;
}

void SingleInstanceService::stopListening() {
    const bool shouldRemove = m_isListening;
    m_isListening = false;
    if (m_server) {
        m_server->close();
        m_server.reset();
    }
    if (shouldRemove) {
        QLocalServer::removeServer(m_socketPath);
    }
    if (m_lockFd >= 0) {
        ::close(m_lockFd);
        m_lockFd = -1;
    }
}

bool SingleInstanceService::sendRawFrame(const QByteArray& framedPayload) {
    QLocalSocket socket;
    const QString lockFilePath = m_socketPath + QStringLiteral(".lock");
    bool connected = false;
    constexpr int kMaxConnectRetries = 8;
    constexpr unsigned long kRetrySleepMs = 20;

    for (int attempt = 0; attempt <= kMaxConnectRetries; ++attempt) {
        socket.connectToServer(m_socketPath, QIODevice::WriteOnly);
        if (socket.waitForConnected(kIpcTimeoutMs)) {
            connected = true;
            break;
        }

        const QLocalSocket::LocalSocketError err = socket.error();
        const bool retryable = (err == QLocalSocket::ServerNotFoundError ||
                                err == QLocalSocket::ConnectionRefusedError);
        if (!retryable || attempt == kMaxConnectRetries || !QFileInfo::exists(lockFilePath)) {
            break;
        }
        socket.abort();
        QThread::msleep(kRetrySleepMs);
    }

    if (!connected) {
        return false;
    }

    qint64 writtenTotal = 0;
    while (writtenTotal < framedPayload.size()) {
        const qint64 written = socket.write(framedPayload.constData() + writtenTotal,
                                            framedPayload.size() - writtenTotal);
        if (written < 0) {
            return false;
        }
        writtenTotal += written;
        if (socket.bytesToWrite() > 0 && !socket.waitForBytesWritten(kIpcTimeoutMs)) {
            return false;
        }
    }

    socket.flush();
    if (socket.bytesToWrite() > 0) {
        socket.waitForBytesWritten(kIpcTimeoutMs);
    }
    socket.disconnectFromServer();
    if (socket.state() != QLocalSocket::UnconnectedState) {
        socket.waitForDisconnected(500);
    }
    return true;
}

bool SingleInstanceService::tryForwardOpenFiles(const QStringList& rawPaths,
                                                const QString& activationToken) {
    QJsonObject obj;
    obj.insert(QStringLiteral("command"), QStringLiteral("openFiles"));

    QJsonArray pathArray;
    const QStringList canonical = canonicalizePaths(rawPaths);
    for (const QString& path : canonical) {
        pathArray.append(path);
    }
    obj.insert(QStringLiteral("paths"), pathArray);

    const QString token =
        activationToken.isEmpty() ? qEnvironmentVariable("XDG_ACTIVATION_TOKEN") : activationToken;
    if (!token.isEmpty()) {
        obj.insert(QStringLiteral("activationToken"), token);
    }

    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    const QByteArray framed = frameMessage(payload);
    if (framed.isEmpty()) {
        qCWarning(lcUi) << "IPC openFiles payload exceeded 1 MiB limit";
        return false;
    }

    return sendRawFrame(framed);
}

void SingleInstanceService::onNewConnection() {
    while (m_server && m_server->hasPendingConnections()) {
        QLocalSocket* client = m_server->nextPendingConnection();
        if (!client) {
            continue;
        }
        auto buffer = std::make_shared<QByteArray>();
        connect(client, &QLocalSocket::readyRead, this,
                [this, client, buffer]() { handleClientData(client, *buffer); });
        connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
    }
}

void SingleInstanceService::handleClientData(QLocalSocket* socket, QByteArray& buffer) {
    if (!socket) {
        return;
    }
    const QByteArray chunk = socket->readAll();
    if (static_cast<std::uint64_t>(buffer.size()) + static_cast<std::uint64_t>(chunk.size()) >
        static_cast<std::uint64_t>(kMaxMessageBytes) + 4u) {
        qCWarning(lcUi) << "Rejecting IPC client: frame exceeded 1 MiB cap";
        socket->abort();
        return;
    }
    buffer.append(chunk);

    while (buffer.size() >= 4) {
        const std::uint32_t msgLen =
            qFromLittleEndian<std::uint32_t>(reinterpret_cast<const uchar*>(buffer.constData()));
        if (msgLen > kMaxMessageBytes) {
            qCWarning(lcUi) << "Rejecting IPC frame with invalid length:" << msgLen;
            socket->abort();
            return;
        }
        if (buffer.size() < 4 + static_cast<qsizetype>(msgLen)) {
            return; // Wait for more bytes
        }
        const QByteArray payload = buffer.mid(4, static_cast<qsizetype>(msgLen));
        buffer.remove(0, 4 + static_cast<qsizetype>(msgLen));
        dispatchJsonMessage(payload);
    }
}

void SingleInstanceService::dispatchJsonMessage(const QByteArray& payload) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        qCWarning(lcUi) << "Ignoring malformed IPC JSON:" << parseError.errorString();
        return;
    }

    const QJsonObject obj = doc.object();
    const QString command = obj.value(QStringLiteral("command")).toString();
    if (command != QStringLiteral("openFiles")) {
        qCWarning(lcUi) << "Ignoring unknown IPC command:" << command;
        return;
    }

    QStringList paths;
    const QJsonValue pathsVal = obj.value(QStringLiteral("paths"));
    if (pathsVal.isArray()) {
        const QJsonArray arr = pathsVal.toArray();
        paths.reserve(arr.size());
        for (const QJsonValue& item : arr) {
            if (item.isString()) {
                paths.append(item.toString());
            }
        }
    }

    const QString activationToken = obj.value(QStringLiteral("activationToken")).toString();
    emit openFilesRequested(paths, activationToken);
}

} // namespace qlogg::app
