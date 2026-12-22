#pragma once

#include "SDL_compat.h"
#include <SDL_ttf.h>

#include <QByteArray>
#include "streamcheckreport.h"
#include "threephase.h"
#include <QString>
#include <QStringList>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class SdlInputHandler;
struct ScreenshotSaveState;

// A small, free-floating, always-on-top "Shortcuts" button that lives in its own
// borderless SDL window next to the stream window. It stays hidden until the user
// presses Ctrl+Alt+Shift+H, and hides again when H is pressed again or an action is chosen. Clicking it opens a dropdown of
// clickable shortcuts (keys sent to the remote PC, plus Moonlight's own
// Ctrl+Alt+Shift+<key> actions). The button can be dragged anywhere on screen.
//
// All methods must be called from the SDL main (event loop) thread.
class ShortcutMenu
{
public:
    ShortcutMenu(SDL_Window* parentWindow, SdlInputHandler* inputHandler);
    ~ShortcutMenu();

    static bool isSupportedOnThisPlatform();

    bool isValid() const { return m_Window != nullptr; }

    // Returns true if the event belongs to the menu's window and has been consumed.
    bool handleEvent(const SDL_Event& event);

    // Re-apply position/visibility after the stream window moved, resized, minimized, etc.
    void updatePosition();

    // Show/hide the button from the keyboard (also frees the mouse if it was captured).
    void toggleFromHotkey();

    // Briefly shows how to reach the menu when a stream starts (the first few times),
    // or warns about a problem in the custom shortcuts file.
    void showHint();

    // Call regularly from the event loop; hides transient messages when they expire.
    void tick();
    bool manualCheckBusy() const { return m_CheckActive || m_CheckExport || m_Run.active(); }
    void benchmarkKey(SDL_Keycode key);
    void cancelBenchmark();
    void refreshAutomaticPage();
    bool needsTick() const { return m_Run.active() || m_TransientUntil != 0 || m_CheckActive || m_CheckExport || m_Revealed || m_HostFilesLoading || m_ScreenshotAt != 0 || m_ScreenshotSaveState != nullptr || m_GraphEnabled; }

    // Notifications normally use the shortcuts button's position. Bitrate
    // notifications can instead be anchored to the stream window.
    enum class TransientPlacement { AtButton, TopCenter, BottomRight };
    void showTransient(const std::string& message, unsigned int durationMs,
                       TransientPlacement placement = TransientPlacement::AtButton);

private:
    // The menu opens on the root page, which lists the other pages as categories
    enum Page {
        PageRoot,
        PageRemote,
        PageDisplays,
        PageVibelight,
        PageTools,
        PageCustom,
        PageClipboard,
        PageTyping,     // choose how pasted text is typed (reached from Vibelight controls)
        PageHostFiles,
        PageAutomatic,
        PageCount
    };

    enum Kind {
        KindHostKeys,   // press and release a chord on the remote PC
        KindHostText,   // type a string on the remote PC
        KindClient,     // one of Vibelight's own Ctrl+Alt+Shift+key actions
        KindOpenConfig, // open the custom shortcuts file in the default editor
        KindSecondWindow,    // open a second Vibelight window with the host's Remote Monitor
        KindCheckCancel, KindCheckScope, KindCheckOpen, KindCheckCopy,
        KindNetworkCheck, KindApplyNetworkLock, KindUnlockHostBitrate,
        KindConnectionCheck, // measure the stream for 10 seconds and suggest a bitrate
        KindPreviewBitrate, // display the user-chosen bitrate notification location
        KindPreviewIdlePrompt, // test the idle response window
        KindDownloadHostFile, // download newest file from host's shared folder
        KindBrowseHostFiles,
        KindRefreshHostFiles,
        KindHostFileItem,
        KindHostFilesNext,
        KindHostFilesPrevious,
        KindCancelTransfer,
        KindClipboard,  // type one of the recent local clipboard entries on the remote PC
        KindClipPush,   // copy this PC's clipboard text to the host's clipboard
        KindClipPull,   // copy the host's clipboard text to this PC's clipboard
        KindClearClips, // forget the clipboard history
        KindToggleClipHistory, // turn recording of the local clipboard history on/off (remembered)
        KindSetTyping,  // choose Unicode text (target 0) or key presses (target 1) for typing text
        KindScreenshot, // save the current stream picture as a PNG
        KindToggleGraph, // show/hide the small latency graph
        KindPage,       // opens another page of the menu (see Item::target)
        KindBack,       // returns to the root page
        KindInfo,       // non-clickable message (for example a config error)
        KindBenchmark, KindAutomaticToggle, KindAutomaticDelete, KindAutomaticExport,
        KindKeepMouseUnlocked // persistent desktop mouse override
    };

