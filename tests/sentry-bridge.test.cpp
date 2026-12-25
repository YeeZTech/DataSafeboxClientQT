// Compiles the production bridge against sentry-native. The custom transport owns
// every envelope in memory; Crashpad is disabled and no network transport exists.
#include "SentryBridge.h"
#include <QAtomicInt>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextStream>
#include <QtTest>
#include <atomic>
#include <sentry.h>
#include <thread>
#include <vector>

#include "sentry-routing.generated.h"

namespace
{
struct CapturedAttachment
{
    QString filename;
    QString contentType;
    QByteArray data;
};

struct CapturedFeedback
{
    QJsonObject envelopeHeader;
    QJsonObject event;
    QList<CapturedAttachment> attachments;
};

struct RecordingTransport
{
    QMutex mutex;
    QList<QJsonObject> events;
    QList<QJsonObject> logs;
    QList<CapturedFeedback> feedbacks;
    std::atomic<int> flushes{0};

    static void send(sentry_envelope_t *envelope, void *state)
    {
        auto &self = *static_cast<RecordingTransport *>(state);
        QMutexLocker lock(&self.mutex);
        const sentry_value_t event = sentry_envelope_get_event(envelope);
        if (!sentry_value_is_null(event))
        {
            char *json = sentry_value_to_json(event);
            self.events.append(QJsonDocument::fromJson(json).object());
            sentry_free(json);
        }
        size_t size = 0;
        char *serialized = sentry_envelope_serialize(envelope, &size);
        const QByteArray bytes(serialized, static_cast<qsizetype>(size));
        sentry_free(serialized);
        const qsizetype firstNewline = bytes.indexOf('\n');
        const QJsonObject envHeader =
            firstNewline > 0 ? QJsonDocument::fromJson(bytes.left(firstNewline)).object() : QJsonObject();
        bool hasFeedback = false;
        CapturedFeedback feedback;
        feedback.envelopeHeader = envHeader;
        qsizetype pos = firstNewline + 1;
        while (pos > 0 && pos < bytes.size())
        {
            const qsizetype end = bytes.indexOf('\n', pos);
            if (end < 0)
                break;
            const auto header = QJsonDocument::fromJson(bytes.mid(pos, end - pos)).object();
            const int length = header.value("length").toInt();
            const QByteArray itemPayload = bytes.mid(end + 1, length);
            const QString type = header.value("type").toString();
            if (type == "log")
            {
                const auto payload = QJsonDocument::fromJson(itemPayload).object();
                for (const auto &item : payload.value("items").toArray())
                    self.logs.append(item.toObject());
            }
            else if (type == "feedback")
            {
                hasFeedback = true;
                feedback.event = QJsonDocument::fromJson(itemPayload).object();
            }
            else if (type == "attachment")
            {
                feedback.attachments.append(CapturedAttachment{header.value("filename").toString(),
                                                               header.value("content_type").toString(), itemPayload});
            }
            pos = end + 1 + length;
            if (pos < bytes.size() && bytes.at(pos) == '\n')
                ++pos;
        }
        if (hasFeedback)
        {
            self.feedbacks.append(feedback);
        }
        sentry_envelope_free(envelope);
    }

    QList<QJsonObject> eventSnapshot()
    {
        QMutexLocker lock(&mutex);
        return events;
    }

    QList<QJsonObject> logSnapshot()
    {
        QMutexLocker lock(&mutex);
        return logs;
    }

    QList<CapturedFeedback> feedbackSnapshot()
    {
        QMutexLocker lock(&mutex);
        return feedbacks;
    }
};
} // namespace

class SentryBridgeTest : public QObject
{
    Q_OBJECT
    RecordingTransport transport;
    QTemporaryDir database;
    const QStringList diagnosticMessages{"Connection closed", "Host not found", "Insufficient balance",
                                         "Duplicate request", "File not found", "Encryption failed",
                                         "Payment confirmed"};

