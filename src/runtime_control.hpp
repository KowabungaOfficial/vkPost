#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "frame_limiter.hpp"
#include "keyboard_input.hpp"
#include "performance_mode.hpp"
#include "gamepad_input.hpp"
#include "remote_control.hpp"
#include "screenshot.hpp"
#include "settings.hpp"

namespace vkPost
{
    class Config;

    uint64_t nowNs();

    std::string toLowerCopy(std::string text);

    // the effects option, or none for "none" and "off"
    std::vector<std::string> getConfiguredEffects(Config* config);

    // "cas, smaa" or "no effects"
    std::string effectList(const std::vector<std::string>& names);

    // a short on-screen summary: the effects in use, what failed, and what is wrong in the config (the first few)
    std::string chainSummary(const std::string& prefix, const std::vector<std::string>& names, const std::vector<std::string>& errors,
                             const std::vector<std::string>& problems = {});

    // bypass = on, or the application is in bypassApps
    bool isBypassed(Config* config);

    // Activates the next preset ([sections] of the config), after the last one the settings outside of them again.
    // Returns the new preset ("" for the default), nothing when the config has no presets.
    std::optional<std::string> switchToNextPreset(Config* config);

    // text from outside (commands) for the log and the screen: other bytes than printable ASCII become "?", and longer
    // text is cut off with "..."
    std::string printableText(const std::string& text, size_t maxLength);

    struct PresetSwitch
    {
        bool        switched = false;
        std::string preset; // the new one, "" for the settings outside of the presets
        std::string error;  // why not
    };

    // Activates a preset: "" or "next" the next one (like switchToNextPreset), "previous" the one before, "default" the
    // settings outside of the presets, else the preset of that name
    PresetSwitch switchPreset(Config* config, const std::string& request);

    // A key binding, and a controller button combination for the same action, with edge detection: pressed() is true
    // once per press
    struct KeyAction
    {
        KeyBinding     binding;
        GamepadBinding pad;
        // combinations of other actions with these keys and more: F10 isn't pressed when Control_L+F10 is
        std::vector<KeyBinding>     longer;
        std::vector<GamepadBinding> longerPads;
        bool           held = false;
        uint64_t       downSinceNs = 0; // for repeated()
        uint64_t       lastRepeatNs = 0;

        void set(const std::string& keys, const std::string& buttons = "");

        // updates the state, returns true on the frame the key (or the buttons) go down
        bool pressed(const KeyboardState& keyboard, const GamepadState& gamepad);
        // like pressed(), and again and again while held (after half a second, 14 times a second)
        bool repeated(const KeyboardState& keyboard, const GamepadState& gamepad, uint64_t now);
    };

    // State for runtime control, the same for Vulkan and OpenGL: keys, presets, on-screen messages and reloading when
    // the config file changes
    struct RuntimeControl
    {
        bool          initialized         = false;
        bool          effectsEnabled      = true;
        bool          holdToToggle        = false; // effects are toggled only while the toggle key is held
        bool          autoReload          = true;
        bool          splitView           = false;
        bool          screenshotRequested = false;
        KeyboardState keyboard;
        GamepadState  gamepad;
        KeyAction     toggleKey;
        KeyAction     reloadKey;
        KeyAction     presetKey;
        KeyAction     screenshotKey;
        KeyAction     splitKey;
        KeyAction     timingsKey;
        uint64_t      lastConfigCheckNs = 0;

        // control from outside (`vkpost toggle`, the Steam Deck plugin): the API of this runtime ("vulkan" or "opengl"),
        // set before start(), the folder of the commands (remoteControl = on), the preset a command asked for
        std::string                    api = "vulkan";
        bool                           remoteEnabled = true;
        std::unique_ptr<RemoteControl> remote;
        // the program ends: the folder of the commands goes, the game gets its input back
        void end();
        pid_t process = 0; // the one that draws: a child that the game forks ends, too, with a copy of all this
        bool ended = false;
        std::string                    presetRequest;
        uint64_t                       lastPublishNs = 0;
        bool                           publishNextFrame = false;
        uint64_t                       commandsDone     = 0; // in the state, so that the sender sees when it's current
        bool                           inCommands       = false; // while commands are carried out
        std::string                    commandErrors;            // what was wrong with the last ones, in the state for the sender

        // the GPU time of each effect, on screen below the messages (showTimings, timingsKey)
        bool        showTimings = false;
        // showTimings as the config had it at the last reload: a reload sets the times only when that changed, so a
        // reload (an edit of another option, another preset) doesn't take away times turned on with the key
        int         configShowTimings = -1;
        std::string timingsText;               // what is shown, updated twice a second
        std::string timingsUnavailable;        // why there are no times, shown instead
        std::vector<std::string> timingNames;  // the effects of the times being added up
        std::vector<double>      timingSumsMs; // per effect
        uint32_t                 timingSamples   = 0;
        uint64_t                 timingWindowNs  = 0; // start of the half second being added up
        bool                     timingsLogged   = false;

