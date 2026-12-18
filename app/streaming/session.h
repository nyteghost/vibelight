#pragma once

#include <QSemaphore>
#include "streamcheckreport.h"
#include "automaticcheck.h"
#include <QtGlobal>
#include <QMutex>
#include <QWaitCondition>
#include <QThread>
#include <QStringList>
#include <string>
#include <memory>
#include <atomic>
#include "streaming/sessionbitrate.h"
#include "streaming/vibelight_logic.h"
#include <QQuickWindow>

#include <atomic>
#include <memory>

#include <Limelight.h>
#include <opus_multistream.h>
#include "settings/streamingpreferences.h"
#include "input/input.h"
#include "video/decoder.h"
#include "audio/renderers/renderer.h"
#include "video/overlaymanager.h"
#include "video/clientpacingwarning.h"
#include "diagnostics/diagnosticcapture.h"
#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
#include "video/ffmpeg-renderers/macdisplaytiming.h"
#endif
#ifdef HAVE_KWIN_SCANOUT_GUARD
#include "streaming/kwinscanoutguard.h"
#endif

class ShortcutMenu;

class SupportedVideoFormatList : public QList<int>
{
public:
    operator int() const
    {
        int value = 0;

        for (const int v : *this) {
            value |= v;
        }

        return value;
    }

    void
    removeByMask(int mask)
    {
        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                this->removeAt(i);
            }
            else {
                i++;
            }
        }
    }

    void
    deprioritizeByMask(int mask)
    {
        QList<int> deprioritizedList;

        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                deprioritizedList.append(this->takeAt(i));
            }
            else {
                i++;
            }
        }

        this->append(std::move(deprioritizedList));
    }

    int maskByServerCodecModes(int serverCodecModes)
    {
        int mask = 0;

        const QMap<int, int> mapping = {
            {SCM_H264, VIDEO_FORMAT_H264},
            {SCM_H264_HIGH8_444, VIDEO_FORMAT_H264_HIGH8_444},
            {SCM_HEVC, VIDEO_FORMAT_H265},
            {SCM_HEVC_MAIN10, VIDEO_FORMAT_H265_MAIN10},
            {SCM_HEVC_REXT8_444, VIDEO_FORMAT_H265_REXT8_444},
            {SCM_HEVC_REXT10_444, VIDEO_FORMAT_H265_REXT10_444},
            {SCM_AV1_MAIN8, VIDEO_FORMAT_AV1_MAIN8},
            {SCM_AV1_MAIN10, VIDEO_FORMAT_AV1_MAIN10},
            {SCM_AV1_HIGH8_444, VIDEO_FORMAT_AV1_HIGH8_444},
            {SCM_AV1_HIGH10_444, VIDEO_FORMAT_AV1_HIGH10_444},
            {SCM_PYROWAVE, VIDEO_FORMAT_PYROWAVE},
            {SCM_PYROWAVE_444, VIDEO_FORMAT_PYROWAVE_444},
            {SCM_PYROWAVE_HDR10, VIDEO_FORMAT_PYROWAVE_HDR10},
            {SCM_PYROWAVE_HDR10_444, VIDEO_FORMAT_PYROWAVE_HDR10_444},
        };

        for (QMap<int, int>::const_iterator it = mapping.cbegin(); it != mapping.cend(); ++it) {
            if (serverCodecModes & it.key()) {
                mask |= it.value();
                serverCodecModes &= ~it.key();
            }
        }

        // Make sure nobody forgets to update this for new SCM values
        SDL_assert(serverCodecModes == 0);

        int val = *this;
        return val & mask;
    }
};

class Session : public QObject
{
    Q_OBJECT

    friend class SdlInputHandler;
    friend class DeferredSessionCleanupTask;
    friend class AsyncConnectionStartThread;

public:
    explicit Session(NvComputer* computer, NvApp& app, StreamingPreferences *preferences = nullptr);
    virtual ~Session();

