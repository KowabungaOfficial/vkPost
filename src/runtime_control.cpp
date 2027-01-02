#include "runtime_control.hpp"

#include <filesystem>

#include <sstream>

#include <cstdio>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <locale>

#include <unistd.h>

#include "config.hpp"
#include "config_paths.hpp"
#include "effect_params.hpp"
#include "pixels.hpp"
#include "logger.hpp"
#include "number_text.hpp"
#include "reshade_common.hpp"
#include "screenshot.hpp"
#include "setting_check.hpp"
#include "translations.hpp"
#if VKPOST_XCB
#include "x11_client.hpp"
#endif
#if VKPOST_WAYLAND
#include "keyboard_input_wayland.hpp"
#endif

namespace vkPost
{
    uint64_t nowNs()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::string toLowerCopy(std::string text)
    {
        text = lowerCase(text);
        return text;
    }

    std::vector<std::string> getConfiguredEffects(Config* config)
    {
        std::vector<std::string> effectStrings = config->getOption<std::vector<std::string>>("effects", {"cas"});
        if (effectStrings.size() == 1 && (toLowerCopy(effectStrings[0]) == "none" || toLowerCopy(effectStrings[0]) == "off"))
        {
            effectStrings.clear();
        }
        // effects set to a ReShade preset become the preset's techniques
        return expandReshadePresets(config, effectStrings);
    }

    std::string effectList(const std::vector<std::string>& names)
    {
        if (names.empty())
            return tr("no effects");
        std::string list;
        for (const auto& name : names)
        {
            list += (list.empty() ? "" : ", ") + name;
        }
        return list;
    }

    namespace
    {
        // the first of them, each on a line
        std::string problemLines(const std::vector<std::string>& problems)
        {
            std::string  text;
            const size_t most = 4;
            for (size_t i = 0; i < problems.size() && i < most; i++)
                text += "\n" + printableText(problems[i], 160);
            if (problems.size() > most)
                text += "\n... (" + std::to_string(problems.size() - most) + " more: vkpost doctor)";
            return text;
        }
    } // namespace

    std::string chainSummary(const std::string& prefix, const std::vector<std::string>& names, const std::vector<std::string>& errors,
                             const std::vector<std::string>& problems)
    {
        std::string text = prefix + effectList(names);
        for (const auto& error : errors)
        {
            text += "\nfailed: " + error;
        }
        return text + problemLines(problems);
    }

    std::vector<std::string> RuntimeControl::configProblems(Config* config) const
    {
        std::vector<std::string> problems;
        for (const auto& [key, value] : config->activeOptions())
        {
            // (upscale, supersampling and frameGeneration say so themselves when they are used)
            if (key == "upscale" || key == "supersampling" || key == "frameGeneration")
                continue;
            const std::string uniform = "." + key;
            if (std::any_of(settings.begin(), settings.end(), [&](const Setting& s) {
                    return s.key.size() > uniform.size() && s.key.compare(s.key.size() - uniform.size(), uniform.size(), uniform) == 0;
                }))
                continue;
            if (std::string problem = settingProblem(config, key, value); !problem.empty())
                problems.push_back(std::move(problem));
        }
        return problems;
    }

    bool isBypassed(Config* config)
    {
        if (config->getOption<bool>("bypass", false))
        {
            return true;
        }
        for (const auto& app : config->getOption<std::vector<std::string>>("bypassApps", {}))
        {
            // (a Windows game is called by its program's name without .exe)
            const std::string lower = toLowerCopy(app);
            const std::string name  = toLowerCopy(config->getAppName());
            if (lower == name || lower == name + ".exe")
            {
                return true;
            }
        }
        return false;
    }

    std::optional<std::string> switchToNextPreset(Config* config)
    {
        const auto& presets = config->getPresetNames();
        if (presets.empty())
        {
            return std::nullopt;
        }
        std::string current = config->getActivePreset();
        auto        it      = std::find(presets.begin(), presets.end(), current);
        std::string next    = current.empty() ? presets.front() : (it == presets.end() || it + 1 == presets.end() ? "" : *(it + 1));
        config->setActivePreset(next);
        return next;
    }

    std::string printableText(const std::string& text, size_t maxLength)
    {
        std::string printable;
        for (unsigned char c : text.substr(0, maxLength))
            printable += c >= 0x20 && c < 0x7F ? char(c) : '?';
        if (text.size() > maxLength)
            printable += "...";
        return printable;
    }

    namespace
    {
        // why there's nothing to switch to, "" if there is
        std::string presetProblem(Config* config, const std::string& request)
        {
            const auto& presets = config->getPresetNames();
            if (presets.empty())
                return "no presets: add [name] sections to the config";
            const std::string lower = toLowerCopy(request);
            for (const char* word : {"", "next", "previous", "prev", "default"})
                if (lower == word)
                    return {};
            return std::find(presets.begin(), presets.end(), request) != presets.end() ? std::string() : "no preset " + printableText(request, 80);
        }
    } // namespace

    PresetSwitch switchPreset(Config* config, const std::string& request)
    {
        PresetSwitch result;
        const auto&  presets = config->getPresetNames();
        const std::string name = request;
        const std::string lower = toLowerCopy(name);
        result.error = presetProblem(config, request);
        if (!result.error.empty())
            return result;
        const std::string current = config->getActivePreset();
        auto              it      = std::find(presets.begin(), presets.end(), current);
        std::string       next;
        if (lower.empty() || lower == "next")
        {
            next = current.empty() ? presets.front() : (it == presets.end() || it + 1 == presets.end() ? "" : *(it + 1));
        }
        else if (lower == "previous" || lower == "prev")
        {
            next = current.empty() ? presets.back() : (it == presets.end() || it == presets.begin() ? "" : *(it - 1));
        }
        else if (lower == "default")
        {
            next = "";
        }
        else
        {
            next = name;
        }
        config->setActivePreset(next);
        result.switched = true;
        result.preset   = next;
        return result;
    }

    void KeyAction::set(const std::string& keys, const std::string& buttons)
    {
        binding = parseKeyBinding(keys);
        const std::string none = toLowerCopy(buttons);
        pad = none.empty() || none == "none" || none == "off" ? GamepadBinding{} : parseGamepadBinding(buttons);
    }

    bool KeyAction::pressed(const KeyboardState& keyboard, const GamepadState& gamepad)
    {
        const bool keys    = binding.valid() && keyboard.isPressed(binding);
        const bool buttons = pad.valid() && gamepad.isPressed(pad);
        const bool pressed = (keys || buttons) && !held;
        held               = keys || buttons;
        if (!pressed)
            return false;
        const bool otherKeys    = keys && std::any_of(longer.begin(), longer.end(), [&](const KeyBinding& other) { return keyboard.isPressed(other); });
        const bool otherButtons = buttons && std::any_of(longerPads.begin(), longerPads.end(), [&](const GamepadBinding& other) { return gamepad.isPressed(other); });
        return !otherKeys && !otherButtons;
    }

