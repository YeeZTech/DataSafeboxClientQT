#include "SentryBridge.h"
#include "sentry.h"
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMap>
#include <QMetaObject>
#include <QMutex>
#include <QPointer>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QStringList>
#include <QSysInfo>
#include <QThread>
#include <QTimeZone>
#include <QUuid>
#include <algorithm>
#include <cstdint>

// Sentry's device/app contexts want details Qt has no portable API for (physical memory,
// boot time, CPU model, process working set), so they come from the platform SDKs.
#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h must follow windows.h
#include <psapi.h>
#elif defined(Q_OS_MACOS)
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

namespace
{
sentry_value_t qVariantToSentryValue(const QVariant &value)
{
    switch (value.typeId())
    {
    case QMetaType::Bool:
        return sentry_value_new_bool(value.toBool() ? 1 : 0);
    case QMetaType::Double:
    case QMetaType::Float:
        return sentry_value_new_double(value.toDouble());
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong: {
        // Numbers must stay numbers: Sentry renders e.g. device.memory_size as "15.4 GiB"
        // only if it is numeric. Byte counts overflow int32, and a double holds integers
        // exactly up to 2^53 — far beyond any value reported here.
        const qlonglong asInt = value.toLongLong();
        if (asInt >= INT32_MIN && asInt <= INT32_MAX)
        {
            return sentry_value_new_int32(static_cast<int32_t>(asInt));
        }
        return sentry_value_new_double(static_cast<double>(asInt));
    }
    default:
        return sentry_value_new_string(value.toString().toUtf8().constData());
    }
}

sentry_value_t qVariantMapToSentryObject(const QVariantMap &map)
{
    sentry_value_t object = sentry_value_new_object();
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
    {
        sentry_value_set_by_key(object, it.key().toUtf8().constData(), qVariantToSentryValue(it.value()));
    }
    return object;
}

// Invariant halves of the app/device contexts, captured once at startup. sentry_set_context
// replaces a context wholesale, so a refresh has to re-send these alongside the fresh values.
QVariantMap g_staticDeviceContext;
QString g_appVersion;
QString g_appStartTime;

// Mirror of SDK metadata needed when serializing User Feedback envelopes directly.
// sentry-native 0.11.2's sentry_capture_feedback() drops scope data and has no attachment
// hint API, so building the standard Sentry Feedback v2 envelope keeps attachment uploads
// working identically across sentry-native 0.11 (Windows) and 0.17+ (macOS).
struct FeedbackMetadata
{
    bool initialized = false;
    QString dsn;
    QString release;
    QString environment;
    QString userId;
    QString userName;
    QString userEmail;
    QMap<QString, QString> tags;
    QMap<QString, QVariantMap> contexts;
};

QMutex g_feedbackMutex;
FeedbackMetadata g_feedbackMeta;

// sentry-native caps a single envelope at SENTRY_MAX_ENVELOPE_ITEMS (10); reserve 1 slot
// for the feedback item and bound each log attachment to 2 MiB (matching dianshu client).
constexpr int kMaxFeedbackAttachments = 8;
constexpr qint64 kMaxLogAttachmentBytes = 2 * 1024 * 1024;

QString attachmentContentType(const QString &fileName)
{
    const QString ext = QFileInfo(fileName).suffix().toLower();
    if (ext == QLatin1String("log") || ext == QLatin1String("txt"))
    {
        return QStringLiteral("text/plain");
    }
    if (ext == QLatin1String("json"))
    {
        return QStringLiteral("application/json");
    }
    return QStringLiteral("application/octet-stream");
}

bool isTextAttachment(const QString &contentType)
{
    return contentType == QLatin1String("text/plain") || contentType == QLatin1String("application/json");
}

QString sanitizeFilenamePrefix(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
    {
        return QStringLiteral("unknown");
    }
    static const QRegularExpression kUnsafeChars(QStringLiteral("[^A-Za-z0-9._-]"));
    QString sanitized = trimmed;
    sanitized.replace(kUnsafeChars, QStringLiteral("_"));
    return sanitized.isEmpty() ? QStringLiteral("unknown") : sanitized;
}

QStringList collectFeedbackLogFiles(const QString &logsDir, const QString &extraLogFile)
{
    QList<QFileInfo> candidates;
    QSet<QString> seenPaths;

    auto addCandidate = [&candidates, &seenPaths](const QFileInfo &info) {
        if (!info.exists() || !info.isFile() || info.isSymLink() || info.size() <= 0)
        {
            return;
        }
        const QString normalized = QDir::cleanPath(info.absoluteFilePath());
#ifdef Q_OS_WIN
        const QString key = normalized.toLower();
#else
        const QString key = normalized;
#endif
        if (seenPaths.contains(key))
        {
            return;
        }
        seenPaths.insert(key);
        candidates.append(info);
    };

    if (!logsDir.isEmpty())
    {
        QDir dir(logsDir);
        if (dir.exists())
        {
            const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoSymLinks);
            for (const QFileInfo &entry : entries)
            {
                addCandidate(entry);
            }
        }
    }

