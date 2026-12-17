#pragma once

#include <QObject>
#include <QRect>

#include "SDL_compat.h"

class QUdpSocket;

class SystemProperties : public QObject
{
    Q_OBJECT

    friend class SystemPropertyQueryThread;

public:
    SystemProperties();
    ~SystemProperties();

    enum BenqGr10State { Gr10Absent, Gr10Unavailable, Gr10Ready };
    Q_ENUM(BenqGr10State)
    Q_INVOKABLE static BenqGr10State benqGr10State();

    static bool supportsSteamPerformanceOverlayWarning();

    // Static properties queried synchronously during the constructor
    Q_PROPERTY(bool isRunningWayland MEMBER isRunningWayland CONSTANT)
    Q_PROPERTY(bool isRunningXWayland MEMBER isRunningXWayland CONSTANT)
    Q_PROPERTY(bool isGamescopeSession MEMBER isGamescopeSession CONSTANT)
    Q_PROPERTY(bool supportsSteamPerformanceOverlayWarning READ supportsSteamPerformanceOverlayWarning CONSTANT)
    Q_PROPERTY(bool isWow64 MEMBER isWow64 CONSTANT)
    Q_PROPERTY(bool isDarwin MEMBER isDarwin CONSTANT)
    Q_PROPERTY(QString friendlyNativeArchName MEMBER friendlyNativeArchName CONSTANT)
    Q_PROPERTY(bool hasDesktopEnvironment MEMBER hasDesktopEnvironment CONSTANT)
    Q_PROPERTY(bool hasBrowser MEMBER hasBrowser CONSTANT)
    Q_PROPERTY(bool hasDiscordIntegration MEMBER hasDiscordIntegration CONSTANT)
    Q_PROPERTY(bool hasPyroWave MEMBER hasPyroWave CONSTANT)
    Q_PROPERTY(bool usesMaterial3Theme MEMBER usesMaterial3Theme CONSTANT)
    Q_PROPERTY(QString versionString MEMBER versionString CONSTANT)
    Q_PROPERTY(QString buildString MEMBER buildString CONSTANT)

    // Properties queried asynchronously (startAsyncLoad() must be called!)
    Q_PROPERTY(bool hasHardwareAcceleration MEMBER hasHardwareAcceleration NOTIFY hasHardwareAccelerationChanged)
    Q_PROPERTY(bool rendererAlwaysFullScreen MEMBER rendererAlwaysFullScreen NOTIFY rendererAlwaysFullScreenChanged)
    Q_PROPERTY(QString unmappedGamepads MEMBER unmappedGamepads NOTIFY unmappedGamepadsChanged)
    Q_PROPERTY(QSize maximumResolution MEMBER maximumResolution NOTIFY maximumResolutionChanged)
    Q_PROPERTY(bool supportsHdr MEMBER supportsHdr NOTIFY supportsHdrChanged)

    // Either startAsyncLoad()+waitForAsyncLoad() or refreshDisplays() must be invoked first
    Q_INVOKABLE QRect getNativeResolution(int displayIndex);
    Q_INVOKABLE QRect getSafeAreaResolution(int displayIndex);
    Q_INVOKABLE int getRefreshRate(int displayIndex);

    // Writes a text file with version/system info and the end of the newest log to the
    // Downloads folder, opens that folder, and returns the file's path ("" on failure).
    // Bitrate (kbps) suggested by the last in-stream connection check, or 0 if none
    Q_INVOKABLE int suggestedBitrateKbps();
    Q_INVOKABLE QString saveDiagnostics();
    Q_INVOKABLE bool copyRecentProblems(); // puts the latest warnings, errors, [clipboard] and [file] lines on the clipboard
    Q_INVOKABLE void openLogFolder();

    // "What's new" notes bundled with the app. shouldShowWhatsNew() is true the first time
    // this version runs; markWhatsNewSeen() remembers that it was shown.
    Q_INVOKABLE QString whatsNewText();
    Q_INVOKABLE QString differencesText();

