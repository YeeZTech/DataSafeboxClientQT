#include "CasdoorHelper.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <algorithm>

namespace
{
// On startup, treat tokens expiring within this margin as already expired so
// the user isn't dropped straight back to login moments after opening the app.
constexpr qint64 kStartupExpiryMarginSecs = 60;
// Cap each QTimer wait chunk to 12h so long-lived JWTs (>24.8 days) never
// overflow 32-bit int milliseconds and wake-from-sleep is handled cleanly.
constexpr qint64 kMaxExpiryCheckChunkMs = 12LL * 60 * 60 * 1000;
} // namespace

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static QString stripUrlQuery(const QString &text)
{
    if (text.isEmpty())
    {
        return text;
    }
    static const QRegularExpression kUrlQueryRe(QStringLiteral("(https?://[^\\s?\"'<>]+)\\?[^\\s\"'<>]*"),
                                                QRegularExpression::CaseInsensitiveOption);
    QString cleaned = text;
    cleaned.replace(kUrlQueryRe, QStringLiteral("\\1?<redacted>"));
    static const QRegularExpression kAccessTokenRe(QStringLiteral("([?&]access_token=)[^&#\\s\"'<>]+"),
                                                   QRegularExpression::CaseInsensitiveOption);
    cleaned.replace(kAccessTokenRe, QStringLiteral("\\1<redacted>"));
    return cleaned;
}

static QString friendlyError(const QString &raw)
{
    const QString cleaned = stripUrlQuery(raw).trimmed();
    const QString lower = cleaned.toLower();
    if (lower.contains("connection refused"))
        return QCoreApplication::translate("CasdoorHelper",
                                           "Cannot connect to auth server, please check your network and try again");
    if (lower.contains("host not found") || lower.contains("unable to resolve"))
        return QCoreApplication::translate("CasdoorHelper", "Cannot resolve server address, please check your network");
    if (lower.contains("timed out") || lower.contains("timeout"))
        return QCoreApplication::translate("CasdoorHelper",
                                           "Connection timed out, please check your network and try again");
    if (lower.contains("ssl") || lower.contains("certificate"))
        return QCoreApplication::translate("CasdoorHelper",
                                           "SSL verification failed, please check your network environment");
    if (cleaned.isEmpty())
        return QCoreApplication::translate("CasdoorHelper", "Network error, please check your network and try again");
    return cleaned;
}

// ---------------------------------------------------------------------------
// CasdoorHelper
// ---------------------------------------------------------------------------

CasdoorHelper *CasdoorHelper::instance()
{
    static CasdoorHelper *inst = new CasdoorHelper();
    return inst;
}

CasdoorHelper::CasdoorHelper(QObject *parent) : QObject(parent), m_network(new QNetworkAccessManager(this))
{
    m_loginWatchdog.setSingleShot(true);
    connect(&m_loginWatchdog, &QTimer::timeout, this, &CasdoorHelper::onLoginWatchdogTimeout);

    m_sessionExpiryTimer.setSingleShot(true);
    connect(&m_sessionExpiryTimer, &QTimer::timeout, this, &CasdoorHelper::onSessionExpiryTimeout);
}

void CasdoorHelper::setSessionFilePath(const QString &filePath)
{
    m_sessionFilePath = filePath;
}

void CasdoorHelper::clearAuthExchangeState()
{
    m_loginWatchdog.stop();
    m_authCodeExchangeInFlight = false;
    m_inFlightAuthCode.clear();
}

QString CasdoorHelper::getSigninUrl()
{
    QUrl url(endpoint + "/login/oauth/authorize");
    QUrlQuery query;
    m_oauthState =
        QString::number(QDateTime::currentMSecsSinceEpoch()) + "-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    query.addQueryItem("client_id", clientId);
    query.addQueryItem("response_type", "code");
    query.addQueryItem("redirect_uri", redirectUri);
    query.addQueryItem("scope", "read");
    query.addQueryItem("state", m_oauthState);
    url.setQuery(query);
    return url.toString();
}