  private slots:
    void initTestCase()
    {
        QVERIFY(database.isValid());
        auto *options = sentry_options_new();
        sentry_options_set_dsn(options, "https://offline-test@127.0.0.1:1/1");
        sentry_options_set_database_path(options, database.path().toUtf8().constData());
        sentry_options_set_backend(options, nullptr);
        sentry_options_set_auto_session_tracking(options, 0);
        sentry_options_set_symbolize_stacktraces(options, 0);
        sentry_options_set_enable_logs(options, 1);
        auto *sink = sentry_transport_new(RecordingTransport::send);
        sentry_transport_set_state(sink, &transport);
        sentry_transport_set_startup_func(sink, [](const sentry_options_t *, void *) { return 0; });
        sentry_transport_set_flush_func(sink, [](uint64_t, void *state) {
            ++static_cast<RecordingTransport *>(state)->flushes;
            return 0;
        });
        sentry_options_set_transport(options, sink);
        QCOMPARE(sentry_init(options), 0);
        SentryBridge::setInitialized(true);
        SentryBridge::configureFeedback(QStringLiteral("https://offline-test@127.0.0.1:1/1"),
                                        QStringLiteral("datasafebox-client@1.1.6"), QStringLiteral("test"));
    }

    void diagnosticsRetainLogsAndBreadcrumbsWithoutIssuesOrFlush()
    {
        SentryBridge bridge;
        const int flushesBefore = transport.flushes.load();
        for (const auto &message : diagnosticMessages)
            bridge.recordMessage(message, message == "Payment confirmed" ? 0 : 2);
        SentryBridge::addBreadcrumb("dscc.notification", "error", "User cancelled", {{"operation_id", 123}});
        SentryBridge::addBreadcrumb("qt", "warning", "Font fallback");
        SentryBridge::addBreadcrumb("qt", "error", "Recoverable Qt critical");
        QVERIFY(transport.eventSnapshot().isEmpty());
        QCOMPARE(transport.flushes.load(), flushesBefore);
        SentryBridge::captureCritical("startup.qml_load_failed", "root_object_creation_failed",
                                      {{"url", "qrc:/Main.qml"}});
        const auto events = transport.eventSnapshot();
        QCOMPARE(events.size(), 1);
        const auto crumbs = events.first().value("breadcrumbs").toArray();
        for (const auto &message : diagnosticMessages)
        {
            bool found = false;
            for (const auto &crumb : crumbs)
                found |= crumb.toObject().value("message") == message;
            QVERIFY2(found, qPrintable("Missing breadcrumb: " + message));
        }
    }

    void criticalEventsHaveStableGroupingAndSeparateDetails()
    {
        const int before = transport.eventSnapshot().size();
        const QVariantMap details{{"operation_id", 123}, {"message", QString::fromUtf8("初始化失败")}};
        SentryBridge::captureCritical("core.initialization_failed", "database_not_ready", details);
        SentryBridge::captureCritical("core.initialization_failed", "database_not_ready",
                                      {{"operation_id", 999}, {"message", "Initialization failed"}});
        const auto events = transport.eventSnapshot();
        QCOMPARE(events.size(), before + 1);
        const auto event = events.last();
        QCOMPARE(event.value("level").toString(), "error");
        QCOMPARE(event.value("logger").toString(), "app.critical");
        QCOMPARE(event.value("message").toObject().value("formatted").toString(),
                 "core.initialization_failed: database_not_ready");
        QCOMPARE(event.value("fingerprint").toArray(),
                 QJsonArray({"core.initialization_failed", "database_not_ready"}));
        const auto tags = event.value("tags").toObject();
        QCOMPARE(tags.value("alert_worthy").toString(), "true");
        QCOMPARE(tags.value("event_key").toString(), "core.initialization_failed");
        QCOMPARE(tags.value("reason_code").toString(), "database_not_ready");
        QCOMPARE(event.value("extra").toObject(), QJsonObject::fromVariantMap(details));
    }

    void distinctReasonsAndKeysRemainReportable()
    {
        const int before = transport.eventSnapshot().size();
        SentryBridge::captureCritical("core.initialization_failed", "exception");
        SentryBridge::captureCritical("test:a", "b");
        SentryBridge::captureCritical("test", "a:b");
        QCOMPARE(transport.eventSnapshot().size(), before + 3);
    }

