#include "backend/computermanager.h"
#include "streaming/session.h"

#include <QAbstractListModel>
#include <QHash>
#include <QVariantMap>
#include <memory>

class SpeedTester;
class QProcess;

class ComputerModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QVariantList calibrationHosts READ calibrationHosts NOTIFY calibrationHostsChanged)

    Q_PROPERTY(QStringList hostsMissingCalibrationProtocol READ hostsMissingCalibrationProtocol NOTIFY calibrationHostsChanged)

    enum Roles
    {
        NameRole = Qt::UserRole,
        OnlineRole,
        PairedRole,
        BusyRole,
        WakeableRole,
        StatusUnknownRole,
        ServerSupportedRole,
        DetailsRole,
        ProfileSummaryRole,
        RecoveryEligibleRole
    };

public:
    explicit ComputerModel(QObject* object = nullptr);
    ~ComputerModel() override;

    // Must be called before any QAbstractListModel functions
    Q_INVOKABLE void initialize(ComputerManager* computerManager);

    QVariant data(const QModelIndex &index, int role) const override;

    int rowCount(const QModelIndex &parent) const override;

    virtual QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void deleteComputer(int computerIndex);

    Q_INVOKABLE QString generatePinString();

    Q_INVOKABLE void pairComputer(int computerIndex, QString pin);

    Q_INVOKABLE void testConnectionForComputer(int computerIndex);

    Q_INVOKABLE void wakeComputer(int computerIndex);

    // Explicitly configured, independently authenticated SSH recovery.
    Q_INVOKABLE QString recoveryAlias(const QString& uuid) const;
    Q_INVOKABLE QString recoverHost(const QString& uuid, const QString& alias);
    Q_INVOKABLE QString checkRecoveryHost(const QString& uuid, const QString& alias);

    Q_INVOKABLE void renameComputer(int computerIndex, QString name);

    Q_INVOKABLE QVariantMap get(int computerIndex) const;
    Q_INVOKABLE int indexOfUuid(const QString& uuid) const;
    Q_INVOKABLE QString uuidAt(int computerIndex) const;

    QVariantList calibrationHosts() const;
    QStringList hostsMissingCalibrationProtocol() const;

    Q_INVOKABLE Session* createSessionForCurrentGame(int computerIndex);

    // Monitor picker (Vibebeam hosts): asks the host which monitors it offers, then emits
    // monitorsReady. The choice is remembered per PC; an empty id means the host's own choice.
    Q_INVOKABLE bool supportsHostTwoFactorPreflight(int computerIndex) const;
    Q_INVOKABLE void checkTwoFactorForComputer(int computerIndex, QString code);
    Q_INVOKABLE void cancelTwoFactorForComputer(int computerIndex);

    // "Find the bottleneck": runs the speed legs off the UI thread and emits bottleneckProgress
    // steps, then bottleneckCompleted. cancelBottleneck() aborts it; no completion is emitted after.
    Q_INVOKABLE void findBottleneckForComputer(int computerIndex, bool includeUdp = false);
    Q_INVOKABLE void cancelBottleneck();
    Q_INVOKABLE int provisionalBitrateMbps(double capacityMbps, int headroomPercent) const;

    Q_INVOKABLE void chooseMonitorForComputer(int computerIndex);
    Q_INVOKABLE void setMonitorForComputer(int computerIndex, QString monitorId);
    Q_INVOKABLE QVariantMap profileForComputer(int computerIndex) const;
    Q_INVOKABLE QString saveProfileForComputer(QString uuid, QVariantMap values, bool enabled);

signals:
    void calibrationHostsChanged();
    void pairingCompleted(QVariant error);
    void recoveryCompleted(QString uuid, QString message);
    void connectionTestCompleted(int result, QString blockedPorts);
    void monitorsReady(int computerIndex, QStringList ids, QStringList names, QString current, QString error);
    void twoFactorCheckCompleted(int computerIndex, int status, QString error);
    void bottleneckProgress(QString step);
    void bottleneckCompleted(QVariantMap result);

private slots:
    void handleComputerStateChanged(NvComputer* computer);

    void handlePairingCompleted(NvComputer* computer, QString error);

private:
    QString runRecoveryCommand(const QString& uuid, const QString& alias, bool statusOnly);
    QProcess* m_RecoveryProcess = nullptr;
    QVector<NvComputer*> m_Computers;
    QHash<QString, quint64> m_MonitorRequestGenerations;
    QHash<QString, quint64> m_TwoFactorRequestGenerations;
    QHash<QString, quint64> m_BottleneckGenerations;
    std::shared_ptr<SpeedTester> m_BottleneckTester;
    QString m_BottleneckUuid;
    ComputerManager* m_ComputerManager;
};
