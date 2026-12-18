#include "computermodel.h"
#include "onlinecomputerentries.h"

#include <QThreadPool>
#include <QThread>
#include <QSettings>
#include <QProcess>
#include <QTimer>
#include <QFileInfo>
#include <QDir>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QPointer>
#include <QCoreApplication>
#include <memory>
#include <functional>
#include "backend/nvhttp.h"
#include "backend/speedtest.h"
#include "backend/identitymanager.h"
#include "streaming/vibelight_logic.h"
#include <QDebug>
#include <QUrl>
#include "settings/hostprofilestore.h"

namespace {
QString recoverySettingsKey(const QString& uuid)
{
    return QStringLiteral("hostRecovery/") + QString::fromLatin1(
        QCryptographicHash::hash(uuid.toUtf8(), QCryptographicHash::Sha256).toHex());
}

// Caller holds the computer read lock. Offline recovery may only reuse the
// saved SSH destination, never configure a new one from an unknown pair state.
bool recoveryEligible(const NvComputer& computer, const QString* requested = nullptr)
{
    if (computer.pairState == NvComputer::PS_PAIRED) return true;
    if (computer.state != NvComputer::CS_OFFLINE || computer.pairState != NvComputer::PS_UNKNOWN ||
        computer.serverCert.isNull() || computer.uuid.isEmpty()) return false;
    const auto saved = QSettings().value(recoverySettingsKey(computer.uuid)).toString();
    return !saved.isEmpty() && (!requested || saved == *requested);
}
}

ComputerModel::ComputerModel(QObject* object)
    : QAbstractListModel(object) {}

ComputerModel::~ComputerModel()
{
    // Quitting mid-test must not leave the worker sending traffic.
    cancelBottleneck();
}

void ComputerModel::initialize(ComputerManager* computerManager)
{
    m_ComputerManager = computerManager;
    connect(m_ComputerManager, &ComputerManager::computerStateChanged,
            this, &ComputerModel::handleComputerStateChanged);
    connect(m_ComputerManager, &ComputerManager::pairingCompleted,
            this, &ComputerModel::handlePairingCompleted);

    beginResetModel();
    m_Computers = m_ComputerManager->getComputers();
    endResetModel();
    emit calibrationHostsChanged();
}

QVariantList ComputerModel::calibrationHosts() const
{
    return calibrationHostEntries(m_Computers);
}

QStringList ComputerModel::hostsMissingCalibrationProtocol() const
{
    QStringList names;
    for (const auto* computer : m_Computers) {
        QReadLocker lock(&computer->lock);
        if (computer->state == NvComputer::CS_ONLINE && computer->pairState == NvComputer::PS_PAIRED &&
            (computer->serverCodecModeSupport & SCM_PYROWAVE) && !computer->pyrowaveCalibrationSupported) {
            names.append(computer->name);
        }
    }
    return names;
}

