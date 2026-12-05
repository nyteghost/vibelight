#include <QRegularExpression>
#include "nvcomputer.h"
#include "pyrowaveudpprobe.h"
#include "poweractions.h"
#include <Limelight.h>

#include <QDebug>
#include <QUuid>
#include <QtNetwork/QNetworkReply>
#include <QEventLoop>
#include <QTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QUrlQuery>
#include <QXmlStreamReader>
#include <QSslKey>
#include <QImageReader>
#include <QtEndian>
#include <QNetworkProxy>
#include <QUdpSocket>
#include <stdexcept>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QStandardPaths>
#include <QDir>
#include <QTemporaryFile>
#include <QSettings>

#define FAST_FAIL_TIMEOUT_MS 2000
#define REQUEST_TIMEOUT_MS 5000
#define LAUNCH_TIMEOUT_MS 120000
#define RESUME_TIMEOUT_MS 30000
#define QUIT_TIMEOUT_MS 30000

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#define XML_NAME_EQUALS(x, y) ((x) == (y))
#else
#define XML_NAME_EQUALS(x, y) ((x) == (u##y))
#endif

NvHTTP::NvHTTP(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert, bool useTrueUid, QNetworkAccessManager* nam) :
    m_Nam(nam ? nam : new QNetworkAccessManager(this)),
    m_ServerCert(serverCert),
    m_UseTrueUid(useTrueUid)
{
    m_BaseUrlHttp.setScheme("http");
    m_BaseUrlHttps.setScheme("https");

    setAddress(address);
    setHttpsPort(httpsPort);

    // Never use a proxy server
    QNetworkProxy noProxy(QNetworkProxy::NoProxy);
    m_Nam->setProxy(noProxy);
}

NvHTTP::NvHTTP(NvComputer* computer, QNetworkAccessManager* nam) :
    NvHTTP(computer->activeAddress, computer->activeHttpsPort, computer->serverCert, !computer->isNvidiaServerSoftware, nam)
{
}

void NvHTTP::setServerCert(QSslCertificate serverCert)
{
    m_ServerCert = serverCert;
}

void NvHTTP::setAddress(NvAddress address)
{
    Q_ASSERT(!address.isNull());

    m_Address = address;

    m_BaseUrlHttp.setHost(address.address());
    m_BaseUrlHttps.setHost(address.address());

    m_BaseUrlHttp.setPort(address.port());
}

void NvHTTP::setHttpsPort(uint16_t port)
{
    m_BaseUrlHttps.setPort(port);
}

void NvHTTP::setTrueUid(bool useTrueUid)
{
    m_UseTrueUid = useTrueUid;
}

NvAddress NvHTTP::address()
{
    return m_Address;
}

QSslCertificate NvHTTP::serverCert()
{
    return m_ServerCert;
}

uint16_t NvHTTP::httpPort()
{
    return m_BaseUrlHttp.port();
}

uint16_t NvHTTP::httpsPort()
{
    return m_BaseUrlHttps.port();
}

QVector<int>
NvHTTP::parseQuad(QString quad)
{
    QVector<int> ret;

    // Return an empty vector for old GFE versions
    // that were missing GfeVersion.
    if (quad.isEmpty()) {
        return ret;
    }

    QStringList parts = quad.split(".");
    ret.reserve(parts.length());
    for (int i = 0; i < parts.length(); i++)
    {
        ret.append(parts.at(i).toInt());
    }

    return ret;
}

int
NvHTTP::getCurrentGame(QString serverInfo)
{
    // GFE 2.8 started keeping currentgame set to the last game played. As a result, it no longer
    // has the semantics that its name would indicate. To contain the effects of this change as much
    // as possible, we'll force the current game to zero if the server isn't in a streaming session.
    QString serverState = getXmlString(serverInfo, "state");
    if (serverState.endsWith("_SERVER_BUSY"))
    {
        return getXmlString(serverInfo, "currentgame").toInt();
    }
    else
    {
        return 0;
    }
}

QString
NvHTTP::getServerInfo(NvLogLevel logLevel, bool fastFail)
{
    QString serverInfo;

    // Check if we have a pinned cert and HTTPS port for this host yet
    if (!m_ServerCert.isNull() && httpsPort() != 0)
    {
        try
        {
            // Always try HTTPS first, since it properly reports
            // pairing status (and a few other attributes).
            serverInfo = openConnectionToString(m_BaseUrlHttps,
                                                "serverinfo",
                                                nullptr,
                                                fastFail ? FAST_FAIL_TIMEOUT_MS : REQUEST_TIMEOUT_MS,
                                                logLevel);
            // Throws if the request failed
            verifyResponseStatus(serverInfo);
        }
        catch (const GfeHttpResponseException& e)
        {
            if (e.getStatusCode() == 401)
            {
                // Certificate validation error, fallback to HTTP
                serverInfo = openConnectionToString(m_BaseUrlHttp,
                                                    "serverinfo",
                                                    nullptr,
                                                    fastFail ? FAST_FAIL_TIMEOUT_MS : REQUEST_TIMEOUT_MS,
                                                    logLevel);
                verifyResponseStatus(serverInfo);
            }
            else
            {
                // Rethrow real errors
                throw e;
            }
        }
    }
    else
    {
        // Only use HTTP prior to pairing or fetching HTTPS port
        serverInfo = openConnectionToString(m_BaseUrlHttp,
                                            "serverinfo",
                                            nullptr,
                                            fastFail ? FAST_FAIL_TIMEOUT_MS : REQUEST_TIMEOUT_MS,
                                            logLevel);
        verifyResponseStatus(serverInfo);

        // Populate the HTTPS port
        uint16_t httpsPort = getXmlString(serverInfo, "HttpsPort").toUShort();
        if (httpsPort == 0) {
            httpsPort = DEFAULT_HTTPS_PORT;
        }
        setHttpsPort(httpsPort);

        // If we just needed to determine the HTTPS port, we'll try again over
        // HTTPS now that we have the port number
        if (!m_ServerCert.isNull()) {
            return getServerInfo(logLevel, fastFail);
        }
    }

    return serverInfo;
}

int NvHTTP::probePyroWaveDownloadMbps()
{
    constexpr qint64 expectedBytes = 32LL * 1024 * 1024;
    if (m_ServerCert.isNull() || httpsPort() == 0) {
        throw QtNetworkReplyException(QNetworkReply::AuthenticationRequiredError,
                                      "A paired HTTPS host is required for PyroWave calibration");
    }
    QElapsedTimer clock;
    clock.start();
    QNetworkReply* reply = openConnection(m_BaseUrlHttps, "pyrowave-bandwidth-probe", nullptr,
                                         10000, NVLL_ERROR);
    const qint64 bytes = reply->readAll().size();
    delete reply;
    if (bytes != expectedBytes || clock.elapsed() <= 0) {
        throw QtNetworkReplyException(QNetworkReply::UnknownContentError,
                                      "Incomplete PyroWave bandwidth probe");
    }
    return qRound(bytes * 8.0 / clock.elapsed() / 1000.0);
}

