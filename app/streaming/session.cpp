#include "streaming/input/dualsensehaptics.h"
#include "streaming/input/steamcontroller/steamcontrollerhost.h"
#include <QNetworkInterface>
#ifdef Q_OS_LINUX
#include <QFile>
#include <QScreen>
#include <QTimer>
#include "gr10recovery.h"
#ifdef MOONLIGHT_FLATPAK_BUILD
#include <QProcess>
#endif
#endif
#include <QSysInfo>
#include <QDir>
#include "settings/hostprofilestore.h"
#include "settings/mousecapturestore.h"
#include "streamcheckreport.h"
#include "diagnosticzip.h"
#include <QSaveFile>
#include <QJsonDocument>
#include <QDateTime>
#include <QUuid>
#include <QCoreApplication>
#include "session.h"
#include "settings/streamingpreferences.h"
#include "backend/systemproperties.h"
#include "streaming/streamutils.h"
#ifdef Q_OS_DARWIN
#include <CoreFoundation/CoreFoundation.h>
#include <QElapsedTimer>
#include "video/ffmpeg-renderers/macdisplaytiming.h"
#endif
#include "streaming/vrrratepolicy.h"
#include "video/pyrowave/pyrowavecalibrationpolicy.h"
#include "streaming/shortcutmenu.h"
#include "streaming/idlepresenceprompt.h"
#include "backend/richpresencemanager.h"
#include "streaming/gpuperformancehold.h"
#include "backend/networkbuffers.h"

#include <Limelight.h>
#include "SDL_compat.h"
#include "utils.h"

#ifdef HAVE_FFMPEG
#include "video/ffmpeg.h"
#include "video/ffmpeg-renderers/pacer/vrr/receivedeadline.h"
#ifdef Q_OS_WIN
#include "video/ffmpeg-renderers/pacer/vrrpacingworker.h"
#endif
#endif

#ifdef HAVE_SLVIDEO
#include "video/slvid.h"
#endif

#ifdef Q_OS_WIN32
// Scaling the icon down on Win32 looks dreadful, so render at lower res
#define ICON_SIZE 32
#else
#define ICON_SIZE 64
#endif

#define SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER 100
#define SDL_CODE_GAMECONTROLLER_RUMBLE 101
#define SDL_CODE_GAMECONTROLLER_RUMBLE_TRIGGERS 102
#define SDL_CODE_GAMECONTROLLER_SET_MOTION_EVENT_STATE 103
#define SDL_CODE_GAMECONTROLLER_SET_CONTROLLER_LED 104
#define SDL_CODE_GAMECONTROLLER_SET_ADAPTIVE_TRIGGERS 105

#include <openssl/rand.h>

#include <QtEndian>
#include <QSettings>
#include <QProcess>
#include <QDeadlineTimer>
#include <cstring>
#include <QCoreApplication>
#include <QThreadPool>
#include <QThread>
#include <QFileInfo>
#include <QMutexLocker>
#include <QSvgRenderer>
#include <QPainter>
#include <QImage>
#include <QGuiApplication>
#include <QCursor>
#include <QScreen>
#include <QCryptographicHash>
#include <QDir>
#include <QLockFile>
#include <QStandardPaths>

#ifdef Q_OS_WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QQuickOpenGLUtils>
#endif

#define CONN_TEST_SERVER "qt.conntest.moonlight-stream.org"

CONNECTION_LISTENER_CALLBACKS Session::k_ConnCallbacks = {
    Session::clStageStarting,
    nullptr,
    Session::clStageFailed,
    nullptr,
    Session::clConnectionTerminated,
    Session::clLogMessage,
    Session::clRumble,
    Session::clConnectionStatusUpdate,
    Session::clSetHdrMode,
    Session::clRumbleTriggers,
    Session::clSetMotionEventState,
    Session::clSetControllerLED,
    Session::clSetAdaptiveTriggers,
#if (defined(Q_OS_LINUX) || defined(Q_OS_WIN)) && SDL_VERSION_ATLEAST(2, 24, 0)
    DualSenseHaptics::receive,
#else
    nullptr,
#endif
};

Session* Session::s_ActiveSession;
QSemaphore Session::s_ActiveSessionSemaphore(1);

void Session::clStageStarting(int stage)
{
    // We know this is called on the same thread as LiStartConnection()
    // which happens to be the main thread, so it's cool to interact
    // with the GUI in these callbacks.
    emit s_ActiveSession->stageStarting(QString::fromLocal8Bit(LiGetStageName(stage)));
}

void Session::clStageFailed(int stage, int errorCode)
{
    if (stage == STAGE_RTSP_HANDSHAKE && errorCode == 503) {
        // The RTSP server answered, so a client-side port test cannot explain this refusal.
        emit s_ActiveSession->displayLaunchError(
            tr("The host could not start the stream (RTSP 503).\n\n"
               "Check the host's streaming logs for the cause."));
        return;
    }

    // Perform the port test now, while we're on the async connection thread and not blocking the UI.
    unsigned int portFlags = LiGetPortFlagsFromStage(stage);
    s_ActiveSession->m_PortTestResults = LiTestClientConnectivity(CONN_TEST_SERVER, 443, portFlags);

    char failingPorts[128];
    LiStringifyPortFlags(portFlags, ", ", failingPorts, sizeof(failingPorts));
    emit s_ActiveSession->stageFailed(QString::fromLocal8Bit(LiGetStageName(stage)), errorCode, QString(failingPorts));
}

void Session::clConnectionTerminated(int errorCode)
{
    unsigned int portFlags = LiGetPortFlagsFromTerminationErrorCode(errorCode);
    s_ActiveSession->m_PortTestResults = LiTestClientConnectivity(CONN_TEST_SERVER, 443, portFlags);

    // Display the termination dialog if this was not intended
    switch (errorCode) {
    case ML_ERROR_GRACEFUL_TERMINATION:
        break;

    case ML_ERROR_NO_VIDEO_TRAFFIC:
        s_ActiveSession->m_UnexpectedTermination = true;
        s_ActiveSession->m_ReconnectEligible = s_ActiveSession->m_StreamStarted;

        char ports[128];
        SDL_assert(portFlags != 0);
        LiStringifyPortFlags(portFlags, ", ", ports, sizeof(ports));
        emit s_ActiveSession->displayLaunchError(tr("No video received from host.") + "\n\n"+
                                                 tr("Check your firewall and port forwarding rules for port(s): %1").arg(ports));
        break;

    case ML_ERROR_NO_VIDEO_FRAME:
        s_ActiveSession->m_UnexpectedTermination = true;
        s_ActiveSession->m_ReconnectEligible = s_ActiveSession->m_StreamStarted;
        emit s_ActiveSession->displayLaunchError(tr("Your network connection isn't performing well. Reduce your video bitrate setting or try a faster connection."));
        break;

    case ML_ERROR_PROTECTED_CONTENT:
    case ML_ERROR_UNEXPECTED_EARLY_TERMINATION:
        s_ActiveSession->m_UnexpectedTermination = true;
        emit s_ActiveSession->displayLaunchError(tr("Something went wrong on your host PC when starting the stream.") + "\n\n" +
                                                 tr("Make sure you don't have any DRM-protected content open on your host PC. You can also try restarting your host PC."));
        break;

    case ML_ERROR_FRAME_CONVERSION:
        s_ActiveSession->m_UnexpectedTermination = true;
        emit s_ActiveSession->displayLaunchError(tr("The host PC reported a fatal video encoding error.") + "\n\n" +
                                                 tr("Try disabling HDR mode, changing the streaming resolution, or changing your host PC's display resolution."));
        break;

    default:
        s_ActiveSession->m_UnexpectedTermination = true;
        s_ActiveSession->m_ReconnectEligible = s_ActiveSession->m_StreamStarted;

        // We'll assume large errors are hex values
        bool hexError = qAbs(errorCode) > 1000;
        emit s_ActiveSession->displayLaunchError(tr("Connection terminated") + "\n\n" +
                                                 tr("Error code: %1").arg(errorCode, hexError ? 8 : 0, hexError ? 16 : 10, QChar('0')));
        break;
    }

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Connection terminated: %d",
                 errorCode);

    // Push a quit event to the main loop
    SDL_Event event;
    event.type = SDL_QUIT;
    event.quit.timestamp = SDL_GetTicks();
    SDL_PushEvent(&event);
}

void Session::clLogMessage(const char* format, ...)
{
    va_list ap;

    va_start(ap, format);
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION,
                    SDL_LOG_PRIORITY_INFO,
                    format,
                    ap);
    va_end(ap);
}

void Session::clRumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event rumbleEvent = {};
    rumbleEvent.type = SDL_USEREVENT;
    rumbleEvent.user.code = SDL_CODE_GAMECONTROLLER_RUMBLE;
    rumbleEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    rumbleEvent.user.data2 = (void*)(uintptr_t)((lowFreqMotor << 16) | highFreqMotor);
    SDL_PushEvent(&rumbleEvent);
}

void Session::clConnectionStatusUpdate(int connectionStatus)
{
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Connection status update: %d",
                connectionStatus);

    if (!s_ActiveSession->m_Preferences->connectionWarnings) {
        return;
    }

    switch (connectionStatus)
    {
    case CONN_STATUS_POOR:
        s_ActiveSession->m_OverlayManager.setStatusMessage(Overlay::StatusSource::Network,
                                                            s_ActiveSession->m_StreamConfig.bitrate > 5000 ?
                                                                "Slow connection to PC\nReduce your bitrate" : "Poor connection to PC");
        break;
    case CONN_STATUS_OKAY:
        s_ActiveSession->m_OverlayManager.setStatusMessage(Overlay::StatusSource::Network, "");
        break;
    }
}

void Session::clSetHdrMode(bool enabled)
{
    // If we're in the process of recreating our decoder when we get
    // this callback, we'll drop it. The main thread will make the
    // callback when it finishes creating the new decoder.
    if (SDL_TryLockMutex(s_ActiveSession->m_DecoderLock) == 0) {
        IVideoDecoder* decoder = s_ActiveSession->m_VideoDecoder;
        if (decoder != nullptr) {
            decoder->setHdrMode(enabled);
        }
        SDL_UnlockMutex(s_ActiveSession->m_DecoderLock);
    }
}

void Session::clRumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event rumbleEvent = {};
    rumbleEvent.type = SDL_USEREVENT;
    rumbleEvent.user.code = SDL_CODE_GAMECONTROLLER_RUMBLE_TRIGGERS;
    rumbleEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    rumbleEvent.user.data2 = (void*)(uintptr_t)((leftTrigger << 16) | rightTrigger);
    SDL_PushEvent(&rumbleEvent);
}

void Session::clSetMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event setMotionEventStateEvent = {};
    setMotionEventStateEvent.type = SDL_USEREVENT;
    setMotionEventStateEvent.user.code = SDL_CODE_GAMECONTROLLER_SET_MOTION_EVENT_STATE;
    setMotionEventStateEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    setMotionEventStateEvent.user.data2 = (void*)(uintptr_t)((motionType << 16) | reportRateHz);
    SDL_PushEvent(&setMotionEventStateEvent);
}

void Session::clSetControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event setControllerLEDEvent = {};
    setControllerLEDEvent.type = SDL_USEREVENT;
    setControllerLEDEvent.user.code = SDL_CODE_GAMECONTROLLER_SET_CONTROLLER_LED;
    setControllerLEDEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    setControllerLEDEvent.user.data2 = (void*)(uintptr_t)(r << 16 | g << 8 | b);
    SDL_PushEvent(&setControllerLEDEvent);
}

void Session::clSetAdaptiveTriggers(uint16_t controllerNumber, uint8_t eventFlags, uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right){
    if (controllerNumber >= MAX_GAMEPADS || !left || !right) return;
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event setControllerLEDEvent = {};
    setControllerLEDEvent.type = SDL_USEREVENT;
    setControllerLEDEvent.user.code = SDL_CODE_GAMECONTROLLER_SET_ADAPTIVE_TRIGGERS;
    setControllerLEDEvent.user.data1 = (void*)(uintptr_t)controllerNumber;

    // Based on the following SDL code:
    // https://github.com/libsdl-org/SDL/blob/120c76c84bbce4c1bfed4e9eb74e10678bd83120/test/testgamecontroller.c#L286-L307
    DualSenseOutputReport *state = (DualSenseOutputReport *) SDL_malloc(sizeof(DualSenseOutputReport));
    if (!state) return;
    *state = makeDualSenseTriggerReport(eventFlags, typeLeft, typeRight, left, right);

    setControllerLEDEvent.user.data2 = (void *) state;
    if (SDL_PushEvent(&setControllerLEDEvent) <= 0) SDL_free(state);
}

bool Session::chooseDecoder(StreamingPreferences::VideoDecoderSelection vds,
                            StreamingPreferences::RendererSelection renderer,
                            SDL_Window* window, int videoFormat, int width, int height,
                            int frameRate, bool enableVsync,
                            bool testOnly, IVideoDecoder*& chosenDecoder,
                            bool enableVrr, bool preferVrrRenderer, int vrrDisplayRefreshHz,
                            bool smoothVrrFrameTiming,
                            bool gamescopeMailbox, int vrrLatencyMode, bool gamescopeRepaint,
                            VrrTimingOptions vrrTimingOptions, bool ultraLowLatencyVrr,
                            bool vrrDisplay, int gpuUpscalingMode)
{
    DECODER_PARAMETERS params = {};

    // We should never have vsync enabled for test-mode.
    // It introduces unnecessary delay for renderers that may
    // block while waiting for a backbuffer swap.
    SDL_assert(!enableVsync || !testOnly);
    SDL_assert(!enableVrr || !testOnly);

    params.width = width;
    params.height = height;
    params.frameRate = frameRate;
    params.videoFormat = videoFormat;
    params.window = window;
    params.enableVsync = enableVsync;
    params.enableVrr = enableVrr;
    params.vrrDisplay = enableVrr && vrrDisplay;
    params.ultraLowLatencyVrr = ultraLowLatencyVrr;
    // Playback already sets enableVrr; the probe uses preferVrrRenderer alone so
    // it can match that renderer/color policy without starting VRR presentation.
    params.preferVrrRenderer = preferVrrRenderer || enableVrr;
    params.vrrLatencyMode = vrrLatencyMode;
    params.vrrTimingOptions = vrrTimingOptions;
    params.gamescopeMailbox = gamescopeMailbox;
    params.gamescopeRepaint = gamescopeRepaint;
    params.smoothVrrFrameTiming = smoothVrrFrameTiming;
    params.vrrDisplayRefreshHz = vrrDisplayRefreshHz;
    params.testOnly = testOnly;
    params.vds = vds;
    params.renderer = renderer;
    params.gpuUpscalingMode = testOnly ? 0 : gpuUpscalingMode;

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "V-sync %s",
                enableVsync ? "enabled" : "disabled");
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Native adaptive presenter %s",
                enableVrr ? "requested" : "not requested");
    if (params.preferVrrRenderer && !enableVrr) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "VRR renderer policy active for probe; VRR presentation disabled");
    }

#ifdef HAVE_SLVIDEO
    // SLVideo owns its own presentation path and has no VRR backend. Try it
    // as the normal fixed-presentation fallback without passing a misleading
    // active-VRR request; if it cannot initialize, FFmpeg still receives the
    // original parameters and may provide a real VRR-capable renderer.
    DECODER_PARAMETERS slVideoParams = params;
    slVideoParams.enableVrr = false;
    slVideoParams.vrrDisplayRefreshHz = 0;
    chosenDecoder = new SLVideoDecoder(testOnly);
    if (chosenDecoder->initialize(&slVideoParams)) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "SLVideo video decoder chosen (external fixed presentation)");
        return true;
    }
    else {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to load SLVideo decoder");
        delete chosenDecoder;
        chosenDecoder = nullptr;
    }
#endif

#ifdef HAVE_FFMPEG
    chosenDecoder = new FFmpegVideoDecoder(testOnly);
    if (chosenDecoder->initialize(&params)) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "FFmpeg-based video decoder chosen");
        return true;
    }
    else {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to load FFmpeg decoder");
        delete chosenDecoder;
        chosenDecoder = nullptr;
    }
#endif

#if !defined(HAVE_FFMPEG) && !defined(HAVE_SLVIDEO)
#error No video decoding libraries available!
#endif

    // If we reach this, we didn't initialize any decoders successfully
    return false;
}

int Session::drSetup(int videoFormat, int width, int height, int frameRate, void *, int)
{
    s_ActiveSession->m_ActiveVideoFormat = videoFormat;
    s_ActiveSession->m_ActiveVideoWidth = width;
    s_ActiveSession->m_ActiveVideoHeight = height;
    s_ActiveSession->m_ActiveVideoFrameRate = frameRate;

    // Defer decoder setup until we've started streaming so we
    // don't have to hide and show the SDL window (which seems to
    // cause pointer hiding to break on Windows).

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Video stream is %dx%dx%d (format 0x%x)",
                width, height, frameRate, videoFormat);

    return 0;
}

int Session::drSubmitDecodeUnit(PDECODE_UNIT du)
{
    // Use a lock since we'll be yanking this decoder out
    // from underneath the session when we initiate destruction.
    // We need to destroy the decoder on the main thread to satisfy
    // some API constraints (like DXVA2). If we can't acquire it,
    // that means the decoder is about to be destroyed, so we can
    // safely return DR_OK and wait for the IDR frame request by
    // the decoder reinitialization code.

    if (SDL_TryLockMutex(s_ActiveSession->m_DecoderLock) == 0) {
        IVideoDecoder* decoder = s_ActiveSession->m_VideoDecoder;
        if (decoder != nullptr) {
            int ret = decoder->submitDecodeUnit(du);
            SDL_UnlockMutex(s_ActiveSession->m_DecoderLock);
            return ret;
        }
        else {
            SDL_UnlockMutex(s_ActiveSession->m_DecoderLock);
            return DR_OK;
        }
    }
    else {
        // Decoder is going away. Ignore anything coming in until
        // the lock is released.
        return DR_OK;
    }
}

void Session::getDecoderInfo(SDL_Window* window,
                             bool& isHardwareAccelerated, bool& isFullScreenOnly,
                             bool& isHdrSupported, QSize& maxResolution)
{
    IVideoDecoder* decoder;

    // Since AV1 support on the host side is in its infancy, let's not consider
    // _only_ a working AV1 decoder to be acceptable and still show the warning
    // dialog indicating lack of hardware decoding support.

    // Try an HEVC Main10 decoder first to see if we have HDR support
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_H265_MAIN10, 1920, 1080, 60,
                      false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        isHdrSupported = decoder->isHdrSupported();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }

    // Try an AV1 Main10 decoder next to see if we have HDR support
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_AV1_MAIN10, 1920, 1080, 60,
                      false, true, decoder)) {
        // If we've got a working AV1 Main 10-bit decoder, we'll enable the HDR checkbox
        // but we will still continue probing to get other attributes for HEVC or H.264
        // decoders. See the AV1 comment at the top of the function for more info.
        isHdrSupported = decoder->isHdrSupported();
        delete decoder;
    }
    else {
        // If we found no hardware decoders with HDR, check for a renderer
        // that supports HDR rendering with software decoded frames.
        if (chooseDecoder(StreamingPreferences::VDS_FORCE_SOFTWARE,
                          StreamingPreferences::RS_PROBE_ONLY,
                          window, VIDEO_FORMAT_H265_MAIN10, 1920, 1080, 60,
                          false, true, decoder) ||
            chooseDecoder(StreamingPreferences::VDS_FORCE_SOFTWARE,
                          StreamingPreferences::RS_PROBE_ONLY,
                          window, VIDEO_FORMAT_AV1_MAIN10, 1920, 1080, 60,
                          false, true, decoder)) {
            isHdrSupported = decoder->isHdrSupported();
            delete decoder;
        }
        else {
            // We weren't compiled with an HDR-capable renderer or we don't
            // have the required GPU driver support for any HDR renderers.
            isHdrSupported = false;
        }
    }

    // Try a regular hardware accelerated HEVC decoder now
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_H265, 1920, 1080, 60,
                      false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }


#if 0 // See AV1 comment at the top of this function
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_AV1_MAIN8, 1920, 1080, 60,
                      false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }
#endif

    // If we still didn't find a hardware decoder, try H.264 now.
    // This will fall back to software decoding, so it should always work.
    if (chooseDecoder(StreamingPreferences::VDS_AUTO,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_H264, 1920, 1080, 60,
                      false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Failed to find ANY working H.264 or HEVC decoder!");
}

Session::DecoderAvailability
Session::getDecoderAvailability(SDL_Window* window,
                                StreamingPreferences::VideoDecoderSelection vds,
                                int videoFormat, int width, int height, int frameRate)
{
    IVideoDecoder* decoder;

    if (!chooseDecoder(vds,
                       StreamingPreferences::RS_PROBE_ONLY,
                       window, videoFormat, width, height, frameRate,
                       false, true, decoder)) {
        return DecoderAvailability::None;
    }

    bool hw = decoder->isHardwareAccelerated();

    delete decoder;

    return hw ? DecoderAvailability::Hardware : DecoderAvailability::Software;
}

bool Session::populateDecoderProperties(SDL_Window* window, int frameRate, bool probeMacUltraLowLatency)
{
    IVideoDecoder* decoder;

    // Match playback's renderer selection and VRR preference so that the host
    // color-range request is valid for the renderer that will present.
    // Test-only probing must not start VRR presentation.
    if (!chooseDecoder(m_PresentationSettings.decoderSelection,
                       m_PresentationSettings.rendererSelection,
                       window,
                       m_SupportedVideoFormats.first(),
                       m_StreamConfig.width,
                       m_StreamConfig.height,
                       frameRate,
                       false, true, decoder,
                       false,
                       m_PresentationSettings.preferNativePresenter)) {
        return false;
    }

    std::unique_ptr<IVideoDecoder> decoderOwner(decoder);
    m_PresentationSettings.hostAdaptiveHint = m_PresentationSettings.preferNativePresenter && decoder->probeNativePresentation(
        !m_PresentationSettings.effectiveVsync, m_IsFullScreen && m_FullScreenFlag == SDL_WINDOW_FULLSCREEN_DESKTOP);
#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
    if (probeMacUltraLowLatency) {
        auto* ffmpeg = dynamic_cast<FFmpegVideoDecoder*>(decoder);
        if (ffmpeg == nullptr || !ffmpeg->probeUltraLowLatencyVrr()) {
            return false;
        }
        const auto timing = queryMacDisplayTiming(window);
        if (!timing.nativeFullscreen || !timing.matchesExternalVariableRefresh(m_MacUltraLowLatencyTarget)) {
            return false;
        }
    }
#else
    Q_UNUSED(probeMacUltraLowLatency);
#endif

    m_VideoCallbacks.capabilities = decoder->getDecoderCapabilities();
    if (m_VideoCallbacks.capabilities & CAPABILITY_PULL_RENDERER) {
        // It is an error to pass a push callback when in pull mode
        m_VideoCallbacks.submitDecodeUnit = nullptr;
    }
    else {
        m_VideoCallbacks.submitDecodeUnit = drSubmitDecodeUnit;
    }

    if (Utils::getEnvironmentVariableOverride("COLOR_SPACE_OVERRIDE", &m_StreamConfig.colorSpace)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Using colorspace override: %d",
                    m_StreamConfig.colorSpace);
    }
    else {
        m_StreamConfig.colorSpace = decoder->getDecoderColorspace();
    }

    if (Utils::getEnvironmentVariableOverride("COLOR_RANGE_OVERRIDE", &m_StreamConfig.colorRange)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Using color range override: %d",
                    m_StreamConfig.colorRange);
    }
    else {
        m_StreamConfig.colorRange = decoder->getDecoderColorRange();
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Negotiated host color range: %s (VRR renderer policy %s)",
                m_StreamConfig.colorRange == COLOR_RANGE_FULL ? "full" : "limited",
                m_PresentationSettings.preferNativePresenter ? "active" : "inactive");

    if (decoder->isAlwaysFullScreen()) {
        m_IsFullScreen = true;
    }

    return true;
}

Session::Session(NvComputer* computer, NvApp& app, StreamingPreferences *preferences)
    : m_Preferences(preferences ? preferences->cloneForSession() : StreamingPreferences::get()->forHost(computer->uuid)),
      m_RequestedVideo(m_Preferences->videoSettingsForApp(preferences ? QString() : computer->uuid, app.id)),
      m_IsFullScreen(m_Preferences->windowMode != StreamingPreferences::WM_WINDOWED || !WMUtils::isRunningDesktopEnvironment()),
      m_Computer(computer),
      m_App(app),
      m_Window(nullptr),
      m_VideoDecoder(nullptr),
      m_DecoderLock(SDL_CreateMutex()),
      m_AudioMuted(isSecondaryWindow()),
      m_QtWindow(nullptr),
      m_UnexpectedTermination(true), // Failure prior to streaming is unexpected
      m_InputHandler(nullptr),
      m_ShortcutMenu(nullptr),
      m_MouseEmulationRefCount(0),
      m_FlushingWindowEventsRef(0),
      m_ShouldExit(false),
      m_AsyncConnectionSuccess(false),
      m_PortTestResults(0),
      m_OpusDecoder(nullptr),
      m_AudioRenderer(nullptr),
      m_AudioSampleCount(0),
      m_DropAudioEndTime(0)
{
    m_Preferences->setParent(this);
    m_AutomaticCheck.enable(QSettings().value("vibelight/automaticCheck", false).toBool(), isSecondaryWindow());
}

Session::~Session()
{
    // NB: This may not get destroyed for a long time! Don't put any non-trivial cleanup here.
    // Use Session::exec() or DeferredSessionCleanupTask instead.

    cancelDockVrrRecovery();
    SDL_DestroyMutex(m_DecoderLock);
}

void Session::snapshotPresentationSettings()
{
    m_PresentationSettings.decoderSelection = m_Preferences->videoDecoderSelection;
    m_PresentationSettings.rendererSelection = m_Preferences->rendererSelection;
    m_PresentationSettings.effectiveWindowMode = m_Preferences->windowMode;

    m_PresentationSettings.effectiveVsync = m_Preferences->enableVsync;
    m_PresentationSettings.smoothVrrFrameTiming = m_Preferences->smoothVrrFrameTiming;
    m_PresentationSettings.vrrLatencyMode = m_Preferences->vrrLatencyMode;
    m_PresentationSettings.vrrTimingOptions = m_Preferences->vrrTimingOptions();
    m_PresentationSettings.requestLowLatency = m_Preferences->ultraLowLatencyVrr;
    m_IsFullScreen = m_PresentationSettings.effectiveWindowMode != StreamingPreferences::WM_WINDOWED ||
                     !WMUtils::isRunningDesktopEnvironment();
}

void Session::qualifyPresentation(SDL_Window* window, int refresh)
{
    auto& settings = m_PresentationSettings;
    settings.refreshRate = refresh;
    settings.preferNativePresenter = VrrRatePolicy::hasAdaptiveHeadroom(m_StreamConfig.fps, refresh);
#ifdef Q_OS_DARWIN
    const auto timing = queryMacDisplayTiming(window);
    const bool fullscreen = window == m_Window ? timing.nativeFullscreen :
        settings.effectiveWindowMode != StreamingPreferences::WM_WINDOWED;
    settings.preferNativePresenter = settings.preferNativePresenter && fullscreen && timing.supportsVariableRefresh();
#endif
    // The VRR setting describes the display. With V-Sync and refresh headroom
    // the session presents for variable refresh exactly as VRR sessions did
    // before fixed refresh shared the adaptive buffer. Anything else with
    // V-Sync presents on fixed refreshes.
    settings.vrrDisplay = m_Preferences->enableVrr && settings.effectiveVsync &&
        settings.preferNativePresenter;
    // The playback renderer qualifies the actual device and swapchain during initialization.
    settings.ultraLowLatencyVrr = settings.preferNativePresenter && settings.requestLowLatency &&
        (window == m_Window || StreamUtils::supportsUltraLowLatencyVrr(window, refresh, m_RequestedVideo.hdr));
#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
    if (settings.preferNativePresenter && settings.requestLowLatency && window == m_Window) {
        settings.ultraLowLatencyVrr = timing.nativeFullscreen &&
            timing.supportsExternalVariableRefreshRate(m_StreamConfig.fps);
    }
#endif
}

bool Session::recoverDockVrr(QQuickWindow* window)
{
#ifdef Q_OS_LINUX
    if (!m_Preferences->benqGr10VrrRestart() || !m_Preferences->enableVrr || !m_Preferences->enableVsync || !window || !window->screen() || m_DockVrrCancel) {
        return false;
    }

    const auto dock = SystemProperties::benqGr10State();
    if (dock == SystemProperties::Gr10Absent) {
        qInfo() << "BenQ GR10 preflight skipped: supported controller not detected";
        return false;
    }

    const QString output = window->screen()->name();
    if (output != QStringLiteral("DP-1") && output != QStringLiteral("DP1")) {
        // A Gamescope virtual screen cannot identify the physical connector.
        // Only use it when DP-1 is the sole enabled output.
        const auto desktop = qgetenv("XDG_CURRENT_DESKTOP").toLower().split(':');
        const auto name = output.toUpper();
        const bool namedOtherConnector = name.startsWith("EDP") || name.startsWith("LVDS") ||
            name.startsWith("DP") || name.startsWith("HDMI") || name.startsWith("DSI");
        if (!desktop.contains("gamescope") || namedOtherConnector) {
            qInfo() << "BenQ GR10 preflight skipped: selected output" << output;
            return false;
        }

        const QDir drm(QStringLiteral("/sys/class/drm"));
        QStringList enabled;
        for (const QString& name : drm.entryList({"card*-*"}, QDir::Dirs)) {
            QFile state(drm.filePath(name + "/enabled"));
            const auto status = state.open(QIODevice::ReadOnly) ? state.readAll().trimmed() : QByteArray();
            if (status == "enabled") {
                enabled.append(name);
            } else if (status != "disabled") {
                qInfo() << "BenQ GR10 preflight skipped: DRM output state unavailable" << name;
                return false;
            }
        }
        if (enabled != QStringList{QStringLiteral("card0-DP-1")}) {
            qInfo() << "BenQ GR10 preflight skipped: ambiguous Gamescope output" << enabled;
            return false;
        }
    }

    auto cancelled = std::make_shared<std::atomic_bool>(false);
    auto result = std::make_shared<QString>();
    m_DockVrrCancel = cancelled;
    auto* thread = QThread::create([cancelled, result]() {
        *result = Gr10Recovery::run(*cancelled);
    });
    connect(thread, &QThread::finished, this, [this, cancelled, result]() {
        if (m_DockVrrCancel != cancelled) return;
        m_DockVrrCancel.reset();
        qInfo() << "BenQ GR10 preflight result:" << *result;
        emit dockVrrChecked(*result);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
    return true;
#else
    Q_UNUSED(window);
    return false;
#endif
}

void Session::cancelDockVrrRecovery()
{
#ifdef Q_OS_LINUX
    if (m_DockVrrCancel) {
        m_DockVrrCancel->store(true);
        m_DockVrrCancel.reset();
    }
#endif
}

bool Session::checkSteamPerformanceOverlay(QQuickWindow* window)
{
#if defined(Q_OS_LINUX) && defined(MOONLIGHT_FLATPAK_BUILD)
    if (!window || !SystemProperties::supportsSteamPerformanceOverlayWarning()) {
        return false;
    }

    // Let the launch screen paint while the helper waits briefly for focus
    // and MangoApp state to settle. Unknown state allows normal startup.
    auto* probe = new QProcess(QCoreApplication::instance());
    constexpr int MaxProbeMs = 300;
    connect(probe, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
        emit steamPerformanceOverlayChecked(status == QProcess::NormalExit && code == 0);
    });
    connect(probe, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            probe, &QObject::deleteLater);
    connect(probe, &QProcess::errorOccurred, this, [this, probe](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            probe->deleteLater();
            emit steamPerformanceOverlayChecked(false);
        }
    });
    QTimer::singleShot(MaxProbeMs, probe, &QProcess::kill);
    probe->setProgram(QStringLiteral("/app/libexec/probe-steam-performance-overlay"));
    probe->setArguments({QString::number(window->winId()), QString::number(QCoreApplication::applicationPid())});
    // Start on the next event-loop turn, so completion cannot run inline.
    QTimer::singleShot(0, probe, [probe]() { probe->start(); });
    return true;
#else
    Q_UNUSED(window);
    return false;
#endif
}

bool Session::initialize(QQuickWindow* qtWindow)
{
    m_QtWindow = qtWindow;

#ifdef Q_OS_DARWIN
    if (qEnvironmentVariableIntValue("I_WANT_BUGGY_FULLSCREEN") == 0) {
        // If we have a notch and the user specified one of the two native display modes
        // (notched or notchless), override the fullscreen mode to ensure it works as expected.
        // - SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES=0 will place the video underneath the notch
        // - SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES=1 will place the video below the notch
        bool shouldUseFullScreenSpaces = m_Preferences->windowMode != StreamingPreferences::WM_FULLSCREEN;
        SDL_DisplayMode desktopMode;
        SDL_Rect safeArea;
        for (int displayIndex = 0; StreamUtils::getNativeDesktopMode(displayIndex, &desktopMode, &safeArea); displayIndex++) {
            // Check if this display has a notch (safeArea != desktopMode)
            if (desktopMode.h != safeArea.h || desktopMode.w != safeArea.w) {
                // Check if we're trying to stream at the full native resolution (including notch)
                if (m_RequestedVideo.resolution.width() == desktopMode.w && m_RequestedVideo.resolution.height() == desktopMode.h) {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Overriding default fullscreen mode for native fullscreen resolution");
                    shouldUseFullScreenSpaces = false;
                    break;
                }
                else if (m_RequestedVideo.resolution.width() == safeArea.w && m_RequestedVideo.resolution.height() == safeArea.h) {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Overriding default fullscreen mode for native safe area resolution");
                    shouldUseFullScreenSpaces = true;
                    break;
                }
            }
        }

        // Using modesetting on modern versions of macOS is extremely unreliable
        // and leads to hangs, deadlocks, and other nasty stuff. The only time
        // people seem to use it is to get the full screen on notched Macs,
        // which setting SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES=1 also accomplishes
        // with much less headache.
        //
        // https://github.com/moonlight-stream/moonlight-qt/issues/973
        // https://github.com/moonlight-stream/moonlight-qt/issues/999
        // https://github.com/moonlight-stream/moonlight-qt/issues/1211
        // https://github.com/moonlight-stream/moonlight-qt/issues/1218
        SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, shouldUseFullScreenSpaces ? "1" : "0");
    }

    // SDL caches this hint when its Cocoa video driver starts. Adaptive-Sync
    // presentation needs native fullscreen, including on an external display;
    // the saved window preference or notch override must not select the older
    // borderless path for a requested VRR session.
    if (m_Preferences->enableVrr && m_Preferences->enableVsync) {
        SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "1");
    }
#endif

    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return false;
    }

    // Stop text input. SDL enables it by default
    // when we initialize the video subsystem, but this
    // causes an IME popup when certain keys are held down
    // on macOS.
    SDL_StopTextInput();

    LiInitializeStreamConfiguration(&m_StreamConfig);
    m_StreamConfig.width = m_RequestedVideo.resolution.width();
    m_StreamConfig.height = m_RequestedVideo.resolution.height();

    int x, y, width, height;
    getWindowDimensions(x, y, width, height);

    // Create a hidden window to use for decoder initialization tests
    SDL_Window* testWindow = StreamUtils::createTestWindow();
    if (!testWindow) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to create window for hardware decode test: %s",
                     SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }

    // createTestWindow() normally starts on display zero.  Move it to the
    // display selected for the real streaming window before snapshotting the
    // refresh rate, otherwise a multi-monitor session could qualify VRR using
    // the wrong panel's refresh.
    SDL_SetWindowPosition(testWindow, x, y);

    qInfo() << "Server GPU:" << m_Computer->gpuModel;
    qInfo() << "Server GFE version:" << m_Computer->gfeVersion;

    LiInitializeVideoCallbacks(&m_VideoCallbacks);
    m_VideoCallbacks.setup = drSetup;

    m_StreamConfig.fps = m_RequestedVideo.fps;
    snapshotPresentationSettings();
    m_StreamConfig.bitrate = m_RequestedVideo.bitrateKbps;
    int refresh = 0;
    StreamUtils::tryGetDisplayRefreshRate(testWindow, refresh);
    if (refresh > 1 && !m_RequestedVideo.fpsOverridden && !m_Preferences->customFps) {
        const int preset = m_Preferences->resolvePresetFps(m_StreamConfig.fps, refresh);
        if (preset > 0 && preset != m_StreamConfig.fps) {
            m_StreamConfig.fps = preset;
            if (m_Preferences->autoAdjustBitrate && !m_RequestedVideo.bitrateOverridden) {
                m_StreamConfig.bitrate = m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_PYROWAVE ?
                    StreamingPreferences::getDefaultPyroWaveBitrate(m_StreamConfig.width, m_StreamConfig.height,
                        preset, m_Preferences->enableYUV444, m_RequestedVideo.hdr) :
                    StreamingPreferences::getDefaultBitrate(m_StreamConfig.width, m_StreamConfig.height,
                        preset, m_Preferences->enableYUV444);
            }
        }
    }
    qualifyPresentation(testWindow, refresh);
    if (m_PresentationSettings.vrrDisplay) {
        // VRR uses adaptive presentation in borderless fullscreen. The saved
        // window mode is never overwritten and applies to other sessions.
        m_PresentationSettings.effectiveWindowMode = StreamingPreferences::WM_FULLSCREEN_DESKTOP;
        m_IsFullScreen = true;
    }
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Presentation: V-Sync %s, %s, %d FPS at %d Hz, Frame Pacing %s",
                m_PresentationSettings.effectiveVsync ? "on" : "off",
                m_PresentationSettings.vrrDisplay ? "variable refresh" :
                    m_PresentationSettings.effectiveVsync ? "fixed refresh" : "tearing allowed",
                m_StreamConfig.fps, refresh,
                m_PresentationSettings.smoothVrrFrameTiming ? "on" : "off");

#ifndef STEAM_LINK
    // Opt-in to all encryption features if we detect that the platform
    // has AES cryptography acceleration instructions and more than 2 cores.
    if (StreamUtils::hasFastAes() && SDL_GetCPUCount() > 2) {
        m_StreamConfig.encryptionFlags = ENCFLG_ALL;
    }
    else {
        // Enable audio encryption as long as we're not on Steam Link.
        // That hardware can hardly handle Opus decoding at all.
        m_StreamConfig.encryptionFlags = ENCFLG_AUDIO;
    }
#endif

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Video bitrate: %d kbps",
                m_StreamConfig.bitrate);

    RAND_bytes(reinterpret_cast<unsigned char*>(m_StreamConfig.remoteInputAesKey),
               sizeof(m_StreamConfig.remoteInputAesKey));

    // Only the first 4 bytes are populated in the RI key IV
    RAND_bytes(reinterpret_cast<unsigned char*>(m_StreamConfig.remoteInputAesIv), 4);

    switch (m_Preferences->audioConfig)
    {
    case StreamingPreferences::AC_STEREO:
        m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
        break;
    case StreamingPreferences::AC_51_SURROUND:
        m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_51_SURROUND;
        break;
    case StreamingPreferences::AC_71_SURROUND:
        m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_71_SURROUND;
        break;
    }

    LiInitializeAudioCallbacks(&m_AudioCallbacks);
    m_AudioCallbacks.init = arInit;
    m_AudioCallbacks.cleanup = arCleanup;
    m_AudioCallbacks.decodeAndPlaySample = arDecodeAndPlaySample;
    m_AudioCallbacks.capabilities = getAudioRendererCapabilities(m_StreamConfig.audioConfiguration);

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Audio channel count: %d",
                CHANNEL_COUNT_FROM_AUDIO_CONFIGURATION(m_StreamConfig.audioConfiguration));
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Audio channel mask: %X",
                CHANNEL_MASK_FROM_AUDIO_CONFIGURATION(m_StreamConfig.audioConfiguration));

    // Start with all codecs and profiles in priority order
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_HIGH10_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_MAIN10);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265_REXT10_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265_MAIN10);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_HIGH8_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_MAIN8);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265_REXT8_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H264_HIGH8_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H264);

    switch (m_Preferences->videoCodecConfig)
    {
    case StreamingPreferences::VCC_AUTO:
    {
        // Codecs are checked in order of ascending decode complexity to ensure
        // the the deprioritized list prefers lighter codecs for software decoding

        // H.264 is already the lowest priority codec, so we don't need to do
        // any probing for deprioritization for it here.

        auto hevcDA = getDecoderAvailability(testWindow,
                                             m_Preferences->videoDecoderSelection,
                                             m_Preferences->enableYUV444 ?
                                                 (m_RequestedVideo.hdr ? VIDEO_FORMAT_H265_REXT10_444 : VIDEO_FORMAT_H265_REXT8_444) :
                                                 (m_RequestedVideo.hdr ? VIDEO_FORMAT_H265_MAIN10 : VIDEO_FORMAT_H265),
                                             m_StreamConfig.width,
                                             m_StreamConfig.height,
                                             m_StreamConfig.fps);
        if (hevcDA == DecoderAvailability::None && m_RequestedVideo.hdr) {
            // Remove all 10-bit HEVC profiles
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_H265 & VIDEO_FORMAT_MASK_10BIT);

            // Check if we have 10-bit AV1 support
            auto av1DA = getDecoderAvailability(testWindow,
                                                m_Preferences->videoDecoderSelection,
                                                m_Preferences->enableYUV444 ? VIDEO_FORMAT_AV1_HIGH10_444 : VIDEO_FORMAT_AV1_MAIN10,
                                                m_StreamConfig.width,
                                                m_StreamConfig.height,
                                                m_StreamConfig.fps);
            if (av1DA == DecoderAvailability::None) {
                // Remove all 10-bit AV1 profiles
                m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_AV1 & VIDEO_FORMAT_MASK_10BIT);

                // There are no available 10-bit profiles, so reprobe for 8-bit HEVC
                // and we'll proceed as normal for an SDR streaming scenario.
                SDL_assert(!(m_SupportedVideoFormats & VIDEO_FORMAT_MASK_10BIT));
                hevcDA = getDecoderAvailability(testWindow,
                                                m_Preferences->videoDecoderSelection,
                                                m_Preferences->enableYUV444 ? VIDEO_FORMAT_H265_REXT8_444 : VIDEO_FORMAT_H265,
                                                m_StreamConfig.width,
                                                m_StreamConfig.height,
                                                m_StreamConfig.fps);
            }
        }

        if (hevcDA != DecoderAvailability::Hardware) {
            // Deprioritize HEVC unless the user forced software decoding and enabled HDR.
            // We need HEVC in that case because we cannot support 10-bit content with H.264,
            // which would ordinarily be prioritized for software decoding performance.
            if (m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE || !m_RequestedVideo.hdr) {
                m_SupportedVideoFormats.deprioritizeByMask(VIDEO_FORMAT_MASK_H265);
            }
        }

        // Deprioritize AV1 unless we can't hardware decode HEVC, and have HDR enabled
        // or we're on Windows or a non-x86 Linux/BSD.
        //
        // Normally, we'd assume hardware that can't decode HEVC definitely can't decode
        // AV1 either, and we wouldn't even bother probing for AV1 support. However, some
        // Windows business systems have HEVC support disabled in firmware from the factory,
        // yet they can still decode AV1 in hardware. To avoid falling back to H.264 on
        // these systems, we don't deprioritize AV1. This firmware-based HEVC licensing
        // behavior seems to be unique to Windows, and Linux on the same system is able
        // to decode HEVC in hardware normally using VAAPI.
        // https://www.reddit.com/r/GeForceNOW/comments/1omsckt/psa_be_wary_of_purchasing_dell_computers_with/
        //
        // Some embedded Linux platforms have incomplete V4L2 decoding support which can
        // lead to unusual cases where a system might support H.264 and AV1 but not HEVC,
        // even if the underlying hardware supports all three. RK3588 is an example of
        // such a SoC. To handle this situation, we will also probe for AV1 if we're on
        // a non-x86 non-macOS UNIX system.
        //
        // We want to keep AV1 at the top of the list for HDR with software decoding
        // because dav1d is higher performance than FFmpeg's HEVC software decoder.
        if (hevcDA == DecoderAvailability::Hardware
#if !defined(Q_OS_WIN32) && (!(defined(Q_OS_UNIX) && !defined(Q_OS_DARWIN)) || defined(Q_PROCESSOR_X86))
            || !m_RequestedVideo.hdr
#endif
            ) {
            m_SupportedVideoFormats.deprioritizeByMask(VIDEO_FORMAT_MASK_AV1);
        }
        else if (!m_RequestedVideo.hdr &&
                   getDecoderAvailability(testWindow,
                                          m_Preferences->videoDecoderSelection,
                                          m_Preferences->enableYUV444 ? VIDEO_FORMAT_AV1_HIGH8_444 : VIDEO_FORMAT_AV1_MAIN8,
                                          m_StreamConfig.width,
                                          m_StreamConfig.height,
                                          m_StreamConfig.fps) != DecoderAvailability::Hardware) {
            m_SupportedVideoFormats.deprioritizeByMask(VIDEO_FORMAT_MASK_AV1);
        }