void CasdoorHelper::handleAuthCode(const QString &code, const QString &state)
{
    const QString normalizedCode = code.trimmed();
    if (normalizedCode.isEmpty())
    {
        emit loginFailed(tr("Authorization code is empty"));
        return;
    }
    if (m_authCodeExchangeInFlight && normalizedCode == m_inFlightAuthCode)
    {
        return;
    }
    if (m_oauthState.isEmpty())
    {
        emit loginFailed(tr("Login state error, please try again"));
        return;
    }
    const QString callbackState = state.trimmed();
    if (callbackState.isEmpty() || callbackState != m_oauthState)
    {
        m_oauthState.clear();
        emit loginFailed(tr("Login state verification failed, please try again"));
        return;
    }
    const QString requestState = m_oauthState;
    m_oauthState.clear();

    m_authCodeExchangeInFlight = true;
    m_inFlightAuthCode = normalizedCode;
    m_loginWatchdog.start(30000);

    callBackendLogin(normalizedCode, requestState);
}

void CasdoorHelper::callBackendLogin(const QString &code, const QString &state)
{
    QJsonObject jsonBody;
    jsonBody["code"] = code;
    jsonBody["redirectUri"] = redirectUri;
    jsonBody["redirect_uri"] = redirectUri;
    if (!state.isEmpty())
        jsonBody["state"] = state;

    const QByteArray data = QJsonDocument(jsonBody).toJson(QJsonDocument::Compact);

    QUrl url(QLatin1String(AppCfg::currentProfile().apiBaseUrl) + "/api/user/login/callback");
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Accept", "application/json");
    req.setTransferTimeout(15000);

    QNetworkReply *reply = m_network->post(req, data);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError)
        {
            if (!m_authCodeExchangeInFlight)
                return;
            clearAuthExchangeState();
            m_currentToken.clear();
            m_currentIdToken.clear();
            m_currentRefreshToken.clear();
            emit loginFailed(friendlyError(reply->errorString()));
            return;
        }
        onBackendLoginFinished(reply->readAll(), QString());
    });
}

void CasdoorHelper::onBackendLoginFinished(const QByteArray &body, const QString &netError)
{
    if (!m_authCodeExchangeInFlight)
        return;

    auto fail = [this](const QString &msg) {
        clearAuthExchangeState();
        m_currentToken.clear();
        m_currentIdToken.clear();
        m_currentRefreshToken.clear();
        emit loginFailed(msg);
    };

    if (!netError.isEmpty())
    {
        fail(friendlyError(netError));
        return;
    }

    QJsonParseError jsonErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &jsonErr);
    if (jsonErr.error != QJsonParseError::NoError || !doc.isObject())
    {
        fail(tr("Server response error, please try again"));
        return;
    }

    const QVariantMap result = doc.object().toVariantMap();
    const int resultCode = result.value("resultCode", -1).toInt();
    if (resultCode != 200)
    {
        const QString fallback = tr("Login failed");
        const QString msg = result.value("resultDesc", result.value("msg", result.value("error", fallback))).toString();
        fail(msg.isEmpty() ? fallback : msg);
        return;
    }

    const QVariantMap data = result.value("data").toMap();
    m_currentToken = data.value("token").toString();
    if (m_currentToken.isEmpty())
        m_currentToken = data.value("accessToken").toString();
    if (m_currentToken.isEmpty())
        m_currentToken = data.value("access_token").toString();
    m_currentIdToken = data.value("idToken").toString();
    if (m_currentIdToken.isEmpty())
        m_currentIdToken = data.value("id_token").toString();
    m_currentRefreshToken = data.value("refreshToken").toString();
    if (m_currentRefreshToken.isEmpty())
        m_currentRefreshToken = data.value("refresh_token").toString();

    if (m_currentToken.isEmpty())
    {
        fail(tr("Server response error, please try again"));
        return;
    }

    // Parse JWT claims — no extra network call if all fields present
    const QVariantMap jwt = SessionStore::parseJwtClaims(m_currentToken);

    QString userName = jwt.value("name").toString();
    if (userName.isEmpty())
    {
        QString sub = jwt.value("sub").toString();
        if (sub.contains('/'))
            sub = sub.section('/', 1);
        userName = sub;
    }
    QString authUserId = jwt.value("id").toString();
    if (authUserId.isEmpty())
    {
        authUserId = jwt.value("sub").toString();
        if (authUserId.contains('/'))
            authUserId = authUserId.section('/', 1);
    }
    const QString owner = jwt.value("owner").toString();

    if (!userName.isEmpty() && !authUserId.isEmpty() && !owner.isEmpty())
    {
        PersistedSession session;
        session.authUserId = authUserId;
        session.userName = userName;
        session.displayName = jwt.value("displayName").toString();
        session.avatar = jwt.value("avatar").toString();
        session.phone = jwt.value("phone").toString();
        session.email = jwt.value("email").toString();
        session.owner = owner;
        session.token = m_currentToken;
        session.idToken = m_currentIdToken;
        session.refreshToken = m_currentRefreshToken;
        session.serverUrl = QLatin1String(AppCfg::currentProfile().apiBaseUrl);
        session.casdoorEndpoint = endpoint;
        session.savedAt = QDateTime::currentSecsSinceEpoch();

        m_currentToken.clear();
        m_currentIdToken.clear();
        m_currentRefreshToken.clear();
        clearAuthExchangeState();
        completeSessionLogin(session, true);
        return;
    }

    // JWT incomplete — fall back to Casdoor /api/get-account
    fetchCasdoorUserInfo(m_currentToken);
}