    void recoverableQtDiagnosticsStayLocalAndDoNotCreateIssues()
    {
        const int before = transport.eventSnapshot().size();
        QTemporaryFile file;
        QVERIFY(file.open());
        QTextStream stream(&file);
        g_logFile = &file;
        g_logStream = &stream;
        g_previousMessageHandler = [](QtMsgType, const QMessageLogContext &, const QString &) {};
        const auto reset = qScopeGuard([] {
            g_logFile = nullptr;
            g_logStream = nullptr;
        });
        sentryMessageHandler(QtWarningMsg, QMessageLogContext(), "Font fallback");
        sentryMessageHandler(QtCriticalMsg, QMessageLogContext(), "Host not found");
        sentryMessageHandler(QtCriticalMsg, QMessageLogContext(nullptr, 0, nullptr, "dscc"), "Duplicate request");
        QCOMPARE(transport.eventSnapshot().size(), before);
        QVERIFY(file.seek(0));
        const QByteArray localLog = file.readAll();
        QVERIFY(localLog.contains("Font fallback"));
        QVERIFY(localLog.contains("Host not found"));
        QVERIFY(localLog.contains("Duplicate request"));
    }

    void pipelineAndPluginRoutingCoalesceKnownFailures()
    {
        const int before = transport.eventSnapshot().size();
        QTemporaryFile file;
        QVERIFY(file.open());
        QTextStream stream(&file);
        g_logFile = &file;
        g_logStream = &stream;
        const auto reset = qScopeGuard([] {
            g_logFile = nullptr;
            g_logStream = nullptr;
        });
        for (int i = 0; i < 20; ++i)
        {
            sentryMessageHandler(QtWarningMsg, QMessageLogContext(), "MSL function for entry point main0 not found");
            sentryMessageHandler(QtWarningMsg, QMessageLogContext(), "Failed to build graphics pipeline state");
        }
        auto events = transport.eventSnapshot();
        QCOMPARE(events.size(), before + 1);
        QCOMPARE(events.last().value("fingerprint").toArray(),
                 QJsonArray({"render.pipeline_failed", "graphics_pipeline"}));
        QVERIFY(file.seek(0));
        const QByteArray localLog = file.readAll();
        QCOMPARE(localLog.count("graphics pipeline warnings suppressed"), 1);
        QCOMPARE(localLog.count("[WARN]"), 11);

        sentryMessageHandler(QtWarningMsg, QMessageLogContext(), "No WebView plug-in found!");
        sentryMessageHandler(QtCriticalMsg, QMessageLogContext(), "No WebView plug-in found!");
        events = transport.eventSnapshot();
        QCOMPARE(events.size(), before + 2);
        QCOMPARE(events.last().value("fingerprint").toArray(),
                 QJsonArray({"startup.webview_unavailable", "plugin_missing"}));
    }

    void fatalHandlerFlushesAndDelegatesWithoutSyntheticIssue()
    {
        static int fatalDelegations = 0;
        g_previousMessageHandler = [](QtMsgType type, const QMessageLogContext &, const QString &) {
            if (type == QtFatalMsg)
                ++fatalDelegations;
        };
        const int before = transport.eventSnapshot().size();
        const int flushes = transport.flushes.load();
        // Call the handler directly: invoking qFatal() would terminate the test process.
        sentryMessageHandler(QtFatalMsg, QMessageLogContext(), "Failed to build graphics pipeline state");
        QCOMPARE(transport.eventSnapshot().size(), before);
        QCOMPARE(transport.flushes.load(), flushes + 1);
        QCOMPARE(fatalDelegations, 1);
    }

    void concurrentCallsReportOncePerProcess()
    {
        const int before = transport.eventSnapshot().size();
        std::vector<std::thread> workers;
        std::atomic<bool> start{false};
        for (int i = 0; i < 24; ++i)
        {
            workers.emplace_back([i, &start] {
                while (!start.load())
                    std::this_thread::yield();
                for (int repeat = 0; repeat < 20; ++repeat)
                    SentryBridge::captureCritical("test.concurrent", "same_failure", {{"operation_id", i}});
            });
        }
        start.store(true);
        for (auto &worker : workers)
            worker.join();
        QCOMPARE(transport.eventSnapshot().size(), before + 1);
    }