    bool KeyAction::repeated(const KeyboardState& keyboard, const GamepadState& gamepad, uint64_t now)
    {
        if (pressed(keyboard, gamepad))
        {
            downSinceNs  = now;
            lastRepeatNs = now;
            return true;
        }
        if (held && now - downSinceNs > 500000000 && now - lastRepeatNs > 70000000)
        {
            lastRepeatNs = now;
            return true;
        }
        return false;
    }

    void RuntimeControl::applyConfig(Config* config)
    {
        setLanguage(config->getOption<std::string>("language", "auto"));
        // controller buttons for the same actions (toggleButton = Back+RB, ...)
        auto button = [&](const char* option) { return config->getOption<std::string>(option, ""); };
        toggleKey.set(config->getOption<std::string>("toggleKey", "Home"), button("toggleButton"));
        reloadKey.set(config->getOption<std::string>("reloadKey", ""), button("reloadButton"));
        presetKey.set(config->getOption<std::string>("presetKey", ""), button("presetButton"));
        screenshotKey.set(config->getOption<std::string>("screenshotKey", ""), button("screenshotButton"));
        splitKey.set(config->getOption<std::string>("splitKey", ""), button("splitButton"));
        timingsKey.set(config->getOption<std::string>("timingsKey", ""), button("timingsButton"));
        menuKey.set(config->getOption<std::string>("menuKey", "End"), button("menuButton"));
        // A key that somebody chose for an action is that action's: the keys that toggle the effects and open the menu unless
        // the config has others (Home and End) give way. Two actions with the same key of the config's both happen.
        const std::pair<KeyAction*, const char*> actions[] = {{&toggleKey, "toggleKey"}, {&menuKey, "menuKey"}, {&reloadKey, "reloadKey"}, {&presetKey, "presetKey"},
                                                              {&screenshotKey, "screenshotKey"}, {&splitKey, "splitKey"}, {&timingsKey, "timingsKey"}};
        for (const auto& [action, name] : actions)
        {
            for (const auto& [other, otherName] : actions)
            {
                if (action == other || !action->binding.valid() || action->binding.keySyms != other->binding.keySyms)
                    continue;
                if ((action == &toggleKey || action == &menuKey) && !config->hasOption(name))
                {
                    Logger::info(std::string(otherName) + " is " + other->binding.name + ": " + name + " has no key, set another one to have it");
                    action->binding = {};
                }
                else if (action < other && config->hasOption(name) && config->hasOption(otherName))
                    Logger::warn(std::string(name) + " and " + otherName + " are the same key, " + action->binding.name);
            }
        }
        for (const auto& [action, name] : actions)
        {
            action->longer.clear();
            action->longerPads.clear();
            for (const auto& [other, otherName] : actions)
            {
                if (action->binding.isPartOf(other->binding))
                    action->longer.push_back(other->binding);
                if (action->pad.isPartOf(other->pad))
                    action->longerPads.push_back(other->pad);
            }
        }
        // the menu with a controller: the D-pad, LB and RB for the effects, Y back to the default, Start saves
        menuUp.set("Up", "DpadUp");
        menuDown.set("Down", "DpadDown");
        menuLeft.set("Left", "DpadLeft");
        menuRight.set("Right", "DpadRight");
        menuPageUp.set("Prior", "LB");
        menuPageDown.set("Next", "RB");
        menuDefault.set("BackSpace", "Y");
        menuSave.set("Return", "Start");
        // controllers are read only when a button is set for something
        gamepad.enable(toggleKey.pad.valid() || reloadKey.pad.valid() || presetKey.pad.valid() || timingsKey.pad.valid()
                       || screenshotKey.pad.valid() || splitKey.pad.valid() || menuKey.pad.valid());
        menuBlocksGame = config->getOption<bool>("menuBlocksGame", true);
        shiftLeft  = parseKeyBinding("Shift_L");
        shiftRight = parseKeyBinding("Shift_R");
        const bool configured = config->getOption<bool>("showTimings", false);
        if (configShowTimings != int(configured))
            showTimings = configured;
        configShowTimings = int(configured);
        remoteEnabled = config->getOption<bool>("remoteControl", true);
        if (!remoteEnabled)
            remote.reset();
        autoReload   = config->getOption<bool>("reloadOnConfigChange", true);
        holdToToggle = toLowerCopy(config->getOption<std::string>("toggleMode", "press")) == "hold";

        osdEnabled    = config->getOption<bool>("osd", true);
        osdDurationNs = uint64_t(std::clamp(config->getOption<float>("osdDuration", 2.5f), 0.1f, 60.0f) * 1e9);
        osdPosition   = toLowerCopy(config->getOption<std::string>("osdPosition", "top-left"));
        osdScale      = uint32_t(std::clamp(config->getOption<int32_t>("osdScale", 0), 0, 16));

        screenshotOriginal = config->getOption<bool>("screenshotOriginal", false);
        screenshotHdr      = config->getOption<bool>("screenshotHdr", true);
        screenshotHdrAvif  = toLowerCopy(config->getOption<std::string>("screenshotHdrFormat", "avif")) != "png";
        screenshotClipboard = config->getOption<bool>("screenshotClipboard", false);
        screenshotDir      = config->getOption<std::string>("screenshotDir", "");
        if (screenshotDir.empty())
        {
            screenshotDir = getDefaultScreenshotDirectory();
        }
        else if (screenshotDir[0] == '~')
        {
            const char* home = std::getenv("HOME");
            screenshotDir    = std::string(home ? home : "") + screenshotDir.substr(1);
        }
        splitPosition = std::clamp(config->getOption<float>("splitPosition", 0.5f), 0.0f, 1.0f);

        applyGeneralOptions(config);

        screenshotFrames.clear();
        for (const auto& frame : config->getOption<std::vector<std::string>>("screenshotAtFrame", {}))
        {
            try
            {
                screenshotFrames.push_back(std::stoull(frame));
            }
            catch (...)
            {
                Logger::warn("invalid frame number in screenshotAtFrame: " + frame);
            }
        }
    }

    bool RuntimeControl::effectsActive() const
    {
        return holdToToggle && toggleKey.held ? !effectsEnabled : effectsEnabled;
    }

    std::string RuntimeControl::visibleMessage() const
    {
        std::string text = osdEnabled && messageUntilNs > nowNs() ? message : std::string();
        if (menuOpen)
        {
            // the menu is shown also with osd = off, it was asked for; messages under it
            text = menuDisplay + (messageUntilNs > nowNs() && !message.empty() ? "\n\n" + message : std::string());
        }
        if (showTimings)
        {
            const std::string& times = timingsText.empty() ? timingsUnavailable : timingsText;
            if (!times.empty())
                text += (text.empty() ? "" : "\n\n") + withoutMarkup(times);
        }
        return text;
    }

    std::string RuntimeControl::formatTimings(const std::vector<std::string>& names, const std::vector<double>& ms)
    {
        size_t width = 5; // "total"
        for (const auto& name : names)
            width = std::max(width, std::min<size_t>(name.size(), 24));
        auto line = [&](std::string name, double value) {
            if (name.size() > 24)
                name = name.substr(0, 23) + "~";
            const std::string number = numberText(value, 2, std::ios_base::fixed);
            return name + std::string(width + 1 - name.size() + (number.size() < 6 ? 6 - number.size() : 0), ' ') + number + " ms";
        };
        std::string text  = "GPU time";
        double      total = 0.0;
        for (size_t i = 0; i < names.size() && i < ms.size(); i++)
        {
            text += "\n" + line(names[i], ms[i]);
            total += ms[i];
        }
        return text + "\n" + line("total", total);
    }

