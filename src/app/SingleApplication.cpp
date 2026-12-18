#include "SingleApplication.h"
#include <QCryptographicHash>
#include <QDebug>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>
#include <vector>
#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// sddl.h must follow windows.h
#include <sddl.h>
#else
#include <unistd.h>
#endif

namespace
{
constexpr qint64 kMaxIpcMessageBytes = 16 * 1024;
constexpr int kClientReadTimeoutMs = 2000;

QString currentUserScopeId()
{
    QString rawIdentity;
#if defined(Q_OS_WIN)
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        if (size > 0)
        {
            std::vector<BYTE> buffer(size);
            if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size))
            {
                const auto *tokenUser = reinterpret_cast<const TOKEN_USER *>(buffer.data());
                LPWSTR sidStr = nullptr;
                if (tokenUser && tokenUser->User.Sid && ConvertSidToStringSidW(tokenUser->User.Sid, &sidStr))
                {
                    rawIdentity = QString::fromWCharArray(sidStr);
                    LocalFree(sidStr);
                }
            }
        }
        CloseHandle(token);
    }
    if (rawIdentity.isEmpty())
    {
        rawIdentity = qEnvironmentVariable("USERDOMAIN") + QLatin1Char('\\') + qEnvironmentVariable("USERNAME");
    }
#else
    rawIdentity = QStringLiteral("uid:%1").arg(static_cast<qulonglong>(::geteuid()));
#endif
    return QString::fromLatin1(
        QCryptographicHash::hash(rawIdentity.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
}

QString scopedServerName(const QString &baseName)
{
    const QString base =
        baseName.trimmed().isEmpty() ? QStringLiteral("datasafebox-qt-client-single-instance") : baseName.trimmed();
    return base + QLatin1Char('-') + currentUserScopeId();
}
} // namespace

SingleApplication::SingleApplication(int &argc, char **argv, const QString &serverName)
    : QApplication(argc, argv), m_isRunning(false), m_localServer(nullptr)
{
    // Scope the IPC endpoint per OS user so other local users on a shared host cannot
    // hijack the socket/pipe to steal OAuth callbacks or block startup.
    m_serverName = scopedServerName(serverName);
    initLocalConnection();
}

void SingleApplication::initLocalConnection()
{
    m_isRunning = false;
    QLocalSocket socket;
    socket.connectToServer(m_serverName);
    if (socket.waitForConnected(500))
    {
        m_isRunning = true; // Another instance is running
        return;
    }

    // No other instance, start server
    m_localServer = new QLocalServer(this);
    m_localServer->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_localServer, &QLocalServer::newConnection, this, &SingleApplication::newLocalConnection);

    // Cleanup previous crash
    QLocalServer::removeServer(m_serverName);

    if (!m_localServer->listen(m_serverName))
    {
        if (m_localServer->serverError() == QAbstractSocket::AddressInUseError)
        {
            m_isRunning = true;
        }
    }
}

void SingleApplication::releaseSingleInstance()
{
    if (m_localServer)
    {
        m_localServer->close();
        QLocalServer::removeServer(m_serverName);
    }
}

bool SingleApplication::sendMessage(const QString &message)
{
    if (!m_isRunning)
        return false;
    const QByteArray payload = message.toUtf8();
    if (payload.size() > kMaxIpcMessageBytes)
    {
        qWarning() << "[SingleApplication] refusing oversized IPC message:" << payload.size();
        return false;
    }
    QLocalSocket socket;
    socket.connectToServer(m_serverName);
    if (socket.waitForConnected(500))
    {
        socket.write(payload);
        socket.waitForBytesWritten(1000);
        socket.disconnectFromServer();
        return true;
    }
    return false;
}

void SingleApplication::newLocalConnection()
{
    QLocalSocket *socket = m_localServer->nextPendingConnection();
    if (!socket)
        return;

    QPointer<QLocalSocket> guardedSocket(socket);
    QTimer::singleShot(kClientReadTimeoutMs, this, [guardedSocket]() {
        if (guardedSocket)
        {
            guardedSocket->abort();
            guardedSocket->deleteLater();
        }
    });

    connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QLocalSocket::readyRead, this, [this, socket]() {
        const QByteArray data = socket->read(kMaxIpcMessageBytes + 1);
        if (data.size() > kMaxIpcMessageBytes)
        {
            qWarning() << "[SingleApplication] dropped oversized IPC message";
            socket->abort();
            socket->deleteLater();
            return;
        }
        const QString message = QString::fromUtf8(data);
        emit messageReceived(message);
        socket->disconnectFromServer();
        socket->deleteLater();
    });
}