    void unhandledEventsBypassBridgeDeduplication()
    {
        // This verifies the SDK event route, not actual Crashpad/minidump generation.
        // Native crash integration still requires a separate controlled crash test.
        const int before = transport.eventSnapshot().size();
        for (int i = 0; i < 2; ++i)
        {
            auto event = sentry_value_new_event();
            sentry_value_set_by_key(event, "level", sentry_value_new_string("fatal"));
            auto exception = sentry_value_new_exception("SyntheticUnhandled", "Offline regression test");
            auto mechanism = sentry_value_new_object();
            sentry_value_set_by_key(mechanism, "handled", sentry_value_new_bool(0));
            sentry_value_set_by_key(mechanism, "type", sentry_value_new_string("test"));
            sentry_value_set_by_key(exception, "mechanism", mechanism);
            sentry_event_add_exception(event, exception);
            sentry_capture_event(event);
        }
        const auto events = transport.eventSnapshot();
        QCOMPARE(events.size(), before + 2);
        QVERIFY(!events.last()
                     .value("exception")
                     .toObject()
                     .value("values")
                     .toArray()
                     .first()
                     .toObject()
                     .value("mechanism")
                     .toObject()
                     .value("handled")
                     .toBool(true));
    }

    void redactsSensitiveSecretsAcrossLogsBreadcrumbsAndEvents()
    {
        const QString fakeJwt = QStringLiteral("eyJhbGciOiJSUzI1NiJ9.eyJzdWIiOiJ1c2VyMTIzIn0.c2lnbmF0dXJlMTIzNDU2");
        const QString rawMsg =
            QStringLiteral("Error transferring https://sso.example/api/get-user?id=org/u&access_token=%1 "
                           "Authorization: Bearer secret-bearer-999 {\"client_token\":\"hvs.1234567890abcdef123456\","
                           "\"domainPriKey\":\"0xdeadbeef\",\"plaintext\":\"c2VjcmV0\",\"approveSign\":\"0xfeedface\","
                           "\"accessTokenLength\":42}")
                .arg(fakeJwt);

        const QString redacted = SentryBridge::redactText(rawMsg);
        QVERIFY(!redacted.contains(fakeJwt));
        QVERIFY(!redacted.contains("secret-bearer-999"));
        QVERIFY(!redacted.contains("hvs.1234567890abcdef123456"));
        QVERIFY(!redacted.contains("0xdeadbeef"));
        QVERIFY(!redacted.contains("c2VjcmV0"));
        QVERIFY(!redacted.contains("0xfeedface"));
        QVERIFY(redacted.contains("\"accessTokenLength\":42"));

        const QVariantMap redactedMap =
            SentryBridge::redactMap({{"client_token", "hvs.abcdef1234567890123456"},
                                     {"domainPriKey", "0xdeadbeef"},
                                     {"operation_id", 77},
                                     {"accessTokenLength", 128},
                                     {"message", QStringLiteral("Bearer %1").arg(fakeJwt)}});
        QCOMPARE(redactedMap.value("client_token").toString(), QStringLiteral("<redacted>"));
        QCOMPARE(redactedMap.value("domainPriKey").toString(), QStringLiteral("<redacted>"));
        QCOMPARE(redactedMap.value("operation_id").toInt(), 77);
        QCOMPARE(redactedMap.value("accessTokenLength").toInt(), 128);
        QVERIFY(!redactedMap.value("message").toString().contains(fakeJwt));

        QTemporaryFile file;
        QVERIFY(file.open());
        QTextStream stream(&file);
        g_logFile = &file;
        g_logStream = &stream;
        g_previousMessageHandler = [](QtMsgType, const QMessageLogContext &, const QString &) {};
        const auto reset = qScopeGuard([] {
            g_logFile = nullptr;
            g_logStream = nullptr;
        });

        sentryMessageHandler(QtWarningMsg, QMessageLogContext(), rawMsg);
        QVERIFY(file.seek(0));
        const QByteArray localLog = file.readAll();
        QVERIFY(!localLog.contains(fakeJwt.toUtf8()));
        QVERIFY(!localLog.contains("0xdeadbeef"));
        QVERIFY(!localLog.contains("hvs.1234567890abcdef123456"));

        const int before = transport.eventSnapshot().size();
        SentryBridge::captureCritical("test.redaction", "secret_check",
                                      {{"domainPriKey", "0xdeadbeef"}, {"detail", rawMsg}, {"operation_id", 9}});
        const auto events = transport.eventSnapshot();
        QCOMPARE(events.size(), before + 1);
        const QJsonObject extra = events.last().value("extra").toObject();
        QCOMPARE(extra.value("domainPriKey").toString(), QStringLiteral("<redacted>"));
        QCOMPARE(extra.value("operation_id").toInt(), 9);
        QVERIFY(!extra.value("detail").toString().contains(fakeJwt));
    }