        // on-screen messages
        bool        osdEnabled    = true;
        uint64_t    osdDurationNs = 2500000000;
        std::string osdPosition   = "top-left";
        uint32_t    osdScale      = 0;
        std::string message;
        uint64_t    messageUntilNs = 0;

        bool                  screenshotOriginal = false;
        bool                  screenshotHdr      = true; // HDR frames also as HDR files
        bool                  screenshotHdrAvif  = true; // as AVIF (screenshotHdrFormat), else PNG
        bool                  screenshotClipboard = false; // the screenshot's PNG into the clipboard
        // how the screenshot (or the original, without effects) is written
        ScreenshotWriter::Options screenshotOptions(bool original) const;
        std::string           screenshotDir;
        float                 splitPosition = 0.5f;
        uint64_t              frameCount    = 0;
        std::vector<uint64_t> screenshotFrames; // automatic screenshots, e.g. for comparing presets in scripts

        // fpsLimit, fpsLimitMethod, fpsLimitBackground: the present calls wait with limiter.wait()
        FrameLimiter limiter;
        // The game's X window, or another thing of its connection (an OpenGL drawable), 0: unknown. To see whether the game is
        // in the background, by the thread that waits.
        std::atomic<uint32_t> focusWindow{0};
        // performanceTarget, performanceKeep: effects are left out while the game is too slow (the runtime does what
        // performance.paused() says)
        PerformanceMode performance;
        // the effects the runtime built, for the performance mode
        void setPerformanceChain(Config* config, const std::vector<std::string>& effects);
        // every frame: what performance.paused() says may be something else then
        void updatePerformance(uint64_t now);
        // low latency mode: how many frames the game may have on the GPU before it starts the next one (0: the
        // driver's way)
        int maxFrameLatency = 0;
        // the HDR calibration's test pattern instead of the game (HDR swapchains): 0 off, 1 peak brightness, 2 paper
        // white; the screen's brightness it shows (hdrScreenPeak, hdrScreenPaperWhite)
        int   hdrCalibration      = 0;
        float hdrScreenPeak       = 1000.0f;
        float hdrScreenPaperWhite = 200.0f;

        void applyConfig(Config* config);
        // the options of generalSettings(), applied right away (no effect is rebuilt)
        void applyGeneralOptions(Config* config);

        // effects shown this frame: in hold mode holding the toggle key flips the state
        bool effectsActive() const;

        // the message to show this frame, empty for none
        std::string visibleMessage() const;

        // shows a message on screen (if enabled) and logs it
        void notify(const std::string& text, bool error = false);

        // the GPU times of one frame, in milliseconds per effect (names and times in the order of the chain); the text
        // is the average of half a second
        void addTimings(const std::vector<std::string>& names, const std::vector<double>& ms, uint64_t now);
        // whether the GPU times are needed: they are shown, or the performance mode decides with them
        bool wantsTimings() const
        {
            return showTimings || performance.on();
        }
        // the text of averaged times, e.g. "GPU time\ncas     0.12 ms\ntotal   0.12 ms"
        static std::string formatTimings(const std::vector<std::string>& names, const std::vector<double>& ms);

        // The first frame: the state at launch, and a message about the effects that failed to load (the most common
        // "vkPost does nothing" problem) or, with osdOnLaunch, the effects in use
        void start(Config* config, const std::vector<std::string>& effectErrors);

        enum class Action
        {
            None,
            Reload,
            NextPreset,
            Apply, // settings changed (menu, `vkpost set`): rebuild the effects takeRebuild() names, without reading the files
        };

        // Every frame: the keys, the commands from outside and the config file. The caller reloads the config or
        // switches the preset (to takePresetRequest(), "" being the next one).
        Action update(Config* config);

        // the preset a command asked for ("" for the next one, as for the preset key), cleared
        std::string takePresetRequest();

        // a command from outside: toggle, on, off, split [on|off], timings [on|off], screenshot, reload, preset [name],
        // and with the config: set KEY=VALUE..., unset KEY..., reset, save, menu [on|off]
        void runCommand(const std::string& command, bool& reload, bool& preset, Config* config = nullptr);

