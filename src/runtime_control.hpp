#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "keyboard_input.hpp"
#include "remote_control.hpp"

namespace vkPost
{
    class Config;

    uint64_t nowNs();

    std::string toLowerCopy(std::string text);

    // the effects option, or none for "none" and "off"
    std::vector<std::string> getConfiguredEffects(Config* config);

    // "cas, smaa" or "no effects"
    std::string effectList(const std::vector<std::string>& names);

    // a short on-screen summary: the effects in use, and what failed
    std::string chainSummary(const std::string& prefix, const std::vector<std::string>& names, const std::vector<std::string>& errors);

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

    // A key binding with edge detection: pressed() is true once per key press
    struct KeyAction
    {
        KeyBinding binding;
        bool       held = false;

        void set(const std::string& keys);

        // updates the state, returns true on the frame the key goes down
        bool pressed(const KeyboardState& keyboard);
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
        std::string                    presetRequest;
        uint64_t                       lastPublishNs = 0;
        bool                           publishNextFrame = false;
        uint64_t                       commandsDone     = 0; // in the state, so that the sender sees when it's current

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
        std::string           screenshotDir;
        float                 splitPosition = 0.5f;
        uint64_t              frameCount    = 0;
        std::vector<uint64_t> screenshotFrames; // automatic screenshots, e.g. for comparing presets in scripts

        void applyConfig(Config* config);

        // effects shown this frame: in hold mode holding the toggle key flips the state
        bool effectsActive() const;

        // the message to show this frame, empty for none
        std::string visibleMessage() const;

        // shows a message on screen (if enabled) and logs it
        void notify(const std::string& text, bool error = false);

        // the GPU times of one frame, in milliseconds per effect (names and times in the order of the chain); the text
        // is the average of half a second
        void addTimings(const std::vector<std::string>& names, const std::vector<double>& ms, uint64_t now);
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
        };

        // Every frame: the keys, the commands from outside and the config file. The caller reloads the config or
        // switches the preset (to takePresetRequest(), "" being the next one).
        Action update(Config* config);

        // the preset a command asked for ("" for the next one, as for the preset key), cleared
        std::string takePresetRequest();

        // a command from outside: toggle, on, off, split [on|off], timings [on|off], screenshot, reload, preset [name]
        void runCommand(const std::string& command, bool& reload, bool& preset);

        // what the folder's state file says: app, api, effects on/off, preset, presets, effects and the number of commands
        // done ("key=value" lines)
        std::string stateText(Config* config) const;

        // messages about screenshots written meanwhile
        void reportScreenshots();
    };
} // namespace vkPost