    Q_INVOKABLE bool recoverDockVrr(QQuickWindow* window);
    Q_INVOKABLE void cancelDockVrrRecovery();
    Q_INVOKABLE bool checkSteamPerformanceOverlay(QQuickWindow* window);
    Q_INVOKABLE bool initialize(QQuickWindow* qtWindow);
    Q_INVOKABLE void start();
    Q_INVOKABLE void interrupt();

    // Auto-reconnect support (used by StreamSegue.qml)
    Q_INVOKABLE bool wantsReconnect() const;
    Q_INVOKABLE Session* createReconnectSession();

    // Answer the host's two-factor prompt (see twoFactorNeeded())
    Q_INVOKABLE void submitTwoFactorCode(QString code);
    Q_INVOKABLE void cancelTwoFactor();
    Q_PROPERTY(QStringList launchWarnings MEMBER m_LaunchWarnings NOTIFY launchWarningsChanged);

    static
    void getDecoderInfo(SDL_Window* window,
                        bool& isHardwareAccelerated, bool& isFullScreenOnly,
                        bool& isHdrSupported, QSize& maxResolution);

    // True in the extra window opened from the shortcuts menu ("Open second monitor window").
    // That window shows another monitor only: it never plays audio, reads gamepads, syncs the
    // clipboard or changes the bitrate, so the first window stays the only one doing those.
    static bool isSecondaryWindow()
    {
        static const bool secondary = qEnvironmentVariableIntValue("VIBELIGHT_SECONDARY") == 1;
        return secondary;
    }

    // Starts a second Vibelight window streaming the host's Remote Monitor. Returns false with a
    // short explanation if it can't be started.
    bool openSecondMonitorWindow(QString& error);

    static Session* get()
    {
        return s_ActiveSession;
    }

    Overlay::OverlayManager& getOverlayManager()
    {
        return m_OverlayManager;
    }

    bool clientPacingWarningsEnabled() const { return m_Preferences->connectionWarnings && !m_Preferences->hideVrrBufferWarnings; }
    ClientPacingWarning& clientPacingWarning() { return m_ClientPacingWarning; }
    bool hevcPacingAlternative() const { return m_HevcPacingAlternative; }

    int streamColorRange() const
    {
        return m_StreamConfig.colorRange;
    }

    QString vrrCalibrationContext() const;

    void flushWindowEvents();

    void setShouldExit(bool quitHostApp = false);

    void toggleShortcutMenu();
    // Trigger the nonblocking confirmation without waiting five hours.
    void requestIdlePromptTest() { m_TestIdlePrompt = true; }

    // Used by the shortcut menu's connection check
    bool getConnectionSnapshot(CONNECTION_SNAPSHOT& snapshot);

    QJsonObject streamCheckContext() const;
    std::shared_ptr<vibelight::CheckExportState> exportStreamingCheck(QJsonObject report, bool automatic = false);
    bool automaticCheckEnabled() const { return m_AutomaticCheck.enabled(); }
    void setAutomaticCheckEnabled(bool enabled);
    void deleteAutomaticResult();
    QJsonObject latestAutomaticResult() const;

    // "PC name  |  1920x1080@60  |  HEVC 10-bit", shown in the shortcut menu
    std::string getStreamSummary() const;

    // Clipboard sync with the host (Apollo-style hosts only). Blocks for up to a few seconds.
    bool getHostClipboard(QString& text, QString& error);
    bool setHostClipboard(const QString& text, QString& error);

    // Drag-and-drop: send a file dropped on the stream window to the host in the background.
    // The newest status line ("Sending a.txt...", "Sent a.txt") is picked up by the stream loop.
    void queueFileUpload(const QString& path);
    // Download the newest host-shared file to Downloads/Vibelight on a worker.
    void startDownloadNewestHostFile();
    void startDownloadHostFile(const QString& name);
    void requestHostFileList();
    bool takeHostFileList(QStringList& files, QString& error);
    void cancelFileTransfers();
    QString transferProgressText();
    bool takeUploadMessage(std::string& message, unsigned int& durationMs);

    // Clipboard sync without blocking the stream loop: the request runs on a worker thread and
    // reports through takeUploadMessage(). A pulled host clipboard is handed back through
    // takePulledClipboard() so the stream loop (main thread) can put it on the local clipboard.
    void startHostClipboardPush(const QString& text);
    void startHostClipboardPull();
    bool takePulledClipboard(QString& text);

