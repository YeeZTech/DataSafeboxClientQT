#ifndef SESSIONSTORE_H
#define SESSIONSTORE_H

#include <QString>
#include <QVariantMap>
#include <optional>

struct PersistedSession
{
    QString authUserId;
    QString userName;
    QString displayName;
    QString avatar;
    QString phone;
    QString email;
    QString owner;
    QString token;
    QString idToken;
    QString refreshToken;
    QString serverUrl;
    QString casdoorEndpoint;
    qint64 savedAt = 0;

    bool isValid() const
    {
        return !authUserId.trimmed().isEmpty() && !userName.trimmed().isEmpty() && !owner.trimmed().isEmpty() &&
               !token.trimmed().isEmpty();
    }

    QVariantMap toUserMap() const
    {
        QVariantMap user;
        user[QStringLiteral("token")] = token;
        user[QStringLiteral("idToken")] = idToken;
        user[QStringLiteral("refreshToken")] = refreshToken;
        user[QStringLiteral("userName")] = userName;
        user[QStringLiteral("authUserId")] = authUserId;
        user[QStringLiteral("displayName")] = displayName;
        user[QStringLiteral("avatar")] = avatar;
        user[QStringLiteral("phone")] = phone;
        user[QStringLiteral("email")] = email;
        return user;
    }
};

namespace SessionStore
{

QVariantMap parseJwtClaims(const QString &token);

// Returns the JWT `exp` claim in Unix epoch seconds, or 0 if absent / unparseable.
qint64 jwtExpirationEpochSecs(const QString &token);

// Returns true if the JWT has an `exp` claim and `(now + marginSecs) >= exp`.
// Returns false when `exp` is absent (fail-open; server validation decides).
bool isJwtExpired(const QString &token, qint64 marginSecs = 0, qint64 nowEpochSecs = -1);

bool save(const QString &filePath, const PersistedSession &session, QString *error = nullptr);

std::optional<PersistedSession> load(const QString &filePath, const QString &expectedServerUrl,
                                     const QString &expectedCasdoorEndpoint, QString *reason = nullptr);

bool clear(const QString &filePath);

} // namespace SessionStore

#endif // SESSIONSTORE_H