#ifdef Q_OS_DARWIN
        {
            // Prior to GFE 3.11, GFE did not allow us to constrain
            // the number of reference frames, so we have to fixup the SPS
            // to allow decoding via VideoToolbox on macOS. Since we don't
            // have fixup code for HEVC, just avoid it if GFE is too old.
            QVector<int> gfeVersion = NvHTTP::parseQuad(m_Computer->gfeVersion);
            if (gfeVersion.isEmpty() || // Very old versions don't have GfeVersion at all
                    gfeVersion[0] < 3 ||
                    (gfeVersion[0] == 3 && gfeVersion[1] < 11)) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Disabling HEVC on macOS due to old GFE version");
                m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_H265);
            }
        }
#endif
        break;
    }
    case StreamingPreferences::VCC_FORCE_H264:
        m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_H264);
        break;
    case StreamingPreferences::VCC_FORCE_HEVC:
    case StreamingPreferences::VCC_FORCE_HEVC_HDR_DEPRECATED:
        m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_H265);
        break;
    case StreamingPreferences::VCC_FORCE_AV1:
        // We'll try to fall back to HEVC first if AV1 fails. We'd rather not fall back
        // straight to H.264 if the user asked for AV1 and the host doesn't support it.
        m_SupportedVideoFormats.removeByMask(~(VIDEO_FORMAT_MASK_AV1 | VIDEO_FORMAT_MASK_H265));
        break;
    case StreamingPreferences::VCC_FORCE_PYROWAVE:
        // PyroWave is only ever used on request, since it needs a wired link with
        // hundreds of Mbps to spare. Retain a conventional HDR path when
        // available, plus H.264 for SDR. Apply the user's HDR and chroma below.
        m_SupportedVideoFormats.removeByMask(~(VIDEO_FORMAT_MASK_H264 |
            ((VIDEO_FORMAT_MASK_H265 | VIDEO_FORMAT_MASK_AV1) & VIDEO_FORMAT_MASK_10BIT)));
        m_SupportedVideoFormats.prepend(VIDEO_FORMAT_PYROWAVE);
        m_SupportedVideoFormats.prepend(VIDEO_FORMAT_PYROWAVE_444);
        m_SupportedVideoFormats.prepend(VIDEO_FORMAT_PYROWAVE_HDR10);
        m_SupportedVideoFormats.prepend(VIDEO_FORMAT_PYROWAVE_HDR10_444);
        break;
    }

    // NB: Since deprioritization puts codecs in reverse order (at the bottom of the list),
    // we want to deprioritize for the most critical attributes last to ensure they are the
    // lowest priority codecs during server negotiation. Here we do that with YUV 4:4:4 and
    // HDR to ensure we never pick a codec profile that doesn't meet the user's requirement
    // if we can avoid it.

    // Mask off YUV 4:4:4 codecs if the option is not enabled
    if (!m_Preferences->enableYUV444) {
        m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_YUV444);
    }
    else {
        // Deprioritize YUV 4:2:0 codecs if the user wants YUV 4:4:4
        //
        // NB: Since this happens first before deprioritizing HDR, we will
        // pick a YUV 4:4:4 profile instead of a 10-bit profile if they
        // aren't both available together for any codec.
        m_SupportedVideoFormats.deprioritizeByMask(~VIDEO_FORMAT_MASK_YUV444);
    }

    // Mask off 10-bit codecs if HDR is not enabled
    if (!m_RequestedVideo.hdr) {
        m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
    }
    else {
        // Deprioritize 8-bit codecs if HDR is enabled
        m_SupportedVideoFormats.deprioritizeByMask(~VIDEO_FORMAT_MASK_10BIT);
    }

    if (m_PresentationSettings.vrrDisplay) {
        // Do not overwrite the saved mode, but always create a VRR session's
        // streaming window in the compatible borderless mode.
        m_FullScreenFlag = SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    else switch (m_PresentationSettings.effectiveWindowMode)
    {
    default:
        // Normally we'd default to fullscreen desktop when starting in windowed
        // mode, but in the case of a slow GPU, we want to use real fullscreen
        // to allow the display to assist with the video scaling work.
        if (WMUtils::isGpuSlow()) {
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN;
            break;
        }
        // Fall-through
    case StreamingPreferences::WM_FULLSCREEN_DESKTOP:
        // Only use full-screen desktop mode if we're running a desktop environment
        if (WMUtils::isRunningDesktopEnvironment()) {
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN_DESKTOP;
            break;
        }
        // Fall-through
    case StreamingPreferences::WM_FULLSCREEN:
#ifdef Q_OS_DARWIN
        if (qEnvironmentVariableIntValue("I_WANT_BUGGY_FULLSCREEN") == 0) {
            // Don't use "real" fullscreen on macOS by default. See comments above.
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN_DESKTOP;
        }
        else {
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN;
        }
#else
        m_FullScreenFlag = SDL_WINDOW_FULLSCREEN;
#endif
        break;
    }

#if !SDL_VERSION_ATLEAST(2, 0, 11)
    // HACK: Using a full-screen window breaks mouse capture on the Pi's LXDE
    // GUI environment. Force the session to use windowed mode (which won't
    // really matter anyway because the MMAL renderer always draws full-screen).
    if (!m_PresentationSettings.vrrDisplay && qgetenv("DESKTOP_SESSION") == "LXDE-pi") {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Forcing windowed mode on LXDE-Pi");
        m_FullScreenFlag = 0;
    }
#endif

    // Snapshot an alternative codec before force-AV1 validation removes it.
    // Match HDR/chroma and require hardware decoding at this stream size.
    m_HevcPacingAlternative = (m_SupportedVideoFormats & VIDEO_FORMAT_MASK_AV1) &&
        m_Computer->maxLumaPixelsHEVC != 0 &&
        getDecoderAvailability(testWindow, m_Preferences->videoDecoderSelection,
            m_Preferences->enableYUV444 ?
                (m_RequestedVideo.hdr ? VIDEO_FORMAT_H265_REXT10_444 : VIDEO_FORMAT_H265_REXT8_444) :
                (m_RequestedVideo.hdr ? VIDEO_FORMAT_H265_MAIN10 : VIDEO_FORMAT_H265),
            m_StreamConfig.width, m_StreamConfig.height, m_StreamConfig.fps) == DecoderAvailability::Hardware;

    // Check for validation errors/warnings and emit
    // signals for them, if appropriate
    bool ret = validateLaunch(testWindow);

    if (ret) {
        // Video format is now locked in
        m_StreamConfig.supportedVideoFormats = m_SupportedVideoFormats.front();

        // Populate decoder-dependent properties.
        // Must be done after validateLaunch() since m_StreamConfig is finalized.
        ret = populateDecoderProperties(testWindow, m_StreamConfig.fps);
    }

    SDL_DestroyWindow(testWindow);

    if (!ret) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }

    return true;
}

void Session::emitLaunchWarning(QString text)
{
    if (m_Preferences->configurationWarnings) {
        // Queue this launch warning to be displayed after validation
        m_LaunchWarnings.append(text);
        emit launchWarningsChanged();
    }
}

void Session::applyAutoPyroWaveBitrate(int packetSize)
{
    if (!m_Preferences->autoAdjustBitrate || m_RequestedVideo.bitrateOverridden) return;
    pyrowave::bandwidth::transport_t transport;
    {
        QReadLocker lock(&m_Computer->lock);
        transport = m_Computer->pyrowaveTransport;
    }
    if (packetSize > 0) transport.packetsize = packetSize;
    m_StreamConfig.bitrate = PyroWaveCalibration::defaultWireKbps(
        m_StreamConfig.width, m_StreamConfig.height, m_StreamConfig.fps,
        m_Preferences->enableYUV444, m_RequestedVideo.hdr, transport);
}

bool Session::validateLaunch(SDL_Window* testWindow)
{
    if (!m_Computer->isSupportedServerVersion) {
        emit displayLaunchError(tr("The version of GeForce Experience on %1 is not supported by this build of Vibelight. You must update Vibelight to stream from %1.").arg(m_Computer->name));
        return false;
    }

    if (m_PresentationSettings.requestLowLatency && m_PresentationSettings.effectiveVsync && !m_PresentationSettings.ultraLowLatencyVrr
#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
            && false // macOS qualifies its real fullscreen window in start().
#endif
            ) {
#if defined(Q_OS_WIN)
        emitLaunchWarning(tr("Ultra Low Latency VRR is not supported on this display or system. Upgrade to Windows 11 or later if needed; a supported GPU and driver are also required. Low-latency presentation will not be used."));
#elif defined(Q_OS_LINUX)
        if (StreamUtils::isSteamOS()) {
            if (qgetenv("XDG_CURRENT_DESKTOP").toLower().split(':').contains("gamescope")) {
                emitLaunchWarning(tr("Ultra Low Latency VRR is not supported on this display or system. Upgrade to SteamOS 3.10 or later if needed; a supported GPU and driver are also required. Low-latency presentation will not be used."));
            }
            else {
                emitLaunchWarning(tr("Ultra Low Latency VRR is not supported on this display or system. Upgrade to SteamOS 3.10 or later if needed. Desktop Mode also requires Wayland, a compatible Vulkan driver, and compositor commit timing enabled in the desktop session. Low-latency presentation will not be used."));
            }
        }
        else if (qgetenv("XDG_CURRENT_DESKTOP").toLower().split(':').contains("kde")) {
            emitLaunchWarning(tr("Ultra Low Latency VRR is not supported on this display or system. KDE Plasma 6.8 or newer and a compatible Vulkan driver are recommended. Desktop commit timing must also be enabled. Low-latency presentation will not be used."));
        }
        else {
            emitLaunchWarning(tr("Ultra Low Latency VRR is not supported on this display or system. A Wayland compositor, GPU, and driver that support scheduled Vulkan presentation are required. Low-latency presentation will not be used."));
        }
#else
        emitLaunchWarning(tr("Ultra Low Latency VRR is not supported on this display or system. Low-latency presentation will not be used."));
#endif
    }

    QSettings mouseSettings;
    const bool unlockedMouse = WMUtils::isRunningDesktopEnvironment() &&
                               vibelight::readKeepMouseUnlocked(mouseSettings);
    if ((m_Preferences->absoluteMouseMode || unlockedMouse) && !m_App.isAppCollectorGame) {
        emitLaunchWarning(tr("Your selection to enable remote desktop mouse mode may cause problems in games."));
    }

    if (m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_FORCE_SOFTWARE) {
        emitLaunchWarning(tr("Your settings selection to force software decoding may cause poor streaming performance."));
    }

    if (m_SupportedVideoFormats & VIDEO_FORMAT_MASK_PYROWAVE) {
        if (!(m_Computer->serverCodecModeSupport & SCM_PYROWAVE)) {
            emitLaunchWarning(tr("Your host PC doesn't support PyroWave. Using a standard video codec instead."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_PYROWAVE);
        }
        else if (getDecoderAvailability(testWindow,
                                        StreamingPreferences::VDS_FORCE_HARDWARE,
                                        m_SupportedVideoFormats.front(),
                                        m_StreamConfig.width,
                                        m_StreamConfig.height,
                                        m_StreamConfig.fps) == DecoderAvailability::None) {
            emitLaunchWarning(tr("This PC's GPU driver can't decode PyroWave. Using a standard video codec instead."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_PYROWAVE);
        }
        else {
            // Warn before launch using the configured packet size (LAN default if unset).
            applyAutoPyroWaveBitrate(m_Preferences->packetSize);
            const int hostLinkMbps = int(m_Computer->pyrowaveHostLinkMbps);
            if (hostLinkMbps > 0 && m_StreamConfig.bitrate > hostLinkMbps * 1000) {
                emitLaunchWarning(tr("PyroWave is set to %1 Mbps, but the host's %2 Mbps wired link carries at most %3 Mbps including FEC and headers. Lower the bitrate or run calibration.")
                                  .arg(m_StreamConfig.bitrate / 1000).arg(hostLinkMbps).arg(hostLinkMbps));
            }
            const int clientLinkMbps = NetworkBuffers::routedWiredLinkMbps(
                QHostAddress(m_Computer->activeAddress.address()));
            if (clientLinkMbps > 0 && m_StreamConfig.bitrate > clientLinkMbps * 1000) {
                emitLaunchWarning(tr("PyroWave is set to %1 Mbps, but this PC's %2 Mbps wired link carries at most %3 Mbps including FEC and headers. Lower the bitrate or run calibration.")
                                  .arg(m_StreamConfig.bitrate / 1000).arg(clientLinkMbps).arg(clientLinkMbps));
            }
#ifdef Q_OS_WIN
            const QString bufferWarning = NetworkBuffers::launchWarning();
            if (!bufferWarning.isEmpty()) {
                emitLaunchWarning(bufferWarning);
            }
#endif
        }
    }

    if (m_SupportedVideoFormats & VIDEO_FORMAT_MASK_AV1) {
        if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport & SCM_MASK_AV1) == 0) {
            if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_AV1) {
                emitLaunchWarning(tr("Your host software or GPU doesn't support encoding AV1."));
            }

            // Moonlight-common-c will handle this case already, but we want
            // to set this explicitly here so we can do our hardware acceleration
            // check below.
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_AV1);
        }
        else {
            if (!m_RequestedVideo.hdr && // HDR is checked below
                 m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_AUTO && // Force hardware decoding checked below
                 m_Preferences->videoCodecConfig != StreamingPreferences::VCC_AUTO && // Auto VCC is already checked in initialize()
                 getDecoderAvailability(testWindow,
                                        m_Preferences->videoDecoderSelection,
                                        VIDEO_FORMAT_AV1_MAIN8,
                                        m_StreamConfig.width,
                                        m_StreamConfig.height,
                                        m_StreamConfig.fps) != DecoderAvailability::Hardware) {
                emitLaunchWarning(tr("Using software decoding due to your selection to force AV1 without GPU support. This may cause poor streaming performance."));
            }

            if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_AV1) {
                m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_AV1);
            }
        }
    }

    if (m_SupportedVideoFormats & VIDEO_FORMAT_MASK_H265) {
        if (m_Computer->maxLumaPixelsHEVC == 0) {
            if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_HEVC) {
                emitLaunchWarning(tr("Your host PC doesn't support encoding HEVC."));
            }

            // Moonlight-common-c will handle this case already, but we want
            // to set this explicitly here so we can do our hardware acceleration
            // check below.
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_H265);
        }
        else {
            if (!m_RequestedVideo.hdr && // HDR is checked below
                 m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_AUTO && // Force hardware decoding checked below
                 m_Preferences->videoCodecConfig != StreamingPreferences::VCC_AUTO && // Auto VCC is already checked in initialize()
                 getDecoderAvailability(testWindow,
                                        m_Preferences->videoDecoderSelection,
                                        VIDEO_FORMAT_H265,
                                        m_StreamConfig.width,
                                        m_StreamConfig.height,
                                        m_StreamConfig.fps) != DecoderAvailability::Hardware) {
                emitLaunchWarning(tr("Using software decoding due to your selection to force HEVC without GPU support. This may cause poor streaming performance."));
            }

            if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_HEVC) {
                m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_H265);
            }
        }
    }

    if (!(m_SupportedVideoFormats & ~VIDEO_FORMAT_MASK_H264) &&
            m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_AUTO &&
            getDecoderAvailability(testWindow,
                                   m_Preferences->videoDecoderSelection,
                                   VIDEO_FORMAT_H264,
                                   m_StreamConfig.width,
                                   m_StreamConfig.height,
                                   m_StreamConfig.fps) != DecoderAvailability::Hardware) {

        if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_H264) {
            emitLaunchWarning(tr("Using software decoding due to your selection to force H.264 without GPU support. This may cause poor streaming performance."));
        }
        else {
            if (m_Computer->maxLumaPixelsHEVC == 0 &&
                    getDecoderAvailability(testWindow,
                                           m_Preferences->videoDecoderSelection,
                                           VIDEO_FORMAT_H265,
                                           m_StreamConfig.width,
                                           m_StreamConfig.height,
                                           m_StreamConfig.fps) == DecoderAvailability::Hardware) {
                emitLaunchWarning(tr("Your host PC and client PC don't support the same video codecs. This may cause poor streaming performance."));
            }
            else {
                emitLaunchWarning(tr("Your client GPU doesn't support H.264 decoding. This may cause poor streaming performance."));
            }
        }
    }

    if (m_RequestedVideo.hdr) {
        if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_H264) {
            emitLaunchWarning(tr("HDR is not supported using the H.264 codec."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
        }
        else if (!(m_SupportedVideoFormats & VIDEO_FORMAT_MASK_10BIT)) {
            emitLaunchWarning(tr("This PC's GPU doesn't support 10-bit HEVC or AV1 decoding for HDR streaming."));
        }
        // Check that the server GPU supports HDR
        else if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport & SCM_MASK_10BIT) == 0) {
            emitLaunchWarning(tr("Your host PC doesn't support HDR streaming."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
        }
        else if (m_Preferences->videoCodecConfig != StreamingPreferences::VCC_AUTO) { // Auto was already checked during init
            bool displayedHdrSoftwareDecodeWarning = false;

            // Check that the available HDR-capable codecs on the client and server are compatible
            if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport & SCM_AV1_MAIN10)) {
                auto da = getDecoderAvailability(testWindow,
                                                 m_Preferences->videoDecoderSelection,
                                                 VIDEO_FORMAT_AV1_MAIN10,
                                                 m_StreamConfig.width,
                                                 m_StreamConfig.height,
                                                 m_StreamConfig.fps);
                if (da == DecoderAvailability::None) {
                    emitLaunchWarning(tr("This PC's GPU doesn't support AV1 Main10 decoding for HDR streaming."));
                    m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_AV1_MAIN10);
                }
                else if (da == DecoderAvailability::Software &&
                           m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE &&
                           !displayedHdrSoftwareDecodeWarning) {
                    emitLaunchWarning(tr("Using software decoding due to your selection to force HDR without GPU support. This may cause poor streaming performance."));
                    displayedHdrSoftwareDecodeWarning = true;
                }
            }
            if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport & SCM_HEVC_MAIN10)) {
                auto da = getDecoderAvailability(testWindow,
                                                 m_Preferences->videoDecoderSelection,
                                                 VIDEO_FORMAT_H265_MAIN10,
                                                 m_StreamConfig.width,
                                                 m_StreamConfig.height,
                                                 m_StreamConfig.fps);
                if (da == DecoderAvailability::None) {
                    emitLaunchWarning(tr("This PC's GPU doesn't support HEVC Main10 decoding for HDR streaming."));
                    m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_H265_MAIN10);
                }
                else if (da == DecoderAvailability::Software &&
                         m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE &&
                         !displayedHdrSoftwareDecodeWarning) {
                    emitLaunchWarning(tr("Using software decoding due to your selection to force HDR without GPU support. This may cause poor streaming performance."));
                    displayedHdrSoftwareDecodeWarning = true;
                }
            }
        }

        // Check for compatibility between server and client codecs
        if ((m_SupportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) && // Ignore this check if we already failed one above
            !(m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport) & VIDEO_FORMAT_MASK_10BIT)) {
            emitLaunchWarning(tr("Your host PC and client PC don't support the same HDR video codecs."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
        }
    }

    if (m_Preferences->enableYUV444) {
        if (!(m_Computer->serverCodecModeSupport & SCM_MASK_YUV444)) {
            emitLaunchWarning(tr("Your host PC doesn't support YUV 4:4:4 streaming."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_YUV444);
        }
        else {
            m_SupportedVideoFormats.removeByMask(~m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport));

            if (!m_SupportedVideoFormats.isEmpty() &&
                !(m_SupportedVideoFormats.front() & VIDEO_FORMAT_MASK_YUV444)) {
                emitLaunchWarning(tr("Your host PC doesn't support YUV 4:4:4 streaming for selected video codec."));
            }
            else if (m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE) {
                while (!m_SupportedVideoFormats.isEmpty() &&
                       (m_SupportedVideoFormats.front() & VIDEO_FORMAT_MASK_YUV444) &&
                       getDecoderAvailability(testWindow,
                                              m_Preferences->videoDecoderSelection,
                                              m_SupportedVideoFormats.front(),
                                              m_StreamConfig.width,
                                              m_StreamConfig.height,
                                              m_StreamConfig.fps) != DecoderAvailability::Hardware) {
                    if (m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_FORCE_HARDWARE) {
                        m_SupportedVideoFormats.removeFirst();
                    }
                    else {
                        emitLaunchWarning(tr("Using software decoding due to your selection to force YUV 4:4:4 without GPU support. This may cause poor streaming performance."));
                        break;
                    }
                }
                if (!m_SupportedVideoFormats.isEmpty() &&
                    !(m_SupportedVideoFormats.front() & VIDEO_FORMAT_MASK_YUV444)) {
                    emitLaunchWarning(tr("This PC's GPU doesn't support YUV 4:4:4 decoding for selected video codec."));
                }
            }
        }
    }

    if (m_StreamConfig.width >= 3840) {
        // Only allow 4K on GFE 3.x+
        if (m_Computer->gfeVersion.isEmpty() || m_Computer->gfeVersion.startsWith("2.")) {
            emitLaunchWarning(tr("GeForce Experience 3.0 or higher is required for 4K streaming."));

            m_StreamConfig.width = 1920;
            m_StreamConfig.height = 1080;
        }
    }

    // Test if audio works at the specified audio configuration
    bool audioTestPassed = testAudio(m_StreamConfig.audioConfiguration);

    // Gracefully degrade to stereo if surround sound doesn't work
    if (!audioTestPassed && CHANNEL_COUNT_FROM_AUDIO_CONFIGURATION(m_StreamConfig.audioConfiguration) > 2) {
        audioTestPassed = testAudio(AUDIO_CONFIGURATION_STEREO);
        if (audioTestPassed) {
            m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
            emitLaunchWarning(tr("Your selected surround sound setting is not supported by the current audio device."));
        }
    }

    // If nothing worked, warn the user that audio will not work
    if (!audioTestPassed) {
        emitLaunchWarning(tr("Failed to open audio device. Audio will be unavailable during this session."));
    }

    // Check for unmapped gamepads
    if (!SdlInputHandler::getUnmappedGamepads().isEmpty()) {
        emitLaunchWarning(tr("An attached gamepad has no mapping and won't be usable. Visit the Vibelight help to resolve this."));
    }

    // If we removed all codecs with the checks above, use H.264 as the codec of last resort.
    if (m_SupportedVideoFormats.empty()) {
        m_SupportedVideoFormats.append(VIDEO_FORMAT_H264);
    }

    // NVENC will fail to initialize when any dimension exceeds 4096 using:
    // - H.264 on all versions of NVENC
    // - HEVC prior to Pascal
    //
    // However, if we aren't using Nvidia hosting software, don't assume anything about
    // encoding capabilities by using HEVC Main 10 support. It will likely be wrong.
    if ((m_StreamConfig.width > 4096 || m_StreamConfig.height > 4096) && m_Computer->isNvidiaServerSoftware) {
        // Pascal added support for 8K HEVC encoding support. Maxwell 2 could encode HEVC but only up to 4K.
        // We can't directly identify Pascal, but we can look for HEVC Main10 which was added in the same generation.
        if (m_Computer->maxLumaPixelsHEVC == 0 || !(m_Computer->serverCodecModeSupport & SCM_HEVC_MAIN10)) {
            emit displayLaunchError(tr("Your host PC's GPU doesn't support streaming video resolutions over 4K."));
            return false;
        }
        else if ((m_SupportedVideoFormats & ~VIDEO_FORMAT_MASK_H264) == 0) {
            emit displayLaunchError(tr("Video resolutions over 4K are not supported by the H.264 codec."));
            return false;
        }
    }

    if (m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_FORCE_HARDWARE &&
            !(m_SupportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) && // HDR was already checked for hardware decode support above
            getDecoderAvailability(testWindow,
                                   m_Preferences->videoDecoderSelection,
                                   m_SupportedVideoFormats.front(),
                                   m_StreamConfig.width,
                                   m_StreamConfig.height,
                                   m_StreamConfig.fps) != DecoderAvailability::Hardware) {
        if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_AUTO) {
            emit displayLaunchError(tr("Your selection to force hardware decoding cannot be satisfied due to missing hardware decoding support on this PC's GPU."));
        }
        else {
            emit displayLaunchError(tr("Your codec selection and force hardware decoding setting are not compatible. This PC's GPU lacks support for decoding your chosen codec."));
        }

        // Fail the launch, because we won't manage to get a decoder for the actual stream
        return false;
    }

    return true;
}