    // Optional automatic clipboard sync (text only, both directions); see tickClipboardSync()
    void tickClipboardSync();

    // The local clipboard text, shared by clipboard history and automatic sync so it is read
    // once per change. Returns true and fills text when it changed since seenGeneration.
    bool takeLocalClipboardChange(quint64& seenGeneration, std::string& text);

    // Optional automatic bitrate control while streaming; see tickAutoBitrate()
    void tickAutoBitrate();
    bool saveNetworkBitrateLock(int kbps);
    bool hasHostBitrateLock() const;

    // How "paste as typing" sends text to this PC: Unicode text (default) or key presses.
    // Remembered per PC; PCs that were never set use the older global setting.
    bool typeAsKeyPresses() const;
    void setTypeAsKeyPresses(bool asKeys);
    int getStreamFps() const { return m_StreamConfig.fps; }

    int getConfiguredBitrateKbps() const
    {
        return m_StreamConfig.bitrate;
    }

signals:
    void dockVrrChecked(const QString& result);
    void stageStarting(QString stage);

    void stageFailed(QString stage, int errorCode, QString failingPorts);

    void connectionStarted();

    void displayLaunchError(QString text);

    // The host wants a two-factor code before it starts or resumes the stream.
    // The UI answers with submitTwoFactorCode() or cancelTwoFactor().
    void twoFactorNeeded(QString message);

    void quitStarting();

    void sessionFinished(int portTestResult);

    // Emitted after sessionFinished() when the session is ready to be destroyed
    void readyForDeletion();

    void launchWarningsChanged();
    void steamPerformanceOverlayChecked(bool off);

private:
    void exec();

    bool startConnectionAsync();

    bool validateLaunch(SDL_Window* testWindow);
    void applyAutoPyroWaveBitrate(int packetSize);

    void emitLaunchWarning(QString text);

    bool populateDecoderProperties(SDL_Window* window, int frameRate, bool probeMacUltraLowLatency = false);

    void qualifyPresentation(SDL_Window* window, int refresh);
    void snapshotPresentationSettings();

#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
    void qualifyMacUltraLowLatencyVrr();
#endif

    IAudioRenderer* createAudioRenderer(const POPUS_MULTISTREAM_CONFIGURATION opusConfig);

    bool initializeAudioRenderer();

    bool testAudio(int audioConfiguration);

    int getAudioRendererCapabilities(int audioConfiguration);

    int getWindowDimensions(int& x, int& y, int& width, int& height);
    SDL_Window* createStreamWindow(int x, int y, int width, int height, Uint32 flags);

    void toggleFullscreen();

    void notifyMouseEmulationMode(bool enabled);

    void updateOptimalWindowDisplayMode();

    enum class DecoderAvailability {
        None,
        Software,
        Hardware
    };

    static
    DecoderAvailability getDecoderAvailability(SDL_Window* window,
                                               StreamingPreferences::VideoDecoderSelection vds,
                                               int videoFormat, int width, int height, int frameRate);

    static
    bool chooseDecoder(StreamingPreferences::VideoDecoderSelection vds,
                       StreamingPreferences::RendererSelection renderer,
                       SDL_Window* window, int videoFormat, int width, int height,
                       int frameRate, bool enableVsync,
                       bool testOnly, IVideoDecoder*& chosenDecoder,
                       bool enableVrr = false, bool preferVrrRenderer = false,
                       int vrrDisplayRefreshHz = 0,
                       bool smoothVrrFrameTiming = true,
                       bool gamescopeMailbox = false, int vrrLatencyMode = 0,
                       bool gamescopeRepaint = false,
                       VrrTimingOptions vrrTimingOptions = {}, bool ultraLowLatencyVrr = false,
                       bool vrrDisplay = false, int gpuUpscalingMode = 0);

    static
    void clStageStarting(int stage);

    static
    void clStageFailed(int stage, int errorCode);

    static
    void clConnectionTerminated(int errorCode);

    static
    void clLogMessage(const char* format, ...);

