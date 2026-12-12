#pragma once

#include "settings/streamingpreferences.h"
#include "settings/mousecapturepolicy.h"
#include "streaming/input/capturetoggle.h"
#include "backend/computermanager.h"

#include "SDL_compat.h"
#include "dualsensetriggers.h"
#include "steamcontroller/steamcontrollersdl.h"

// Pushed by the Windows system-wide release/grab hotkey (see setWindow())
#define SDL_CODE_GLOBAL_CAPTURE_TOGGLE 108

#include <memory>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "streaming/vibelight_logic.h"

class SteamControllerHost;
class SteamControllerLink;


struct GamepadState {
    SDL_GameController* controller;
    bool hapticsAttached;
    bool speakerPcmAttached;
    SDL_JoystickID jsId;
    short index;
    // Owned by the Steam Controller (2026) driver, not SDL: controller stays null and the SDL
    // loops skip it; the slot only reserves the player index and the gamepad mask bit.
    bool steamOwned;

#if !SDL_VERSION_ATLEAST(2, 0, 9)
    SDL_Haptic* haptic;
    int hapticMethod;
    int hapticEffectId;
#endif

    SDL_TimerID mouseEmulationTimer;
    uint32_t lastStartDownTime;

    bool clickpadButtonEmulationEnabled;
    bool emulatedClickpadButtonDown;

#if SDL_VERSION_ATLEAST(2, 0, 14)
    uint16_t gyroReportPeriodMs;
    float lastGyroEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastGyroEventTime;

    uint16_t accelReportPeriodMs;
    float lastAccelEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastAccelEventTime;
#endif

    int buttons;
    short lsX, lsY;
    short rsX, rsY;
    unsigned char lt, rt;
};


// activeGamepadMask is a short, so we're bounded by the number of mask bits
#define MAX_GAMEPADS 16

#define MAX_FINGERS 2

#define GAMEPAD_HAPTIC_METHOD_NONE 0
#define GAMEPAD_HAPTIC_METHOD_LEFTRIGHT 1
#define GAMEPAD_HAPTIC_METHOD_SIMPLERUMBLE 2

#define GAMEPAD_HAPTIC_SIMPLE_HIFREQ_MOTOR_WEIGHT 0.33
#define GAMEPAD_HAPTIC_SIMPLE_LOWFREQ_MOTOR_WEIGHT 0.8

class SdlInputHandler
{
public:
    explicit SdlInputHandler(StreamingPreferences& prefs, int streamWidth, int streamHeight);

    ~SdlInputHandler();

    void setWindow(SDL_Window* window);

    void handleKeyEvent(SDL_KeyboardEvent* event);

    void handleMouseButtonEvent(SDL_MouseButtonEvent* event);

    void handleMouseMotionEvent(SDL_MouseMotionEvent* event);

    void handleMouseWheelEvent(SDL_MouseWheelEvent* event);

    void handleControllerAxisEvent(SDL_ControllerAxisEvent* event);

    void handleControllerButtonEvent(SDL_ControllerButtonEvent* event);

    void initializeControllers();

    void handleControllerDeviceEvent(SDL_ControllerDeviceEvent* event);

#if SDL_VERSION_ATLEAST(2, 0, 14)
    void handleControllerSensorEvent(SDL_ControllerSensorEvent* event);

    void handleControllerTouchpadEvent(SDL_ControllerTouchpadEvent* event);
#endif

#if SDL_VERSION_ATLEAST(2, 24, 0)
    void handleJoystickBatteryEvent(SDL_JoyBatteryEvent* event);
#endif

    void handleJoystickArrivalEvent(SDL_JoyDeviceEvent* event);

    // SDL_CODE_STEAM_CONTROLLER_LINK: a Steam Controller (2026) link came or went (main thread).
    void handleSteamControllerEvent(SDL_UserEvent* event);

    void sendText(QString& string);

    void rumble(uint16_t controllerNumber, uint16_t lowFreqMotor, uint16_t highFreqMotor);

    void rumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    void setMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    void setControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    void setAdaptiveTriggers(uint16_t controllerNumber, DualSenseOutputReport *report);



    void handleTouchFingerEvent(SDL_TouchFingerEvent* event);

    int getAttachedGamepadMask();

    int getAttachedPlayStationGamepadMask();

    void raiseAllKeys();

    void notifyMouseLeave();

    void notifyFocusLost();

    void notifyFocusGained();

    bool isCaptureActive();

    bool isSystemKeyCaptureActive();

    void setCaptureActive(bool active);

    // The release/grab shortcut, from the in-window combo or the system-wide hotkey.
    void toggleCaptureFromShortcut();

    // The shortcut menu's click must not resume capture when its button-up lands on us.
    void suppressNextResumeClick();

    bool isAbsoluteMouseMode() const { return m_MouseCapturePolicy.absoluteMode(); }
    bool keepsMouseUnlocked() const { return m_MouseCapturePolicy.keepUnlocked(); }
    void setKeepMouseUnlocked(bool enabled);

    bool isMouseInVideoRegion(int mouseX, int mouseY, int windowWidth = -1, int windowHeight = -1);

    void updateKeyboardGrabState();

    void updatePointerRegionLock();

    static
    QString getUnmappedGamepads();

    enum KeyCombo {
        KeyComboQuit,
        KeyComboUngrabInput,
        KeyComboToggleFullScreen,
        KeyComboToggleStatsOverlay,
        KeyComboToggleMouseMode,
        KeyComboToggleCursorHide,
        KeyComboToggleMinimize,
        KeyComboPasteText,
        KeyComboTogglePointerRegionLock,
        KeyComboQuitAndExit,
        KeyComboToggleKeyboardGrab,
        KeyComboToggleTimingGraph,
        KeyComboToggleShortcutMenu,
        KeyComboPullClipboard,
        KeyComboMax
    };

