#include <QUuid>
#include "speedtest.h"

#include "identitymanager.h"
#include "streaming/vibelight_logic.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <functional>
#include <memory>

namespace {

constexpr qint64 kHostDownBytes = 268435456;     // 256 MiB, the host's cap
constexpr int kHostUploadBytes = 8 * 1024 * 1024;
constexpr int kCloudflareBytes = 25000000;       // Cloudflare rejects larger requests
constexpr int kInternetTimeoutMs = 20000;

QByteArray randomBytes(int size)
{
    QByteArray data(size, Qt::Uninitialized);
    QRandomGenerator::global()->fillRange(reinterpret_cast<quint32*>(data.data()), size / 4);
    return data;
}

QString legText(const SpeedLeg& leg)
{
    return QString("mbps=%1 http=%2 error=%3")
        .arg(leg.mbps ? QString::number(*leg.mbps, 'f', 1) : QString("none"))
        .arg(leg.httpStatus)
        .arg(leg.error.isEmpty() ? QString("-") : leg.error);
}

// HTTP/2 would multiplex all connections of a leg over one socket.
void disableMultiplexing(QNetworkRequest& request)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
}

void configureHostRequest(QNetworkRequest& request)
{
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
    disableMultiplexing(request);
}

// Same pinned-cert rule as NvHTTP::handleSslErrors, plus a check that the peer really presented it.
void pinHostCertificate(QNetworkAccessManager& nam, const QSslCertificate& pinned)
{
    QObject::connect(&nam, &QNetworkAccessManager::sslErrors, &nam,
                     [pinned](QNetworkReply* reply, const QList<QSslError>& errors) {
        if (pinned.isNull()) {
            return;
        }
        for (const QSslError& error : errors) {
            if (pinned != error.certificate()) {
                return;
            }
        }
        reply->ignoreSslErrors(errors);
    });
    QObject::connect(&nam, &QNetworkAccessManager::encrypted, &nam, [pinned](QNetworkReply* reply) {
        if (pinned.isNull() || reply->sslConfiguration().peerCertificate() != pinned) {
            reply->abort();
        }
    });
}

} // namespace

SpeedTester::SpeedTester(QUrl hostHttpsBase, QString uniqueId, QSslCertificate serverCert)
    : m_HostBase(std::move(hostHttpsBase)),
      m_UniqueId(std::move(uniqueId)),
      m_ServerCert(std::move(serverCert))
{
}

QUrl SpeedTester::hostUrl(const QString& path, const QString& extraQuery) const
{
    QUrl url(m_HostBase);
    url.setPath(path);
    QString query = extraQuery;
    if (!query.isEmpty()) {
        query += '&';
    }
    query += "uniqueid=" + m_UniqueId;
    url.setQuery(query);
    return url;
}

const QByteArray& SpeedTester::hostUploadBody()
{
    if (m_HostUploadBody.isEmpty()) {
        m_HostUploadBody = randomBytes(kHostUploadBytes);
    }
    return m_HostUploadBody;
}

SpeedLeg SpeedTester::hostDown(int seconds, int connections)
{
    return runStreamLeg("host-down", true, false,
                        hostUrl("/actions/speedtest/down", QString("bytes=%1").arg(kHostDownBytes)),
                        QByteArray(), seconds, connections);
}

SpeedLeg SpeedTester::hostUp(int seconds, int connections)
{
    return runStreamLeg("host-up", true, true, hostUrl("/actions/speedtest/up"),
                        hostUploadBody(), seconds, connections);
}

SpeedLeg SpeedTester::cloudflareDown(int seconds, int connections)
{
    return runStreamLeg("cloudflare-down", false, false,
                        QUrl(QString("https://speed.cloudflare.com/__down?bytes=%1").arg(kCloudflareBytes)),
                        QByteArray(), seconds, connections);
}

SpeedLeg SpeedTester::cloudflareUp(int seconds, int connections)
{
    return runStreamLeg("cloudflare-up", false, true, QUrl("https://speed.cloudflare.com/__up"),
                        randomBytes(kCloudflareBytes), seconds, connections);
}