PyroWaveLink::Result NvHTTP::probePyroWaveUdp(int kbps, int packetSize, const std::atomic<bool>& cancelled,
                                           bool useHandshake, int burstFps, int paceKbps)
{
    if (m_ServerCert.isNull() || httpsPort() == 0 || kbps < 5000 || kbps > 3000000 ||
        packetSize < 256 || packetSize > 1392 ||
        (burstFps && (burstFps < 10 || burstFps > 500 || paceKbps < kbps || paceKbps > 9999999))) {
        throw std::runtime_error("Invalid or unauthenticated PyroWave UDP probe");
    }
    QUdpSocket socket;
    const QHostAddress host = PyroWaveUdp::bindReceiver(socket, m_BaseUrlHttps.host(), cancelled);
    QUrl probeUrl = m_BaseUrlHttps;
    probeUrl.setHost(host.toString());
    socket.setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, 8 * 1024 * 1024);
    const QByteArray token = QUuid::createUuid().toRfc4122().toHex();
    PyroWaveUdp::ProbeHandshake handshake(socket, host, token, cancelled);
    PyroWaveLink::Result result;
    result.requestedKbps = kbps;
    result.expected = uint64_t(kbps) * PyroWaveLink::durationMs / (8 * (packetSize + 134));
    std::vector<int64_t> arrivals(result.expected, -1);
    std::vector<double> readDelays;
    readDelays.reserve(result.expected);
    PyroWaveUdp::ReceiverTiming timing(socket);
    result.kernelArrivalTimestamps = timing.usesKernelTimestamps();
    bool missingTimestamp = false;
    quint64 authenticatedPackets = 0;
    const auto receive = [&] {
        char packet[2048];
        // Bound a callback so HTTP completion/timeouts cannot starve if other
        // traffic arrives continuously. Cancellation still drains without grading.
        for (int count = 0; count < 4096 && socket.hasPendingDatagrams(); ++count) {
            QHostAddress source;
            quint16 sourcePort;
            qint64 arrivalUs;
            const auto bytes = timing.readDatagram(packet, sizeof(packet), &source, arrivalUs, &sourcePort);
            if (bytes < 0) break;
            if (bytes != packetSize + 48 ||
                (useHandshake ? !handshake.acceptsSource(source, sourcePort) : source != host) ||
                memcmp(packet, token.constData(), 32) != 0 || cancelled.load()) continue;
            handshake.receivedPacket();
            ++authenticatedPackets;
            const auto seq = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(packet + 32));
            if (seq < arrivals.size() && arrivals[seq] < 0) {
                if (arrivalUs < 0) { missingTimestamp = true; continue; }
                arrivals[seq] = arrivalUs;
                readDelays.push_back(timing.lastReadDelayUs() / 1000.0);
            }
        }
    };
    connect(&socket, &QUdpSocket::readyRead, &socket, receive);
    QTimer poll;
    connect(&poll, &QTimer::timeout, &socket, receive);
    poll.start(1);
    // ReadyRead continues draining UDP inside openConnection's event loop while
    // the host sends; the reliable response gives the count including lost tails.
    const std::function<QString(QNetworkReply*)> receiveHeaders = useHandshake ?
        std::function<QString(QNetworkReply*)>([&](QNetworkReply* response) {
            handshake.start(response->rawHeader("X-PyroWave-Udp-Port"));
            return handshake.errorString();
        }) : std::function<QString(QNetworkReply*)>();
    QNetworkReply* networkReply;
    try {
        networkReply = openConnection(probeUrl, "pyrowave-udp-probe",
            (QString("kbps=%1&port=%2&packetsize=%3&token=%4") + (useHandshake ? "&handshake=1" : "") +
             (burstFps ? QString("&fps=%1&pacekbps=%2").arg(burstFps).arg(paceKbps) : QString()))
                .arg(kbps).arg(socket.localPort()).arg(packetSize).arg(QString::fromLatin1(token)),
            6000, NVLL_ERROR, receiveHeaders);
    }
    catch (const QtNetworkReplyException& error) {
        if (error.getError() != QNetworkReply::TimeoutError || cancelled.load()) throw;
        const QString detail = useHandshake ? handshake.timeoutDescription(authenticatedPackets) :
            tr("Legacy probe to %1, receiver port %2, authenticated packets %3")
                .arg(host.toString()).arg(socket.localPort()).arg(authenticatedPackets);
        const QString message = tr("PyroWave UDP test timed out after 6000 ms: %1. No bandwidth recommendation is available.").arg(detail);
        qWarning().noquote() << message;
        throw QtNetworkReplyException(QNetworkReply::TimeoutError, message);
    }
    const QString reply = QString::fromUtf8(networkReply->readAll());
    delete networkReply;
    if (useHandshake && !handshake.started()) {
        throw std::runtime_error("Update Vibeshine to support the PyroWave UDP handshake");
    }
    if (!handshake.errorString().isEmpty()) throw std::runtime_error(handshake.errorString().toStdString());
    verifyResponseStatus(reply);
    bool validExpected = false, validSent = false, validElapsed = false;
    const auto expected = getXmlString(reply, "expected").toUInt(&validExpected);
    result.sent = getXmlString(reply, "sent").toUInt(&validSent);
    result.senderMs = getXmlString(reply, "elapsedMs").toDouble(&validElapsed);
    if (!validExpected || expected != result.expected || !validSent || result.sent > expected ||
        !validElapsed || !std::isfinite(result.senderMs)) {
        throw std::runtime_error("Invalid PyroWave UDP probe result");
    }
    // Optional host send diagnostics; older hosts omit them.
    bool validRetries = false, validSendError = false;
    const auto retries = getXmlString(reply, "sendRetries").toUInt(&validRetries);
    const auto sendError = getXmlString(reply, "lastSendError").toInt(&validSendError);
    if (validRetries) result.hostSendRetries = retries;
    if (validSendError) result.hostLastSendError = sendError;
    // Allow a bounded reordered tail; its delay is still scored against the
    // sender schedule, never forgiven as good throughput.
    QEventLoop drain;
    QTimer::singleShot(100, &drain, &QEventLoop::quit);
    drain.exec();
    receive();
    if (missingTimestamp) {
        throw std::runtime_error("PyroWave UDP packets arrived without valid kernel timestamps; calibration cannot grade delivery timing");
    }
    // Burst-v1 uses this exact wire charge for its 1 ms groups. Keep the
    // final group's holes visible even when its last packet arrived.
    const int burstWireBytes = packetSize + 48 + 8 +
        (host.protocol() == QAbstractSocket::IPv6Protocol ? 40 : 20) + 38;
    const uint32_t burstGroupPackets = (std::max)(1, paceKbps / 8 / burstWireBytes);
    PyroWaveLink::summarize(result, arrivals, burstFps, burstGroupPackets);
    if (!readDelays.empty()) {
        std::sort(readDelays.begin(), readDelays.end());
        result.receiverReadDelayP99Ms = readDelays[(readDelays.size() - 1) * 99 / 100];
    }
    return result;
}