    // Runs one of Moonlight's own Ctrl+Alt+Shift+<key> actions
    void performSpecialKeyCombo(KeyCombo combo);

    // Presses and releases a chord of Windows VK_* codes on the remote PC
    // (e.g. {0xA2, 0xA4, 0x2E} = Ctrl+Alt+Del)
    void sendHostKeyCombo(const unsigned short* vkCodes, int count);

    // Types text on the host. By default it is sent as Unicode text. With the "typing mode"
    // option set to key presses (menu), plain US-keyboard characters are sent as real key
    // events instead, which works in terminals and on Linux hosts where Unicode input
    // is unreliable. Characters with no key (accents, emoji, ...) still go as Unicode.
    void typeText(const char* utf8, size_t length);

private:
    // Text typed as key presses is sent from this worker, paced so the host's input queue
    // keeps up, instead of sleeping on the SDL event thread (2000 characters took ~4 s).
    void typingWorker();
    void stopTypingWorker();
    std::thread m_TypingThread;
    std::mutex m_TypingLock;
    std::condition_variable m_TypingWake;
    std::deque<vibelight::TypingStep> m_TypingQueue;
    bool m_TypingStop = false;

    GamepadState*
    findStateForGamepad(SDL_JoystickID id);

    uint8_t moonlightControllerType(SDL_GameController* controller);

    void sendControllerArrival(GamepadState* state);

    void sendGamepadState(GamepadState* state);

    void sendGamepadBatteryState(GamepadState* state, SDL_JoystickPowerLevel level);

    void updateSteamGamepadMask();

#if HAVE_STEAM_CONTROLLER_DRIVER
    void steamControllerConnected(const std::shared_ptr<SteamControllerLink>& link, int generation);

    void steamControllerDisconnected(int linkId, int generation);
#endif

    void handleAbsoluteFingerEvent(SDL_TouchFingerEvent* event);

    void emulateAbsoluteFingerEvent(SDL_TouchFingerEvent* event);

    void disableTouchFeedback();

    void handleRelativeFingerEvent(SDL_TouchFingerEvent* event);

    static
    Uint32 longPressTimerCallback(Uint32 interval, void* param);

    static
    Uint32 mouseEmulationTimerCallback(Uint32 interval, void* param);

    static
    Uint32 releaseLeftButtonTimerCallback(Uint32 interval, void* param);

    static
    Uint32 releaseRightButtonTimerCallback(Uint32 interval, void* param);

    static
    Uint32 dragTimerCallback(Uint32 interval, void* param);

    SDL_Window* m_Window;
    bool m_MultiController;
    bool m_GamepadMouse;
    bool m_SwapMouseButtons;
    bool m_ReverseScrollDirection;
    bool m_SwapFaceButtons;

    bool m_NeedsManualCaptureOnLeave;
    bool m_MouseWasInVideoRegion;
    bool m_PendingMouseButtonsAllUpOnVideoRegionLeave;
    bool m_PointerRegionLockActive;
    bool m_PointerRegionLockToggledByUser;

    int m_GamepadMask;
    GamepadState m_GamepadState[MAX_GAMEPADS];
    QSet<uint32_t> m_KeysDown;
    bool m_FakeMouseCaptureActive;
    bool m_CtrlAltReleaseEnabled;
    bool m_CtrlAltMouseReleased;
    vibelight::ToggleDebounce m_CaptureToggleDebounce;
    vibelight::ResumeClickGuard m_ResumeClickGuard;
#ifdef Q_OS_WIN32
    void registerGlobalCaptureHotkey(SDL_Window* window);
    void unregisterGlobalCaptureHotkey();
    void* m_GlobalHotkeyHwnd = nullptr;
#endif
    bool m_ReleaseKeyHeld = false;       // Z held with Ctrl+Alt
    bool m_SwallowReleaseKeyUp = false;  // the Z key-up belongs to the mouse release, not the host
    bool m_KeyboardCaptureActive;
    QString m_OldIgnoreDevices;
    QString m_OldIgnoreDevicesExcept;
#if HAVE_STEAM_CONTROLLER_DRIVER
    bool m_SteamHintChanged;
    QString m_OldHidapiSteamHint;
    SteamControllerHost* m_SteamHost;
    SteamControllerRunner* m_SteamController;
    std::shared_ptr<SteamControllerLink> m_SteamLinks[MAX_GAMEPADS];
    int m_SteamLinkGeneration[MAX_GAMEPADS];
#endif
    QStringList m_IgnoreDeviceGuids;
    StreamingPreferences::CaptureSysKeysMode m_CaptureSystemKeysMode;
    bool m_BackgroundGamepad;
    int m_MouseCursorCapturedVisibilityState;

    struct {
        KeyCombo keyCombo;
        SDL_Keycode keyCode;
        SDL_Scancode scanCode;
        bool enabled;
    } m_SpecialKeyCombos[KeyComboMax];

    SDL_TouchFingerEvent m_LastTouchDownEvent;
    SDL_TouchFingerEvent m_LastTouchUpEvent;
    SDL_TimerID m_LongPressTimer;
    int m_StreamWidth;
    int m_StreamHeight;
    vibelight::MouseCapturePolicy m_MouseCapturePolicy;
    bool m_AbsoluteTouchMode;
    bool m_DisabledTouchFeedback;

    SDL_TouchFingerEvent m_TouchDownEvent[MAX_FINGERS];
    SDL_TimerID m_LeftButtonReleaseTimer;
    SDL_TimerID m_RightButtonReleaseTimer;
    SDL_TimerID m_DragTimer;
    char m_DragButton;
    int m_NumFingersDown;

    static const int k_ButtonMap[];
};