        // ---- settings of the effects in use: the settings menu and `vkpost set`
        std::vector<Setting> settings;         // set by the runtime after it built the effects (setSettings)
        bool                 menuOpen      = false;
        size_t               menuSelection = 0; // a row: a component of a setting
        // the menu's own rows above the settings: the effects in use (move, remove) and one to add an effect
        std::vector<Setting>     menuRows;       // those rows and then the settings, as the menu shows them
        size_t                   chainRows = 0;  // how many of menuRows are the effects' rows (with the add row)
        std::vector<std::string> addCandidates;  // the built-in effects and the installed ReShade shaders
        size_t                   addCandidate = 0;
        uint64_t                 addCandidatesNs = 0;
        // after a change of the chain the selection follows the row it was on (an effect, -2 the add row) until the
        // effects were built again and their settings changed the rows
        int                      chainFollow      = -1;
        bool                     chainFollowWaits = false;
        KeyAction            menuKey, menuUp, menuDown, menuLeft, menuRight, menuPageUp, menuPageDown, menuDefault, menuSave;
        KeyBinding           shiftLeft, shiftRight;
        std::string          menuDisplay;       // the menu's text this frame
        std::vector<int>     menuLineRows;      // the row of each of its lines (settingsMenuText)
        // the game's window, for the mouse: its X11 window (0: unknown) and the size of the image the menu is drawn on
        uint32_t     windowId     = 0;
        uint32_t     windowWidth  = 0;
        uint32_t     windowHeight = 0;
        PointerState pointer;               // this frame's, while the menu is open
        bool         pointerPolled = false; // since the menu opened
        bool         menuBlocksGame = true;  // the menu's keys, clicks and controller buttons don't reach the game
        bool         inputHeld      = false; // they don't now
        // settings that count from the next start of the game on: as they were when it started, and the last one that was said so for
        struct NextStart
        {
            std::string atStart, told;
        };
        std::map<std::string, NextStart> nextStart;
        std::atomic<bool> hadFocus{false}; // the game had the focus (inBackground)
        // the game gets its input again: the menu is closed, or no window is left
        void releaseInput();
        // the same after a crash, from any state: no locks, no memory
        static void dropInput();
        // tests: the mouse of the next update(), instead of X11's or Wayland's
        bool         pointerInjected = false;
        // the window of this frame (a runtime calls it before update())
        void setWindow(uint32_t x11Window, uint32_t width, uint32_t height);
        // whether another program has the keyboard focus (false until the game had it once, and if that can't be seen)
        bool inBackground();
        std::string          menuStatus;        // a line under the menu
        std::map<std::string, std::string> unchangedValues; // a changed setting's value before its first change
        uint64_t             menuStatusUntilNs = 0;
        // the first corner of an area drawn with the mouse for the hud effect (hudShow = on), in parts of the picture
        struct
        {
            bool   set = false, except = false;
            double x = 0.0, y = 0.0;
        } areaCorner;
        std::string          lastSettingsText;  // the remote control's settings file
        // changes waiting to be applied: the effects to rebuild (all of them if rebuildAll)
        std::vector<std::string> rebuildEffects;
        bool                     rebuildAll      = false;
        uint64_t                 firstPendingNs  = 0;
        uint64_t                 lastChangeNs    = 0;

        void setSettings(std::vector<Setting> newSettings);

        // settings of the config that do nothing: names that are none, values they can't have (setting_check.hpp), but not the
        // settings of the shaders in use
        std::vector<std::string> configProblems(Config* config) const;
        // the effects of the changes to apply, cleared; all of them if the result is empty and all is true
        std::vector<std::string> takeRebuild(bool& all);
        // a setting's new value goes into the config's overrides, and its effect is rebuilt soon
        void changeSetting(Config* config, const Setting& setting);
        // the overrides into the config file; false if it couldn't be written
        bool saveSettings(Config* config);
        void menuMessage(const std::string& text);

        // what the folder's state file says: app, api, effects on/off, preset, presets, effects and the number of commands
        // done ("key=value" lines)
        std::string stateText(Config* config) const;

        // messages about screenshots written meanwhile
        void reportScreenshots();

    private:
        void handleMenu(Config* config, uint64_t now);
        void addEffect(Config* config, const std::string& candidate); // a name or the file name of a shader
        void hudAreaClick(Config* config); // a click next to the menu, for the hud effect's areas
        // with the menu open, every frame: the game doesn't get its input
        void holdInput();
        // the effects of the config ("effects", with changes not saved yet)
        std::vector<std::string> chainEffects(Config* config) const;
        // makes the menu's rows: the effects in use, the add row, the settings
        void buildMenuRows(Config* config, uint64_t now);
        // the chain changed in the menu: a change like `vkpost set effects=...`, the effects are built again
        void setChain(Config* config, const std::vector<std::string>& effects, const std::string& message);
        void queueRebuild(const std::string& effect, uint64_t now);
    };
} // namespace vkPost