void
NvHTTP::startApp(QString verb,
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
                 const QString& twoFactorCode,
                 const QString& monitorId)
{
    launchWarning = {};
    int riKeyId;

    memcpy(&riKeyId, streamConfig->remoteInputAesIv, sizeof(riKeyId));
    riKeyId = qFromBigEndian(riKeyId);

    QString response =
            openConnectionToString(m_BaseUrlHttps,
                                   verb,
                                   "appid="+QString::number(appId)+
                                   "&mode="+QString::number(streamConfig->width)+"x"+
                                   QString::number(streamConfig->height)+"x"+
                                   // Using an FPS value over 60 causes SOPS to default to 720p60,
                                   // so force it to 0 to ensure the correct resolution is set. We
                                   // used to use 60 here but that locked the frame rate to 60 FPS
                                   // on GFE 3.20.3. We don't need this hack for Sunshine.
                                   QString::number((streamConfig->fps > 60 && isGfe) ? 0 : streamConfig->fps)+
                                   "&additionalStates=1&sops="+QString::number(sops ? 1 : 0)+
                                   "&rikey="+QByteArray(streamConfig->remoteInputAesKey, sizeof(streamConfig->remoteInputAesKey)).toHex()+
                                   "&rikeyid="+QString::number(riKeyId)+
                                   ((streamConfig->supportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) ?
                                       "&hdrMode=1&clientHdrCapVersion=0&clientHdrCapSupportedFlagsInUint32=0&clientHdrCapMetaDataId=NV_STATIC_METADATA_TYPE_1&clientHdrCapDisplayData=0x0x0x0x0x0x0x0x0x0x0" :
                                        "")+
                                   "&localAudioPlayMode="+QString::number(localAudio ? 1 : 0)+
                                   "&surroundAudioInfo="+QString::number(SURROUNDAUDIOINFO_FROM_AUDIO_CONFIGURATION(streamConfig->audioConfiguration))+
                                   "&remoteControllersBitmap="+QString::number(gamepadMask)+
                                   "&gcmap="+QString::number(gamepadMask)+
                                   "&psmap="+QString::number(playStationGamepadMask)+
                                   "&gcpersist="+QString::number(persistGameControllersOnDisconnect ? 1 : 0)+
                                   // Tells VRR-aware hosts that this client paces playback from
                                   // RTP timestamps, so they can capture with precise frame timing
                                   // (Vibeshine: 1000 Hz virtual display in its Automatic mode).
                                   // Other hosts ignore unknown launch parameters.
                                   (clientVrrRequested ? "&clientVrrRequested=1" : "")+
                                   (twoFactorCode.isEmpty() ? QString() :
                                       "&vibebeam_2fa="+QString::fromLatin1(QUrl::toPercentEncoding(twoFactorCode)))+
                                   (monitorId.isEmpty() ? QString() :
                                    monitorId == "@virtual" ? QString("&virtualDisplay=1") :
                                       "&vibeMonitor="+QString::fromLatin1(QUrl::toPercentEncoding(monitorId)))+
                                   LiGetLaunchUrlQueryParameters(),
                                   LAUNCH_TIMEOUT_MS);

    qInfo() << "Launch response:" << response;

    // Throws if the request failed
    verifyResponseStatus(response);

    rtspSessionUrl = getXmlString(response, "sessionUrl0");
    launchWarning = LaunchWarning::parse(response);
}

void
NvHTTP::quitApp()
{
    QString response =
            openConnectionToString(m_BaseUrlHttps,
                                   "cancel",
                                   nullptr,
                                   QUIT_TIMEOUT_MS);

    qInfo() << "Quit response:" << response;

    // Throws if the request failed
    verifyResponseStatus(response);

    // Newer GFE versions will just return success even if quitting fails
    // if we're not the original requester.
    if (getCurrentGame(getServerInfo(NvHTTP::NVLL_ERROR)) != 0) {
        // Generate a synthetic GfeResponseException letting the caller know
        // that they can't kill someone else's stream.
        throw GfeHttpResponseException(599, "");
    }
}

QVector<NvDisplayMode>
NvHTTP::getDisplayModeList(QString serverInfo)
{
    QXmlStreamReader xmlReader(serverInfo);
    QVector<NvDisplayMode> modes;

    while (!xmlReader.atEnd()) {
        while (xmlReader.readNextStartElement()) {
            auto name = xmlReader.name();
            if (XML_NAME_EQUALS(name, "DisplayMode")) {
                modes.append(NvDisplayMode());
            }
            else if (!modes.isEmpty()) {
                if (XML_NAME_EQUALS(name, "Width")) {
                    modes.last().width = xmlReader.readElementText().toInt();
                }
                else if (XML_NAME_EQUALS(name, "Height")) {
                    modes.last().height = xmlReader.readElementText().toInt();
                }
                else if (XML_NAME_EQUALS(name, "RefreshRate")) {
                    modes.last().refreshRate = xmlReader.readElementText().toInt();
                }
            }
        }
    }

    return modes;
}

QVector<NvApp>
NvHTTP::getAppList()
{
    QString appxml = openConnectionToString(m_BaseUrlHttps,
                                            "applist",
                                            nullptr,
                                            REQUEST_TIMEOUT_MS,
                                            NvLogLevel::NVLL_ERROR);
    verifyResponseStatus(appxml);

    QXmlStreamReader xmlReader(appxml);
    QVector<NvApp> apps;
    while (!xmlReader.atEnd()) {
        while (xmlReader.readNextStartElement()) {
            auto name = xmlReader.name();
            if (XML_NAME_EQUALS(name, "App")) {
                // We must have a valid app before advancing to the next one
                if (!apps.isEmpty() && !apps.last().isInitialized()) {
                    qWarning() << "Invalid applist XML";
                    throw std::runtime_error("Invalid applist XML");
                }
                apps.append(NvApp());
            }
            else if (!apps.isEmpty()) {
                if (XML_NAME_EQUALS(name, "AppTitle")) {
                    // If an app has no name, Sunshine may send us <AppTitle/>,
                    // which readElementText() returns as a null QString.
                    // We want to treat this as an empty QString instead, so we
                    // will explicitly convert it. An empty string will satisfy
                    // NvApp's isInitialized() check.
                    QString name = xmlReader.readElementText();
                    if (name.isNull()) {
                        name = "";
                    }
                    apps.last().name = name;
                }
                else if (XML_NAME_EQUALS(name, "ID")) {
                    apps.last().id = xmlReader.readElementText().toInt();
                }
                else if (XML_NAME_EQUALS(name, "IsHdrSupported")) {
                    apps.last().hdrSupported = xmlReader.readElementText() == "1";
                }
                else if (XML_NAME_EQUALS(name, "IsAppCollectorGame")) {
                    apps.last().isAppCollectorGame = xmlReader.readElementText() == "1";
                }
            }
        }
    }

    return apps;
}

void
NvHTTP::verifyResponseStatus(QString xml)
{
    QXmlStreamReader xmlReader(xml);

    while (xmlReader.readNextStartElement())
    {
        if (XML_NAME_EQUALS(xmlReader.name(), "root"))
        {
            // Status code can be 0xFFFFFFFF in some rare cases on GFE 3.20.3, and
            // QString::toInt() will fail in that case, so use QString::toUInt()
            // and cast the result to an int instead.
            int statusCode = (int)xmlReader.attributes().value("status_code").toUInt();
            if (statusCode == 200)
            {
                // Successful
                return;
            }
            else
            {
                QString statusMessage = xmlReader.attributes().value("status_message").toString();
                if (statusCode != 401) {
                    // 401 is expected for unpaired PCs when we fetch serverinfo over HTTPS
                    qWarning() << "Request failed:" << statusCode << statusMessage;
                }
                if (statusCode == -1 && statusMessage == "Invalid") {
                    // Special case handling an audio capture error which GFE doesn't
                    // provide any useful status message for.
                    statusCode = 418;
                    statusMessage = tr("Missing audio capture device. Reinstalling GeForce Experience should resolve this error.");
                }
                throw GfeHttpResponseException(statusCode, statusMessage);
            }
        }
    }

    throw GfeHttpResponseException(-1, "Malformed XML (missing root element)");
}

QImage
NvHTTP::getBoxArt(int appId)
{
    QNetworkReply* reply = openConnection(m_BaseUrlHttps,
                                          "appasset",
                                          "appid="+QString::number(appId)+
                                          "&AssetType=2&AssetIdx=0",
                                          REQUEST_TIMEOUT_MS,
                                          NvLogLevel::NVLL_VERBOSE);
    QImage image = QImageReader(reply).read();
    delete reply;

    return image;
}

bool NvHTTP::readPyroWaveTransport(const QString& serverInfo, pyrowave::bandwidth::transport_t& transport)
{
    bool validFec, validParity;
    const int fec = getXmlString(serverInfo, "PyroWaveCriticalFecPercentage").toInt(&validFec);
    const int parity = getXmlString(serverInfo, "PyroWaveMinParityShards").toInt(&validParity);
    if (!validFec || fec < 0 || fec > 255 || !validParity || parity < 0 || parity > 255) return false;
    transport.critical_fec_percentage = fec;
    transport.min_parity_shards = parity;
    return true;
}