    struct Item {
        std::string label;
        std::string hint;
        Kind kind;
        std::vector<unsigned short> keys; // Windows VK codes for KindHostKeys
        std::string text;                 // for KindHostText
        int clientCombo;                  // SdlInputHandler::KeyCombo for KindClient
        bool dangerous;
        int column;
        SDL_Rect rect;
        bool pinned = false;
        int page = 0;   // which Page this item is shown on
        int target = 0; // for KindPage: the Page it opens
    };

    void buildItems();
    void addCustomItems();
    void rebuildItems();
    static QString configFilePath();
    static bool parseKeyCombo(const QString& combo, std::vector<unsigned short>& out);
    void layoutItems();
    bool addTopColumn(); // returns true if a Pinned & recent column was added
    void addCategoryRows(bool hasTopColumn);
    void goToPage(int page);
    static int parentPage(int page);
    bool currentTypeAsKeys() const;
    int itemsOnPage(int page) const;
    static std::string itemId(const Item& item);
    void togglePin(int index);
    void recordRecent(const Item& item);

    // Clipboard history (kept in memory only, never written to disk)
    void pollClipboard();
    void addClipboardColumn();

    // Screenshot of the stream (Windows)
    void captureScreenshot();

    // Small latency graph in its own click-through window (Windows)
    void toggleGraph();
    void updateGraphWindow();
    void destroyGraphWindow();
    void sampleGraph();
    void renderGraph();
    void startConnectionCheck(bool networkTest = false);
    void finishConnectionCheck();
    std::string elapsedString() const;
    void endTransient();
    void setExpanded(bool expanded);
    int headerHeight() const;        // the part of the window that toggles the menu / drags it
    void applyCollapsedSize();       // round button size, plus its shape
    void applyShape();               // round button / pill / plain rectangle (Windows)
    void savePosition() const;
    void close(bool refocusStream);
    void dismiss(bool refocusStream);
    void execute(const Item& item);
    int hitTest(int x, int y) const;
    void handleClick(int x, int y);

    void render();
    void drawText(SDL_Surface* dst, TTF_Font* font, const char* text, SDL_Color color,
                  int x, int y, bool rightAlign = false);
    void drawChevron(SDL_Surface* dst, int cx, int cy, bool up, Uint32 color);
    void drawArrow(SDL_Surface* dst, int cx, int cy, bool right, Uint32 color);
    void drawLogoButton(SDL_Surface* dst, bool hover);

    void showWithoutActivation();
    void overrideMinimizeOnFocusLoss(bool enable);

    void beginDrag(int localX, int localY);
    void updateDrag();
    void endDrag();

    SDL_Window* m_Parent;
    SdlInputHandler* m_Input;
    SDL_Window* m_Window;
    TTF_Font* m_Font;
    TTF_Font* m_SmallFont;
    // Bounded SDL-thread-only glyph cache. It stores rendered static labels
    // instead of rerasterizing them on every mouse-move/menu redraw.
    std::unordered_map<std::string, SDL_Surface*> m_TextCache;
    QByteArray m_FontData;
    bool m_TtfInitialized;

    std::vector<Item> m_Items;
    QStringList m_HostFiles;
    QString m_HostFileError;
    bool m_HostFilesLoading = false;
    int m_HostFilesPage = 0;
    std::string m_LastTransferProgress;
    unsigned int m_NextTransferRefresh = 0;
    std::vector<std::string> m_ColumnTitles;           // titles of the current page's columns
    std::vector<std::string> m_PageTitles[PageCount];  // column titles for every page
    int m_Page = 0;
    int m_NumColumns;
    std::vector<int> m_ColumnWidths; // each column is as wide as its longest label + hint
    std::vector<int> m_ColumnX;
    int m_ExpandedWidth;
    int m_ExpandedHeight;

