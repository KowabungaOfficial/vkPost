#include "runtime_control.hpp"

#include <cstdio>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>

#include <unistd.h>

#include "config.hpp"
#include "config_paths.hpp"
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

    void RuntimeControl::applyConfig(Config* config)
    {
        toggleKey.set(config->getOption<std::string>("toggleKey", "Home"));
        reloadKey.set(config->getOption<std::string>("reloadKey", ""));
        presetKey.set(config->getOption<std::string>("presetKey", ""));
        screenshotKey.set(config->getOption<std::string>("screenshotKey", ""));
        splitKey.set(config->getOption<std::string>("splitKey", ""));
        timingsKey.set(config->getOption<std::string>("timingsKey", ""));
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
        if (showTimings)
        {
            const std::string& times = timingsText.empty() ? timingsUnavailable : timingsText;
            if (!times.empty())
                text += (text.empty() ? "" : "\n\n") + times;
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
        message        = text;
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

        // commands from outside, and what this process shows for them
        if (remoteEnabled)
        {
            const uint64_t now = nowNs();
            if (!remote)
                remote = std::make_unique<RemoteControl>(api);
            const std::vector<std::string> commands = remote->poll(now);
            for (const auto& command : commands)
                runCommand(command, reload, preset);
            commandsDone += commands.size();
            // a preset switch or reload happens after this returns, so the state after commands goes out next frame
            if (commands.empty() && (publishNextFrame || now - lastPublishNs > 100000000))
            {
                lastPublishNs = now;
                remote->publish(stateText(config));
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

        return reload ? Action::Reload : preset ? Action::NextPreset : Action::None;
    }

    std::string RuntimeControl::takePresetRequest()
    {
        std::string request = std::move(presetRequest);
        presetRequest.clear();
        return request;
    }

    void RuntimeControl::runCommand(const std::string& command, bool& reload, bool& preset)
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
        return "pid=" + std::to_string(getpid()) + "\napp=" + config->getAppName() + "\napi=" + api + "\neffects="
               + (effectsEnabled ? "on" : "off") + "\npreset=" + config->getActivePreset() + "\npresets=" + presets
               + "\nchain=" + chain + "\nsplit=" + (splitView ? "on" : "off") + "\ntimings=" + (showTimings ? "on" : "off")
               + "\nversion=" VKPOST_VERSION "\ncommands=" + std::to_string(commandsDone) + "\n";
    }

    void RuntimeControl::reportScreenshots()
    {
        for (const auto& result : ScreenshotWriter::takeResults())
        {
            notify(result, result.rfind("screenshot saved", 0) != 0);
        }
    }
} // namespace vkPost