class DeferredSessionCleanupTask : public QRunnable
{
public:
    DeferredSessionCleanupTask(Session* session) :
        m_Session(session) {}

private:
    virtual ~DeferredSessionCleanupTask() override
    {
        // Allow another session to start now that we're cleaned up
        Session::s_ActiveSession = nullptr;
        Session::s_ActiveSessionSemaphore.release();

        // Notify that the session is ready to be cleaned up
        emit m_Session->readyForDeletion();
    }

    void run() override
    {
        // Only quit the running app if our session terminated gracefully
        bool shouldQuit =
                !m_Session->m_UnexpectedTermination &&
                m_Session->m_Preferences->quitAppAfter;

        // Notify the UI
        if (shouldQuit) {
            emit m_Session->quitStarting();
        }
        else {
            emit m_Session->sessionFinished(m_Session->m_PortTestResults);
        }

        // The video decoder must already be destroyed, since it could
        // try to interact with APIs that can only be called between
        // LiStartConnection() and LiStopConnection().
        SDL_assert(m_Session->m_VideoDecoder == nullptr);

        // Finish cleanup of the connection state
        LiStopConnection();

        // Perform a best-effort app quit
        if (shouldQuit) {
            NvHTTP http(m_Session->m_Computer);

            // Logging is already done inside NvHTTP
            try {
                http.quitApp();
            } catch (const GfeHttpResponseException&) {
            } catch (const QtNetworkReplyException&) {
            }

            // Session is finished now
            emit m_Session->sessionFinished(m_Session->m_PortTestResults);
        }

        // Exit the entire program if requested
        if (m_Session->m_DiagnosticCapture) {
            Utils::flushLogs();
            m_Session->m_DiagnosticCapture.reset();
        }

        if (m_Session->m_ShouldExit) {
            QCoreApplication::instance()->quit();
        }
    }

    Session* m_Session;
};

int Session::getWindowDimensions(int& x, int& y, int& width, int& height)
{
    int displayIndex = 0;

    if (m_Window != nullptr) {
        displayIndex = SDL_GetWindowDisplayIndex(m_Window);
        SDL_assert(displayIndex >= 0);
    }
    // Create our window on the same display that Qt's UI
    // was being displayed on.
    else {
        Q_ASSERT(m_QtWindow != nullptr);
        if (m_QtWindow != nullptr) {
            QScreen* screen = m_QtWindow->screen();
            if (screen != nullptr) {
                QRect displayRect = screen->geometry();

                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Qt UI screen is at (%d,%d)",
                            displayRect.x(), displayRect.y());
                for (int i = 0; i < SDL_GetNumVideoDisplays(); i++) {
                    SDL_Rect displayBounds;

                    if (SDL_GetDisplayBounds(i, &displayBounds) == 0) {
                        if (displayBounds.x == displayRect.x() &&
                            displayBounds.y == displayRect.y()) {
                            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                        "SDL found matching display %d",
                                        i);
                            displayIndex = i;
                            break;
                        }
                    }
                    else {
                        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                                    "SDL_GetDisplayBounds(%d) failed: %s",
                                    i, SDL_GetError());
                    }
                }
            }
            else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Qt window is not associated with a QScreen!");
            }
        }
    }

    SDL_Rect usableBounds;
    if (SDL_GetDisplayUsableBounds(displayIndex, &usableBounds) == 0) {
        // If the stream resolution fits within the usable display area, use it directly
        if (m_StreamConfig.width <= usableBounds.w &&
            m_StreamConfig.height <= usableBounds.h) {
            width = m_StreamConfig.width;
            height = m_StreamConfig.height;
        } else {
            // Otherwise, use 80% of usable bounds and preserve aspect ratio
            SDL_Rect src, dst;
            src.x = src.y = dst.x = dst.y = 0;
            src.w = m_StreamConfig.width;
            src.h = m_StreamConfig.height;

            dst.w = ((int)(usableBounds.w * 0.80f)) & ~0x1;  // even width
            dst.h = ((int)(usableBounds.h * 0.80f)) & ~0x1;  // even height

            StreamUtils::scaleSourceToDestinationSurface(&src, &dst);

            width = dst.w;
            height = dst.h;
        }
    }
    else {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_GetDisplayUsableBounds() failed: %s",
                     SDL_GetError());

        width = m_StreamConfig.width;
        height = m_StreamConfig.height;
    }

    x = y = SDL_WINDOWPOS_CENTERED_DISPLAY(displayIndex);
    return displayIndex;
}

SDL_Window* Session::createStreamWindow(int x, int y, int width, int height, Uint32 flags)
{
    // macOS features the app name in the menu bar and the document name in the title bar.
#ifdef Q_OS_DARWIN
    const auto name = m_Computer->name.toUtf8();
#else
    const auto name = (m_Computer->name + " - Vibelight").toUtf8();
#endif
    auto* window = SDL_CreateWindow(name.constData(), x, y, width, height,
                                    flags | StreamUtils::getPlatformWindowFlags());
    if (!window) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "SDL_CreateWindow() failed with platform flags: %s", SDL_GetError());
        window = SDL_CreateWindow(name.constData(), x, y, width, height, flags);
    }
    return window;
}

#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
void Session::qualifyMacUltraLowLatencyVrr()
{
    const int refresh = m_PresentationSettings.refreshRate;
    const int fps = m_StreamConfig.fps;
    if (!m_PresentationSettings.preferNativePresenter || fps <= 0 ||
            (m_PresentationSettings.rendererSelection != StreamingPreferences::RS_AUTO &&
             m_PresentationSettings.rendererSelection != StreamingPreferences::RS_METAL)) {
        return;
    }

    int x, y, width, height;
    const int displayIndex = getWindowDimensions(x, y, width, height);
    m_MacUltraLowLatencyTarget = queryMacDisplayTimingForDisplay(displayIndex);
    if (m_MacUltraLowLatencyTarget.maximumFramesPerSecond != refresh ||
            !m_MacUltraLowLatencyTarget.supportsExternalVariableRefreshRate(fps)) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Ultra Low Latency VRR: selected display does not expose an external VRR range for %d FPS",
                    fps);
        return;
    }

    // Keep this exact window for playback. A hidden window cannot enter
    // native Spaces fullscreen or establish that Metal can acquire a drawable.
    m_Window = createStreamWindow(x, y, width, height, SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE);
    if (!m_Window) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Ultra Low Latency VRR: could not create the stream window: %s", SDL_GetError());
        return;
    }
    auto timing = queryMacDisplayTiming(m_Window);
    if (!timing.matchesExternalVariableRefresh(m_MacUltraLowLatencyTarget)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Ultra Low Latency VRR: stream window timing differs from the selected display");
    }
    else if (SDL_SetWindowFullscreen(m_Window, SDL_WINDOW_FULLSCREEN_DESKTOP) != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Ultra Low Latency VRR: could not enter native fullscreen: %s", SDL_GetError());
    }
    else {
        QElapsedTimer transition;
        transition.start();
        // SDL's Cocoa fullscreen transition can finish asynchronously.
        timing = queryMacDisplayTiming(m_Window);
        while ((!timing.nativeFullscreen || !timing.hasValidTiming()) && transition.elapsed() < 3000) {
            SDL_PumpEvents();
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
            timing = queryMacDisplayTiming(m_Window);
        }
        if (!timing.nativeFullscreen || !timing.matchesExternalVariableRefresh(m_MacUltraLowLatencyTarget)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Ultra Low Latency VRR: stream window did not reach native fullscreen on the selected display (fullscreen %d, display %u, expected %u)",
                        timing.nativeFullscreen, timing.displayId, m_MacUltraLowLatencyTarget.displayId);
        }
        else if (populateDecoderProperties(m_Window, fps, true)) {
            m_PresentationSettings.ultraLowLatencyVrr = true;
            return;
        }
        else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Ultra Low Latency VRR: native Metal renderer probe failed");
        }
    }
    SDL_DestroyWindow(m_Window);
    m_Window = nullptr;
}

#endif

void Session::updateOptimalWindowDisplayMode()
{
    SDL_DisplayMode desktopMode, bestMode, mode;
    int displayIndex = SDL_GetWindowDisplayIndex(m_Window);

    // Try the current display mode first. On macOS, this will be the normal
    // scaled desktop resolution setting.
    if (SDL_GetDesktopDisplayMode(displayIndex, &desktopMode) == 0) {
        // If this doesn't fit the selected resolution, use the native
        // resolution of the panel (unscaled).
        if (desktopMode.w < m_ActiveVideoWidth || desktopMode.h < m_ActiveVideoHeight) {
            SDL_Rect safeArea;
            if (!StreamUtils::getNativeDesktopMode(displayIndex, &desktopMode, &safeArea)) {
                return;
            }
        }
    }
    else {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "SDL_GetDesktopDisplayMode() failed: %s",
                    SDL_GetError());
        return;
    }

    // On devices with slow GPUs, we will try to match the display mode
    // to the video stream to offload the scaling work to the display.
    //
    // We also try to match the video resolution if we're using KMSDRM,
    // because scaling on the display is generally higher quality than
    // scaling performed by drmModeSetPlane().
    bool matchVideo;
    if (!Utils::getEnvironmentVariableOverride("MATCH_DISPLAY_MODE_TO_VIDEO", &matchVideo)) {
        matchVideo = WMUtils::isGpuSlow() || QString(SDL_GetCurrentVideoDriver()) == "KMSDRM";
    }

    bestMode = desktopMode;
    bestMode.refresh_rate = 0;
    if (!matchVideo) {
        // Start with the native desktop resolution and try to find
        // the highest refresh rate that our stream FPS evenly divides.
        int numDisplayModes = SDL_GetNumDisplayModes(displayIndex);
        for (int i = 0; i < numDisplayModes; i++) {
            if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0) {
                if (mode.w == desktopMode.w && mode.h == desktopMode.h &&
                    mode.refresh_rate % m_StreamConfig.fps == 0) {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Found display mode with desktop resolution: %dx%dx%d",
                                mode.w, mode.h, mode.refresh_rate);
                    if (mode.refresh_rate > bestMode.refresh_rate) {
                        bestMode = mode;
                    }
                }
            }
        }
    }

    // If we didn't find a mode that matched the current resolution and
    // had a high enough refresh rate, start looking for lower resolution
    // modes that can meet the required refresh rate and minimum video
    // resolution. We will also try to pick a display mode that matches
    // aspect ratio closest to the video stream.
    if (bestMode.refresh_rate == 0) {
        float bestModeAspectRatio = 0;
        float videoAspectRatio = (float)m_ActiveVideoWidth / (float)m_ActiveVideoHeight;
        int numDisplayModes = SDL_GetNumDisplayModes(displayIndex);
        for (int i = 0; i < numDisplayModes; i++) {
            if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0) {
                float modeAspectRatio = (float)mode.w / (float)mode.h;
                if (mode.w >= m_ActiveVideoWidth && mode.h >= m_ActiveVideoHeight &&
                        mode.refresh_rate % m_StreamConfig.fps == 0) {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Found display mode with video resolution: %dx%dx%d",
                                mode.w, mode.h, mode.refresh_rate);
                    if (mode.refresh_rate >= bestMode.refresh_rate &&
                            (bestModeAspectRatio == 0 || fabs(videoAspectRatio - modeAspectRatio) <= fabs(videoAspectRatio - bestModeAspectRatio))) {
                        bestMode = mode;
                        bestModeAspectRatio = modeAspectRatio;
                    }
                }
            }
        }
    }

    if (bestMode.refresh_rate == 0) {
        // We may find no match if the user has moved a 120 FPS
        // stream onto a 60 Hz monitor (since no refresh rate can
        // divide our FPS setting). We'll stick to the default in
        // this case.
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "No matching display mode found; using desktop mode");
        bestMode = desktopMode;
    }

    if ((SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN) {
        // Only print when the window is actually in full-screen exclusive mode,
        // otherwise we're not actually using the mode we've set here
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Chosen best display mode: %dx%dx%d",
                    bestMode.w, bestMode.h, bestMode.refresh_rate);
    }

    SDL_SetWindowDisplayMode(m_Window, &bestMode);
}

void Session::toggleFullscreen()
{
    bool fullScreen = !(SDL_GetWindowFlags(m_Window) & m_FullScreenFlag);

#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN)
    // Destroy the video decoder before toggling full-screen because D3D9 can try
    // to put the window back into full-screen before we've managed to destroy
    // the renderer. This leads to excessive flickering and can cause the window
    // decorations to get messed up as SDL and D3D9 fight over the window style.
    //
    // On Apple Silicon Macs, the AVSampleBufferDisplayLayer may cause WindowServer
    // to deadlock when transitioning out of fullscreen. Destroy the decoder before
    // exiting fullscreen as a workaround. See issue #973.
    SDL_LockMutex(m_DecoderLock);
    delete m_VideoDecoder;
    m_VideoDecoder = nullptr;
    SDL_UnlockMutex(m_DecoderLock);
#endif

    // Actually enter/leave fullscreen
    SDL_SetWindowFullscreen(m_Window, fullScreen ? m_FullScreenFlag : 0);

#ifdef Q_OS_DARWIN
    // SDL on macOS has a bug that causes the window size to be reset to crazy
    // large dimensions when exiting out of true fullscreen mode. We can work
    // around the issue by manually resetting the position and size here.
    if (!fullScreen && m_FullScreenFlag == SDL_WINDOW_FULLSCREEN) {
        int x, y, width, height;
        getWindowDimensions(x, y, width, height);
        SDL_SetWindowSize(m_Window, width, height);
        SDL_SetWindowPosition(m_Window, x, y);
    }
#endif

    // Input handler might need to start/stop keyboard grab after changing modes
    m_InputHandler->updateKeyboardGrabState();

    // Input handler might need stop/stop mouse grab after changing modes
    m_InputHandler->updatePointerRegionLock();
}

void Session::notifyMouseEmulationMode(bool enabled)
{
    m_MouseEmulationRefCount += enabled ? 1 : -1;
    SDL_assert(m_MouseEmulationRefCount >= 0);

    // We re-use the status update overlay for mouse mode notification
    if (m_MouseEmulationRefCount > 0) {
        m_OverlayManager.setStatusMessage(Overlay::StatusSource::Mouse,
                                         "Gamepad mouse mode active\nLong press Start to deactivate");
    }
    else {
        m_OverlayManager.setStatusMessage(Overlay::StatusSource::Mouse, "");
    }
}

// Called in a non-main thread: ask the UI for a code and wait for the answer
bool Session::promptForTwoFactorCode(const QString& message, QString& code)
{
    QMutexLocker locker(&m_TwoFactorMutex);
    m_TwoFactorAnswered = false;
    m_TwoFactorCancelled = false;
    m_TwoFactorCode.clear();

    if (m_TwoFactorAbort) {
        return false;
    }

    emit twoFactorNeeded(message);

    // Don't wait forever if someone walked away from the prompt
    QDeadlineTimer deadline(3 * 60 * 1000);
    while (!m_TwoFactorAnswered && !m_TwoFactorAbort) {
        if (!m_TwoFactorWait.wait(&m_TwoFactorMutex, deadline)) {
            m_TwoFactorCancelled = true;
            break;
        }
    }

    code = m_TwoFactorCode.simplified();
    m_TwoFactorCode.clear();
    return !m_TwoFactorAbort && !m_TwoFactorCancelled && !code.isEmpty();
}

void Session::submitTwoFactorCode(QString code)
{
    QMutexLocker locker(&m_TwoFactorMutex);
    m_TwoFactorCode = code;
    m_TwoFactorCancelled = false;
    m_TwoFactorAnswered = true;
    m_TwoFactorWait.wakeAll();
}

void Session::cancelTwoFactor()
{
    QMutexLocker locker(&m_TwoFactorMutex);
    m_TwoFactorCode.clear();
    m_TwoFactorCancelled = true;
    m_TwoFactorAnswered = true;
    m_TwoFactorWait.wakeAll();
}

class AsyncConnectionStartThread : public QThread
{
public:
    AsyncConnectionStartThread(Session* session) :
        QThread(nullptr),
        m_Session(session)
    {
        setObjectName("Async Conn Start");
    }

    void run() override
    {
        m_Session->m_AsyncConnectionSuccess = m_Session->startConnectionAsync();
    }

    Session* m_Session;
};