    void RuntimeControl::setPerformanceChain(Config* config, const std::vector<std::string>& effects)
    {
        std::vector<std::string> kinds;
        for (const auto& effect : effects)
            kinds.push_back(builtinEffectName(config, effect));
        performance.setChain(effects, kinds);
    }

    void RuntimeControl::updatePerformance(uint64_t now)
    {
        if (!performance.on() || !effectsActive())
            return;
        // (the background's frame rate is the limiter's)
        if (limiter.background())
        {
            performance.pause();
            return;
        }
        performance.frame(now);
        bool show = false;
        if (const std::string text = performance.takeMessage(show); !text.empty())
        {
            const std::string line = tr("performance mode") + ": " + text;
            if (show)
                notify(line);
            else
                Logger::info(line);
        }
    }

    void RuntimeControl::addTimings(const std::vector<std::string>& effects, const std::vector<double>& ms, uint64_t now)
    {
        performance.addTimes(ms);
        if (performance.on() && !showTimings)
            return; // measured for the performance mode only
        // the effects that are left out now say so
        std::vector<std::string> names = effects;
        for (size_t i = 0; performance.on() && i < names.size() && i < performance.paused().size(); i++)
            if (performance.paused()[i])
                names[i] += " (off)";
        if (names != timingNames || ms.size() != timingSumsMs.size())
        {
            // another chain: start over
            timingNames    = names;
            timingSumsMs.assign(ms.size(), 0.0);
            timingSamples  = 0;
            timingWindowNs = now;
        }
        for (size_t i = 0; i < ms.size(); i++)
            timingSumsMs[i] += ms[i];
        timingSamples++;
        // the first frame's times right away, then the averages of half a second
        if (timingsText.empty() || now - timingWindowNs >= 500000000ull)
        {
            std::vector<double> average(timingSumsMs.size());
            for (size_t i = 0; i < average.size(); i++)
                average[i] = timingSumsMs[i] / timingSamples;
            timingsText = formatTimings(timingNames, average);
            if (!timingsLogged)
            {
                Logger::info(timingsText);
                timingsLogged = true;
            }
            else
            {
                Logger::debug(timingsText);
            }
            timingSumsMs.assign(timingSumsMs.size(), 0.0);
            timingSamples  = 0;
            timingWindowNs = now;
        }
    }

    void RuntimeControl::notify(const std::string& text, bool error)
    {
        if (error)
            Logger::err(text);
        else
            Logger::info(text);
        if (error && inCommands)
            commandErrors += (commandErrors.empty() ? "" : "; ") + printableText(text, 300);
        message        = withoutMarkup(text); // file names and settings from outside can't change how it looks
        messageUntilNs = nowNs() + osdDurationNs * (error ? 2 : 1);
    }

    void RuntimeControl::start(Config* config, const std::vector<std::string>& effectErrors)
    {
        initialized    = true;
        effectsEnabled = config->getOption<bool>("enableOnLaunch", true);
        splitView      = config->getOption<bool>("splitViewOnLaunch", false);
        applyConfig(config);
        lastConfigCheckNs = nowNs();

        const std::vector<std::string> problems = configProblems(config);
        if (!effectErrors.empty() || !problems.empty())
        {
            std::string text = effectErrors.empty() ? "vkPost: settings that do nothing" : "vkPost: some effects could not be loaded";
            for (const auto& error : effectErrors)
                text += "\nfailed: " + error;
            notify(text + problemLines(problems), true);
        }
        else if (config->getOption<bool>("osdOnLaunch", false))
        {
            notify("vkPost " VKPOST_VERSION ": " + effectList(getConfiguredEffects(config)));
        }
    }

    RuntimeControl::Action RuntimeControl::update(Config* config)
    {
        process = getpid();
        keyboard.update();
        gamepad.update();

        if (toggleKey.pressed(keyboard, gamepad) && !holdToToggle)
        {
            effectsEnabled = !effectsEnabled;
            notify(tr(effectsEnabled ? "effects on" : "effects off"));
        }

        if (splitKey.pressed(keyboard, gamepad))
        {
            splitView = !splitView;
            notify(tr(splitView ? "before/after view on" : "before/after view off"));
        }

        if (timingsKey.pressed(keyboard, gamepad))
        {
            showTimings = !showTimings;
            timingsText.clear(); // the next times, not those of when they were last shown
            timingNames.clear();
            notify(tr(showTimings ? "GPU times on" : "GPU times off"));
        }

        frameCount++;
        if (screenshotKey.pressed(keyboard, gamepad) || std::find(screenshotFrames.begin(), screenshotFrames.end(), frameCount) != screenshotFrames.end())
        {
            screenshotRequested = true;
        }

        bool preset = presetKey.pressed(keyboard, gamepad);
        bool reload = reloadKey.pressed(keyboard, gamepad);

        const uint64_t frameNow = nowNs();
        if (menuKey.pressed(keyboard, gamepad))
        {
            menuOpen = !menuOpen;
            Logger::info(menuOpen ? "settings menu opened" : "settings menu closed");
            // the HDR calibration's pattern goes away with the menu
            if (!menuOpen && config->removeOverride("hdrCalibration"))
            {
                applyGeneralOptions(config);
                for (auto& s : settings)
                    if (s.key == "hdrCalibration")
                        s.values = s.defaults;
            }
        }
        if (menuOpen)
        {
            // the mouse: a native Wayland game's, else the X11 window's (also XWayland)
            const bool   injected = pointerInjected;
            PointerState state    = injected ? pointer : PointerState();
            bool         polled   = injected;
            pointerInjected       = false;
#if VKPOST_WAYLAND
            if (!injected)
                polled = pollWaylandPointer(state, windowWidth, windowHeight);
#endif
#if VKPOST_XCB
            if (!injected && !state.inside)
            {
                PointerState x11State;
                if (x11::pollPointer(windowId, windowWidth, windowHeight, x11State))
                {
                    polled = true;
                    if (x11State.inside)
                        state = x11State;
                }
            }
#endif
            pointer       = state;
            pointerPolled = pointerPolled || polled;
            holdInput();
            handleMenu(config, frameNow);
        }
        else if (pointerPolled)
        {
            pointerPolled = false;
            pointer       = PointerState();
#if VKPOST_XCB
            x11::stopPointer();
#endif
        }

        if (!menuOpen)
            releaseInput();

        // commands from outside, and what this process shows for them
        if (remoteEnabled && !ended)
        {
            const uint64_t now = nowNs();
            if (!remote)
                remote = std::make_unique<RemoteControl>(api);
            const std::vector<std::string> commands = remote->poll(now);
            if (!commands.empty())
                commandErrors.clear();
            inCommands = true;
            for (const auto& command : commands)
                runCommand(command, reload, preset, config);
            inCommands = false;
            commandsDone += commands.size();
            // a preset switch or reload happens after this returns, so the state after commands goes out next frame
            if (commands.empty() && (publishNextFrame || now - lastPublishNs > 100000000))
            {
                lastPublishNs = now;
                remote->publish(stateText(config));
                const std::string text = settingsText(settings);
                if (text != lastSettingsText && remote->publishFile("settings", text))
                    lastSettingsText = text;
            }
            publishNextFrame = !commands.empty();
        }

        if (!reload && autoReload)
        {
            uint64_t now = nowNs();
            // checking the files costs a few stat() calls, twice a second is plenty
            if (now - lastConfigCheckNs > 500000000)
            {
                lastConfigCheckNs = now;
                config->lastChangedFile.clear();
                if (config->fileChanged())
                {
                    Logger::info(config->lastChangedFile.empty() ? std::string("config file changed") : "file changed: " + config->lastChangedFile);
                    reload = true;
                }
            }
        }

        if (menuOpen)
        {
            std::vector<std::string> changed;
            for (const auto& [key, value] : config->getOverrides())
                changed.push_back(key);
            const std::string preset = config->getActivePreset();
            std::string       title  = tr("vkPost settings") + (preset.empty() ? std::string() : " [" + preset + "]");
            if (!changed.empty())
                title += " (" + tr("%1 not saved", {std::to_string(changed.size())}) + ")";
            std::string status = menuStatusUntilNs > frameNow ? menuStatus : std::string();
            if (hdrCalibration)
            {
                const std::string how =
                    tr(hdrCalibration == 1 ? "HDR calibration: raise hdrScreenPeak until the small squares disappear into the square around them. "
                                             "Turn the screen's dynamic tone mapping off first."
                                           : "HDR calibration: set hdrScreenPaperWhite to how bright a white page should be, the gray bars as in SDR apps");
                for (const auto& line : wrapText(how, 52))
                    status += (status.empty() ? "" : "\n") + line;
                // values of the effects' own win over the screen's
                for (const char* own : hdrCalibration == 1 ? std::vector<const char*>{"hdrPeakBrightness", "autoHdrPeakBrightness"}
                                                           : std::vector<const char*>{"autoHdrPaperWhite"})
                {
                    if (config->findConfiguredOption(own) || config->findOverride(own))
                        status += std::string("\n") + own + " is set: it wins over " + (hdrCalibration == 1 ? "hdrScreenPeak" : "hdrScreenPaperWhite");
                }
            }
            const std::string display = settingsMenuText(menuRows, menuSelection, title, changed, status, &menuLineRows);
            if (display != menuDisplay)
                Logger::debug("menu:\n" + plainText(display));
            menuDisplay = display;
        }

        if (reload)
            return Action::Reload;
        if (preset)
            return Action::NextPreset;
        // a change is applied when no other one followed for a moment (a key held down changes a setting 14 times a
        // second), at least every 0.4 s
        if ((rebuildAll || !rebuildEffects.empty()) && (frameNow - lastChangeNs > 120000000 || frameNow - firstPendingNs > 400000000))
            return Action::Apply;
        return Action::None;
    }