    if (!extraLogFile.isEmpty())
    {
        addCandidate(QFileInfo(extraLogFile));
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() > b.lastModified(); });

    QStringList paths;
    const int limit = qMin(static_cast<int>(candidates.size()), kMaxFeedbackAttachments);
    paths.reserve(limit);
    for (int i = 0; i < limit; ++i)
    {
        paths.append(candidates.at(i).absoluteFilePath());
    }
    return paths;
}

struct PreparedAttachment
{
    QString filename;
    QString contentType;
    QByteArray data;
};

QByteArray readLogAttachmentBytes(const QString &filePath, const QString &contentType)
{
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile() || info.isSymLink() || info.size() <= 0)
    {
        return {};
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
    {
        return {};
    }

    static const QByteArray kTruncatedBanner("[... log truncated, showing tail ...]\n");
    const qint64 totalSize = file.size();
    const bool truncated = totalSize > kMaxLogAttachmentBytes;
    QByteArray bytes;
    if (truncated)
    {
        const qint64 tailLimit =
            isTextAttachment(contentType) ? (kMaxLogAttachmentBytes - kTruncatedBanner.size()) : kMaxLogAttachmentBytes;
        file.seek(qMax<qint64>(0, totalSize - tailLimit));
        bytes = file.read(tailLimit);
        if (isTextAttachment(contentType))
        {
            // Advance past a potentially partial UTF-8 line so the snippet starts cleanly.
            const qsizetype firstNewline = bytes.indexOf('\n');
            if (firstNewline >= 0 && firstNewline < qMin<qsizetype>(bytes.size(), 4096))
            {
                bytes.remove(0, firstNewline + 1);
            }
            bytes.prepend(kTruncatedBanner);
        }
    }
    else
    {
        bytes = file.readAll();
    }

    if (bytes.isEmpty())
    {
        return {};
    }

    if (isTextAttachment(contentType))
    {
        const QString redacted = SentryBridge::redactText(QString::fromUtf8(bytes));
        bytes = redacted.toUtf8();
        if (bytes.size() > kMaxLogAttachmentBytes)
        {
            bytes.truncate(kMaxLogAttachmentBytes);
        }
    }
    return bytes;
}

QByteArray buildFeedbackEnvelopeBytes(const FeedbackMetadata &meta, const QString &message,
                                      const QList<PreparedAttachment> &attachments)
{
    const QString eventId = QUuid::createUuid().toString(QUuid::Id128);
    const QString sentAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);

    QJsonObject sdkObj;
    sdkObj.insert(QStringLiteral("name"), QStringLiteral("sentry.native"));
#ifdef SENTRY_SDK_VERSION
    sdkObj.insert(QStringLiteral("version"), QStringLiteral(SENTRY_SDK_VERSION));
#else
    sdkObj.insert(QStringLiteral("version"), QStringLiteral("unknown"));
