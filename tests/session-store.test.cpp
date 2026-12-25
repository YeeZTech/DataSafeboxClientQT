#include "SessionStore.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

namespace
{
QString makeJwt(const QJsonObject &claims)
{
    const QByteArray header = QByteArray("{\"alg\":\"RS256\",\"typ\":\"JWT\"}")
                                  .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    const QByteArray payload = QJsonDocument(claims)
                                   .toJson(QJsonDocument::Compact)
                                   .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return QString::fromLatin1(header + "." + payload + ".signature");
}

PersistedSession sampleSession(const QString &token)
{
    PersistedSession s;
    s.authUserId = QStringLiteral("user-uuid-123");
    s.userName = QStringLiteral("alice");
    s.displayName = QStringLiteral("Alice");
    s.avatar = QStringLiteral("https://example.com/avatar.png");
    s.phone = QStringLiteral("13800138000");
    s.email = QStringLiteral("alice@example.com");
    s.owner = QStringLiteral("yeeztech");
    s.token = token;
    s.idToken = QStringLiteral("id-token-xyz");
    s.refreshToken = QStringLiteral("refresh-token-abc");
    s.serverUrl = QStringLiteral("https://dsbox-api.dianshudata.com");
    s.casdoorEndpoint = QStringLiteral("https://sso.dianshudata.com");
    s.savedAt = 1798000000;
    return s;
}
} // namespace

class SessionStoreTest : public QObject
{
    Q_OBJECT

  private slots:
    void jwtExpiryEvaluation()
    {
        const qint64 now = 1798000000;
        const QString futureJwt =
            makeJwt({{QStringLiteral("exp"), now + 3600}, {QStringLiteral("name"), QStringLiteral("alice")}});
        const QString soonJwt = makeJwt({{QStringLiteral("exp"), now + 30}});
        const QString pastJwt = makeJwt({{QStringLiteral("exp"), now - 5}});
        const QString noExpJwt = makeJwt({{QStringLiteral("name"), QStringLiteral("alice")}});

        QCOMPARE(SessionStore::jwtExpirationEpochSecs(futureJwt), now + 3600);
        QVERIFY(!SessionStore::isJwtExpired(futureJwt, 60, now));
        QVERIFY(!SessionStore::isJwtExpired(soonJwt, 0, now));
        QVERIFY(SessionStore::isJwtExpired(soonJwt, 60, now));
        QVERIFY(SessionStore::isJwtExpired(pastJwt, 0, now));
        // Missing exp or malformed JWT fails open so server validation makes the final decision.
        QCOMPARE(SessionStore::jwtExpirationEpochSecs(noExpJwt), 0);
        QVERIFY(!SessionStore::isJwtExpired(noExpJwt, 60, now));
        QVERIFY(!SessionStore::isJwtExpired(QStringLiteral("not-a-jwt"), 60, now));
    }

    void saveAndLoadRoundTrip()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString path = QDir(tempDir.path()).filePath(QStringLiteral("auth/session.dat"));
        const QString jwt =
            makeJwt({{QStringLiteral("exp"), 1898000000}, {QStringLiteral("owner"), QStringLiteral("yeeztech")}});
        const PersistedSession original = sampleSession(jwt);

        QString err;
        QVERIFY2(SessionStore::save(path, original, &err), qPrintable(err));
        QVERIFY(QFile::exists(path));

        // On Windows, verify the file on disk is DPAPI-encrypted rather than plaintext JSON.
        QFile rawFile(path);
        QVERIFY(rawFile.open(QIODevice::ReadOnly));
        const QByteArray rawBytes = rawFile.readAll();
        rawFile.close();
#if defined(Q_OS_WIN)
        QVERIFY(rawBytes.startsWith(QByteArray("DSBS1\0", 6)));
        QVERIFY(!rawBytes.contains(original.token.toUtf8()));
        QVERIFY(!rawBytes.contains(original.refreshToken.toUtf8()));
#endif

        QString reason;
        const auto loaded = SessionStore::load(path, original.serverUrl, original.casdoorEndpoint, &reason);
        QVERIFY2(loaded.has_value(), qPrintable(reason));
        QCOMPARE(loaded->authUserId, original.authUserId);
        QCOMPARE(loaded->userName, original.userName);
        QCOMPARE(loaded->displayName, original.displayName);
        QCOMPARE(loaded->avatar, original.avatar);
        QCOMPARE(loaded->phone, original.phone);
        QCOMPARE(loaded->email, original.email);
        QCOMPARE(loaded->owner, original.owner);
        QCOMPARE(loaded->token, original.token);
        QCOMPARE(loaded->idToken, original.idToken);
        QCOMPARE(loaded->refreshToken, original.refreshToken);
        QCOMPARE(loaded->serverUrl, original.serverUrl);
        QCOMPARE(loaded->casdoorEndpoint, original.casdoorEndpoint);
        QCOMPARE(loaded->savedAt, original.savedAt);

        const QVariantMap userMap = loaded->toUserMap();
        QCOMPARE(userMap.value(QStringLiteral("token")).toString(), original.token);
        QCOMPARE(userMap.value(QStringLiteral("refreshToken")).toString(), original.refreshToken);
        QCOMPARE(userMap.value(QStringLiteral("authUserId")).toString(), original.authUserId);
    }

    void rejectsEndpointMismatchAndCorruption()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString path = QDir(tempDir.path()).filePath(QStringLiteral("session.dat"));
        const PersistedSession original = sampleSession(QStringLiteral("a.b.c"));
        QVERIFY(SessionStore::save(path, original));

        QString reason;
        QVERIFY(!SessionStore::load(path, QStringLiteral("https://test-dsbox.dianshudata.com"),
                                    original.casdoorEndpoint, &reason)
                     .has_value());
        QCOMPARE(reason, QStringLiteral("server_url_mismatch"));

        QVERIFY(
            !SessionStore::load(path, original.serverUrl, QStringLiteral("https://test-sso.dianshudata.com"), &reason)
                 .has_value());
        QCOMPARE(reason, QStringLiteral("casdoor_endpoint_mismatch"));

        // Tamper with the stored file and verify load rejects it cleanly.
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QByteArray data = file.readAll();
        QVERIFY(data.size() > 10);
        data[data.size() - 1] = static_cast<char>(data[data.size() - 1] ^ 0xFF);
        file.seek(0);
        file.write(data);
        file.close();

        QVERIFY(!SessionStore::load(path, original.serverUrl, original.casdoorEndpoint, &reason).has_value());
        QVERIFY(!reason.isEmpty());
    }

    void rejectsIncompleteSessionAndClearsIdempotently()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString path = QDir(tempDir.path()).filePath(QStringLiteral("session.dat"));

        PersistedSession incomplete = sampleSession(QStringLiteral("a.b.c"));
        incomplete.owner.clear();
        QVERIFY(!SessionStore::save(path, incomplete));
        QVERIFY(!QFile::exists(path));

        QVERIFY(SessionStore::save(path, sampleSession(QStringLiteral("a.b.c"))));
        QVERIFY(QFile::exists(path));
        QVERIFY(SessionStore::clear(path));
        QVERIFY(!QFile::exists(path));
        QVERIFY(SessionStore::clear(path)); // idempotent

        QString reason;
        QVERIFY(!SessionStore::load(path, QString(), QString(), &reason).has_value());
        QCOMPARE(reason, QStringLiteral("not_found"));
    }
};

QTEST_MAIN(SessionStoreTest)
#include "session-store.test.moc"