    std::string RuntimeControl::takePresetRequest()
    {
        std::string request = std::move(presetRequest);
        presetRequest.clear();
        return request;
    }

    void RuntimeControl::runCommand(const std::string& command, bool& reload, bool& preset, Config* config)
    {
        // the first word, and the rest (a preset name keeps its letter case)
        const size_t      space = command.find(' ');
        const std::string verb  = toLowerCopy(command.substr(0, space));
        std::string       rest;
        if (space != std::string::npos && command.find_first_not_of(' ', space) != std::string::npos)
            rest = command.substr(command.find_first_not_of(' ', space));
        const std::string argument = toLowerCopy(rest);
        // what is logged and shown of a command: printable, and not too long (it comes from outside)
        const std::string shown = printableText(command, 120);
        Logger::info("command: " + shown);
        // on/off arguments of split and timings; anything else flips
        auto set = [&](bool& value) {
            value = argument == "on" ? true : argument == "off" ? false : !value;
        };
        if (verb == "toggle" || verb == "on" || verb == "off")
        {
            effectsEnabled = verb == "on" ? true : verb == "off" ? false : !effectsEnabled;
            notify(tr(effectsEnabled ? "effects on" : "effects off"));
        }
        else if (verb == "split")
        {
            set(splitView);
            notify(tr(splitView ? "before/after view on" : "before/after view off"));
        }
        else if (verb == "timings")
        {
            set(showTimings);
            timingsText.clear();
            timingNames.clear();
            notify(tr(showTimings ? "GPU times on" : "GPU times off"));
        }
        else if (verb == "screenshot")
        {
            screenshotRequested = true;
        }
        else if (verb == "reload")
        {
            reload = true;
        }
        else if (verb == "preset")
        {
            if (const std::string problem = config ? presetProblem(config, rest) : std::string(); !problem.empty())
            {
                notify(problem, true);
                return;
            }
            presetRequest = rest;
            preset        = true;
        }
        else if (verb == "menu")
        {
            set(menuOpen);
        }
        else if (config && verb == "set")
        {
            // KEY=VALUE pairs, separated by spaces; a value with spaces in quotes: casSharpness=0.6 lutFile="/a b.cube"
            std::vector<std::pair<std::string, std::string>> pairs;
            std::string key, value, *target = &key;
            bool        quoted = false, any = false;
            for (size_t i = 0; i <= rest.size(); i++)
            {
                const char c = i < rest.size() ? rest[i] : ' ';
                if (c == '"')
                    quoted = !quoted;
                else if (c == '=' && target == &key && !quoted)
                    target = &value, any = true;
                else if (c == ' ' && !quoted)
                {
                    if (!key.empty() && any)
                        pairs.emplace_back(key, value);
                    else if (!key.empty())
                        notify("set: " + printableText(key, 60) + " has no =VALUE", true);
                    else if (any)
                        notify("set: =" + printableText(value, 60) + " has no KEY", true);
                    key.clear(), value.clear(), target = &key, any = false;
                }
                else
                    *target += c;
            }
            std::string done;
            for (const auto& [k, v] : pairs)
            {
                auto setting = std::find_if(settings.begin(), settings.end(), [&](const Setting& s) { return s.key == k; });
                if (setting != settings.end())
                {
                    Setting changed = *setting;
                    if (changed.parse(v))
                    {
                        changeSetting(config, changed);
                    }
                    else if (k == "supersampling" && settingProblem(config, k, v).empty())
                    {
                        // 2560x1440 or 1.3, which the menu doesn't have (it shows the nearest of its own)
                        config->setOverride(k, v);
                        queueRebuild("", nowNs());
                    }
                    else
                    {
                        const std::string problem = settingProblem(config, k, v);
                        notify("set: " + (problem.empty() ? printableText(v, 60) + " isn't a value for " + k : printableText(problem, 200)), true);
                        continue;
                    }
                }
                else
                {
                    // a built-in effect's option is checked also when that effect isn't in use: it would be saved as it is
                    Setting builtin;
                    if (const std::string problem = settingProblem(config, k, v); !problem.empty())
                    {
                        notify("set: " + printableText(problem, 200), true);
                        continue;
                    }
                    findBuiltinSetting(config, k, builtin);
                    config->setOverride(k, v);
                    if (builtin.effect == generalSettingsGroup && builtin.live)
                        applyGeneralOptions(config);
                    else
                        queueRebuild("", nowNs()); // any option: the effects are built again, all of them
                }
                done += (done.empty() ? "" : ", ") + k + " = " + v;
            }
            if (!done.empty())
                notify("set " + printableText(done, 200));
        }
        else if (config && (verb == "add" || verb == "remove"))
        {
            // effects of the chain, by name; add: a built-in effect, a name the config sets, or the file name of a shader
            std::istringstream stream(rest);
            for (std::string name; stream >> name;)
            {
                std::vector<std::string> effects = chainEffects(config);
                const auto               same    = [&](const std::string& e) { return toLowerCopy(e) == toLowerCopy(name); };
                const bool               listed  = std::any_of(effects.begin(), effects.end(), same);
                if (verb == "remove")
                {
                    effects.erase(std::remove_if(effects.begin(), effects.end(), same), effects.end());
                    if (listed)
                        setChain(config, effects, tr("removed %1", {printableText(name, 60)}));
                    else
                        notify("remove: " + printableText(name, 60) + " isn't one of the effects", true);
                }
                else if (listed)
                    notify("add: " + printableText(name, 60) + " is one of the effects already");
                else if (builtinEffectName(config, name).empty() && !config->hasOption(name)
                         && !(name.size() > 3 && name.compare(name.size() - 3, 3, ".fx") == 0 && name.find('/') == std::string::npos))
                    notify("add: " + printableText(name, 60) + " isn't an effect (a built-in one, one that the config sets, or a shader's file name)", true);
                else
                    addEffect(config, builtinEffectName(config, name).empty() ? name : builtinEffectName(config, name));
            }
        }
        else if (config && verb == "unset")
        {
            std::istringstream stream(rest);
            std::string        key, done;
            while (stream >> key)
            {
                if (config->removeOverride(key))
                    done += (done.empty() ? "" : ", ") + key;
            }
            if (!done.empty())
            {
                queueRebuild("", nowNs());
                notify("unset " + printableText(done, 200));
            }
        }
        else if (config && verb == "reset")
        {
            const size_t count = config->getOverrides().size();
            config->clearOverrides();
            if (count > 0)
                queueRebuild("", nowNs());
            notify(count > 0 ? "settings back to the config's" : "no changed settings");
        }
        else if (config && verb == "save")
        {
            saveSettings(config);
        }
        else
        {
            Logger::warn("unknown command: " + shown);
        }
    }