#endif

    QJsonObject envelopeHeader;
    envelopeHeader.insert(QStringLiteral("event_id"), eventId);
    envelopeHeader.insert(QStringLiteral("sent_at"), sentAt);
    envelopeHeader.insert(QStringLiteral("sdk"), sdkObj);
    if (!meta.dsn.isEmpty())
    {
        envelopeHeader.insert(QStringLiteral("dsn"), meta.dsn);
    }

    QJsonObject feedbackContext;
    feedbackContext.insert(QStringLiteral("message"), QStringLiteral("【问题反馈】%1").arg(message));
    const QString displayName = !meta.userName.isEmpty() ? meta.userName : QStringLiteral("用户反馈");
    feedbackContext.insert(QStringLiteral("name"), displayName);
    if (!meta.userEmail.isEmpty())
    {
        feedbackContext.insert(QStringLiteral("contact_email"), meta.userEmail);
    }

    QJsonObject contexts;
    for (auto it = meta.contexts.constBegin(); it != meta.contexts.constEnd(); ++it)
    {
        contexts.insert(it.key(), QJsonObject::fromVariantMap(it.value()));
    }
    if (!contexts.contains(QStringLiteral("os")))
    {
        QJsonObject osObj;
        osObj.insert(QStringLiteral("name"), QSysInfo::productType());
        osObj.insert(QStringLiteral("version"), QSysInfo::productVersion());
        osObj.insert(QStringLiteral("kernel_version"), QSysInfo::kernelVersion());
        contexts.insert(QStringLiteral("os"), osObj);
    }
    contexts.insert(QStringLiteral("feedback"), feedbackContext);

    QJsonObject feedbackEvent;
    feedbackEvent.insert(QStringLiteral("event_id"), eventId);
    feedbackEvent.insert(QStringLiteral("timestamp"), sentAt);
    feedbackEvent.insert(QStringLiteral("level"), QStringLiteral("info"));
    feedbackEvent.insert(QStringLiteral("platform"), QStringLiteral("native"));
    feedbackEvent.insert(QStringLiteral("type"), QStringLiteral("feedback"));
    if (!meta.release.isEmpty())
    {
        feedbackEvent.insert(QStringLiteral("release"), meta.release);
    }
    if (!meta.environment.isEmpty())
    {
        feedbackEvent.insert(QStringLiteral("environment"), meta.environment);
    }
    if (!meta.userId.isEmpty() || !meta.userName.isEmpty() || !meta.userEmail.isEmpty())
    {
        QJsonObject userObj;
        if (!meta.userId.isEmpty())
        {
            userObj.insert(QStringLiteral("id"), meta.userId);
        }
        if (!meta.userName.isEmpty())
        {
            userObj.insert(QStringLiteral("username"), meta.userName);
        }
        if (!meta.userEmail.isEmpty())
        {
            userObj.insert(QStringLiteral("email"), meta.userEmail);
        }
        feedbackEvent.insert(QStringLiteral("user"), userObj);
    }
    if (!meta.tags.isEmpty())
    {
        QJsonObject tagsObj;
        for (auto it = meta.tags.constBegin(); it != meta.tags.constEnd(); ++it)
        {
            tagsObj.insert(it.key(), it.value());
        }
        feedbackEvent.insert(QStringLiteral("tags"), tagsObj);
    }
    feedbackEvent.insert(QStringLiteral("contexts"), contexts);

    const QByteArray feedbackPayload = QJsonDocument(feedbackEvent).toJson(QJsonDocument::Compact);
    QJsonObject feedbackItemHeader;
    feedbackItemHeader.insert(QStringLiteral("type"), QStringLiteral("feedback"));
    feedbackItemHeader.insert(QStringLiteral("length"), static_cast<qint64>(feedbackPayload.size()));

    QByteArray raw;
    raw.append(QJsonDocument(envelopeHeader).toJson(QJsonDocument::Compact));
    raw.append('\n');
    raw.append(QJsonDocument(feedbackItemHeader).toJson(QJsonDocument::Compact));
    raw.append('\n');
    raw.append(feedbackPayload);
    raw.append('\n');

    for (const PreparedAttachment &att : attachments)
    {
        QJsonObject attHeader;
        attHeader.insert(QStringLiteral("type"), QStringLiteral("attachment"));
        attHeader.insert(QStringLiteral("length"), static_cast<qint64>(att.data.size()));
        attHeader.insert(QStringLiteral("filename"), att.filename);
        attHeader.insert(QStringLiteral("content_type"), att.contentType);

        raw.append(QJsonDocument(attHeader).toJson(QJsonDocument::Compact));
        raw.append('\n');
        raw.append(att.data);
        raw.append('\n');
    }

    return raw;
}

// Physical RAM: {total bytes, free bytes}. Zeroes mean "unavailable" and are dropped.
struct MemoryInfo
{
    qint64 total = 0;
    qint64 free = 0;
};

MemoryInfo systemMemory()
{
    MemoryInfo info;
#if defined(Q_OS_WIN)
    MEMORYSTATUSEX status;
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status))
    {
        info.total = static_cast<qint64>(status.ullTotalPhys);
        info.free = static_cast<qint64>(status.ullAvailPhys);
    }
#elif defined(Q_OS_MACOS)
    int64_t memSize = 0;
    size_t memSizeLen = sizeof(memSize);
    if (sysctlbyname("hw.memsize", &memSize, &memSizeLen, nullptr, 0) == 0)
    {
        info.total = static_cast<qint64>(memSize);
    }

    vm_size_t pageSize = 0;
    vm_statistics64_data_t vmStat;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_page_size(mach_host_self(), &pageSize) == KERN_SUCCESS &&
        host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vmStat), &count) ==
            KERN_SUCCESS)
    {
        info.free = static_cast<qint64>(vmStat.free_count) * static_cast<qint64>(pageSize);
    }
#endif
    return info;
}

