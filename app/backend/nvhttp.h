#pragma once

#include "identitymanager.h"
#include "nvapp.h"
#include "nvaddress.h"
#include "launchwarning.h"
#include "streaming/video/pyrowave/pyrowavelinkpolicy.h"
#include "streaming/video/pyrowave/pyrowavebandwidth.h"
#include <atomic>
#include <functional>

#include <Limelight.h>

#include <QUrl>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <atomic>
#include <QJsonObject>

class NvComputer;

class NvDisplayMode
{
public:
    bool operator==(const NvDisplayMode& other) const
    {
        return width == other.width &&
                height == other.height &&
                refreshRate == other.refreshRate;
    }

    int width;
    int height;
    int refreshRate;
};
Q_DECLARE_TYPEINFO(NvDisplayMode, Q_PRIMITIVE_TYPE);

class GfeHttpResponseException : public std::exception
{
public:
    GfeHttpResponseException(int statusCode, QString message) :
        m_StatusCode(statusCode),
        m_StatusMessage(message.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_StatusMessage.constData();
    }

    const char* getStatusMessage() const
    {
        return m_StatusMessage.constData();
    }

    int getStatusCode() const
    {
        return m_StatusCode;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_StatusMessage) + " (Error " + QString::number(m_StatusCode) + ")";
    }

private:
    int m_StatusCode;
    QByteArray m_StatusMessage;
};

class QtNetworkReplyException : public std::exception
{
public:
    QtNetworkReplyException(QNetworkReply::NetworkError error, QString errorText) :
        m_Error(error),
        m_ErrorText(errorText.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_ErrorText.constData();
    }

    const char* getErrorText() const
    {
        return m_ErrorText.constData();
    }

    QNetworkReply::NetworkError getError() const
    {
        return m_Error;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_ErrorText) + " (Error " + QString::number(m_Error) + ")";
    }

private:
    QNetworkReply::NetworkError m_Error;
    QByteArray m_ErrorText;
};

class NvHTTP : public QObject
{
    Q_OBJECT

public:
    enum NvLogLevel {
        NVLL_NONE,
        NVLL_ERROR,
        NVLL_VERBOSE
    };

    explicit NvHTTP(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert, bool useTrueUid, QNetworkAccessManager* nam = nullptr);

    explicit NvHTTP(NvComputer* computer, QNetworkAccessManager* nam = nullptr);

    static
    int
    getCurrentGame(QString serverInfo);

    QString
    getServerInfo(NvLogLevel logLevel, bool fastFail = false);

    // Downloads a fixed-size probe from the paired host over pinned HTTPS.
    // Returns measured Mbps, or throws on an unsupported/failed request.
    int probePyroWaveDownloadMbps();

    // With burstFps set (PyroWaveUdpProbeBurstVersion 1), the host sends the
    // same packets as video frames at that cadence, paced at paceKbps in the
    // stream's 1 ms groups. Only loss is meaningful for those probes.
    PyroWaveLink::Result probePyroWaveUdp(int kbps, int packetSize, const std::atomic<bool>& cancelled,
                                        bool useHandshake = true, int burstFps = 0, int paceKbps = 0);

    static
    void
    verifyResponseStatus(QString xml);

    static
    QString
    getXmlString(QString xml,
                 QString tagName);

    static bool readPyroWaveTransport(const QString& serverInfo, pyrowave::bandwidth::transport_t& transport);

    static
    QByteArray
    getXmlStringFromHex(QString xml,
                        QString tagName);

    QString
    openConnectionToString(QUrl baseUrl,
                           QString command,
                           QString arguments,
                           int timeoutMs,
                           NvLogLevel logLevel = NvLogLevel::NVLL_VERBOSE);

    void setServerCert(QSslCertificate serverCert);
    void setAddress(NvAddress address);
    void setHttpsPort(uint16_t port);
    void setTrueUid(bool useTrueUid);

    NvAddress address();

    QSslCertificate serverCert();