    // Address of a new GitHub issue on this fork, pre-filled with the version and system details.
    // The diagnostics file (which can hold PC names and IP addresses) is never put in the URL.
    Q_INVOKABLE QString problemReportUrl();

    // The last key of the shortcuts menu hotkey (Ctrl+Alt+Shift+<letter>), saved between runs
    Q_INVOKABLE QStringList shortcutMenuHotkeyChoices();
    Q_INVOKABLE QString shortcutMenuHotkey();
    Q_INVOKABLE bool shortcutMenuAutoHide();
    Q_INVOKABLE void setShortcutMenuAutoHide(bool hide);
    Q_INVOKABLE bool keepMouseUnlocked();
    Q_INVOKABLE void setKeepMouseUnlocked(bool enabled);
    Q_INVOKABLE bool clipboardAutoSync();
    Q_INVOKABLE bool networkTestQueued();
    Q_INVOKABLE void queueNetworkTest(bool queued);
    Q_INVOKABLE bool bitrateLocked();
    Q_INVOKABLE void setBitrateLocked(bool locked);
    Q_INVOKABLE bool autoBitrate();
    Q_INVOKABLE void setAutoBitrate(bool enabled);
    Q_INVOKABLE int autoBitrateNotificationPosition();
    Q_INVOKABLE void setAutoBitrateNotificationPosition(int position);
    Q_INVOKABLE QString downloadFolder();
    Q_INVOKABLE bool setDownloadFolder(const QString& folder);
    Q_INVOKABLE bool openDownloadFolder();
    Q_INVOKABLE QString remotePlayClientPath() const;
    Q_INVOKABLE QString launchRemotePlayClient(const QString& executable);
    Q_INVOKABLE QString checkPs5Address(const QString& address);
    Q_INVOKABLE void cancelPs5Check();
    Q_INVOKABLE bool idleDisconnectEnabled();
    Q_INVOKABLE void setIdleDisconnectEnabled(bool enabled);
    Q_INVOKABLE void setClipboardAutoSync(bool enabled);
    Q_INVOKABLE void setShortcutMenuHotkey(const QString& letter);
    Q_INVOKABLE bool shouldShowWhatsNew();
    Q_INVOKABLE void markWhatsNewSeen();

    Q_INVOKABLE void startAsyncLoad();
    Q_INVOKABLE void waitForAsyncLoad();
    Q_INVOKABLE void refreshDisplays();

signals:
    void ps5CheckCompleted(QString message);
    void unmappedGamepadsChanged();
    void hasHardwareAccelerationChanged();
    void rendererAlwaysFullScreenChanged();
    void maximumResolutionChanged();
    void supportsHdrChanged();

private slots:
    void updateDecoderProperties(bool hasHardwareAcceleration, bool rendererAlwaysFullScreen, QSize maximumResolution, bool supportsHdr);

private:
    QUdpSocket* m_Ps5CheckSocket = nullptr;
    QThread* systemPropertyQueryThread = nullptr;
    SDL_Window* testWindow = nullptr;

    // Properties set by the constructor
    bool isRunningWayland;
    bool isRunningXWayland;
    bool isGamescopeSession = false;
    bool isWow64;
    QString friendlyNativeArchName;
    bool hasDesktopEnvironment;
    bool hasBrowser;
    bool hasDiscordIntegration;
    bool hasPyroWave;
    QString versionString;
    QString buildString;
    bool usesMaterial3Theme;
    bool isDarwin;

    // Properties only set if startAsyncLoad() is called
    bool hasHardwareAcceleration;
    bool rendererAlwaysFullScreen;
    QSize maximumResolution;
    bool supportsHdr;
    QString unmappedGamepads;

    // Properties set by refreshDisplays()
    QList<QRect> monitorNativeResolutions;
    QList<QRect> monitorSafeAreaResolutions;
    QList<int> monitorRefreshRates;
};