// Called in a non-main thread
bool Session::startConnectionAsync()
{
    m_HostLaunchWarning.clear();
    // The UI should have ensured the old game was already quit
    // if we decide to stream a different game.
    Q_ASSERT(m_Computer->currentGameId == 0 ||
             m_Computer->currentGameId == m_App.id);

    bool enableGameOptimizations;
    if (m_Computer->isNvidiaServerSoftware) {
        // GFE will set all settings to 720p60 if it doesn't recognize
        // the chosen resolution. Avoid that by disabling SOPS when it
        // is not streaming a supported resolution.
        enableGameOptimizations = false;
        for (const NvDisplayMode &mode : std::as_const(m_Computer->displayModes)) {
            if (mode.width == m_StreamConfig.width &&
                    mode.height == m_StreamConfig.height) {
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Found host supported resolution: %dx%d",
                            mode.width, mode.height);
                enableGameOptimizations = m_Preferences->gameOptimizations;
                break;
            }
        }
    }
    else {
        // Always send SOPS to Sunshine because we may repurpose the
        // option to control whether the display mode is adjusted
        enableGameOptimizations = m_Preferences->gameOptimizations;
    }

    QString rtspSessionUrl;
    LaunchWarning::Warning launchWarning;
    QString twoFactorCode;
    QString twoFactorMessage;

    // The monitor chosen for this PC in its right-click menu (Vibebeam hosts only)
    QString monitorId;
    // The second window shows the host's Remote Monitor and must never reuse the main window's choice
    if (m_Computer->vibebeamFeatures.contains("monitors") && !isSecondaryWindow()) {
        monitorId = QSettings().value("vibelight/monitor/" + m_Computer->uuid).toString();
    }

    for (int attempt = 0;; attempt++) {
        try {
            NvHTTP http(m_Computer);
            // The second window starts the host's Remote Monitor with "launch". "resume" would just rejoin
            // the running game and show the same screen as the main window.
            http.startApp((m_Computer->currentGameId != 0 && !isSecondaryWindow()) ? "resume" : "launch",
                          m_Computer->isNvidiaServerSoftware,
                          m_App.id, &m_StreamConfig,
                          enableGameOptimizations,
                          m_Preferences->playAudioOnHost,
                          m_InputHandler->getAttachedGamepadMask(),
                          m_InputHandler->getAttachedPlayStationGamepadMask(),
                          !m_Preferences->multiController,
                          m_PresentationSettings.hostAdaptiveHint,
                          rtspSessionUrl,
                          launchWarning,
                          twoFactorCode,
                          monitorId);
            break;
        } catch (const GfeHttpResponseException& e) {
            // Vibebeam hosts answer 470 (code needed) or 471 (code refused) when two-factor is on.
            // 472 means too many wrong codes, so asking again would not help.
            if ((e.getStatusCode() == 470 || e.getStatusCode() == 471) && m_IsReconnectAttempt) {
                // Nobody may be at the keyboard during an automatic reconnect, so never wait for a
                // code here. Stop retrying and tell the user to connect again by hand.
                m_ReconnectNeedsTwoFactor = true;
                emit displayLaunchError(tr("The connection dropped and this PC now needs a two-factor code. Start the stream again and enter the code."));
                return false;
            }
            if ((e.getStatusCode() == 470 || e.getStatusCode() == 471) && attempt < 5) {
                twoFactorMessage = e.getStatusCode() == 471 ?
                            tr("That code was not accepted. Enter a new six-digit code from your authenticator app, or a backup code.") :
                            tr("This PC asks for a two-factor code. Enter the six-digit code from your authenticator app.");
                if (!promptForTwoFactorCode(twoFactorMessage, twoFactorCode)) {
                    // The user cancelled; go back quietly without an error dialog
                    return false;
                }
                continue;
            }
            emit displayLaunchError(tr("Host returned error: %1").arg(e.toQString()));
            return false;
        } catch (const QtNetworkReplyException& e) {
            emit displayLaunchError(e.toQString());
            return false;
        }
    }

    QByteArray hostnameStr = m_Computer->activeAddress.address().toUtf8();
    QByteArray siAppVersion = m_Computer->appVersion.toUtf8();

    SERVER_INFORMATION hostInfo;
    hostInfo.address = hostnameStr.data();
    hostInfo.serverInfoAppVersion = siAppVersion.data();
    hostInfo.serverCodecModeSupport = m_Computer->serverCodecModeSupport;

    // Older GFE versions didn't have this field
    QByteArray siGfeVersion;
    if (!m_Computer->gfeVersion.isEmpty()) {
        siGfeVersion = m_Computer->gfeVersion.toUtf8();
    }
    if (!siGfeVersion.isEmpty()) {
        hostInfo.serverInfoGfeVersion = siGfeVersion.data();
    }

    // Older GFE and Sunshine versions didn't have this field
    QByteArray rtspSessionUrlStr;
    if (!rtspSessionUrl.isEmpty()) {
        rtspSessionUrlStr = rtspSessionUrl.toUtf8();
        hostInfo.rtspSessionUrl = rtspSessionUrlStr.data();
    }

    if (m_Preferences->packetSize != 0) {
        // Override default packet size and remote streaming detection
        // NB: Using STREAM_CFG_AUTO will cap our packet size at 1024 for remote hosts.
        m_StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
        m_StreamConfig.packetSize = m_Preferences->packetSize;
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Using custom packet size: %d bytes",
                    m_Preferences->packetSize);
    }
    else {
        // Use 1392 byte video packets by default
        m_StreamConfig.packetSize = 1392;

        // getActiveAddressReachability() does network I/O, so we only attempt to check
        // reachability if we've already contacted the PC successfully.
        switch (m_Computer->getActiveAddressReachability()) {
        case NvComputer::RI_LAN:
            // This address is on-link, so treat it as a local address
            // even if it's not in RFC 1918 space or it's an IPv6 address.
            m_StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
            break;
        case NvComputer::RI_VPN:
            // It looks like our route to this PC is over a VPN, so cap at 1024 bytes.
            // Treat it as remote even if the target address is in RFC 1918 address space.
            m_StreamConfig.streamingRemotely = STREAM_CFG_REMOTE;
            m_StreamConfig.packetSize = 1024;
            break;
        default:
            // If we don't have reachability info, let moonlight-common-c decide.
            m_StreamConfig.streamingRemotely = STREAM_CFG_AUTO;
            break;
        }
    }

    // If the user has chosen YUV444 without adjusting the bitrate but the host doesn't
    // support YUV444 streaming, use the default non-444 bitrate for the stream instead.
    // This should provide equivalent image quality for YUV420 as the stream would have
    // had if the host supported YUV444 (though obviously with 4:2:0 subsampling).
    // If the user has adjusted the bitrate from default, we'll assume they really wanted
    // that value and not second guess them.
    if (!m_Preferences->sessionBitrateLocked() && m_Preferences->enableYUV444 &&
        (m_Preferences->videoCodecConfig != StreamingPreferences::VCC_FORCE_PYROWAVE || m_Preferences->autoAdjustBitrate) &&
        !(m_StreamConfig.supportedVideoFormats & VIDEO_FORMAT_MASK_YUV444) &&
        !m_RequestedVideo.bitrateOverridden &&
        m_StreamConfig.bitrate == StreamingPreferences::getDefaultBitrate(m_StreamConfig.width,
                                                                          m_StreamConfig.height,
                                                                          m_StreamConfig.fps,
                                                                          true)) {
        m_StreamConfig.bitrate = StreamingPreferences::getDefaultBitrate(m_StreamConfig.width,
                                                                         m_StreamConfig.height,
                                                                         m_StreamConfig.fps,
                                                                         false);
    }

    // Use the conventional default bitrate when capability checks have
    // already ruled out PyroWave before opening the connection.
    if (m_Preferences->videoCodecConfig == StreamingPreferences::VCC_FORCE_PYROWAVE &&
        !(m_StreamConfig.supportedVideoFormats & VIDEO_FORMAT_MASK_PYROWAVE) &&
        m_Preferences->autoAdjustBitrate && !m_RequestedVideo.bitrateOverridden) {
        m_StreamConfig.bitrate = StreamingPreferences::getDefaultBitrate(m_StreamConfig.width,
                                                                         m_StreamConfig.height,
                                                                         m_StreamConfig.fps,
                                                                         false);
    }

    // PyroWave partial frames: let the receive thread release a frame that
    // lost optional detail by its VRR slot instead of after a fixed silence.
    // Nothing is published unless the VRR pacer runs timestamp playout.
#ifdef HAVE_FFMPEG
    VrrReceiveDeadline::clear();
#ifdef Q_OS_WIN
    LiSetVideoFrameStartCallback(qgetenv("MOONLIGHT_VRR_COMPOSITION_GAP_REFRESH") == "1" ?
                                    VrrPacingWorker::notifyFrameStart : nullptr);
#endif
    LiSetVideoReassemblyDeadlineCallback([](uint32_t rtpTimestamp) {
        return VrrReceiveDeadline::deadlineUs(rtpTimestamp, LiGetMicroseconds());
    });
#else
    LiSetVideoReassemblyDeadlineCallback(nullptr);
#endif

    if (m_StreamConfig.supportedVideoFormats & VIDEO_FORMAT_MASK_PYROWAVE) {
        // Route selection above may have reduced the packet size since preflight.
        applyAutoPyroWaveBitrate(m_StreamConfig.streamingRemotely == STREAM_CFG_AUTO ? 1024 : m_StreamConfig.packetSize);
        m_StreamConfig.pyrowaveLinkMbps = NetworkBuffers::routedWiredLinkMbps(
            QHostAddress(m_Computer->activeAddress.address()));
        // Calibration's loss-free frame pace. Hosts without support ignore it.
        m_StreamConfig.pyrowavePaceMbps = (std::max)(0, m_Preferences->pyroWavePaceMbps);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "PyroWave pacing hints: link %d Mbps, calibrated pace %d Mbps",
                    m_StreamConfig.pyrowaveLinkMbps, m_StreamConfig.pyrowavePaceMbps);
    }
    // The Steam Controller (2026) haptic and settings relays are registered here rather than in
    // k_ConnCallbacks, which keeps its V1 layout. They are delivered straight to the driver's
    // registry (not through the SDL event queue: haptics are latency sensitive and the driver
    // has its own writer thread). The extended common-c is required (steamcontrollerprotocol.h).
    int err = LiStartConnectionWithSteamController(&hostInfo, &m_StreamConfig,
                                                   &k_ConnCallbacks,
                                                   &m_VideoCallbacks,
                                                   &m_AudioCallbacks,
                                                   NULL, 0, NULL, 0,
#if (defined(Q_OS_WIN) || defined(Q_OS_LINUX)) && SDL_VERSION_ATLEAST(2, 24, 0)
                                                   DualSenseHaptics::receiveSpeaker,
#else
                                                   nullptr,
#endif
                                                   SteamControllerHost::clSteamHaptic,
                                                   SteamControllerHost::clSteamSettings);
    if (err != 0) {
        // We already displayed an error dialog in the stage failure
        // listener.
        return false;
    }

    m_HostLaunchWarning = LaunchWarning::text(launchWarning);
    emit connectionStarted();
    return true;
}

void Session::flushWindowEvents()
{
    // Pump events to ensure all pending OS events are posted
    SDL_PumpEvents();

    // Insert a barrier to discard any additional window events.
    // We don't use SDL_FlushEvent() here because it could cause
    // important events to be lost.
    m_FlushingWindowEventsRef++;

    // This event will cause us to set m_FlushingWindowEvents back to false.
    SDL_Event flushEvent = {};
    flushEvent.type = SDL_USEREVENT;
    flushEvent.user.code = SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER;
    SDL_PushEvent(&flushEvent);
}

bool Session::getHostClipboard(QString& text, QString& error)
{
    NvHTTP http(m_Computer);
    return http.getClipboardText(text, error);
}

bool Session::setHostClipboard(const QString& text, QString& error)
{
    NvHTTP http(m_Computer);
    return http.setClipboardText(text, error);
}

