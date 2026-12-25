#include "SessionStore.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <dpapi.h>
// clang-format on
#endif

namespace SessionStore
{
namespace
{

constexpr int kFormatVersion = 1;
constexpr qint64 kMaxSessionFileBytes = 64 * 1024;

#if defined(Q_OS_WIN)
constexpr char kDpapiMagic[] = "DSBS1";
constexpr int kDpapiMagicSize = 6; // includes trailing '\0'
constexpr char kDpapiEntropy[] = "datasafebox-qt-client-session-v1";

bool protectBytes(const QByteArray &plaintext, QByteArray *outProtected, QString *error)
{
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(plaintext.data()));
    inBlob.cbData = static_cast<DWORD>(plaintext.size());

    DATA_BLOB entropyBlob{};
    entropyBlob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(kDpapiEntropy));
    entropyBlob.cbData = static_cast<DWORD>(sizeof(kDpapiEntropy) - 1);

    DATA_BLOB outBlob{};
    if (!::CryptProtectData(&inBlob, nullptr, &entropyBlob, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
    {
        if (error)
        {
            *error = QStringLiteral("CryptProtectData failed (win32=%1)").arg(::GetLastError());
        }
        return false;
    }

    outProtected->clear();
    outProtected->reserve(kDpapiMagicSize + static_cast<int>(outBlob.cbData));
    outProtected->append(kDpapiMagic, kDpapiMagicSize);
    outProtected->append(reinterpret_cast<const char *>(outBlob.pbData), static_cast<int>(outBlob.cbData));
    ::SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    ::LocalFree(outBlob.pbData);
    return true;
}

bool unprotectBytes(const QByteArray &raw, QByteArray *outPlaintext, QString *reason)
{
    if (raw.size() <= kDpapiMagicSize || memcmp(raw.constData(), kDpapiMagic, kDpapiMagicSize) != 0)
    {
        if (reason)
        {
            *reason = QStringLiteral("invalid_header");
        }
        return false;
    }

    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(raw.data() + kDpapiMagicSize));
    inBlob.cbData = static_cast<DWORD>(raw.size() - kDpapiMagicSize);

    DATA_BLOB entropyBlob{};
    entropyBlob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(kDpapiEntropy));
    entropyBlob.cbData = static_cast<DWORD>(sizeof(kDpapiEntropy) - 1);