void CasdoorHelper::fetchCasdoorUserInfo(const QString &accessToken)
{
    QUrl url(endpoint + "/api/get-account");

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Accept", "application/json");
    req.setRawHeader("Authorization", ("Bearer " + accessToken).toUtf8());
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setTransferTimeout(10000);

    QNetworkReply *reply = m_network->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (!m_authCodeExchangeInFlight)
            return;

        auto fail = [this](const QString &msg) {
            clearAuthExchangeState();
            m_currentToken.clear();
            m_currentIdToken.clear();
            m_currentRefreshToken.clear();
            emit loginFailed(msg);
        };

        if (reply->error() != QNetworkReply::NoError)
        {
            fail(friendlyError(reply->errorString()));
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject())
        {
            fail(tr("Failed to get user info"));
            return;
        }

        const QJsonObject root = doc.object();
        if (root.value("status").toString().toLower() != "ok")
        {
            const QString msg = root.value("msg").toString();
            fail(msg.isEmpty() ? tr("Failed to get user info") : msg);
            return;
        }
        if (!root.value("data").isObject())
        {
            fail(tr("Failed to get user info"));
            return;
        }

        const QJsonObject dataObj = root.value("data").toObject();
        const QString name = dataObj.value("name").toString();
        const QString userId = dataObj.value("id").toString();
        const QString owner = dataObj.value("owner").toString();
        if (name.isEmpty() || userId.isEmpty() || owner.isEmpty())
        {
            fail(tr("Failed to get user info: missing required fields"));
            return;
        }

        PersistedSession session;
        session.authUserId = userId;
        session.userName = name;
        session.displayName = dataObj.value("displayName").toString();
        session.avatar = dataObj.value("avatar").toString();
        session.phone = dataObj.value("phone").toString();
        session.email = dataObj.value("email").toString();
        session.owner = owner;
        session.token = m_currentToken;
        session.idToken = m_currentIdToken;
        session.refreshToken = m_currentRefreshToken;
        session.serverUrl = QLatin1String(AppCfg::currentProfile().apiBaseUrl);
        session.casdoorEndpoint = endpoint;
        session.savedAt = QDateTime::currentSecsSinceEpoch();

        m_currentToken.clear();
        m_currentIdToken.clear();
        m_currentRefreshToken.clear();
        clearAuthExchangeState();
        completeSessionLogin(session, true);
    });
}

void CasdoorHelper::completeSessionLogin(const PersistedSession &session, bool persist)
{
    ++m_sessionGeneration;
    m_sessionToken = session.token;
    m_sessionOwner = session.owner;

    if (persist && !m_sessionFilePath.isEmpty())
    {
        QString saveErr;
        if (!SessionStore::save(m_sessionFilePath, session, &saveErr))
        {
            qWarning().noquote() << QStringLiteral("[CasdoorHelper] Failed to persist session: %1").arg(saveErr);
        }
    }

    scheduleExpiryCheck();
    emit loginSuccess(session.toUserMap());
}