    void feedbackEnvelopeIncludesLogsRedactionAndMetadata()
    {
        SentryBridge::setUser(QStringLiteral("user-42"), QStringLiteral("alice"), QStringLiteral("alice@example.com"));
        SentryBridge::setTag(QStringLiteral("language"), QStringLiteral("zh_cn"));
        SentryBridge::setContext(QStringLiteral("app"), {{QStringLiteral("app_version"), QStringLiteral("1.1.6")}});

        QTemporaryDir logDir;
        QVERIFY(logDir.isValid());

        const QString fakeJwt = QStringLiteral("eyJhbGciOiJSUzI1NiJ9.eyJzdWIiOiJ1c2VyMTIzIn0.c2lnbmF0dXJlMTIzNDU2");
        const QString clientLogPath = logDir.filePath(QStringLiteral("datasafebox-client.log"));
        {
            QFile f(clientLogPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(QStringLiteral("INFO startup ok\nAuthorization: Bearer %1\ndomainPriKey=0xdeadbeef\n")
                        .arg(fakeJwt)
                        .toUtf8());
        }

        const QString bigLogPath = logDir.filePath(QStringLiteral("oversized.log"));
        {
            QFile f(bigLogPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("HEAD_MARKER\n");
            const QByteArray chunk(1024, 'a');
            for (int i = 0; i < 2300; ++i)
            {
                f.write(chunk);
                f.write("\n");
            }
            f.write("TAIL_MARKER\n");
        }

        const QString emptyLogPath = logDir.filePath(QStringLiteral("empty.log"));
        {
            QFile f(emptyLogPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }

        const int before = transport.feedbackSnapshot().size();
        const QStringList paths = {clientLogPath, bigLogPath, emptyLogPath,
                                   logDir.filePath(QStringLiteral("missing.log"))};
        QVERIFY(SentryBridge::captureFeedback(QStringLiteral("上传失败 Bearer secret-token-999"), paths));

        const auto feedbacks = transport.feedbackSnapshot();
        QCOMPARE(feedbacks.size(), before + 1);
        const auto &fb = feedbacks.last();

        const QString eventId = fb.envelopeHeader.value("event_id").toString();
        QCOMPARE(eventId.size(), 32);
        QCOMPARE(fb.event.value("event_id").toString(), eventId);
        QCOMPARE(fb.event.value("type").toString(), QStringLiteral("feedback"));
        QCOMPARE(fb.event.value("level").toString(), QStringLiteral("info"));
        QCOMPARE(fb.event.value("release").toString(), QStringLiteral("datasafebox-client@1.1.6"));
        QCOMPARE(fb.event.value("environment").toString(), QStringLiteral("test"));

        const QJsonObject user = fb.event.value("user").toObject();
        QCOMPARE(user.value("id").toString(), QStringLiteral("user-42"));
        QCOMPARE(user.value("username").toString(), QStringLiteral("alice"));
        QCOMPARE(user.value("email").toString(), QStringLiteral("alice@example.com"));
        QCOMPARE(fb.event.value("tags").toObject().value("language").toString(), QStringLiteral("zh_cn"));

        const QJsonObject fbCtx = fb.event.value("contexts").toObject().value("feedback").toObject();
        QVERIFY(fbCtx.value("message").toString().startsWith(QStringLiteral("【问题反馈】上传失败")));
        QVERIFY(!fbCtx.value("message").toString().contains(QStringLiteral("secret-token-999")));
        QCOMPARE(fbCtx.value("name").toString(), QStringLiteral("alice"));
        QCOMPARE(fbCtx.value("contact_email").toString(), QStringLiteral("alice@example.com"));

        QCOMPARE(fb.attachments.size(), 2);
        QCOMPARE(fb.attachments.at(0).filename, QStringLiteral("user-42_1_datasafebox-client.log"));
        QCOMPARE(fb.attachments.at(0).contentType, QStringLiteral("text/plain"));
        QVERIFY(fb.attachments.at(0).data.contains("INFO startup ok"));
        QVERIFY(!fb.attachments.at(0).data.contains(fakeJwt.toUtf8()));
        QVERIFY(!fb.attachments.at(0).data.contains("0xdeadbeef"));

        QCOMPARE(fb.attachments.at(1).filename, QStringLiteral("user-42_2_oversized.log"));
        QVERIFY(fb.attachments.at(1).data.size() <= 2 * 1024 * 1024);
        QVERIFY(fb.attachments.at(1).data.contains("TAIL_MARKER"));
        QVERIFY(!fb.attachments.at(1).data.contains("HEAD_MARKER"));
    }

    void submitFeedbackAsyncCapsAttachmentsAndHandlesEdgeCases()
    {
        SentryBridge::clearUser();

        QTemporaryDir manyLogsDir;
        QVERIFY(manyLogsDir.isValid());
        for (int i = 0; i < 12; ++i)
        {
            QFile f(manyLogsDir.filePath(QStringLiteral("app_%1.log").arg(i)));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(QStringLiteral("line %1\n").arg(i).toUtf8());
        }

        SentryBridge bridge;
        bridge.setLogSources(manyLogsDir.path());
        QSignalSpy spy(&bridge, &SentryBridge::feedbackSubmitted);

        // Empty message rejected synchronously without emitting envelope.
        const int beforeEmpty = transport.feedbackSnapshot().size();
        bridge.submitFeedback(QStringLiteral("   "));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), false);
        QCOMPARE(transport.feedbackSnapshot().size(), beforeEmpty);

        // Uninitialized Sentry rejected synchronously.
        SentryBridge::setInitialized(false);
        bridge.submitFeedback(QStringLiteral("should fail when uninitialized"));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), false);
        QCOMPARE(transport.feedbackSnapshot().size(), beforeEmpty);
        SentryBridge::setInitialized(true);

