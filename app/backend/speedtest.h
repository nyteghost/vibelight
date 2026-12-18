#pragma once

#include <QObject>
#include <QSslCertificate>
#include <QString>
#include <QUrl>
#include <atomic>
#include <optional>

struct SpeedLeg
{
    std::optional<double> mbps;
    int httpStatus = 0;
    QString error;
};

// Measures network legs for the bitrate bottleneck check. Every leg is a blocking call meant for
// a worker thread: it creates its own QNetworkAccessManager and QEventLoop in the calling thread.
// cancel() is safe to call from any thread.
class SpeedTester : public QObject
{
    Q_OBJECT

public:
    // serverCert is the host's pinned certificate, used the same way NvHTTP uses it.
    SpeedTester(QUrl hostHttpsBase, QString uniqueId, QSslCertificate serverCert);

    SpeedLeg hostDown(int seconds = 6, int connections = 4);
    SpeedLeg hostUp(int seconds = 6, int connections = 4);
    // Returns false if the request failed (status != 200 or unreadable reply); httpStatus is set on both legs.
    bool hostInternet(SpeedLeg& up, SpeedLeg& down);

    // One 1-byte download from the host's speed-test route, sent before any measurement traffic.
    // Returns the HTTP status (409 when a stream is active, 404 on hosts without the route), even if
    // the body stalls. 200 only once the byte has arrived; a stalled or empty 200, a network
    // error, timeout or cancel return 0.
    int hostPreflight(int timeoutMs = 5000);
    SpeedLeg cloudflareDown(int seconds = 6, int connections = 4);
    SpeedLeg cloudflareUp(int seconds = 6, int connections = 4);

    void cancel() { m_Cancel = true; }
    bool isCancelled() const { return m_Cancel; }
    const std::atomic<bool>& cancelToken() const { return m_Cancel; }

private:
    SpeedLeg runStreamLeg(const char* name, bool host, bool upload, const QUrl& url,
                          const QByteArray& body, int seconds, int connections);
    QUrl hostUrl(const QString& path, const QString& extraQuery = QString()) const;
    const QByteArray& hostUploadBody();

    QUrl m_HostBase;
    QString m_UniqueId;
    QSslCertificate m_ServerCert;
    QByteArray m_HostUploadBody;
    std::atomic<bool> m_Cancel{false};
};