bool CasdoorHelper::tryRestoreSession()
{
    if (m_sessionFilePath.isEmpty())
    {
        return false;
    }

    QString reason;
    const QString expectedServerUrl = QLatin1String(AppCfg::currentProfile().apiBaseUrl);
    const std::optional<PersistedSession> loaded =
        SessionStore::load(m_sessionFilePath, expectedServerUrl, endpoint, &reason);
    if (!loaded.has_value())
    {
        if (reason != QLatin1String("not_found"))
        {
            qWarning().noquote()
                << QStringLiteral("[CasdoorHelper] Discarding unusable persisted session: reason=%1").arg(reason);
            SessionStore::clear(m_sessionFilePath);
        }
        return false;
    }

    if (SessionStore::isJwtExpired(loaded->token, kStartupExpiryMarginSecs))
    {
        qInfo().noquote() << QStringLiteral("[CasdoorHelper] Persisted session expired locally for user=\"%1\"")
                                 .arg(loaded->userName);
        SessionStore::clear(m_sessionFilePath);
        return false;
    }

    qInfo().noquote()
        << QStringLiteral("[CasdoorHelper] Restoring persisted session for user=\"%1\"").arg(loaded->userName);
    completeSessionLogin(*loaded, false);
    validateRestoredSession(loaded->token, m_sessionGeneration);
    return true;
}

void CasdoorHelper::validateRestoredSession(const QString &accessToken, quint64 generation)
{
    QUrl url(endpoint + "/api/get-account");

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Accept", "application/json");
    req.setRawHeader("Authorization", ("Bearer " + accessToken).toUtf8());
    // Prevent QNetworkAccessManager's cookie jar from masking an invalid Bearer token.
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setTransferTimeout(10000);

    QNetworkReply *reply = m_network->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() {
        reply->deleteLater();
        if (generation != m_sessionGeneration || m_sessionToken.isEmpty())
        {
            return;
        }

        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (httpStatus == 401 || httpStatus == 403)
        {
            qWarning().noquote() << QStringLiteral(
                                        "[CasdoorHelper] Restored session rejected by server (httpStatus=%1)")
                                        .arg(httpStatus);
            expireActiveSession(tr("Session expired, please log in again"));
            return;
        }

        if (reply->error() != QNetworkReply::NoError)
        {
            // Keep the restored session on transient network/5xx errors so offline startup still works.
            qWarning().noquote()
                << QStringLiteral(
                       "[CasdoorHelper] Background session validation skipped (networkError=%1 httpStatus=%2)")
                       .arg(static_cast<int>(reply->error()))
                       .arg(httpStatus);
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject())
        {
            return;
        }
        const QJsonObject root = doc.object();
        const QString status = root.value(QStringLiteral("status")).toString().toLower();
        if (status == QLatin1String("error"))
        {
            const QString msg = stripUrlQuery(root.value(QStringLiteral("msg")).toString());
            qWarning().noquote() << QStringLiteral("[CasdoorHelper] Restored session rejected by Casdoor: %1").arg(msg);
            expireActiveSession(tr("Session expired, please log in again"));
            return;
        }
        if (status == QLatin1String("ok"))
        {
            qInfo().noquote() << QStringLiteral("[CasdoorHelper] Restored session validated by server");
        }
    });
}

void CasdoorHelper::scheduleExpiryCheck()
{
    m_sessionExpiryTimer.stop();
    if (m_sessionToken.isEmpty())
    {
        return;
    }

    const qint64 exp = SessionStore::jwtExpirationEpochSecs(m_sessionToken);
    if (exp <= 0)
    {
        return;
    }

    const qint64 remainingSecs = exp - QDateTime::currentSecsSinceEpoch();
    if (remainingSecs <= 0)
    {
        m_sessionExpiryTimer.start(0);
        return;
    }

    const qint64 delayMs = std::min<qint64>(remainingSecs * 1000, kMaxExpiryCheckChunkMs);
    m_sessionExpiryTimer.start(static_cast<int>(delayMs));
}

void CasdoorHelper::checkSessionExpiry()
{
    if (m_sessionToken.isEmpty())
    {
        return;
    }
    if (SessionStore::isJwtExpired(m_sessionToken, 0))
    {
        expireActiveSession(tr("Session expired, please log in again"));
    }
}

