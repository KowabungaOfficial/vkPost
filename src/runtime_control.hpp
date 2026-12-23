#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "keyboard_input.hpp"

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
        uint64_t      lastConfigCheckNs = 0;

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

        // The first frame: the state at launch, and a message about the effects that failed to load (the most common
        // "vkPost does nothing" problem) or, with osdOnLaunch, the effects in use
        void start(Config* config, const std::vector<std::string>& effectErrors);

        enum class Action
        {
            None,
            Reload,
            NextPreset,
        };

        // Every frame: the keys and the config file. The caller reloads the config or switches the preset.
        Action update(Config* config);

        // messages about screenshots written meanwhile
        void reportScreenshots();
    };
} // namespace vkPost