// Resident set of this process, in bytes (0 when unavailable).
qint64 processMemoryUsage()
{
#if defined(Q_OS_WIN)
    PROCESS_MEMORY_COUNTERS counters;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
    {
        return static_cast<qint64>(counters.WorkingSetSize);
    }
#elif defined(Q_OS_MACOS)
    mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
    {
        return static_cast<qint64>(info.resident_size);
    }
#endif
    return 0;
}

// System boot time as ISO-8601 UTC (empty when unavailable).
QString bootTimeIso()
{
#if defined(Q_OS_WIN)
    return QDateTime::currentDateTimeUtc().addMSecs(-static_cast<qint64>(GetTickCount64())).toString(Qt::ISODate);
#elif defined(Q_OS_MACOS)
    struct timeval bootTime;
    size_t len = sizeof(bootTime);
    int mib[2] = {CTL_KERN, KERN_BOOTTIME};
    if (sysctl(mib, 2, &bootTime, &len, nullptr, 0) == 0)
    {
        return QDateTime::fromSecsSinceEpoch(bootTime.tv_sec, QTimeZone::UTC).toString(Qt::ISODate);
    }
    return QString();
#else
    return QString();
#endif
}

// Marketing name of the CPU, e.g. "AMD Ryzen 7 5800H with Radeon Graphics".
QString cpuDescription()
{
#if defined(Q_OS_WIN)
    QSettings cpuKey(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
                     QSettings::NativeFormat);
    return cpuKey.value(QStringLiteral("ProcessorNameString")).toString().trimmed();
#elif defined(Q_OS_MACOS)
    char brand[256] = {0};
    size_t brandLen = sizeof(brand);
    if (sysctlbyname("machdep.cpu.brand_string", brand, &brandLen, nullptr, 0) == 0)
    {
        return QString::fromUtf8(brand).trimmed();
    }
    return QString();
#else
    return QString();
#endif
}

// Nominal CPU clock in MHz (0 when unavailable).
int cpuFrequencyMhz()
{
#if defined(Q_OS_WIN)
    QSettings cpuKey(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
                     QSettings::NativeFormat);
    return cpuKey.value(QStringLiteral("~MHz")).toInt();
#else
    return 0;
#endif
}

// Sentry structured Logs are a separate stream from breadcrumbs/events: they show up in
// the project's Logs explorer (and trace-correlated on an event's detail page) regardless
// of whether anything ever crashes, so every breadcrumb/error we report also becomes one.
void emitLog(const QString &level, const QString &message)
{
    // Debug-level output is deliberately not streamed: qDebug() still runs through the
    // message handler in release builds (QT_NO_DEBUG_OUTPUT is not set), and Qt apps are
    // chatty enough that forwarding it would dominate log ingest for little diagnostic
    // value. It remains available as a breadcrumb on the events that matter.
    if (level == QStringLiteral("debug"))
    {
        return;
    }

    const QByteArray utf8 = message.toUtf8();
    if (level == QStringLiteral("fatal"))
    {
        sentry_log_fatal("%s", utf8.constData());
    }
    else if (level == QStringLiteral("error"))
    {
        sentry_log_error("%s", utf8.constData());
    }
    else if (level == QStringLiteral("warning"))
    {
        sentry_log_warn("%s", utf8.constData());
    }
    else
    {
        sentry_log_info("%s", utf8.constData());
    }
}

bool isSensitiveKeyName(const QString &key)
{
    const QString lower = key.trimmed().toLower();
    if (lower.isEmpty())
    {
        return false;
    }

    // Preserve purely non-secret diagnostic counters/flags/hashes (e.g. accessTokenLength,
    // bridgePriKeyEmpty, pubKeyHash).
    static const QStringList kNonSecretSuffixes = {
        QStringLiteral("length"), QStringLiteral("_len"),    QStringLiteral("empty"), QStringLiteral("count"),
        QStringLiteral("hash"),   QStringLiteral("present"), QStringLiteral("exists")};
    for (const QString &suffix : kNonSecretSuffixes)
    {
        if (lower.endsWith(suffix))
        {
            return false;
        }
    }

    static const QStringList kSensitiveFragments = {
        QStringLiteral("token"),         QStringLiteral("jwt"),         QStringLiteral("password"),
        QStringLiteral("passwd"),        QStringLiteral("secret"),      QStringLiteral("prikey"),
        QStringLiteral("pri_key"),       QStringLiteral("privatekey"),  QStringLiteral("private_key"),
        QStringLiteral("plaintext"),     QStringLiteral("approvesign"), QStringLiteral("approve_sign"),
        QStringLiteral("authorization"), QStringLiteral("cookie"),      QStringLiteral("credential"),
        QStringLiteral("passphrase"),    QStringLiteral("skey"),        QStringLiteral("session_id"),
        QStringLiteral("sessionid")};
    for (const QString &fragment : kSensitiveFragments)
    {
        if (lower.contains(fragment))
        {
            return true;
        }
    }
    return false;
}