    bool m_Expanded;
    bool m_Shown;
    bool m_Revealed; // Hidden until Ctrl+Alt+Shift+H only when "hide until hotkey" is on
    bool m_UserHidden = false; // the hotkey hid the button (default mode)
    bool m_AutoHide = false; // Settings: keep the button hidden until the hotkey is pressed
    int m_HoverIndex;
    bool m_HeaderHover;
    int m_ConfirmIndex;
    bool m_RecaptureOnClose;

    // Position of the menu window relative to the stream window's top-left.
    // Until the user drags the button it is docked at the top center.
    bool m_HasCustomPosition;
    int m_OffsetX;
    int m_OffsetY;

    // Drag state
    bool m_MouseDown;
    bool m_Dragging;
    int m_DownGlobalX, m_DownGlobalY;
    int m_GrabLocalX, m_GrabLocalY;

    // A short message shown in place of the button label ("Sent: Alt+Tab"). The button
    // is revealed just for the message when it was hidden before.
    unsigned int m_TransientUntil; // SDL tick deadline, 0 when no message is showing
    std::string m_TransientMessage;
    bool m_TransientOwnsReveal;
    TransientPlacement m_TransientPlacement = TransientPlacement::AtButton;
    bool m_SwallowEscUp;
    unsigned int m_ExpandedAt; // SDL tick when the menu last opened

    // Stream timer shown next to the button label
    unsigned int m_StartTicks;
    int m_LastTimerSecond;

    void tickBenchmark();
    void finishBenchmarkPhase();
    void saveBenchmark(const char* stoppedReason);
    vibelight::ThreePhase m_Run;
    QJsonObject m_RunMode, m_PhaseResult;
    QJsonArray m_Phases;
    QString m_RunUtc;
    vibelight::CheckCounters m_FirstCounters{};
    Uint32 m_PhaseStart = 0;
    bool m_PhaseValid = false;
    std::shared_ptr<vibelight::CheckExportState> m_PhaseWorker;

    // Connection check state
    std::shared_ptr<vibelight::CheckExportState> m_CheckExport;
    QString m_CheckReportPath;
    bool m_DashboardNetworkRequestChecked = false;
    bool m_NetworkTest = false;
    int m_NetworkRecommendation = 0;
    std::string m_NetworkResult;
    int m_CheckScope = 0; // unspecified, remote, LAN; explicit user choice.
    unsigned int m_CheckStartedAt = 0;
    bool m_CheckHaveStart = false;
    QJsonObject m_CheckContext;
    bool m_CheckActive;
    unsigned int m_CheckEndsAt;
    unsigned int m_CheckStartFrames;
    unsigned int m_CheckStartDropped;
    unsigned int m_CheckStartDecoded = 0;
    unsigned int m_CheckStartPacerDropped = 0;
    unsigned long long m_CheckStartDecodeUs = 0;
    std::string m_ConfigProblem;

    bool m_HintOverridden;
    char* m_SavedHint;

    // Host summary shown in the open menu's header ("PC name | 1920x1080@60 | HEVC")
    std::string m_HostInfo;

    // Clipboard history, newest first
    std::vector<std::string> m_ClipHistory;
    quint64 m_ClipSeenGeneration = 0;   // last local clipboard change added to the history
    // Off stops recording copies (passwords included) in the menu; remembered between streams
    bool m_ClipHistoryEnabled = true;

    // Screenshot scheduled for this SDL tick (0 = none), so the menu can get out of the picture
    unsigned int m_ScreenshotAt = 0;
    // Worker-owned screenshot saving state; never capture this/menu pointers in worker.
    std::shared_ptr<ScreenshotSaveState> m_ScreenshotSaveState;

    // Latency graph
    bool m_GraphEnabled = false;
    SDL_Window* m_GraphWindow = nullptr;
    bool m_GraphShown = false;
    unsigned int m_GraphHiddenUntil = 0;
    unsigned int m_GraphLastSample = 0;
    bool m_GraphHavePrev = false;
    unsigned int m_GraphPrevFrames = 0;
    unsigned int m_GraphPrevDropped = 0;
    std::vector<int> m_GraphRtt;
    std::vector<float> m_GraphDrop;
};