QByteArray
NvHTTP::getXmlStringFromHex(QString xml,
                            QString tagName)
{
    return QByteArray::fromHex(getXmlString(xml, tagName).toUtf8());
}

QString
NvHTTP::getXmlString(QString xml,
                     QString tagName)
{
    QXmlStreamReader xmlReader(xml);

    while (!xmlReader.atEnd())
    {
        if (xmlReader.readNext() != QXmlStreamReader::StartElement)
        {
            continue;
        }

        if (xmlReader.name() == tagName)
        {
            return xmlReader.readElementText();
        }
    }

    return QString();
}

void NvHTTP::handleSslErrors(QNetworkReply* reply, const QList<QSslError>& errors)
{
    bool ignoreErrors = true;

    if (m_ServerCert.isNull()) {
        // We should never make an HTTPS request without a cert
        Q_ASSERT(!m_ServerCert.isNull());
        return;
    }

    for (const QSslError& error : errors) {
        if (m_ServerCert != error.certificate()) {
            ignoreErrors = false;
            break;
        }
    }

    if (ignoreErrors) {
        reply->ignoreSslErrors(errors);
    }
}

void NvHTTP::requestHostSleep()
{
    // Keep both requests bound to the endpoint and identity confirmed by the user.
    const auto pairedServerCert = m_ServerCert;
    const auto endpoint = m_BaseUrlHttps;
    if (pairedServerCert.isNull()) throw std::runtime_error("Pair with the host before requesting sleep.");
    // Tokens are obtained only after confirmation and never retained for a retry.
    auto* discovery = openConnection(endpoint, "power-actions/v1", {},
                                     REQUEST_TIMEOUT_MS, NVLL_NONE, {}, true,
                                     QNetworkAccessManager::GetOperation, pairedServerCert);
    const QString capabilityXml = QString::fromUtf8(discovery->readAll());
    const int discoveryStatus = discovery->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    delete discovery;
    if (discoveryStatus != 200) throw std::runtime_error("The host rejected sleep discovery.");
    const QString token = PowerActions::confirmedToken(capabilityXml);
    auto* action = openConnection(endpoint, "power-actions/v1/sleep", "token=" + token,
                                  REQUEST_TIMEOUT_MS, NVLL_NONE, {}, true,
                                  QNetworkAccessManager::PostOperation, pairedServerCert);
    const QString acceptanceXml = QString::fromUtf8(action->readAll());
    const int actionStatus = action->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    delete action;
    if (actionStatus != 202 || !PowerActions::accepted(acceptanceXml))
        throw std::runtime_error("The host did not acknowledge sleep acceptance. Confirm again before another attempt.");
}

bool
NvHTTP::clipboardRequest(bool post, const QByteArray& body, QByteArray& response, QString& error)
{
    const char* method = post ? "POST" : "GET";
    if (m_ServerCert.isNull() || m_BaseUrlHttps.port(0) == 0) {
        error = "this host isn't paired over HTTPS";
        qWarning() << "[clipboard]" << method << "not sent:" << error
                   << "serverCertKnown=" << !m_ServerCert.isNull()
                   << "httpsPort=" << m_BaseUrlHttps.port(0)
                   << "host=" << m_BaseUrlHttps.host();
        return false;
    }

    QUrl url(m_BaseUrlHttps);
    url.setPath("/actions/clipboard");
    url.setQuery("type=text&uniqueid=" + (m_UseTrueUid ? IdentityManager::get()->getUniqueId() : "0123456789ABCDEF") +
                 "&uuid=" + QUuid::createUuid().toRfc4122().toHex());

    QNetworkRequest request(url);
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "text/plain; charset=utf-8");

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    // Never log the clipboard text itself or the request id; only sizes and outcomes.
    qInfo() << "[clipboard]" << method << url.scheme() + "://" + url.host() + ":" + QString::number(url.port())
                                       + url.path() + "?type=text"
            << "bodyBytes=" << body.size() << "qt=" << qVersion();
    QElapsedTimer clipTimer;
    clipTimer.start();

    QStringList sslProblems;
    auto sslLogConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this,
                                    [&sslProblems](QNetworkReply*, const QList<QSslError>& errors) {
        for (const QSslError& e : errors) {
            sslProblems << e.errorString();
        }
    });
    auto sslErrorsConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    QNetworkReply* reply = post ? m_Nam->post(request, body) : m_Nam->get(request);

    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    QTimer::singleShot(4000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    const bool timedOut = !reply->isFinished();
    if (timedOut) {
        reply->abort();
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    m_Nam->clearAccessCache();
#endif
    disconnect(sslErrorsConnection);
    disconnect(sslLogConnection);

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();
    const QString networkErrorText = reply->errorString();
    const QString responseType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
    response = reply->readAll();
    delete reply;

    qInfo() << "[clipboard]" << method << "finished in" << clipTimer.elapsed() << "ms"
            << "timedOut=" << timedOut << "httpStatus=" << status
            << "networkError=" << (int)networkError << networkErrorText
            << "responseBytes=" << response.size() << "contentType=" << responseType
            << "sslProblemsIgnoredOrSeen=" << sslProblems;
    if (status >= 400 && !response.isEmpty() && response.size() < 400) {
        qWarning() << "[clipboard] host error body:" << QString::fromUtf8(response).simplified();
    }

    if (timedOut) {
        error = "the host didn't answer";
        qWarning() << "[clipboard] failed:" << error << "(4 s timeout; check the host is reachable on its HTTPS port)";
        return false;
    }
    if (status == 401 || status == 403) {
        error = (status == 401)
                ? "the host refused it. Allow clipboard access for this client in the host's web UI"
                : "the host says this client isn't streaming right now";
        return false;
    }
    if (networkError != QNetworkReply::NoError || (status != 0 && status >= 400)) {
        if (status == 404) {
            error = "this host doesn't support clipboard sync (it needs Vibepollo or another Apollo-style host)";
        }
        else {
            error = "request failed (" + QString::number(status != 0 ? status : (int)networkError) + ")";
        }
        return false;
    }

    return true;
}

int
NvHTTP::checkHostTwoFactor(const QString& code, QString& error)
{
    error.clear();
    if (m_ServerCert.isNull() || m_BaseUrlHttps.port(0) == 0) {
        error = tr("The host isn't paired over HTTPS.");
        return 0;
    }
    const QByteArray codeBytes = code.trimmed().toUtf8();
    if (codeBytes.size() > 64) {
        error = tr("The two-factor code is too long.");
        return 0;
    }

    QUrl url(m_BaseUrlHttps);
    url.setPath("/actions/two-factor");
    url.setQuery("uniqueid=" + (m_UseTrueUid ? IdentityManager::get()->getUniqueId() : "0123456789ABCDEF") +
                 "&uuid=" + QUuid::createUuid().toRfc4122().toHex());
    QNetworkRequest request(url);
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "text/plain; charset=utf-8");
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    const auto errors = connect(m_Nam, &QNetworkAccessManager::sslErrors,
                                this, &NvHTTP::handleSslErrors);
    // The code is sent in the POST body, not exposed in a URL or log entry.
    QNetworkReply* reply = codeBytes.isEmpty() ? m_Nam->get(request) : m_Nam->post(request, codeBytes);
    const QSslCertificate pinned = m_ServerCert;
    connect(reply, &QNetworkReply::encrypted, reply, [reply, pinned]() {
        if (pinned.isNull() || reply->sslConfiguration().peerCertificate() != pinned) reply->abort();
    });
    constexpr qint64 maxResponseBytes = 4096;
    connect(reply, &QNetworkReply::readyRead, reply, [reply]() {
        if (reply->bytesAvailable() > 4096) reply->abort();
    });
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64 total) {
        if (received > 4096 || total > 4096) reply->abort();
    });

    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    const bool timedOut = !reply->isFinished();
    if (timedOut) reply->abort();