        // Many logs capped at 8 attachments (so envelope stays within SENTRY_MAX_ENVELOPE_ITEMS=10).
        bridge.submitFeedback(QStringLiteral("测试异步提交与附件上限"));
        QVERIFY(spy.wait(5000));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), true);
        const auto feedbacks = transport.feedbackSnapshot();
        QCOMPARE(feedbacks.size(), beforeEmpty + 1);
        QCOMPARE(feedbacks.last().attachments.size(), 8);
        QVERIFY(feedbacks.last().attachments.first().filename.startsWith(QStringLiteral("unknown_1_")));
        QCOMPARE(
            feedbacks.last().event.value("contexts").toObject().value("feedback").toObject().value("name").toString(),
            QStringLiteral("用户反馈"));

        // Missing log directory degrades gracefully: still sends feedback with 0 attachments.
        bridge.setLogSources(manyLogsDir.filePath(QStringLiteral("does-not-exist")));
        bridge.submitFeedback(QStringLiteral("无日志目录降级测试"));
        QVERIFY(spy.wait(5000));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), true);
        const auto afterDegrade = transport.feedbackSnapshot();
        QCOMPARE(afterDegrade.size(), beforeEmpty + 2);
        QCOMPARE(afterDegrade.last().attachments.size(), 0);
    }

    void cleanupTestCase()
    {
        const int before = transport.eventSnapshot().size();
        // This SDK batches Logs independently of sentry_flush(); close drains them.
        QCOMPARE(sentry_close(), 0);
        QCOMPARE(transport.eventSnapshot().size(), before);
        const auto logs = transport.logSnapshot();
        for (const auto &message : diagnosticMessages)
        {
            bool found = false;
            for (const auto &log : logs)
                found |= log.value("body").toString().contains(message);
            QVERIFY2(found, qPrintable("Missing diagnostic log: " + message));
        }
    }
};

QTEST_GUILESS_MAIN(SentryBridgeTest)
#include "sentry-bridge.test.moc"
