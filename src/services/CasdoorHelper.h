#ifndef CASDOORHELPER_H
#define CASDOORHELPER_H

#include "AppConfig.h"
#include "SessionStore.h"
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

class QNetworkAccessManager;

class CasdoorHelper : public QObject
{
    Q_OBJECT
  public:
    explicit CasdoorHelper(QObject *parent = nullptr);
    static CasdoorHelper *instance();

    // Configuration
    const QString endpoint = QLatin1String(AppCfg::currentProfile().casdoorEndpoint);
    const QString clientId = QLatin1String(AppCfg::currentProfile().casdoorClientId);

    void setSessionFilePath(const QString &filePath);

    Q_INVOKABLE QString getSigninUrl();
    Q_INVOKABLE QString getRedirectUri() const
    {
        return redirectUri;
    }
    Q_INVOKABLE QString getStateValue() const
    {
        return m_oauthState;
    }
    Q_INVOKABLE QString getEndpoint() const
    {
        return endpoint;
    }
    Q_INVOKABLE void handleAuthCode(const QString &code, const QString &state = QString());
    Q_INVOKABLE bool tryRestoreSession();
    Q_INVOKABLE void checkSessionExpiry();
    Q_INVOKABLE void searchUser(const QString &username);
    Q_INVOKABLE void logout();

  signals:
    void loginSuccess(const QVariantMap &user);
    void loginFailed(const QString &errorMessage);
    void sessionExpired(const QString &reason);
    void logoutCompleted();
    void logoutFailed(const QString &errorMessage);
    void userSearchCompleted(const QVariantMap &userInfo);
    void userSearchFailed(const QString &errorMessage);

  private slots:
    void onLoginWatchdogTimeout();
    void onSessionExpiryTimeout();

  private:
    const QString redirectUri = QLatin1String(AppCfg::currentProfile().casdoorRedirectUri);

    QString m_sessionFilePath;
    QString m_oauthState;
    QString m_currentToken;
    QString m_currentIdToken;
    QString m_currentRefreshToken;
    QString m_sessionToken;
    QString m_sessionOwner;
    quint64 m_sessionGeneration = 0;
    bool m_authCodeExchangeInFlight = false;
    QString m_inFlightAuthCode;
    QTimer m_loginWatchdog;
    QTimer m_sessionExpiryTimer;

    QNetworkAccessManager *m_network;

    void clearAuthExchangeState();
    void callBackendLogin(const QString &code, const QString &state);
    void onBackendLoginFinished(const QByteArray &body, const QString &netError);
    void fetchCasdoorUserInfo(const QString &accessToken);
    void completeSessionLogin(const PersistedSession &session, bool persist);
    void validateRestoredSession(const QString &accessToken, quint64 generation);
    void scheduleExpiryCheck();
    void expireActiveSession(const QString &reason);
    void performLocalCleanup();
};

#endif // CASDOORHELPER_H