    std::string RuntimeControl::stateText(Config* config) const
    {
        std::string presets;
        for (const auto& name : config->getPresetNames())
            presets += (presets.empty() ? "" : ",") + name;
        std::string chain;
        for (const auto& name : getConfiguredEffects(config))
            chain += (chain.empty() ? "" : ",") + name;
        // the effects as the config lists them: a preset file is one of them
        std::string listed;
        for (const auto& name : chainEffects(config))
            listed += (listed.empty() ? "" : ",") + name;
        std::vector<std::string> keys;
        for (const auto& [key, value] : config->getOverrides())
            keys.push_back(key);
        std::sort(keys.begin(), keys.end());
        std::string changed;
        for (const auto& key : keys)
            changed += (changed.empty() ? "" : ",") + key;
        return "pid=" + std::to_string(getpid()) + "\napp=" + config->getAppName() + "\napi=" + api + "\neffects="
               + (effectsEnabled ? "on" : "off") + "\npreset=" + config->getActivePreset() + "\npresets=" + presets
               + "\nchain=" + chain + "\nlisted=" + listed + "\npaused=" + performance.pausedNames(",") + "\nsplit=" + (splitView ? "on" : "off") + "\ntimings=" + (showTimings ? "on" : "off")
               + "\nmenu=" + (menuOpen ? "on" : "off") + "\nchanged=" + changed + "\nversion=" VKPOST_VERSION "\ncommands="
               + std::to_string(commandsDone) + "\nerror=" + commandErrors + "\n";
    }

    void RuntimeControl::reportScreenshots()
    {
        for (const auto& result : ScreenshotWriter::takeResults())
        {
            notify(result.message, result.error);
        }
    }

    void RuntimeControl::setSettings(std::vector<Setting> newSettings)
    {
        settings         = std::move(newSettings);
        chainFollowWaits = false; // the rows are those of the new chain now
        // the menu's rows: the settings, then the effects' rows
        size_t rows = chainRows;
        for (const auto& setting : settings)
            rows += setting.components;
        if (menuSelection >= rows)
            menuSelection = rows > 0 ? rows - 1 : 0;
    }

    std::vector<std::string> RuntimeControl::takeRebuild(bool& all)
    {
        all = rebuildAll;
        std::vector<std::string> effects = std::move(rebuildEffects);
        rebuildEffects.clear();
        rebuildAll = false;
        return effects;
    }

    void RuntimeControl::applyGeneralOptions(Config* config)
    {
        const double fps = config->getOption<float>("fpsLimit", 0.0f);
        if (fps != limiter.limit() && (fps > 0.0 || limiter.limit() > 0.0))
            Logger::info(fps > 0.0 ? "frame rate limited to " + formatNumber(fps, fps == std::floor(fps) ? 1.0 : 0.1) + " fps" : "no frame rate limit");
        limiter.setLimit(fps);
        limiter.setEarly(toLowerCopy(config->getOption<std::string>("fpsLimitMethod", "late")) == "early");
        limiter.setBackground(config->getOption<float>("fpsLimitBackground", 0.0f), [this] { return inBackground(); });
        const int latency = std::clamp(config->getOption<int32_t>("maxFrameLatency", 0), 0, 3);
        if (latency != maxFrameLatency)
            Logger::info(latency ? "low latency mode: at most " + std::to_string(latency) + " frame" + (latency > 1 ? "s" : "") + " ahead of the GPU"
                                 : "low latency mode off");
        maxFrameLatency = latency;
        // a frame rate limit below the target can't be left behind
        const double wanted = std::max(0.0f, config->getOption<float>("performanceTarget", 0.0f));
        const bool   wasOn  = performance.on();
        performance.configure(fps > 0.0 ? std::min(wanted, fps) : wanted, config->getOption<std::vector<std::string>>("performanceKeep", {}));
        if (performance.on() != wasOn)
            Logger::info(performance.on() ? "performance mode: effects are left out below " + formatNumber(wanted, 1.0) + " fps" : "performance mode off");
        // only while it is asked for (the menu, `vkpost set`), never from the config file: a game that starts on the pattern
        // would look broken
        const std::string* asked       = config->findOverride("hdrCalibration");
        const std::string  calibration = asked ? toLowerCopy(*asked) : "off";
        hdrCalibration                = calibration == "peak" ? 1 : calibration == "paperwhite" ? 2 : 0;
        // (the game's textures keep what they were made with)
        for (const char* option : {"anisotropicFiltering", "textureLodBias"})
        {
            const std::string value = config->getOption<std::string>(option, "");
            auto              known = nextStart.find(option);
            if (known == nextStart.end())
                nextStart[option] = {value, value};
            else if (known->second.told != value)
            {
                known->second.told = value;
                if (value != known->second.atStart)
                    notify(tr("%1: from the next start of the game on", {option}));
            }
        }
        hdrScreenPeak                 = screenPeakBrightness(config);
        hdrScreenPaperWhite           = screenPaperWhite(config);
    }