QVariant ComputerModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid()) {
        return QVariant();
    }

    Q_ASSERT(index.row() < m_Computers.count());

    NvComputer* computer = m_Computers[index.row()];
    QReadLocker lock(&computer->lock);

    switch (role) {
    case NameRole:
        return computer->name;
    case OnlineRole:
        return computer->state == NvComputer::CS_ONLINE;
    case RecoveryEligibleRole:
        return recoveryEligible(*computer);
    case PairedRole:
        return computer->pairState == NvComputer::PS_PAIRED;
    case BusyRole:
        return computer->currentGameId != 0;
    case WakeableRole:
        return !computer->macAddress.isEmpty();
    case StatusUnknownRole:
        return computer->state == NvComputer::CS_UNKNOWN;
    case ServerSupportedRole:
        return computer->isSupportedServerVersion;
    case ProfileSummaryRole: {
        QSettings settings;
        const auto stored = vibelight::readHostProfile(settings, computer->uuid);
        if (!stored.valid) return stored.exists ? tr("Global defaults (profile invalid)") : tr("Global defaults");
        return tr("%1×%2 · %3 FPS · %4 Mbps").arg(stored.profile.width).arg(stored.profile.height)
            .arg(stored.profile.fps).arg(vibelight::profileBitrateMbpsText(stored.profile.bitrateKbps));
    }
    case DetailsRole: {
        QString state, pairState;

        switch (computer->state) {
        case NvComputer::CS_ONLINE:
            state = tr("Online");
            break;
        case NvComputer::CS_OFFLINE:
            state = tr("Offline");
            break;
        default:
            state = tr("Unknown");
            break;
        }

        switch (computer->pairState) {
        case NvComputer::PS_PAIRED:
            pairState = tr("Paired");
            break;
        case NvComputer::PS_NOT_PAIRED:
            pairState = tr("Unpaired");
            break;
        default:
            pairState = tr("Unknown");
            break;
        }

        return tr("Name: %1").arg(computer->name) + '\n' +
               tr("Status: %1").arg(state) + '\n' +
               tr("Active Address: %1").arg(computer->activeAddress.toString()) + '\n' +
               tr("UUID: %1").arg(computer->uuid) + '\n' +
               tr("Local Address: %1").arg(computer->localAddress.toString()) + '\n' +
               tr("Remote Address: %1").arg(computer->remoteAddress.toString()) + '\n' +
               tr("IPv6 Address: %1").arg(computer->ipv6Address.toString()) + '\n' +
               tr("Manual Address: %1").arg(computer->manualAddress.toString()) + '\n' +
               tr("MAC Address: %1").arg(computer->macAddress.isEmpty() ? tr("Unknown") : QString(computer->macAddress.toHex(':'))) + '\n' +
               tr("Pair State: %1").arg(pairState) + '\n' +
               tr("Running Game ID: %1").arg(computer->state == NvComputer::CS_ONLINE ? QString::number(computer->currentGameId) : tr("Unknown")) + '\n' +
               tr("HTTPS Port: %1").arg(computer->state == NvComputer::CS_ONLINE ? QString::number(computer->activeHttpsPort) : tr("Unknown"));
    }
    default:
        return QVariant();
    }
}

int ComputerModel::rowCount(const QModelIndex& parent) const
{
    // We should not return a count for valid index values,
    // only the parent (which will not have a "valid" index).
    if (parent.isValid()) {
        return 0;
    }

    return m_Computers.count();
}

QString ComputerModel::uuidAt(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return {};
    QReadLocker lock(&m_Computers[computerIndex]->lock);
    return m_Computers[computerIndex]->uuid;
}

QHash<int, QByteArray> ComputerModel::roleNames() const
{
    QHash<int, QByteArray> names;

    names[NameRole] = "name";
    names[OnlineRole] = "online";
    names[RecoveryEligibleRole] = "recoveryEligible";
    names[PairedRole] = "paired";
    names[BusyRole] = "busy";
    names[WakeableRole] = "wakeable";
    names[StatusUnknownRole] = "statusUnknown";
    names[ServerSupportedRole] = "serverSupported";
    names[DetailsRole] = "details";
    names[ProfileSummaryRole] = "profileSummary";

    return names;
}

Session* ComputerModel::createSessionForCurrentGame(int computerIndex)
{
    Q_ASSERT(computerIndex < m_Computers.count());

    NvComputer* computer = m_Computers[computerIndex];

    // We must currently be streaming a game to use this function
    Q_ASSERT(computer->currentGameId != 0);

    for (NvApp& app : computer->appList) {
        if (app.id == computer->currentGameId) {
            return new Session(computer, app);
        }
    }

    // We have a current running app but it's not in our app list
    Q_ASSERT(false);
    return nullptr;
}

void ComputerModel::deleteComputer(int computerIndex)
{
    Q_ASSERT(computerIndex < m_Computers.count());

    QSettings().remove(recoverySettingsKey(uuidAt(computerIndex)));
    beginRemoveRows(QModelIndex(), computerIndex, computerIndex);

    // m_Computer[computerIndex] will be deleted by this call
    m_ComputerManager->deleteHost(m_Computers[computerIndex]);

    // Remove the now invalid item
    m_Computers.removeAt(computerIndex);

    endRemoveRows();
    emit calibrationHostsChanged();
}

class DeferredWakeHostTask : public QRunnable
{
public:
    DeferredWakeHostTask(NvComputer* computer)
        : m_Computer(computer) {}

    void run()
    {
        m_Computer->wake();
    }

private:
    NvComputer* m_Computer;
};

void ComputerModel::wakeComputer(int computerIndex)
{
    Q_ASSERT(computerIndex < m_Computers.count());

    DeferredWakeHostTask* wakeTask = new DeferredWakeHostTask(m_Computers[computerIndex]);
    QThreadPool::globalInstance()->start(wakeTask);
}


