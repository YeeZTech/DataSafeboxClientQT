#include "FileTransferBridge.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QRegularExpression>
#include <atomic>
#ifndef Q_OS_WIN
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "AppConfig.h"
#include "dscc/transfer/file_transfer.h"

namespace
{
bool isAllowedSealedFileName(const QString &fileName)
{
    const QString trimmed = fileName.trimmed();
    return trimmed.size() > 7 && trimmed.endsWith(QStringLiteral(".sealed"), Qt::CaseInsensitive);
}

bool isValidRoomCode(const QString &roomCode)
{
    static const QRegularExpression kRoomCodeRe(QStringLiteral("^[0-9A-Za-z_-]{4,32}$"));
    return kRoomCodeRe.match(roomCode).hasMatch();
}

bool isRegularNonSymlinkFile(const QString &path)
{
    const QFileInfo info(path);
    if (info.isSymLink() || !info.exists() || !info.isFile())
    {
        return false;
    }
#ifndef Q_OS_WIN
    const QByteArray encoded = QFile::encodeName(path);
    const int fd = ::open(encoded.constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
    {
        return false;
    }
    struct stat st{};
    const bool isReg = (::fstat(fd, &st) == 0) && S_ISREG(st.st_mode);
    ::close(fd);
    return isReg;
#else
    return true;
#endif
}

#ifdef Q_OS_LINUX
bool isPathInsideMountedSecurityDomain(const QString &path)
{
    const QFileInfo info(path);
    const QString resolved =
        QDir::cleanPath(info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath());
    if (resolved.isEmpty())
    {
        return false;
    }

    QFile mountsFile(QStringLiteral("/proc/self/mounts"));
    if (!mountsFile.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        return false;
    }

    while (!mountsFile.atEnd())
    {
        const QByteArray line = mountsFile.readLine();
        const QList<QByteArray> parts = line.split(' ');
        if (parts.size() < 2)
        {
            continue;
        }
        const QString device = QString::fromUtf8(parts.at(0));
        QString mountPoint = QString::fromUtf8(parts.at(1));
        mountPoint.replace(QStringLiteral("\\040"), QStringLiteral(" "));
        const QString cleanMount = QDir::cleanPath(mountPoint);
        if (device.startsWith(QStringLiteral("/dev/mapper/")) && cleanMount.startsWith(QStringLiteral("/mnt/")))
        {
            const QString prefix = cleanMount.endsWith(QLatin1Char('/')) ? cleanMount : (cleanMount + QLatin1Char('/'));
            if (resolved == cleanMount || resolved.startsWith(prefix))
            {
                return true;
            }
        }
    }
    return false;
}
#endif
} // namespace

FileTransferBridge::FileTransferBridge(QObject *parent) : QObject(parent)
{
}

FileTransferBridge::~FileTransferBridge()
{
    cancel();
    joinWorker();
}

bool FileTransferBridge::isAvailable() const
{
    return !QString::fromLatin1(AppCfg::currentProfile().transferSignalUrl).trimmed().isEmpty();
}

bool FileTransferBridge::isBusy() const
{
    return m_busy;
}

void FileTransferBridge::joinWorker()
{
    if (m_worker.joinable())
    {
        m_worker.join();
    }
}

void FileTransferBridge::sendFile(const QString &filePath)
{
    if (m_busy)
    {
        emit transferFailed(tr("A file transfer is already in progress."));
        return;
    }

    const QString signalUrl = QString::fromLatin1(AppCfg::currentProfile().transferSignalUrl).trimmed();
    if (signalUrl.isEmpty())
    {
        emit transferFailed(tr("File transfer is not configured for this server."));
        return;
    }

    const QString trimmedPath = filePath.trimmed();
    const QFileInfo info(trimmedPath);
    if (!isRegularNonSymlinkFile(trimmedPath))
    {
        emit transferFailed(tr("File not found: %1").arg(info.fileName()));
        return;
    }

    if (!isAllowedSealedFileName(info.fileName()))
    {
        emit transferFailed(tr("Only .sealed encrypted files can be transferred."));
        return;
    }

#ifdef Q_OS_LINUX
    if (isPathInsideMountedSecurityDomain(trimmedPath))
    {
        emit transferFailed(tr("Files inside a security domain cannot be transferred directly."));
        return;
    }
#endif

    // 上一次传输的线程可能刚跑完还没回收，这里先 join 再起新的。
    joinWorker();

    dscc::transfer::Config config;
    config.signaling_url = signalUrl.toStdString();
    // 测试与正式环境的信令服务均使用正式 HTTPS 域名，始终启用完整 TLS 证书校验。
    config.tls_insecure = false;

    m_transfer = std::make_unique<dscc::transfer::FileTransfer>(config);
    m_busy = true;

    auto invalidRoomCode = std::make_shared<std::atomic<bool>>(false);

    // 回调在 libdatachannel 的内部线程上触发，一律用队列连接投递回 GUI 线程，
    // 信号因此永远在主线程发出，QML 端不需要额外考虑线程。
    dscc::transfer::Callbacks callbacks;
    callbacks.on_room_code = [this, invalidRoomCode](const std::string &code) {
        const QString roomCode = QString::fromStdString(code).trimmed();
        if (!isValidRoomCode(roomCode))
        {
            qWarning().noquote() << QStringLiteral("[FileTransferBridge] rejected malformed room code from server");
            invalidRoomCode->store(true);
            cancel();
            return;
        }
        QMetaObject::invokeMethod(this, [this, roomCode]() { emit roomCodeReady(roomCode); }, Qt::QueuedConnection);
    };
    callbacks.on_stage = [this](dscc::transfer::Stage stage) {
        const QString text = QString::fromUtf8(dscc::transfer::StageText(stage));
        QMetaObject::invokeMethod(this, [this, text]() { emit stageChanged(text); }, Qt::QueuedConnection);
    };
    callbacks.on_progress = [this](std::uint64_t processed, std::uint64_t total) {
        QMetaObject::invokeMethod(
            this,
            [this, processed, total]() {
                emit transferProgress(static_cast<quint64>(processed), static_cast<quint64>(total));
            },
            Qt::QueuedConnection);
    };

    const std::string localPath = trimmedPath.toStdString();
    m_worker = std::thread([this, localPath, callbacks, trimmedPath, invalidRoomCode]() {
        const dscc::transfer::Result result = m_transfer->SendFile(localPath, callbacks);
        QMetaObject::invokeMethod(
            this,
            [this, result, trimmedPath, invalidRoomCode]() {
                m_busy = false;
                if (invalidRoomCode->load())
                {
                    emit transferFailed(tr("Received invalid pickup code from signaling server."));
                }
                else if (result.ok)
                {
                    emit transferSucceeded(trimmedPath, static_cast<quint64>(result.bytes));
                }
                else
                {
                    emit transferFailed(QString::fromStdString(result.error));
                }
            },
            Qt::QueuedConnection);
    });
}

void FileTransferBridge::cancel()
{
    if (m_transfer)
    {
        // Cancel 是线程安全的：它唤醒工作线程里阻塞的 SendFile，后者随即以
        // 失败返回，走上面的收尾逻辑。
        m_transfer->Cancel();
    }
}