    DATA_BLOB outBlob{};
    if (!::CryptUnprotectData(&inBlob, nullptr, &entropyBlob, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
    {
        if (reason)
        {
            *reason = QStringLiteral("dpapi_decrypt_failed_%1").arg(::GetLastError());
        }
        return false;
    }

    *outPlaintext = QByteArray(reinterpret_cast<const char *>(outBlob.pbData), static_cast<int>(outBlob.cbData));
    ::SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    ::LocalFree(outBlob.pbData);
    return true;
}
#endif

} // namespace

QVariantMap parseJwtClaims(const QString &token)
{
    const QStringList parts = token.split(QLatin1Char('.'));
    if (parts.size() < 2)
    {
        return {};
    }
    const QByteArray payload =
        QByteArray::fromBase64(parts.at(1).toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    const QJsonDocument doc = QJsonDocument::fromJson(payload);
    if (!doc.isObject())
    {
        return {};
    }
    return doc.object().toVariantMap();
}

qint64 jwtExpirationEpochSecs(const QString &token)
{
    const QVariantMap claims = parseJwtClaims(token);
    bool ok = false;
    const double expDouble = claims.value(QStringLiteral("exp")).toDouble(&ok);
    if (!ok || expDouble <= 0.0)
    {
        return 0;
    }
    return static_cast<qint64>(expDouble);
}

bool isJwtExpired(const QString &token, qint64 marginSecs, qint64 nowEpochSecs)
{
    const qint64 exp = jwtExpirationEpochSecs(token);
    if (exp <= 0)
    {
        return false;
    }
    const qint64 now = (nowEpochSecs >= 0) ? nowEpochSecs : QDateTime::currentSecsSinceEpoch();
    return (now + marginSecs) >= exp;
}

bool save(const QString &filePath, const PersistedSession &session, QString *error)
{
    if (filePath.trimmed().isEmpty() || !session.isValid())
    {
        if (error)
        {
            *error = QStringLiteral("invalid session or path");
        }
        return false;
    }

    const QString parentDir = QFileInfo(filePath).absolutePath();
    if (!QDir().mkpath(parentDir))
    {
        if (error)
        {
            *error = QStringLiteral("failed to create directory");
        }
        return false;
    }

    QJsonObject obj;
    obj.insert(QStringLiteral("version"), kFormatVersion);
    obj.insert(QStringLiteral("authUserId"), session.authUserId);
    obj.insert(QStringLiteral("userName"), session.userName);
    obj.insert(QStringLiteral("displayName"), session.displayName);
    obj.insert(QStringLiteral("avatar"), session.avatar);
    obj.insert(QStringLiteral("phone"), session.phone);
    obj.insert(QStringLiteral("email"), session.email);
    obj.insert(QStringLiteral("owner"), session.owner);
    obj.insert(QStringLiteral("token"), session.token);
    obj.insert(QStringLiteral("idToken"), session.idToken);
    obj.insert(QStringLiteral("refreshToken"), session.refreshToken);
    obj.insert(QStringLiteral("serverUrl"), session.serverUrl);
    obj.insert(QStringLiteral("casdoorEndpoint"), session.casdoorEndpoint);
    obj.insert(QStringLiteral("savedAt"), session.savedAt > 0 ? session.savedAt : QDateTime::currentSecsSinceEpoch());

    QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);

    QByteArray diskBytes;
#if defined(Q_OS_WIN)
    const bool okProtect = protectBytes(payload, &diskBytes, error);
    payload.fill('\0');
    if (!okProtect)
    {
        return false;
    }
#else
    diskBytes = payload;
#endif

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly))
    {
        if (error)
        {
            *error = file.errorString();
        }
        diskBytes.fill('\0');
        return false;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const qint64 written = file.write(diskBytes);
    diskBytes.fill('\0');
    if (written < 0 || !file.commit())
    {
        if (error)
        {
            *error = file.errorString();
        }
        return false;
    }
    QFile::setPermissions(filePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

std::optional<PersistedSession> load(const QString &filePath, const QString &expectedServerUrl,
                                     const QString &expectedCasdoorEndpoint, QString *reason)
{
    if (filePath.trimmed().isEmpty())
    {
        if (reason)
        {
            *reason = QStringLiteral("empty_path");
        }
        return std::nullopt;
    }

    QFile file(filePath);
    if (!file.exists())
    {
        if (reason)
        {
            *reason = QStringLiteral("not_found");
        }
        return std::nullopt;
    }
    if (file.size() <= 0 || file.size() > kMaxSessionFileBytes)
    {
        if (reason)
        {
            *reason = QStringLiteral("invalid_size");
        }
        return std::nullopt;
    }
    if (!file.open(QIODevice::ReadOnly))
    {
        if (reason)
        {
            *reason = QStringLiteral("open_failed");
        }
        return std::nullopt;
    }

    const QByteArray raw = file.readAll();
    file.close();

    QByteArray plaintext;
#if defined(Q_OS_WIN)
    if (!unprotectBytes(raw, &plaintext, reason))
    {
        return std::nullopt;
    }
#else
    plaintext = raw;
#endif

    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(plaintext, &parseErr);
    plaintext.fill('\0');
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject())
    {
        if (reason)
        {
            *reason = QStringLiteral("invalid_json");
        }
        return std::nullopt;
    }

    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("version")).toInt() != kFormatVersion)
    {
        if (reason)
        {
            *reason = QStringLiteral("unsupported_version");
        }
        return std::nullopt;
    }

    PersistedSession session;
    session.authUserId = obj.value(QStringLiteral("authUserId")).toString().trimmed();
    session.userName = obj.value(QStringLiteral("userName")).toString().trimmed();
    session.displayName = obj.value(QStringLiteral("displayName")).toString();
    session.avatar = obj.value(QStringLiteral("avatar")).toString();
    session.phone = obj.value(QStringLiteral("phone")).toString();
    session.email = obj.value(QStringLiteral("email")).toString();
    session.owner = obj.value(QStringLiteral("owner")).toString().trimmed();
    session.token = obj.value(QStringLiteral("token")).toString().trimmed();
    session.idToken = obj.value(QStringLiteral("idToken")).toString().trimmed();
    session.refreshToken = obj.value(QStringLiteral("refreshToken")).toString().trimmed();
    session.serverUrl = obj.value(QStringLiteral("serverUrl")).toString().trimmed();
    session.casdoorEndpoint = obj.value(QStringLiteral("casdoorEndpoint")).toString().trimmed();
    session.savedAt = static_cast<qint64>(obj.value(QStringLiteral("savedAt")).toDouble(0));

    if (!session.isValid())
    {
        if (reason)
        {
            *reason = QStringLiteral("incomplete_session");
        }
        return std::nullopt;
    }
    if (!expectedServerUrl.isEmpty() && session.serverUrl != expectedServerUrl)
    {
        if (reason)
        {
            *reason = QStringLiteral("server_url_mismatch");
        }
        return std::nullopt;
    }
    if (!expectedCasdoorEndpoint.isEmpty() && session.casdoorEndpoint != expectedCasdoorEndpoint)
    {
        if (reason)
        {
            *reason = QStringLiteral("casdoor_endpoint_mismatch");
        }
        return std::nullopt;
    }

    return session;
}

bool clear(const QString &filePath)
{
    if (filePath.trimmed().isEmpty())
    {
        return true;
    }
    QFile file(filePath);
    if (!file.exists())
    {
        return true;
    }
    return file.remove();
}

} // namespace SessionStore