    uint16_t httpPort();

    uint16_t httpsPort();

    static
    QVector<int>
    parseQuad(QString quad);

    // Call only after explicit user confirmation. Exactly one GET and one POST; no retries.
    void requestHostSleep();

    void
    quitApp();

    void
    startApp(QString verb,
             bool isGfe,
             int appId,
             PSTREAM_CONFIGURATION streamConfig,
             bool sops,
             bool localAudio,
             int gamepadMask,
             int playStationGamepadMask,
             bool persistGameControllersOnDisconnect,
             bool clientVrrRequested,
             QString& rtspSessionUrl,
             LaunchWarning::Warning& launchWarning,
             const QString& twoFactorCode = QString(),
             const QString& monitorId = QString());

    // Host-selection preflight (paired Vibebeam only). 200 verified, 470 needed,
    // 471 invalid, 472 locked, 473 unavailable; 0 for transport/other errors.
    // Must run on a worker thread; never stores the authenticator code.
    int checkHostTwoFactor(const QString& code, QString& error);

    // Clipboard sync with Apollo-style hosts such as Vibepollo (text only). Both return false and
    // fill in a short explanation when the host refuses or can't be reached.
    bool
    getClipboardText(QString& text, QString& error);

    bool
    setClipboardText(const QString& text, QString& error);

    // Changes the video bitrate of the running stream (Apollo-style hosts such as Vibebeam). Fills
    // in the bitrate the host actually applied (it may clamp), or a short explanation on failure.
    // Blocks for up to a few seconds, so call it from a worker thread.
    bool
    setRuntimeBitrate(int bitrateKbps, int& appliedKbps, QString& error);

    // Lists the monitors this host lets a client choose (Vibebeam hosts). ids[i] goes with names[i].
    // Blocks for up to a few seconds, so call it from a worker thread.
    bool
    getMonitors(QStringList& ids, QStringList& names, QString& error);

    // Sends one local file to the host's receive folder (Apollo-style hosts such as Vibebeam with
    // the "Upload files" permission). Blocks until the transfer ends, so call it from a worker
    // thread. Fills in the name the host saved it under, or a short explanation on failure.
    bool
    uploadFile(const QString& localPath, QString& savedName, QString& error,
               std::atomic<bool>* cancelled = nullptr, std::atomic<int>* progress = nullptr,
               qint64 hostMaxBytes = 0);

    // Download the newest file from the host's explicitly shared receive
    // folder (requires the host's Download files permission). Call on a worker.
    bool downloadNewestHostFile(QString& savedPath, QString& error);
    bool getHostFileList(QStringList& names, QString& error);
    bool downloadHostFile(const QString& name, QString& savedPath, QString& error,
                          std::atomic<bool>* cancelled = nullptr, std::atomic<int>* progress = nullptr);

    QVector<NvApp>
    getAppList();

    QImage
    getBoxArt(int appId);

    static
    QVector<NvDisplayMode>
    getDisplayModeList(QString serverInfo);

    QJsonObject streamingCheck();

    QUrl m_BaseUrlHttp;
    QUrl m_BaseUrlHttps;
private:
    void
    handleSslErrors(QNetworkReply* reply, const QList<QSslError>& errors);

    QNetworkReply*
    openConnection(QUrl baseUrl,
                   QString command,
                   QString arguments,
                   int timeoutMs,
                   NvLogLevel logLevel,
                   const std::function<QString(QNetworkReply*)>& receiveHeaders = {},
                   bool powerAction = false,
                   QNetworkAccessManager::Operation operation = QNetworkAccessManager::GetOperation,
                   QSslCertificate pairedServerCert = QSslCertificate(),
                   qint64 maxResponseBytes = 0);

    bool
    clipboardRequest(bool post, const QByteArray& body, QByteArray& response, QString& error);

    NvAddress m_Address;
    QNetworkAccessManager* m_Nam;
    QSslCertificate m_ServerCert;
    bool m_UseTrueUid;
};