SpeedLeg SpeedTester::runStreamLeg(const char* name, bool host, bool upload, const QUrl& url,
                                   const QByteArray& body, int seconds, int connections)
{
    if (m_Cancel) {
        // Cancelled before it began: send nothing.
        SpeedLeg skipped;
        skipped.error = "cancelled";
        return skipped;
    }
    qInfo() << "[speedtest]" << name << "start seconds=" << seconds << "connections=" << connections;

    const qint64 deadlineMs = qint64(seconds) * 1000;
    QElapsedTimer clock;
    clock.start();
    vibelight::RateMeter meter(0, std::min<qint64>(1000, deadlineMs / 4));

    QEventLoop loop;
    QSet<QNetworkReply*> replies;
    bool stopping = false;
    bool cancelled = false;
    bool okSeen = false;
    bool failed = false;   // any reply refused or broken (not our own abort)
    int failedStatus = 0;
    QString firstError;

    // Declared after everything the reply lambdas capture, so it is destroyed first and takes any
    // remaining replies (its children) with it.
    QNetworkAccessManager nam;
    if (host) {
        nam.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        pinHostCertificate(nam, m_ServerCert);
    }

    std::function<void()> startOne = [&]() {
        if (stopping) {
            return;
        }
        QNetworkRequest request(url);
        if (host) {
            configureHostRequest(request);
        } else {
            request.setHeader(QNetworkRequest::UserAgentHeader, "Vibelight-speedtest");
            disableMultiplexing(request);
        }
        if (upload) {
            request.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
        }
        QNetworkReply* reply = upload ? nam.post(request, body) : nam.get(request);
        replies.insert(reply);

        if (upload) {
            QObject::connect(reply, &QNetworkReply::uploadProgress, reply, [&, reply](qint64 sent, qint64) {
                const qint64 last = reply->property("sent").toLongLong();
                if (sent > last) {
                    if (clock.elapsed() <= deadlineMs) {
                        meter.add(quint64(sent - last), quint64(clock.elapsed()));
                    }
                    reply->setProperty("sent", sent);
                }
            });
        } else {
            QObject::connect(reply, &QNetworkReply::readyRead, reply, [&, reply]() {
                const QByteArray chunk = reply->readAll();
                // Only a 200 reply carries test data; an error body must not count as throughput.
                if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
                    okSeen = true;
                    if (clock.elapsed() <= deadlineMs) {
                        meter.add(quint64(chunk.size()), quint64(clock.elapsed()));
                    }
                }
            });
        }

        QObject::connect(reply, &QNetworkReply::finished, reply, [&, reply]() {
            replies.remove(reply);
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (!stopping && status == 200 && reply->error() != QNetworkReply::NoError) {
                failed = true;
                if (firstError.isEmpty()) firstError = reply->errorString();
            } else if (status == 200) {
                okSeen = true;
            } else if (status != 0) {
                if (failedStatus == 0) {
                    failedStatus = status;
                    firstError = QString("HTTP %1").arg(status);
                }
            } else if (!stopping && reply->error() != QNetworkReply::NoError) {
                failed = true;
                if (firstError.isEmpty()) {
                    firstError = reply->errorString();
                }
            }
            if (status != 200 && status != 0) {
                failed = true;
            }
            const bool again = !stopping && status == 200 && reply->error() == QNetworkReply::NoError;
            reply->deleteLater();
            if (again) {
                startOne();
            }
            if (!stopping && replies.isEmpty()) {
                stopping = true;
                loop.quit();
            }
        });
    };

    auto stopAll = [&]() {
        stopping = true;
        const QList<QNetworkReply*> open = replies.values();
        for (QNetworkReply* reply : open) {
            reply->abort();
        }
        loop.quit();
    };

    QTimer timer;
    timer.setInterval(100);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        if (m_Cancel) {
            cancelled = true;
            stopAll();
        } else if (clock.elapsed() >= deadlineMs) {
            stopAll();
        }
    });
    timer.start();

    for (int i = 0; i < connections; i++) {
        startOne();
    }
    if (!replies.isEmpty()) {
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }

    SpeedLeg leg;
    if (cancelled) {
        leg.error = "cancelled";
    } else if (failed) {
        // A refused or broken connection makes the measurement untrustworthy: report it as not measured.
        leg.httpStatus = failedStatus;
        leg.error = firstError;
    } else {
        leg.mbps = meter.mbps(quint64(std::min<qint64>(clock.elapsed(), deadlineMs)));
        leg.httpStatus = okSeen ? 200 : 0;
        if (!leg.mbps) {
            leg.error = firstError.isEmpty() ? QString("no data received") : firstError;
        }
    }
    qInfo() << "[speedtest]" << name << "end" << legText(leg);
    return leg;
}