void CasdoorHelper::onSessionExpiryTimeout()
{
    if (m_sessionToken.isEmpty())
    {
        return;
    }
    if (SessionStore::isJwtExpired(m_sessionToken, 0))
    {
        expireActiveSession(tr("Session expired, please log in again"));
    }
    else
    {
        scheduleExpiryCheck();
    }
}

void CasdoorHelper::expireActiveSession(const QString &reason)
{
    if (m_sessionToken.isEmpty())
    {
        return;
    }
    ++m_sessionGeneration;
    clearAuthExchangeState();
    SessionStore::clear(m_sessionFilePath);
    performLocalCleanup();
    emit sessionExpired(reason);
}

void CasdoorHelper::onLoginWatchdogTimeout()
{
    if (!m_authCodeExchangeInFlight)
        return;
    clearAuthExchangeState();
    m_currentToken.clear();
    m_currentIdToken.clear();
    m_currentRefreshToken.clear();
    emit loginFailed(tr("Login timed out, please try again"));
}

void CasdoorHelper::searchUser(const QString &username)
{
    if (username.isEmpty())
    {
        emit userSearchFailed(tr("Username cannot be empty"));
        return;
    }

    if (m_sessionToken.isEmpty() || m_sessionOwner.isEmpty())
    {
        emit userSearchFailed(tr("Not logged in, cannot search user"));
        return;
    }

    QUrl url(endpoint + "/api/get-user");
    QUrlQuery query;
    query.addQueryItem("id", m_sessionOwner + "/" + username);
    url.setQuery(query);

    QNetworkRequest req(url);
    req.setRawHeader("Accept", "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_sessionToken).toUtf8());

    QNetworkReply *reply = m_network->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError networkError = reply->error();
        const QString safeErrorText = stripUrlQuery(reply->errorString());
        const QByteArray body = reply->readAll();

        qInfo().noquote() << QStringLiteral("[CasdoorHelper] /api/get-user response httpStatus=%1 "
                                            "networkError=%2 networkErrorText=\"%3\" bodyLength=%4")
                                 .arg(httpStatus)
                                 .arg(static_cast<int>(networkError))
                                 .arg(safeErrorText)
                                 .arg(body.size());

        if (networkError != QNetworkReply::NoError)
        {
            if (httpStatus == 404)
            {
                emit userSearchFailed(tr("User not found"));
            }
            else
            {
                emit userSearchFailed(friendlyError(safeErrorText));
            }
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (!doc.isObject())
        {
            emit userSearchFailed(tr("Failed to parse user info"));
            return;
        }
        const QJsonObject root = doc.object();
        if (root.value("status").toString().toLower() != "ok")
        {
            emit userSearchFailed(tr("User not found"));
            return;
        }
        const QJsonObject dataObj = root.value("data").toObject();
        const QString userId = dataObj.value("id").toString().trimmed();
        const QString userName = dataObj.value("name").toString().trimmed();
        const QString account = dataObj.value("displayName").toString().trimmed();
        if (dataObj.isEmpty() || userId.isEmpty() || userName.isEmpty() || account.isEmpty())
        {
            emit userSearchFailed(tr("Search result missing required fields, please contact admin"));
            return;
        }
        QVariantMap userInfo;
        userInfo["user_id"] = userId;
        userInfo["user_name"] = userName;
        userInfo["account"] = account;
        userInfo["authUserId"] = userId;
        userInfo["authUserName"] = userName;
        userInfo["displayName"] = account;
        emit userSearchCompleted(userInfo);
    });
}

void CasdoorHelper::performLocalCleanup()
{
    m_sessionExpiryTimer.stop();
    m_oauthState.clear();
    m_currentToken.clear();
    m_currentIdToken.clear();
    m_currentRefreshToken.clear();
    m_sessionToken.clear();
    m_sessionOwner.clear();
}

void CasdoorHelper::logout()
{
    ++m_sessionGeneration;
    clearAuthExchangeState();
    SessionStore::clear(m_sessionFilePath);
    performLocalCleanup();
    emit logoutCompleted();
}