QString ComputerModel::recoveryAlias(const QString& uuid) const
{
    if (uuid.isEmpty() || indexOfUuid(uuid) < 0) return {};
    return QSettings().value(recoverySettingsKey(uuid)).toString();
}

QString ComputerModel::recoverHost(const QString& uuid, const QString& alias)
{
    return runRecoveryCommand(uuid, alias, false);
}

QString ComputerModel::checkRecoveryHost(const QString& uuid, const QString& alias)
{
    return runRecoveryCommand(uuid, alias, true);
}

QString ComputerModel::runRecoveryCommand(const QString& uuid, const QString& alias, bool statusOnly)
{
    if (m_RecoveryProcess) return tr("A recovery request is already running.");
    const int index = indexOfUuid(uuid);
    if (uuid.isEmpty() || index < 0) return tr("This computer is no longer in the list.");
    {
        const auto* computer = m_Computers[index];
        QReadLocker lock(&computer->lock);
        if (!recoveryEligible(*computer, &alias))
            return tr("Pair this computer before configuring recovery.");
        if (!statusOnly && computer->state == NvComputer::CS_ONLINE && computer->currentGameId != 0)
            return tr("A game is running on this host. End the session before recovering it.");
    }

    // Only a manually configured OpenSSH Host alias, never a network-discovered
    // address, command string, option, password, or shell fragment.
    static const QRegularExpression validAlias(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._-]{0,127}\\z"));
    if (!validAlias.match(alias).hasMatch())
        return tr("Enter an SSH Host alias containing only letters, digits, dots, underscores or hyphens.");
#ifdef Q_OS_WIN
    const QString ssh = QDir(QString::fromLocal8Bit(qgetenv("SystemRoot")))
        .filePath(QStringLiteral("System32/OpenSSH/ssh.exe"));
    if (!QDir::isAbsolutePath(ssh))
        return tr("Windows OpenSSH Client could not be located.");
#else
    const QString ssh = QStringLiteral("/usr/bin/ssh");
#endif
    if (!QFileInfo(ssh).isExecutable())
        return tr("OpenSSH Client is not installed at the expected system location.");

    QSettings settings;
    settings.setValue(recoverySettingsKey(uuid), alias);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        return tr("Could not save the recovery alias.");

    auto* process = new QProcess(this);
    m_RecoveryProcess = process;
    process->setStandardInputFile(QProcess::nullDevice());
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    auto* deadline = new QTimer(process);
    deadline->setSingleShot(true);
    auto complete = [this, process, deadline, uuid](const QString& message) {
        if (m_RecoveryProcess != process) return;
        deadline->stop();
        m_RecoveryProcess = nullptr;
        process->deleteLater();
        emit recoveryCompleted(uuid, message);
    };
    connect(process, &QProcess::errorOccurred, this, [this, complete](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            complete(tr("OpenSSH could not be started."));
    });
    connect(process, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished),
            this, [this, process, complete, statusOnly](int code, QProcess::ExitStatus status) {
        if (process->property("recoveryTimedOut").toBool())
            complete(statusOnly ? tr("Status check timed out. No restart was requested.") :
                     tr("Recovery timed out. The remote action may still be running. Check the host before retrying."));
        else if (statusOnly && status == QProcess::NormalExit && code == 0)
            complete(tr("Recovery connection authenticated. Both services report active; streaming readiness is not verified."));
        else if (statusOnly && status == QProcess::NormalExit && code == 10)
            complete(tr("Recovery connection authenticated. A host service is inactive or failed."));
        else if (statusOnly && status == QProcess::NormalExit && code == 11)
            complete(tr("Recovery connection authenticated. A service transition is in progress. Check again before restarting."));
        else if (statusOnly)
            complete(tr("Status check failed. Verify SSH access and the host helper version. No restart was requested."));
        else if (status == QProcess::NormalExit && code == 0)
            complete(tr("Recovery command completed. Wait for the computer's normal online status; streaming readiness is not yet verified."));
        else
            complete(tr("Recovery failed. Check the SSH alias, trusted host key, network, and restricted recovery command. The remote action may have started."));
    });
    connect(deadline, &QTimer::timeout, this, [process]() {
        process->setProperty("recoveryTimedOut", true);
        process->kill();
    });
    const QStringList args = {
        QStringLiteral("-n"), QStringLiteral("-T"),
        QStringLiteral("-oBatchMode=yes"), QStringLiteral("-oStrictHostKeyChecking=yes"),
        QStringLiteral("-oConnectTimeout=8"), QStringLiteral("-oConnectionAttempts=1"),
        QStringLiteral("-oClearAllForwardings=yes"), QStringLiteral("-oForwardAgent=no"),
        QStringLiteral("-oForwardX11=no"), QStringLiteral("-oPermitLocalCommand=no"),
        QStringLiteral("-oControlMaster=no"), QStringLiteral("-oControlPath=none"),
        QStringLiteral("-oRemoteCommand=none"), alias,
        statusOnly ? QStringLiteral("vibelight-status") : QStringLiteral("vibelight-recover")
    };
    deadline->start(statusOnly ? 30000 : 90000);
    process->start(ssh, args, QIODevice::ReadOnly);
    return {};
}