#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    m_Nam->clearAccessCache();
#endif
    disconnect(errors);
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError netError = reply->error();
    const QByteArray body = reply->read(maxResponseBytes + 1);
    delete reply;
    if (timedOut || netError != QNetworkReply::NoError || httpStatus != 200 || body.size() > maxResponseBytes) {
        error = timedOut ? tr("The host didn't answer the two-factor check.") :
                tr("The secure two-factor check failed (HTTP %1, network %2).").arg(httpStatus).arg(int(netError));
        return 0;
    }
    try {
        verifyResponseStatus(QString::fromUtf8(body));
        return 200;
    }
    catch (const GfeHttpResponseException& exception) {
        const int status = exception.getStatusCode();
        if (status == 470 || status == 471 || status == 472 || status == 473) return status;
        error = exception.toQString();
        return 0;
    }
}

bool
NvHTTP::getMonitors(QStringList& ids, QStringList& names, QString& error)
{
    ids.clear();
    names.clear();
    if (m_ServerCert.isNull() || m_BaseUrlHttps.port(0) == 0) {
        error = "this host isn't paired over HTTPS";
        return false;
    }

    QUrl url(m_BaseUrlHttps);
    url.setPath("/vibebeam/monitors");
    url.setQuery("uniqueid=" + (m_UseTrueUid ? IdentityManager::get()->getUniqueId() : "0123456789ABCDEF") +
                 "&uuid=" + QUuid::createUuid().toRfc4122().toHex());

    QNetworkRequest request(url);
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    auto sslErrorsConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    QNetworkReply* reply = m_Nam->get(request);

    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    const bool timedOut = !reply->isFinished();
    if (timedOut) {
        reply->abort();
    }
#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    m_Nam->clearAccessCache();
#endif
    disconnect(sslErrorsConnection);

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    delete reply;

    if (timedOut) {
        error = "the host didn't answer";
        return false;
    }
    if (status == 404) {
        error = "this host doesn't offer a monitor choice (it needs Vibebeam)";
        return false;
    }
    if (status == 401 || status == 403) {
        error = "the host refused the request";
        return false;
    }
    if (status != 200) {
        error = "request failed (" + QString::number(status) + ")";
        return false;
    }

    // <root status_code="200"><monitor><id>..</id><name>..</name></monitor>...</root>
    QXmlStreamReader xml(body);
    QString id, name;
    bool inMonitor = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            if (xml.name() == QLatin1String("monitor")) {
                inMonitor = true;
                id.clear();
                name.clear();
            }
            else if (inMonitor && xml.name() == QLatin1String("id")) {
                id = xml.readElementText();
            }
            else if (inMonitor && xml.name() == QLatin1String("name")) {
                name = xml.readElementText();
            }
        }
        else if (xml.isEndElement() && xml.name() == QLatin1String("monitor")) {
            inMonitor = false;
            if (!id.isEmpty()) {
                ids << id;
                names << (name.isEmpty() ? id : name);
            }
        }
    }
    if (xml.hasError()) {
        error = "the host's answer couldn't be read";
        return false;
    }
    return true;
}