    void RuntimeControl::queueRebuild(const std::string& effect, uint64_t now)
    {
        if (!rebuildAll && rebuildEffects.empty())
            firstPendingNs = now;
        lastChangeNs = now;
        if (effect.empty())
            rebuildAll = true;
        else if (std::find(rebuildEffects.begin(), rebuildEffects.end(), effect) == rebuildEffects.end())
            rebuildEffects.push_back(effect);
    }

    void RuntimeControl::changeSetting(Config* config, const Setting& setting)
    {
        // back to the value it had before it was changed (Backspace on a default, Right and then Left) is no change
        const std::string value = setting.configValue();
        if (!config->findOverride(setting.key))
        {
            auto current = std::find_if(settings.begin(), settings.end(), [&](const Setting& s) { return s.key == setting.key; });
            if (current != settings.end())
                unchangedValues[setting.key] = current->configValue();
            else
                unchangedValues.erase(setting.key);
        }
        auto unchanged = unchangedValues.find(setting.key);
        if (unchanged != unchangedValues.end() && unchanged->second == value)
            config->removeOverride(setting.key);
        else
            config->setOverride(setting.key, value);
        for (auto& s : settings)
        {
            if (s.key == setting.key)
                s.values = setting.values; // shown right away, before the effect is rebuilt
        }
        if (setting.key == "hdrScreenPeak" || setting.key == "hdrScreenPaperWhite")
        {
            // shown by the test pattern right away; the HDR effects that use it are built again
            applyGeneralOptions(config);
            for (const auto& effect : chainEffects(config))
            {
                const std::string builtin = builtinEffectName(config, effect);
                if (builtin == "hdrtonemap" || builtin == "autohdr")
                    queueRebuild(effect, nowNs());
            }
        }
        else if (setting.effect == generalSettingsGroup && setting.live)
            applyGeneralOptions(config);
        else
            queueRebuild(setting.effect == generalSettingsGroup ? "" : setting.effect, nowNs());
    }

    ScreenshotWriter::Options RuntimeControl::screenshotOptions(bool original) const
    {
        ScreenshotWriter::Options options;
        options.hdrFile   = screenshotHdr;
        options.hdrAvif   = screenshotHdrAvif;
        options.clipboard = screenshotClipboard && !original; // the picture with the effects
        return options;
    }

    void RuntimeControl::setWindow(uint32_t x11Window, uint32_t width, uint32_t height)
    {
        windowId     = x11Window;
        windowWidth  = width;
        windowHeight = height;
        if (x11Window)
            focusWindow.store(x11Window, std::memory_order_relaxed);
    }

    bool RuntimeControl::inBackground()
    {
        int focused = -1;
#if VKPOST_WAYLAND
        focused = waylandFocus();
#endif
#if VKPOST_XCB
#if VKPOST_WAYLAND
        if (!hasWaylandDisplay())
#endif
            focused = x11::hasFocus(focusWindow.load(std::memory_order_relaxed));
#endif
        if (focused > 0)
            hadFocus.store(true, std::memory_order_relaxed);
        const bool background = focused == 0 && hadFocus.load(std::memory_order_relaxed);
        if (background != limiter.background())
            Logger::info(background ? "the game is in the background: it's limited to fpsLimitBackground" : "the game is in the foreground again");
        return background;
    }

    void RuntimeControl::holdInput()
    {
        if (!menuBlocksGame)
        {
            releaseInput();
            return;
        }
        inputHeld = true;
        gamepad.exclusive(true);
#if VKPOST_XCB || VKPOST_WAYLAND
        std::vector<uint32_t> keys;
        for (const KeyAction* action : {&menuKey, &menuUp, &menuDown, &menuLeft, &menuRight, &menuPageUp, &menuPageDown, &menuDefault, &menuSave})
            for (uint32_t keySym : action->binding.keySyms)
                if (keySym < 0xffe1 || keySym > 0xffee) // not Shift, Control, Alt and Super themselves
                    keys.push_back(keySym);
#endif
#if VKPOST_WAYLAND
        if (hasWaylandDisplay())
        {
            holdWaylandInput(keys, menuKey.binding.keySyms, windowWidth, windowHeight);
            return;
        }
#endif
#if VKPOST_XCB
        x11::holdInput(windowId, windowWidth, windowHeight, keys);
#endif
    }

    void RuntimeControl::releaseInput()
    {
        if (!inputHeld)
            return;
        inputHeld = false;
        gamepad.exclusive(false);
#if VKPOST_WAYLAND
        releaseWaylandInput(menuKey.binding.keySyms);
#endif
#if VKPOST_XCB
        x11::releaseInput();
#endif
    }

    void RuntimeControl::end()
    {
        // the connections and the controller are the game's, too, not only the child's
        if (process != getpid())
            return;
        ended = true;
        releaseInput();
        gamepad.enable(false);
        remote.reset();
    }

    void RuntimeControl::dropInput()
    {
        GamepadState::dropExclusive();
#if VKPOST_WAYLAND
        dropWaylandInput();
#endif
#if VKPOST_XCB
        x11::dropInput();
#endif
    }

    void RuntimeControl::menuMessage(const std::string& text)
    {
        menuStatus        = text;
        menuStatusUntilNs = nowNs() + 4000000000ull;
    }

    bool RuntimeControl::saveSettings(Config* config)
    {
        std::vector<std::pair<std::string, std::string>> values;
        for (const auto& value : config->getOverrides())
            if (value.first != "hdrCalibration") // the pattern is for now, not for the next start
                values.push_back(value);
        std::sort(values.begin(), values.end());
        if (values.empty())
        {
            notify(tr("no changed settings to save"));
            menuMessage(tr("no changed settings to save"));
            return true;
        }
        const Config::SaveResult result = config->saveOptions(values);
        if (!result.saved)
        {
            notify("couldn't save the settings: " + result.error, true);
            menuMessage(tr("couldn't save: %1", {result.error}));
            return false;
        }
        // the file has them now: what it says counts again, also after the reload its change causes
        for (const auto& [key, value] : values)
        {
            if (std::find(result.shadowed.begin(), result.shadowed.end(), key) == result.shadowed.end())
                config->removeOverride(key);
        }
        const std::string where = result.path + (result.section.empty() ? "" : " [" + result.section + "]");
        std::string text = values.size() == 1 ? tr("saved 1 setting to %1", {where}) : tr("saved %1 settings to %2", {std::to_string(values.size()), where});
        if (!result.shadowed.empty())
        {
            text += "; VKPOST_CONFIG sets ";
            for (size_t i = 0; i < result.shadowed.size(); i++)
                text += (i ? ", " : "") + result.shadowed[i];
            text += ", which wins over the file";
        }
        notify(text, !result.shadowed.empty());
        menuMessage(text);
        return true;
    }