    static
    void clRumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor);

    static
    void clConnectionStatusUpdate(int connectionStatus);

    static
    void clSetHdrMode(bool enabled);

    static
    void clRumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    static
    void clSetMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    static
    void clSetControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    static
    void clSetAdaptiveTriggers(uint16_t controllerNumber, uint8_t eventFlags, uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right);

    static
    int arInit(int audioConfiguration,
               const POPUS_MULTISTREAM_CONFIGURATION opusConfig,
               void* arContext, int arFlags);

    static
    void arCleanup();

    static
    void arDecodeAndPlaySample(char* sampleData, int sampleLength);

    static
    int drSetup(int videoFormat, int width, int height, int frameRate, void*, int);

    static
    void drCleanup();

    static
    int drSubmitDecodeUnit(PDECODE_UNIT du);

    struct PresentationSettings {
        bool effectiveVsync = false;
        bool requestLowLatency = false;
        bool hostAdaptiveHint = false;
        bool preferNativePresenter = false;
        // VRR setting with V-Sync and refresh headroom: the display follows
        // each submission. Otherwise V-Sync presents on fixed refreshes.
        bool vrrDisplay = false;
        bool ultraLowLatencyVrr = false;
        int vrrLatencyMode = 0;
        VrrTimingOptions vrrTimingOptions;
        bool gamescopeMailbox = false;
        bool gamescopeRepaint = false;
        bool smoothVrrFrameTiming = true;
        int refreshRate = 0;
        StreamingPreferences::WindowMode effectiveWindowMode = StreamingPreferences::WM_WINDOWED;
        StreamingPreferences::VideoDecoderSelection decoderSelection = StreamingPreferences::VDS_AUTO;
        StreamingPreferences::RendererSelection rendererSelection = StreamingPreferences::RS_AUTO;
    };

    StreamingPreferences* m_Preferences;
    const StreamingPreferences::StreamVideoSettings m_RequestedVideo;
    ClientPacingWarning m_ClientPacingWarning;
    std::shared_ptr<std::atomic_bool> m_DockVrrCancel;
    PresentationSettings m_PresentationSettings;
#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
    MacDisplayTiming m_MacUltraLowLatencyTarget;
#endif
    std::unique_ptr<DiagnosticCapture> m_DiagnosticCapture;
#ifdef HAVE_KWIN_SCANOUT_GUARD
    std::unique_ptr<KWinScanoutGuard> m_ScanoutGuard;