bool
NvHTTP::setRuntimeBitrate(int bitrateKbps, int& appliedKbps, QString& error)
{
    appliedKbps = 0;
    if (m_ServerCert.isNull() || m_BaseUrlHttps.port(0) == 0) {
        error = "this host isn't paired over HTTPS";
        return false;
    }

    QUrl url(m_BaseUrlHttps);
    url.setPath("/bitrate");
    url.setQuery("uniqueid=" + (m_UseTrueUid ? IdentityManager::get()->getUniqueId() : "0123456789ABCDEF") +
                 "&uuid=" + QUuid::createUuid().toRfc4122().toHex() +
                 "&bitrate=" + QString::number(bitrateKbps));

    QNetworkRequest request(url);
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    auto sslErrorsConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    QNetworkReply* reply = m_Nam->get(request);

    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    QTimer::singleShot(4000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    const bool timedOut = !reply->isFinished();
    if (timedOut) {
        reply->abort();
    }
#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    m_Nam->clearAccessCache();
#endif
    disconnect(sslErrorsConnection);

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    delete reply;

    if (timedOut) {
        error = "the host didn't answer";
        return false;
    }
    if (status == 401 || status == 403) {
        error = "the host refused it";
        return false;
    }
    if (status == 404) {
        error = "this host can't change the bitrate while streaming";
        return false;
    }
    if (status != 200) {
        error = "request failed (" + QString::number(status) + ")";
        return false;
    }

    // The host answers with XML such as <root status_code="200"><bitrate>30000</bitrate></root>;
    // a refused change still comes back as HTTP 200 with a different status_code
    const QString text = QString::fromUtf8(body);
    QRegularExpressionMatch code = QRegularExpression("status_code=\"(\\d+)\"").match(text);
    if (code.hasMatch() && code.captured(1).toInt() != 200) {
        error = code.captured(1).toInt() == 404 ? "no active stream for this device" : "the host refused the new bitrate";
        return false;
    }
    QRegularExpressionMatch applied = QRegularExpression("<bitrate>(\\d+)</bitrate>").match(text);
    appliedKbps = applied.hasMatch() ? applied.captured(1).toInt() : bitrateKbps;
    return true;
}

bool
NvHTTP::uploadFile(const QString& localPath, QString& savedName, QString& error,
                   std::atomic<bool>* cancelled, std::atomic<int>* progress, qint64 hostMaxBytes)
{
    // Older hosts don't say their limit; 512 MB is what every Vibebeam release accepts
    static const qint64 kDefaultMaxUploadBytes = 512LL * 1024 * 1024;
    const qint64 kMaxUploadBytes = hostMaxBytes > 0 ? hostMaxBytes : kDefaultMaxUploadBytes;

    QFileInfo info(localPath);
    if (!info.exists() || !info.isFile()) {
        error = info.isDir() ? "folders can't be sent yet, send the files inside" : "the file no longer exists";
        qWarning() << "[file] not sent:" << error << "path=" << localPath;
        return false;
    }
    if (info.size() > kMaxUploadBytes) {
        error = "it's larger than the host's " + QString::number(kMaxUploadBytes / (1024 * 1024)) + " MB limit";
        qWarning() << "[file] not sent:" << error << "size=" << info.size();
        return false;
    }
    if (m_ServerCert.isNull() || m_BaseUrlHttps.port(0) == 0) {
        error = "this host isn't paired over HTTPS";
        qWarning() << "[file] not sent:" << error << "host=" << m_BaseUrlHttps.host();
        return false;
    }

    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        error = "couldn't read the file (" + file.errorString() + ")";
        qWarning() << "[file] not sent:" << error;
        return false;
    }
    // Keep the QFile open for the duration of the request. QNetworkAccessManager
    // reads directly from this device instead of retaining a second, potentially
    // 512 MiB, QByteArray in the client.
    const qint64 uploadBytes = file.size();
    if (uploadBytes != info.size() || uploadBytes < 0 || uploadBytes > kMaxUploadBytes) {
        error = "the file changed size while preparing the upload; try again";
        qWarning() << "[file] not sent:" << error << "path=" << localPath;
        return false;
    }

    QUrl url(m_BaseUrlHttps);
    url.setPath("/actions/upload");
    QUrlQuery query;
    query.addQueryItem("name", QString::fromLatin1(QUrl::toPercentEncoding(info.fileName())));
    const QString uniqueId = m_UseTrueUid ? IdentityManager::get()->getUniqueId() : QStringLiteral("0123456789ABCDEF");
    query.addQueryItem("uniqueid", uniqueId);
    query.addQueryItem("uuid", QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex()));
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
    // The host expects a fixed-size request body. Supplying Content-Length lets
    // Qt stream from a seekable QFile without buffering the entire upload.
    request.setHeader(QNetworkRequest::ContentLengthHeader, QVariant::fromValue<qint64>(uploadBytes));
    request.setAttribute(QNetworkRequest::DoNotBufferUploadDataAttribute, true);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    qInfo() << "[file] uploading" << info.fileName() << "bytes=" << uploadBytes
            << "to" << url.host() + ":" + QString::number(url.port()) << "/actions/upload";
    QElapsedTimer timer;
    timer.start();

    QStringList sslProblems;
    auto sslLogConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this,
                                    [&sslProblems](QNetworkReply*, const QList<QSslError>& errors) {
        for (const QSslError& e : errors) {
            sslProblems << e.errorString();
        }
    });
    auto sslErrorsConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    // QFile and QNetworkAccessManager live on the same worker thread. The file
    // remains open until the reply has finished or has been aborted/deleted.
    QNetworkReply* reply = m_Nam->post(request, &file);
    if (progress) {
        progress->store(0);
        connect(reply, &QNetworkReply::uploadProgress, reply, [progress](qint64 sent, qint64 total) {
            if (total > 0) progress->store(static_cast<int>(qBound<qint64>(qint64(0), sent * 100 / total, qint64(99))));
        });
    }
    QTimer cancelPoll;
    if (cancelled) {
        cancelPoll.setInterval(125);
        connect(&cancelPoll, &QTimer::timeout, reply, [reply, cancelled]() {
            if (cancelled->load() && !reply->isFinished()) reply->abort();
        });
        cancelPoll.start();
    }

    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    // Give up after 10 minutes, or sooner if the app is quitting
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    QTimer::singleShot(10 * 60 * 1000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    const bool timedOut = !reply->isFinished();
    if (timedOut) {
        reply->abort();
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    m_Nam->clearAccessCache();
#endif
    disconnect(sslErrorsConnection);
    disconnect(sslLogConnection);

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();
    const QString networkErrorText = reply->errorString();
    const QByteArray response = reply->readAll();
    delete reply;

    qInfo() << "[file] upload finished in" << timer.elapsed() << "ms"
            << "timedOut=" << timedOut << "httpStatus=" << status
            << "networkError=" << (int)networkError << networkErrorText
            << "responseBytes=" << response.size() << "sslProblems=" << sslProblems;

    if (cancelled && cancelled->load()) {
        error = "transfer canceled";
    }
    else if (timedOut) {
        error = "the host didn\'t finish receiving it";
    }
    else if (status == 401) {
        error = "the host refused it. Allow \"Upload files\" for this client in the host's web UI";
    }
    else if (status == 403) {
        error = "the host says this client isn't streaming right now";
    }
    else if (status == 404 || status == 405) {
        error = "this host doesn't support file transfer (it needs Vibebeam)";
    }
    else if (status == 413) {
        error = "the host says it's too large";
    }
    else if (networkError != QNetworkReply::NoError || (status != 0 && status >= 400)) {
        error = "request failed (" + QString::number(status != 0 ? status : (int)networkError) + ")";
    }
    else {
        savedName = QString::fromUtf8(response).trimmed();
        if (savedName.isEmpty()) {
            savedName = info.fileName();
        }
        return true;
    }

    qWarning() << "[file] failed:" << error;
    return false;
}


bool NvHTTP::downloadNewestHostFile(QString& savedPath, QString& error)
{
    return downloadHostFile(QString(), savedPath, error);
}

bool NvHTTP::getHostFileList(QStringList& names, QString& error)
{
    if (m_ServerCert.isNull() || m_BaseUrlHttps.port(0) == 0) {
        error = "this host isn't paired over HTTPS";
        return false;
    }
    QUrl url(m_BaseUrlHttps);
    url.setPath("/actions/files");
    QNetworkRequest request(url);
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto ssl = connect(m_Nam, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    QNetworkReply* reply = m_Nam->get(request);
    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(15000);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    const bool timeout = !reply->isFinished();
    if (timeout) reply->abort();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool success = !timeout && status == 200 && reply->error() == QNetworkReply::NoError;
    const QByteArray data = reply->read(128 * 1024 + 1);
    delete reply;
    disconnect(ssl);
    if (!success) {
        error = status == 401 ? "enable Download files for this client in Vibebeam" :
                status == 403 ? "a stream must be active to download host files" :
                status == 404 ? "the host needs the matching download beta" :
                timeout ? "file list request timed out" :
                "host file list failed (HTTP " + QString::number(status) + ")";
        return false;
    }
    if (data.size() > 128 * 1024) {
        error = "host file list was too large";
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        error = "invalid host file list";
        return false;
    }
    names.clear();
    const auto entries = document.object().value("files").toArray();
    for (const auto& entry : entries) {
        const QString name = entry.toObject().value("name").toString();
        if (!name.isEmpty() && name != "." && name != ".." &&
            name == QFileInfo(name).fileName() &&
            !name.contains('/') && !name.contains('\\') && !names.contains(name)) {
            names.append(name);
        }
    }
    return true;
}

bool NvHTTP::downloadHostFile(const QString& requestedName, QString& savedPath, QString& error,
                              std::atomic<bool>* cancelled, std::atomic<int>* progress)
{
    constexpr qint64 maxDownload = 512LL * 1024 * 1024;
    if (m_ServerCert.isNull() || m_BaseUrlHttps.port(0) == 0) {
        error = "this host isn't paired over HTTPS";
        return false;
    }

    // Listing is deliberately bounded on the host. Keep the same pinned TLS
    // configuration used for file uploads, and never follow redirects.
    QUrl listUrl(m_BaseUrlHttps);
    listUrl.setPath("/actions/files");
    QNetworkRequest listRequest(listUrl);
    listRequest.setSslConfiguration(IdentityManager::get()->getSslConfig());
    listRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto sslHandler = connect(m_Nam, &QNetworkAccessManager::sslErrors,
                              this, &NvHTTP::handleSslErrors);
    QNetworkReply* listReply = m_Nam->get(listRequest);
    QEventLoop listLoop;
    connect(listReply, &QNetworkReply::finished, &listLoop, &QEventLoop::quit);
    QTimer listTimer;
    listTimer.setSingleShot(true);
    connect(&listTimer, &QTimer::timeout, &listLoop, &QEventLoop::quit);
    listTimer.start(15000);
    listLoop.exec(QEventLoop::ExcludeUserInputEvents);
    const bool listTimedOut = !listReply->isFinished();
    if (listTimedOut) listReply->abort();
    const int listStatus = listReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool listOk = !listTimedOut && listReply->error() == QNetworkReply::NoError &&
                        listStatus == 200;
    const QByteArray listing = listReply->readAll();
    delete listReply;
    if (!listOk) {
        disconnect(sslHandler);
        error = listStatus == 401 ? "allow Download files for this client in the Vibebeam web UI" :
                listStatus == 403 ? "host-to-client downloads require an active stream" :
                listStatus == 404 ? "the host doesn't support downloads yet; install the host beta" :
                listTimedOut ? "timed out asking the host for files" :
                "couldn't list host files (HTTP " + QString::number(listStatus) + ")";
        return false;
    }
    if (listing.size() > 128 * 1024) {
        disconnect(sslHandler);
        error = "the host returned an oversized file list";
        return false;
    }
    const QJsonDocument parsed = QJsonDocument::fromJson(listing);
    const QJsonArray files = parsed.object().value("files").toArray();
    if (files.isEmpty()) {
        disconnect(sslHandler);
        error = "the host's shared transfer folder has no downloadable files";
        return false;
    }
    QJsonObject selected;
    if (requestedName.isEmpty()) {
        selected = files.first().toObject();
    }
    else {
        for (const auto& candidate : files) {
            const QJsonObject entry = candidate.toObject();
            if (entry.value("name").toString() == requestedName) {
                selected = entry;
                break;
            }
        }
        if (selected.isEmpty()) {
            disconnect(sslHandler);
            error = "the selected host file is no longer available";
            return false;
        }
    }
    const QString name = selected.value("name").toString();
    const qint64 expectedSize = static_cast<qint64>(selected.value("size").toDouble(-1));
    if (name.isEmpty() || name == "." || name == ".." ||
        name != QFileInfo(name).fileName() || name.contains('\\') || name.contains('/') ||
        expectedSize < 0 || expectedSize > maxDownload) {
        disconnect(sslHandler);
        error = "the host returned an invalid download entry";
        return false;
    }

    QString directory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (directory.isEmpty()) {
        directory = QDir::homePath() + "/Downloads";
    }
    directory = QSettings().value("vibelight/downloadFolder",
                                      QDir(directory).filePath("Vibelight")).toString();
    if (!QDir::isAbsolutePath(directory) || !QDir().mkpath(directory)) {
        disconnect(sslHandler);
        error = "couldn't create Downloads/Vibelight";
        return false;
    }
    QTemporaryFile temporary(QDir(directory).filePath(".vibelight-XXXXXX.part"));
    if (!temporary.open()) {
        disconnect(sslHandler);
        error = "couldn't create a temporary download file";
        return false;
    }

    QUrl url(m_BaseUrlHttps);
    url.setPath("/actions/download");
    QUrlQuery query;
    query.addQueryItem("name", name);
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Accept-Encoding", "identity");
    QNetworkReply* reply = m_Nam->get(request);
    qint64 received = 0;
    bool writeFailed = false;
    if (progress) progress->store(0);
    QTimer cancelPoll;
    if (cancelled) {
        cancelPoll.setInterval(125);
        connect(&cancelPoll, &QTimer::timeout, reply, [reply, cancelled]() {
            if (cancelled->load() && !reply->isFinished()) reply->abort();
        });
        cancelPoll.start();
    }
    auto drain = [&]() {
        while (reply->bytesAvailable() > 0) {
            const QByteArray chunk = reply->read(qMin<qint64>(reply->bytesAvailable(), 128 * 1024));
            if (chunk.isEmpty()) break;
            received += chunk.size();
            if (progress && expectedSize > 0)
                progress->store(static_cast<int>(qBound<qint64>(qint64(0), received * 100 / expectedSize, qint64(99))));
            if (received > maxDownload || received > expectedSize ||
                temporary.write(chunk) != chunk.size()) {
                writeFailed = true;
                reply->abort();
                return;
            }
        }
    };
    connect(reply, &QNetworkReply::readyRead, reply, drain);
    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(10 * 60 * 1000);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    const bool timedOut = !reply->isFinished();
    if (timedOut) reply->abort();
    if (!writeFailed) drain();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool complete = !timedOut && !writeFailed &&
                          reply->error() == QNetworkReply::NoError &&
                          status == 200 && received == expectedSize &&
                          reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() == expectedSize;
    delete reply;
    disconnect(sslHandler);
    if (!complete || !temporary.flush() || (cancelled && cancelled->load())) {
        error = (cancelled && cancelled->load()) ? "transfer canceled" :
                status == 401 ? "Download files permission is required" :
                status == 403 ? "the stream must remain active during download" :
                timedOut ? "host download timed out" :
                "download failed or was incomplete";
        return false;
    }
    temporary.close();

    // Never overwrite an existing local file. QTemporaryFile::rename refuses
    // to replace an existing target, unlike QSaveFile's commit behavior.
    const QFileInfo original(name);
    for (int index = 0; index < 1000; ++index) {
        QString candidate = name;
        if (index > 0) {
            const QString stem = original.completeBaseName();
            const QString ext = original.completeSuffix();
            candidate = stem + " (" + QString::number(index) + ")" +
                        (ext.isEmpty() ? QString() : "." + ext);
        }
        const QString dest = QDir(directory).filePath(candidate);
        if (QFileInfo::exists(dest)) continue;
        if (temporary.rename(dest)) {
            savedPath = dest;
            if (progress) progress->store(100);
            return true;
        }
        if (QFileInfo::exists(dest)) continue; // concurrent download won the name
        break;
    }
    error = "couldn't save the received file without overwriting another file";
    return false;
}

bool
NvHTTP::getClipboardText(QString& text, QString& error)
{
    QByteArray response;
    if (!clipboardRequest(false, QByteArray(), response, error)) {
        return false;
    }
    text = QString::fromUtf8(response);
    return true;
}

bool
NvHTTP::setClipboardText(const QString& text, QString& error)
{
    QByteArray response;
    return clipboardRequest(true, text.toUtf8(), response, error);
}

QJsonObject NvHTTP::streamingCheck()
{
    if (m_ServerCert.isNull()) return {{"status", "unavailable"}};
    try {
        QNetworkReply* reply = openConnection(m_BaseUrlHttps, "actions/streaming-check", QString(), 5000, NVLL_NONE, {}, false,
                                              QNetworkAccessManager::GetOperation, QSslCertificate(), 65536);
        const QByteArray body = reply->read(65537);
        delete reply;
        if (body.size() > 65536) return {{"status", "unavailable"}};
        const auto document = QJsonDocument::fromJson(body);
        if (!document.isObject()) return {{"status", "unavailable"}};
        return document.object(); // Exporter validates an allowlist; never export raw host JSON.
    } catch (...) {
        return {{"status", "unavailable"}}; // No URLs, IDs or raw network errors in exports.
    }
}

QString
NvHTTP::openConnectionToString(QUrl baseUrl,
                               QString command,
                               QString arguments,
                               int timeoutMs,
                               NvLogLevel logLevel)
{
    QNetworkReply* reply = openConnection(baseUrl, command, arguments, timeoutMs, logLevel);
    QString ret;

    QTextStream stream(reply);

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    stream.setEncoding(QStringConverter::Utf8);
#else
    stream.setCodec("UTF-8");
#endif

    ret = stream.readAll();
    delete reply;

    return ret;
}

QNetworkReply*
NvHTTP::openConnection(QUrl baseUrl,
                       QString command,
                       QString arguments,
                       int timeoutMs,
                       NvLogLevel logLevel,
                       const std::function<QString(QNetworkReply*)>& receiveHeaders,
                       bool powerAction,
                       QNetworkAccessManager::Operation operation,
                       QSslCertificate pairedServerCert,
                       qint64 maxResponseBytes)
{
    // Port must be set
    Q_ASSERT(baseUrl.port(0) != 0);

    // Build a URL for the request
    QUrl url(baseUrl);
    url.setPath("/" + command);

    // Use a placeholder UID for GFE allow them to quit games for each other.
    if (powerAction) {
        if (baseUrl.scheme() != "https" || pairedServerCert.isNull())
            throw std::runtime_error("Sleep requires pinned paired HTTPS.");
        url.setQuery(arguments);
    } else url.setQuery("uniqueid=" + (m_UseTrueUid ? IdentityManager::get()->getUniqueId() : "0123456789ABCDEF") +
                 "&uuid=" + QUuid::createUuid().toRfc4122().toHex() +
                 ((arguments != nullptr) ? ("&" + arguments) : ""));

    QNetworkRequest request(url);
    if (powerAction) {
        // Never follow a redirect with the certificate or replay a power POST.
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        if (operation == QNetworkAccessManager::PostOperation)
            request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    }
    if (maxResponseBytes > 0) request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);

    // Add our client certificate
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Disable HTTP/2 (GFE 3.22 doesn't like it) and Qt 6 enables it by default
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    // Use fine-grained idle timeouts to avoid calling QNetworkAccessManager::clearAccessCache(),
    // which tears down the NAM's global thread each time. We must not keep persistent connections
    // or GFE will puke.
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    // QNetworkReply::encrypted is not emitted when a pooled connection is reused.
    // Each power request owns a fresh manager, so its first connection must emit
    // encrypted before HTTP data. No generic/past request can lend it a connection.
    auto* network = m_Nam;
    bool pairedPeerVerified = false;
    bool powerConnectionUsed = false;
    bool powerReplayPrevented = false;
    QMetaObject::Connection pairedPeerConnection;
    if (powerAction) {
        network = new QNetworkAccessManager(this);
        network->setProxy(QNetworkProxy::NoProxy);
        pairedPeerConnection = connect(network, &QNetworkAccessManager::encrypted, network,
                [pairedServerCert, &pairedPeerVerified, &powerConnectionUsed, &powerReplayPrevented](QNetworkReply* encryptedReply) {
            // Qt may replay even an empty POST after a lost response. A power
            // transaction allows only its first TLS connection to send HTTP.
            if (powerConnectionUsed) {
                powerReplayPrevented = true;
                encryptedReply->abort();
                return;
            }
            powerConnectionUsed = true;
            pairedPeerVerified = encryptedReply->sslConfiguration().peerCertificate() == pairedServerCert;
            if (!pairedPeerVerified) encryptedReply->abort();
        });
    }
    QMetaObject::Connection sslErrorsConnection;
    if (powerAction) {
        sslErrorsConnection = connect(network, &QNetworkAccessManager::sslErrors, network,
                [pairedServerCert](QNetworkReply* sslReply, const QList<QSslError>& errors) {
            // A paired self-signed cert may have verification errors. Default CA
            // trust never replaces the separate exact paired-leaf comparison.
            if (sslReply->sslConfiguration().peerCertificate() != pairedServerCert) return;
            for (const auto& error : errors) {
                if (error.certificate() != pairedServerCert) return;
            }
            sslReply->ignoreSslErrors(errors);
        });
    } else {
        sslErrorsConnection = connect(network, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    }
    QNetworkReply* reply = operation == QNetworkAccessManager::PostOperation
        ? network->post(request, QByteArray()) : network->get(request);
    if (powerAction) connect(reply, &QObject::destroyed, network, &QObject::deleteLater);
    if (maxResponseBytes > 0) {
        const auto pinnedCertificate = m_ServerCert;
        connect(reply, &QNetworkReply::encrypted, reply, [reply, pinnedCertificate]() {
            if (pinnedCertificate.isNull() || reply->sslConfiguration().peerCertificate() != pinnedCertificate) reply->abort();
        });
        connect(reply, &QNetworkReply::readyRead, reply, [reply, maxResponseBytes]() {
            if (reply->bytesAvailable() > maxResponseBytes) reply->abort();
        });
        connect(reply, &QNetworkReply::downloadProgress, reply, [reply, maxResponseBytes](qint64 received, qint64 total) {
            if (received > maxResponseBytes || total > maxResponseBytes) reply->abort();
        });
    }

    // Run the request with a timeout if requested
    QEventLoop loop;
    QString headerError;
    bool completeProbeBody = false;
    if (command == "pyrowave-udp-probe") {
        connect(reply, &QNetworkReply::readyRead, &loop, [&] {
            completeProbeBody = PyroWaveUdp::completeCloseDelimitedResponse(*reply);
            if (completeProbeBody) loop.quit();
        });
    }
    if (receiveHeaders) {
        connect(reply, &QNetworkReply::metaDataChanged, &loop, [&] {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status >= 200 && status < 300) {
                headerError = receiveHeaders(reply);
                if (!headerError.isEmpty()) reply->abort();
            }
        });
    }
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    if (timeoutMs) {
        QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    }
    if (logLevel >= NvLogLevel::NVLL_VERBOSE) {
        qInfo() << "Executing request:" << url.toString();
    }
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    // Abort the request if it timed out
    if (!reply->isFinished() && !completeProbeBody)
    {
        if (logLevel >= NvLogLevel::NVLL_ERROR) {
            qWarning() << "Aborting timed out request for" << url.toString();
            if (command == "pyrowave-udp-probe") {
                qWarning() << "PyroWave probe HTTP progress: status"
                           << reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()
                           << "body bytes" << reply->bytesAvailable()
                           << "content length" << reply->rawHeader("Content-Length")
                           << "transfer encoding" << reply->rawHeader("Transfer-Encoding")
                           << "connection" << reply->rawHeader("Connection");
            }
        }
        reply->abort();
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    // If we couldn't use fine-grained connection idle timeouts, kill them all now
    network->clearAccessCache();
#endif
    disconnect(sslErrorsConnection);
    disconnect(pairedPeerConnection);
    if (powerReplayPrevented) {
        delete reply;
        throw QtNetworkReplyException(QNetworkReply::RemoteHostClosedError,
            tr("The sleep request was not acknowledged. Automatic retry was prevented."));
    }
    if (powerAction && !pairedPeerVerified) {
        delete reply;
        throw std::runtime_error("The sleep peer did not match the paired host certificate.");
    }

    if (!headerError.isEmpty()) {
        delete reply;
        throw std::runtime_error(headerError.toStdString());
    }

    // Handle error
    if (reply->error() != QNetworkReply::NoError)
    {
        // This authenticated endpoint returns a plain-text explanation for
        // rejected tests (for example, when a streaming session is active).
        // Preserve it instead of Qt's generic "Bad Request" error/URL.
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (command == "pyrowave-udp-probe" && httpStatus >= 400) {
            QString reason = QString::fromUtf8(reply->read(1024)).trimmed();
            if (reason.isEmpty()) {
                reason = tr("The host rejected the bandwidth test (HTTP %1).").arg(httpStatus);
            }
            qWarning() << "PyroWave UDP test rejected:" << httpStatus << reason;
            GfeHttpResponseException exception(httpStatus,
                tr("PyroWave UDP test: %1").arg(reason));
            delete reply;
            throw exception;
        }
        if (powerAction) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto error = reply->error();
            delete reply;
            if (status >= 400) throw GfeHttpResponseException(status, tr("The host refused sleep. Check permission and end all host sessions before confirming again."));
            throw QtNetworkReplyException(error, tr("The sleep request was not acknowledged. No automatic retry will occur."));
        }
        if (logLevel >= NvLogLevel::NVLL_ERROR) {
            qWarning() << command << "request failed with error:" << reply->error();
        }

        if (reply->error() == QNetworkReply::SslHandshakeFailedError) {
            // This will trigger falling back to HTTP for the serverinfo query
            // then pairing again to get the updated certificate.
            GfeHttpResponseException exception(401, "Server certificate mismatch");
            delete reply;
            throw exception;
        }
        else if (reply->error() == QNetworkReply::OperationCanceledError) {
            QtNetworkReplyException exception(QNetworkReply::TimeoutError, "Request timed out");
            delete reply;
            throw exception;
        }
        else {
            QtNetworkReplyException exception(reply->error(), reply->errorString());
            delete reply;
            throw exception;
        }
    }

    // A complete close-delimited probe body may precede HTTP EOF on older
    // handshake hosts. The caller reads/validates it and deletes the reply,
    // closing that connection; all ordinary requests still require finished().
    return reply;
}