    std::vector<std::string> RuntimeControl::chainEffects(Config* config) const
    {
        std::vector<std::string> effects;
        for (const auto& effect : config->getOption<std::vector<std::string>>("effects", {"cas"})) // cas without a config
            if (!effect.empty() && toLowerCopy(effect) != "none")
                effects.push_back(effect);
        return effects;
    }

    // the label of an effect's row: what it is, for a shader its file
    static std::string chainLabel(Config* config, size_t index, const std::string& effect)
    {
        std::string label = std::to_string(index + 1) + ". " + effect;
        if (builtinEffectName(config, effect).empty())
        {
            const std::string value = config->getOption<std::string>(effect, "");
            if (!value.empty())
                label += " (" + std::filesystem::path(value).filename().string() + ")";
        }
        return label;
    }

    void RuntimeControl::buildMenuRows(Config* config, uint64_t now)
    {
        // what can be added, found again every few seconds (shaders may be installed meanwhile)
        if (addCandidates.empty() || now - addCandidatesNs > 5000000000ull)
        {
            const std::string kept = addCandidate < addCandidates.size() ? addCandidates[addCandidate] : std::string();
            addCandidates          = builtinEffectNames();
            for (const auto& shader : installedReshadeShaders(config))
                addCandidates.push_back(shader);
            addCandidatesNs = now;
            auto found      = std::find(addCandidates.begin(), addCandidates.end(), kept);
            addCandidate    = found != addCandidates.end() ? size_t(found - addCandidates.begin()) : 0;
        }
        // the settings first (where the menu opens), the effects' rows at the end (Up from the first setting gets there)
        menuRows = settings;
        for (auto& row : menuRows)
            if (row.key == "hudShow")
                row.tooltip = tr("shows the HUD in red; next to the menu, two left clicks mark an area as HUD, two right clicks as not HUD");
        const std::vector<std::string> effects = chainEffects(config);
        for (size_t i = 0; i < effects.size(); i++)
        {
            Setting row;
            row.effect  = "effects";
            row.key     = "";
            row.label   = chainLabel(config, i, effects[i]);
            row.type    = Setting::Type::Choice;
            row.choices = {tr("Left/Right move, Backspace removes")};
            row.values  = {0.0};
            row.tooltip = tr("the order of the effects: Left and Right (D-pad) move it, Backspace (Y) takes it out; Enter (Start) saves");
            menuRows.push_back(row);
        }
        Setting add;
        add.effect  = "effects";
        add.key     = "";
        add.label   = tr("+ add");
        add.type    = Setting::Type::Choice;
        add.choices = addCandidates;
        add.values  = {double(addCandidate)};
        add.tooltip = tr("Left and Right (Shift: ten at a time) pick an effect or an installed ReShade shader, Enter (Start) or a click adds it");
        menuRows.push_back(add);
        chainRows = effects.size() + 1;
        if (chainFollow != -1)
        {
            size_t settingRows = 0;
            for (const auto& setting : settings)
                settingRows += size_t(setting.components);
            menuSelection = settingRows + (chainFollow == -2 ? effects.size() : std::min(size_t(chainFollow), effects.size()));
            if (!chainFollowWaits)
                chainFollow = -1;
        }
    }

    void RuntimeControl::setChain(Config* config, const std::vector<std::string>& effects, const std::string& message)
    {
        std::string joined;
        for (const auto& effect : effects)
            joined += (joined.empty() ? "" : ":") + effect;
        config->setOverride("effects", joined.empty() ? "none" : joined);
        queueRebuild("", nowNs());
        chainFollowWaits = true;
        notify(message);
        menuMessage(message);
    }

    void RuntimeControl::hudAreaClick(Config* config)
    {
        if (!config->getOption<bool>("hudShow") || windowWidth == 0 || windowHeight == 0)
            return;
        const std::vector<std::string> effects = chainEffects(config);
        const auto hud = std::find_if(effects.begin(), effects.end(), [&](const std::string& e) { return builtinEffectName(config, e) == "hud"; });
        if (hud == effects.end())
            return;
        const bool   except = pointer.leftClicks == 0;
        const double x = std::clamp(double(pointer.x) / windowWidth, 0.0, 1.0), y = std::clamp(double(pointer.y) / windowHeight, 0.0, 1.0);
        auto text = [](const std::vector<PictureArea>& areas) {
            std::ostringstream list;
            list.imbue(std::locale::classic());
            list << std::setprecision(4);
            for (const auto& a : areas)
                list << (list.tellp() > 0 ? ":" : "") << 100.0 * a.left << "," << 100.0 * a.top << "," << 100.0 * (a.right - a.left) << ","
                     << 100.0 * (a.bottom - a.top);
            return list.str();
        };
        if (!areaCorner.set || areaCorner.except != except)
        {
            // a click of the other button into an area takes that one away
            const std::string        other = except ? "hudAreas" : "hudExceptAreas";
            std::vector<PictureArea> areas = parsePictureAreas(config->getOption<std::string>(other));
            const auto               under = std::find_if(
                areas.begin(), areas.end(), [&](const PictureArea& a) { return x >= a.left && x <= a.right && y >= a.top && y <= a.bottom; });
            if (!areaCorner.set && under != areas.end())
            {
                areas.erase(under);
                config->setOverride(other, text(areas));
                queueRebuild(*hud, nowNs());
                menuMessage(tr("the area is gone"));
                return;
            }
            areaCorner.set    = true;
            areaCorner.except = except;
            areaCorner.x      = x;
            areaCorner.y      = y;
            menuMessage(except ? tr("not HUD: now a right click on the opposite corner") : tr("HUD: now a left click on the opposite corner"));
            return;
        }
        areaCorner.set = false;
        const std::string        key   = except ? "hudExceptAreas" : "hudAreas";
        std::vector<PictureArea> areas = parsePictureAreas(config->getOption<std::string>(key));
        const PictureArea        area  = {float(std::min(x, areaCorner.x)), float(std::min(y, areaCorner.y)), float(std::max(x, areaCorner.x)),
                                          float(std::max(y, areaCorner.y))};
        if (area.right - area.left < 0.002f || area.bottom - area.top < 0.002f)
        {
            menuMessage(tr("too small for an area"));
            return;
        }
        areas.push_back(area);
        config->setOverride(key, text(areas));
        queueRebuild(*hud, nowNs());
        menuMessage(except ? tr("marked as not HUD") : tr("marked as HUD"));
    }

