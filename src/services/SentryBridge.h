#ifndef SENTRYBRIDGE_H
#define SENTRYBRIDGE_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class SentryBridge : public QObject
{
    Q_OBJECT
  public:
    explicit SentryBridge(QObject *parent = nullptr);

    Q_INVOKABLE void recordMessage(const QString &message, int level = 0);
    Q_INVOKABLE void submitFeedback(const QString &message);

    void setLogSources(const QString &logsDir, const QString &extraLogFile = QString());

    // C++-only helpers shared by main.cpp / DsccBridge / CasdoorHelper wiring so every call
    // site produces the same structured breadcrumb/event shape instead of ad-hoc strings.
    static void setInitialized(bool initialized);
    static bool isInitialized();
    static void configureFeedback(const QString &dsn, const QString &release, const QString &environment);
    static bool captureFeedback(const QString &message, const QStringList &logFilePaths = {});

    static void addBreadcrumb(const QString &category, const QString &level, const QString &message,
                              const QVariantMap &data = {});
    // Only explicit, user-blocking failures create Issues. Keys must be stable, untranslated
    // identifiers; variable diagnostic content belongs in details.
    static void captureCritical(const QString &eventKey, const QString &reasonCode, const QVariantMap &details = {});
    static void setUser(const QString &id, const QString &username, const QString &email);
    static void clearUser();
    static void setContext(const QString &key, const QVariantMap &data);
    static void setTag(const QString &key, const QString &value);

    // Populates the app/device/culture/runtime contexts and the machine-level tags that
    // sentry-native does not collect on its own. Call once, after sentry_init().
    static void installStartupContexts(const QString &appVersion);
    // Re-reads the volatile parts (process/system memory) so reports carry current figures.
    static void refreshRuntimeContext();

    // Redacts credentials, tokens, private keys, and signed approval payloads before
    // writing to local logs or transmitting telemetry to Sentry.
    static QString redactText(const QString &input);
    static QVariantMap redactMap(const QVariantMap &input);

  signals:
    void feedbackSubmitted(bool success, const QString &errorMessage);

  private:
    QString m_logsDir;
    QString m_extraLogFile;
    bool m_feedbackInFlight = false;
};

#endif // SENTRYBRIDGE_H
