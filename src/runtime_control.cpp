#include "runtime_control.hpp"

#include <sstream>

#include <cstdio>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>

#include <unistd.h>

#include "config.hpp"
#include "config_paths.hpp"
#include "pixels.hpp"
#include "logger.hpp"
#include "reshade_common.hpp"
#include "screenshot.hpp"

namespace vkPost
{
    uint64_t nowNs()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::string toLowerCopy(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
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
            return "no effects";
        std::string list;
        for (const auto& name : names)
        {
            list += (list.empty() ? "" : ", ") + name;
        }
        return list;
    }

    std::string chainSummary(const std::string& prefix, const std::vector<std::string>& names, const std::vector<std::string>& errors)
    {
        std::string text = prefix + effectList(names);
        for (const auto& error : errors)
        {
            text += "\nfailed: " + error;
        }
        return text;
    }

    bool isBypassed(Config* config)
    {
        if (config->getOption<bool>("bypass", false))
        {
            return true;
        }
        for (const auto& app : config->getOption<std::vector<std::string>>("bypassApps", {}))
        {
            if (toLowerCopy(app) == toLowerCopy(config->getAppName()))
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

    PresetSwitch switchPreset(Config* config, const std::string& request)
    {
        PresetSwitch result;
        const auto&  presets = config->getPresetNames();
        const std::string name = request;
        const std::string lower = toLowerCopy(name);
        if (presets.empty())
        {
            result.error = "no presets: add [name] sections to the config";
            return result;
        }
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
        else if (std::find(presets.begin(), presets.end(), name) != presets.end())
        {
            next = name;
        }
        else
        {
            result.error = "no preset " + printableText(name, 80);
            return result;
        }
        config->setActivePreset(next);
        result.switched = true;
        result.preset   = next;
        return result;
    }

    void KeyAction::set(const std::string& keys)
    {
        binding = parseKeyBinding(keys);
    }

    bool KeyAction::pressed(const KeyboardState& keyboard)
    {
        bool down    = binding.valid() && keyboard.isPressed(binding);
        bool pressed = down && !held;
        held         = down;
        return pressed;
    }

    bool KeyAction::repeated(const KeyboardState& keyboard, uint64_t now)
    {
        if (pressed(keyboard))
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
        toggleKey.set(config->getOption<std::string>("toggleKey", "Home"));
        reloadKey.set(config->getOption<std::string>("reloadKey", ""));
        presetKey.set(config->getOption<std::string>("presetKey", ""));
        screenshotKey.set(config->getOption<std::string>("screenshotKey", ""));
        splitKey.set(config->getOption<std::string>("splitKey", ""));
        timingsKey.set(config->getOption<std::string>("timingsKey", ""));
        menuKey.set(config->getOption<std::string>("menuKey", "End"));
        menuUp.set("Up");
        menuDown.set("Down");
        menuLeft.set("Left");
        menuRight.set("Right");
        menuPageUp.set("Prior");
        menuPageDown.set("Next");
        menuDefault.set("BackSpace");
        menuSave.set("Return");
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
            char number[32];
            std::snprintf(number, sizeof(number), "%6.2f ms", value);
            return name + std::string(width + 1 - name.size(), ' ') + number;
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

    void RuntimeControl::addTimings(const std::vector<std::string>& names, const std::vector<double>& ms, uint64_t now)
    {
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

        if (!effectErrors.empty())
        {
            std::string text = "vkPost: some effects could not be loaded";
            for (const auto& error : effectErrors)
                text += "\nfailed: " + error;
            notify(text, true);
        }
        else if (config->getOption<bool>("osdOnLaunch", false))
        {
            notify("vkPost " VKPOST_VERSION ": " + effectList(getConfiguredEffects(config)));
        }
    }

    RuntimeControl::Action RuntimeControl::update(Config* config)
    {
        keyboard.update();

        if (toggleKey.pressed(keyboard) && !holdToToggle)
        {
            effectsEnabled = !effectsEnabled;
            notify(effectsEnabled ? "effects on" : "effects off");
        }

        if (splitKey.pressed(keyboard))
        {
            splitView = !splitView;
            notify(splitView ? "before/after view on" : "before/after view off");
        }

        if (timingsKey.pressed(keyboard))
        {
            showTimings = !showTimings;
            timingsText.clear(); // the next times, not those of when they were last shown
            timingNames.clear();
            notify(showTimings ? "GPU times on" : "GPU times off");
        }

        frameCount++;
        if (screenshotKey.pressed(keyboard) || std::find(screenshotFrames.begin(), screenshotFrames.end(), frameCount) != screenshotFrames.end())
        {
            screenshotRequested = true;
        }

        bool preset = presetKey.pressed(keyboard);
        bool reload = reloadKey.pressed(keyboard);

        const uint64_t frameNow = nowNs();
        if (menuKey.pressed(keyboard))
        {
            menuOpen = !menuOpen;
            Logger::info(menuOpen ? "settings menu opened" : "settings menu closed");
        }
        if (menuOpen)
        {
            handleMenu(config, frameNow);
        }

        // commands from outside, and what this process shows for them
        if (remoteEnabled)
        {
            const uint64_t now = nowNs();
            if (!remote)
                remote = std::make_unique<RemoteControl>(api);
            const std::vector<std::string> commands = remote->poll(now);
            for (const auto& command : commands)
                runCommand(command, reload, preset, config);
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
                if (config->fileChanged())
                {
                    Logger::info("config file changed");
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
            std::string       title  = "vkPost settings" + (preset.empty() ? std::string() : " [" + preset + "]");
            if (!changed.empty())
                title += " (" + std::to_string(changed.size()) + " not saved)";
            const std::string status  = menuStatusUntilNs > frameNow ? menuStatus : std::string();
            const std::string display = settingsMenuText(settings, menuSelection, title, changed, status);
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
            notify(effectsEnabled ? "effects on" : "effects off");
        }
        else if (verb == "split")
        {
            set(splitView);
            notify(splitView ? "before/after view on" : "before/after view off");
        }
        else if (verb == "timings")
        {
            set(showTimings);
            timingsText.clear();
            timingNames.clear();
            notify(showTimings ? "GPU times on" : "GPU times off");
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
                    if (!changed.parse(v))
                    {
                        notify("set: " + printableText(v, 60) + " isn't a value for " + k, true);
                        continue;
                    }
                    changeSetting(config, changed);
                }
                else
                {
                    // a built-in effect's option is checked also when that effect isn't in use: it would be saved as it is
                    Setting builtin;
                    if (findBuiltinSetting(config, k, builtin) && !builtin.parse(v))
                    {
                        notify("set: " + printableText(v, 60) + " isn't a value for " + k, true);
                        continue;
                    }
                    config->setOverride(k, v);
                    if (builtin.effect == generalSettingsGroup)
                        applyGeneralOptions(config);
                    else
                        queueRebuild("", nowNs()); // any option: the effects are built again, all of them
                }
                done += (done.empty() ? "" : ", ") + k + " = " + v;
            }
            if (!done.empty())
                notify("set " + printableText(done, 200));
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
        std::vector<std::string> keys;
        for (const auto& [key, value] : config->getOverrides())
            keys.push_back(key);
        std::sort(keys.begin(), keys.end());
        std::string changed;
        for (const auto& key : keys)
            changed += (changed.empty() ? "" : ",") + key;
        return "pid=" + std::to_string(getpid()) + "\napp=" + config->getAppName() + "\napi=" + api + "\neffects="
               + (effectsEnabled ? "on" : "off") + "\npreset=" + config->getActivePreset() + "\npresets=" + presets
               + "\nchain=" + chain + "\nsplit=" + (splitView ? "on" : "off") + "\ntimings=" + (showTimings ? "on" : "off")
               + "\nmenu=" + (menuOpen ? "on" : "off") + "\nchanged=" + changed + "\nversion=" VKPOST_VERSION "\ncommands="
               + std::to_string(commandsDone) + "\n";
    }

    void RuntimeControl::reportScreenshots()
    {
        for (const auto& result : ScreenshotWriter::takeResults())
        {
            notify(result, result.rfind("screenshot saved", 0) != 0);
        }
    }

    void RuntimeControl::setSettings(std::vector<Setting> newSettings)
    {
        settings = std::move(newSettings);
        size_t rows = 0;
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
        if (setting.effect == generalSettingsGroup)
            applyGeneralOptions(config);
        else
            queueRebuild(setting.effect, nowNs());
    }

    void RuntimeControl::menuMessage(const std::string& text)
    {
        menuStatus        = text;
        menuStatusUntilNs = nowNs() + 4000000000ull;
    }

    bool RuntimeControl::saveSettings(Config* config)
    {
        std::vector<std::pair<std::string, std::string>> values(config->getOverrides().begin(), config->getOverrides().end());
        std::sort(values.begin(), values.end());
        if (values.empty())
        {
            notify("no changed settings to save");
            menuMessage("no changed settings to save");
            return true;
        }
        const Config::SaveResult result = config->saveOptions(values);
        if (!result.saved)
        {
            notify("couldn't save the settings: " + result.error, true);
            menuMessage("couldn't save: " + result.error);
            return false;
        }
        // the file has them now: what it says counts again, also after the reload its change causes
        for (const auto& [key, value] : values)
        {
            if (std::find(result.shadowed.begin(), result.shadowed.end(), key) == result.shadowed.end())
                config->removeOverride(key);
        }
        std::string text = "saved " + std::to_string(values.size()) + (values.size() == 1 ? " setting" : " settings") + " to " + result.path
                           + (result.section.empty() ? "" : " [" + result.section + "]");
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

    void RuntimeControl::handleMenu(Config* config, uint64_t now)
    {
        // the rows: a component of a setting each
        std::vector<std::pair<size_t, int>> rows;
        for (size_t i = 0; i < settings.size(); i++)
            for (int c = 0; c < settings[i].components; c++)
                rows.emplace_back(i, c);
        // the keys are polled even without rows, so that a key held while the menu opens doesn't fire later
        const bool up = menuUp.repeated(keyboard, now), down = menuDown.repeated(keyboard, now);
        const bool left = menuLeft.repeated(keyboard, now), right = menuRight.repeated(keyboard, now);
        const bool pageUp = menuPageUp.pressed(keyboard), pageDown = menuPageDown.pressed(keyboard);
        const bool toDefault = menuDefault.pressed(keyboard), save = menuSave.pressed(keyboard);
        if (save)
            saveSettings(config);
        if (rows.empty())
            return;
        menuSelection = std::min(menuSelection, rows.size() - 1);
        if (up)
            menuSelection = menuSelection == 0 ? rows.size() - 1 : menuSelection - 1;
        if (down)
            menuSelection = menuSelection + 1 >= rows.size() ? 0 : menuSelection + 1;
        if (pageUp || pageDown)
        {
            // the first row of the effect before or after the selected one's
            const std::string effect = settings[rows[menuSelection].first].effect;
            size_t            row    = menuSelection;
            if (pageDown)
            {
                while (row < rows.size() && settings[rows[row].first].effect == effect)
                    row++;
                menuSelection = row < rows.size() ? row : 0;
            }
            else
            {
                while (row > 0 && settings[rows[row].first].effect == effect)
                    row--;
                const std::string previous = settings[rows[row].first].effect;
                while (row > 0 && settings[rows[row - 1].first].effect == previous)
                    row--;
                menuSelection = row;
            }
        }
        const auto [index, component] = rows[menuSelection];
        if (left || right)
        {
            Setting changed = settings[index];
            changed.nudge(component, right ? 1 : -1, keyboard.isPressed(shiftLeft) || keyboard.isPressed(shiftRight));
            changeSetting(config, changed);
        }
        if (toDefault)
        {
            Setting changed = settings[index];
            changed.values  = changed.defaults;
            changeSetting(config, changed);
            menuMessage(changed.label + " back to its default");
        }
    }
} // namespace vkPost