QVariant redactVariant(const QVariant &value);

QVariantList redactVariantList(const QVariantList &list)
{
    QVariantList result;
    result.reserve(list.size());
    for (const QVariant &item : list)
    {
        result.append(redactVariant(item));
    }
    return result;
}

QVariant redactVariant(const QVariant &value)
{
    if (value.typeId() == QMetaType::QVariantMap)
    {
        return SentryBridge::redactMap(value.toMap());
    }
    if (value.typeId() == QMetaType::QVariantList)
    {
        return redactVariantList(value.toList());
    }
    if (value.typeId() == QMetaType::QString)
    {
        return SentryBridge::redactText(value.toString());
    }
    return value;
}
} // namespace

SentryBridge::SentryBridge(QObject *parent) : QObject(parent)
{
}

void SentryBridge::setInitialized(bool initialized)
{
    QMutexLocker locker(&g_feedbackMutex);
    g_feedbackMeta.initialized = initialized;
}

bool SentryBridge::isInitialized()
{
    QMutexLocker locker(&g_feedbackMutex);
    return g_feedbackMeta.initialized;
}

void SentryBridge::configureFeedback(const QString &dsn, const QString &release, const QString &environment)
{
    QMutexLocker locker(&g_feedbackMutex);
    g_feedbackMeta.dsn = dsn;
    g_feedbackMeta.release = release;
    g_feedbackMeta.environment = environment;
}

void SentryBridge::setLogSources(const QString &logsDir, const QString &extraLogFile)
{
    m_logsDir = logsDir;
    m_extraLogFile = extraLogFile;
}

bool SentryBridge::captureFeedback(const QString &message, const QStringList &logFilePaths)
{
    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty())
    {
        return false;
    }

    FeedbackMetadata metaSnapshot;
    {
        QMutexLocker locker(&g_feedbackMutex);
        if (!g_feedbackMeta.initialized)
        {
            return false;
        }
        metaSnapshot = g_feedbackMeta;
    }

    const QString safeMessage = redactText(trimmed);
    const QString userPrefix =
        sanitizeFilenamePrefix(!metaSnapshot.userId.isEmpty() ? metaSnapshot.userId : metaSnapshot.userName);

    QList<PreparedAttachment> attachments;
    int attachmentIndex = 0;
    for (const QString &filePath : logFilePaths)
    {
        if (attachments.size() >= kMaxFeedbackAttachments)
        {
            break;
        }
        const QFileInfo info(filePath);
        const QString contentType = attachmentContentType(info.fileName());
        const QByteArray data = readLogAttachmentBytes(filePath, contentType);
        if (data.isEmpty())
        {
            continue;
        }
        ++attachmentIndex;
        attachments.append(PreparedAttachment{
            QStringLiteral("%1_%2_%3").arg(userPrefix).arg(attachmentIndex).arg(info.fileName()), contentType, data});
    }

    QByteArray rawEnvelope = buildFeedbackEnvelopeBytes(metaSnapshot, safeMessage, attachments);
    sentry_envelope_t *envelope =
        sentry_envelope_deserialize(rawEnvelope.constData(), static_cast<size_t>(rawEnvelope.size()));

    // Mirror dianshu client's graceful degradation: if packaging with attachments fails,
    // still send the user feedback text without attachments.
    if (!envelope && !attachments.isEmpty())
    {
        attachments.clear();
        rawEnvelope = buildFeedbackEnvelopeBytes(metaSnapshot, safeMessage, attachments);
        envelope = sentry_envelope_deserialize(rawEnvelope.constData(), static_cast<size_t>(rawEnvelope.size()));
    }

    if (!envelope)
    {
        return false;
    }

    sentry_capture_envelope(envelope);
    addBreadcrumb(QStringLiteral("feedback"), QStringLiteral("info"), QStringLiteral("user feedback submitted"),
                  {{QStringLiteral("attachment_count"), static_cast<int>(attachments.size())}});
    return true;
}