void Session::queueFileUpload(const QString& path)
{
    std::shared_ptr<UploadState> state = m_Upload;
    {
        QMutexLocker locker(&state->lock);
        state->queue.append(path);
        if (state->running) {
            return; // the worker will pick it up
        }
        state->running = true;
        state->uploadCancel.store(false);
    }

    // Copy what the host connection needs so the worker never touches the Session
    const NvAddress address = m_Computer->activeAddress;
    const uint16_t httpsPort = m_Computer->activeHttpsPort;
    const QSslCertificate serverCert = m_Computer->serverCert;
    const bool useTrueUid = !m_Computer->isNvidiaServerSoftware;
    const qint64 hostMaxBytes = m_Computer->vibebeamMaxUploadBytes;

    QThread* thread = QThread::create([state, address, httpsPort, serverCert, useTrueUid, hostMaxBytes]() {
        for (;;) {
            QString path;
            {
                QMutexLocker locker(&state->lock);
                if (state->queue.isEmpty()) {
                    state->running = false;
                    state->activeUploadName.clear();
                    state->uploadPercent.store(-1);
                    return;
                }
                path = state->queue.takeFirst();
                state->activeUploadName = QFileInfo(path).fileName();
                state->uploadPercent.store(0);
            }

            auto post = [&state](const QString& text, unsigned int ms) {
                QMutexLocker locker(&state->lock);
                state->message = text.toStdString();
                state->messageMs = ms;
                state->messageReady = true;
            };

            const QString name = QFileInfo(path).fileName();
            post("Sending " + name + "...", 60000);

            QString savedName, error;
            NvHTTP http(address, httpsPort, serverCert, useTrueUid);
            if (http.uploadFile(path, savedName, error,
                                &state->uploadCancel, &state->uploadPercent, hostMaxBytes)) {
                post("Sent " + savedName + " to the host", 4000);
            }
            else {
                post(name + ": " + error, 7000);
            }
        }
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void Session::startDownloadNewestHostFile()
{
    startDownloadHostFile(QString());
}

void Session::startDownloadHostFile(const QString& name)
{
    auto state = m_Upload;
    {
        QMutexLocker locker(&state->lock);
        if (state->downloadBusy) {
            state->message = "A host file download is already in progress";
            state->messageMs = 3000;
            state->messageReady = true;
            return;
        }
        state->downloadCancel.store(false);
        state->downloadPercent.store(0);
        state->downloadBusy = true;
        state->activeDownloadName = name.isEmpty() ? "newest host file" : name;
        state->message = ("Downloading " + state->activeDownloadName + "...").toStdString();
        state->messageMs = 60000;
        state->messageReady = true;
    }

    const NvAddress address = m_Computer->activeAddress;
    const uint16_t port = m_Computer->activeHttpsPort;
    const QSslCertificate certificate = m_Computer->serverCert;
    const bool trueUid = !m_Computer->isNvidiaServerSoftware;
    QThread* thread = QThread::create([state, address, port, certificate, trueUid, name]() {
        NvHTTP http(address, port, certificate, trueUid);
        QString destination, error;
        const bool ok = http.downloadHostFile(name, destination, error,
                                               &state->downloadCancel, &state->downloadPercent);
        QMutexLocker locker(&state->lock);
        state->downloadBusy = false;
        state->activeDownloadName.clear();
        state->downloadPercent.store(-1);
        state->message = ok ? ("Downloaded to " + destination).toStdString()
                            : ("Host download: " + error).toStdString();
        state->messageMs = ok ? 7000 : 8000;
        state->messageReady = true;
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void Session::requestHostFileList()
{
    auto state = m_Upload;
    {
        QMutexLocker locker(&state->lock);
        if (state->fileListBusy) return;
        state->fileListBusy = true;
        state->fileListReady = false;
        state->availableFiles.clear();
        state->fileListError.clear();
    }
    const NvAddress address = m_Computer->activeAddress;
    const uint16_t port = m_Computer->activeHttpsPort;
    const QSslCertificate certificate = m_Computer->serverCert;
    const bool trueUid = !m_Computer->isNvidiaServerSoftware;
    QThread* thread = QThread::create([state, address, port, certificate, trueUid]() {
        NvHTTP http(address, port, certificate, trueUid);
        QStringList files;
        QString error;
        http.getHostFileList(files, error);
        QMutexLocker locker(&state->lock);
        state->availableFiles = files;
        state->fileListError = error;
        state->fileListReady = true;
        state->fileListBusy = false;
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

bool Session::takeHostFileList(QStringList& files, QString& error)
{
    QMutexLocker locker(&m_Upload->lock);
    if (!m_Upload->fileListReady) return false;
    files = m_Upload->availableFiles;
    error = m_Upload->fileListError;
    m_Upload->fileListReady = false;
    return true;
}

void Session::cancelFileTransfers()
{
    auto state = m_Upload;
    state->uploadCancel.store(true);
    state->downloadCancel.store(true);
    QMutexLocker locker(&state->lock);
    state->queue.clear();
    state->message = "Canceling active file transfers...";
    state->messageMs = 4000;
    state->messageReady = true;
}

QString Session::transferProgressText()
{
    QMutexLocker locker(&m_Upload->lock);
    QStringList parts;
    if (m_Upload->running) {
        const int pct = m_Upload->uploadPercent.load();
        parts << ("Upload " + m_Upload->activeUploadName +
                  (pct < 0 ? QString() : " " + QString::number(pct) + "%"));
    }
    if (m_Upload->downloadBusy) {
        const int pct = m_Upload->downloadPercent.load();
        parts << ("Download " + m_Upload->activeDownloadName +
                  (pct < 0 ? QString() : " " + QString::number(pct) + "%"));
    }
    return parts.join(" | ");
}

void Session::startHostClipboardPush(const QString& text)
{
    std::shared_ptr<UploadState> state = m_Upload;

    // Refuse text the host has said it can't take, instead of sending it and failing there
    const qint64 hostMaxBytes = m_Computer->vibebeamMaxClipboardBytes;
    const qint64 textBytes = text.toUtf8().size();
    if (hostMaxBytes > 0 && textBytes > hostMaxBytes) {
        QMutexLocker locker(&state->lock);
        const qint64 limitKb = qMax<qint64>(1, hostMaxBytes / 1024);
        state->message = "Clipboard text is too large for this host (limit " + std::to_string(limitKb) + " KB)";
        state->messageMs = 4000;
        state->messageReady = true;
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[clipboard] Send skipped: %lld bytes is over the host's %lld byte limit",
                    (long long)textBytes, (long long)hostMaxBytes);
        return;
    }

    {
        QMutexLocker locker(&state->lock);
        if (state->clipboardBusy) {
            state->message = "Clipboard is still busy, try again in a moment";
            state->messageMs = 3000;
            state->messageReady = true;
            return;
        }
        state->clipboardBusy = true;
        state->message = "Sending clipboard...";
        state->messageMs = 60000;
        state->messageReady = true;
    }

    const NvAddress address = m_Computer->activeAddress;
    const uint16_t httpsPort = m_Computer->activeHttpsPort;
    const QSslCertificate serverCert = m_Computer->serverCert;
    const bool useTrueUid = !m_Computer->isNvidiaServerSoftware;

    QThread* thread = QThread::create([state, text, address, httpsPort, serverCert, useTrueUid]() {
        QString error;
        NvHTTP http(address, httpsPort, serverCert, useTrueUid);
        const bool ok = http.setClipboardText(text, error);

        QMutexLocker locker(&state->lock);
        state->clipboardBusy = false;
        state->message = ok ? ("Sent clipboard to host (" + std::to_string(text.size()) + " characters)")
                            : ("Host clipboard: " + error.toStdString());
        state->messageMs = ok ? 2500 : 6000;
        state->messageReady = true;
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void Session::startHostClipboardPull()
{
    std::shared_ptr<UploadState> state = m_Upload;
    {
        QMutexLocker locker(&state->lock);
        if (state->clipboardBusy) {
            state->message = "Clipboard is still busy, try again in a moment";
            state->messageMs = 3000;
            state->messageReady = true;
            return;
        }
        state->clipboardBusy = true;
        state->message = "Getting host clipboard...";
        state->messageMs = 60000;
        state->messageReady = true;
    }

    const NvAddress address = m_Computer->activeAddress;
    const uint16_t httpsPort = m_Computer->activeHttpsPort;
    const QSslCertificate serverCert = m_Computer->serverCert;
    const bool useTrueUid = !m_Computer->isNvidiaServerSoftware;

    QThread* thread = QThread::create([state, address, httpsPort, serverCert, useTrueUid]() {
        QString text, error;
        NvHTTP http(address, httpsPort, serverCert, useTrueUid);
        const bool ok = http.getClipboardText(text, error);

        QMutexLocker locker(&state->lock);
        state->clipboardBusy = false;
        if (!ok) {
            state->message = "Host clipboard: " + error.toStdString();
            state->messageMs = 6000;
        }
        else if (text.isEmpty()) {
            state->message = "The host's clipboard is empty";
            state->messageMs = 2500;
        }
        else {
            state->pulledText = text;
            state->pulledReady = true;
            state->message = "Copied host clipboard (" + std::to_string(text.size()) + " characters)";
            state->messageMs = 2500;
        }
        state->messageReady = true;
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void Session::startAutoClipboardOp(bool pull, const QString& text)
{
    std::shared_ptr<UploadState> state = m_Upload;
    {
        QMutexLocker locker(&state->lock);
        if (state->clipboardBusy) {
            return;
        }
        state->clipboardBusy = true;
    }

    const NvAddress address = m_Computer->activeAddress;
    const uint16_t httpsPort = m_Computer->activeHttpsPort;
    const QSslCertificate serverCert = m_Computer->serverCert;
    const bool useTrueUid = !m_Computer->isNvidiaServerSoftware;

    QThread* thread = QThread::create([state, pull, text, address, httpsPort, serverCert, useTrueUid]() {
        QString result, error;
        NvHTTP http(address, httpsPort, serverCert, useTrueUid);
        bool ok;
        if (pull) {
            ok = http.getClipboardText(result, error);
        }
        else {
            result = text;
            ok = http.setClipboardText(text, error);
        }

        QMutexLocker locker(&state->lock);
        state->clipboardBusy = false;
        state->autoDone = true;
        state->autoFailed = !ok;
        state->autoWasPull = pull;
        state->autoText = ok ? result : QString();
        state->autoError = error;
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

// The main and secondary stream run as separate processes. Keep only a lightweight
// process ID per host so a second shortcut invocation does not create a duplicate.
// On Windows, activate the existing stream window when possible.
#ifdef Q_OS_WIN32
namespace {
quint64 secondaryProcessBirthTime(qint64 pid)
{
    if (pid <= 0 || pid > 0xFFFFFFFFLL) return 0;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process) return 0;
    FILETIME created {}, exited {}, kernel {}, user {};
    const bool ok = GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    if (!ok) return 0;
    ULARGE_INTEGER result {};
    result.LowPart = created.dwLowDateTime;
    result.HighPart = created.dwHighDateTime;
    return result.QuadPart;
}

bool secondaryProcessIsRunning(qint64 pid, quint64 expectedBirth)
{
    if (pid <= 0 || pid > 0xFFFFFFFFLL || expectedBirth == 0) {
        return false;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                                 FALSE, static_cast<DWORD>(pid));
    if (!process) {
        return false;
    }
    FILETIME created {}, exited {}, kernel {}, user {};
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    const bool timed = running && GetProcessTimes(process, &created, &exited, &kernel, &user);
    ULARGE_INTEGER born {};
    born.LowPart = created.dwLowDateTime;
    born.HighPart = created.dwHighDateTime;
    wchar_t filename[32768] = {};
    DWORD length = static_cast<DWORD>(sizeof(filename) / sizeof(filename[0]));
    const bool identified = timed && born.QuadPart == expectedBirth &&
                            QueryFullProcessImageNameW(process, 0, filename, &length);
    CloseHandle(process);
    return identified &&
           QFileInfo(QString::fromWCharArray(filename, static_cast<int>(length))).canonicalFilePath()
               .compare(QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath(),
                        Qt::CaseInsensitive) == 0;
}

struct SecondaryWindowLookup {
    DWORD pid;
    HWND window = nullptr;
};

BOOL CALLBACK findSecondaryWindow(HWND hwnd, LPARAM context)
{
    auto* lookup = reinterpret_cast<SecondaryWindowLookup*>(context);
    DWORD windowPid = 0;
    GetWindowThreadProcessId(hwnd, &windowPid);
    if (windowPid != lookup->pid || !IsWindowVisible(hwnd)) {
        return TRUE;
    }
    wchar_t title[256] = {};
    GetWindowTextW(hwnd, title, static_cast<int>(sizeof(title) / sizeof(title[0])));
    if (QString::fromWCharArray(title).contains("Vibelight", Qt::CaseInsensitive)) {
        lookup->window = hwnd;
        return FALSE;
    }
    return TRUE;
}

void focusSecondaryWindow(qint64 pid)
{
    SecondaryWindowLookup lookup {static_cast<DWORD>(pid), nullptr};
    EnumWindows(findSecondaryWindow, reinterpret_cast<LPARAM>(&lookup));
    if (!lookup.window) {
        return; // The child process may still be creating its stream window.
    }
    if (IsIconic(lookup.window)) {
        ShowWindow(lookup.window, SW_RESTORE);
    }
    SetForegroundWindow(lookup.window);
}
} // namespace
#endif

// Launch a separate client for the Remote Monitor, but prevent multiple
// instances for the same host when the shortcut is clicked repeatedly.
bool Session::openSecondMonitorWindow(QString& error)
{
    if (isSecondaryWindow()) {
        error = tr("This is already the second window.");
        return false;
    }
    if (m_Computer->vibebeamFeatures.isEmpty()) {
        error = tr("A second monitor window needs a Vibebeam host.");
        return false;
    }

    // The host's built-in app that streams an extra display; renamed hosts can change it here
    const QString appName = QSettings().value("vibelight/secondMonitorApp", "Remote Monitor").toString();

    const QString hostUuid = m_Computer->uuid;
    QSettings settings;
    const QString key = "vibelight/secondaryWindowPid/" + hostUuid;
    const QString birthKey = "vibelight/secondaryWindowBirth/" + hostUuid;
    const QString lockDirectory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!QDir().mkpath(lockDirectory)) {
        error = tr("Couldn't access the Vibelight runtime folder.");
        return false;
    }
    const QString lockId = QString::fromLatin1(
        QCryptographicHash::hash(hostUuid.toUtf8(), QCryptographicHash::Sha256).toHex());
    QLockFile launchLock(QDir(lockDirectory).filePath("secondary-" + lockId + ".lock"));
    launchLock.setStaleLockTime(30000);
    if (!launchLock.tryLock(0)) {
        error = tr("Another Remote Monitor window launch is already in progress.");
        return false;
    }

    settings.sync();
#ifdef Q_OS_WIN32
    const qint64 previousPid = settings.value(key).toLongLong();
    const quint64 previousBirth = settings.value(birthKey).toULongLong();
    if (secondaryProcessIsRunning(previousPid, previousBirth)) {
        focusSecondaryWindow(previousPid);
        error = tr("Focused the existing Remote Monitor window.");
        return true;
    }
#endif
    // A dead or reused PID is no longer evidence of an open Remote Monitor.
    settings.remove(key);
    settings.remove(birthKey);

    QStringList args;
    args << "stream" << hostUuid << appName
         << "--display-mode" << "windowed"
         << "--no-quit-after";

    QProcess process;
    process.setProgram(QCoreApplication::applicationFilePath());
    process.setArguments(args);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("VIBELIGHT_SECONDARY", "1");
    process.setProcessEnvironment(env);
    qint64 launchedPid = 0;
    if (!process.startDetached(&launchedPid)) {
        error = tr("Couldn't start the second window (%1)").arg(process.errorString());
        return false;
    }
    if (launchedPid > 0) {
        settings.setValue(key, launchedPid);
#ifdef Q_OS_WIN32
        settings.setValue(birthKey, secondaryProcessBirthTime(launchedPid));
#endif
        settings.sync();
    }
    return true;
}

void Session::tickAutoBitrate()
{
    if (!m_AutoBrStarted) {
        m_AutoBrStarted = true;
        m_AutoBr.reset(new vibelight::SessionBitrateController(
            m_StreamConfig.bitrate, m_Preferences->sessionBitratePolicy(),
            isSecondaryWindow(), m_Computer->isNvidiaServerSoftware,
            (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_PYROWAVE) != 0));
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Bitrate owner: %s; settings: %s",
                    m_AutoBr->owner(), m_AutoBr->settingsSource());
        if (m_AutoBr->active()) {
            m_AutoBrResult = std::make_shared<std::atomic<int>>(0);
            m_AutoBrNextTick = SDL_GetTicks() + 10000;   // let the stream settle first
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Automatic bitrate is on (ceiling %d kbps)", m_StreamConfig.bitrate);
        }
    }
    if (!m_AutoBr->active()) {
        return;
    }

    // This runs on the SDL event-loop thread. Display bitrate messages without
    // routing them through the shared file/clipboard status queue.
    const auto showBitrateNotice = [this](const char* message, unsigned int ms) {
        if (m_ShortcutMenu == nullptr) {
            return;
        }
        const int position = QSettings().value("vibelight/autoBitrateNotificationPosition", 0).toInt();
        m_ShortcutMenu->showTransient(
            message, ms,
            position == 1 ? ShortcutMenu::TransientPlacement::BottomRight
                          : ShortcutMenu::TransientPlacement::TopCenter);
    };

    const unsigned int now = SDL_GetTicks();
    if (now - m_AutoBrNextTick >= 0x80000000u) {
        return;
    }
    m_AutoBrNextTick = now + 5000;

    // Reconcile only completed requests. Do not clear the busy marker (-2):
    // the worker may still be updating this atomic on another thread.
    int result = m_AutoBrResult->load();
    if (result == -2) {
        return;
    }
    if (result != 0) {
        int expected = result;
        if (!m_AutoBrResult->compare_exchange_strong(expected, 0)) {
            return;
        }

        const int previousKbps = m_AutoBr->confirmedKbps();
        const auto completion = m_AutoBr->complete(result);
        if (completion == vibelight::BitrateCompletion::Paused) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Automatic bitrate paused: the host did not accept the change");
            showBitrateNotice("Automatic bitrate paused: this host didn't accept the change", 7000);
            return;
        }
        else if (completion == vibelight::BitrateCompletion::Applied) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Automatic bitrate: host confirmed %d kbps", result);
            if (result != previousKbps) {
                char buf[160];
                SDL_snprintf(buf, sizeof(buf), "Bitrate %s to %.1f Mbps (host confirmed)",
                             result < previousKbps ? "lowered" : "raised",
                             result / 1000.0);
                showBitrateNotice(buf, 4000);
            }
        }
    }

    CONNECTION_SNAPSHOT snap = {};
    if (!getConnectionSnapshot(snap)) {
        return;
    }
    const unsigned int frames = snap.totalFrames - m_AutoBrLastFrames;
    const unsigned int dropped = snap.networkDroppedFrames - m_AutoBrLastDropped;
    const unsigned int decoded = snap.decodedFrames - m_AutoBrLastDecoded;
    const unsigned long long decodeUs = snap.totalDecodeTimeUs - m_AutoBrLastDecodeUs;
    const unsigned int pacerDropped = snap.pacerDroppedFrames - m_AutoBrLastPacerDropped;
    m_AutoBrLastFrames = snap.totalFrames;
    m_AutoBrLastDropped = snap.networkDroppedFrames;
    m_AutoBrLastDecoded = snap.decodedFrames;
    m_AutoBrLastDecodeUs = snap.totalDecodeTimeUs;
    m_AutoBrLastPacerDropped = snap.pacerDroppedFrames;

    // A paused, minimized or idle stream says nothing about the connection
    if (frames < 60) {
        return;
    }

    vibelight::ConnectionSample sample;
    sample.dropPercent = 100.0 * dropped / frames;
    sample.fps = m_StreamConfig.fps;
    if (decoded > 0) {
        sample.avgDecodeMs = decodeUs / 1000.0 / decoded;
        sample.pacerDropPercent = 100.0 * pacerDropped / decoded;
    }
    const double frameMs = 1000.0 / (sample.fps > 1.0 ? sample.fps : 60.0);
    const bool decoderBound = sample.avgDecodeMs > frameMs * 0.8 ||
                              (sample.pacerDropPercent >= 2.0 && sample.dropPercent < 1.0);

    const int kbps = m_AutoBr->request(vibelight::BitrateProposalSource::ClientAutomatic,
                                       now, sample.dropPercent, decoderBound);
    if (kbps <= 0) {
        return;
    }

    // The session controller reserves one request. Only this event-loop thread
    // starts workers, and it consumes the prior result before requesting again.
    m_AutoBrResult->store(-2);
    // Do not update the confirmed bitrate or show a success message until
    // setRuntimeBitrate() returns the host's applied value.
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Automatic bitrate: requesting %d kbps (%.1f%% dropped)", kbps, sample.dropPercent);

    const NvAddress address = m_Computer->activeAddress;
    const uint16_t httpsPort = m_Computer->activeHttpsPort;
    const QSslCertificate serverCert = m_Computer->serverCert;
    const bool useTrueUid = !m_Computer->isNvidiaServerSoftware;
    std::shared_ptr<std::atomic<int>> resultSlot = m_AutoBrResult;

    QThread* thread = QThread::create([address, httpsPort, serverCert, useTrueUid, kbps, resultSlot]() {
        NvHTTP http(address, httpsPort, serverCert, useTrueUid);
        int applied = 0;
        QString error;
        if (http.setRuntimeBitrate(kbps, applied, error)) {
            resultSlot->store(applied > 0 ? applied : kbps);
        }
        else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Automatic bitrate change failed: %s", error.toUtf8().constData());
            resultSlot->store(-1);
        }
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void Session::tickClipboardSync()
{
    if (!m_ClipAutoStarted) {
        m_ClipAutoStarted = true;
        m_ClipAutoEnabled = !isSecondaryWindow() &&
                            QSettings().value("vibelight/clipboardAutoSync", false).toBool() &&
                            m_Computer->vibebeamFeatures.contains("clipboard") &&
                            !m_Computer->isNvidiaServerSoftware;
        if (m_ClipAutoEnabled) {
            // Whatever is on the clipboard now was copied before the stream; don't send it
            std::string baseline;
            takeLocalClipboardChange(m_ClipSeenGeneration, baseline);
            m_ClipLastLocal = QString::fromStdString(baseline);
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Automatic clipboard sync is on");
        }
    }
    if (!m_ClipAutoEnabled) {
        return;
    }

    // The stream loop can spin very fast; look at the clipboards twice a second at most
    const unsigned int checkNow = SDL_GetTicks();
    if (checkNow - m_ClipNextCheck >= 0x80000000u) {
        return;
    }
    m_ClipNextCheck = checkNow + 500;

    // Finished request?
    bool done = false, failed = false, wasPull = false;
    QString text, error;
    {
        QMutexLocker locker(&m_Upload->lock);
        if (m_Upload->autoDone) {
            done = true;
            failed = m_Upload->autoFailed;
            wasPull = m_Upload->autoWasPull;
            text = m_Upload->autoText;
            error = m_Upload->autoError;
            m_Upload->autoDone = false;
        }
    }
    if (done) {
        if (failed) {
            if (++m_ClipFailures >= 3) {
                m_ClipAutoEnabled = false;
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Automatic clipboard sync paused: %s",
                            error.toUtf8().constData());
                QMutexLocker locker(&m_Upload->lock);
                m_Upload->message = "Clipboard sync paused: " + error.toStdString();
                m_Upload->messageMs = 7000;
                m_Upload->messageReady = true;
                return;
            }
        }
        else {
            m_ClipFailures = 0;
            if (!wasPull) {
                m_ClipLastHost = text; // the host now holds exactly what we sent
            }
            else if (!m_ClipHostBaselined) {
                m_ClipHostBaselined = true; // what the host had before the stream; don't copy it over
                m_ClipLastHost = text;
            }
            else if (text.isEmpty() || text == m_ClipLastHost) {
                m_ClipPullBackoff.noteUnchanged(); // nothing new on the host: ask less often
            }
            else {
                m_ClipPullBackoff.noteActivity();
                m_ClipLastHost = text;
                if (text != m_ClipLastLocal) {
                    m_ClipLastLocal = text;
                    SDL_SetClipboardText(text.toUtf8().constData());
                    QMutexLocker locker(&m_Upload->lock);
                    m_Upload->message = "Copied from the host's clipboard";
                    m_Upload->messageMs = 1500;
                    m_Upload->messageReady = true;
                }
            }
        }
    }

    {
        QMutexLocker locker(&m_Upload->lock);
        if (m_Upload->clipboardBusy) {
            return;
        }
    }

    // New local copy? Send it (text only, a size limit, never just blank space)
    const size_t kMaxSyncBytes = 1024 * 1024;
    std::string raw;
    if (takeLocalClipboardChange(m_ClipSeenGeneration, raw)) {
        const QString local = QString::fromStdString(raw);
        if (local != m_ClipLastLocal) {
            m_ClipLastLocal = local;
            if (!local.trimmed().isEmpty() && raw.size() <= kMaxSyncBytes) {
                m_ClipPullBackoff.noteActivity();
                startAutoClipboardOp(false, local);
                return;
            }
        }
    }

    // Otherwise look at the host's clipboard: every 2 seconds after activity, backing off to
    // every 8 seconds while nothing changes
    const unsigned int now = SDL_GetTicks();
    if (now - m_ClipNextPull < 0x80000000u) {
        m_ClipNextPull = now + m_ClipPullBackoff.intervalMs();
        startAutoClipboardOp(true, QString());
    }
}

bool Session::takeLocalClipboardChange(quint64& seenGeneration, std::string& text)
{
    const unsigned int now = SDL_GetTicks();
    if (m_LocalClipGate.shouldRead(now)) {
        m_LocalClipGate.markRead(now);
        std::string current;
        if (SDL_HasClipboardText()) {
            char* raw = SDL_GetClipboardText();
            if (raw != nullptr) {
                current = raw;
                SDL_free(raw);
            }
        }
        if (current != m_LocalClipText || m_LocalClipGeneration == 0) {
            m_LocalClipText = std::move(current);
            m_LocalClipGeneration++;
        }
    }
    if (seenGeneration == m_LocalClipGeneration) {
        return false;
    }
    seenGeneration = m_LocalClipGeneration;
    text = m_LocalClipText;
    return true;
}

bool Session::takePulledClipboard(QString& text)
{
    QMutexLocker locker(&m_Upload->lock);
    if (!m_Upload->pulledReady) {
        return false;
    }
    text = m_Upload->pulledText;
    m_Upload->pulledText.clear();
    m_Upload->pulledReady = false;
    return true;
}

bool Session::takeUploadMessage(std::string& message, unsigned int& durationMs)
{
    QMutexLocker locker(&m_Upload->lock);
    if (!m_Upload->messageReady) {
        return false;
    }
    message = m_Upload->message;
    durationMs = m_Upload->messageMs;
    m_Upload->messageReady = false;
    return true;
}

bool Session::typeAsKeyPresses() const
{
    QSettings settings;
    // Terminals on Linux hosts ignore Unicode typing, so default those hosts to key presses until
    // the user picks a mode (per PC, or the older global setting).
    const bool linuxHost = m_Computer->vibebeamHostOS == "linux";
    const bool global = settings.value("vibelight/typeAsKeyPresses", linuxHost).toBool();
    return settings.value("vibelight/typingMode/" + m_Computer->uuid, global).toBool();
}

void Session::setTypeAsKeyPresses(bool asKeys)
{
    QSettings().setValue("vibelight/typingMode/" + m_Computer->uuid, asKeys);
}

std::string Session::getStreamSummary() const
{
    QStringList parts;
    parts << m_Computer->name;

    if (m_ActiveVideoWidth > 0 && m_ActiveVideoHeight > 0) {
        parts << QString("%1x%2@%3").arg(m_ActiveVideoWidth).arg(m_ActiveVideoHeight).arg(m_ActiveVideoFrameRate);
    }

    QString codec;
    if (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_AV1) {
        codec = "AV1";
    }
    else if (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_H265) {
        codec = "HEVC";
    }
    else if (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_H264) {
        codec = "H.264";
    }
    if (!codec.isEmpty()) {
        if (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_10BIT) {
            codec += " 10-bit";
        }
        if (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_YUV444) {
            codec += " 4:4:4";
        }
        parts << codec;
    }

    return parts.join("  |  ").toStdString();
}

bool Session::hasHostBitrateLock() const
{
    return QSettings().value("vibelight/hostBitrateLock/" + m_Computer->uuid.toUtf8().toHex(), false).toBool();
}

bool Session::saveNetworkBitrateLock(int kbps)
{
    if (isSecondaryWindow() || m_Computer->uuid.isEmpty()) return false;
    QSettings settings;
    const auto key = "vibelight/hostBitrateLock/" + m_Computer->uuid.toUtf8().toHex();
    if (kbps == 0) {
        settings.remove(key);
    } else {
        const auto stored = vibelight::readHostProfile(settings, m_Computer->uuid);
        if (stored.exists && !stored.valid) return false; // Preserve malformed saved data.
        auto profile = stored.valid ? stored.profile : vibelight::HostProfile{
            m_Preferences->width, m_Preferences->height, m_Preferences->fps,
            m_Preferences->bitrateKbps, m_Preferences->sessionAdaptiveBitrate()};
        profile.bitrateKbps = kbps;
        if (!vibelight::writeHostProfile(settings, m_Computer->uuid, profile, true)) return false;
        settings.setValue(key, true);
    }
    settings.sync();
    return settings.status() == QSettings::NoError;
}

QJsonObject Session::streamCheckContext() const
{
    const char* codec = (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_AV1) ? "AV1" :
                        (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_H265) ? "HEVC" :
                        (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_H264) ? "H.264" : "unknown";
    return {{"codec", codec}, {"width", m_ActiveVideoWidth}, {"height", m_ActiveVideoHeight},
            {"fps", m_ActiveVideoFrameRate}, {"client_configured_bitrate_kbps", m_StreamConfig.bitrate},
            {"adaptive_bitrate_requested", m_Preferences->sessionAdaptiveBitrate()},
            {"bitrate_settings_source", m_Preferences->sessionBitratePolicy().settingsSource()},
            {"bitrate_owner", m_AutoBr ? m_AutoBr->owner() : "not_started"},
            {"secondary_window", isSecondaryWindow()},
            {"ten_bit", bool(m_ActiveVideoFormat & VIDEO_FORMAT_MASK_10BIT)}};
}

std::shared_ptr<vibelight::CheckExportState> Session::exportStreamingCheck(QJsonObject report, bool automatic)
{
    auto state = std::make_shared<vibelight::CheckExportState>();
    const NvAddress address = m_Computer->activeAddress;
    const uint16_t port = m_Computer->activeHttpsPort;
    const QSslCertificate certificate = m_Computer->serverCert;
    const bool trueUid = !m_Computer->isNvidiaServerSoftware;
    if (!report.contains("client_version")) {
        report["client_version"] = QCoreApplication::applicationVersion();
#ifdef BUILD_COMMIT
        report["client_commit"] = BUILD_COMMIT; // betas share one version number
#endif
    }
    QThread* thread = QThread::create([state, address, port, certificate, trueUid, report, automatic]() mutable {
        QString path;
        try {
            // A saved automatic sample belongs to its original host, even if
            // the user later exports it while streaming from a different one.
            if (!report.contains("host")) {
                NvHTTP http(address, port, certificate, trueUid);
                const auto host = http.streamingCheck();
                report["host"] = automatic ? host : vibelight::sanitizeCheckHost(host);
            }
        } catch (...) {
            report["host"] = QJsonObject{{"status", "unavailable"}};
        }
        if (automatic) {
            const auto bytes = QJsonDocument(vibelight::safeAutomaticReport(report)).toJson(QJsonDocument::Compact);
            QMutexLocker locker(&state->lock);
            state->automaticResult = bytes;
            state->done = true;
            return;
        }
        try {
            const auto json = QJsonDocument(report).toJson(QJsonDocument::Indented);
            const auto instructions = vibelight::checkPrompt() + "\nPrivacy: typed metrics only; raw logs, PC names, addresses, UUIDs and credentials are excluded.\nCapture CPU submission time is not end-to-end latency. Recent receive Mbps is a short rolling average. Network-dropped frames are not a packet-loss measurement. Audio, cursor, restoration and physical latency require confirmation.\n";
            const auto zip = vibelight::diagnosticZip(json.toStdString(), instructions.toStdString());
            const auto root = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
            const auto directory = root + "/Vibelight/Diagnostics";
            if (!root.isEmpty() && !zip.empty() && QDir().mkpath(directory)) {
                const QString prefix = report.value("kind") == "three_phase_check" ? "Three-phase-" : "Streaming-check-";
                const auto name = prefix + QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss") + "-" + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8) + ".zip";
                QSaveFile file(directory + "/" + name);
                if (file.open(QIODevice::WriteOnly)) {
                    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
                    if (file.write(zip.data(), static_cast<qint64>(zip.size())) == static_cast<qint64>(zip.size()) && file.commit()) path = file.fileName();
                }
            }
        } catch (...) {} // Export failure never changes stream/session handling.
        QMutexLocker locker(&state->lock);
        state->path = path;
        state->done = true;
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
    return state;
}

void Session::setAutomaticCheckEnabled(bool enabled)
{
    if (isSecondaryWindow()) return;
    QSettings().setValue("vibelight/automaticCheck", enabled);
    m_AutomaticCheck.enable(enabled, false);
    if (!enabled) m_AutomaticPending.reset();
}

void Session::deleteAutomaticResult()
{
    m_AutomaticPending.reset();
    QSettings().remove("vibelight/lastAutomaticCheck");
}

QJsonObject Session::latestAutomaticResult() const
{
    const auto bytes = QSettings().value("vibelight/lastAutomaticCheck").toByteArray();
    if (bytes.size() > 16384) return {};
    return vibelight::safeAutomaticReport(QJsonDocument::fromJson(bytes).object());
}

void Session::tickAutomaticCheck(bool stopping)
{
    if (!m_AutomaticCheck.enabled()) return;
    // Only this session can publish its worker's result. A late completion
    // after cancellation, deletion or teardown has no route to settings.
    if (m_AutomaticPending) {
        auto state = m_AutomaticPending;
        QByteArray bytes;
        {
            QMutexLocker locker(&state->lock);
            if (state->done) bytes = state->automaticResult;
        }
        if (stopping || !bytes.isEmpty()) m_AutomaticPending.reset();
        if (!bytes.isEmpty()) {
            QSettings().setValue("vibelight/lastAutomaticCheck", bytes);
            if (!stopping && m_ShortcutMenu) m_ShortcutMenu->refreshAutomaticPage();
        }
        return;
    }
    if (m_AutomaticCheck.finished()) return;
    if (stopping) {
        auto report = m_AutomaticCheck.interrupt();
        if (!report.isEmpty()) {
            report["client_version"] = QCoreApplication::applicationVersion();
            QSettings().setValue("vibelight/lastAutomaticCheck",
                QJsonDocument(vibelight::safeAutomaticReport(report)).toJson(QJsonDocument::Compact));
        }
        return;
    }

    const auto now = SDL_GetTicks();
    if (now - m_LastAutomaticPoll < 1000) return;
    m_LastAutomaticPoll = now;
    CONNECTION_SNAPSHOT s = {};
    const bool manual = m_ShortcutMenu && m_ShortcutMenu->manualCheckBusy();
    const bool available = !manual && getConnectionSnapshot(s);
    auto report = m_AutomaticCheck.observe(now, available ? streamCheckContext() : QJsonObject{},
        {s.totalFrames, s.networkDroppedFrames, s.decodedFrames, s.pacerDroppedFrames, s.totalDecodeTimeUs}, manual);
    if (report.isEmpty()) return;
    auto measured = report.value("measured").toObject();
    if (s.rttMs) {
        measured["latest_rtt_ms"] = double(s.rttMs);
        measured["latest_rtt_variance_ms"] = double(s.rttVarianceMs);
    }
    if (s.videoMbps > 0 && std::isfinite(s.videoMbps)) measured["recent_received_video_mbps"] = s.videoMbps;
    report["measured"] = measured;
    m_AutomaticPending = exportStreamingCheck(report, true);
}

bool Session::getConnectionSnapshot(CONNECTION_SNAPSHOT& snapshot)
{
    bool ok = false;

    SDL_LockMutex(m_DecoderLock);
    if (m_VideoDecoder != nullptr) {
        ok = m_VideoDecoder->getConnectionSnapshot(&snapshot);
    }
    SDL_UnlockMutex(m_DecoderLock);

    return ok;
}

void Session::toggleShortcutMenu()
{
    if (m_ShortcutMenu != nullptr) {
        m_ShortcutMenu->toggleFromHotkey();
    }
}

void Session::setShouldExit(bool quitHostApp)
{
    // If the caller has explicitly asked us to quit the host app,
    // override whatever the preferences say and do it. If the
    // caller doesn't override to force quit, let the preferences
    // dictate what we do.
    if (quitHostApp) {
        m_Preferences->quitAppAfter = true;
    }

    m_ShouldExit = true;
}

void Session::start()
{
    // Wait for any old session to finish cleanup
    s_ActiveSessionSemaphore.acquire();

    // We're now active
    s_ActiveSession = this;

#if defined(Q_OS_DARWIN) && defined(HAVE_FFMPEG)
    if (m_PresentationSettings.requestLowLatency && m_PresentationSettings.effectiveVsync &&
            m_IsFullScreen && m_FullScreenFlag == SDL_WINDOW_FULLSCREEN_DESKTOP) {
        qualifyMacUltraLowLatencyVrr();
        const bool qualified = m_PresentationSettings.ultraLowLatencyVrr;
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Ultra Low Latency VRR: %s, streaming at %d FPS",
                    qualified ? "native Metal presenter qualified" : "native Metal presenter unavailable",
                    m_StreamConfig.fps);
        if (!qualified) {
            emitLaunchWarning(tr("Ultra Low Latency VRR is not supported on this display or system. An external variable-refresh display and compatible native fullscreen Metal renderer are required. Low-latency presentation will not be used."));
        }
    }
#endif

    if (m_Preferences->traceVrrFrames) {
        Utils::flushLogs();
        const QJsonObject metadata{
            {"requested_width", m_StreamConfig.width},
            {"requested_height", m_StreamConfig.height},
            {"requested_fps", m_StreamConfig.fps},
            {"bitrate_kbps", m_StreamConfig.bitrate},
            {"below_refresh_preset", m_Preferences->enableVrr},
            {"vsync", m_PresentationSettings.effectiveVsync},
            {"vrr_display", m_PresentationSettings.vrrDisplay},
            {"vrr_qualified", m_PresentationSettings.hostAdaptiveHint},
            {"display_refresh_hz", m_PresentationSettings.refreshRate},
            {"latency_mode", m_PresentationSettings.vrrLatencyMode},
            {"vrr_buffer_per_mille", m_PresentationSettings.vrrTimingOptions.bufferPerMille},
            {"vrr_target_hundredths", m_PresentationSettings.vrrTimingOptions.targetHundredths},
            {"vrr_history_seconds", m_PresentationSettings.vrrTimingOptions.historySeconds},
            {"vrr_tolerance_us", m_PresentationSettings.vrrTimingOptions.toleranceUs},
            {"frame_pacing", m_PresentationSettings.smoothVrrFrameTiming}
        };
        QString error;
        m_DiagnosticCapture = DiagnosticCapture::begin(DiagnosticCapture::rootDirectory(), metadata, error);
        if (m_DiagnosticCapture) {
            m_Preferences->setDiagnosticsStatus(tr("Recording folder: %1. Disconnect before exporting.")
                .arg(QDir::toNativeSeparators(m_DiagnosticCapture->directory())));
            qInfo() << "VRR diagnostic capture:" << m_DiagnosticCapture->directory();
        }
        else {
            m_Preferences->setDiagnosticsStatus(error);
            qWarning() << "Settings diagnostics not enabled:" << error;
        }
    }

    // Initialize the gamepad code with our preferences
    // NB: m_InputHandler must be initialize before starting the connection.
    m_InputHandler = new SdlInputHandler(*m_Preferences, m_StreamConfig.width, m_StreamConfig.height);

    // Kick off the async connection thread then return to the caller to pump the event loop
    auto thread = new AsyncConnectionStartThread(this);
    QObject::connect(thread, &QThread::finished, this, &Session::exec);
    QObject::connect(thread, &QThread::finished, thread, &QThread::deleteLater);
    thread->start();
}

bool Session::wantsReconnect() const
{
    return m_Preferences->autoReconnect && m_UnexpectedTermination && m_ReconnectEligible;
}

Session* Session::createReconnectSession()
{
    auto session = new Session(m_Computer, m_App, m_Preferences);
    session->m_IsReconnectAttempt = true;
    return session;
}

void Session::interrupt()
{
    // Wake the connection thread if it is waiting for a two-factor code
    {
        QMutexLocker locker(&m_TwoFactorMutex);
        m_TwoFactorAbort = true;
        m_TwoFactorWait.wakeAll();
    }

    // Stop any connection in progress
    LiInterruptConnection();

    // Inject a quit event to our SDL event loop
    SDL_Event event;
    event.type = SDL_QUIT;
    event.quit.timestamp = SDL_GetTicks();
    SDL_PushEvent(&event);
}

void Session::exec()
{
    // If the connection failed, clean up and abort the connection.
    if (!m_AsyncConnectionSuccess) {
        if (m_Window) {
            SDL_DestroyWindow(m_Window);
            m_Window = nullptr;
        }
        // A failed attempt to resume a dropped stream is worth another try
        // (the host may still be waking up or the network coming back).
        if (m_IsReconnectAttempt && !m_ReconnectNeedsTwoFactor) {
            m_ReconnectEligible = true;
        }

        delete m_InputHandler;
        m_InputHandler = nullptr;
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        QThreadPool::globalInstance()->start(new DeferredSessionCleanupTask(this));
        return;
    }

    // Pump the Qt event loop one last time before we create our SDL window
    // This is sometimes necessary for the QML code to process any signals
    // we've emitted from the async connection thread.
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    QCoreApplication::sendPostedEvents();

#ifdef STEAM_LINK
    // We need a little delay before creating the window or we will trigger some kind
    // of graphics driver bug on Steam Link that causes a jagged overlay to appear in
    // the top right corner randomly.
    SDL_Delay(500);
#endif

    // Request at least 8 bits per color for GL
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);

    // Disable depth and stencil buffers
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    // We always want a resizable window with High DPI enabled
    Uint32 defaultWindowFlags = SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;

    // If we're starting in windowed mode and the Moonlight GUI is maximized or
    // minimized, match that with the streaming window.
    if (!m_IsFullScreen && m_QtWindow != nullptr) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
        // Qt 5.10+ can propagate multiple states together
        if (m_QtWindow->windowStates() & Qt::WindowMaximized) {
            defaultWindowFlags |= SDL_WINDOW_MAXIMIZED;
        }
        if (m_QtWindow->windowStates() & Qt::WindowMinimized) {
            defaultWindowFlags |= SDL_WINDOW_MINIMIZED;
        }
#else
        // Qt 5.9 only supports a single state at a time
        if (m_QtWindow->windowState() == Qt::WindowMaximized) {
            defaultWindowFlags |= SDL_WINDOW_MAXIMIZED;
        }
        else if (m_QtWindow->windowState() == Qt::WindowMinimized) {
            defaultWindowFlags |= SDL_WINDOW_MINIMIZED;
        }
#endif
    }

    const bool reuseFullscreenWindow = m_Window != nullptr;
    if (!m_Window) {
        int x, y, width, height;
        getWindowDimensions(x, y, width, height);
        m_Window = createStreamWindow(x, y, width, height, defaultWindowFlags);
        if (!m_Window) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "SDL_CreateWindow() failed: %s",
                         SDL_GetError());

            delete m_InputHandler;
            m_InputHandler = nullptr;
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            QThreadPool::globalInstance()->start(new DeferredSessionCleanupTask(this));
            return;
        }
    }

    m_InputHandler->setWindow(m_Window);

    QSvgRenderer svgIconRenderer(QString(":/res/moonlight.svg"));
    QImage svgImage(ICON_SIZE, ICON_SIZE, QImage::Format_RGBA8888);
    svgImage.fill(0);

    QPainter svgPainter(&svgImage);
    svgIconRenderer.render(&svgPainter);
    SDL_Surface* iconSurface = SDL_CreateRGBSurfaceWithFormatFrom((void*)svgImage.constBits(),
                                                                  svgImage.width(),
                                                                  svgImage.height(),
                                                                  32,
                                                                  4 * svgImage.width(),
                                                                  SDL_PIXELFORMAT_RGBA32);
#ifndef Q_OS_DARWIN
    // Other platforms seem to preserve our Qt icon when creating a new window.
    if (iconSurface != nullptr) {
        // This must be called before entering full-screen mode on Windows
        // or our icon will not persist when toggling to windowed mode
        SDL_SetWindowIcon(m_Window, iconSurface);
    }
#endif

    if (!reuseFullscreenWindow) {
        // Configure the display mode before entering fullscreen.
        updateOptimalWindowDisplayMode();
        if (m_IsFullScreen) {
            SDL_SetWindowFullscreen(m_Window, m_FullScreenFlag);
        }
    }

    bool needsFirstEnterCapture = false;
    bool needsPostDecoderCreationCapture = false;

    // Avoid capturing the mouse initially for windowed relative mode.
    // We still capture in windowed absolute mode because it doesn't
    // constrain the motion of the cursor. This allows the user to
    // easily reposition or resize the window.
    if (m_IsFullScreen || m_InputHandler->isAbsoluteMouseMode()) {
        // HACK: For Wayland, we wait until we get the first SDL_WINDOWEVENT_ENTER
        // event where it seems to work consistently on GNOME. For other platforms,
        // especially where SDL may call SDL_RecreateWindow(), we must only capture
        // after the decoder is created.
        if (strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
            // Native Wayland: Capture on SDL_WINDOWEVENT_ENTER
            needsFirstEnterCapture = true;
        }
        else {
            // X11/XWayland: Capture after decoder creation
            needsPostDecoderCreationCapture = true;
        }
    }

    // Disable the screen saver if requested
    if (m_Preferences->keepAwake) {
        SDL_DisableScreenSaver();
    }

#ifdef HAVE_KWIN_SCANOUT_GUARD
    // Repairs KWin states that silently disable direct scanout of the stream.
    m_ScanoutGuard = KWinScanoutGuard::start(SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN);
#endif

    // Hide Qt's fake mouse cursor on EGLFS systems
    if (QGuiApplication::platformName() == "eglfs") {
        QGuiApplication::setOverrideCursor(QCursor(Qt::BlankCursor));
    }

    // Set timer resolution to 1 ms on Windows for greater
    // sleep precision and more accurate callback timing.
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "1");

    int currentDisplayIndex = SDL_GetWindowDisplayIndex(m_Window);
    auto currentFullscreenFlags = SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN_DESKTOP;

    // Now that we're about to stream, any SDL_QUIT event is expected
    // unless it comes from the connection termination callback where
    // (m_UnexpectedTermination is set back to true).
    m_UnexpectedTermination = false;
    m_StreamStarted = true;

    // Start rich presence to indicate we're in game
    RichPresenceManager presence(*m_Preferences, m_App.name);

    // Hold the display GPU at high-performance clocks if requested
    GpuPerformanceHold gpuPerformance(m_Preferences->highPerformanceGpuPower);

    // Toggle the stats overlay if requested by the user
    m_OverlayManager.setOverlayState(Overlay::OverlayDebug, m_Preferences->showPerformanceOverlay);
    m_OverlayManager.setTimingGraphState(m_Preferences->showFrametimeGraph);

    // Switch to async logging mode when we enter the SDL loop
    StreamUtils::enterAsyncLoggingMode();

    m_InputHandler->initializeControllers();

    // Hijack this thread to be the SDL main thread. We have to do this
    // because we want to suspend all Qt processing until the stream is over.
    // Activity is local keyboard/mouse/touch/controller input, not video or
    // network traffic; every stream instance has its own watchdog.
    const bool idleDisconnectEnabled =
        QSettings().value("vibelight/idleDisconnectEnabled", true).toBool();
    vibelight::IdleSessionGuard idleGuard(SDL_GetTicks());
    IdlePresencePrompt idlePrompt;
    Uint32 idlePromptRetryAt = 0;
    bool idleRestoreCapture = false;

    SDL_Event event;
    auto notifyDecoderWindowState = [this](uint32_t stateChangeFlags) {
        if (m_VideoDecoder == nullptr) {
            return;
        }

        WINDOW_STATE_CHANGE_INFO windowChangeInfo = {};
        windowChangeInfo.window = m_Window;
        windowChangeInfo.stateChangeFlags = stateChangeFlags;

        // State-only notifications are advisory.  Legacy renderers may return
        // false for these new flags, but they must never force a renderer reset.
        m_VideoDecoder->notifyWindowChanged(&windowChangeInfo);
    };

    // The async thread only supplies this after RTSP connection success. Start
    // its lifetime when the streaming window is ready, without a Qt dialog.
    bool hostWarningVisible = !m_HostLaunchWarning.isEmpty();
    const auto hostWarningExpiresAt = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    if (hostWarningVisible) {
        m_OverlayManager.setStatusMessage(Overlay::StatusSource::HostLaunch,
                                         m_HostLaunchWarning.toUtf8().toStdString());
        m_HostLaunchWarning.clear();
    }

    for (;;) {
        if (hostWarningVisible && std::chrono::steady_clock::now() >= hostWarningExpiresAt) {
            m_OverlayManager.setStatusMessage(Overlay::StatusSource::HostLaunch, "");
            hostWarningVisible = false;
        }
        if (idleDisconnectEnabled) {
            const Uint32 now = SDL_GetTicks();
            if (idlePrompt.visible()) {
                if (idleGuard.promptExpired(now)) {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Idle confirmation unanswered for 2 minutes; ending session");
                    idlePrompt.close();
                    cancelFileTransfers();
                    // Host quitApp() is part of the existing graceful cleanup
                    // and releases host-managed virtual displays. Do not quit
                    // the host app from a detached secondary-monitor client.
                    if (isSecondaryWindow()) {
                        m_Preferences->quitAppAfter = false;
                        setShouldExit(false);
                    }
                    else {
                        setShouldExit(true);
                    }
                    goto DispatchDeferredCleanup;
                }
                idlePrompt.update(idleGuard.responseSecondsLeft(now));
            }
            else if ((idleGuard.needsPrompt(now) || m_TestIdlePrompt) &&
                     (idlePromptRetryAt == 0 ||
                      static_cast<Sint32>(now - idlePromptRetryAt) >= 0)) {
                idleRestoreCapture = m_InputHandler->isCaptureActive();
                m_InputHandler->raiseAllKeys();
                m_InputHandler->setCaptureActive(false);
                if (idlePrompt.show(m_Window)) {
                    m_TestIdlePrompt = false;
                    idleGuard.promptOpened(now);
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Stream has had no local input for 30 minutes; showing confirmation");
                }
                else {
                    // Never silently disconnect if we cannot display the
                    // confirmation. Retry the overlay in one minute.
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                                "Unable to show idle confirmation; retrying in 60 seconds");
                    if (idleRestoreCapture) m_InputHandler->setCaptureActive(true);
                    idlePromptRetryAt = now + 60000u;
                }
            }
        }
        if (m_HousekeepingGate.due(SDL_GetTicks())) {
            tickClipboardSync();
            tickAutoBitrate();
            tickAutomaticCheck();

            // Expire short-lived button messages ("Sent: Alt+Tab")
            if (m_ShortcutMenu != nullptr) {
                m_ShortcutMenu->tick();

                std::string uploadMessage;
                unsigned int uploadMessageMs = 0;
                QString pulledClipboard;
                if (takePulledClipboard(pulledClipboard)) {
                    SDL_SetClipboardText(pulledClipboard.toUtf8().constData());
                }
                if (takeUploadMessage(uploadMessage, uploadMessageMs)) {
                    m_ShortcutMenu->showTransient(uploadMessage, uploadMessageMs);
                }
            }
        }

#if SDL_VERSION_ATLEAST(2, 0, 18) && !defined(STEAM_LINK)
        // SDL 2.0.18 has a proper wait event implementation that uses platform
        // support to block on events rather than polling on Windows, macOS, X11,
        // and Wayland. It will fall back to 1 ms polling if a joystick is
        // connected, so we don't use it for STEAM_LINK to ensure we only poll
        // every 10 ms.
        //
        // NB: This behavior was introduced in SDL 2.0.16, but had a few critical
        // issues that could cause indefinite timeouts, delayed joystick detection,
        // and other problems.
        if (!SDL_WaitEventTimeout(&event, (idlePrompt.visible() ||
            (m_ShortcutMenu != nullptr && m_ShortcutMenu->needsTick())) ? 50 : 1000)) {
            presence.runCallbacks();
            continue;
        }
#else
        // We explicitly use SDL_PollEvent() and SDL_Delay() because
        // SDL_WaitEvent() has an internal SDL_Delay(10) inside which
        // blocks this thread too long for high polling rate mice and high
        // refresh rate displays.
        if (!SDL_PollEvent(&event)) {
#ifndef STEAM_LINK
            SDL_Delay(1);
#else
            // Waking every 1 ms to process input is too much for the low performance
            // ARM core in the Steam Link, so we will wait 10 ms instead.
            SDL_Delay(10);
#endif
            presence.runCallbacks();
            continue;
        }
#endif
        if (event.type == SDL_CLIPBOARDUPDATE) {
            // Read the clipboard only when it changes (see takeLocalClipboardChange())
            m_LocalClipGate.noteChanged();
        }

        // The response must be explicit. Ordinary input while the confirmation
        // is displayed does not dismiss it or reach the host.
        if (idlePrompt.visible()) {
            const auto answer = idlePrompt.handleEvent(event);
            if (answer == IdlePresencePrompt::Answer::Continue) {
                idlePrompt.close();
                idleGuard.confirmed(SDL_GetTicks());
                if (idleRestoreCapture) m_InputHandler->setCaptureActive(true);
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Idle presence confirmed; continuing streaming");
                continue;
            }
            if (answer == IdlePresencePrompt::Answer::Disconnect) {
                idlePrompt.close();
                cancelFileTransfers();
                if (isSecondaryWindow()) {
                    m_Preferences->quitAppAfter = false;
                    setShouldExit(false);
                }
                else {
                    setShouldExit(true);
                }
                goto DispatchDeferredCleanup;
            }
            // The confirmation window is a real SDL window and also gets
            // exposure/focus events; none should reach the stream renderer.
            if (event.type == SDL_WINDOWEVENT &&
                event.window.windowID == idlePrompt.windowId()) {
                idlePrompt.update(idleGuard.responseSecondsLeft(SDL_GetTicks()));
                continue;
            }
            switch (event.type) {
            case SDL_KEYDOWN:
            case SDL_KEYUP:
            case SDL_TEXTINPUT:
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
            case SDL_MOUSEMOTION:
            case SDL_MOUSEWHEEL:
            case SDL_CONTROLLERBUTTONDOWN:
            case SDL_CONTROLLERBUTTONUP:
            case SDL_CONTROLLERAXISMOTION:
            case SDL_FINGERDOWN:
            case SDL_FINGERUP:
            case SDL_FINGERMOTION:
                continue;
            default:
                break;
            }
        }
        else if (idleDisconnectEnabled) {
            // Do not count video frames, automatic clipboard or bitrate
            // updates, joystick jitter, or system window/monitor events.
            bool humanInput = false;
            switch (event.type) {
            case SDL_KEYDOWN:
                humanInput = event.key.repeat == 0;
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
            case SDL_MOUSEWHEEL:
            case SDL_CONTROLLERBUTTONDOWN:
            case SDL_CONTROLLERBUTTONUP:
            case SDL_FINGERDOWN:
            case SDL_FINGERUP:
            case SDL_FINGERMOTION:
                humanInput = true;
                break;
            case SDL_MOUSEMOTION:
                humanInput = (event.motion.xrel != 0 || event.motion.yrel != 0);
                break;
            case SDL_CONTROLLERAXISMOTION:
                humanInput = event.caxis.value > 8000 || event.caxis.value < -8000;
                break;
            default:
                break;
            }
            if (humanInput) idleGuard.noteInput(SDL_GetTicks());
        }

        // Events belonging to the floating shortcuts window must never
        // reach the stream input handlers below.
        if (m_ShortcutMenu != nullptr && m_ShortcutMenu->handleEvent(event)) {
            continue;
        }

        switch (event.type) {
        case SDL_DROPFILE:
            // A file dragged onto the stream window: send it to the host's receive folder
            if (event.drop.file != nullptr) {
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[file] File dropped on the stream window");
                queueFileUpload(QString::fromUtf8(event.drop.file));
                SDL_free(event.drop.file);
            }
            break;

        case SDL_QUIT:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Quit event received");
            goto DispatchDeferredCleanup;

        case SDL_APP_WILLENTERBACKGROUND:
            notifyDecoderWindowState(WINDOW_STATE_CHANGE_SUSPENDED);
            break;

        case SDL_APP_DIDENTERFOREGROUND:
            LiResetCaptureClock();
            notifyDecoderWindowState(WINDOW_STATE_CHANGE_RESTORED);
            break;

        case SDL_USEREVENT:
            switch (event.user.code) {
            case SDL_CODE_FRAME_READY:
                if (m_VideoDecoder != nullptr) {
                    m_VideoDecoder->renderFrameOnMainThread();
                }
                break;
            case SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER:
                m_FlushingWindowEventsRef--;
                break;
            case SDL_CODE_GAMECONTROLLER_RUMBLE:
                m_InputHandler->rumble((uint16_t)(uintptr_t)event.user.data1,
                                       (uint16_t)((uintptr_t)event.user.data2 >> 16),
                                       (uint16_t)((uintptr_t)event.user.data2 & 0xFFFF));
                break;
            case SDL_CODE_GAMECONTROLLER_RUMBLE_TRIGGERS:
                m_InputHandler->rumbleTriggers((uint16_t)(uintptr_t)event.user.data1,
                                               (uint16_t)((uintptr_t)event.user.data2 >> 16),
                                               (uint16_t)((uintptr_t)event.user.data2 & 0xFFFF));
                break;
            case SDL_CODE_GAMECONTROLLER_SET_MOTION_EVENT_STATE:
                m_InputHandler->setMotionEventState((uint16_t)(uintptr_t)event.user.data1,
                                                    (uint8_t)((uintptr_t)event.user.data2 >> 16),
                                                    (uint16_t)((uintptr_t)event.user.data2 & 0xFFFF));
                break;
            case SDL_CODE_GAMECONTROLLER_SET_CONTROLLER_LED:
                m_InputHandler->setControllerLED((uint16_t)(uintptr_t)event.user.data1,
                                                 (uint8_t)((uintptr_t)event.user.data2 >> 16),
                                                 (uint8_t)((uintptr_t)event.user.data2 >> 8),
                                                 (uint8_t)((uintptr_t)event.user.data2));
                break;
            case SDL_CODE_GAMECONTROLLER_SET_ADAPTIVE_TRIGGERS:
                m_InputHandler->setAdaptiveTriggers((uint16_t)(uintptr_t)event.user.data1,
                                                    (DualSenseOutputReport *)event.user.data2);
                break;
            case SDL_CODE_GLOBAL_CAPTURE_TOGGLE:
                m_InputHandler->toggleCaptureFromShortcut();
                break;
            case SDL_CODE_STEAM_CONTROLLER_LINK:
                m_InputHandler->handleSteamControllerEvent(&event.user);
                break;
            case SDL_CODE_STEAM_CONTROLLER_QUIT:
                goto DispatchDeferredCleanup;
            default:
                SDL_assert(false);
            }
            break;

        case SDL_WINDOWEVENT:
#ifdef HAVE_KWIN_SCANOUT_GUARD
            if (m_ScanoutGuard) {
                m_ScanoutGuard->setFullscreen(SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN);
            }
#endif
            switch (event.window.event) {
            case SDL_WINDOWEVENT_MINIMIZED:
            case SDL_WINDOWEVENT_HIDDEN:
                notifyDecoderWindowState(WINDOW_STATE_CHANGE_MINIMIZED);
                break;
            case SDL_WINDOWEVENT_RESTORED:
                LiResetCaptureClock();
                [[fallthrough]];
            case SDL_WINDOWEVENT_SHOWN:
                notifyDecoderWindowState(WINDOW_STATE_CHANGE_RESTORED);
                break;
            }

            // Keep the floating shortcut menu positioned relative to the stream window
            if (m_ShortcutMenu != nullptr) {
                switch (event.window.event) {
                case SDL_WINDOWEVENT_MOVED:
                case SDL_WINDOWEVENT_SIZE_CHANGED:
                case SDL_WINDOWEVENT_RESIZED:
                case SDL_WINDOWEVENT_MINIMIZED:
                case SDL_WINDOWEVENT_MAXIMIZED:
                case SDL_WINDOWEVENT_RESTORED:
                case SDL_WINDOWEVENT_SHOWN:
                case SDL_WINDOWEVENT_HIDDEN:
                    m_ShortcutMenu->updatePosition();
                    break;
                }
            }

            // Early handling of some events
            switch (event.window.event) {
            case SDL_WINDOWEVENT_FOCUS_LOST:
                if (m_Preferences->muteOnFocusLoss && !isSecondaryWindow()) {
                    m_AudioMuted = true;
                }
                m_InputHandler->notifyFocusLost();
                break;
            case SDL_WINDOWEVENT_FOCUS_GAINED:
                if (m_Preferences->muteOnFocusLoss && !isSecondaryWindow()) {
                    m_AudioMuted = false;
                }
                m_InputHandler->notifyFocusGained();
                break;
            case SDL_WINDOWEVENT_LEAVE:
                m_InputHandler->notifyMouseLeave();
                break;
            }

            presence.runCallbacks();

            // Capture the mouse on SDL_WINDOWEVENT_ENTER if needed
            if (needsFirstEnterCapture && event.window.event == SDL_WINDOWEVENT_ENTER) {
                m_InputHandler->setCaptureActive(true);
                needsFirstEnterCapture = false;
            }

            // We want to recreate the decoder for resizes (full-screen toggles) and the initial shown event.
            // We use SDL_WINDOWEVENT_SIZE_CHANGED rather than SDL_WINDOWEVENT_RESIZED because the latter doesn't
            // seem to fire when switching from windowed to full-screen on X11.
            if (event.window.event != SDL_WINDOWEVENT_SIZE_CHANGED &&
                (event.window.event != SDL_WINDOWEVENT_SHOWN || m_VideoDecoder != nullptr)) {
                // Check that the window display hasn't changed. If it has, we want
                // to recreate the decoder to allow it to adapt to the new display.
                // This will allow Pacer to pull the new display refresh rate.
#if SDL_VERSION_ATLEAST(2, 0, 18)
                // On SDL 2.0.18+, there's an event for this specific situation
                if (event.window.event != SDL_WINDOWEVENT_DISPLAY_CHANGED) {
                    break;
                }
#else
                // Prior to SDL 2.0.18, we must check the display index for each window event
                if (SDL_GetWindowDisplayIndex(m_Window) == currentDisplayIndex) {
                    break;
                }
#endif
            }
#ifdef Q_OS_WIN32
            // We can get a resize event after being minimized. Recreating the renderer at that time can cause
            // us to start drawing on the screen even while our window is minimized. Minimizing on Windows also
            // moves the window to -32000, -32000 which can cause a false window display index change. Avoid
            // that whole mess by never recreating the decoder if we're minimized.
            else if (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED) {
                break;
            }
#endif

            if (m_FlushingWindowEventsRef > 0) {
                // Ignore window events for renderer reset if flushing
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Dropping window event during flush: %d (%d %d)",
                            event.window.event,
                            event.window.data1,
                            event.window.data2);
                break;
            }

            // Allow the renderer to handle the state change without being recreated
            if (m_VideoDecoder) {
                bool forceRecreation = false;

                WINDOW_STATE_CHANGE_INFO windowChangeInfo = {};
                windowChangeInfo.window = m_Window;

                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    windowChangeInfo.stateChangeFlags |= WINDOW_STATE_CHANGE_SIZE;

                    windowChangeInfo.width = event.window.data1;
                    windowChangeInfo.height = event.window.data2;
                }

                int newDisplayIndex = SDL_GetWindowDisplayIndex(m_Window);

                // A DISPLAY_CHANGED notification can describe a refresh-mode
                // switch on the same monitor, not just a move to another
                // display. Some backends report that mode transition as a
                // size change instead, so cover both before letting an
                // adapter retain the old immutable timing period.
                bool refreshMayHaveChanged = newDisplayIndex != currentDisplayIndex ||
                    event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED;
#if SDL_VERSION_ATLEAST(2, 0, 18)
                refreshMayHaveChanged = refreshMayHaveChanged ||
                    event.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED;
#endif
                if (refreshMayHaveChanged) {
                    int refresh = 0;
                    StreamUtils::tryGetDisplayRefreshRate(m_Window, refresh);
                    forceRecreation = (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != currentFullscreenFlags ||
                                      newDisplayIndex != currentDisplayIndex ||
                                      refresh != m_PresentationSettings.refreshRate;
#if SDL_VERSION_ATLEAST(2, 0, 18)
                    forceRecreation |= event.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED;
#endif
                }
                if (newDisplayIndex != currentDisplayIndex) {
                    windowChangeInfo.stateChangeFlags |= WINDOW_STATE_CHANGE_DISPLAY;
                    windowChangeInfo.displayIndex = newDisplayIndex;
                }
                if (!forceRecreation && m_VideoDecoder->notifyWindowChanged(&windowChangeInfo)) {
                    // Update the window display mode based on our current monitor
                    // NB: Avoid a useless modeset by only doing this if it changed.
                    if (newDisplayIndex != currentDisplayIndex) {
                        currentDisplayIndex = newDisplayIndex;
                        updateOptimalWindowDisplayMode();
                    }

                    break;
                }
            }

            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Recreating renderer for window event: %d (%d %d)",
                        event.window.event,
                        event.window.data1,
                        event.window.data2);

            // Fall through
        case SDL_RENDER_DEVICE_RESET:

            if (event.type != SDL_WINDOWEVENT) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Recreating renderer by internal request: %d",
                            event.type);
            }

            SDL_LockMutex(m_DecoderLock);

            // Destroy the old decoder
            delete m_VideoDecoder;

            // Insert a barrier to discard any additional window events
            // that could cause the renderer to be and recreated again.
            // We don't use SDL_FlushEvent() here because it could cause
            // important events to be lost.
            flushWindowEvents();

            // Update the window display mode based on our current monitor
            // NB: Avoid a useless modeset by only doing this if it changed.
            if (currentDisplayIndex != SDL_GetWindowDisplayIndex(m_Window)) {
                currentDisplayIndex = SDL_GetWindowDisplayIndex(m_Window);
                updateOptimalWindowDisplayMode();
            }

            // Now that the old decoder is dead, flush any events it may
            // have queued to reset itself (if this reset was the result
            // of device loss or an internal error).
            SDL_PumpEvents();
            SDL_FlushEvent(SDL_RENDER_DEVICE_RESET);

            currentFullscreenFlags = SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN_DESKTOP;
            {
                int refresh = 0;
                StreamUtils::tryGetDisplayRefreshRate(m_Window, refresh);
                qualifyPresentation(m_Window, refresh);
            }
            if (!chooseDecoder(m_PresentationSettings.decoderSelection,
                               m_PresentationSettings.rendererSelection,
                               m_Window, m_ActiveVideoFormat, m_ActiveVideoWidth,
                               m_ActiveVideoHeight, m_ActiveVideoFrameRate,
                               m_PresentationSettings.effectiveVsync,
                               false,
                               s_ActiveSession->m_VideoDecoder,
                               m_PresentationSettings.preferNativePresenter,
                               m_PresentationSettings.preferNativePresenter,
                               m_PresentationSettings.refreshRate,
                               m_PresentationSettings.smoothVrrFrameTiming,
                               m_PresentationSettings.gamescopeMailbox,
                               m_PresentationSettings.vrrLatencyMode,
                               m_PresentationSettings.gamescopeRepaint,
                               m_PresentationSettings.vrrTimingOptions,
                               m_PresentationSettings.preferNativePresenter && m_PresentationSettings.ultraLowLatencyVrr,
                               m_PresentationSettings.vrrDisplay,
                               m_Preferences->gpuUpscalingMode)) {
                SDL_UnlockMutex(m_DecoderLock);
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                             "Failed to recreate decoder after reset");
                emit displayLaunchError(tr("Unable to initialize video decoder. Please check your streaming settings and try again."));
                goto DispatchDeferredCleanup;
            }

            // As of SDL 2.0.12, SDL_RecreateWindow() doesn't carry over mouse capture
            // or mouse hiding state to the new window. By capturing after the decoder
            // is set up, this ensures the window re-creation is already done.
            if (needsPostDecoderCreationCapture) {
                m_InputHandler->setCaptureActive(true);
                needsPostDecoderCreationCapture = false;
            }

            // Request an IDR frame to complete the reset
            LiRequestIdrFrame();

            // Set HDR mode. We may miss the callback if we're in the middle
            // of recreating our decoder at the time the HDR transition happens.
            m_VideoDecoder->setHdrMode(LiGetCurrentHostDisplayHdrMode());

            // Now that the stream window has its renderer, create (or re-dock) the
            // floating shortcut button. It's created this late so it can't interfere
            // with any window re-creation done by the renderer.
            if (m_ShortcutMenu == nullptr && !ShortcutMenu::isSupportedOnThisPlatform()) {
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Shortcut menu is not available (video driver: %s)",
                            SDL_GetCurrentVideoDriver() != nullptr ? SDL_GetCurrentVideoDriver() : "none");
            }
            if (m_ShortcutMenu == nullptr && ShortcutMenu::isSupportedOnThisPlatform()) {
                m_ShortcutMenu = new ShortcutMenu(m_Window, m_InputHandler);
                if (!m_ShortcutMenu->isValid()) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Shortcut menu failed to initialize");
                    delete m_ShortcutMenu;
                    m_ShortcutMenu = nullptr;
                }
                else {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Shortcut menu created");

                    // Remind the user how to reach it (the first few streams only)
                    m_ShortcutMenu->showHint();
                }
            }
            if (m_ShortcutMenu != nullptr) {
                m_ShortcutMenu->updatePosition();
            }

            // After a window resize, we need to reset the pointer lock region
            m_InputHandler->updatePointerRegionLock();

            SDL_UnlockMutex(m_DecoderLock);
            break;

        case SDL_KEYUP:
        case SDL_KEYDOWN:
            presence.runCallbacks();
            if (m_ShortcutMenu && event.type == SDL_KEYDOWN && !event.key.repeat)
                m_ShortcutMenu->benchmarkKey(event.key.keysym.sym);
            m_InputHandler->handleKeyEvent(&event.key);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            presence.runCallbacks();
            m_InputHandler->handleMouseButtonEvent(&event.button);
            break;
        case SDL_MOUSEMOTION:
            m_InputHandler->handleMouseMotionEvent(&event.motion);
            break;
        case SDL_MOUSEWHEEL:
            m_InputHandler->handleMouseWheelEvent(&event.wheel);
            break;
        case SDL_CONTROLLERAXISMOTION:
            m_InputHandler->handleControllerAxisEvent(&event.caxis);
            break;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
            presence.runCallbacks();
            m_InputHandler->handleControllerButtonEvent(&event.cbutton);
            break;
#if SDL_VERSION_ATLEAST(2, 0, 14)
        case SDL_CONTROLLERSENSORUPDATE:
            m_InputHandler->handleControllerSensorEvent(&event.csensor);
            break;
        case SDL_CONTROLLERTOUCHPADDOWN:
        case SDL_CONTROLLERTOUCHPADUP:
        case SDL_CONTROLLERTOUCHPADMOTION:
            m_InputHandler->handleControllerTouchpadEvent(&event.ctouchpad);
            break;
#endif
#if SDL_VERSION_ATLEAST(2, 24, 0)
        case SDL_JOYBATTERYUPDATED:
            m_InputHandler->handleJoystickBatteryEvent(&event.jbattery);
            break;
#endif
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMOVED:
            m_InputHandler->handleControllerDeviceEvent(&event.cdevice);
            break;
        case SDL_JOYDEVICEADDED:
            m_InputHandler->handleJoystickArrivalEvent(&event.jdevice);
            break;
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION:
        case SDL_FINGERUP:
            m_InputHandler->handleTouchFingerEvent(&event.tfinger);
            break;
        case SDL_DISPLAYEVENT:
            switch (event.display.event) {
            case SDL_DISPLAYEVENT_CONNECTED:
            case SDL_DISPLAYEVENT_DISCONNECTED:
                m_InputHandler->updatePointerRegionLock();
                break;
            }
            break;
        }
    }

DispatchDeferredCleanup:
    m_OverlayManager.setStatusMessage(Overlay::StatusSource::HostLaunch, "");
    m_HostLaunchWarning.clear();
    // Explicitly destroy the idle overlay before the stream SDL window.
    idlePrompt.close();

    // Switch back to synchronous logging mode
    StreamUtils::exitAsyncLoggingMode();

    // Uncapture the mouse and hide the window immediately,
    // so we can return to the Qt GUI ASAP.
    m_InputHandler->setCaptureActive(false);
    SDL_EnableScreenSaver();
#ifdef HAVE_KWIN_SCANOUT_GUARD
    m_ScanoutGuard.reset();
#endif
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "0");
    if (QGuiApplication::platformName() == "eglfs") {
        QGuiApplication::restoreOverrideCursor();
    }

    // Raise any keys that are still down
    m_InputHandler->raiseAllKeys();

    // Destroy the floating shortcut menu before the input handler and stream window go away
    tickAutomaticCheck(true);
    delete m_ShortcutMenu;
    m_ShortcutMenu = nullptr;

    // Destroy the input handler now. This must be destroyed
    // before allowwing the UI to continue execution or it could
    // interfere with SDLGamepadKeyNavigation.
    delete m_InputHandler;
    m_InputHandler = nullptr;

    // Destroy the decoder, since this must be done on the main thread
    // NB: This must happen before LiStopConnection() for pull-based
    // decoders.
    SDL_LockMutex(m_DecoderLock);
    delete m_VideoDecoder;
    m_VideoDecoder = nullptr;
    SDL_UnlockMutex(m_DecoderLock);

    // Propagate state changes from the SDL window back to the Qt window
    //
    // NB: We're making a conscious decision not to propagate the maximized
    // or normal state of the window here. The thinking is that users may
    // routinely maximize the streaming window simply to view the stream
    // in a larger window, but they don't necessarily want the UI in such
    // a large window.
    if (!m_IsFullScreen && m_QtWindow != nullptr && m_Window != nullptr) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
        if (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED) {
            m_QtWindow->setWindowStates(m_QtWindow->windowStates() | Qt::WindowMinimized);
        }
        else if (m_QtWindow->windowStates() & Qt::WindowMinimized) {
            m_QtWindow->setWindowStates(m_QtWindow->windowStates() & ~Qt::WindowMinimized);
        }
#else
        if (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED) {
            m_QtWindow->setWindowState(Qt::WindowMinimized);
        }
        else if (m_QtWindow->windowState() & Qt::WindowMinimized) {
            m_QtWindow->setWindowState(Qt::WindowNoState);
        }
#endif
    }

    // This must be called after the decoder is deleted, because
    // the renderer may want to interact with the window
    SDL_DestroyWindow(m_Window);
    m_Window = nullptr;

    if (iconSurface != nullptr) {
        SDL_FreeSurface(iconSurface);
    }

    SDL_QuitSubSystem(SDL_INIT_VIDEO);

    // Cleanup can take a while, so dispatch it to a worker thread.
    // When it is complete, it will release our s_ActiveSessionSemaphore
    // reference.
    QThreadPool::globalInstance()->start(new DeferredSessionCleanupTask(this));
}

QString Session::vrrCalibrationContext() const
{
    QStringList networks;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            !(iface.flags() & QNetworkInterface::IsRunning) ||
            (iface.flags() & QNetworkInterface::IsLoopBack)) continue;
        QStringList addresses;
        for (const auto& entry : iface.addressEntries()) addresses << entry.ip().toString();
        addresses.sort();
        networks << iface.hardwareAddress() + ":" + addresses.join(",");
    }
    networks.sort();
    return QString("vrr13-history-1|%1|%2|%3|%4|%5")
        .arg(m_Computer->uuid).arg(m_App.id).arg(m_StreamConfig.bitrate)
        .arg(QSysInfo::kernelVersion()).arg(networks.join(";"));
}