void ComputerModel::renameComputer(int computerIndex, QString name)
{
    Q_ASSERT(computerIndex < m_Computers.count());

    m_ComputerManager->renameHost(m_Computers[computerIndex], name);
}

QString ComputerModel::generatePinString()
{
    return m_ComputerManager->generatePinString();
}

class DeferredTestConnectionTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    void run()
    {
        unsigned int portTestResult = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443, ML_PORT_FLAG_ALL);
        if (portTestResult == ML_TEST_RESULT_INCONCLUSIVE) {
            emit connectionTestCompleted(-1, QString());
        }
        else {
            char blockedPorts[512];
            LiStringifyPortFlags(portTestResult, "\n", blockedPorts, sizeof(blockedPorts));
            emit connectionTestCompleted(portTestResult, QString(blockedPorts));
        }
    }

signals:
    void connectionTestCompleted(int result, QString blockedPorts);
};

void ComputerModel::testConnectionForComputer(int)
{
    DeferredTestConnectionTask* testConnectionTask = new DeferredTestConnectionTask();
    QObject::connect(testConnectionTask, &DeferredTestConnectionTask::connectionTestCompleted,
                     this, &ComputerModel::connectionTestCompleted);
    QThreadPool::globalInstance()->start(testConnectionTask);
}

void ComputerModel::pairComputer(int computerIndex, QString pin)
{
    Q_ASSERT(computerIndex < m_Computers.count());

    m_ComputerManager->pairHost(m_Computers[computerIndex], pin);
}

void ComputerModel::handlePairingCompleted(NvComputer*, QString error)
{
    emit pairingCompleted(error.isEmpty() ? QVariant() : error);
}

void ComputerModel::handleComputerStateChanged(NvComputer* computer)
{
    QVector<NvComputer*> newComputerList = m_ComputerManager->getComputers();

    // Reset the model if the structural layout of the list has changed
    if (m_Computers != newComputerList) {
        beginResetModel();
        m_Computers = newComputerList;
        endResetModel();
    }
    else {
        // Let the view know that this specific computer changed
        int index = m_Computers.indexOf(computer);
        emit dataChanged(createIndex(index, 0), createIndex(index, 0));
    }
    emit calibrationHostsChanged();
}

#include "computermodel.moc"

QVariantMap ComputerModel::get(int computerIndex) const
{
    QVariantMap result;
    if (computerIndex < 0 || computerIndex >= m_Computers.size()) return result;
    const auto roles = roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it)
        result.insert(QString::fromUtf8(it.value()), data(index(computerIndex), it.key()));
    result.insert("uuid", uuidAt(computerIndex));
    return result;
}

int ComputerModel::indexOfUuid(const QString& uuid) const
{
    if (uuid.isEmpty()) return -1;
    for (int i = 0; i < m_Computers.size(); ++i)
        if (uuidAt(i) == uuid) return i;
    return -1;
}

bool ComputerModel::supportsHostTwoFactorPreflight(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return false;
    NvComputer* computer = m_Computers[computerIndex];
    QReadLocker lock(&computer->lock);
    return computer->state == NvComputer::CS_ONLINE &&
           computer->pairState == NvComputer::PS_PAIRED &&
           computer->vibebeamFeatures.contains("2fa-preflight");
}

void ComputerModel::cancelTwoFactorForComputer(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    ++m_TwoFactorRequestGenerations[m_Computers[computerIndex]->uuid];
}