#endif
    bool m_IsFullScreen;
    bool m_HevcPacingAlternative = false;
    SupportedVideoFormatList m_SupportedVideoFormats; // Sorted in order of descending priority
    STREAM_CONFIGURATION m_StreamConfig;
    DECODER_RENDERER_CALLBACKS m_VideoCallbacks;
    AUDIO_RENDERER_CALLBACKS m_AudioCallbacks;
    NvComputer* m_Computer;
    NvApp m_App;
    SDL_Window* m_Window;
    IVideoDecoder* m_VideoDecoder;
    SDL_mutex* m_DecoderLock;
    bool m_AudioDisabled;
    bool m_AudioMuted;
    Uint32 m_FullScreenFlag;
    QQuickWindow* m_QtWindow;
    bool m_UnexpectedTermination;
    bool m_StreamStarted = false;       // The SDL stream loop was entered
    bool m_IsReconnectAttempt = false;  // This session was created to resume a dropped one
    bool m_ReconnectNeedsTwoFactor = false; // the host wants a code, which a background reconnect cannot ask for
    bool m_ReconnectEligible = false;   // The way this session ended is worth retrying
    SdlInputHandler* m_InputHandler;
    ShortcutMenu* m_ShortcutMenu;
    vibelight::AutomaticCheck m_AutomaticCheck;
    std::shared_ptr<vibelight::CheckExportState> m_AutomaticPending;
    quint32 m_LastAutomaticPoll = 0;
    void tickAutomaticCheck(bool stopping = false);
    // Shared with the upload worker thread, which may outlive the stream by a little
    struct UploadState {
        QMutex lock;
        QStringList queue;
        bool running = false;
        bool downloadBusy = false;
        bool fileListBusy = false;
        bool fileListReady = false;
        QStringList availableFiles;
        QString fileListError;
        std::atomic<bool> uploadCancel {false};
        std::atomic<bool> downloadCancel {false};
        std::atomic<int> uploadPercent {-1};
        std::atomic<int> downloadPercent {-1};
        QString activeUploadName;
        QString activeDownloadName;
        bool messageReady = false;
        std::string message;
        unsigned int messageMs = 0;
        bool clipboardBusy = false;
        bool pulledReady = false;
        QString pulledText;

        // Result of the last automatic clipboard sync request (see startAutoClipboardOp)
        bool autoDone = false;
        bool autoFailed = false;
        bool autoWasPull = false;
        QString autoText;
        QString autoError;
    };

    void startAutoClipboardOp(bool pull, const QString& text);
    bool m_ClipAutoEnabled = false;
    bool m_AutoBrStarted = false;
    std::unique_ptr<vibelight::SessionBitrateController> m_AutoBr;
    unsigned int m_AutoBrNextTick = 0;
    unsigned int m_AutoBrLastFrames = 0, m_AutoBrLastDropped = 0;
    unsigned int m_AutoBrLastDecoded = 0, m_AutoBrLastPacerDropped = 0;
    unsigned long long m_AutoBrLastDecodeUs = 0;
    std::shared_ptr<std::atomic<int>> m_AutoBrResult;   // worker -> loop: 0 idle/none, >0 applied kbps, -1 failed (host can't), -2 busy
    bool m_ClipAutoStarted = false;
    bool m_ClipHostBaselined = false;
    int m_ClipFailures = 0;
    unsigned int m_ClipNextPull = 0;
    unsigned int m_ClipNextCheck = 0;
    vibelight::ClipboardPullBackoff m_ClipPullBackoff{2000, 8000};
    quint64 m_ClipSeenGeneration = 0;
    QString m_ClipLastLocal;
    // SDL_CLIPBOARDUPDATE marks the local clipboard changed; until SDL proves it sends that
    // event, fall back to reading it every 2 seconds.
    vibelight::ClipboardChangeGate m_LocalClipGate{2000};
    std::string m_LocalClipText;
    quint64 m_LocalClipGeneration = 0;
    // Per-loop-pass housekeeping (clipboard, bitrate, menu timers) runs at most every 10 ms,
    // not once per input event.
    vibelight::IntervalGate m_HousekeepingGate{10};
    QString m_ClipLastHost;
    std::shared_ptr<UploadState> m_Upload = std::make_shared<UploadState>();
    int m_MouseEmulationRefCount;
    int m_FlushingWindowEventsRef;
    QStringList m_LaunchWarnings;
    QString m_HostLaunchWarning;
    bool m_ShouldExit;
    bool m_TestIdlePrompt = false;

    bool m_AsyncConnectionSuccess;

    bool promptForTwoFactorCode(const QString& message, QString& code);
    QMutex m_TwoFactorMutex;
    QWaitCondition m_TwoFactorWait;
    QString m_TwoFactorCode;
    bool m_TwoFactorAnswered = false;
    bool m_TwoFactorCancelled = false;
    bool m_TwoFactorAbort = false; // set once the session is interrupted so a pending prompt can't hang
    int m_PortTestResults;

    int m_ActiveVideoFormat;
    int m_ActiveVideoWidth;
    int m_ActiveVideoHeight;
    int m_ActiveVideoFrameRate;

    OpusMSDecoder* m_OpusDecoder;
    IAudioRenderer* m_AudioRenderer;
    OPUS_MULTISTREAM_CONFIGURATION m_ActiveAudioConfig;
    OPUS_MULTISTREAM_CONFIGURATION m_OriginalAudioConfig;
    int m_AudioSampleCount;
    Uint32 m_DropAudioEndTime;

    Overlay::OverlayManager m_OverlayManager;

    static CONNECTION_LISTENER_CALLBACKS k_ConnCallbacks;
    static Session* s_ActiveSession;
    static QSemaphore s_ActiveSessionSemaphore;
};