int SpeedTester::hostPreflight(int timeoutMs)
{
    if (m_Cancel) {
        return 0;
    }

    QElapsedTimer clock;
    clock.start();
    QEventLoop loop;
    QNetworkAccessManager nam;
    nam.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    pinHostCertificate(nam, m_ServerCert);

    QNetworkRequest request(hostUrl("/actions/speedtest/down", "bytes=1"));
    configureHostRequest(request);
    QNetworkReply* reply = nam.get(request);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);

    QTimer timer;
    timer.setInterval(100);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        if (m_Cancel || clock.elapsed() >= timeoutMs) {
            loop.quit();
        }
    });
    timer.start();
    if (!reply->isFinished()) {
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }

    const bool finished = reply->isFinished();
    // Read the status before any abort: a refusal whose headers arrived but whose body stalled
    // (409 a stream is active) must not turn into "no answer".
    int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    // A 200 only counts once the requested byte has actually arrived: headers alone (stalled or
    // empty body) are not a completed admission and must not clear a busy hint.
    const bool completedOk = finished && reply->error() == QNetworkReply::NoError && reply->readAll().size() >= 1;
    if (status == 200 && !completedOk) {
        status = 0;
    }
    if (!finished) {
        reply->abort();
    }
    delete reply;
    qInfo() << "[speedtest] host-preflight http=" << status << (finished ? "" : "(no answer)");
    return status;
}

bool SpeedTester::hostInternet(SpeedLeg& up, SpeedLeg& down)
{
    up = SpeedLeg();
    down = SpeedLeg();
    if (m_Cancel) {
        up.error = down.error = "cancelled";
        return false;
    }
    qInfo() << "[speedtest] host-internet start";

    QElapsedTimer clock;
    clock.start();
    QEventLoop loop;
    QNetworkAccessManager nam;
    nam.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    pinHostCertificate(nam, m_ServerCert);

    const auto runId = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    QNetworkRequest request(hostUrl("/actions/speedtest/internet"));
    request.setRawHeader("X-Vibe-Test-Id", runId);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    configureHostRequest(request);
    QNetworkReply* reply = nam.get(request);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);

    bool cancelled = false;
    QTimer timer;
    timer.setInterval(100);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        if (m_Cancel) {
            cancelled = true;
            loop.quit();
        } else if (clock.elapsed() >= kInternetTimeoutMs) {
            loop.quit();
        }
    });
    timer.start();
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    const bool finished = reply->isFinished();
    if (!finished) {
        reply->abort();
    }
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString networkError = reply->errorString();
    const QByteArray data = reply->readAll();
    delete reply;

    auto fail = [&](const QString& error) {
        up.httpStatus = down.httpStatus = status;
        up.error = down.error = error;
        qInfo() << "[speedtest] host-internet end failed http=" << status << "error=" << error;
        return false;
    };

    if (!finished) {
        // Best effort for compatible hosts. Never retry a stale cancellation.
        QNetworkRequest stop(hostUrl("/actions/speedtest/cancel"));
        configureHostRequest(stop);
        stop.setRawHeader("X-Vibe-Test-Id", runId);
        stop.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        QEventLoop wait;
        auto* cancelReply = nam.post(stop, QByteArray());
        QObject::connect(cancelReply, &QNetworkReply::finished, &wait, &QEventLoop::quit);
        QTimer::singleShot(1000, &wait, &QEventLoop::quit);
        if (!cancelReply->isFinished()) wait.exec(QEventLoop::ExcludeUserInputEvents);
        if (!cancelReply->isFinished()) cancelReply->abort();
    }
    if (cancelled) {
        return fail("cancelled");
    }
    if (!finished) {
        return fail("timed out");
    }
    if (status != 200) {
        return fail(status != 0 ? QString("HTTP %1").arg(status) : networkError);
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (!doc.isObject()) {
        return fail("unreadable reply");
    }
    const QJsonObject obj = doc.object();
    const QString error = obj.value("error").toString();
    for (SpeedLeg* leg : {&up, &down}) {
        leg->httpStatus = 200;
        leg->error = error;
    }
    if (obj.value("up_mbps").isDouble()) {
        up.mbps = obj.value("up_mbps").toDouble();
    }
    if (obj.value("down_mbps").isDouble()) {
        down.mbps = obj.value("down_mbps").toDouble();
    }
    qInfo() << "[speedtest] host-internet end up:" << legText(up) << "down:" << legText(down);
    return true;
}