void ComputerModel::checkTwoFactorForComputer(int computerIndex, QString code)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count() ||
        !supportsHostTwoFactorPreflight(computerIndex)) {
        emit twoFactorCheckCompleted(computerIndex, 0,
                                     tr("This host does not support early two-factor verification."));
        return;
    }
    NvComputer* computer = m_Computers[computerIndex];
    const QString uuid = computer->uuid;
    const NvAddress address = computer->activeAddress;
    const uint16_t httpsPort = computer->activeHttpsPort;
    const QSslCertificate cert = computer->serverCert;
    const bool trueUid = !computer->isNvidiaServerSoftware;
    const quint64 generation = ++m_TwoFactorRequestGenerations[uuid];

    // The worker never reads a mutable host pointer or the model.
    const auto modelGuard = std::make_shared<QPointer<ComputerModel>>(this);
    QThread* thread = QThread::create([modelGuard, uuid, generation, address, httpsPort,
                                      cert, trueUid, code = std::move(code)]() {
        NvHTTP http(address, httpsPort, cert, trueUid);
        QString error;
        const int status = http.checkHostTwoFactor(code, error);
        if (auto* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [modelGuard, uuid, generation, status, error]() {
                ComputerModel* model = modelGuard->data();
                if (!model || model->m_TwoFactorRequestGenerations.value(uuid) != generation) return;
                for (int row = 0; row < model->m_Computers.size(); ++row) {
                    NvComputer* candidate = model->m_Computers[row];
                    if (candidate && candidate->uuid == uuid) {
                        // Fail closed if this is no longer the same paired, online host.
                        if (!model->supportsHostTwoFactorPreflight(row)) {
                            emit model->twoFactorCheckCompleted(row, 0,
                                ComputerModel::tr("The host disconnected or changed during verification."));
                        } else {
                            emit model->twoFactorCheckCompleted(row, status, error);
                        }
                        return;
                    }
                }
                model->m_TwoFactorRequestGenerations.remove(uuid);
            }, Qt::QueuedConnection);
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void ComputerModel::chooseMonitorForComputer(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) {
        return;
    }

    NvComputer* computer = m_Computers[computerIndex];
    const QString computerUuid = computer->uuid;
    const QString current = QSettings().value("vibelight/monitor/" + computerUuid).toString();
    if (!computer->vibebeamFeatures.contains("monitors")) {
        emit monitorsReady(computerIndex, QStringList(), QStringList(), current,
                           tr("This PC doesn't offer a monitor choice. It needs Vibebeam beta.9 or newer."));
        return;
    }

    const NvAddress address = computer->activeAddress;
    const uint16_t httpsPort = computer->activeHttpsPort;
    const QSslCertificate serverCert = computer->serverCert;
    const bool useTrueUid = !computer->isNvidiaServerSoftware;
    const quint64 requestGeneration = ++m_MonitorRequestGenerations[computerUuid];

    // Hold a weak QObject guard indirectly so that the worker does not access
    // the model, its rows, or its QObject lifetime from another thread.
    // The QPointer itself is only inspected on the GUI thread.
    const auto modelGuard = std::make_shared<QPointer<ComputerModel>>(this);
    QThread* thread = QThread::create([modelGuard, computerUuid, requestGeneration, current,
                                      address, httpsPort, serverCert, useTrueUid]() {
        NvHTTP http(address, httpsPort, serverCert, useTrueUid);
        QStringList ids, names;
        QString error;
        if (!http.getMonitors(ids, names, error)) {
            error = ComputerModel::tr("Couldn't get the monitor list: %1").arg(error);
        }
        else if (ids.isEmpty()) {
            error = ComputerModel::tr("The host didn't report any monitors to choose from.");
        }

        // Never post to a potentially deleted model; this application receiver
        // owns the queued callback and drops it during application shutdown.
        if (auto* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [modelGuard, computerUuid, requestGeneration,
                                            ids, names, current, error]() {
                ComputerModel* model = modelGuard->data();
                if (!model || model->m_MonitorRequestGenerations.value(computerUuid) != requestGeneration) {
                    return;  // model destroyed or a newer request superseded this result
                }

                // The row can change while the HTTPS request runs. Find the
                // original host by its stable UUID, not the captured row number.
                for (int row = 0; row < model->m_Computers.size(); ++row) {
                    NvComputer* candidate = model->m_Computers[row];
                    if (candidate && candidate->uuid == computerUuid) {
                        emit model->monitorsReady(row, ids, names, current, error);
                        return;
                    }
                }
                // The host was removed while the request was outstanding.
                model->m_MonitorRequestGenerations.remove(computerUuid);
            }, Qt::QueuedConnection);
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void ComputerModel::setMonitorForComputer(int computerIndex, QString monitorId)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) {
        return;
    }
    const QString key = "vibelight/monitor/" + m_Computers[computerIndex]->uuid;
    if (monitorId.isEmpty()) {
        QSettings().remove(key);
    }
    else {
        QSettings().setValue(key, monitorId);
    }
}

QVariantMap ComputerModel::profileForComputer(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return {};
    auto computer = m_Computers[computerIndex];
    QReadLocker lock(&computer->lock);
    QSettings settings;
    const auto stored = vibelight::readHostProfile(settings, computer->uuid);
    const auto defaults = StreamingPreferences::get();
    const auto profile = stored.valid ? stored.profile : vibelight::HostProfile{
        defaults->width, defaults->height, defaults->fps, defaults->bitrateKbps,
        settings.value("vibelight/autoBitrate", false).toBool()};
    return {{"uuid", computer->uuid}, {"name", computer->name}, {"enabled", stored.valid},
            {"invalid", stored.exists && !stored.valid}, {"width", profile.width}, {"height", profile.height},
            {"fps", profile.fps}, {"bitrateKbps", profile.bitrateKbps}, {"adaptiveBitrate", profile.adaptiveBitrate},
            {"monitor", settings.value("vibelight/monitor/" + computer->uuid).toString()}};
}

QString ComputerModel::saveProfileForComputer(QString uuid, QVariantMap values, bool enabled)
{
    bool known = false;
    for (auto computer : m_Computers) {
        QReadLocker lock(&computer->lock);
        if (computer->uuid == uuid) { known = true; break; }
    }
    if (!known || vibelight::hostProfileKey(uuid).isEmpty()) return tr("This PC is no longer available. Reopen its profile.");
    const auto object = QJsonObject::fromVariantMap(values);
    const auto integer = [&object](const char* key) {
        const auto value = object.value(QLatin1String(key));
        return value.isDouble() ? value.toInt(-1) : -1;
    };
    const vibelight::HostProfile profile{integer("width"), integer("height"), integer("fps"), integer("bitrateKbps"), object.value("adaptiveBitrate").toBool()};
    if (enabled && (!profile.valid() || !object.value("adaptiveBitrate").isBool())) return tr("Enter valid profile values before saving.");
    QSettings settings;
    if (!vibelight::writeHostProfile(settings, uuid, profile, enabled)) return tr("The profile could not be saved. Check local settings storage and try again.");
    for (int row = 0; row < m_Computers.count(); ++row) {
        if (m_Computers[row]->uuid == uuid) emit dataChanged(index(row), index(row), {ProfileSummaryRole});
    }
    return {};
}

void ComputerModel::cancelBottleneck()
{
    if (m_BottleneckTester) {
        // Bumping the generation makes every queued progress/completion callback drop itself.
        ++m_BottleneckGenerations[m_BottleneckUuid];
        m_BottleneckTester->cancel();
        m_BottleneckTester.reset();
        qInfo() << "[speedtest] bottleneck check cancelled";
    }
}

int ComputerModel::provisionalBitrateMbps(double capacityMbps, int headroomPercent) const
{
    return vibelight::provisionalTcpBitrate(capacityMbps, headroomPercent);
}

void ComputerModel::findBottleneckForComputer(int computerIndex, bool includeUdp)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) {
        return;
    }

    cancelBottleneck();

    NvComputer* computer = m_Computers[computerIndex];
    QString computerUuid;
    NvAddress address;
    uint16_t httpsPort;
    QSslCertificate serverCert;
    bool useTrueUid;
    bool hostBusyHint;
    {
        // Snapshot on the GUI thread; the worker never touches the NvComputer.
        QReadLocker lock(&computer->lock);
        computerUuid = computer->uuid;
        address = computer->activeAddress;
        httpsPort = computer->activeHttpsPort;
        serverCert = computer->serverCert;
        useTrueUid = !computer->isNvidiaServerSoftware;
        // Same flag as BusyRole: an app is running, which may or may not mean a live stream.
        hostBusyHint = computer->currentGameId != 0;
    }

    // Same base URL and unique id that NvHTTP builds.
    QUrl base;
    base.setScheme("https");
    base.setHost(address.address());
    base.setPort(httpsPort);
    const QString uniqueId = useTrueUid ? IdentityManager::get()->getUniqueId()
                                        : QStringLiteral("0123456789ABCDEF");

    const quint64 generation = ++m_BottleneckGenerations[computerUuid];
    const auto tester = std::make_shared<SpeedTester>(base, uniqueId, serverCert);
    m_BottleneckTester = tester;
    m_BottleneckUuid = computerUuid;
    qInfo() << "[speedtest] bottleneck check started";

    const auto modelGuard = std::make_shared<QPointer<ComputerModel>>(this);
    QThreadPool::globalInstance()->start([modelGuard, tester, computerUuid, generation, hostBusyHint, includeUdp, address, httpsPort, serverCert, useTrueUid]() {
        // Posts to the GUI thread; the callback drops itself if the model is gone or the run was
        // cancelled/superseded (generation changed).
        auto post = [modelGuard, computerUuid, generation](std::function<void(ComputerModel*)> fn) {
            if (auto* app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(app, [modelGuard, computerUuid, generation, fn]() {
                    ComputerModel* model = modelGuard->data();
                    if (!model || model->m_BottleneckGenerations.value(computerUuid) != generation) {
                        return;
                    }
                    fn(model);
                }, Qt::QueuedConnection);
            }
        };
        auto progress = [&post](const QString& step) {
            post([step](ComputerModel* model) { emit model->bottleneckProgress(step); });
        };
        auto value = [](const std::optional<double>& v) { return vibelight::validSpeed(v) ? *v : -1.0; };

        // Adapts SpeedTester to the leg sequence in vibelight_logic.h (unit-tested there).
        struct Legs
        {
            SpeedTester& tester;
            std::function<void(const QString&)> report;
            static vibelight::BottleneckLegResult result(const SpeedLeg& leg) { return {leg.mbps, leg.httpStatus}; }
            bool cancelled() const { return tester.isCancelled(); }
            void progress(vibelight::BottleneckStep step)
            {
                switch (step) {
                case vibelight::BottleneckStep::CheckingHost: report(ComputerModel::tr("Checking the host…")); break;
                case vibelight::BottleneckStep::WorkInternet: report(ComputerModel::tr("Testing work internet…")); break;
                case vibelight::BottleneckStep::HomeToWork: report(ComputerModel::tr("Testing home → work…")); break;
                case vibelight::BottleneckStep::WorkToHome: report(ComputerModel::tr("Testing work → home…")); break;
                case vibelight::BottleneckStep::HomeInternet: report(ComputerModel::tr("Testing home internet…")); break;
                }
            }
            int hostPreflight() { return tester.hostPreflight(); }
            vibelight::BottleneckLegResult cloudflareDown() { return result(tester.cloudflareDown()); }
            vibelight::BottleneckLegResult cloudflareUp() { return result(tester.cloudflareUp()); }
            vibelight::BottleneckLegResult hostDown() { return result(tester.hostDown()); }
            vibelight::BottleneckLegResult hostUp() { return result(tester.hostUp()); }
            void hostInternet(vibelight::BottleneckLegResult& up, vibelight::BottleneckLegResult& down)
            {
                SpeedLeg u, d;
                tester.hostInternet(u, d);
                up = result(u);
                down = result(d);
            }
        } legs{*tester, progress};

        // After cancel() no further leg may start: the generation guard drops the results anyway.
        const vibelight::BottleneckRun run = vibelight::runBottleneckLegs(legs, hostBusyHint);
        if (run.cancelled) return;
        const vibelight::BottleneckInputs& in = run.in;

        QString hostNote;
        switch (run.hostRefusal) {
        case 404: hostNote = ComputerModel::tr("Update Vibebeam on the host to test the home end."); break;
        case 409: hostNote = ComputerModel::tr("A stream is open on this host. Close it and try again."); break;
        case 403: hostNote = ComputerModel::tr("This host doesn't let this client run the test."); break;
        case 429: hostNote = ComputerModel::tr("Another speed test is running on this host."); break;
        default: break;
        }
        if (run.stoppedOnBusyHint) {
            hostNote = ComputerModel::tr("This host shows an app running and didn't confirm it's free. No bandwidth tests ran. "
                                         "Quit the app on the host, or wait a few seconds for the host list to update, then try again.");
        }

        vibelight::BottleneckVerdict verdict = vibelight::analyzeBottleneck(in);
        if (run.measuredNothing) {
            verdict.text = "Nothing was measured.";
        }

        int udpConfirmedKbps = 0;
        QString udpStatus;
        QVariantList udpSamples;
        bool udpFailed = false;
        if (includeUdp && !tester->isCancelled()) {
            const auto candidates = vibelight::udpProbeCandidatesKbps(verdict.capacityMbps);
            if (run.stoppedOnBusyHint || run.hostRefusal || run.measuredNothing || candidates.empty() || serverCert.isNull() || !useTrueUid) {
                udpStatus = ComputerModel::tr("UDP sweep unavailable: requires a measured path and a compatible paired host.");
            } else {
                try {
                    NvHTTP http(address, httpsPort, serverCert, useTrueUid);
                    const QString info = http.getServerInfo(NvHTTP::NVLL_ERROR, true);
                    if (NvHTTP::getCurrentGame(info) != 0) {
                        udpStatus = ComputerModel::tr("UDP sweep skipped: a stream is active.");
                    } else if (NvHTTP::getXmlString(info, "PyroWaveUdpProbeVersion") != "1" ||
                               NvHTTP::getXmlString(info, "PyroWaveUdpHandshakeVersion") != "1") {
                        udpStatus = ComputerModel::tr("UDP sweep unavailable: update the host to a version with the authenticated UDP probe.");
                    } else {
                        const auto probe = [&](int kbps) {
                            progress(ComputerModel::tr("Testing forward UDP at %1 Mbps…").arg(kbps / 1000));
                            const auto sample = http.probePyroWaveUdp(kbps, 1200, tester->cancelToken(), true);
                            // Conservative generic-path thresholds, not the more permissive
                            // PyroWave visual-quality thresholds. Delay variation is relative
                            // arrival timing, not absolute one-way latency or loaded RTT.
                            const bool pass = sample.stable() && sample.lossPercent <= 0.5 &&
                                              sample.worstWindowLossPercent <= 1.0;
                            QVariantMap row;
                            row["wireMbps"] = kbps / 1000;
                            row["lossPercent"] = sample.lossPercent;
                            row["worstWindowLossPercent"] = sample.worstWindowLossPercent;
                            row["delayP99Ms"] = std::isfinite(sample.delayP99Ms) ? sample.delayP99Ms : -1.0;
                            row["delayGrowthMs"] = std::isfinite(sample.delayGrowthMs) ? sample.delayGrowthMs : -1.0;
                            row["passed"] = pass;
                            udpSamples.append(row);
                            return pass;
                        };
                        int best = 0;
                        for (int kbps : candidates) {
                            if (tester->isCancelled()) return;
                            if (!probe(kbps)) break;
                            best = kbps;
                        }
                        if (tester->isCancelled()) return;
                        if (best && probe(best)) udpConfirmedKbps = best;
                        if (tester->isCancelled()) return;
                        udpFailed = udpConfirmedKbps == 0;
                        udpStatus = udpFailed
                            ? ComputerModel::tr("No forward UDP rate passed twice. Do not apply a bitrate from this sweep.")
                            : ComputerModel::tr("Forward UDP confirmed %1 Mbps wire rate in two short probes; not a validated video bitrate.").arg(udpConfirmedKbps / 1000);
                    }
                } catch (const std::exception&) {
                    // Do not expose raw transport errors or address details in the report.
                    udpStatus = ComputerModel::tr("UDP sweep incomplete: host probe refused, timed out or failed.");
                    udpConfirmedKbps = 0;
                    udpFailed = true;
                }
            }
        }
        if (tester->isCancelled()) return;

        QVariantMap result;
        result["homeToWork"] = value(in.homeToWork);
        result["workToHome"] = value(in.workToHome);
        result["homeUp"] = value(in.homeUp);
        result["homeDown"] = value(in.homeDown);
        result["workUp"] = value(in.workUp);
        result["workDown"] = value(in.workDown);
        result["hostNote"] = hostNote;
        result["verdict"] = QString::fromStdString(verdict.text);
        result["suggestedMbps"] = verdict.suggestedMbps;
        result["capacityMbps"] = verdict.capacityMbps;
        result["udpConfirmedMbps"] = udpConfirmedKbps / 1000;
        result["udpFailed"] = udpFailed;
        result["udpStatus"] = udpStatus;
        result["udpSamples"] = udpSamples;
        result["maxBitrateKbps"] = vibelight::MaxProfileBitrateKbps;
        result["uuid"] = computerUuid;

        qInfo() << "[speedtest] bottleneck check finished";
        post([result](ComputerModel* model) {
            model->m_BottleneckTester.reset();
            emit model->bottleneckCompleted(result);
        });
    });
}