void SentryBridge::submitFeedback(const QString &message)
{
    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty())
    {
        emit feedbackSubmitted(false, tr("Please enter a problem description"));
        return;
    }
    if (!isInitialized())
    {
        emit feedbackSubmitted(false, tr("Feedback service is unavailable, please try again later"));
        return;
    }
    if (m_feedbackInFlight)
    {
        return;
    }

    m_feedbackInFlight = true;
    const QString logsDir = m_logsDir;
    const QString extraLogFile = m_extraLogFile;
    QPointer<SentryBridge> self(this);

    QThread *worker = QThread::create([self, trimmed, logsDir, extraLogFile]() {
        const QStringList logFiles = collectFeedbackLogFiles(logsDir, extraLogFile);
        const bool ok = SentryBridge::captureFeedback(trimmed, logFiles);
        if (!self)
        {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, ok]() {
                if (!self)
                {
                    return;
                }
                self->m_feedbackInFlight = false;
                emit self->feedbackSubmitted(ok,
                                             ok ? QString() : tr("Failed to submit feedback, please try again later"));
            },
            Qt::QueuedConnection);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void SentryBridge::recordMessage(const QString &message, int level)
{
    const char *levelName = "info";
    if (level == 1)
    {
        levelName = "warning";
    }
    else if (level >= 2)
    {
        levelName = "error";
    }

    addBreadcrumb(QStringLiteral("qml"), QString::fromUtf8(levelName), message);
}

QString SentryBridge::redactText(const QString &input)
{
    if (input.isEmpty())
    {
        return input;
    }

    static const QString kRedacted = QStringLiteral("<redacted>");
    QString out = input;

    // 1. JWT compact tokens (header.payload.signature)
    static const QRegularExpression kJwtRe(
        QStringLiteral("\\beyJ[A-Za-z0-9_-]{6,}\\.eyJ[A-Za-z0-9_-]{6,}\\.[A-Za-z0-9_-]{6,}(?![A-Za-z0-9_-])"));
    out.replace(kJwtRe, kRedacted);

    // 2. OpenBao / Vault token prefixes (hvs., hvb., hvr., s.)
    static const QRegularExpression kVaultTokenRe(
        QStringLiteral("\\b(?:hvs|hvb|hvr|s)\\.[A-Za-z0-9_-]{16,}(?![A-Za-z0-9_-])"));
    out.replace(kVaultTokenRe, kRedacted);

    // 3. Authorization headers / Bearer tokens
    static const QRegularExpression kBearerRe(
        QStringLiteral("((?:authorization\\s*[:=]\\s*\"?(?:bearer|basic)\\s+|\\bbearer\\s+))[^\\s\"',;\\}]+"),
        QRegularExpression::CaseInsensitiveOption);
    out.replace(kBearerRe, QStringLiteral("\\1<redacted>"));

    // 4. Sensitive URL query parameters (e.g. ?access_token=...&code=...)
    static const QRegularExpression kQueryParamRe(
        QStringLiteral("([?&](?:access_token|refresh_token|id_token|token|client_secret|code|jwt|password|secret)=)"
                       "[^&#\\s\"'<>]+"),
        QRegularExpression::CaseInsensitiveOption);
    out.replace(kQueryParamRe, QStringLiteral("\\1<redacted>"));

    // 5. JSON string properties whose key looks sensitive
    static const QRegularExpression kJsonKeyValRe(QStringLiteral("\"([^\"]+)\"(\\s*:\\s*)\"(?:\\\\.|[^\"\\\\])*\""),
                                                  QRegularExpression::CaseInsensitiveOption);
    {
        QString rewritten;
        qsizetype lastPos = 0;
        QRegularExpressionMatchIterator it = kJsonKeyValRe.globalMatch(out);
        while (it.hasNext())
        {
            const QRegularExpressionMatch m = it.next();
            if (!isSensitiveKeyName(m.captured(1)))
            {
                continue;
            }
            rewritten += out.mid(lastPos, m.capturedStart() - lastPos);
            rewritten +=
                QLatin1Char('"') + m.captured(1) + QLatin1Char('"') + m.captured(2) + QStringLiteral("\"<redacted>\"");
            lastPos = m.capturedEnd();
        }
        if (lastPos > 0)
        {
            rewritten += out.mid(lastPos);
            out = rewritten;
        }
    }

    // 6. Key=Value log fields for sensitive names
    static const QRegularExpression kKvRe(
        QStringLiteral("(\\b(?:access_?token|refresh_?token|id_?token|client_?token|token|jwt|password|passwd|"
                       "client_?secret|domain_?pri_?key|encrypted_?domain_?pri_?key|private_?key|plaintext|"
                       "approve_?sign|forwarded_?skey)\\s*=\\s*)(?:\"[^\"]*\"|'[^']*'|[^\\s,;\\}]+)"),
        QRegularExpression::CaseInsensitiveOption);
    out.replace(kKvRe, QStringLiteral("\\1<redacted>"));

    return out;
}

QVariantMap SentryBridge::redactMap(const QVariantMap &input)
{
    if (input.isEmpty())
    {
        return input;
    }

    QVariantMap sanitized;
    for (auto it = input.constBegin(); it != input.constEnd(); ++it)
    {
        if (isSensitiveKeyName(it.key()))
        {
            sanitized.insert(it.key(), QStringLiteral("<redacted>"));
        }
        else
        {
            sanitized.insert(it.key(), redactVariant(it.value()));
        }
    }
    return sanitized;
}

void SentryBridge::addBreadcrumb(const QString &category, const QString &level, const QString &message,
                                 const QVariantMap &data)
{
    const QString safeMessage = redactText(message);
    const QVariantMap safeData = redactMap(data);

    sentry_value_t crumb = sentry_value_new_breadcrumb("default", safeMessage.toUtf8().constData());
    sentry_value_set_by_key(crumb, "category", sentry_value_new_string(category.toUtf8().constData()));
    sentry_value_set_by_key(crumb, "level", sentry_value_new_string(level.toUtf8().constData()));
    if (!safeData.isEmpty())
    {
        sentry_value_set_by_key(crumb, "data", qVariantMapToSentryObject(safeData));
    }
    sentry_add_breadcrumb(crumb);
    emitLog(level, QStringLiteral("[%1] %2").arg(category, safeMessage));
}

void SentryBridge::captureCritical(const QString &eventKey, const QString &reasonCode, const QVariantMap &details)
{
    static QMutex mutex;
    static QSet<QPair<QString, QString>> reported;
    {
        QMutexLocker locker(&mutex);
        const auto key = qMakePair(eventKey, reasonCode);
        if (reported.contains(key))
        {
            return;
        }
        reported.insert(key);
    }

    const QString message = QStringLiteral("%1: %2").arg(eventKey, reasonCode);
    const QVariantMap safeDetails = redactMap(details);
    sentry_value_t event = sentry_value_new_event();
    sentry_value_set_by_key(event, "level", sentry_value_new_string("error"));
    sentry_value_set_by_key(event, "logger", sentry_value_new_string("app.critical"));

    sentry_value_t messageObject = sentry_value_new_object();
    sentry_value_set_by_key(messageObject, "formatted", sentry_value_new_string(message.toUtf8().constData()));
    sentry_value_set_by_key(event, "message", messageObject);

    sentry_value_t tags = qVariantMapToSentryObject({{QStringLiteral("alert_worthy"), QStringLiteral("true")},
                                                     {QStringLiteral("event_key"), eventKey},
                                                     {QStringLiteral("reason_code"), reasonCode}});
    sentry_value_set_by_key(event, "tags", tags);
    sentry_value_t fingerprint = sentry_value_new_list();
    sentry_value_append(fingerprint, sentry_value_new_string(eventKey.toUtf8().constData()));
    sentry_value_append(fingerprint, sentry_value_new_string(reasonCode.toUtf8().constData()));
    sentry_value_set_by_key(event, "fingerprint", fingerprint);
    if (!safeDetails.isEmpty())
    {
        sentry_value_set_by_key(event, "extra", qVariantMapToSentryObject(safeDetails));
    }

    sentry_capture_event(event);
    emitLog(QStringLiteral("error"), QStringLiteral("[app.critical] %1").arg(message));
}

void SentryBridge::setUser(const QString &id, const QString &username, const QString &email)
{
    {
        QMutexLocker locker(&g_feedbackMutex);
        g_feedbackMeta.userId = id;
        g_feedbackMeta.userName = username;
        g_feedbackMeta.userEmail = email;
    }
    sentry_value_t user = sentry_value_new_object();
    if (!id.isEmpty())
    {
        sentry_value_set_by_key(user, "id", sentry_value_new_string(id.toUtf8().constData()));
    }
    if (!username.isEmpty())
    {
        sentry_value_set_by_key(user, "username", sentry_value_new_string(username.toUtf8().constData()));
    }
    if (!email.isEmpty())
    {
        sentry_value_set_by_key(user, "email", sentry_value_new_string(email.toUtf8().constData()));
    }
    sentry_set_user(user);
}

void SentryBridge::clearUser()
{
    {
        QMutexLocker locker(&g_feedbackMutex);
        g_feedbackMeta.userId.clear();
        g_feedbackMeta.userName.clear();
        g_feedbackMeta.userEmail.clear();
    }
    sentry_remove_user();
}

void SentryBridge::setContext(const QString &key, const QVariantMap &data)
{
    {
        QMutexLocker locker(&g_feedbackMutex);
        g_feedbackMeta.contexts.insert(key, data);
    }
    sentry_set_context(key.toUtf8().constData(), qVariantMapToSentryObject(data));
}

void SentryBridge::setTag(const QString &key, const QString &value)
{
    {
        QMutexLocker locker(&g_feedbackMutex);
        g_feedbackMeta.tags.insert(key, value);
    }
    sentry_set_tag(key.toUtf8().constData(), value.toUtf8().constData());
}

void SentryBridge::installStartupContexts(const QString &appVersion)
{
    // sentry-native only fills in "os" and "trace" on its own. Everything below is what
    // makes an Issue diagnosable without asking the user what machine they were on.
    // The invariant halves are cached so refreshRuntimeContext() can re-send the whole
    // context (sentry_set_context replaces, never merges) without losing them.
    g_appVersion = appVersion;
    g_appStartTime = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    g_staticDeviceContext = {{QStringLiteral("arch"), QSysInfo::currentCpuArchitecture()},
                             {QStringLiteral("model"), QSysInfo::prettyProductName()},
                             {QStringLiteral("family"), QStringLiteral("Desktop")},
                             {QStringLiteral("processor_count"), QThread::idealThreadCount()}};
    if (const QString boot = bootTimeIso(); !boot.isEmpty())
    {
        g_staticDeviceContext.insert(QStringLiteral("boot_time"), boot);
    }
    if (const QString cpu = cpuDescription(); !cpu.isEmpty())
    {
        g_staticDeviceContext.insert(QStringLiteral("cpu_description"), cpu);
    }
    if (const int mhz = cpuFrequencyMhz(); mhz > 0)
    {
        g_staticDeviceContext.insert(QStringLiteral("processor_frequency"), mhz);
    }
    // Screens only exist once the GUI application is up; guard so this stays callable early.
    if (const QScreen *screen = QGuiApplication::primaryScreen())
    {
        // QScreen reports device-independent pixels under Qt 6 high-DPI scaling, so a
        // 2880x1800 panel at 200% would read as 1440x900. Sentry's screen_* fields are
        // physical pixels (that is what the reference project reports), hence the scaling.
        const qreal density = screen->devicePixelRatio();
        const QSize logical = screen->size();
        const int physicalWidth = qRound(logical.width() * density);
        const int physicalHeight = qRound(logical.height() * density);
        g_staticDeviceContext.insert(QStringLiteral("screen_resolution"),
                                     QStringLiteral("%1x%2").arg(physicalWidth).arg(physicalHeight));
        g_staticDeviceContext.insert(QStringLiteral("screen_width_pixels"), physicalWidth);
        g_staticDeviceContext.insert(QStringLiteral("screen_height_pixels"), physicalHeight);
        g_staticDeviceContext.insert(QStringLiteral("screen_density"), density);
    }

    refreshRuntimeContext();

    setContext(QStringLiteral("culture"),
               {{QStringLiteral("locale"), QLocale::system().name()},
                {QStringLiteral("timezone"), QString::fromUtf8(QTimeZone::systemTimeZoneId())}});

    setContext(QStringLiteral("runtime"), {{QStringLiteral("name"), QStringLiteral("Qt")},
                                           {QStringLiteral("version"), QString::fromUtf8(qVersion())}});

    // Tags are the searchable/filterable axis in the Issues list, so mirror the few
    // dimensions worth slicing by.
    setTag(QStringLiteral("qt_version"), QString::fromUtf8(qVersion()));
    setTag(QStringLiteral("arch"), QSysInfo::currentCpuArchitecture());
    setTag(QStringLiteral("app_version"), appVersion);
}

void SentryBridge::refreshRuntimeContext()
{
    // Memory figures age quickly; re-read them so a crash report shows the footprint at
    // the time of the crash rather than at startup.
    const MemoryInfo memory = systemMemory();

    QVariantMap appContext{{QStringLiteral("app_name"), QCoreApplication::applicationName()},
                           {QStringLiteral("app_version"), g_appVersion},
                           {QStringLiteral("app_arch"), QSysInfo::currentCpuArchitecture()},
                           {QStringLiteral("app_start_time"), g_appStartTime}};
    if (const qint64 appMemory = processMemoryUsage(); appMemory > 0)
    {
        appContext.insert(QStringLiteral("app_memory"), appMemory);
    }
    setContext(QStringLiteral("app"), appContext);

    QVariantMap deviceContext = g_staticDeviceContext;
    if (memory.total > 0)
    {
        deviceContext.insert(QStringLiteral("memory_size"), memory.total);
    }
    if (memory.free > 0)
    {
        deviceContext.insert(QStringLiteral("free_memory"), memory.free);
    }
    setContext(QStringLiteral("device"), deviceContext);
}
