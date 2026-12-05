#include "backend/computermanager.h"
#include "streaming/session.h"

#include <QAbstractListModel>
#include <QHash>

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
        ProfileSummaryRole
    };

public:
    explicit ComputerModel(QObject* object = nullptr);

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

    Q_INVOKABLE void chooseMonitorForComputer(int computerIndex);
    Q_INVOKABLE void setMonitorForComputer(int computerIndex, QString monitorId);
    Q_INVOKABLE QVariantMap profileForComputer(int computerIndex) const;
    Q_INVOKABLE QString saveProfileForComputer(QString uuid, QVariantMap values, bool enabled);

signals:
    void calibrationHostsChanged();
    void pairingCompleted(QVariant error);
    void connectionTestCompleted(int result, QString blockedPorts);
    void monitorsReady(int computerIndex, QStringList ids, QStringList names, QString current, QString error);
    void twoFactorCheckCompleted(int computerIndex, int status, QString error);

private slots:
    void handleComputerStateChanged(NvComputer* computer);

    void handlePairingCompleted(NvComputer* computer, QString error);

private:
    QVector<NvComputer*> m_Computers;
    QHash<QString, quint64> m_MonitorRequestGenerations;
    QHash<QString, quint64> m_TwoFactorRequestGenerations;
    ComputerManager* m_ComputerManager;
};