    void RuntimeControl::addEffect(Config* config, const std::string& candidate)
    {
        std::vector<std::string> effects = chainEffects(config);
        std::string              name    = candidate;
        // a shader file: an effect named after it, set to the file (games find it by name)
        if (candidate.size() > 3 && candidate.compare(candidate.size() - 3, 3, ".fx") == 0)
        {
            std::string base;
            for (char c : candidate.substr(0, candidate.size() - 3))
                if (std::isalnum(static_cast<unsigned char>(c)))
                    base += lowerCase(c);
            if (base.empty() || !builtinEffectName(nullptr, base).empty())
                base = "shader" + base;
            name = base;
            // a name the config uses for something else gets a number
            for (int n = 2; config->hasOption(name) && std::filesystem::path(config->getOption<std::string>(name)).filename() != candidate; n++)
                name = base + std::to_string(n);
            config->setOverride(name, candidate);
        }
        // hud is for the effects before it: a new one goes there too, but corrections for the screen or the eyes don't
        const std::string builtin = builtinEffectName(config, name);
        const auto        atTheEnd = [](const std::string& kind) {
            return kind == "colorblind" || kind == "screenprofile" || kind == "autohdr" || kind == "hdrtonemap" || kind == "oled";
        };
        auto at = effects.end();
        if (!atTheEnd(builtin) && builtin != "hud")
            at = std::find_if(effects.begin(), effects.end(), [&](const std::string& e) { return builtinEffectName(config, e) == "hud"; });
        // and hud before those that are at the end
        else if (builtin == "hud")
            while (at != effects.begin() && atTheEnd(builtinEffectName(config, *std::prev(at))))
                --at;
        effects.insert(at, name);
        setChain(config, effects, tr("added %1", {name}));
    }

    void RuntimeControl::handleMenu(Config* config, uint64_t now)
    {
        buildMenuRows(config, now);
        // the rows: a component of a setting each (the effects' rows have one)
        std::vector<std::pair<size_t, int>> rows;
        for (size_t i = 0; i < menuRows.size(); i++)
            for (int c = 0; c < menuRows[i].components; c++)
                rows.emplace_back(i, c);
        // the keys are polled even without rows, so that a key held while the menu opens doesn't fire later
        bool up = menuUp.repeated(keyboard, gamepad, now), down = menuDown.repeated(keyboard, gamepad, now);
        bool left = menuLeft.repeated(keyboard, gamepad, now), right = menuRight.repeated(keyboard, gamepad, now);
        const bool pageUp = menuPageUp.pressed(keyboard, gamepad), pageDown = menuPageDown.pressed(keyboard, gamepad);
        bool toDefault = menuDefault.pressed(keyboard, gamepad), save = menuSave.pressed(keyboard, gamepad);
        if (rows.empty())
            return;
        // the mouse acts like the keys: on the selected row a click is Right, a right click Left; the wheel is Up and Down
        bool mouseLeft = false, mouseRight = false, mouseUp = false, mouseDown = false, mouseSave = false;
        if (pointer.inside && !menuDisplay.empty() && (pointer.leftClicks || pointer.rightClicks || pointer.wheel))
        {
            MessageHit hit;
            if (hitMessage(visibleMessage(), windowWidth, windowHeight, osdScale, osdPosition, pointer.x, pointer.y, hit)
                && hit.line < int(menuLineRows.size()))
            {
                const int row = menuLineRows[size_t(hit.line)];
                if (row == menuSaveLine && pointer.leftClicks)
                    mouseSave = true;
                else if (row >= 0 && size_t(row) < rows.size() && (pointer.leftClicks || pointer.rightClicks))
                {
                    if (size_t(row) != menuSelection)
                        menuSelection = size_t(row); // a click on another row selects it
                    else if (pointer.leftClicks)
                        mouseRight = true;
                    else
                        mouseLeft = true;
                }
                mouseUp   = pointer.wheel > 0;
                mouseDown = pointer.wheel < 0;
            }
            else if (pointer.leftClicks || pointer.rightClicks)
                hudAreaClick(config);
        }
        menuSelection = std::min(menuSelection, rows.size() - 1);
        // on the add row (the last) Enter adds the effect, everywhere else it saves; a click on it adds, a right click
        // picks the next one
        const bool onAddRow = rows[menuSelection].first + 1 == menuRows.size();
        if (onAddRow && mouseRight)
        {
            mouseRight = false;
            save       = true;
        }
        else if (onAddRow && mouseLeft)
        {
            mouseLeft = false;
            mouseRight = true;
        }
        if (mouseSave && !onAddRow)
            save = true;
        up    = up || mouseUp;
        down  = down || mouseDown;
        left  = left || mouseLeft;
        right = right || mouseRight;
        if (save && !onAddRow)
            saveSettings(config);
        menuSelection = std::min(menuSelection, rows.size() - 1);
        if (up)
            menuSelection = menuSelection == 0 ? rows.size() - 1 : menuSelection - 1;
        if (down)
            menuSelection = menuSelection + 1 >= rows.size() ? 0 : menuSelection + 1;
        if (pageUp || pageDown)
        {
            // the first row of the effect before or after the selected one's
            const std::string effect = menuRows[rows[menuSelection].first].effect;
            size_t            row    = menuSelection;
            if (pageDown)
            {
                while (row < rows.size() && menuRows[rows[row].first].effect == effect)
                    row++;
                menuSelection = row < rows.size() ? row : 0;
            }
            else
            {
                while (row > 0 && menuRows[rows[row].first].effect == effect)
                    row--;
                const std::string previous = menuRows[rows[row].first].effect;
                while (row > 0 && menuRows[rows[row - 1].first].effect == previous)
                    row--;
                menuSelection = row;
            }
        }
        const auto [index, component] = rows[menuSelection];
        const bool coarse             = keyboard.isPressed(shiftLeft) || keyboard.isPressed(shiftRight);

        // the effects' rows: move, remove, add
        const size_t chainStart = menuRows.size() - chainRows;
        if (index >= chainStart)
        {
            std::vector<std::string> effects = chainEffects(config);
            if (index + 1 == menuRows.size())
            {
                if ((left || right) && !addCandidates.empty())
                {
                    const long count = long(addCandidates.size()), step = (right ? 1 : -1) * (coarse ? 10 : 1);
                    addCandidate     = size_t(((long(addCandidate) + step) % count + count) % count);
                }
                if (save && addCandidate < addCandidates.size())
                {
                    addEffect(config, addCandidates[addCandidate]);
                    chainFollow = -2; // the add row stays selected: more can be added
                }
                return;
            }
            // the rows are rows of components: an effect's row is its index after the settings' components
            const size_t at = index - chainStart;
            if (at >= effects.size())
                return;
            if (left && at > 0)
            {
                std::swap(effects[at], effects[at - 1]);
                setChain(config, effects, tr("%1 moved up", {effects[at - 1]}));
                chainFollow = int(at - 1);
            }
            else if (right && at + 1 < effects.size())
            {
                std::swap(effects[at], effects[at + 1]);
                setChain(config, effects, tr("%1 moved down", {effects[at + 1]}));
                chainFollow = int(at + 1);
            }
            else if (toDefault)
            {
                const std::string removed = effects[at];
                effects.erase(effects.begin() + long(at));
                setChain(config, effects, tr("removed %1", {removed}));
                chainFollow = effects.empty() ? -2 : int(std::min(at, effects.size() - 1));
            }
            return;
        }

        const size_t setting = index;
        if (left || right)
        {
            Setting changed = settings[setting];
            changed.nudge(component, right ? 1 : -1, coarse);
            changeSetting(config, changed);
        }
        if (toDefault)
        {
            Setting changed = settings[setting];
            changed.values  = changed.defaults;
            changeSetting(config, changed);
            menuMessage(tr("%1 back to its default", {changed.label}));
        }
    }
} // namespace vkPost
