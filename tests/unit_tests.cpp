// Unit tests for the parts of vkPost that don't need a GPU: config parsing, config reloading, LUT parsing, key bindings.
// Run with: meson setup build -Dtests=true && meson test -C build

#include "app_info.hpp"
#include "depth_tracker.hpp"
#include "config.hpp"
#include "crash_guard.hpp"
#include "guarded.hpp"
#include "disk_cache.hpp"
#include "keyboard_input.hpp"
#include "logger.hpp"
#include "lut_cube.hpp"
#include "pixels.hpp"
#include "reshade_common.hpp"
#include "retroarch_common.hpp"
#include "remote_control.hpp"
#include "reshade_preset.hpp"
#include "reshade_uniforms.hpp"
#include "performance_mode.hpp"
#include "run_record.hpp"
#include "runtime_control.hpp"
#include "setting_check.hpp"
#include "settings.hpp"
#include "larger_screen.hpp"
#include "wine_window.hpp"
#include "gl/own_size.hpp"
#include "supersampling.hpp"
#include "proton_scale.hpp"
#include "effect_params.hpp"
#include "frame_limiter.hpp"
#include "gamepad_input.hpp"
#include "reshade/effect_codegen.hpp"
#include "reshade/effect_parser.hpp"
#include "reshade/effect_preprocessor.hpp"
#include "avif_writer.hpp"
#include "translations.hpp"
#include "icc_profile.hpp"
#include "sampler_settings.hpp"
#include "screenshot.hpp"
#include "texture_settings.hpp"
#include "upscaling.hpp"
#include "presentation.hpp"
#include "number_text.hpp"
#include "test_locale.hpp"

#include <array>
#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <csetjmp>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include <fcntl.h>
#include <linux/input.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace vkPost
{
    Logger Logger::s_instance;
}

using namespace vkPost;
namespace fs = std::filesystem;

namespace
{
    int failures = 0;
    int checks   = 0;

#define CHECK(cond) \
    do \
    { \
        checks++; \
        if (!(cond)) \
        { \
            failures++; \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond << std::endl; \
        } \
    } while (false)

// the same, and says what there was
#define CHECK_MSG(cond, text) \
    do \
    { \
        checks++; \
        if (!(cond)) \
        { \
            failures++; \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond ": " << (text) << std::endl; \
        } \
    } while (false)

    template<typename F>
    bool throws(F f)
    {
        try
        {
            f();
        }
        catch (const std::exception&)
        {
            return true;
        }
        return false;
    }

    // A temporary directory that is used as working directory, XDG_CONFIG_HOME and XDG_DATA_HOME,
    // so that no config of the machine running the tests is picked up
    struct Sandbox
    {
        fs::path dir;
        fs::path oldCwd;

        Sandbox()
        {
            char pattern[] = "/tmp/vkpost-test-XXXXXX";
            dir            = mkdtemp(pattern);
            oldCwd         = fs::current_path();
            fs::current_path(dir);
            fs::create_directories(dir / "config");
            fs::create_directories(dir / "data");
            setenv("XDG_CONFIG_HOME", (dir / "config").c_str(), 1);
            setenv("XDG_DATA_HOME", (dir / "data").c_str(), 1);
            setenv("XDG_CACHE_HOME", (dir / "cache").c_str(), 1);
            unsetenv("VKPOST_CONFIG_FILE");
            unsetenv("VKPOST_CONFIG");
            unsetenv("VKBASALT_CONFIG_FILE");
            unsetenv("VKBASALT_CONFIG");
            setenv("VKPOST_APP_NAME", "UnitTestApp", 1);
        }

        ~Sandbox()
        {
            fs::current_path(oldCwd);
            fs::remove_all(dir);
        }

        void write(const fs::path& relative, const std::string& content)
        {
            fs::create_directories((dir / relative).parent_path());
            std::ofstream(dir / relative, std::ios::binary) << content;
        }
    };

    std::string readFile(const fs::path& path)
    {
        std::ifstream     file(path, std::ios::binary);
        std::stringstream content;
        content << file.rdbuf();
        return content.str();
    }

    void testConfigOverridesAndSaving()
    {
        // the text of a config with options set: existing ones keep their comments, commented-out ones are uncommented,
        // others go to the end of their section, before the next one
        const std::string text = "# vkPost config\n"
                                 "effects = cas\n"
                                 "casSharpness = 0.4 # how sharp\n"
                                 "#lutDither = on\n"
                                 "\n"
                                 "[sharp]\n"
                                 "casSharpness = 1.0\n"
                                 "\n"
                                 "[soft]\n"
                                 "casSharpness = 0.1\n";
        CHECK(setConfigOptionsInText(text, "", {{"casSharpness", "0.6"}, {"lutDither", "off"}, {"grainSize", "2"}})
              == "# vkPost config\n"
                 "effects = cas\n"
                 "casSharpness = 0.6  # how sharp\n"
                 "lutDither = off\n"
                 "grainSize = 2\n"
                 "\n"
                 "[sharp]\n"
                 "casSharpness = 1.0\n"
                 "\n"
                 "[soft]\n"
                 "casSharpness = 0.1\n");
        CHECK(setConfigOptionsInText(text, "sharp", {{"casSharpness", "1.5"}, {"Vibrance.Vibrance", "0.3"}})
              == "# vkPost config\n"
                 "effects = cas\n"
                 "casSharpness = 0.4 # how sharp\n"
                 "#lutDither = on\n"
                 "\n"
                 "[sharp]\n"
                 "casSharpness = 1.5\n"
                 "Vibrance.Vibrance = 0.3\n"
                 "\n"
                 "[soft]\n"
                 "casSharpness = 0.1\n");
        // a new section at the end, values with spaces in quotes, Windows line endings stay
        CHECK(setConfigOptionsInText("effects = cas\r\n", "new", {{"lutFile", "/my luts/a.cube"}})
              == "effects = cas\r\n\r\n[new]\r\nlutFile = \"/my luts/a.cube\"\r\n");
        CHECK(setConfigOptionsInText("", "", {{"casSharpness", "0.5"}}) == "casSharpness = 0.5\n");
        // a section that's there twice: the reader takes the later value, so both parts get it; a new option goes into
        // the last part. [] isn't a section (the reader ignores it): its options stay where they are
        CHECK(setConfigOptionsInText("[a]\nk = 1\n[b]\n[a]\nk = 2\n", "a", {{"k", "5"}, {"n", "1"}}) == "[a]\nk = 5\n[b]\n[a]\nk = 5\nn = 1\n");
        CHECK(setConfigOptionsInText("x = 1\n[]\nk = 1\n", "", {{"k", "5"}}) == "x = 1\n[]\nk = 5\n");

        Sandbox sandbox;
        sandbox.write("config/vkPost/vkPost.conf", text);
        setenv("VKPOST_CONFIG", "grainSize=3", 1);
        Config config;
        // overrides win over the files, VKPOST_CONFIG and the presets, and stay through reloads and preset switches
        config.setOverride("casSharpness", "0.9");
        config.setOverride("grainSize", "1.5");
        CHECK(config.getOption<float>("casSharpness") == 0.9f);
        CHECK(config.setActivePreset("sharp"));
        CHECK(config.getOption<float>("casSharpness") == 0.9f);
        CHECK(*config.findConfiguredOption("casSharpness") == "1.0");
        config.reload();
        CHECK(config.getOption<float>("grainSize") == 1.5f);
        CHECK(config.removeOverride("casSharpness") && !config.removeOverride("casSharpness"));
        CHECK(config.getOption<float>("casSharpness") == 1.0f);

        // saved into the active preset's section of the file in use, which wins over VKPOST_CONFIG
        const Config::SaveResult saved = config.saveOptions({{"casSharpness", "1.2"}, {"grainSize", "2"}});
        CHECK(saved.saved && saved.section == "sharp" && saved.path == (sandbox.dir / "config/vkPost/vkPost.conf").string());
        CHECK(saved.shadowed.empty());
        const std::string written = readFile(sandbox.dir / "config/vkPost/vkPost.conf");
        CHECK(written.find("[sharp]\ncasSharpness = 1.2\ngrainSize = 2\n") != std::string::npos);
        CHECK(written.find("# vkPost config\neffects = cas\ncasSharpness = 0.4 # how sharp\n") == 0);
        CHECK(config.fileChanged());
        config.reload();
        CHECK(config.getOption<float>("casSharpness") == 1.2f);
        config.removeOverride("grainSize");
        CHECK(config.getOption<float>("grainSize") == 2.0f);
        // outside of the presets VKPOST_CONFIG still wins for its options
        CHECK(config.setActivePreset("") && config.getOption<float>("grainSize") == 3.0f);
        const Config::SaveResult outside = config.saveOptions({{"grainSize", "2"}, {"grainIntensity", "0.5"}});
        CHECK(outside.saved && outside.shadowed == std::vector<std::string>{"grainSize"});
        unsetenv("VKPOST_CONFIG");

        // a config that is a link (kept with other dotfiles): the file it points to gets the changes, the link stays
        {
            Sandbox linked;
            linked.write("dotfiles/vkPost.conf", "effects = cas\ncasSharpness = 0.4\n");
            fs::create_directories(linked.dir / "config/vkPost");
            fs::create_symlink(linked.dir / "dotfiles/vkPost.conf", linked.dir / "config/vkPost/vkPost.conf");
            Config                   linkConfig;
            const Config::SaveResult throughLink = linkConfig.saveOptions({{"casSharpness", "0.8"}});
            CHECK(throughLink.saved && throughLink.path == (linked.dir / "config/vkPost/vkPost.conf").string());
            CHECK(fs::is_symlink(linked.dir / "config/vkPost/vkPost.conf"));
            CHECK(readFile(linked.dir / "dotfiles/vkPost.conf") == "effects = cas\ncasSharpness = 0.8\n");
        }

        // a full disk (here: files can't get larger than the config is): nothing is saved, and nothing is lost
        const auto withFullDisk = [](const fs::path& file, auto&& save) {
            rlimit before = {}, small = {};
            getrlimit(RLIMIT_FSIZE, &before);
            small          = before;
            small.rlim_cur = fs::file_size(file);
            const auto old = signal(SIGXFSZ, SIG_IGN);
            setrlimit(RLIMIT_FSIZE, &small);
            const Config::SaveResult result = save();
            setrlimit(RLIMIT_FSIZE, &before);
            signal(SIGXFSZ, old);
            return result;
        };
        {
            Sandbox full;
            full.write("config/vkPost/vkPost.conf", "effects = cas\ncasSharpness = 0.4\n");
            Config                   fullConfig;
            const Config::SaveResult result = withFullDisk(full.dir / "config/vkPost/vkPost.conf", [&] { return fullConfig.saveOptions({{"lutStrength", "0.25"}}); });
            CHECK(!result.saved && result.error.find("can't write") == 0);
            CHECK(readFile(full.dir / "config/vkPost/vkPost.conf") == "effects = cas\ncasSharpness = 0.4\n");
            CHECK(std::distance(fs::directory_iterator(full.dir / "config/vkPost"), fs::directory_iterator()) == 1);
        }

        // a config file that can't be written is copied to the user's config with the changes, which is used instead
        // of it from then on (root can write anything)
        if (geteuid() == 0)
            return;
        Sandbox other;
        other.write("data/vkPost/vkPost.conf", "effects = cas\ncasSharpness = 0.4\n");
        fs::permissions(other.dir / "data/vkPost/vkPost.conf", fs::perms::owner_read);
        Config                   systemConfig;
        const Config::SaveResult copied = systemConfig.saveOptions({{"casSharpness", "0.7"}});
        fs::permissions(other.dir / "data/vkPost/vkPost.conf", fs::perms::owner_read | fs::perms::owner_write);
        CHECK(copied.saved && copied.path == (other.dir / "config/vkPost/vkPost.conf").string());
        CHECK(readFile(other.dir / "config/vkPost/vkPost.conf") == "effects = cas\ncasSharpness = 0.7\n");
        CHECK(readFile(other.dir / "data/vkPost/vkPost.conf") == "effects = cas\ncasSharpness = 0.4\n");
        Config next;
        CHECK(next.getOption<float>("casSharpness") == 0.7f);

        // a file that can be written in a folder that can't: written in place
        Sandbox folder;
        folder.write("fixed/vkPost.conf", "effects = cas\n");
        fs::permissions(folder.dir / "fixed", fs::perms::owner_read | fs::perms::owner_exec);
        setenv("VKPOST_CONFIG_FILE", (folder.dir / "fixed/vkPost.conf").c_str(), 1);
        Config                   fixedConfig;
        const Config::SaveResult inPlace = fixedConfig.saveOptions({{"casSharpness", "0.6"}});
        CHECK(inPlace.saved && readFile(folder.dir / "fixed/vkPost.conf") == "effects = cas\ncasSharpness = 0.6\n");

        // and a full disk then: what was there comes back
        const Config::SaveResult full = withFullDisk(folder.dir / "fixed/vkPost.conf", [&] { return fixedConfig.saveOptions({{"lutStrength", "0.25"}}); });
        CHECK(!full.saved && full.error.find("can't write") == 0 && readFile(folder.dir / "fixed/vkPost.conf") == "effects = cas\ncasSharpness = 0.6\n");
        // shorter than before: nothing of the old one is left at its end
        CHECK(fixedConfig.saveOptions({{"casSharpness", "1"}}).saved && readFile(folder.dir / "fixed/vkPost.conf") == "effects = cas\ncasSharpness = 1\n");
        // it can't be read: not replaced by one with only the new values
        fs::permissions(folder.dir / "fixed/vkPost.conf", fs::perms::owner_write);
        const Config::SaveResult unread = fixedConfig.saveOptions({{"casSharpness", "0.3"}});
        fs::permissions(folder.dir / "fixed/vkPost.conf", fs::perms::owner_read | fs::perms::owner_write);
        CHECK(!unread.saved && unread.error.find("can't read") == 0 && readFile(folder.dir / "fixed/vkPost.conf") == "effects = cas\ncasSharpness = 1\n");

        // a config chosen with VKPOST_CONFIG_FILE that can't be written isn't copied: the copy wouldn't be used
        fs::permissions(folder.dir / "fixed/vkPost.conf", fs::perms::owner_read);
        Config                   chosenConfig;
        const Config::SaveResult refused = chosenConfig.saveOptions({{"casSharpness", "0.5"}});
        fs::permissions(folder.dir / "fixed", fs::perms::owner_all);
        fs::permissions(folder.dir / "fixed/vkPost.conf", fs::perms::owner_read | fs::perms::owner_write);
        unsetenv("VKPOST_CONFIG_FILE");
        CHECK(!refused.saved && refused.error.find("can't write") == 0 && !fs::exists(folder.dir / "config/vkPost/vkPost.conf"));
    }

    void testSettings()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas:smaa:lut\ncasSharpness = 0.7\nsmaaEdgeDetection = color\nlutDither = off\n");
        Config config;

        // the built-in effects' settings with their values from the config
        auto cas = builtinSettings(&config, "cas", "cas");
        CHECK(!cas.empty() && cas[0].key == "casSharpness" && cas[0].values[0] == 0.7 && cas[0].configValue() == "0.7");
        CHECK(!cas[0].isDefault());
        auto smaa = builtinSettings(&config, "smaa", "smaa");
        CHECK(smaa[0].key == "smaaEdgeDetection" && smaa[0].type == Setting::Type::Choice && smaa[0].shownValue(0) == "color");
        smaa[0].nudge(0, 1, false);
        CHECK(smaa[0].configValue() == "depth");
        smaa[0].nudge(0, 1, false); // round and round
        CHECK(smaa[0].configValue() == "luma");
        auto lut = builtinSettings(&config, "lut", "lut");
        auto dither = std::find_if(lut.begin(), lut.end(), [](const Setting& s) { return s.key == "lutDither"; });
        CHECK(dither != lut.end() && dither->configValue() == "off");

        // steps on the grid of the step, within the range; Shift is ten steps
        Setting sharpness = cas[0];
        sharpness.nudge(0, 1, false);
        CHECK(sharpness.configValue() == "0.75");
        sharpness.nudge(0, 1, true);
        CHECK(sharpness.configValue() == "1.25");
        for (int i = 0; i < 100; i++)
            sharpness.nudge(0, 1, true);
        CHECK(sharpness.values[0] == sharpness.max);

        // values as the config writes them
        Setting vector;
        vector.type       = Setting::Type::Float;
        vector.components = 3;
        vector.values     = {0, 0, 0};
        CHECK(vector.parse("0.5, 1,2") && vector.configValue() == "0.5,1,2");
        {
            auto setting = [&](const char* key) {
                Setting found;
                CHECK(findBuiltinSetting(&config, key, found));
                return found;
            };
            // a value that the menu doesn't offer: one step further out stays there, a step back comes nearer
            Setting soft = setting("casSharpness");
            CHECK(soft.parse("-0.5"));
            soft.nudge(0, -1, false);
            CHECK(soft.configValue() == "-0.5");
            soft.nudge(0, 1, false);
            CHECK(soft.configValue() == "-0.45");
            // between two steps
            Setting fps = setting("fpsLimit"), edge = setting("fxaaQualityEdgeThresholdMin");
            CHECK(fps.parse("59.94") && fps.configValue() == "59.94" && fps.shownValue(0) == "59.94" && fps.parse("60") && fps.shownValue(0) == "60");
            CHECK(edge.shownValue(0) == "0.0312" && edge.parse("0.031") && edge.shownValue(0) == "0.031" && setting("casSharpness").parse("0.5f"));
            // the words an effect takes, too
            Setting upscale = setting("upscale"), frames = setting("frameGeneration"), type = setting("colorblindType");
            CHECK(upscale.parse("TAAU") && upscale.configValue() == "temporal" && upscale.parse("on") && upscale.configValue() == "fsr" && !upscale.parse("dlss"));
            CHECK(frames.parse("4x") && frames.configValue() == "4" && frames.parse("auto") && frames.configValue() == "adaptive");
            CHECK(type.parse("protan") && type.configValue() == "protanopia");
            // the sharpening of NIS and of temporal upscaling is less, and integer upscaling begins at half the size
            CHECK(setting("upscaleSharpness").values[0] == 0.8 && setting("renderScale").values[0] == 0.75);
            config.setOverride("upscale", "nis");
            CHECK(setting("upscaleSharpness").values[0] == 0.5 && setting("upscaleSharpness").isDefault() && setting("renderScale").values[0] == 0.75);
            config.setOverride("upscale", "nearest");
            CHECK(setting("upscaleSharpness").values[0] == 0.8 && setting("renderScale").values[0] == 0.5);
            config.removeOverride("upscale");
            // whole numbers, also written as 32.0
            config.setOverride("smaaMaxSearchSteps", "8.0");
            config.setOverride("smaaCornerRounding", "x");
            CHECK(config.getOption<int32_t>("smaaMaxSearchSteps", 32) == 8 && config.getOption<int32_t>("smaaCornerRounding", 25) == 25);
            config.removeOverride("smaaMaxSearchSteps");
            config.removeOverride("smaaCornerRounding");
        }
        CHECK(!vector.parse("0.5,1") && !vector.parse("a,b,c"));
        Setting flag;
        flag.type   = Setting::Type::Bool;
        flag.values = {0};
        CHECK(flag.parse("yes") && flag.configValue() == "on" && !flag.parse("maybe"));

        // the menu: the selected row is marked, changed settings have a *, a long list shows a window around the selection
        // (with markup: the title is the header, the selected line on a red strip with the arrow, the keys gray)
        const std::string menu  = settingsMenuText(cas, 1, "vkPost settings", {"casDenoise"}, "saved");
        const std::string plain = plainText(menu);
        CHECK(plain.find("> casDenoise") != std::string::npos && plain.find("0.00 *") != std::string::npos);
        CHECK(plain.find("\nsaved") != std::string::npos && plain.rfind("vkPost settings\n", 0) == 0);
        CHECK(menu[0] == TextTitle && menu.find(std::string("\n") + TextSelected + TextArrow + " casDenoise") != std::string::npos);
        CHECK(menu.find(std::string("\n") + TextMuted + "Up/Down") != std::string::npos);
        // a shader's label can't bring markup of its own
        std::vector<Setting> odd = {cas[0]};
        odd[0].label = std::string("a") + TextTitle + "b" + TextArrow;
        CHECK(plainText(settingsMenuText(odd, 5, "t", {}, "")).find("a?b?") != std::string::npos);
        std::vector<Setting> many;
        for (int i = 0; i < 40; i++)
        {
            Setting s  = cas[0];
            s.label    = "setting" + std::to_string(i);
            s.key      = s.label;
            many.push_back(s);
        }
        const std::string window = plainText(settingsMenuText(many, 30, "t", {}, ""));
        CHECK(window.find("> setting30") != std::string::npos && window.find("setting5 ") == std::string::npos && window.find("...") != std::string::npos);

        // the settings file: a line per setting
        CHECK(settingsText(smaa).find("smaa\tsmaaEdgeDetection\tchoice\t1\tluma\t") == 0);

        // commands: set (a known setting checks its value), unset, reset, save into the config file
        RuntimeControl control;
        control.applyConfig(&config);
        std::vector<Setting> all = cas;
        all.insert(all.end(), smaa.begin(), smaa.end());
        control.setSettings(all);
        bool reload = false, preset = false;
        control.runCommand("set casSharpness=1.1 lutFile=\"/my luts/a.cube\" casDenoise=nonsense", reload, preset, &config);
        CHECK(config.getOption<float>("casSharpness") == 1.1f && config.getOption<std::string>("lutFile") == "/my luts/a.cube");
        CHECK(config.findOverride("casDenoise") == nullptr);
        // an option of a built-in effect that isn't in use is checked too (it would be saved as it is), numbers with
        // something after them aren't numbers, and a value without a key is no setting
        control.runCommand("set colorGamma=-inf colorSaturation=0.5x vignetteStrength=nan grainSize=2 =3", reload, preset, &config);
        CHECK(config.findOverride("colorGamma") == nullptr && config.findOverride("colorSaturation") == nullptr);
        CHECK(config.findOverride("vignetteStrength") == nullptr && config.findOverride("grainSize") != nullptr);
        CHECK(config.findOverride("") == nullptr);
        control.runCommand("unset grainSize", reload, preset, &config);
        Setting gamma;
        CHECK(findBuiltinSetting(&config, "colorGamma", gamma) && gamma.parse("2") && !gamma.parse("2x") && !findBuiltinSetting(&config, "nope", gamma));
        bool                     all_ = false;
        std::vector<std::string> names = control.takeRebuild(all_);
        CHECK(all_ && names == std::vector<std::string>{"cas"}); // lutFile isn't a setting: everything is built again
        control.runCommand("unset lutFile", reload, preset, &config);
        CHECK(config.findOverride("lutFile") == nullptr);
        CHECK(control.stateText(&config).find("\nchanged=casSharpness\n") != std::string::npos);
        control.runCommand("save", reload, preset, &config);
        CHECK(config.getOverrides().empty());
        CHECK(readFile(sandbox.dir / "vkPost.conf") == "effects = cas:smaa:lut\ncasSharpness = 1.1\nsmaaEdgeDetection = color\nlutDither = off\n");
        control.runCommand("set casSharpness=0.2", reload, preset, &config);
        control.runCommand("reset", reload, preset, &config);
        CHECK(config.getOverrides().empty() && !reload);
        // back to the value before the change (Backspace on a default, Right and then Left): no change left to save
        const auto denoise = std::find_if(all.begin(), all.end(), [](const Setting& s) { return s.key == "casDenoise"; });
        CHECK(denoise != all.end());
        const std::string before = denoise->configValue();
        control.runCommand("set casDenoise=0.55", reload, preset, &config);
        CHECK(config.findOverride("casDenoise") != nullptr);
        control.runCommand("set casDenoise=" + before, reload, preset, &config);
        CHECK(config.findOverride("casDenoise") == nullptr);
        control.runCommand("set casDenoise=" + before, reload, preset, &config);
        CHECK(config.findOverride("casDenoise") == nullptr);
        control.runCommand("menu on", reload, preset, &config);
        CHECK(control.menuOpen);
        control.runCommand("menu", reload, preset, &config);
        CHECK(!control.menuOpen);
    }

    void testConfigParsing()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf",
                      "\xEF\xBB\xBF"
                      "effects = smaa:cas\r\n"
                      "casSharpness = 0.75\r\n"
                      "# a comment\r\n"
                      "lutFile = \"/path with spaces/my # lut.cube\" # trailing comment\r\n"
                      "enableOnLaunch = off\r\n"
                      "flag2 = YES\r\n"
                      "smaaMaxSearchSteps = 64\r\n"
                      "badInt = 12abc\r\n"
                      "badFloat = 0.5x\r\n"
                      "colorGamma = 1.2f\r\n"
                      "emptyValue = \r\n");

        Config config;
        CHECK(config.getConfigFilePath() == "vkPost.conf");

        auto effects = config.getOption<std::vector<std::string>>("effects");
        CHECK(effects.size() == 2 && effects[0] == "smaa" && effects[1] == "cas");
        CHECK(config.getOption<float>("casSharpness", 0.0f) == 0.75f);
        CHECK(config.getOption<std::string>("lutFile") == "/path with spaces/my # lut.cube");
        CHECK(config.getOption<bool>("enableOnLaunch", true) == false);
        CHECK(config.getOption<bool>("flag2", false) == true);
        CHECK(config.getOption<int32_t>("smaaMaxSearchSteps", 0) == 64);
        CHECK(config.getOption<int32_t>("badInt", 7) == 7);     // invalid values keep the default
        CHECK(config.getOption<float>("badFloat", 2.0f) == 2.0f);
        CHECK(config.getOption<float>("colorGamma", 1.0f) == 1.2f);
        CHECK(!config.hasOption("emptyValue"));
        CHECK(config.getOption<std::string>("missing", "default") == "default");
    }

    void testBuiltinEffectNames()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = Vignette:CAS:grain:rcas:Vibrance\nVignette = /shaders/SweetFX/Vignette.fx\n"
                                     "Vibrance = /shaders/Vibrance.fx\ngrainIntensity = 0.5\n");
        Config config;
        // a built-in name set to a shader in the config is that shader, as before 0.9.0 added the built-in vignette
        CHECK(builtinEffectName(&config, "Vignette") == "");
        // built-in names in any letter case, and those whose name is only a prefix of options
        CHECK(builtinEffectName(&config, "CAS") == "cas");
        CHECK(builtinEffectName(&config, "grain") == "grain");
        CHECK(builtinEffectName(&config, "rcas") == "rcas");
        CHECK(builtinEffectName(&config, "Vibrance") == "");
        CHECK(builtinEffectName(&config, "SMAA") == "smaa");
        CHECK(builtinEffectName(nullptr, "vignette") == "vignette");
    }

    void testEnvOverrides()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\ncasSharpness = 0.1\n");
        setenv("VKPOST_CONFIG", "effects=fxaa:smaa;casSharpness=0.9;;broken", 1);

        Config config;
        auto   effects = config.getOption<std::vector<std::string>>("effects");
        CHECK(effects.size() == 2 && effects[0] == "fxaa");
        CHECK(config.getOption<float>("casSharpness") == 0.9f);
        unsetenv("VKPOST_CONFIG");

        // vkBasalt style variable as a fallback
        setenv("VKBASALT_CONFIG", "casSharpness=0.3", 1);
        Config vkBasaltConfig;
        CHECK(vkBasaltConfig.getOption<float>("casSharpness") == 0.3f);
        setenv("VKPOST_CONFIG", "casSharpness=0.7", 1);
        Config both;
        CHECK(both.getOption<float>("casSharpness") == 0.7f);
        unsetenv("VKPOST_CONFIG");
        unsetenv("VKBASALT_CONFIG");
    }

    void testFloatParsingIgnoresLocale()
    {
        // games can set a locale where the decimal separator is a comma
        const std::string before    = std::setlocale(LC_ALL, nullptr);
        const char* locales[] = {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "C.UTF-8"};
        for (const char* locale : locales)
        {
            if (std::setlocale(LC_ALL, locale))
                break;
        }

        Sandbox sandbox;
        sandbox.write("vkPost.conf", "casSharpness = 0.25\n");
        Config config;
        CHECK(config.getOption<float>("casSharpness") == 0.25f);

        sandbox.write("test.cube", "LUT_3D_SIZE 2\n0.5 0.25 0.0\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n");
        LutCube cube((sandbox.dir / "test.cube").string());
        CHECK(cube.colorCube[0] == 128 && cube.colorCube[1] == 64 && cube.colorCube[2] == 0);

        std::setlocale(LC_ALL, before.c_str());

        // what vkPost writes, also where C++'s own locale has a comma and dots between thousands
        struct Comma : std::numpunct<char>
        {
            char        do_decimal_point() const override { return ','; }
            char        do_thousands_sep() const override { return '.'; }
            std::string do_grouping() const override { return "\3"; }
        };
        const std::locale old = std::locale::global(std::locale(std::locale::classic(), new Comma));
        CHECK(numberText(1234.5, 6) == "1234.5" && numberText(0.1f, 9, std::ios_base::scientific) == "1.000000015e-01" && numberText(2.0 / 3, 2, std::ios_base::fixed) == "0.67");
        CHECK(lowerCase("ABCXYZI[@`{\xc4") == "abcxyzi[@`{\xc4");
        std::locale::global(old);
    }

    // a file can't use up the stack: nested expressions and statements have a limit
    void testReshadeNesting()
    {
        const auto compiles = [](const std::string& statement, std::string* errors = nullptr) {
            reshadefx::preprocessor preprocessor;
            preprocessor.append_string("float f(float a) { float q[2] = { 1, 2 }; " + statement + " return a; }\n", "test.fx");
            reshadefx::parser parser;
            parser.set_codegen_spirv(true, false, true, false, true);
            const bool parsed = parser.parse(preprocessor.output());
            if (errors)
                *errors = parser.errors();
            return parsed;
        };
        const auto times = [](int n, const std::string& text) {
            std::string all;
            for (int i = 0; i < n; i++)
                all += text;
            return all;
        };
        struct
        {
            std::string open, middle, close;
        } const nested[] = {{"a = ", "1;", ""}, {"(", "1", ")"}, {"- ", "1", ""}, {"abs(", "a", ")"}, {"(float)", "1", ""}, {"q[(int) ", "0", "]"}, {"a > 0 ? 1 : ", "1", ""}};
        for (const auto& kind : nested)
        {
            const bool        statement = kind.close.empty() && kind.middle == "1;";
            const std::string before = statement ? "" : "a = ", after = statement ? "" : ";";
            std::string       errors;
            const bool few = compiles(before + times(30, kind.open) + kind.middle + times(30, kind.close) + after, &errors);
            CHECK(few);
            if (!few)
                std::cerr << errors << std::endl;
            CHECK(!compiles(before + times(20000, kind.open) + kind.middle + times(20000, kind.close) + after, &errors));
            CHECK(errors.find("nested too deeply") != std::string::npos && errors.size() < 10000);
        }
        for (const std::string statement : {"if (a > 0) ", "for (int i = 0; i < 1; i++) ", "if (a > 5) a = 1; else "})
        {
            std::string errors;
            CHECK(compiles(times(30, statement) + "a = 1;"));
            CHECK(!compiles(times(20000, statement) + "a = 1;", &errors));
            CHECK(errors.find("nested too deeply") != std::string::npos && errors.size() < 10000);
        }
        std::string errors;
        CHECK(!compiles("float w[2] = " + times(20000, "{") + "1" + times(20000, "}") + ";", &errors) && errors.size() < 10000);
        // one after the other is fine, however many
        CHECK(compiles("a = " + times(20000, "a + ") + "1;"));
        CHECK(compiles(times(20000, "{ }")));
    }

    // packages install /etc/vkPost.conf: the user's own configs, also vkBasalt ones (e.g. from GOverlay), must win over it
    void testUserConfigsBeforeSystemConfigs()
    {
        Sandbox     sandbox;
        Config      config;
        const auto  paths   = config.getConfigSearchPaths();
        const auto  inUser  = [&](const std::string& path) { return path.front() != '/' || path.rfind(sandbox.dir.string(), 0) == 0; };
        const auto  find    = [&](const std::string& path) { return std::find(paths.begin(), paths.end(), path); };
        const auto  userBasalt  = find((sandbox.dir / "config/vkBasalt/vkBasalt.conf").string());
        const auto  firstSystem = std::find_if(paths.begin(), paths.end(), [&](const std::string& path) { return !inUser(path); });
        CHECK(userBasalt != paths.end());
        CHECK(firstSystem != paths.end());
        CHECK(userBasalt < firstSystem);
        CHECK(std::all_of(firstSystem, paths.end(), [&](const std::string& path) { return !inUser(path); }));
        // among the system configs, vkPost ones come first
        const auto firstSystemBasalt = std::find_if(firstSystem, paths.end(), [](const std::string& path) { return path.find("vkBasalt") != std::string::npos; });
        CHECK(std::none_of(firstSystemBasalt, paths.end(), [](const std::string& path) { return path.find("vkPost") != std::string::npos; }));
    }

    void testSearchOrderAndVkBasaltFallback()
    {
        Sandbox sandbox;

        // nothing at all: defaults, no crash
        {
            Config config;
            if (!config.getConfigFilePath().empty())
            {
                std::cout << "skipping search order tests, this machine has a system wide config: " << config.getConfigFilePath() << std::endl;
                return;
            }
        }

        // only a vkBasalt config exists (e.g. written by GOverlay)
        sandbox.write("config/vkBasalt/vkBasalt.conf", "effects = smaa\n");
        {
            Config config;
            CHECK(config.getConfigFilePath() == (sandbox.dir / "config/vkBasalt/vkBasalt.conf").string());
            CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "smaa");
        }

        // a vkPost config wins over it
        sandbox.write("config/vkPost/vkPost.conf", "effects = cas\n");
        {
            Config config;
            CHECK(config.getConfigFilePath() == (sandbox.dir / "config/vkPost/vkPost.conf").string());
        }

        // a per game config wins over the user config
        sandbox.write("vkPost.conf", "effects = fxaa\n");
        {
            Config config;
            CHECK(config.getConfigFilePath() == "vkPost.conf");
        }

        // VKPOST_CONFIG_FILE wins over everything
        sandbox.write("custom.conf", "effects = dls\n");
        setenv("VKPOST_CONFIG_FILE", (sandbox.dir / "custom.conf").c_str(), 1);
        {
            Config config;
            CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "dls");
        }
        unsetenv("VKPOST_CONFIG_FILE");
    }

    void testMissingHome()
    {
        Sandbox     sandbox;
        std::string home = getenv("HOME") ? getenv("HOME") : "";
        unsetenv("HOME");
        unsetenv("XDG_CONFIG_HOME");
        unsetenv("XDG_DATA_HOME");
        {
            Config config; // used to crash with HOME unset
            (void) config;
        }
        if (!home.empty())
            setenv("HOME", home.c_str(), 1);
        CHECK(true);
    }

    void testReload()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\n");
        Config config;
        CHECK(!config.fileChanged());

        // in place modification
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        sandbox.write("vkPost.conf", "effects = smaa\n");
        CHECK(config.fileChanged());
        config.reload();
        CHECK(!config.fileChanged());
        CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "smaa");

        // editors that save to a temporary file and rename it over the config
        sandbox.write("vkPost.conf.tmp", "effects = fxaa\n");
        fs::rename(sandbox.dir / "vkPost.conf.tmp", sandbox.dir / "vkPost.conf");
        CHECK(config.fileChanged());
        config.reload();
        CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "fxaa");

        // the file disappearing for a moment while saving doesn't drop the settings
        fs::remove(sandbox.dir / "vkPost.conf");
        CHECK(!config.fileChanged());

        // a config created after launch is picked up
        Sandbox empty;
        Config  noFile;
        CHECK(!noFile.fileChanged());
        empty.write("vkPost.conf", "effects = deband\n");
        CHECK(noFile.fileChanged());
        noFile.reload();
        CHECK(noFile.getOption<std::vector<std::string>>("effects").at(0) == "deband");
    }

    void testLutCube()
    {
        Sandbox sandbox;

        // Windows line endings, tabs, title, comments and a custom domain
        std::string cube = "TITLE \"test\"\r\n# comment\r\nLUT_3D_SIZE\t2\r\nDOMAIN_MIN -1 -1 -1\r\nDOMAIN_MAX 1 1 1\r\n";
        for (int i = 0; i < 8; i++)
            cube += "-1\t0\t1\r\n";
        sandbox.write("good.cube", cube);
        LutCube good((sandbox.dir / "good.cube").string());
        CHECK(good.size == 2);
        CHECK(good.colorCube.size() == 2 * 2 * 2 * 4);
        CHECK(good.colorCube[0] == 0 && good.colorCube[1] == 128 && good.colorCube[2] == 255 && good.colorCube[3] == 255);

        // values outside the domain are clamped instead of overflowing
        sandbox.write("clamp.cube", "LUT_3D_SIZE 2\n2 -1 .5\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n1 1 1\n");
        LutCube clamp((sandbox.dir / "clamp.cube").string());
        CHECK(clamp.colorCube[0] == 255 && clamp.colorCube[1] == 0 && clamp.colorCube[2] == 128);

        sandbox.write("short.cube", "LUT_3D_SIZE 2\n0 0 0\n");
        CHECK(throws([&] { LutCube((sandbox.dir / "short.cube").string()); }));

        sandbox.write("1d.cube", "LUT_1D_SIZE 2\n0 0 0\n1 1 1\n");
        CHECK(throws([&] { LutCube((sandbox.dir / "1d.cube").string()); }));

        sandbox.write("garbage.cube", "LUT_3D_SIZE 2\n0 zero 0\n");
        CHECK(throws([&] { LutCube((sandbox.dir / "garbage.cube").string()); }));

        CHECK(throws([&] { LutCube((sandbox.dir / "missing.cube").string()); }));
    }

    void testKeyBindings()
    {
        KeyBinding home = parseKeyBinding("Home");
        CHECK(home.valid() && home.keySyms.size() == 1);

        KeyBinding combo = parseKeyBinding("Control_L+Shift_L+F10");
        CHECK(combo.valid() && combo.keySyms.size() == 3);

        CHECK(!parseKeyBinding("").valid());
        CHECK(!parseKeyBinding("none").valid());
        CHECK(!parseKeyBinding("NotAKey").valid());
        CHECK(!parseKeyBinding("Control_L+NotAKey").valid());
        CHECK(!parseKeyBinding("NONE").valid() && !isKeyBinding("none") && !isKeyBinding("NotAKey") && !isKeyBinding("Control_L+NotAKey") && isKeyBinding("Home"));

        // as people write them, in any letter case; a letter is its key with Shift and without
        const std::pair<const char*, const char*> names[] = {
            {"home", "Home"}, {"f12", "F12"}, {"ctrl+F12", "Control_L+F12"}, {"CTRL+shift+F1", "Control_L+Shift_L+F1"}, {"control_r", "Control_R"}, {"Right Ctrl", "Control_R"},
            {"Alt", "Alt_L"}, {"PageUp", "Prior"}, {"Page_Down", "Next"}, {"pgdn", "Next"}, {"Del", "Delete"}, {"ins", "Insert"}, {"Esc", "Escape"}, {"enter", "Return"},
            {"Space", "space"}, {"PrintScreen", "Print"}, {"scrolllock", "Scroll_Lock"}, {"Scroll_Lock", "Scroll_Lock"}, {"Numpad7", "KP_7"}, {"kp_0", "KP_0"}, {"G", "g"},
            {"Backspace", "BackSpace"}, {"win", "Super_L"}, {"KP_Add", "KP_Add"}, {"5", "5"}, {"tab", "Tab"}, {"DOWN", "Down"}, {"minus", "minus"}};
        for (const auto& [name, x11] : names)
            CHECK_MSG(parseKeyBinding(name).valid() && parseKeyBinding(name).keySyms == parseKeyBinding(x11).keySyms, name);

        CHECK(parseKeyBinding("F9").isPartOf(parseKeyBinding("Control_L+F9")) && !parseKeyBinding("Control_L+F9").isPartOf(parseKeyBinding("F9")));
        CHECK(!parseKeyBinding("F9").isPartOf(parseKeyBinding("F9")) && !parseKeyBinding("F9").isPartOf(parseKeyBinding("Control_L+F8")));
        CHECK(!parseKeyBinding("").isPartOf(parseKeyBinding("F9")));
        CHECK(parseGamepadBinding("RB").isPartOf(parseGamepadBinding("Back+RB")) && !parseGamepadBinding("Back+RB").isPartOf(parseGamepadBinding("Back+LB")));
        CHECK(isGamepadBinding("back + rb") && !isGamepadBinding("Back+Jump") && !isGamepadBinding(""));

        // the key that somebody chose for something isn't the default one of something else
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "presetKey = End\n");
        Config         config;
        RuntimeControl control;
        control.applyConfig(&config);
        CHECK(!control.menuKey.binding.valid() && control.presetKey.binding.valid() && control.toggleKey.binding.valid());
        config.setOverride("menuKey", "End");
        control.applyConfig(&config);
        CHECK(control.menuKey.binding.valid() && control.presetKey.binding.valid());
        config.setOverride("menuKey", "Home");
        control.applyConfig(&config);
        CHECK(control.menuKey.binding.valid() && !control.toggleKey.binding.valid());
        config.setOverride("splitKey", "Ctrl+F9");
        config.setOverride("timingsKey", "F9");
        control.applyConfig(&config);
        CHECK(control.timingsKey.longer.size() == 1 && control.splitKey.longer.empty() && control.menuKey.longer.empty());
    }

    // names that are none and values that a setting can't have are found, and nothing else
    void testSettingProblems()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas:mine\nmine = Mine.fx\ncasSharpness = 0.5\n[warm]\ncolorTemprature = 0.5\n");
        Config config;
        auto   problem = [&](const char* key, const char* value) { return settingProblem(&config, key, value); };
        // right ones
        const std::pair<const char*, const char*> right[] = {
            {"casSharpness", "0.5"}, {"casSharpness", "-2"}, {"casSharpness", "0.5f"}, {"casLumaOnly", "Yes"}, {"smaaEdgeDetection", "COLOUR"}, {"smaaEdgeDetection", "1"},
            {"smaaMaxSearchSteps", "32.0"}, {"osd", "1"}, {"osdPosition", "Top-Right"}, {"osdPosition", "bottomleft"}, {"toggleKey", "ctrl+f1"}, {"menuKey", "none"},
            {"toggleButton", "Back+RB"}, {"toggleButton", "off"}, {"toggleMode", "Hold"}, {"language", "de_AT"}, {"language", "pt-BR"}, {"language", "auto"},
            {"renderResolution", "1280x720"}, {"supersampling", "2x"}, {"supersampling", "3840x2160"}, {"supersampling", "1.3"}, {"upscale", "taau"}, {"frameGeneration", "3x"},
            {"frameGeneration", "true"}, {"colorblindType", "deuteranomaly"}, {"lutFile", "anything"}, {"effects", "cas"}, {"hdrCalibration", "peak"},
            // not vkPost's: effects, shaders' settings, and names that only vkBasalt has
            {"mine", "Mine.fx"}, {"Vibrance", "0.3"}, {"Vibrance.Vibrance", "0.3"}, {"crt", "crt/crt-royale.slangp"}, {"CRT_GAMMA", "2.4"}, {"debandAvgdiff", "3.4"},
            {"Strength", "0.5"}, {"screenProfile.DP-1", "a.icc"}, {"desktop.colorSaturation", "1.1"}, {"preset", "warm"}, {"fx", "2"}};
        for (const auto& [key, value] : right)
            CHECK_MSG(problem(key, value).empty(), std::string(key) + " = " + value + ": " + problem(key, value));
        // names that are nearly one
        const std::pair<const char*, const char*> meant[] = {{"casSharpnes", "casSharpness"}, {"cassharpness", "casSharpness"}, {"cas_sharpness", "casSharpness"}, {"smaaTreshold", "smaaThreshold"},
                                                             {"togglekey", "toggleKey"}, {"fpslimit", "fpsLimit"}, {"efects", "effects"}, {"osdPositoin", "osdPosition"},
                                                             {"colorVibrence", "colorVibrance"}, {"frameGenaration", "frameGeneration"}, {"SuperSampling", "supersampling"}};
        for (const auto& [key, other] : meant)
            CHECK_MSG(problem(key, "1") == std::string(key) + " isn't a setting, " + other + " is", problem(key, "1"));
        // values
        CHECK(problem("casSharpness", "0,8") == "casSharpness = 0,8: not a number (0.8 is)");
        const std::pair<const char*, const char*> wrong[] = {{"casSharpness", "strong"}, {"casSharpness", "1.2.3"}, {"casLumaOnly", "maybe"}, {"smaaEdgeDetection", "edges"}, {"osd", "2"},
                                                             {"osdPosition", "middle"}, {"osdScale", "large"}, {"toggleKey", "Hom"}, {"toggleKey", "Ctrl+Nothing"}, {"menuButton", "Back+Jump"},
                                                             {"toggleMode", "toggle"}, {"language", "klingon"}, {"renderResolution", "720p"}, {"supersampling", "a lot"},
                                                             {"screenshotHdrFormat", "jpg"}, {"upscale", "dlss"}, {"fpsLimit", "sixty"}, {"crashGuard", "nope"}};
        for (const auto& [key, value] : wrong)
            CHECK_MSG(problem(key, value).rfind(std::string(key) + " = " + value + ": ", 0) == 0 || std::string(key) == "supersampling", std::string(key) + " = " + value + ": " + problem(key, value));

        // what a game says: what is set now, without the settings of the shaders in use
        RuntimeControl control;
        CHECK(control.configProblems(&config).empty());
        config.setActivePreset("warm");
        CHECK(control.configProblems(&config) == std::vector<std::string>{"colorTemprature isn't a setting, colorTemperature is"});
        Setting uniform;
        uniform.key = "mine.colorTemprature";
        control.settings.push_back(uniform);
        CHECK(control.configProblems(&config).empty());
        config.setOverride("casSharpness", "a lot");
        CHECK(control.configProblems(&config) == std::vector<std::string>{"casSharpness = a lot: not a number"});
        CHECK(config.activeOptions().at("casSharpness") == "a lot" && config.activeOptions().at("colorTemprature") == "0.5" && config.activeOptions().count("effects"));
        // `vkpost set` doesn't take what does nothing
        config.clearOverrides();
        bool reload = false, preset = false;
        control.runCommand("set casSharpnes=1 osdPosition=middle toggleKey=Hom fpsLimit=59.94 osdScale=2", reload, preset, &config);
        CHECK(config.getOverrides().size() == 2 && *config.findOverride("fpsLimit") == "59.94" && *config.findOverride("osdScale") == "2");
        // many of them: the first ones, and how many more
        const std::string text = chainSummary("", {"cas"}, {}, {"one", "two", "three", "four", "five", "six"});
        CHECK_MSG(text == "cas\none\ntwo\nthree\nfour\n... (2 more: vkpost doctor)", text);
    }

    void testAppNames()
    {
        CHECK(detectAppName("/usr/bin/vkcube", {"vkcube", "--c", "5"}) == "vkcube");
        // Wine and Proton: the Windows executable, without .exe, any case
        CHECK(detectAppName("/home/u/.steam/steamapps/common/Proton 9.0/files/bin/wine64-preloader",
                            {"Z:\\home\\u\\Games\\Cyberpunk 2077\\bin\\x64\\Cyberpunk2077.exe", "--launcher-skip"})
              == "Cyberpunk2077");
        CHECK(detectAppName("/usr/bin/wine-preloader", {"C:\\Program Files\\Game\\GAME.EXE"}) == "GAME");
        CHECK(detectAppName("/usr/bin/wine64", {"wine64", "/home/u/setup.exe"}) == "setup");
        CHECK(detectAppName("/usr/bin/wine64", {"wine64", "notepad"}) == "wine64"); // no .exe in sight
        CHECK(detectAppName("", {"/opt/game/game.x86_64"}) == "game.x86_64");
        CHECK(detectAppName("/opt/tool/tool.exe", {}) == "tool");
        CHECK(detectAppName("/usr/bin/x.exe", {"x.exe"}) == "x");

        setenv("VKPOST_APP_NAME", "Override", 1);
        CHECK(currentAppName() == "Override");
        unsetenv("VKPOST_APP_NAME");
        CHECK(currentAppName() == "vkpost-unit-tests");
    }

    void testPresets()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf",
                      "effects = cas\n"
                      "casSharpness = 0.4\n"
                      "preset = soft\n"
                      "[sharp]\n"
                      "casSharpness = 1.0\n"
                      "[ soft preset ] # a comment\n"
                      "effects = smaa:deband\n"
                      "[]\n"
                      "[unclosed\n"
                      "colorGamma = 1.5\n"
                      "[sharp]\n"
                      "effects = cas:color\n");

        Config config;
        CHECK(config.getPresetNames().size() == 2);
        CHECK(config.getPresetNames().at(0) == "sharp" && config.getPresetNames().at(1) == "softpreset");
        CHECK(config.getActivePreset().empty());
        CHECK(config.getOption<std::string>("preset") == "soft"); // read by the layer at start, an unknown name is ignored

        // no preset: the options outside of the sections
        CHECK(config.getOption<float>("casSharpness", 0) == 0.4f);
        CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "cas");

        CHECK(config.setActivePreset("sharp"));
        CHECK(config.getOption<float>("casSharpness", 0) == 1.0f);
        auto sharpEffects = config.getOption<std::vector<std::string>>("effects");
        CHECK(sharpEffects.size() == 2 && sharpEffects[1] == "color"); // the same section twice is merged

        CHECK(config.setActivePreset("softpreset"));
        CHECK(config.getOption<float>("casSharpness", 0) == 0.4f); // not in the preset: from outside of the sections
        CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "smaa");
        CHECK(config.getOption<float>("colorGamma", 1.0f) == 1.5f); // the line after the broken header still counts
        CHECK(config.hasOption("colorGamma"));

        CHECK(!config.setActivePreset("missing"));
        CHECK(config.getActivePreset() == "softpreset");
        CHECK(config.setActivePreset(""));
        CHECK(!config.hasOption("colorGamma"));

        // the active preset survives a reload while it exists
        config.setActivePreset("sharp");
        config.reload();
        CHECK(config.getActivePreset() == "sharp");
        sandbox.write("vkPost.conf", "effects = cas\n[other]\neffects = fxaa\n");
        config.reload();
        CHECK(config.getActivePreset().empty());
        CHECK(config.getPresetNames().size() == 1);
    }

    void testPresetSwitching()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\n[warm]\neffects = color\n[Cold One]\neffects = smaa\n[gray]\neffects = none\n");
        Config config;
        CHECK(config.getPresetNames().size() == 3);
        // next and previous wrap through the settings outside of the presets ("")
        CHECK(switchPreset(&config, "").preset == "warm");
        CHECK(switchPreset(&config, "next").preset == "ColdOne");
        CHECK(switchPreset(&config, "NEXT").preset == "gray");
        CHECK(switchPreset(&config, "next").preset.empty());
        CHECK(switchPreset(&config, "previous").preset == "gray");
        CHECK(switchPreset(&config, "prev").preset == "ColdOne");
        // by name (as the config has it), and default
        PresetSwitch named = switchPreset(&config, "warm");
        CHECK(named.switched && named.preset == "warm" && config.getActivePreset() == "warm");
        CHECK(switchPreset(&config, "default").switched && config.getActivePreset().empty());
        PresetSwitch unknown = switchPreset(&config, "nope");
        CHECK(!unknown.switched && unknown.error == "no preset nope" && config.getActivePreset().empty());
        CHECK(switchToNextPreset(&config) == std::optional<std::string>("warm"));

        sandbox.write("vkPost.conf", "effects = cas\n");
        config.reload();
        PresetSwitch none = switchPreset(&config, "next");
        CHECK(!none.switched && none.error.rfind("no presets", 0) == 0);
    }

    void testCommands()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas:smaa\n[warm]\neffects = color\n");
        Config         config;
        RuntimeControl control;
        control.start(&config, {});
        control.remoteEnabled = false; // only the commands, no folder
        bool reload = false, preset = false;

        control.runCommand("toggle", reload, preset);
        CHECK(!control.effectsEnabled);
        control.runCommand("toggle", reload, preset);
        CHECK(control.effectsEnabled);
        control.runCommand("off", reload, preset);
        CHECK(!control.effectsEnabled);
        control.runCommand("on", reload, preset);
        CHECK(control.effectsEnabled);
        control.runCommand("split", reload, preset);
        CHECK(control.splitView);
        control.runCommand("split on", reload, preset);
        CHECK(control.splitView);
        control.runCommand("split OFF", reload, preset);
        CHECK(!control.splitView);
        control.runCommand("timings on", reload, preset);
        CHECK(control.showTimings);
        control.runCommand("screenshot", reload, preset);
        CHECK(control.screenshotRequested && !reload && !preset);
        control.runCommand("reload", reload, preset);
        CHECK(reload && !preset);
        control.runCommand("preset  Cold One", reload, preset);
        CHECK(preset && control.takePresetRequest() == "Cold One" && control.presetRequest.empty());
        control.runCommand("preset", reload, preset);
        CHECK(control.takePresetRequest().empty()); // the next one
        control.runCommand("dance", reload, preset); // unknown: logged, nothing changes
        CHECK(control.effectsEnabled && control.showTimings);
        // a reload keeps the times turned on with the key or a command, unless the config's showTimings changed
        control.applyConfig(&config);
        CHECK(control.showTimings);
        sandbox.write("vkPost.conf", "effects = cas:smaa\nshowTimings = on\n[warm]\neffects = color\n");
        config.reload();
        control.applyConfig(&config);
        CHECK(control.showTimings);
        control.runCommand("timings off", reload, preset);
        control.applyConfig(&config);
        CHECK(!control.showTimings);
        sandbox.write("vkPost.conf", "effects = cas:smaa\nshowTimings = off\n[warm]\neffects = color\n");
        config.reload();
        control.runCommand("timings on", reload, preset);
        control.applyConfig(&config); // on -> off in the config: off
        CHECK(!control.showTimings);
        control.runCommand("timings on", reload, preset);

        const std::string state = control.stateText(&config);
        CHECK(state.rfind("pid=" + std::to_string(getpid()) + "\n", 0) == 0);
        for (const char* line : {"\napp=UnitTestApp\n", "\napi=vulkan\n", "\neffects=on\n", "\npreset=\n", "\npresets=warm\n",
                                 "\nchain=cas,smaa\n", "\nsplit=off\n", "\ntimings=on\n", "\ncommands=0\n"})
            CHECK(state.find(line) != std::string::npos);
    }

    void testRemoteControl()
    {
        Sandbox     sandbox;
        std::string folder;
        {
            RemoteControl remote("opengl");
            CHECK(remote.folder().empty());
            CHECK(remote.poll(1000000000).empty()); // creates the folder
            folder = remote.folder();
            CHECK(RemoteControl::controlRoot() == (sandbox.dir / "cache/vkPost/control").string());
            CHECK(folder.rfind(RemoteControl::controlRoot() + "/" + std::to_string(getpid()) + "-opengl-", 0) == 0);
            CHECK(fs::is_directory(folder + "/commands") && fs::exists(folder + "/lock"));

            // the lock is taken while it runs
            const int fd = open((folder + "/lock").c_str(), O_RDONLY);
            CHECK(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0);
            close(fd);

            // commands in the order of their file names, one per line; files starting with "." are being written
            std::ofstream(folder + "/commands/200-1") << "preset warm\n";
            std::ofstream(folder + "/commands/100-1") << "toggle\n\n  split on  \n";
            std::ofstream(folder + "/commands/.300-1") << "off\n";
            CHECK(remote.poll(1050000000).empty()); // within 100 ms of the last look
            const auto commands = remote.poll(1200000000);
            CHECK(commands.size() == 3);
            CHECK(commands.size() == 3 && commands[0] == "toggle" && commands[1] == "split on" && commands[2] == "preset warm");
            CHECK(!fs::exists(folder + "/commands/100-1") && !fs::exists(folder + "/commands/200-1"));
            CHECK(fs::exists(folder + "/commands/.300-1"));
            CHECK(remote.poll(1400000000).empty());
            // only files: a link isn't followed but removed, as is a pipe (reading it would block); a folder stays; files of
            // more than 16 KiB aren't commands
            sandbox.write("secret.txt", "off\n");
            fs::create_symlink(sandbox.dir / "secret.txt", folder + "/commands/150-link");
            CHECK(mkfifo((folder + "/commands/160-fifo").c_str(), 0600) == 0);
            fs::create_directories(folder + "/commands/170-folder");
            std::ofstream(folder + "/commands/180-long") << "set " << std::string(5000, 'x') << "=1\ntoggle\n";
            std::ofstream(folder + "/commands/190-too-long") << std::string(20000, 'x') << "\noff\n";
            const auto odd = remote.poll(1600000000);
            CHECK(odd.size() == 2 && odd[0].size() == 5006 && odd[1] == "toggle" && !fs::exists(folder + "/commands/190-too-long"));
            CHECK(!fs::exists(fs::symlink_status(folder + "/commands/150-link")) && fs::exists(sandbox.dir / "secret.txt"));
            CHECK(!fs::exists(fs::symlink_status(folder + "/commands/160-fifo")));
            CHECK(fs::is_directory(folder + "/commands/170-folder"));
            fs::remove(folder + "/commands/170-folder");
            CHECK(printableText("preset \x01\xff ok", 100) == "preset ?? ok");
            CHECK(printableText(std::string(200, 'a'), 120) == std::string(120, 'a') + "...");

            // a command in the same tick of a file system with coarse times: found by the look once a second
            std::ofstream(folder + "/commands/400-1") << "reload\n";
            const auto late = remote.poll(3500000000);
            CHECK(late.size() == 1 && late[0] == "reload");

            remote.publish("effects=on\n");
            std::ifstream     stateFile(folder + "/state");
            std::stringstream state;
            state << stateFile.rdbuf();
            CHECK(state.str() == "effects=on\n");

            // a forked child leaves the folder alone when it ends
            const pid_t child = fork();
            if (child == 0)
            {
                CHECK(remote.poll(5000000000).empty());
                _exit(fs::exists(folder) ? 0 : 1); // without running destructors; the child's copy is checked below
            }
            int status = 0;
            waitpid(child, &status, 0);
            CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
            if (fork() == 0)
            {
                remote.~RemoteControl(); // what the child's exit does with its copy
                _exit(0);
            }
            wait(nullptr);
            CHECK(fs::exists(folder));

            // the folder of a process that is gone (its lock is free) is removed, a live one isn't
            fs::create_directories(RemoteControl::controlRoot() + "/1-vulkan-abcdef/commands");
            std::ofstream(RemoteControl::controlRoot() + "/1-vulkan-abcdef/lock");
            RemoteControl::removeStale(RemoteControl::controlRoot());
            CHECK(!fs::exists(RemoteControl::controlRoot() + "/1-vulkan-abcdef"));
            CHECK(fs::exists(folder));
        }
        // and its own folder goes with it
        CHECK(!folder.empty() && !fs::exists(folder));

        // folders being made: kept for a minute (the lock file is there before it's locked), then removed when their
        // lock is free or missing
        const std::string root = RemoteControl::controlRoot();
        const auto        old  = fs::file_time_type::clock::now() - std::chrono::minutes(2);
        fs::create_directories(root + "/.new-1-vulkan-000001");
        std::ofstream(root + "/.new-1-vulkan-000001/lock");
        fs::create_directories(root + "/.new-2-vulkan-000002");
        fs::create_directories(root + "/.new-3-vulkan-000003");
        fs::last_write_time(root + "/.new-3-vulkan-000003", old);
        fs::create_directories(root + "/.new-4-vulkan-000004");
        std::ofstream(root + "/.new-4-vulkan-000004/lock");
        fs::last_write_time(root + "/.new-4-vulkan-000004", old);
        fs::create_directories(root + "/.new-5-vulkan-000005");
        const int held = open((root + "/.new-5-vulkan-000005/lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        CHECK(held >= 0 && flock(held, LOCK_EX | LOCK_NB) == 0);
        fs::last_write_time(root + "/.new-5-vulkan-000005", old);
        RemoteControl::removeStale(root);
        CHECK(fs::exists(root + "/.new-1-vulkan-000001")); // new, lock not taken yet
        CHECK(fs::exists(root + "/.new-2-vulkan-000002")); // new, no lock yet
        CHECK(!fs::exists(root + "/.new-3-vulkan-000003")); // old, no lock
        CHECK(!fs::exists(root + "/.new-4-vulkan-000004")); // old, lock free
        CHECK(fs::exists(root + "/.new-5-vulkan-000005")); // old, locked
        close(held);
        for (const char* name : {"/.new-1-vulkan-000001", "/.new-2-vulkan-000002", "/.new-5-vulkan-000005"})
            fs::remove_all(root + name);
        // what a game that ended couldn't remove: gone when its lock is free
        fs::create_directories(root + "/.gone-6-vulkan-000006/commands");
        std::ofstream(root + "/.gone-6-vulkan-000006/lock");
        fs::create_directories(root + "/.gone-7-vulkan-000007");
        const int gone = open((root + "/.gone-7-vulkan-000007/lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        CHECK(gone >= 0 && flock(gone, LOCK_EX | LOCK_NB) == 0);
        RemoteControl::removeStale(root);
        CHECK(!fs::exists(root + "/.gone-6-vulkan-000006"));
        CHECK(fs::exists(root + "/.gone-7-vulkan-000007")); // still being removed by its game
        close(gone);
        RemoteControl::removeStale(root);
        CHECK(!fs::exists(root + "/.gone-7-vulkan-000007"));

        // games starting at the same moment: each keeps its folder (another one's look for stale folders used to take
        // a folder that didn't have its lock yet)
        int lost = 0;
        for (int round = 0; round < 12; round++)
        {
            int go[2];
            CHECK(pipe(go) == 0);
            std::vector<pid_t> children;
            for (int i = 0; i < 16; i++)
            {
                const pid_t child = fork();
                if (child == 0)
                {
                    close(go[1]);
                    char c;
                    (void) !read(go[0], &c, 1);
                    RemoteControl racing("vulkan");
                    racing.poll(nowNs());
                    usleep(20000);
                    _exit(!racing.folder().empty() && fs::exists(racing.folder() + "/lock") ? 0 : 1);
                }
                children.push_back(child);
            }
            close(go[0]);
            close(go[1]);
            for (pid_t child : children)
            {
                int status = 0;
                waitpid(child, &status, 0);
                lost += !WIFEXITED(status) || WEXITSTATUS(status) != 0;
            }
        }
        CHECK(lost == 0);
        // they ended without removing their folders (_exit): stale now
        RemoteControl::removeStale(root);
        CHECK(fs::is_empty(root));

        // remoteControl = off: no folder
        sandbox.write("vkPost.conf", "effects = cas\nremoteControl = off\n");
        Config         config;
        RuntimeControl control;
        control.start(&config, {});
        control.update(&config);
        CHECK(!control.remote);
        CHECK(!fs::exists(RemoteControl::controlRoot()) || fs::is_empty(RemoteControl::controlRoot()));
    }

    void testDownloadedShaders()
    {
        Sandbox sandbox;
        // a collection `vkpost shaders install` put there, and one being downloaded (in a folder starting with ".")
        sandbox.write("data/vkPost/shaders/Mine/Shaders/Sub/Found.fx", "technique T {}\n");
        sandbox.write("data/vkPost/shaders/.download.abc/Mine/Shaders/Half.fx", "technique T {}\n");
        sandbox.write("vkPost.conf", "effects = a:b\na = Found.fx\nb = Half.fx\n");
        Config config;
        CHECK(reshadeShaderFile(&config, "a") == (sandbox.dir / "data/vkPost/shaders/Mine/Shaders/Sub/Found.fx").string());
        CHECK(throws([&] { reshadeShaderFile(&config, "b"); }));
    }

    // inputs the fuzzer found: endless expansions at the end of the input, signed overflow in #if
    void testReshadePreprocessorEdges()
    {
        auto preprocess = [](const std::string& source, std::string* errors = nullptr) {
            reshadefx::preprocessor preprocessor;
            preprocessor.append_string(source, "edge.fx");
            if (errors)
                *errors = preprocessor.errors();
            std::string out = preprocessor.output();
            // the text after the #line lines
            std::string text;
            std::istringstream lines(out);
            for (std::string line; std::getline(lines, line);)
                if (line.rfind("#line", 0) != 0 && !line.empty())
                    text += line + "\n";
            return text;
        };
        const std::string nul(1, '\0');
        CHECK(preprocess("#define x ) x\nx\n") == ") x\n");
        CHECK(preprocess("#define x ) x\nx" + nul + "\n") == ") x\n"); // the end of the input after x: expanded once
        CHECK(preprocess("#define a b\n#define b a\na\n") == "a\n");
        CHECK(preprocess("#define a b\n#define b a\na" + nul + "\n") == "a\n");
        CHECK(preprocess("#define F(x) [x]\nF(F(1))\n") == "[[1]]\n");
        CHECK(preprocess("#define x) x\nRFe F(\373) x" + nul + "\035()" + nul + "\n").find("RFe") != std::string::npos);
        CHECK(preprocess("#define F(x) x\nF()" + nul + "\n").empty()); // an empty expansion at the end
        // #if arithmetic wraps around like two's complement, shift counts are taken modulo 32
        std::string errors;
        preprocess("#if 2147483647 * 50902 == -50902\n#else\n#error multiply\n#endif\n"
                   "#if (2147483647 + 1) != (-2147483647 - 1) || -(-2147483647 - 1) != (-2147483647 - 1)\n#error add\n#endif\n"
                   "#if (-2147483647 - 1) / -1 != (-2147483647 - 1)\n#error divide\n#endif\n"
                   "#if (1 << 40) != 256 || (-8 >> 33) != -4\n#error shift\n#endif\n",
                   &errors);
        CHECK(errors.empty());
        // macros that expand to two of the next one: 2^40 tokens never finished (found by fuzzing); now an error, at once
        std::string bomb;
        for (int i = 0; i < 40; i++)
            bomb += "#define M" + std::to_string(i) + " M" + std::to_string(i + 1) + " M" + std::to_string(i + 1) + "\n";
        bomb += "#define M40 x\nfloat f = M0;\n";
        errors.clear();
        const auto start = std::chrono::steady_clock::now();
        preprocess(bomb, &errors);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        // (a fraction of a second in a release build, seconds with the sanitizers in a debug build)
        CHECK(errors.find("expands too often") != std::string::npos && seconds < 60.0);
        // a function-like macro nested 40 times: an error too (the depth of the nesting)
        errors.clear();
        std::string nested = "#define F(x) x x\nfloat g = ";
        for (int i = 0; i < 40; i++)
            nested += "F(";
        nested += "1";
        for (int i = 0; i < 40; i++)
            nested += ")";
        preprocess(nested + ";\n", &errors);
        CHECK(errors.find("preprocessor error") != std::string::npos);
        // a shader with many macros used many times still works (1000 expansions)
        std::string many = "#define ONE 1.0\n#define TWO (ONE + ONE)\nstatic const float v[500] = { TWO";
        for (int i = 1; i < 500; i++)
            many += ", TWO";
        errors.clear();
        CHECK(preprocess(many + " };\n", &errors).find("(1.0 + 1.0)") != std::string::npos && errors.empty());
    }

    void testAppConfig()
    {
        Sandbox sandbox;
        setenv("VKPOST_APP_NAME", "MyGame", 1);
        sandbox.write("config/vkPost/vkPost.conf", "effects = cas\ncasSharpness = 0.3\n[night]\ncolorGamma = 1.2\n");

        {
            Config config;
            CHECK(config.getAppName() == "MyGame");
            CHECK(config.getAppConfigFilePath().empty());
            auto paths = config.getAppConfigSearchPaths();
            CHECK(!paths.empty() && paths[0] == (sandbox.dir / "config/vkPost/apps/MyGame.conf").string());
            CHECK(std::find(paths.begin(), paths.end(), (sandbox.dir / "config/vkPost/apps/mygame.conf").string()) != paths.end());

            // an app config created while the game runs is picked up
            CHECK(!config.fileChanged());
            sandbox.write("config/vkPost/apps/mygame.conf", "effects = smaa\n[night]\neffects = color\n[day]\neffects = cas\n");
            CHECK(config.fileChanged());
            config.reload();
            CHECK(config.getAppConfigFilePath() == (sandbox.dir / "config/vkPost/apps/mygame.conf").string());
            CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "smaa"); // the app config wins
            CHECK(config.getOption<float>("casSharpness", 0) == 0.3f);                    // the rest comes from the main config
            CHECK(config.getPresetNames().size() == 2);                                   // presets of both files
            CHECK(config.setActivePreset("night"));
            CHECK(config.getOption<float>("colorGamma", 1) == 1.2f);
            CHECK(config.getOption<std::vector<std::string>>("effects").at(0) == "color");
        }

        // the exact name before the lowercase one
        sandbox.write("config/vkPost/apps/MyGame.conf", "effects = fxaa\n");
        Config exact;
        CHECK(exact.getOption<std::vector<std::string>>("effects").at(0) == "fxaa");

        // names that would leave the directory are not used
        setenv("VKPOST_APP_NAME", "../../etc/passwd", 1);
        Config escape;
        CHECK(escape.getAppConfigSearchPaths().empty());
        setenv("VKPOST_APP_NAME", "UnitTestApp", 1);
    }

    void testTextLayout()
    {
        // an outline of one pixel per scale, padding of 5, rounded corners outside of which nothing is drawn
        TextBox box = layoutText("Hi", 1);
        CHECK(box.width == 2 * (1 + 5) + 2 * 8);
        CHECK(box.height == 2 * (1 + 5) + 8);
        CHECK(box.roles.size() == size_t(box.width) * box.height);
        CHECK(box.roles[0] == TextBox::Transparent && box.roles[box.width / 2] == TextBox::Border);
        CHECK(box.roles[size_t(box.height / 2) * box.width] == TextBox::Border && box.roles[size_t(box.height / 2) * box.width + 3] == TextBox::Background);
        CHECK(std::count(box.roles.begin(), box.roles.end(), TextBox::Text) > 10);
        CHECK(std::count(box.roles.begin(), box.roles.end(), TextBox::AccentText) == 0);

        // the parts to draw cover every pixel but the corners, once
        size_t covered = 0;
        for (const BoxSpan& span : opaqueSpans(box))
        {
            CHECK(span.x + span.width <= box.width && span.y + span.height <= box.height);
            for (uint32_t y = span.y; y < span.y + span.height; y++)
                for (uint32_t x = span.x; x < span.x + span.width; x++)
                    covered += box.roles[size_t(y) * box.width + x] != TextBox::Transparent;
        }
        CHECK(covered == size_t(std::count_if(box.roles.begin(), box.roles.end(), [](uint8_t r) { return r != TextBox::Transparent; })));
        CHECK(opaqueSpans(box).size() < box.height);

        TextBox two = layoutText("a\nlonger line", 2);
        CHECK(two.width == 2 * (2 + 10) + 11 * 16);
        CHECK(two.height == 2 * (2 + 10) + 20 + 16);

        TextBox cut = layoutText(std::string(200, 'x'), 1, 20);
        CHECK(cut.width == 2 * (1 + 5) + 20 * 8);

        // the README's arrow in red before the first line; red text; gray lines; a header and a selected line on red
        TextBox arrow = layoutText("Hi", 1, 96, true);
        CHECK(arrow.width == 2 * (1 + 5) + 4 * 8 && std::count(arrow.roles.begin(), arrow.roles.end(), TextBox::AccentText) > 10);
        TextBox marked = layoutText(std::string(1, TextTitle) + "Title\n" + TextRed + "red\n" + TextMuted + "gray\n" + TextSelected + "sel", 1);
        CHECK(marked.roles[size_t(3) * marked.width + marked.width / 2] == TextBox::Accent); // the header goes up to the outline
        CHECK(std::count(marked.roles.begin(), marked.roles.end(), TextBox::AccentText) > 10);
        CHECK(std::count(marked.roles.begin(), marked.roles.end(), TextBox::Muted) > 10);
        CHECK(marked.roles[size_t(marked.height - 6 - 4) * marked.width + marked.width - 3] == TextBox::Accent); // the selected line's strip
        CHECK(plainText(std::string(1, TextTitle) + "a" + TextArrow + TextRed + "b" + TextPlain) == "a>b");
        CHECK(withoutMarkup(std::string("a\x01" "b\x7F\n")) == "a?b?\n");

        // characters outside of printable ASCII don't crash or go out of bounds
        TextBox odd = layoutText("\xC3\xA4\t\x01\x7F", 3);
        CHECK(odd.width > 0 && odd.roles.size() == size_t(odd.width) * odd.height);
        CHECK(layoutText("", 0).width > 0);
    }

    void testPointerBox()
    {
        // the mouse's pointer: its tip is the first pixel, it has no gaps in a row, and it grows with the picture
        for (uint32_t height : {1u, 480u, 1080u, 2160u, 4320u})
        {
            const TextBox box = pointerBox(height);
            CHECK(box.width > 0 && box.height > box.width && box.roles.size() == size_t(box.width) * box.height);
            CHECK(box.height >= std::max(height, 480u) / 40 && box.height <= std::max(height, 480u) / 40 + 17);
            CHECK(box.roles[0] == TextBox::Background);
            const std::vector<BoxSpan> spans = opaqueSpans(box);
            size_t                     drawn = 0, transparent = 0;
            for (const BoxSpan& span : spans)
                for (uint32_t y = span.y; y < span.y + span.height; y++)
                    for (uint32_t x = span.x; x < span.x + span.width; x++, drawn++)
                        transparent += box.roles[size_t(y) * box.width + x] == TextBox::Transparent;
            CHECK(!spans.empty() && spans[0].x == 0 && spans[0].y == 0);
            CHECK(transparent == 0);
            CHECK(drawn == size_t(std::count_if(box.roles.begin(), box.roles.end(), [](uint8_t role) { return role != TextBox::Transparent; })));
        }
    }

    void testPixelFormats()
    {
        auto white = packSolid(2, 1, 1, 1, VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        CHECK(white.size() == 8 && white[0] == 255 && white[3] == 255 && white[7] == 255);

        auto red = packSolid(1, 1, 0, 0, VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        CHECK(red.size() == 4 && red[0] == 0 && red[2] == 255);
        auto redRgba = packSolid(1, 1, 0, 0, VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        CHECK(redRgba[0] == 255 && redRgba[2] == 0);

        auto     red10 = packSolid(1, 1, 0, 0, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        uint32_t v;
        std::memcpy(&v, red10.data(), 4);
        CHECK(v == ((3u << 30) | 1023u));
        auto blue10 = packSolid(1, 0, 0, 1, VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        std::memcpy(&v, blue10.data(), 4);
        CHECK(v == ((3u << 30) | 1023u));

        auto     half = packSolid(1, 1, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        uint16_t h[4];
        std::memcpy(h, half.data(), 8);
        CHECK(half.size() == 8 && h[0] == 0x3C00 && h[3] == 0x3C00);

        CHECK(packSolid(1, 1, 1, 1, VK_FORMAT_R5G6B5_UNORM_PACK16, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR).empty());
        CHECK(overlayBytesPerPixel(VK_FORMAT_R5G6B5_UNORM_PACK16) == 0);
        CHECK(packTextBox(layoutText("x", 1), VK_FORMAT_R8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR).empty());

        // what is drawn converts back to the same color for screenshots, in every format and color space
        const VkFormat        formats[] = {VK_FORMAT_B8G8R8A8_UNORM,
                                           VK_FORMAT_R8G8B8A8_SRGB,
                                           VK_FORMAT_A8B8G8R8_UNORM_PACK32,
                                           VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                                           VK_FORMAT_A2R10G10B10_UNORM_PACK32,
                                           VK_FORMAT_R16G16B16A16_SFLOAT};
        const VkColorSpaceKHR spaces[]  = {
            VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, VK_COLOR_SPACE_HDR10_ST2084_EXT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT};
        for (VkFormat format : formats)
        {
            for (VkColorSpaceKHR space : spaces)
            {
                if (space == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT && format != VK_FORMAT_R16G16B16A16_SFLOAT)
                    continue; // scRGB needs a float format
                if (space == VK_COLOR_SPACE_HDR10_ST2084_EXT && overlayBytesPerPixel(format) == 4 && format != VK_FORMAT_A2B10G10R10_UNORM_PACK32
                    && format != VK_FORMAT_A2R10G10B10_UNORM_PACK32)
                    continue; // HDR10 swapchains have 10 bit formats
                auto                 pixels = packSolid(4, 0.2f, 0.5f, 0.9f, format, space);
                std::vector<uint8_t> rgb;
                CHECK(convertToRgb8(pixels.data(), 2, 2, format, space, rgb));
                CHECK(rgb.size() == 12);
                bool close = std::abs(rgb[9] - 51) <= 2 && std::abs(rgb[10] - 128) <= 2 && std::abs(rgb[11] - 230) <= 2;
                if (!close)
                    std::cerr << "format " << format << " space " << space << ": " << int(rgb[9]) << " " << int(rgb[10]) << " " << int(rgb[11])
                              << std::endl;
                CHECK(close);
            }
        }
        std::vector<uint8_t> rgb;
        CHECK(!convertToRgb8(white.data(), 1, 1, VK_FORMAT_R8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, rgb));
    }

    void testScreenshotFiles()
    {
        Sandbox     sandbox;
        std::string path = makeScreenshotPath((sandbox.dir / "shots/").string(), "My/Game:1", "_original");
        CHECK(path.rfind((sandbox.dir / "shots/My_Game_1_").string(), 0) == 0);
        CHECK(path.size() > 13 && path.substr(path.size() - 13) == "_original.png");
        CHECK(makeScreenshotPath("/x", "", "").rfind("/x/vkPost_", 0) == 0);

        // the PNG is written atomically, with missing directories created
        std::vector<uint8_t> rgb(3 * 4 * 3, 200);
        CHECK(writePng(path, rgb, 4, 3).empty());
        std::ifstream file(path, std::ios::binary);
        char          signature[8] = {};
        file.read(signature, 8);
        CHECK(std::string(signature + 1, 3) == "PNG");
        CHECK(!fs::exists(path + ".tmp"));

        sandbox.write("blocked", "a file, not a directory");
        CHECK(!writePng((sandbox.dir / "blocked/shot.png").string(), rgb, 4, 3).empty());

        // the pictures directory comes from user-dirs.dirs when there is one
        std::string oldHome = getenv("HOME") ? getenv("HOME") : "";
        setenv("HOME", sandbox.dir.c_str(), 1);
        CHECK(getDefaultScreenshotDirectory() == (sandbox.dir / "Pictures/vkPost").string());
        sandbox.write("config/user-dirs.dirs", "# comment\nXDG_PICTURES_DIR=\"$HOME/Bilder\"\n");
        CHECK(getDefaultScreenshotDirectory() == (sandbox.dir / "Bilder/vkPost").string());
        setenv("HOME", oldHome.c_str(), 1);

        // the background writer
        ScreenshotWriter::queue(packSolid(4 * 4, 0, 1, 0, VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR),
                                4,
                                4,
                                VK_FORMAT_B8G8R8A8_UNORM,
                                VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                (sandbox.dir / "queued/a.png").string());
        ScreenshotWriter::queue({}, 4, 4, VK_FORMAT_R8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, (sandbox.dir / "queued/b.png").string());
        ScreenshotWriter::flush();
        auto results = ScreenshotWriter::takeResults();
        CHECK(results.size() == 2);
        CHECK(fs::exists(sandbox.dir / "queued/a.png"));
        CHECK(!fs::exists(sandbox.dir / "queued/b.png"));
        CHECK(results.size() == 2 && results[0].message.rfind("screenshot saved: a.png", 0) == 0 && !results[0].error
              && results[1].message.rfind("screenshot failed", 0) == 0 && results[1].error);
        CHECK(ScreenshotWriter::takeResults().empty());
    }
} // namespace

extern "C" int stbi_write_png(char const* filename, int w, int h, int comp, const void* data, int stride_in_bytes);
extern "C" unsigned short* stbi_load_16(char const* filename, int* x, int* y, int* channels_in_file, int desired_channels);
extern "C" void            stbi_image_free(void* retval_from_stbi_load);

namespace
{
    // HDR screenshots: the SDR PNG rolls the highlights off instead of clipping them, and the HDR PNG keeps the frame
    // as HDR10 (16 bit PQ, BT.2020, cICP and cLLi chunks) for HDR viewers
    void testHdrScreenshots()
    {
        auto pq = [](float nits) {
            const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
            const float y  = std::pow(nits / 10000.0f, m1);
            return uint32_t(std::lround(std::pow((c1 + c2 * y) / (1.0f + c3 * y), m2) * 1023.0f));
        };
        auto gray = [](uint32_t code) { return (3u << 30) | (code << 20) | (code << 10) | code; };
        // mid gray (sRGB 0.5 at reference white), twice and five times reference white
        std::vector<uint8_t> frame = packSolid(1, 0.5f, 0.5f, 0.5f, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT);
        for (float nits : {406.0f, 1015.0f})
        {
            const uint32_t v = gray(pq(nits));
            frame.insert(frame.end(), reinterpret_cast<const uint8_t*>(&v), reinterpret_cast<const uint8_t*>(&v) + 4);
        }
        std::vector<uint8_t> rgb;
        CHECK(convertToRgb8(frame.data(), 3, 1, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT, rgb));
        CHECK(std::abs(rgb[0] - 128) <= 2);                    // SDR parts as they are
        CHECK(rgb[3] > 230 && rgb[3] < 255 && rgb[6] == 255); // highlights rolled off up to the brightest, not clipped
        CHECK(rgb[3] == rgb[4] && rgb[4] == rgb[5]);           // gray stays gray

        std::vector<uint16_t> hdr;
        float                 maxContentLight = 0, maxFrameAverageLight = 0;
        CHECK(convertToHdr10Rgb16(frame.data(), 3, 1, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT, hdr, maxContentLight,
                                  maxFrameAverageLight));
        CHECK(hdr.size() == 9 && std::abs(int(hdr[6]) - int(pq(1015.0f) * 65535 / 1023)) < 80);
        CHECK(std::fabs(maxContentLight - 1015.0f) < 15.0f && maxFrameAverageLight > 400.0f && maxFrameAverageLight < maxContentLight);
        CHECK(!convertToHdr10Rgb16(frame.data(), 3, 1, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, hdr, maxContentLight,
                                   maxFrameAverageLight));

        // scRGB: 1.0 is 80 nits, in BT.709
        const auto scrgb = packSolid(1, 1.0f, 1.0f, 1.0f, VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
        CHECK(convertToHdr10Rgb16(scrgb.data(), 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT, hdr, maxContentLight,
                                  maxFrameAverageLight));
        CHECK(std::fabs(maxContentLight - 203.0f) < 3.0f);

        // the writer: an SDR PNG and an HDR PNG next to it (screenshotHdrFormat = png)
        Sandbox                   sandbox;
        const std::string         path = (sandbox.dir / "shots/hdr.png").string();
        ScreenshotWriter::Options hdrPng;
        hdrPng.hdrFile = true;
        hdrPng.hdrAvif = false;
        ScreenshotWriter::queue(frame, 3, 1, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT, path, hdrPng);
        ScreenshotWriter::queue(frame, 3, 1, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT,
                                (sandbox.dir / "shots/sdr-only.png").string());
        // and as AVIF (the default), where libavif can encode; PNG where it can't
        ScreenshotWriter::Options hdrAvif;
        hdrAvif.hdrFile = true;
        // a picture of some size, as an encoder may need
        std::vector<uint8_t> big;
        for (int i = 0; i < 64 * 64; i++)
            big.insert(big.end(), frame.begin() + (i % 3) * 4, frame.begin() + (i % 3) * 4 + 4);
        ScreenshotWriter::queue(big, 64, 64, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT,
                                (sandbox.dir / "shots/avif.png").string(), hdrAvif);
        ScreenshotWriter::flush();
        const auto results = ScreenshotWriter::takeResults();
        CHECK(results.size() == 3 && results[0].message.find("hdr.png + hdr_hdr.png") != std::string::npos && !results[0].error);
        std::string noAvif;
        if (avifAvailable(&noAvif))
        {
            CHECK(results.size() == 3 && results[2].message.find("avif_hdr.avif") != std::string::npos && !results[2].error);
            const std::string avif = readFile(sandbox.dir / "shots/avif_hdr.avif");
            // an ISO BMFF file of the AVIF brand
            CHECK(avif.size() > 32 && avif.compare(4, 8, "ftypavif") == 0);
        }
        else
        {
            std::printf("no AVIF screenshots to check (%s)\n", noAvif.c_str());
            CHECK(results.size() == 3 && results[2].message.find("avif_hdr.png") != std::string::npos && !results[2].error);
        }
        CHECK(fs::exists(sandbox.dir / "shots/hdr_hdr.png") && !fs::exists(sandbox.dir / "shots/sdr-only_hdr.png"));
        const std::string bytes = readFile(sandbox.dir / "shots/hdr_hdr.png");
        const size_t      cicp  = bytes.find("cICP");
        CHECK(cicp != std::string::npos && bytes.compare(cicp + 4, 4, std::string("\x09\x10\x00\x01", 4)) == 0);
        CHECK(bytes.find("cLLi") != std::string::npos && bytes.find("cICP") < bytes.find("IDAT"));
        int             w = 0, h = 0, channels = 0;
        unsigned short* decoded = stbi_load_16((sandbox.dir / "shots/hdr_hdr.png").c_str(), &w, &h, &channels, 3);
        CHECK(decoded && w == 3 && h == 1 && channels == 3);
        if (decoded)
        {
            CHECK(std::abs(int(decoded[6]) - int(pq(1015.0f) * 65535 / 1023)) < 80 && decoded[6] == decoded[7] && decoded[7] == decoded[8]);
            stbi_image_free(decoded);
        }
    }
} // namespace

namespace
{
    // compiles ReShade FX source to SPIR-V like the layer
    reshadefx::effect::effect_module compileReshade(const std::string& source, std::vector<uint32_t>* spirv = nullptr)
    {
        reshadefx::preprocessor preprocessor;
        preprocessor.add_macro_definition("__RESHADE__", "60000");
        const bool appended = preprocessor.append_string(source + "\n", "test.fx");
        if (!appended)
            std::cerr << preprocessor.errors() << std::endl;
        CHECK(appended);
        reshadefx::parser parser;
        parser.set_codegen_spirv(true, false, true, false, true);
        const bool parsed = parser.parse(preprocessor.output());
        if (!parsed)
            std::cerr << parser.errors() << std::endl;
        CHECK(parsed && parser.output());
        if (spirv)
        {
            const std::string code = parser.output()->finalize_code();
            spirv->resize(code.size() / sizeof(uint32_t));
            std::memcpy(spirv->data(), code.data(), spirv->size() * sizeof(uint32_t));
        }
        return parser.output()->module();
    }

    void testReshadeTechniques()
    {
        const std::string source = R"(
            texture2D Tex { Width = 4; Height = 4; };
            storage2D stTex { Texture = Tex; };
            void VS(uint id : SV_VertexID, out float4 p : SV_Position) { p = float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.0, 1.0); }
            void FillCS(uint3 id : SV_DispatchThreadID) { tex2Dstore(stTex, id.xy, 1.0); }
            void maybeDiscard(float x) { if (x < 0.5) discard; }
            float4 DiscardPS(float4 p : SV_Position) : SV_Target { maybeDiscard(p.x); return 1.0; }
            float4 PlainPS(float4 p : SV_Position) : SV_Target { return 1.0; }
            technique Setup < hidden = true; enabled = true; timeout = 1; > { pass { ComputeShader = FillCS<4, 4>; DispatchSizeX = 1; DispatchSizeY = 1; } }
            technique Main { pass A { VertexShader = VS; PixelShader = DiscardPS; } }
            technique Overlay < hidden = true; enabled = true; timeout = 1; > { pass B { VertexShader = VS; PixelShader = PlainPS; } }
            technique Other { pass { VertexShader = VS; PixelShader = PlainPS; } }
            technique HiddenOff < hidden = true; > { pass { VertexShader = VS; PixelShader = PlainPS; } }
        )";
        std::vector<uint32_t> spirv;
        const auto            module = compileReshade(source, &spirv);
        CHECK(module.techniques.size() == 5);

        // the hidden technique that runs once comes first; one that writes the back buffer runs every frame, in file order;
        // techniques that are not hidden and on by default don't run along
        const ReshadePassList list = reshadePassList(module, 1);
        CHECK(list.setupCount == 1);
        CHECK(list.passes.size() == 3);
        CHECK(list.passes[0] == &module.techniques[0].passes[0]);
        CHECK(list.passes[1] == &module.techniques[1].passes[0]);
        CHECK(list.passes[2] == &module.techniques[2].passes[0]);
        CHECK((list.techniques == std::vector<std::string>{"Setup (once)", "Main", "Overlay"}));
        CHECK(reshadePassList(module, 3).passes.size() == 3); // Other with Setup and Overlay
        CHECK(reshadeAnnotationTrue(module.techniques[0].annotations, "hidden"));
        CHECK(!reshadeAnnotationTrue(module.techniques[1].annotations, "hidden"));
        CHECK(!reshadeAnnotationTrue(module.techniques[4].annotations, "enabled"));

        // a discard in a function the entry point calls counts, other entry points and unknown names don't
        const std::string discardPS = module.techniques[1].passes[0].ps_entry_point;
        CHECK(spirvEntryPointDiscards(spirv, discardPS));
        CHECK(!spirvEntryPointDiscards(spirv, module.techniques[2].passes[0].ps_entry_point));
        CHECK(!spirvEntryPointDiscards(spirv, module.techniques[0].passes[0].cs_entry_point));
        CHECK(!spirvEntryPointDiscards(spirv, "NoSuchEntryPoint"));
        CHECK(!spirvEntryPointDiscards({}, discardPS));
    }

    void testReshadeConstantCasts()
    {
        // constant float to int and uint casts saturate, as on the GPU, NaN is 0
        const auto module = compileReshade(R"(
            uniform int a = (int)-2.5;
            uniform uint b = (uint)-2.0;
            uniform int c = (int)1e10;
            uniform int d = (int)-1e10;
            uniform uint e = (uint)1e10;
            uniform uint f = (uint)7.9;
            uniform int g = (int)(0.0 / 0.0);
            uniform uint h = (uint)(1.0 / 0.0);
            uniform int2 i = (int2)float2(-1e20, 3.5);
            void VS(uint id : SV_VertexID, out float4 p : SV_Position) { p = 0.0; }
            float4 PS(float4 p : SV_Position) : SV_Target { return a + b + c + d + e + f + g + h + i.x; }
            technique T { pass { VertexShader = VS; PixelShader = PS; } }
        )");
        // with uniforms_to_spec_constants, as vkPost compiles, uniforms with a value are specialization constants
        auto value = [&](const char* name, int component = 0) {
            for (const auto& uniform : module.spec_constants)
                if (uniform.name == name && uniform.has_initializer_value)
                    return uniform.initializer_value.as_uint[component];
            return 0xdeadbeefu;
        };
        CHECK(static_cast<int32_t>(value("a")) == -2);
        CHECK(value("b") == 0);
        CHECK(static_cast<int32_t>(value("c")) == INT32_MAX);
        CHECK(static_cast<int32_t>(value("d")) == INT32_MIN);
        CHECK(value("e") == UINT32_MAX);
        CHECK(value("f") == 7);
        CHECK(value("g") == 0);
        CHECK(value("h") == UINT32_MAX);
        CHECK(static_cast<int32_t>(value("i", 0)) == INT32_MIN && value("i", 1) == 3);
    }

    void testReshadeSettings()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = Look\nLook = look.fx\nStrength = 0.9\nLook.Mode = 2\nShared = 0.25\n");
        sandbox.write("look.fx", "// the file is only looked for, the module below is compiled from the same source\n");
        Config config;
        const auto module = compileReshade(R"(
            uniform float Strength < ui_type = "slider"; ui_min = 0.0; ui_max = 2.0; ui_step = 0.1; ui_label = "Effect strength";
                                     ui_tooltip = "How much of the look"; > = 0.5;
            uniform int Mode < ui_type = "combo"; ui_items = "Off\0Soft\0Strong\0"; > = 1;
            uniform float3 Tint < ui_type = "color"; > = float3(1.0, 0.5, 0.25);
            uniform bool Enabled = true;
            uniform float Hidden < hidden = true; > = 3.0;
            uniform float Shared = 0.5;
            uniform float Timer < source = "timer"; >;
            void VS(uint id : SV_VertexID, out float4 p : SV_Position) { p = 0.0; }
            float4 PS(float4 p : SV_Position) : SV_Target { return Strength + Mode + Tint.x + Enabled + Hidden + Shared + Timer; }
            technique T { pass { VertexShader = VS; PixelShader = PS; } }
        )");
        const std::vector<Setting> settings = reshadeSettings(module, &config, "Look");
        auto find = [&](const std::string& key) -> const Setting* {
            auto it = std::find_if(settings.begin(), settings.end(), [&](const Setting& s) { return s.key == key; });
            return it == settings.end() ? nullptr : &*it;
        };
        const Setting* strength = find("Look.Strength");
        CHECK(strength && strength->label == "Effect strength" && strength->tooltip == "How much of the look" && strength->min == 0.0
              && strength->max == 2.0 && std::fabs(strength->step - 0.1) < 1e-6);
        CHECK(strength && std::fabs(strength->values[0] - 0.9) < 1e-6 && std::fabs(strength->defaults[0] - 0.5) < 1e-6); // "Strength" of the config
        const Setting* mode = find("Look.Mode");
        const std::vector<std::string> modes = {"Off", "Soft", "Strong"};
        CHECK(mode && mode->type == Setting::Type::Choice && mode->choices == modes && mode->shownValue(0) == "Strong");
        const Setting* tint = find("Look.Tint");
        CHECK(tint && tint->components == 3 && tint->configValue() == "1,0.5,0.25");
        const Setting* enabled = find("Look.Enabled");
        CHECK(enabled && enabled->type == Setting::Type::Bool && enabled->configValue() == "on");
        CHECK(!find("Look.Hidden") && !find("Look.Timer"));

        // "<effect>.<uniform>" wins over "<uniform>"; a runtime override of "<uniform>" too
        config.setOverride("Look.Strength", "1.7");
        config.setOverride("Shared", "0.75");
        const auto again = reshadeSettings(module, &config, "Look");
        auto       value = [&](const std::string& key) {
            auto it = std::find_if(again.begin(), again.end(), [&](const Setting& s) { return s.key == key; });
            return it == again.end() ? -1.0 : it->values[0];
        };
        CHECK(std::fabs(value("Look.Strength") - 1.7) < 1e-6 && std::fabs(value("Look.Shared") - 0.75) < 1e-6);
        // the values the shader is built with are the same
        bool found = false;
        for (const auto& [id, bits] : reshadeSpecConstants(module, &config, "Look"))
        {
            float f;
            std::memcpy(&f, &bits, sizeof(f));
            found = found || std::fabs(f - 1.7f) < 1e-6f;
        }
        CHECK(found);

        // what the shader gets for a value as it's written: numbers, switches, a choice by its name, and its own default for
        // anything else (and nothing, not 0)
        auto given = [&](const std::string& key, const std::string& text) {
            config.setOverride(key, text);
            std::map<uint32_t, uint32_t> constants;
            for (const auto& [id, bits] : reshadeSpecConstants(module, &config, "Look"))
                constants[id] = bits;
            config.removeOverride(key);
            return constants;
        };
        auto number = [](const std::map<uint32_t, uint32_t>& constants, uint32_t id) -> float {
            float f = -999.0f;
            if (const auto it = constants.find(id); it != constants.end())
                std::memcpy(&f, &it->second, sizeof(f));
            return f;
        };
        // (the constants in their order: Strength 0, Mode 1, Tint 2 to 4, Enabled 5, Hidden 6, Shared 7)
        CHECK(number(given("Look.Strength", "0.5f"), 0) == 0.5f && number(given("Look.Strength", "on"), 0) == 1.0f);
        for (const char* wrong : {"abc", "0.5x", "nan", "1e99", "/a/Strength.fx"})
            CHECK_MSG(!given("Look.Strength", wrong).count(0), wrong);
        CHECK(given("Look.Mode", "0").at(1) == 0 && given("Look.Mode", "1.0").at(1) == 1 && given("Look.Mode", "strong").at(1) == 2 && !given("Look.Mode", "strongest").count(1));
        CHECK(given("Look.Enabled", "off").at(5) == 0 && given("Look.Enabled", "0").at(5) == 0 && given("Look.Enabled", "Yes").at(5) == 1 && !given("Look.Enabled", "perhaps").count(5));
        const auto half = given("Look.Tint", "0.25,x,0.75");
        CHECK(number(half, 2) == 0.25f && !half.count(3) && number(half, 4) == 0.75f);
        CHECK(number(given("Look.Tint", "0.25"), 2) == 0.25f && !given("Look.Tint", "0.25").count(3));
    }

    // effects = Vibrance with Vibrance = /a/Vibrance.fx, whose strength is called Vibrance as well
    void testReshadeNames()
    {
        Sandbox sandbox;
        // ~/ is the home folder in every path of the config
        {
            const char*       was  = std::getenv("HOME");
            const std::string home = was ? was : "";
            setenv("HOME", "/home/u", 1);
            sandbox.write("vkPost.conf", "lutFile = ~/a.cube\nreshadeIncludePath = ~/a:/b~/c:~/d/**\nmine = Name@~/My.fx\ntilde = a~/b\nother = ~u/x\n");
            Config config;
            CHECK(config.getOption<std::string>("lutFile") == "/home/u/a.cube" && config.getOption<std::string>("reshadeIncludePath") == "/home/u/a:/b~/c:/home/u/d/**");
            CHECK(config.getOption<std::string>("mine") == "Name@/home/u/My.fx" && config.getOption<std::string>("tilde") == "a~/b" && config.getOption<std::string>("other") == "~u/x");
            CHECK(*config.findConfiguredOption("lutFile") == "~/a.cube");
            unsetenv("HOME");
            CHECK(config.getOption<std::string>("lutFile") == "~/a.cube");
            if (was)
                setenv("HOME", home.c_str(), 1);
        }
        fs::create_directories(sandbox.dir / "Shaders");
        sandbox.write("Shaders/Vibrance.fx", "// only looked for\n");
        const auto module = compileReshade(R"(
            uniform float Vibrance < ui_min = -1.0; ui_max = 1.0; > = 0.15;
            void VS(uint id : SV_VertexID, out float4 p : SV_Position) { p = 0.0; }
            float4 PS(float4 p : SV_Position) : SV_Target { return Vibrance; }
            technique T { pass { VertexShader = VS; PixelShader = PS; } }
        )");
        const std::string file = (sandbox.dir / "Shaders/Vibrance.fx").string();
        auto strength = [&](const std::string& text, const std::string& effect = "Vibrance") {
            sandbox.write("vkPost.conf", "effects = " + effect + "\nreshadeIncludePath = " + (sandbox.dir / "Shaders").string() + "\n" + text);
            Config config;
            CHECK_MSG(reshadeShaderFile(&config, effect) == file, effect + ": " + reshadeShaderFile(&config, effect));
            float f = 0.15f;
            for (const auto& [id, bits] : reshadeSpecConstants(module, &config, effect))
                std::memcpy(&f, &bits, sizeof(f));
            return f;
        };
        CHECK(strength("Vibrance = " + file + "\n") == 0.15f); // the shader's own strength
        CHECK(strength("Vibrance = Vibrance.fx\n") == 0.15f);
        CHECK(strength("Vibrance = Vibrance.fx\nVibrance.Vibrance = 0.5\n") == 0.5f);
        // the name of a shader in the folders is enough, in any letter case, and then it can have a strength of that name
        CHECK(strength("") == 0.15f && strength("Vibrance = 0.75\n") == 0.75f && strength("", "vibrance") == 0.15f && strength("", "Vibrance.fx") == 0.15f);
        sandbox.write("vkPost.conf", "effects = Nothing\nreshadeIncludePath = " + (sandbox.dir / "Shaders").string() + "\nOther = 0.5\n");
        Config config;
        CHECK(throws([&] { (void) reshadeShaderFile(&config, "Nothing"); }) && throws([&] { (void) reshadeShaderFile(&config, "Other"); }));

        // the built-in effects that are ReShade shaders get numbers in their range, or their default
        sandbox.write("vkPost.conf", "effects = taa\ntaaBlend = 7\ntaaSharpen = abc\ntaaMotionEstimation = no\n");
        config.reload();
        ReshadeEffectSource embedded;
        embedded.embedded = "";
        CHECK(reshadeUniformSetting(&config, embedded, "taa", "taaBlend") == "0.95" && reshadeUniformSetting(&config, embedded, "taa", "taaSharpen") == "0.25");
        CHECK(reshadeUniformSetting(&config, embedded, "taa", "taaMotionEstimation") == "0" && reshadeUniformSetting(&config, embedded, "cmaa2", "cmaa2Quality").empty());
    }

    void testReshadeWindowsIncludes()
    {
        Sandbox sandbox;
        fs::create_directories(sandbox.dir / "shaders" / "MartysMods");
        fs::create_directories(sandbox.dir / "includes");
        std::ofstream(sandbox.dir / "shaders" / "MartysMods" / "mmx_global.fxh") << "#define FROM_SUBFOLDER 1\n";
        std::ofstream(sandbox.dir / "includes" / "ReShade.fxh") << "#define FROM_INCLUDE_PATH 1\n";
        std::ofstream(sandbox.dir / "shaders" / "main.fx") << "#include \".\\MARTYSMODS\\MMX_Global.fxh\"\n#include \"reshade.FXH\"\nFROM_SUBFOLDER FROM_INCLUDE_PATH\n";

        // backslashes are folder separators, letter case doesn't matter, next to the shader and in the include paths
        reshadefx::preprocessor preprocessor;
        preprocessor.add_include_path(sandbox.dir / "includes");
        CHECK(preprocessor.append_file(sandbox.dir / "shaders" / "main.fx"));
        CHECK(preprocessor.errors().empty());
        CHECK(preprocessor.output().find("1 1") != std::string::npos);

        // a file that doesn't exist in any case still fails
        std::ofstream(sandbox.dir / "shaders" / "missing.fx") << "#include \"Nope\\nothing.fxh\"\n";
        reshadefx::preprocessor missing;
        CHECK(!missing.append_file(sandbox.dir / "shaders" / "missing.fx"));
    }

    // the performance mode with a game that takes gameMs for a frame, on a screen that shows vsyncMs (0: no vsync)
    void testReshadeUniforms()
    {
        // the values vkPost gives shaders, as what the shader declares them as
        const auto module = compileReshade(R"(
            uniform int count < source = "framecount"; >;
            uniform float countFloat < source = "framecount"; >;
            uniform bool everyOther < source = "framecount"; >;
            uniform float frametime < source = "frametime"; >;
            uniform float timer < source = "timer"; >;
            uniform int timerInt < source = "timer"; >;
            uniform int dice < source = "random"; min = 1; max = 6; >;
            uniform float diceFloat < source = "random"; min = 1; max = 6; >;
            uniform int turned < source = "random"; min = 6; max = 1; >;
            uniform int any < source = "random"; >;
            uniform float2 swing < source = "pingpong"; min = 2.0; max = 5.0; step = 1000.0; >;
            uniform float3 mouse < source = "mousedelta"; >;
            uniform float4 date < source = "date"; >;
            uniform bool depth < source = "bufready_depth"; >;
            uniform float last < source = "mousepoint"; >;
            void VS(uint id : SV_VertexID, out float4 p : SV_Position) { p = 0.0; }
            float4 PS(float4 p : SV_Position) : SV_Target
            {
                return count + countFloat + everyOther + frametime + timer + timerInt + dice + diceFloat + turned + any + swing.x + mouse.x
                       + date.x + depth + last;
            }
            technique T { pass { VertexShader = VS; PixelShader = PS; } }
        )");
        CHECK(module.uniforms.size() == 15);
        const auto uniforms = createReshadeUniforms(module, nullptr);
        CHECK(uniforms.size() == module.uniforms.size());
        // what comes after the buffer stays: 0xee
        std::vector<uint8_t> buffer(module.total_uniform_size + 64, 0xee);
        auto                 word = [&](const char* name, uint32_t component = 0) {
            uint32_t bits = 0xdeadbeef;
            for (const auto& uniform : module.uniforms)
                if (uniform.name == name)
                    std::memcpy(&bits, buffer.data() + uniform.offset + component * 4, sizeof(bits));
            return bits;
        };
        auto number = [&](const char* name, uint32_t component = 0) {
            const uint32_t bits = word(name, component);
            float          value;
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        };

        // the game's own random numbers stay the ones it would get without vkPost
        std::srand(1234);
        const int first = std::rand(), second = std::rand();
        std::srand(1234);
        CHECK(std::rand() == first);
        bool             counts = true, dices = true, differ = false, up = false, down = false, range = true;
        std::set<int>    seen;
        std::vector<int> anything;
        for (uint32_t frame = 0; frame < 600; frame++)
        {
            for (const auto& uniform : uniforms)
                uniform->update(buffer.data());
            counts = counts && word("count") == frame && number("countFloat") == float(frame) && word("everyOther") == (frame % 2 == 0 ? 1u : 0u);
            const int   dice = int(word("dice")), turned = int(word("turned"));
            const float diceFloat = number("diceFloat");
            seen.insert(dice);
            dices  = dices && dice >= 1 && dice <= 6 && turned >= 1 && turned <= 6 && diceFloat >= 1 && diceFloat <= 6 && diceFloat == std::floor(diceFloat);
            differ = differ || float(dice) != diceFloat;
            anything.push_back(int(word("any")));
            // (from 0 up to the minimum on the first frames, as ReShade)
            range = range && number("swing") <= 5.0f && (number("swing") >= 2.0f || !down);
            up    = up || number("swing", 1) > 0.0f;
            down  = down || number("swing", 1) < 0.0f;
            if (frame % 20 == 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(std::rand() == second);
        CHECK(counts);
        CHECK(dices);
        CHECK(seen.size() == 6);
        CHECK(differ); // two uniforms don't get the same number
        CHECK(std::set<int>(anything.begin(), anything.end()).size() > 590 && *std::min_element(anything.begin(), anything.end()) >= 0);
        CHECK(range && up && down);
        CHECK(number("frametime") >= 0.0f && number("frametime") < 5000.0f);
        CHECK(number("timer") >= 29.0f && number("timer") < 60000.0f);
        CHECK(int(word("timerInt")) >= 29 && int(word("timerInt")) < 60000);
        CHECK(number("mouse", 0) == 0.0f && number("mouse", 1) == 0.0f);
        CHECK(number("date", 0) >= 2024.0f && number("date", 1) >= 1.0f && number("date", 1) <= 12.0f && number("date", 3) < 86401.0f);
        CHECK(word("depth") == 0);
        for (const auto& uniform : uniforms)
        {
            uniform->setDepthReady(true);
            uniform->update(buffer.data());
        }
        CHECK(word("depth") == 1);
        // a value with more components than the uniform doesn't write over what comes after it
        CHECK(number("last") == 0.0f);
        CHECK(std::all_of(buffer.begin() + module.total_uniform_size, buffer.end(), [](uint8_t byte) { return byte == 0xee; }));

        // the speed doesn't change over time: 1 per second, 100 frames of 1 ms are about 0.1, not the sum of the times since the start
        const auto slow = compileReshade(R"(
            uniform float2 swing < source = "pingpong"; min = 0.0; max = 1000.0; step = 1.0; >;
            void VS(uint id : SV_VertexID, out float4 p : SV_Position) { p = 0.0; }
            float4 PS(float4 p : SV_Position) : SV_Target { return swing.x; }
            technique T { pass { VertexShader = VS; PixelShader = PS; } }
        )");
        const auto  swing = createReshadeUniforms(slow, nullptr);
        const auto  start = std::chrono::steady_clock::now();
        float       values[4] = {};
        CHECK(slow.total_uniform_size <= sizeof(values));
        for (int frame = 0; frame < 100; frame++)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            swing[0]->update(values);
        }
        const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        CHECK(values[0] >= 0.09f && values[0] <= seconds + 0.02f);
    }

    void testPerformanceMode()
    {
        struct Game
        {
            PerformanceMode          mode;
            std::vector<std::string> names{"cas", "dls", "color", "smaa"};
            std::vector<double>      costs{0.5, 4.0, 3.0, 2.0};
            double                   gameMs      = 12.0;
            double                   processorMs = 0.0; // the least a frame takes, whatever the GPU does
            double                   vsyncMs     = 0.0;
            uint64_t                 now         = 1000000000;
            int                      changes     = 0;

            Game(double target, std::vector<std::string> keep = {})
            {
                mode.configure(target, keep);
                mode.setChain(names, names);
            }
            double frameMs() const
            {
                double ms = gameMs;
                for (size_t i = 0; i < names.size(); i++)
                    ms += mode.paused()[i] ? 0.05 : costs[i];
                ms = std::max(ms, processorMs);
                return vsyncMs > 0.0 ? std::max(ms, vsyncMs) : ms;
            }
            // that many seconds, and what is left out then
            std::string run(double seconds)
            {
                const uint64_t end = now + uint64_t(seconds * 1e9);
                while (now < end)
                {
                    std::vector<double> ms;
                    for (size_t i = 0; i < names.size(); i++)
                        ms.push_back(mode.paused()[i] ? 0.05 : costs[i]);
                    mode.addTimes(ms);
                    now += uint64_t(frameMs() * 1e6);
                    changes += mode.frame(now) ? 1 : 0;
                }
                return mode.pausedNames(",");
            }
        };

        {
            // 21.5 ms a frame, 50 fps wanted: without dls (the most expensive) it's 17.6 ms
            Game game(50.0);
            CHECK(game.run(1.4).empty()); // not at once
            CHECK(game.run(3.0) == "dls");
            bool              show = false;
            const std::string text = game.mode.takeMessage(show);
            CHECK(text == "dls off (47 of 50 fps)" && show);
            // it would be too slow with it: it stays away, however long it takes
            CHECK(game.run(300.0) == "dls" && game.changes == 1);
            // the game gets easier: it comes back
            game.gameMs = 8.0;
            CHECK(game.run(15.0).empty());
            CHECK(game.mode.takeMessage(show) == "dls on again (73 fps)" && !show); // the first half second has an old frame
        }
        {
            // 60 fps wanted: dls and smaa together, but not color (it isn't there for the looks)
            Game game(60.0);
            CHECK(game.run(20.0) == "dls,smaa");
            // what doesn't matter stays, though the target isn't reached
            game.gameMs   = 40.0;
            game.costs[0] = 0.1;
            CHECK(game.run(20.0) == "dls,smaa");
        }
        {
            Game game(60.0, {"dls", "cas"});
            CHECK(game.run(30.0) == "smaa"); // the config's performanceKeep
        }
        {
            // fast enough: nothing
            Game game(40.0);
            CHECK(game.run(60.0).empty() && game.changes == 0);
            // the target is raised, and turned off again
            game.mode.configure(50.0, {});
            CHECK(game.run(5.0) == "dls");
            game.mode.configure(0.0, {});
            CHECK(game.mode.paused() == std::vector<bool>(4, false) && !game.mode.on());
            CHECK(game.run(5.0).empty());
        }
        {
            // vsync at the target: nobody can see whether there's time to spare, so it tries, less and less often
            Game game(60.0);
            game.vsyncMs = 1000.0 / 60.0;
            game.costs   = {0.5, 4.0, 1.0, 0.5};
            CHECK(game.run(8.0) == "dls");
            const int before = game.changes;
            game.run(600.0);
            const int tries = (game.changes - before) / 2;
            CHECK(tries >= 4 && tries <= 9);
            game.gameMs = 5.0;
            CHECK(game.run(150.0).empty());
        }
        {
            // the processor is what's slow: leaving effects out changes nothing, so they come back
            Game game(60.0);
            game.processorMs = 30.0;
            game.run(20.0);
            CHECK(game.mode.pausedNames().empty());
            const int before = game.changes;
            game.run(30.0);
            CHECK(game.changes == before); // and it waits a minute before it tries again
            game.run(1200.0);
            CHECK(game.changes - before <= 15);
        }
        {
            // a moment of a lot going on, and a loading screen
            Game game(50.0);
            game.costs = {0.5, 1.0, 1.0, 1.0};
            game.run(5.0);
            game.gameMs = 40.0;
            game.run(0.5);
            game.gameMs = 12.0;
            game.run(5.0);
            game.now += 20000000000ull;
            CHECK(game.run(5.0).empty() && game.changes == 0);
        }
        {
            // another chain starts with everything; a GPU that can't measure leaves out one after the other
            Game game(60.0);
            CHECK(game.run(20.0) == "dls,smaa");
            game.names = {"smaa", "fx"};
            game.costs = {2.0, 5.0};
            game.mode.setChain({"smaa", "fx"}, {"smaa", ""});
            CHECK(game.mode.pausedNames().empty());
            CHECK(game.run(5.0) == "fx");
        }
        PerformanceMode empty;
        empty.configure(60.0, {});
        CHECK(!empty.frame(1) && !empty.frame(2000000000));
    }

    // games that put the mouse back to the middle after every movement and turn by the distance to it
    void testSteering()
    {
        const LargerScreen screen(parseSupersampling("2"), 1920, 1080);
        constexpr int      w = 1920, h = 1080, middleX = w, middleY = h; // (larger: 3840x2160)
        // how far the game turns for a movement of `by` pixels, every `every` seconds, and puts it back `late` seconds after it
        const auto turned = [&](LargerPointer& pointer, int by, int times, double every, double late, double& now, int startsWith = 0) {
            double sum = 0.0;
            int    realX = 0, realY = 0;
            for (int i = 0; i < times; i++)
            {
                pointer.warp(screen, 5, middleX, middleY, realX, realY, now);
                double x = 0, y = 0;
                pointer.position(screen, 5, realX, realY, w, h, 2 * w, 2 * h, x, y, now);
                CHECK(x == middleX && y == middleY);
                pointer.position(screen, 5, realX + by, realY - by, w, h, 2 * w, 2 * h, x, y, now);
                pointer.position(screen, 5, realX + by, realY - by, w, h, 2 * w, 2 * h, x, y, now + late);
                CHECK(x - middleX == middleY - y);
                if (i >= startsWith)
                    sum += x - middleX;
                now += every;
            }
            return sum;
        };
        double now = 1000.0;
        {
            // as far as without supersampling, from the fourth time on
            LargerPointer pointer;
            CHECK(turned(pointer, 10, 20, 0.016, 0.01, now, 3) == 170);
            // also after a rest
            int realX = 0, realY = 0;
            pointer.warp(screen, 5, middleX, middleY, realX, realY, now);
            now += 60;
            CHECK(turned(pointer, -7, 10, 0.016, 0.01, now) == -70);
            // in a slow game, too
            CHECK(turned(pointer, 40, 5, 0.3, 0.2, now) == 200);
            // then a menu opens, and the cursor gets everywhere
            double x = 0, y = 0;
            pointer.position(screen, 5, w / 2 + 100, h / 2, w, h, 2 * w, 2 * h, x, y, now);
            pointer.position(screen, 5, w - 1, 0, w, h, 2 * w, 2 * h, x, y, now + 0.6);
            CHECK(x == 2 * w - 1 && y == 0);
            pointer.position(screen, 5, w / 2 + 100, h / 2 + 50, w, h, 2 * w, 2 * h, x, y, now + 0.7);
            CHECK(x == middleX + 200 && y == middleY + 100);
        }
        {
            // a game that puts it back when it comes near to the window's edge has to see it get there, however fast it is
            LargerPointer pointer;
            CHECK(turned(pointer, 500, 10, 0.1, 0.05, now) == 10000);
        }
        {
            // a cursor that is put somewhere now and then (the button of a menu) is one
            LargerPointer pointer;
            CHECK(turned(pointer, 20, 10, 2.0, 1.0, now) == 400);
            int    realX = 0, realY = 0;
            double x = 0, y = 0;
            for (int i = 0; i < 10; i++)
            {
                pointer.warp(screen, 5, 100 + i * 50, 100, realX, realY, now);
                pointer.position(screen, 5, realX + 10, realY, w, h, 2 * w, 2 * h, x, y, now + 0.01);
                now += 0.1;
            }
            CHECK(x == 550 + 20);
        }
    }

    // Supersampling in windows: sizes that a game was told, and whether it draws the larger picture
    void testWindowSizes()
    {
        const LargerScreen twice(parseSupersampling("2"), 1920, 1080);
        CHECK(twice.fits(1280, 720) && twice.fits(1920, 1080) && !twice.fits(1921, 1080) && !twice.fits(1280, 1081) && !twice.fits(0, 10));

        WindowSizes sizes;
        int         width = 0, height = 0;
        CHECK(!sizes.find(2560, 1440, width, height) && sizes.text().empty());
        CHECK(sizes.add(2560, 1440, 1280, 720) && !sizes.add(2560, 1440, 1280, 720) && !sizes.add(0, 1440, 1280, 720));
        CHECK(sizes.add(1600, 1200, 800, 600));
        CHECK(sizes.find(2560, 1440, width, height) && width == 1280 && height == 720);
        CHECK(!sizes.find(2560, 1441, width, height));
        CHECK(sizes.text() == "1600x1200 800x600\n2560x1440 1280x720\n");
        // with another factor the same size is another window's
        CHECK(sizes.add(2560, 1440, 1707, 960) && sizes.find(2560, 1440, width, height) && width == 1707);
        CHECK(sizes.text() == "2560x1440 1707x960\n1600x1200 800x600\n");
        WindowSizes read;
        read.parse(sizes.text() + "nonsense\n-5x10 20x30\n12 13\n");
        CHECK(read.text() == sizes.text());
        CHECK(read.remove(2560, 1440) && !read.remove(2560, 1440) && !read.find(2560, 1440, width, height));
        for (int i = 0; i < 100; i++)
            sizes.add(1000 + 2 * i, 800, 500 + i, 400);
        CHECK(!sizes.find(1000, 800, width, height) && sizes.find(1198, 800, width, height) && width == 599);
        const std::string text = sizes.text();
        CHECK(size_t(std::count(text.begin(), text.end(), '\n')) == WindowSizes::most);
        read.parse(text);
        CHECK(read.text() == text);

        // where the game draws: 16 lines of a picture of 200x120, the window was made 100x60
        using gl::Drawn;
        std::vector<int> heights;
        for (int i = 0; i < 16; i++)
            heights.push_back((2 * i + 1) * 120 / 32);
        const auto drawn = [&](auto color) {
            std::vector<uint8_t> lines;
            for (int y : heights)
                for (int x = 0; x < 200; x++)
                {
                    const uint8_t value = uint8_t(color(x, y));
                    lines.insert(lines.end(), {value, value, value, 255});
                }
            return gl::whereDrawn(lines, heights, 200, 120, 100, 60);
        };
        CHECK(drawn([](int, int) { return 0; }) == Drawn::Unknown);
        CHECK(drawn([](int x, int y) { return x + y; }) == Drawn::Everywhere);
        CHECK(drawn([](int x, int y) { return x < 100 && y < 60 ? 90 + x : 0; }) == Drawn::LowerLeft);
        CHECK(drawn([](int x, int y) { return x < 100 && y >= 60 ? 90 + x : 0; }) == Drawn::UpperLeft);
        CHECK(drawn([](int x, int y) { return x < 101 && y < 60 ? 200 : 0; }) == Drawn::Everywhere);
        // (a clear that reaches everywhere, in another color than black, and one that is a little uneven)
        CHECK(drawn([](int x, int y) { return x < 100 && y < 60 ? 10 : 200 + (x + y) % 3; }) == Drawn::LowerLeft);
        // words in a corner while it loads, a logo in the middle
        CHECK(drawn([](int x, int y) { return x < 40 && y < 20 ? 255 : 0; }) == Drawn::Unknown);
        CHECK(drawn([](int x, int y) { return x > 70 && x < 130 && y > 40 && y < 80 ? 255 : 0; }) == Drawn::Everywhere);
        CHECK(gl::whereDrawn({}, heights, 200, 120, 100, 60) == Drawn::Unknown);
        CHECK(gl::whereDrawn(std::vector<uint8_t>(100 * 60 * 4 * 16), heights, 100, 60, 100, 60) == Drawn::Unknown);

        using Answer = gl::OwnSizeWatch::Answer;
        // frames at 60 per second: what it is after so many of them, and when it's known
        const auto watch = [](int frames, bool viewport, auto at, int& knownAt) {
            gl::OwnSizeWatch watch;
            watch.begin(200, 120);
            knownAt = -1;
            for (int i = 0; i < frames; i++)
                if (watch.due() && watch.see(at(i), viewport, 5.0 + i / 60.0) != Answer::Unknown && knownAt < 0)
                    knownAt = i;
            return watch.answer();
        };
        int knownAt = 0;
        CHECK(watch(100, true, [](int) { return Drawn::LowerLeft; }, knownAt) == Answer::OwnSize && knownAt >= 15 && knownAt <= 30);
        CHECK(watch(200, false, [](int) { return Drawn::UpperLeft; }, knownAt) == Answer::OwnSize && knownAt >= 90 && knownAt <= 110);
        CHECK(watch(50, false, [](int) { return Drawn::UpperLeft; }, knownAt) == Answer::Unknown);
        CHECK(watch(100, false, [](int) { return Drawn::Everywhere; }, knownAt) == Answer::Follows && knownAt <= 30);
        CHECK(watch(3000, true, [](int i) { return i < 2000 ? Drawn::Unknown : Drawn::Everywhere; }, knownAt) == Answer::Follows && knownAt < 2200);
        CHECK(watch(100, false, [](int i) { return i < 50 ? Drawn::LowerLeft : Drawn::Everywhere; }, knownAt) == Answer::Follows);
        // another size: again from the start
        gl::OwnSizeWatch again;
        again.begin(200, 120);
        again.see(Drawn::Everywhere, false, 1.0);
        again.see(Drawn::Everywhere, false, 1.1);
        again.begin(200, 120);
        CHECK(again.answer() == Answer::Follows && !again.due());
        again.begin(220, 120);
        CHECK(again.answer() == Answer::Unknown && !again.likely());
    }

    // Supersampling in the windows of Windows games
    void testWindowKeeper()
    {
        using Do   = WindowKeeper::Do;
        using Kind = WindowKeeper::Kind;
        using Size = WindowKeeper::Size;
        const Size screen = {1920, 1080};
        int        asked  = 0;
        const auto is     = [&](Kind kind) { return [&asked, kind]() { return asked++, kind; }; };
        {
            WindowKeeper keeper;
            WindowSizes  sizes;
            // it isn't in front yet, then it is: once larger
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Unknown), sizes, 1.0) == Do::Nothing && asked == 1);
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Resizable), sizes, 2.0) == Do::Enlarge && keeper.target() == (Size{2560, 1440}));
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Resizable), sizes, 2.5) == Do::Nothing && asked == 2);
            CHECK(keeper.see({2560, 1440}, screen, 2.0, is(Kind::Resizable), sizes, 3.0) == Do::Nothing);
            CHECK(sizes.text() == "2560x1440 1280x720\n");
            // the player makes it smaller with the mouse: that's the size it has; one of the usual ones was chosen in the game
            CHECK(keeper.see({1311, 805}, screen, 2.0, is(Kind::Resizable), sizes, 30.0) == Do::Nothing && asked == 2);
            CHECK(keeper.see({1600, 900}, screen, 2.0, is(Kind::Resizable), sizes, 40.0) == Do::Enlarge && keeper.target() == (Size{3200, 1800}));
            CHECK(keeper.see({3200, 1744}, screen, 2.0, is(Kind::Resizable), sizes, 40.5) == Do::Nothing); // no room for all of it
            CHECK(sizes.text() == "3200x1744 1600x900\n2560x1440 1280x720\n");
            // one that goes back right away wants no other size
            CHECK(keeper.see({1600, 900}, screen, 2.0, is(Kind::Resizable), sizes, 41.0) == Do::Nothing);
            CHECK(keeper.see({1600, 900}, screen, 2.0, is(Kind::Resizable), sizes, 400.0) == Do::Nothing);

            // the next start: the game has saved the size
            WindowKeeper next;
            CHECK(next.see({1500, 900}, screen, 1.5, is(Kind::Resizable), sizes, 1.0) == Do::Enlarge && next.target() == (Size{2250, 1350}));
            WindowKeeper saved;
            sizes.add(1800, 1000, 900, 500);
            CHECK(saved.see({1800, 1000}, screen, 2.0, is(Kind::Resizable), sizes, 1.0) == Do::Nothing);
            CHECK(saved.see({1800, 1000}, screen, 2.0, is(Kind::Resizable), sizes, 100.0) == Do::Nothing);
        }
        {
            // a game that goes on drawing what it drew: back to what it was, and that's it
            WindowKeeper keeper;
            WindowSizes  sizes;
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Resizable), sizes, 2.0) == Do::Enlarge);
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Resizable), sizes, 4.0) == Do::Nothing);
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Resizable), sizes, 5.1) == Do::Restore && keeper.before() == (Size{1280, 720}));
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Resizable), sizes, 50.0) == Do::Nothing && sizes.text().empty());
        }
        {
            // a window that can't be resized, one that has the size already, a tiny one, and without supersampling
            WindowKeeper keeper;
            WindowSizes  sizes;
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Fixed), sizes, 2.0) == Do::TellPlayer && keeper.target() == (Size{2560, 1440}));
            asked = 0;
            CHECK(keeper.see({1280, 720}, screen, 2.0, is(Kind::Fixed), sizes, 3.0) == Do::Nothing);
            CHECK(keeper.see({2560, 1440}, screen, 2.0, is(Kind::Resizable), sizes, 4.0) == Do::Nothing);
            CHECK(keeper.see({200, 100}, screen, 2.0, is(Kind::Resizable), sizes, 5.0) == Do::Nothing);
            CHECK(keeper.see({1024, 768}, screen, 1.0, is(Kind::Resizable), sizes, 6.0) == Do::Nothing && asked == 0);
        }

        // games and players that do things by chance, over several starts: a window doesn't grow by itself, neither while the game
        // runs nor from one start to the next
        std::mt19937 random(4711);
        const auto   chance = [&](int percent) { return int(random() % 100) < percent; };
        for (int game = 0; game < 1000; game++)
        {
            static constexpr Size list[] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1600, 900}, {1500, 800}, {900, 1000}};
            // (in the game's settings one of the usual ones: another one could as well be from the player's mouse)
            constexpr size_t chosen = 5;
            const double times   = (std::array{1.25, 1.5, 2.0, 3.0})[random() % 4];
            const bool   follows = chance(80), saves = chance(70);     // the game takes the window's size, and has it the next time
            const double goesBack = chance(15) ? 0.2 + random() % 30 / 10.0 : 0.0; // it wants its own size back after a while
            const Size   usual   = list[random() % 7];
            Size         saved   = usual;
            WindowSizes  sizes;
            std::string  log;
            for (int start = 0; start < 4; start++)
            {
                WindowKeeper keeper;
                Size         window = saved, before = saved;
                int          choices = 0, enlargements = 0;
                double       changed = 0.0;
                log += "start " + std::to_string(window.width) + "x" + std::to_string(window.height) + "; ";
                for (double now = 1.0; now < 60.0; now += 0.25)
                {
                    if (changed > 0.0 && goesBack > 0.0 && now - changed > goesBack)
                        window = before, changed = 0.0;
                    switch (keeper.see(window, screen, times, is(Kind::Resizable), sizes, now))
                    {
                        case Do::Enlarge:
                            enlargements++;
                            log += "enlarged to " + std::to_string(keeper.target().width) + "; ";
                            before = window;
                            if (follows)
                                window = keeper.target(), changed = now;
                            break;
                        case Do::Restore: window = keeper.before(); break;
                        default: break;
                    }
                    if (now > 10.0 && chance(1))
                    {
                        // chosen in the game's settings
                        window  = list[random() % chosen];
                        changed = 0.0;
                        choices++;
                        log += "chosen " + std::to_string(window.width) + "; ";
                    }
                }
                const bool fine = enlargements <= choices + 1 && window.width <= uint32_t(screen.width * times) + 2;
                CHECK(fine);
                if (!fine)
                    std::cerr << "times " << times << ", " << log << std::endl;
                // one that vkPost has made larger before, and nobody did anything: as it was at the start
                int        width = 0, height = 0;
                const bool same  = choices > 0 || !sizes.find(int(saved.width), int(saved.height), width, height) || window == saved;
                CHECK(same);
                if (!same)
                    std::cerr << "times " << times << ", " << log << std::endl;
                saved = saves ? window : usual;
            }
        }

        // how large a picture is on the screen
        const auto shown = [](const char* option, uint32_t modeWidth, uint32_t modeHeight, uint32_t w, uint32_t h) {
            return supersampledOnScreen(parseSupersampling(option), 1920, 1080, modeWidth, modeHeight, w, h) ? std::to_string(w) + "x" + std::to_string(h) : "";
        };
        CHECK(shown("2", 0, 0, 3840, 2160) == "1920x1080" && shown("2", 0, 0, 1280, 720) == "640x360" && shown("1.5", 0, 0, 800, 500) == "533x333");
        // the game has chosen another resolution in fullscreen: that's the whole screen then, and one that is smaller than it isn't for us
        CHECK(shown("2", 2560, 1440, 2560, 1440) == "1920x1080" && shown("2", 1280, 720, 1280, 720).empty() && shown("2", 1920, 1080, 1920, 1080).empty());
        CHECK(shown("2560x2160", 0, 0, 2560, 2160) == "1280x1080" && shown("off", 0, 0, 2560, 2160).empty() && shown("2", 0, 0, 0, 5).empty());
    }

    void testLargerScreen()
    {
        // off: nothing changes
        LargerScreen none, off(parseSupersampling("off"), 1920, 1080), nowhere(parseSupersampling("2"), 0, 1080);
        CHECK(!none.on() && !off.on() && !nowhere.on() && off.largerX(17) == 17 && off.realWidth(33) == 33);

        const LargerScreen twice(parseSupersampling("2"), 1920, 1080);
        CHECK(twice.on() && twice.width() == 3840 && twice.height() == 2160);
        CHECK(twice.largerX(960) == 1920 && twice.realY(1080) == 540 && twice.largerX(-7) == -14 && twice.realX(-14) == -7);
        CHECK(twice.largerX(0.5) == 1.0 && twice.realY(3.0) == 1.5);

        // a resolution of another shape: each direction has its own factor
        const LargerScreen shape(parseSupersampling("2560x2160"), 1280, 720);
        CHECK(shape.width() == 2560 && shape.height() == 2160 && shape.largerX(100) == 200 && shape.largerY(100) == 300);
        unsigned width = 1280, height = 720;
        shape.largerMode(width, height);
        CHECK(width == 2560 && height == 2160);
        // a turned monitor has the modes of one that isn't
        const LargerScreen turned(parseSupersampling("1440x3840"), 720, 1280);
        width  = 1280;
        height = 720;
        turned.largerMode(width, height);
        CHECK(width == 3840 && height == 1440);

        for (const char* factor : {"1.25", "1.3", "1.5", "1.7", "2", "2.5", "3", "4", "3000x1700"})
        {
            for (const auto& [monitorWidth, monitorHeight] : {std::pair{1920, 1080}, {1366, 768}, {1280, 800}, {2560, 1440}, {1080, 1920}, {3440, 1440}})
            {
                const LargerScreen screen(parseSupersampling(factor), monitorWidth, monitorHeight);
                CHECK(screen.on());
                // the screen itself is exact in both directions, and so is every real size and place
                CHECK(screen.largerWidth(monitorWidth) == screen.width() && screen.largerHeight(monitorHeight) == screen.height());
                CHECK(screen.realWidth(screen.width()) == monitorWidth && screen.realHeight(screen.height()) == monitorHeight);
                bool exact = true, asked = true;
                for (int real = 0; real <= monitorWidth; real++)
                    exact = exact && screen.realX(screen.largerX(real)) == real && screen.realWidth(screen.largerWidth(real)) == real;
                // the game finds the size it asked for, whatever became of it by rounding
                for (int size = 1; size <= screen.width(); size++)
                    asked = asked && screen.largerWidth(screen.realWidth(size), size) == size && screen.realWidth(size) >= 1;
                CHECK(exact && asked);
                // but not after somebody else changed it
                CHECK(screen.largerWidth(500, 100) == screen.largerX(500));

                // the mouse: where the game puts it, it finds it, and the last pixel is within reach
                LargerPointer pointer;
                const int     w = screen.width(), h = screen.height();
                double        x = 0, y = 0;
                int           realX = 0, realY = 0;
                bool          found = true;
                for (int at = 0; at < w; at += 7)
                {
                    pointer.warp(screen, 5, at, h / 2, realX, realY);
                    pointer.position(screen, 5, realX, realY, monitorWidth, monitorHeight, w, h, x, y);
                    found = found && x == at && y == h / 2 && realX >= 0 && realX < monitorWidth;
                }
                pointer.warp(screen, 5, w - 1, h - 1, realX, realY);
                CHECK(found && realX == monitorWidth - 1 && realY == monitorHeight - 1);
                pointer.position(screen, 5, monitorWidth - 1, monitorHeight - 1, monitorWidth, monitorHeight, w, h, x, y);
                CHECK(std::lround(x) == w - 1 && std::lround(y) == h - 1);
                pointer.position(screen, 5, 0, 0, monitorWidth, monitorHeight, w, h, x, y);
                CHECK(x == 0 && y == 0);
                // another window has nothing to do with where it was put in the first one
                pointer.warp(screen, 5, 3, 3, realX, realY);
                pointer.position(screen, 6, realX, realY, 0, 0, 0, 0, x, y);
                CHECK(x == screen.largerX(double(realX)) && y == screen.largerY(double(realY)));
                // it never goes back when it moves on
                double before = -1.0;
                bool   forward = true;
                for (int at = 0; at < monitorWidth; at++)
                {
                    pointer.position(screen, 7, at, 0, monitorWidth, monitorHeight, w, h, x, y);
                    forward = forward && x > before && x <= w - 1;
                    before  = x;
                }
                CHECK(forward);
            }
        }
        testSteering();
    }

    void testRunRecord()
    {
        Sandbox sandbox;
        // the app's name as a file name: nothing that leads out of the folder or hides the file
        CHECK(RunRecord::fileName("Hades") == "Hades");
        CHECK(RunRecord::fileName("../../etc/passwd") == "_.._etc_passwd");
        CHECK(RunRecord::fileName("..") == "unknown");
        CHECK(RunRecord::fileName("") == "unknown");
        CHECK(RunRecord::fileName("C:\\Games\\a\nb") == "C:_Games_a_b");
        CHECK(RunRecord::fileName(std::string(500, 'x')).size() == 120);

        sandbox.write("config/vkPost/vkPost.conf", "effects = cas\n");
        Config    config;
        RunRecord record;
        record.setAll("error", {"before the start"});
        record.write();
        CHECK(!fs::exists(sandbox.dir / "cache/vkPost/games/UnitTestApp")); // not started: no file
        record.start(&config, "vulkan");
        CHECK(!fs::exists(sandbox.dir / "cache/vkPost/games/UnitTestApp"));
        record.setChain(&config, {"cas", "smaa"}, {"broken: line 1\nline 2", "second"});
        auto read = [&]() {
            std::ifstream     file(sandbox.dir / "cache/vkPost/games/UnitTestApp");
            std::stringstream text;
            text << file.rdbuf();
            return text.str();
        };
        std::string text = read();
        CHECK(text.find("app=UnitTestApp\n") != std::string::npos);
        CHECK(text.find("api=vulkan\n") != std::string::npos);
        CHECK(text.find("effects=cas,smaa\n") != std::string::npos);
        CHECK(text.find("error=broken: line 1 line 2\nerror=second\n") != std::string::npos); // a line each
        CHECK(text.find("before the start") == std::string::npos);
        CHECK(text.find("config=" + (sandbox.dir / "config/vkPost/vkPost.conf").string() + "\n") != std::string::npos);
        record.setChain(&config, {}, {});
        text = read();
        CHECK(text.find("effects=none\n") != std::string::npos);
        CHECK(text.find("error=") == std::string::npos);

        // what a game drew with the last time
        CHECK(RunRecord::lastApi("UnitTestApp") == "vulkan" && RunRecord::lastApi("NeverSeen").empty());
        sandbox.write("cache/vkPost/games/OnZink", "api=vulkan\napp=OnZink\nthrough=Zink (OpenGL)\n");
        sandbox.write("cache/vkPost/games/OnOpenGL", "api=opengl\n");
        CHECK(RunRecord::lastApi("OnZink") == "opengl" && RunRecord::lastApi("OnOpenGL") == "opengl");
        fs::remove(sandbox.dir / "cache/vkPost/games/OnZink");
        fs::remove(sandbox.dir / "cache/vkPost/games/OnOpenGL");

        // the oldest ones go
        const fs::path games = sandbox.dir / "cache/vkPost/games";
        for (int i = 0; i < 12; i++)
        {
            sandbox.write("cache/vkPost/games/game" + std::to_string(i), "app=x\n");
            fs::last_write_time(games / ("game" + std::to_string(i)), fs::file_time_type::clock::now() - std::chrono::hours(100 - i));
        }
        RunRecord::removeOld(games.string(), 5);
        CHECK(std::distance(fs::directory_iterator(games), fs::directory_iterator()) == 5);
        CHECK(fs::exists(games / "UnitTestApp") && fs::exists(games / "game11") && !fs::exists(games / "game7"));
        RunRecord::removeOld((sandbox.dir / "nowhere").string(), 5);
    }

    void testTimings()
    {
        // one line per effect, the names padded to the longest, and the total
        const std::string text = RuntimeControl::formatTimings({"cas", "vignette"}, {0.125, 1.5});
        CHECK(text == "GPU time\ncas        0.12 ms\nvignette   1.50 ms\ntotal      1.62 ms" || text == "GPU time\ncas        0.13 ms\nvignette   1.50 ms\ntotal      1.63 ms");

        // the first frame is shown right away, then the average of half a second
        RuntimeControl control;
        control.addTimings({"cas"}, {1.0}, 1000);
        CHECK(control.timingsText.find("1.00 ms") != std::string::npos);
        control.addTimings({"cas"}, {3.0}, 1000 + 100000000ull);
        CHECK(control.timingsText.find("1.00 ms") != std::string::npos);
        control.addTimings({"cas"}, {5.0}, 1000 + 500000000ull);
        CHECK(control.timingsText.find("4.00 ms") != std::string::npos); // (3 + 5) / 2
        // another chain starts over
        control.addTimings({"fxaa"}, {2.0}, 1000 + 600000000ull);
        CHECK(control.timingNames == std::vector<std::string>{"fxaa"});

        // shown below a message, or why there are none
        control.showTimings = true;
        CHECK(control.visibleMessage().rfind("GPU time", 0) == 0);
        control.timingsText.clear();
        control.timingsUnavailable = "GPU time: the effects are off";
        CHECK(control.visibleMessage() == "GPU time: the effects are off");
        control.showTimings = false;
        CHECK(control.visibleMessage().empty());
    }

    void testDiskCache()
    {
        Sandbox sandbox;
        setenv("XDG_CACHE_HOME", (sandbox.dir / "cache").c_str(), 1);

        // the hash is stable (cache files of an earlier run must be found again) and different for different data
        CHECK(hashHex("") == hashHex("") && hashHex("").size() == 32);
        CHECK(hashHex("abc") != hashHex("abd") && hashHex("a") != hashHex(std::string("a\0", 2)));
        CHECK(hashHex("vkPost") == "55d83d823edac988bc48a689bb28c7f9"); // computed independently: FNV-1a and the variant

        const std::string dir = cacheDirectory("test");
        CHECK(dir == (sandbox.dir / "cache/vkPost/test").string() && fs::is_directory(dir));
        CHECK(!readCacheFile(dir + "/missing.bin"));
        const std::string data = "compiled shader";
        CHECK(writeCacheFile(dir + "/a.bin", data.data(), data.size()));
        auto read = readCacheFile(dir + "/a.bin");
        CHECK(read && std::string(read->begin(), read->end()) == data);
        CHECK(!readCacheFile(dir + "/a.bin", 4)); // bigger than allowed

        // the oldest files go when the folder gets too big
        const std::string big(1000, 'x');
        for (int i = 0; i < 5; i++)
        {
            CHECK(writeCacheFile(dir + "/big" + std::to_string(i) + ".bin", big.data(), big.size(), 3500));
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(fs::exists(dir + "/big4.bin") && !fs::exists(dir + "/big0.bin"));
        uintmax_t total = 0;
        for (const auto& entry : fs::directory_iterator(dir))
            total += entry.file_size();
        CHECK(total <= 3500);

        // shaderCache = off turns the caches off
        sandbox.write("vkPost.conf", "shaderCache = off\n");
        Config off;
        CHECK(!shaderCacheEnabled(&off));
        sandbox.write("vkPost.conf", "effects = cas\n");
        Config on;
        CHECK(shaderCacheEnabled(&on));

        // decoded texture images are kept, a changed file is decoded again
        const uint8_t red[4 * 4] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
        const uint8_t blue[4 * 4] = {0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255};
        const std::string png = (sandbox.dir / "texture.png").string();
        CHECK(stbi_write_png(png.c_str(), 2, 2, 4, red, 8));
        auto first = loadReshadeTextureImage(png, "texture", 2, 2, 4);
        CHECK(first.size() == 16 && first[0] == 255 && first[2] == 0);
        auto again = loadReshadeTextureImage(png, "texture", 2, 2, 4);
        CHECK(again == first);
        CHECK(loadReshadeTextureImage(png, "texture", 1, 1, 4).size() == 4); // another size is another entry
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(stbi_write_png(png.c_str(), 2, 2, 4, blue, 8));
        auto changed = loadReshadeTextureImage(png, "texture", 2, 2, 4);
        CHECK(changed.size() == 16 && changed[0] == 0 && changed[2] == 255);
        unsetenv("XDG_CACHE_HOME");
    }

    void testReshadePresets()
    {
        // the preset format: BOM, comments, Windows line endings, the global keys and the sections
        const ReshadePreset preset = parseReshadePreset("\xEF\xBB\xBF"
                                                        "; written by ReShade\r\n"
                                                        "KeyLumaSharpen=46,0,0,0\r\n"
                                                        "PreprocessorDefinitions=RESHADE_DEPTH_INPUT_IS_REVERSED=0,FLAG\r\n"
                                                        "Techniques=Vibrance@Vibrance.fx,LumaSharpen@LumaSharpen.fx,SMAA@SMAA.fx\r\n"
                                                        "TechniqueSorting=SMAA@SMAA.fx,Off@Off.fx,LumaSharpen@LumaSharpen.fx,Vibrance@Vibrance.fx\r\n"
                                                        "\r\n"
                                                        "[LumaSharpen.fx]\r\n"
                                                        "sharp_strength=0.650000\r\n"
                                                        "pattern=1\r\n"
                                                        "\r\n"
                                                        "[Vibrance.fx]\r\n"
                                                        "VibranceRGBBalance=1.000000,0.800000,0.600000\r\n"
                                                        "PreprocessorDefinitions=VIBRANCE_MODE=2\r\n",
                                                        "/presets/test.ini");
        CHECK(preset.techniques.size() == 3);
        // TechniqueSorting's order, for those in Techniques (Off isn't on)
        CHECK(preset.techniques.size() == 3 && preset.techniques[0].name == "SMAA" && preset.techniques[0].file == "SMAA.fx");
        CHECK(preset.techniques.size() == 3 && preset.techniques[1].name == "LumaSharpen" && preset.techniques[2].name == "Vibrance");
        CHECK(preset.setting("LumaSharpen.fx", "sharp_strength") && *preset.setting("LumaSharpen.fx", "sharp_strength") == "0.650000");
        CHECK(preset.setting("lumasharpen.FX", "pattern") && *preset.setting("lumasharpen.FX", "pattern") == "1"); // any case
        CHECK(!preset.setting("LumaSharpen.fx", "missing"));
        CHECK(!preset.setting("Vibrance.fx", "sharp_strength")); // only the file's own section
        CHECK(preset.setting("Vibrance.fx", "VibranceRGBBalance") && *preset.setting("Vibrance.fx", "VibranceRGBBalance") == "1.000000,0.800000,0.600000");
        auto definitions = preset.definitionsFor("Vibrance.fx");
        CHECK(definitions.size() == 3);
        CHECK(definitions.size() == 3 && definitions[0].first == "RESHADE_DEPTH_INPUT_IS_REVERSED" && definitions[0].second == "0");
        CHECK(definitions.size() == 3 && definitions[1].first == "FLAG" && definitions[1].second == "1");
        CHECK(definitions.size() == 3 && definitions[2].first == "VIBRANCE_MODE" && definitions[2].second == "2");
        CHECK(preset.definitionsFor("SMAA.fx").size() == 2);

        // without TechniqueSorting the order of Techniques; ReShade 3 names without files
        const ReshadePreset old = parseReshadePreset("Techniques=B,A\n[A.fx]\nx=1\n");
        CHECK(old.techniques.size() == 2 && old.techniques[0].name == "B" && old.techniques[0].file.empty() && old.techniques[1].name == "A");
        CHECK(parseReshadePreset("").techniques.empty());
        CHECK(parseReshadePreset("garbage\n[\n=\n]\nTechniques=\n").techniques.empty());

        CHECK(isReshadePresetFile("/a/ReShadePreset.INI") && !isReshadePresetFile("/a/shader.fx") && !isReshadePresetFile(".ini"));

        // effects set to a preset become its techniques; shader files are searched for; Technique@File picks a technique
        Sandbox sandbox;
        sandbox.write("presets/Shaders/Two.fx", "technique First { }\ntechnique Second { }\n");
        sandbox.write("presets/Shaders/Old.fx", "technique  OldStyle\n{ }\n");
        sandbox.write("presets/game.ini",
                      "Techniques=Second@Two.fx,First@Two.fx,OldStyle\nTechniqueSorting=First@Two.fx,Second@Two.fx,OldStyle\n"
                      "[Two.fx]\nStrength=0.25\n[Old.fx]\nStrength=0.5\n");
        sandbox.write("shaders/Two.fx", "technique First { }\ntechnique Second { }\n");
        sandbox.write("vkPost.conf",
                      "effects = cas:game:pick:plain\n"
                      "game = " + (sandbox.dir / "presets/game.ini").string() + "\n"
                      "pick = Second@Two.fx\n"
                      "plain = " + (sandbox.dir / "shaders/Two.fx").string() + "\n"
                      "reshadeIncludePath = " + (sandbox.dir / "shaders").string() + "\n"
                      "Strength = 0.9\n");
        Config config;
        auto   effects = expandReshadePresets(&config, config.getOption<std::vector<std::string>>("effects"));
        CHECK(effects.size() == 6);
        CHECK(effects.size() == 6 && effects[0] == "cas" && effects[1] == "game/First@Two.fx" && effects[2] == "game/Second@Two.fx");
        CHECK(effects.size() == 6 && effects[3] == "game/OldStyle" && effects[4] == "pick" && effects[5] == "plain");

        auto first = resolveReshadeEffect(&config, "game/First@Two.fx");
        CHECK(first.shaderFile == (sandbox.dir / "shaders/Two.fx").string()); // reshadeIncludePath comes first
        CHECK(first.technique == "First" && first.preset && first.presetFile == "Two.fx");
        auto old3 = resolveReshadeEffect(&config, "game/OldStyle");
        CHECK(old3.shaderFile == (sandbox.dir / "presets/Shaders/Old.fx").string()); // next to the preset, in Shaders
        CHECK(old3.technique == "OldStyle" && old3.presetFile == "Old.fx");
        auto pick = resolveReshadeEffect(&config, "pick");
        CHECK(pick.technique == "Second" && !pick.preset && pick.shaderFile == (sandbox.dir / "shaders/Two.fx").string());
        CHECK(resolveReshadeEffect(&config, "plain").technique.empty());
        CHECK(throws([&] { resolveReshadeEffect(&config, "unknown"); }));
        CHECK(throws([&] { resolveReshadeEffect(&config, "cas/First@Two.fx"); })); // cas isn't a preset

        // a changed preset is a config change
        CHECK(!config.fileChanged());
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        sandbox.write("presets/game.ini", "Techniques=First@Two.fx\n");
        CHECK(config.fileChanged());
        config.reload();
        effects = expandReshadePresets(&config, config.getOption<std::vector<std::string>>("effects"));
        CHECK(effects.size() == 4 && effects[1] == "game/First@Two.fx");

        // a preset that can't be read stays one effect, which reports the error when it is loaded
        sandbox.write("vkPost.conf", "effects = missing\nmissing = /no/such/preset.ini\n");
        config.reload();
        effects = expandReshadePresets(&config, config.getOption<std::vector<std::string>>("effects"));
        CHECK(effects.size() == 1 && effects[0] == "missing");
        CHECK(throws([&] { resolveReshadeEffect(&config, "missing"); }));
    }
    // fpsLimit: frames at the limit's pace, a late frame isn't followed by a burst, the menu and `vkpost set` change it
    // without rebuilding the effects, and the colorblind effect's names
    // controller buttons: names, combinations on one controller, the D-pad as a hat, analog triggers, key actions that
    // fire once per press from the keyboard or the controller
    void testGamepad()
    {
        CHECK(parseGamepadBinding("Back+RB").buttons == std::vector<uint16_t>({BTN_SELECT, BTN_TR}));
        CHECK(parseGamepadBinding("select + r1").buttons == std::vector<uint16_t>({BTN_SELECT, BTN_TR}));
        CHECK(parseGamepadBinding("Square").buttons == std::vector<uint16_t>({BTN_WEST}));
        CHECK(!parseGamepadBinding("Back+Jump").valid() && !parseGamepadBinding("").valid());

        GamepadState pad;
        const int    first = pad.addTestDevice(), second = pad.addTestDevice();
        auto         send  = [&](int device, uint16_t type, uint16_t code, int32_t value) {
            input_event event = {};
            event.type        = type;
            event.code        = code;
            event.value       = value;
            pad.processEvent(device, event);
        };
        const GamepadBinding combo = parseGamepadBinding("Back+RB");
        send(first, EV_KEY, BTN_SELECT, 1);
        CHECK(!pad.isPressed(combo));
        send(second, EV_KEY, BTN_TR, 1); // on another controller: no combination
        CHECK(!pad.isPressed(combo));
        send(first, EV_KEY, BTN_TR, 1);
        CHECK(pad.isPressed(combo));
        send(first, EV_KEY, BTN_SELECT, 0);
        CHECK(!pad.isPressed(combo));
        // the D-pad as a hat, analog triggers past half way
        send(first, EV_ABS, ABS_HAT0Y, -1);
        CHECK(pad.isPressed(parseGamepadBinding("DpadUp")) && !pad.isPressed(parseGamepadBinding("DpadDown")));
        send(first, EV_ABS, ABS_HAT0Y, 0);
        CHECK(!pad.isPressed(parseGamepadBinding("DpadUp")));
        send(first, EV_ABS, ABS_RZ, 100);
        CHECK(!pad.isPressed(parseGamepadBinding("RT")));
        send(first, EV_ABS, ABS_RZ, 200);
        CHECK(pad.isPressed(parseGamepadBinding("RT")));
        send(second, EV_KEY, BTN_TL2, 1); // a digital trigger
        CHECK(pad.isPressed(parseGamepadBinding("LT")));

        // a key action: once per press, from either
        KeyAction     action;
        KeyboardState keyboard;
        action.set("", "Start");
        CHECK(!action.pressed(keyboard, pad));
        send(first, EV_KEY, BTN_START, 1);
        CHECK(action.pressed(keyboard, pad) && !action.pressed(keyboard, pad));
        send(first, EV_KEY, BTN_START, 0);
        CHECK(!action.pressed(keyboard, pad));
        send(first, EV_KEY, BTN_START, 1);
        CHECK(action.pressed(keyboard, pad));

        // the controllers are read only with a button set for something
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\n");
        Config         config;
        RuntimeControl control;
        control.start(&config, {});
        control.remoteEnabled = false;
        CHECK(!control.gamepad.enabled());
        sandbox.write("vkPost.conf", "effects = cas\ntoggleButton = Back+RB\nmenuButton = Back+LB\n");
        config.reload();
        control.applyConfig(&config);
        CHECK(control.gamepad.enabled() && control.toggleKey.pad.buttons.size() == 2 && control.menuUp.pad.valid());
    }

    // the settings menu's effects: added (a built-in effect, an installed shader file), moved and removed with a controller
    // fake Vulkan handles for the depth tracker (it only compares them)
    template<typename T> T fakeHandle(uint64_t value)
    {
        if constexpr (std::is_pointer_v<T>)
            return reinterpret_cast<T>(static_cast<uintptr_t>(value));
        else
            return static_cast<T>(value);
    }

    // depthBeforeClear: which clears need a copy of the depth first
    void testEarlyClear()
    {
        EarlyClear clears;
        CHECK(!clears.copying() && !clears.copyBefore(1000));
        // the scene, a clear, the weapon: noticed after ten frames
        for (int i = 0; i < 9; i++)
            clears.frame(3000, 1500, 6);
        CHECK(!clears.copying());
        clears.frame(3000, 1500, 6);
        CHECK(clears.copying() && clears.copyBefore(3000) && clears.copyBefore(1500));
        CHECK(!clears.copyBefore(6) && !clears.copyBefore(0)); // the clear at the start of the next frame
        // a menu without it for a while changes nothing, a second does
        for (int i = 0; i < 59; i++)
            clears.frame(0, 0, 500);
        CHECK(clears.copying());
        clears.frame(3000, 1500, 6);
        for (int i = 0; i < 59; i++)
            clears.frame(0, 0, 500);
        CHECK(clears.copying());
        clears.frame(0, 0, 500);
        CHECK(!clears.copying());
        // less before the clear than after it (a reflection in the same depth buffer): the end of the frame is right
        for (int i = 0; i < 100; i++)
            clears.frame(300, 150, 3000);
        CHECK(!clears.copying());

        // in the tracker: a frame's commands, with the copies they ask for
        DepthTracker tracker;
        tracker.countDraws(true);
        const VkImage         image = fakeHandle<VkImage>(0x100), copy = fakeHandle<VkImage>(0x200);
        const VkImageView     view  = fakeHandle<VkImageView>(0x300);
        const VkCommandBuffer cb    = fakeHandle<VkCommandBuffer>(0x400);
        VkImageCreateInfo     info  = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.format                 = VK_FORMAT_D32_SFLOAT;
        info.extent                 = {320, 240, 1};
        tracker.imageCreated(image, info);
        tracker.viewCreated(view, image);
        VkRenderingAttachmentInfo depth = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depth.imageView                 = view;
        depth.imageLayout               = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depth.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
        VkRenderingAttachmentInfo color = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView                 = fakeHandle<VkImageView>(0x500);
        color.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
        VkRenderingInfo rendering       = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.pDepthAttachment      = &depth;
        rendering.colorAttachmentCount  = 1;
        rendering.pColorAttachments     = &color;
        VkClearRect all                 = {{{0, 0}, {320, 240}}, 0, 1};
        VkClearRect corner              = {{{0, 0}, {32, 32}}, 0, 1};

        DepthTracker::Copy atStart, inside;
        auto               frame = [&](bool query = false) {
            tracker.beginCommandBuffer(cb);
            atStart = tracker.beginRendering(cb, rendering);
            if (query)
                tracker.scope(cb, true);
            tracker.draw(cb, 3000);
            CHECK(!tracker.clearAttachment(cb, 1, &corner)); // not the picture's depth
            inside = tracker.clearAttachment(cb, 1, &all);
            tracker.draw(cb, 6);
            tracker.endPass(cb);
            tracker.submitted(&cb, 1);
            return tracker.choose({320, 240}, true);
        };
        DepthTracker::Choice choice;
        for (int i = 0; i < 10; i++)
        {
            choice = frame();
            CHECK(!atStart && !inside && choice.image == image && choice.copy == VK_NULL_HANDLE);
        }
        CHECK(choice.needsCopy);
        choice = frame();
        CHECK(!inside && choice.needsCopy && choice.copy == VK_NULL_HANDLE); // nowhere to copy to yet
        tracker.setCopyImage(image, copy);
        choice = frame();
        CHECK(!atStart && inside && choice.copy == copy);
        CHECK(inside.image == image && inside.target == copy && inside.layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        // the rendering that goes on after the copy keeps what it had
        CHECK(inside.rendering && inside.rendering->info.colorAttachmentCount == 1 && inside.rendering->info.pColorAttachments != &color);
        CHECK(inside.rendering && inside.rendering->info.pColorAttachments[0].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD
              && inside.rendering->info.pDepthAttachment->loadOp == VK_ATTACHMENT_LOAD_OP_LOAD);
        // inside of a query it can't be ended, and one that doesn't store can't go on
        frame(true);
        CHECK(!inside);
        color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        frame();
        CHECK(!inside);
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        frame();
        CHECK(inside);
        // the effects don't read depth anymore: no copies
        tracker.choose({320, 240}, false);
        frame();
        CHECK(!inside);
    }

    void testDepthTracker()
    {
        // which images can be the depth buffer
        VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType         = VK_IMAGE_TYPE_2D;
        info.format            = VK_FORMAT_D32_SFLOAT;
        info.extent            = {320, 240, 1};
        info.mipLevels         = 1;
        info.arrayLayers       = 1;
        info.samples           = VK_SAMPLE_COUNT_1_BIT;
        info.tiling            = VK_IMAGE_TILING_OPTIMAL;
        info.usage             = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        CHECK(DepthTracker::isCandidate(info));
        {
            VkImageCreateInfo other = info;
            other.samples           = VK_SAMPLE_COUNT_4_BIT;
            CHECK(!DepthTracker::isCandidate(other));
            other       = info;
            other.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
            CHECK(!DepthTracker::isCandidate(other));
            other        = info;
            other.format = VK_FORMAT_R8G8B8A8_UNORM;
            CHECK(!DepthTracker::isCandidate(other));
            other       = info;
            other.flags = VK_IMAGE_CREATE_SPARSE_BINDING_BIT;
            CHECK(!DepthTracker::isCandidate(other));
            other        = info;
            other.extent = {1, 1, 1};
            CHECK(!DepthTracker::isCandidate(other));
            VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
            other                                    = info;
            other.pNext                              = &external;
            CHECK(!DepthTracker::isCandidate(other));
            other           = info;
            other.imageType = VK_IMAGE_TYPE_3D;
            CHECK(!DepthTracker::isCandidate(other));
        }

        // the handle set: lookups, removed entries, a full set
        {
            HandleSet set;
            for (uint64_t i = 1; i <= 100; i++)
                CHECK(set.insert(i * 4096));
            CHECK(set.contains(4096) && set.contains(100 * 4096) && !set.contains(101 * 4096) && !set.contains(0));
            for (uint64_t i = 1; i <= 50; i++)
                set.erase(i * 4096);
            CHECK(!set.contains(4096) && set.contains(51 * 4096));
            CHECK(set.insert(4096) && set.contains(4096));
            HandleSet full;
            uint64_t  inserted = 0;
            for (uint64_t i = 1; i <= HandleSet::capacity + 5; i++)
                inserted += full.insert(i) ? 1 : 0;
            CHECK(inserted == HandleSet::capacity && full.needsRebuild());
            full.clear();
            CHECK(!full.contains(1) && !full.needsRebuild());
        }

        const auto image  = [](uint64_t v) { return fakeHandle<VkImage>(v); };
        const auto view   = [](uint64_t v) { return fakeHandle<VkImageView>(v); };
        const auto cmd    = [](uint64_t v) { return fakeHandle<VkCommandBuffer>(v); };
        const VkImage ui = image(0x1000), scene = image(0x2000), shadow = image(0x3000), unused = image(0x4000);
        const VkImageView uiView = view(0x1100), sceneView = view(0x2100), shadowView = view(0x3100);
        const VkRenderPass  pass     = fakeHandle<VkRenderPass>(0x5000);
        const VkRenderPass  discard  = fakeHandle<VkRenderPass>(0x5100); // the depth isn't stored
        const VkFramebuffer uiFb     = fakeHandle<VkFramebuffer>(0x6000);
        const VkFramebuffer sceneFb  = fakeHandle<VkFramebuffer>(0x6100);
        const VkFramebuffer shadowFb = fakeHandle<VkFramebuffer>(0x6200);
        const VkFramebuffer colorFb  = fakeHandle<VkFramebuffer>(0x6300);
        const VkCommandBuffer a = cmd(0x7000), b = cmd(0x7100), secondary = cmd(0x7200);
        const VkImageLayout attachment = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkImageLayout readOnly   = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        DepthTracker tracker;
        // the UI's depth is created first, like the one the old code always took
        tracker.imageCreated(ui, info);
        tracker.imageCreated(scene, info);
        VkImageCreateInfo shadowInfo = info;
        shadowInfo.extent            = {256, 256, 1};
        tracker.imageCreated(shadow, shadowInfo);
        tracker.imageCreated(unused, info);
        CHECK(tracker.followedImages() == 4 && tracker.follows(scene) && !tracker.follows(image(0x9999)));
        tracker.viewCreated(uiView, ui);
        tracker.viewCreated(sceneView, scene);
        tracker.viewCreated(shadowView, shadow);
        tracker.viewCreated(view(0x8888), image(0x9999)); // not a depth image
        // attachment 0: color, 1: depth
        tracker.renderPassCreated(pass, {VK_IMAGE_LAYOUT_UNDEFINED, attachment}, {false, true}, {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_1_BIT});
        tracker.renderPassCreated(discard, {VK_IMAGE_LAYOUT_UNDEFINED, attachment}, {false, false}, {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_4_BIT});
        CHECK(tracker.attachmentSamples(discard, 1) == VK_SAMPLE_COUNT_4_BIT && tracker.attachmentSamples(fakeHandle<VkRenderPass>(1), 0) == 0);
        const VkImageView colorView = view(0x9100);
        VkImageView       attachments[2];
        attachments[0] = colorView;
        attachments[1] = uiView;
        tracker.framebufferCreated(uiFb, false, attachments, 2);
        attachments[1] = sceneView;
        tracker.framebufferCreated(sceneFb, false, attachments, 2);
        attachments[1] = shadowView;
        tracker.framebufferCreated(shadowFb, false, attachments, 2);
        attachments[1] = colorView;
        tracker.framebufferCreated(colorFb, false, attachments, 2);

        auto renderPass = [&](VkCommandBuffer cb, VkFramebuffer framebuffer, VkRenderPass renderPass = VK_NULL_HANDLE) {
            VkRenderPassBeginInfo begin = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass            = renderPass ? renderPass : pass;
            begin.framebuffer           = framebuffer;
            tracker.beginRenderPass(cb, begin);
        };
        // a frame like a game's: the UI's depth once, the scene's twice, the shadow map's three times
        auto frame = [&](int uiPasses = 1, int scenePasses = 2) {
            tracker.beginCommandBuffer(a);
            for (int i = 0; i < 3; i++)
                renderPass(a, shadowFb);
            for (int i = 0; i < scenePasses; i++)
                renderPass(a, sceneFb);
            for (int i = 0; i < uiPasses; i++)
                renderPass(a, uiFb);
            renderPass(a, colorFb);
            tracker.submitted(&a, 1);
        };

        // nothing used yet: nothing to choose (the unused one has no known layout)
        DepthTracker::Choice choice = tracker.choose({320, 240});
        CHECK(choice.image == VK_NULL_HANDLE);

        frame();
        choice = tracker.choose({320, 240});
        CHECK(choice.image == scene && choice.layout == attachment && choice.uses == 2 && choice.format == VK_FORMAT_D32_SFLOAT);
        CHECK(choice.extent.width == 320 && choice.extent.height == 240);

        // the counts are per choice: recorded but not submitted again counts nothing, the choice stays
        choice = tracker.choose({320, 240});
        CHECK(choice.image == scene && choice.uses == 0);

        // another one wins for a while before it replaces the one in use
        for (int i = 0; i < 29; i++)
        {
            frame(5);
            CHECK(tracker.choose({320, 240}).image == scene);
        }
        frame(5);
        CHECK(tracker.choose({320, 240}).image == ui);
        // one frame of the other doesn't switch back
        frame(1, 2);
        CHECK(tracker.choose({320, 240}).image == ui);
        // frames without any depth use (loading screens) don't count toward a switch
        for (int i = 0; i < 40; i++)
        {
            tracker.beginCommandBuffer(a);
            tracker.submitted(&a, 1);
            CHECK(tracker.choose({320, 240}).image == ui);
        }

        // destroyed: the best one right away
        DepthTracker other;
        other.imageCreated(ui, info);
        other.imageCreated(scene, info);
        other.viewCreated(uiView, ui);
        other.viewCreated(sceneView, scene);
        other.renderPassCreated(pass, {VK_IMAGE_LAYOUT_UNDEFINED, attachment}, {false, true}, {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_1_BIT});
        attachments[1] = uiView;
        other.framebufferCreated(uiFb, false, attachments, 2);
        attachments[1] = sceneView;
        other.framebufferCreated(sceneFb, false, attachments, 2);
        auto otherFrame = [&]() {
            other.beginCommandBuffer(a);
            VkRenderPassBeginInfo begin = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass            = pass;
            begin.framebuffer           = sceneFb;
            other.beginRenderPass(a, begin);
            other.beginRenderPass(a, begin);
            begin.framebuffer = uiFb;
            other.beginRenderPass(a, begin);
            other.submitted(&a, 1);
        };
        otherFrame();
        CHECK(other.choose({320, 240}).image == scene);
        other.imageDestroyed(scene);
        CHECK(other.followedImages() == 1);
        otherFrame(); // its framebuffer still exists, the image doesn't
        choice = other.choose({320, 240});
        CHECK(choice.image == ui && choice.uses == 1);
        other.framebufferDestroyed(sceneFb);
        other.viewDestroyed(uiView);
        other.renderPassDestroyed(pass);

        // layouts count in the order of submission, not of recording
        {
            DepthTracker order;
            order.imageCreated(scene, info);
            order.viewCreated(sceneView, scene);
            order.renderPassCreated(pass, {VK_IMAGE_LAYOUT_UNDEFINED, attachment}, {false, true}, {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_1_BIT});
            attachments[1] = sceneView;
            order.framebufferCreated(sceneFb, false, attachments, 2);
            order.beginCommandBuffer(b);
            order.barrier(b, scene, VK_IMAGE_ASPECT_DEPTH_BIT, readOnly);
            order.barrier(b, scene, VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_GENERAL); // the stencil's own layout
            order.barrier(b, image(0x9999), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_GENERAL); // not followed
            order.beginCommandBuffer(a);
            VkRenderPassBeginInfo begin = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass            = pass;
            begin.framebuffer           = sceneFb;
            order.beginRenderPass(a, begin);
            VkCommandBuffer submit[2] = {a, b};
            order.submitted(submit, 2);
            choice = order.choose({320, 240});
            CHECK(choice.image == scene && choice.layout == readOnly && choice.uses == 1);
            submit[0] = b;
            submit[1] = a;
            order.submitted(submit, 2);
            CHECK(order.choose({320, 240}).layout == attachment);
            // begun again: its old commands don't count anymore
            order.beginCommandBuffer(b);
            order.submitted(&b, 1);
            CHECK(order.choose({320, 240}).layout == attachment);

            // a secondary command buffer's barrier counts where the primary executes it
            order.beginCommandBuffer(secondary);
            order.barrier(secondary, scene, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, readOnly);
            order.beginCommandBuffer(a);
            order.beginRenderPass(a, begin);
            order.executeCommands(a, 1, &secondary);
            order.submitted(&a, 1);
            choice = order.choose({320, 240});
            CHECK(choice.layout == readOnly && choice.uses == 1);
            // a render pass after it in the primary: its final layout
            order.beginCommandBuffer(a);
            order.executeCommands(a, 1, &secondary);
            order.beginRenderPass(a, begin);
            order.submitted(&a, 1);
            CHECK(order.choose({320, 240}).layout == attachment);
        }

        // dynamic rendering: the layout it renders in; a store that is discarded or a resumed render pass isn't a use
        {
            DepthTracker dynamicTracker;
            dynamicTracker.imageCreated(scene, info);
            dynamicTracker.viewCreated(sceneView, scene);
            VkRenderingAttachmentInfo depth = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depth.imageView                 = sceneView;
            depth.imageLayout               = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depth.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo rendering       = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            rendering.pDepthAttachment      = &depth;
            dynamicTracker.beginCommandBuffer(a);
            dynamicTracker.beginRendering(a, rendering);
            rendering.flags = VK_RENDERING_RESUMING_BIT;
            dynamicTracker.beginRendering(a, rendering);
            rendering.flags = 0;
            depth.storeOp   = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            dynamicTracker.beginRendering(a, rendering);
            rendering.pDepthAttachment = nullptr;
            dynamicTracker.beginRendering(a, rendering);
            dynamicTracker.submitted(&a, 1);
            choice = dynamicTracker.choose({320, 240});
            // the discarded one is a use too (its depth is still there on most GPUs), the resumed one isn't
            CHECK(choice.image == scene && choice.uses == 2 && choice.layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        }

        // a depth buffer whose depth is discarded (vkcube's) is taken when there is no other; one that is stored wins
        {
            DepthTracker discarded;
            discarded.imageCreated(ui, info);
            discarded.imageCreated(scene, info);
            discarded.viewCreated(uiView, ui);
            discarded.viewCreated(sceneView, scene);
            VkRenderingAttachmentInfo depth = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depth.imageLayout               = attachment;
            VkRenderingInfo rendering       = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            rendering.pDepthAttachment      = &depth;
            auto pass = [&](VkImageView v, VkAttachmentStoreOp store) {
                depth.imageView = v;
                depth.storeOp   = store;
                discarded.beginRendering(a, rendering);
            };
            discarded.beginCommandBuffer(a);
            pass(uiView, VK_ATTACHMENT_STORE_OP_DONT_CARE);
            discarded.submitted(&a, 1);
            CHECK(discarded.choose({320, 240}).image == ui);
            DepthTracker both;
            both.imageCreated(ui, info);
            both.imageCreated(scene, info);
            both.viewCreated(uiView, ui);
            both.viewCreated(sceneView, scene);
            discarded.beginCommandBuffer(a);
            auto bothPass = [&](VkImageView v, VkAttachmentStoreOp store) {
                depth.imageView = v;
                depth.storeOp   = store;
                both.beginRendering(a, rendering);
            };
            both.beginCommandBuffer(a);
            for (int i = 0; i < 3; i++)
                bothPass(uiView, VK_ATTACHMENT_STORE_OP_DONT_CARE);
            bothPass(sceneView, VK_ATTACHMENT_STORE_OP_STORE);
            both.submitted(&a, 1);
            choice = both.choose({320, 240});
            CHECK(choice.image == scene && choice.uses == 1);
        }

        // imageless framebuffers: the attachments come with the render pass
        {
            DepthTracker imageless;
            imageless.imageCreated(scene, info);
            imageless.viewCreated(sceneView, scene);
            imageless.renderPassCreated(pass, {VK_IMAGE_LAYOUT_UNDEFINED, readOnly}, {false, true}, {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_1_BIT});
            imageless.framebufferCreated(sceneFb, true, nullptr, 2);
            VkImageView                     views[2]   = {colorView, sceneView};
            VkRenderPassAttachmentBeginInfo attachInfo = {VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO};
            attachInfo.attachmentCount                 = 2;
            attachInfo.pAttachments                    = views;
            VkRenderPassBeginInfo begin                = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.pNext                                = &attachInfo;
            begin.renderPass                           = pass;
            begin.framebuffer                          = sceneFb;
            imageless.beginCommandBuffer(a);
            imageless.beginRenderPass(a, begin);
            imageless.submitted(&a, 1);
            choice = imageless.choose({320, 240});
            CHECK(choice.image == scene && choice.uses == 1 && choice.layout == readOnly);
        }

        // render scaling: the window's aspect ratio when the game has no depth buffer of the window's size; its size wins
        {
            DepthTracker scaled;
            VkImageCreateInfo small = info, exact = info, wide = info;
            small.extent            = {640, 360, 1};
            exact.extent            = {1280, 720, 1};
            wide.extent             = {1280, 600, 1};
            const VkImage smallImage = image(0xa000), exactImage = image(0xb000), wideImage = image(0xc000);
            scaled.imageCreated(smallImage, small);
            scaled.imageCreated(exactImage, exact);
            scaled.imageCreated(wideImage, wide);
            scaled.viewCreated(view(0xa100), smallImage);
            scaled.viewCreated(view(0xb100), exactImage);
            scaled.viewCreated(view(0xc100), wideImage);
            VkRenderingAttachmentInfo depth = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depth.imageLayout               = attachment;
            depth.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo rendering       = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            rendering.pDepthAttachment      = &depth;
            auto use = [&](VkImageView v, int count) {
                depth.imageView = v;
                for (int i = 0; i < count; i++)
                    scaled.beginRendering(a, rendering);
            };
            scaled.beginCommandBuffer(a);
            use(view(0xa100), 3);
            use(view(0xc100), 9);
            scaled.submitted(&a, 1);
            CHECK(scaled.choose({1280, 720}).image == smallImage);
            DepthTracker::Choice none = scaled.choose({1280, 720});
            CHECK(none.image == smallImage); // kept while nothing is used
            scaled.beginCommandBuffer(a);
            use(view(0xa100), 3);
            use(view(0xb100), 1);
            scaled.submitted(&a, 1);
            // the window's size: it would win after a while (the scaled one is still used)
            for (int i = 0; i < 29; i++)
            {
                scaled.submitted(&a, 1);
                CHECK(scaled.choose({1280, 720}).image == smallImage);
            }
            scaled.submitted(&a, 1);
            CHECK(scaled.choose({1280, 720}).image == exactImage);
        }
    }

    void testMenuEffects()
    {
        Sandbox sandbox;
        sandbox.write("data/vkPost/shaders/Test/Shaders/Vibrance.fx", "// a shader\n");
        sandbox.write("vkPost.conf", "effects = cas:color\nmenuButton = Back+LB\n");
        Config         config;
        RuntimeControl control;
        control.start(&config, {});
        control.remoteEnabled = false;
        std::vector<Setting> settings = builtinSettings(&config, "cas", "cas");
        for (const auto& s : builtinSettings(&config, "color", "color"))
            settings.push_back(s);
        control.setSettings(settings);
        bool reload = false, preset = false;
        control.runCommand("menu on", reload, preset, &config);
        const int pad   = control.gamepad.addTestDevice();
        auto      press = [&](uint16_t button) {
            input_event event = {};
            event.type        = EV_KEY;
            event.code        = button;
            event.value       = 1;
            control.gamepad.processEvent(pad, event);
            control.update(&config);
            event.value = 0;
            control.gamepad.processEvent(pad, event);
            control.update(&config);
        };
        // Up from the first setting: the add row, the last
        press(BTN_DPAD_UP);
        CHECK(control.menuSelection + 1 == control.menuRows.size() && control.menuRows.back().label == "+ add");
        // pick the shader and add it
        const auto& candidates = control.addCandidates;
        const auto  shader     = std::find(candidates.begin(), candidates.end(), "Vibrance.fx");
        CHECK(shader != candidates.end() && std::find(candidates.begin(), candidates.end(), "taa") != candidates.end());
        while (control.addCandidate != size_t(shader - candidates.begin()))
            press(BTN_DPAD_RIGHT);
        press(BTN_START);
        CHECK(config.findOverride("effects") && *config.findOverride("effects") == "cas:color:vibrance");
        CHECK(config.findOverride("vibrance") && *config.findOverride("vibrance") == "Vibrance.fx");
        // the first effect (cas) one down, then taken out
        control.setSettings(settings); // as after the effects were built again
        control.update(&config);
        size_t settingRows = 0;
        for (const auto& s : settings)
            settingRows += size_t(s.components);
        control.menuSelection = settingRows; // "1. cas"
        control.update(&config);
        CHECK(control.menuRows[settingRows].label == "1. cas");
        press(BTN_DPAD_RIGHT);
        CHECK(*config.findOverride("effects") == "color:cas:vibrance");
        control.setSettings(settings);
        control.update(&config);
        CHECK(control.menuSelection == settingRows + 1); // it followed cas
        press(BTN_Y);
        CHECK(*config.findOverride("effects") == "color:vibrance");
        // saved: the chain and the shader's name go into the config
        control.menuSelection = 0;
        press(BTN_START);
        const std::string written = readFile(sandbox.dir / "vkPost.conf");
        CHECK(written.find("effects = color:vibrance") != std::string::npos && written.find("vibrance = Vibrance.fx") != std::string::npos);
    }

    // hot reload: saving a shader, a file it includes, a RetroArch preset or one of its shaders makes the config reload
    void testShaderHotReload()
    {
        Sandbox sandbox;
        sandbox.write("shaders/Look.fx", "#include \"Common.fxh\"\nfloat4 PS(float4 p : SV_Position) : SV_Target { return 1; }\n");
        sandbox.write("shaders/Common.fxh", "#define LOOK 1\n");
        sandbox.write("crt/crt.slangp", "shaders = 1\nshader0 = \"pass.slang\"\n#reference \"base.slangp\"\n");
        sandbox.write("crt/pass.slang", "#version 450\n");
        sandbox.write("crt/base.slangp", "shaders = 0\n");
        sandbox.write("vkPost.conf", "effects = look\nlook = " + (sandbox.dir / "shaders/Look.fx").string() + "\n");
        Config config;
        auto   preprocess = [&] {
            reshadefx::preprocessor preprocessor;
            try
            {
                preprocessReshadeShader(preprocessor, &config, "look", ReshadeTarget());
            }
            catch (const std::exception&)
            {
                // a broken shader: the effect is skipped, its files are still watched
            }
        };
        preprocess();
        watchRetroarchPreset(&config, (sandbox.dir / "crt/crt.slangp").string());
        CHECK(!config.fileChanged());
        auto touch = [&](const char* file, const char* text) {
            sandbox.write(file, text);
            const bool changed = config.fileChanged();
            config.reload();
            preprocess();
            watchRetroarchPreset(&config, (sandbox.dir / "crt/crt.slangp").string());
            return changed;
        };
        CHECK(touch("shaders/Common.fxh", "#define LOOK 2 // saved\n"));
        CHECK(touch("shaders/Look.fx", "#include \"Common.fxh\"\nfloat4 PS(float4 p : SV_Position) : SV_Target { return 0.5; }\n"));
        CHECK(touch("crt/pass.slang", "#version 450 // saved\n"));
        CHECK(touch("crt/base.slangp", "shaders = 0 // saved\n"));
        CHECK(!config.fileChanged());
        // a shader with an error is watched too, so fixing it works the same way
        CHECK(touch("shaders/Common.fxh", "#error broken\n") && !config.fileChanged());
        CHECK(touch("shaders/Common.fxh", "#define LOOK 3\n"));
        // off: nothing but the config
        sandbox.write("vkPost.conf", "effects = look\nreloadOnShaderChange = off\nlook = " + (sandbox.dir / "shaders/Look.fx").string() + "\n");
        config.reload();
        preprocess();
        watchRetroarchPreset(&config, (sandbox.dir / "crt/crt.slangp").string());
        sandbox.write("shaders/Common.fxh", "#define LOOK 4 // not watched\n");
        sandbox.write("crt/pass.slang", "#version 450 // not watched\n");
        CHECK(!config.fileChanged());
    }

    void testFrameLimiter()
    {
        using clock = std::chrono::steady_clock;
        auto elapsedMs = [](clock::time_point since) { return std::chrono::duration<double, std::milli>(clock::now() - since).count(); };

        FrameLimiter limiter;
        auto         start = clock::now();
        for (int i = 0; i < 50; i++)
            limiter.wait();
        CHECK(elapsedMs(start) < 20.0); // no limit

        limiter.setLimit(200.0); // 5 ms
        start = clock::now();
        for (int i = 0; i < 21; i++)
            limiter.wait();
        const double paced = elapsedMs(start);
        CHECK(paced > 99.0 && paced < 140.0);

        // a frame 30 ms late: the next ones keep 5 ms apart from it, instead of catching up
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        limiter.wait();
        start = clock::now();
        for (int i = 0; i < 4; i++)
            limiter.wait();
        const double afterLate = elapsedMs(start);
        CHECK(afterLate > 19.0 && afterLate < 40.0);

        // two windows: each is shown at the limit (20 frames of each in 100 ms, not 200), and a window that is gone
        // starts over
        limiter.wait(1);
        limiter.wait(2);
        start = clock::now();
        for (int i = 0; i < 20; i++)
        {
            limiter.wait(1);
            limiter.wait(2);
        }
        const double twoWindows = elapsedMs(start);
        CHECK(twoWindows > 94.0 && twoWindows < 140.0);
        limiter.forget(1);
        start = clock::now();
        limiter.wait(1);
        CHECK(elapsedMs(start) < 2.0);
        // many windows that are never forgotten (OpenGL drawables) don't make the list grow without end
        for (uint64_t window = 100; window < 400; window++)
            limiter.wait(window);

        // in the background: its own limit, also without the other one, and the game is back at once. Asked for now and then
        std::atomic<bool> away{false};
        std::atomic<int>  asked{0};
        FrameLimiter      background;
        auto              ask = [&] {
            asked++;
            return away.load();
        };
        background.setBackground(4.0, ask);
        start = clock::now();
        for (int i = 0; i < 1000; i++)
            background.wait();
        CHECK(elapsedMs(start) < 50.0 && asked <= 1 && !background.background());
        away = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(110));
        background.wait();
        start = clock::now();
        background.wait();
        const double slowed = elapsedMs(start);
        CHECK(background.background() && slowed > 245.0 && slowed < 300.0 && asked <= 6);
        std::thread comesBack([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            away = false;
        });
        start = clock::now();
        background.wait();
        const double back = elapsedMs(start);
        comesBack.join();
        CHECK(!background.background() && back < 150.0);
        // a background limit above the game's changes nothing, and none at all asks nobody
        background.setLimit(100.0);
        background.setBackground(500.0, ask);
        away = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(110));
        background.wait();
        start = clock::now();
        for (int i = 0; i < 5; i++)
            background.wait();
        CHECK(elapsedMs(start) > 49.0 && elapsedMs(start) < 80.0);
        background.setBackground(0.0, ask);
        asked = 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(110));
        background.wait();
        CHECK(asked == 0 && !background.background());

        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\nfpsLimit = 60\nfpsLimitMethod = early\n");
        Config         config;
        RuntimeControl control;
        control.start(&config, {});
        control.remoteEnabled = false;
        CHECK(std::fabs(control.limiter.limit() - 60.0) < 0.01 && control.limiter.early());
        control.setSettings(generalSettings(&config));
        bool reload = false, preset = false;
        control.runCommand("set fpsLimit=144", reload, preset, &config);
        bool all = false;
        CHECK(std::fabs(control.limiter.limit() - 144.0) < 0.01 && control.takeRebuild(all).empty() && !all);
        control.runCommand("set fpsLimit=fast", reload, preset, &config);
        CHECK(std::fabs(control.limiter.limit() - 144.0) < 0.01);
        control.runCommand("set fpsLimitMethod=late fpsLimit=0", reload, preset, &config);
        CHECK(control.limiter.limit() == 0.0 && !control.limiter.early() && control.takeRebuild(all).empty() && !all);
        Setting found;
        CHECK(findBuiltinSetting(&config, "fpsLimit", found) && found.effect == generalSettingsGroup);
        // depthCapture is turned on and off while the game runs: the effects are built again with or without depth
        CHECK(findBuiltinSetting(&config, "depthCapture", found) && found.effect == generalSettingsGroup && !found.live);
        control.runCommand("set depthCapture=on", reload, preset, &config);
        CHECK(control.takeRebuild(all).empty() && all && config.getOption<bool>("depthCapture", false));

        CHECK(parseColorblindType("Deutan") == 1 && parseColorblindType("protanomaly") == 0 && parseColorblindType("2") == 2
              && parseColorblindType("achromatopsia") == 3 && parseColorblindType("purple") == -1);
        CHECK(builtinEffectName(&config, "Colorblind") == "colorblind");
    }

    // the HDR calibration: its pattern, the options it sets and that it is never in the config file
    void testFrameGeneration()
    {
        auto mode = [](const std::string& options, std::vector<std::string>* errors = nullptr) {
            Sandbox sandbox;
            sandbox.write("vkPost.conf", options);
            Config config;
            return configuredPresentation(&config, errors);
        };
        // on, 2, 3, 4 and the ways of writing on
        for (const char* on : {"on", "true", "yes", "1", "2", "2x", "ON"})
        {
            const PresentationMode m = mode(std::string("frameGeneration = ") + on + "\n");
            CHECK(m.kind == PresentationMode::FrameGeneration && m.extraFrames == 1 && !m.adaptive);
        }
        CHECK(mode("frameGeneration = 3\n").extraFrames == 2 && mode("frameGeneration = 3x\n").extraFrames == 2);
        CHECK(mode("frameGeneration = 4\n").extraFrames == 3);
        CHECK(mode("frameGeneration = 4\n").rate() == "4x" && mode("frameGeneration = 4\n").name() == "frame generation");
        // adaptive: up to frameGenerationMax (2 to 4)
        const PresentationMode adaptive = mode("frameGeneration = adaptive\n");
        CHECK(adaptive.kind == PresentationMode::FrameGeneration && adaptive.adaptive && adaptive.extraFrames == 3);
        CHECK(adaptive.name() == "adaptive frame generation" && adaptive.rate() == "up to 4x");
        CHECK(mode("frameGeneration = auto\nframeGenerationMax = 3\n").extraFrames == 2);
        std::vector<std::string> errors;
        CHECK(mode("frameGeneration = adaptive\nframeGenerationMax = 9\n", &errors).extraFrames == 3 && errors.size() == 1);
        // a new mode is another swapchain: 2x and adaptive, 3x and 4x differ
        CHECK(mode("frameGeneration = on\n") != adaptive && mode("frameGeneration = 3\n") != mode("frameGeneration = 4\n"));
        // off, and what isn't a value
        for (const char* off : {"off", "false", "no", "0"})
            CHECK(mode(std::string("frameGeneration = ") + off + "\n").kind == PresentationMode::None);
        errors.clear();
        CHECK(mode("frameGeneration = 5\n", &errors).kind == PresentationMode::None && errors.size() == 1);
        CHECK(mode("frameGeneration = 4\ncrtBeam = on\n").kind == PresentationMode::FrameGeneration);

        // adaptive: the frames per game frame that fill the refresh rate
        const double ms = 1e6;
        CHECK(adaptiveFrameRate(1000.0 / 60 * ms, 60.0, 4, 1) == 1);  // the game at the refresh rate: none generated
        CHECK(adaptiveFrameRate(1000.0 / 30 * ms, 60.0, 4, 1) == 2);  // half the refresh rate: 2x
        CHECK(adaptiveFrameRate(1000.0 / 40 * ms, 144.0, 4, 2) == 3); // 40 on 144 Hz: 3x (120), 4x doesn't fit
        CHECK(adaptiveFrameRate(1000.0 / 30 * ms, 240.0, 4, 1) == 4); // more than fits: the most
        CHECK(adaptiveFrameRate(1000.0 / 30 * ms, 240.0, 3, 1) == 3);
        CHECK(adaptiveFrameRate(1000.0 / 200 * ms, 60.0, 4, 3) == 1); // faster than the screen
        // a game at about the refreshes of a number gets it (vsync slows it by the little that is missing), a game just
        // below gets the number below
        CHECK(adaptiveFrameRate(1.96 / 120.0 * 1e9, 120.0, 4, 1) == 2);
        CHECK(adaptiveFrameRate(1.93 / 120.0 * 1e9, 120.0, 4, 1) == 1);
        CHECK(adaptiveFrameRate(4.2 / 144.0 * 1e9, 144.0, 4, 3) == 4);
        // the margin: fewer only once clearly below the current number
        CHECK(adaptiveFrameRate(3.9 / 144.0 * 1e9, 144.0, 4, 4) == 4);
        CHECK(adaptiveFrameRate(1.93 / 120.0 * 1e9, 120.0, 4, 2) == 2);
        CHECK(adaptiveFrameRate(3.85 / 144.0 * 1e9, 144.0, 4, 4) == 3);
        CHECK(adaptiveFrameRate(1.5 / 120.0 * 1e9, 120.0, 4, 2) == 1);
        // nothing measured yet: as it is
        CHECK(adaptiveFrameRate(0.0, 144.0, 4, 2) == 2 && adaptiveFrameRate(5e6, 0.0, 4, 3) == 3 && adaptiveFrameRate(0.0, 0.0, 4, 0) == 1);

        // the passes' names carry their arguments
        CHECK(frameGenerationEffectName(1, 3) == frameGenerationEffect + ":1:3");
        CHECK(temporalUpscaleEffectName(1280, 720, 50) == temporalUpscaleEffect + ":1280:720:50");
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\n");
        Config config;
        CHECK(resolveReshadeEffect(&config, frameGenerationEffectName(2, 4)).embedded != nullptr);
        CHECK(resolveReshadeEffect(&config, frameGenerationEffect).embedded != nullptr);
        CHECK(resolveReshadeEffect(&config, temporalUpscaleEffectName(640, 360, 0)).embedded != nullptr);
    }

    // upscaling in OpenGL games made for Linux: a screen with fewer pixels
    void testUpscaledScreen()
    {
        const auto screenOf = [](std::initializer_list<std::pair<const char*, const char*>> options) {
            Config config;
            for (const auto& [name, value] : options)
                config.setOverride(name, value);
            return upscaledScreen(&config);
        };
        const auto size = [](const Supersampling& s, uint32_t w, uint32_t h) {
            s.scale(w, h);
            return std::to_string(w) + "x" + std::to_string(h);
        };
        CHECK(!screenOf({}).on() && !screenOf({{"renderScale", "0.5"}}).on() && !screenOf({{"upscale", "dlss"}}).on());
        CHECK(!screenOf({{"upscale", "fsr"}, {"renderScale", "1"}}).on());
        CHECK(size(screenOf({{"upscale", "fsr"}}), 1920, 1080) == "1440x810" && size(screenOf({{"upscale", "integer"}}), 1920, 1080) == "960x540");
        CHECK(size(screenOf({{"upscale", "nis"}, {"renderScale", "0.6"}}), 2560, 1440) == "1536x864");
        CHECK(size(screenOf({{"upscale", "temporal"}, {"renderResolution", "1280x720"}}), 1920, 1080) == "1280x720");
        CHECK(size(screenOf({{"upscale", "fsr"}, {"renderResolution", "1280x720"}}), 1024, 768) == "1024x720"); // never more than it has
        CHECK(size(screenOf({{"upscale", "fsr"}}), 1, 1) == "1x1");

        // as text, for the programs that a game starts
        for (const char* text : {"2", "1.25", "3840x2160"})
            CHECK(size(Supersampling::ofText(parseSupersampling(text).text()), 1920, 1080) == size(parseSupersampling(text), 1920, 1080));
        for (const auto& screen : {screenOf({{"upscale", "fsr"}}), screenOf({{"upscale", "fsr"}, {"renderScale", "0.333"}}), screenOf({{"upscale", "fsr"}, {"renderResolution", "1280x720"}})})
        {
            const Supersampling again = Supersampling::ofText(screen.text());
            CHECK(again.smaller && again.on() && size(again, 1920, 1080) == size(screen, 1920, 1080) && size(again, 3440, 1440) == size(screen, 3440, 1440));
        }
        for (const char* wrong : {"smaller", "smaller ", "smaller 2", "smaller -0.5", "smaller nan", "smaller 0", "smaller 0x0", "smaller 1280x", "smaller x"})
            CHECK(!Supersampling::ofText(wrong).on() || !Supersampling::ofText(wrong).smaller || size(Supersampling::ofText(wrong), 1920, 1080) == "1920x1080");

        for (const char* scale : {"0.25", "0.33", "0.5", "0.59", "0.67", "0.75", "0.9", "0.99"})
            for (const auto& [monitorWidth, monitorHeight] : {std::pair{1920, 1080}, {1366, 768}, {1280, 800}, {2560, 1440}, {1080, 1920}, {3440, 1440}})
            {
                const LargerScreen screen(screenOf({{"upscale", "fsr"}, {"renderScale", scale}}), monitorWidth, monitorHeight);
                CHECK(screen.on() && screen.smaller() && screen.width() < monitorWidth && screen.height() < monitorHeight);
                CHECK(screen.largerWidth(monitorWidth) == screen.width() && screen.largerHeight(monitorHeight) == screen.height());
                CHECK(screen.realWidth(screen.width()) == monitorWidth && screen.realHeight(screen.height()) == monitorHeight);
                // each place and each size that the game can think of is one of its own again
                bool places = true, sizes = true, order = true;
                for (int x = 0; x < screen.width(); x++)
                {
                    places = places && screen.largerX(screen.realX(x)) == x && screen.realX(x) >= 0 && screen.realX(x) < monitorWidth;
                    sizes  = sizes && screen.largerWidth(screen.realWidth(x + 1), x + 1) == x + 1;
                    order  = order && (x == 0 || screen.realX(x) > screen.realX(x - 1));
                }
                CHECK(places && sizes && order);
                CHECK(screen.largerWidth(1) >= 1 && screen.largerHeight(1) >= 1);
                LargerPointer pointer;
                const int     w = screen.width(), h = screen.height();
                double        x = 0, y = 0;
                int           realX = 0, realY = 0;
                bool          found = true;
                for (int at = 0; at < w; at++)
                {
                    pointer.warp(screen, 5, at, h / 2, realX, realY);
                    pointer.position(screen, 5, realX, realY, monitorWidth, monitorHeight, w, h, x, y);
                    found = found && x == at && y == h / 2 && realX >= 0 && realX < monitorWidth;
                }
                CHECK(found);
            }

        // whether a game draws the smaller picture that it is told, in a picture of its window's own size
        using Answer = gl::OwnSizeWatch::Answer;
        using gl::Drawn;
        const auto watch = [](int frames, auto at) {
            gl::OwnSizeWatch watch;
            watch.begin(400, 300);
            for (int i = 0; i < frames; i++)
                if (watch.due())
                    watch.seeSmaller(at(i));
            return watch.answer();
        };
        CHECK(watch(200, [](int) { return Drawn::LowerLeft; }) == Answer::Follows);
        CHECK(watch(200, [](int) { return Drawn::Everywhere; }) == Answer::OwnSize);
        CHECK(watch(200, [](int) { return Drawn::Unknown; }) == Answer::Unknown);
        CHECK(watch(1, [](int) { return Drawn::Everywhere; }) == Answer::Unknown); // (what it drew before it knew its size)
    }

    // anisotropicFiltering and textureLodBias
    void testTextureSettings()
    {
        for (const auto& [text, times] : {std::pair{"off", 0.0f}, {"", 0.0f}, {"1", 0.0f}, {"2", 2.0f}, {"4x", 4.0f}, {"8", 8.0f}, {"16X", 16.0f}, {"on", 16.0f}})
        {
            std::string error;
            CHECK(parseAnisotropy(text, &error) == times && error.empty());
        }
        for (const char* wrong : {"3", "32", "-2", "nan", "many", "2.5", "x"})
        {
            std::string error;
            CHECK(parseAnisotropy(wrong, &error) == 0.0f && !error.empty());
        }
        const auto bias = [](std::initializer_list<std::pair<const char*, const char*>> options, uint32_t screenWidth) {
            Config config;
            for (const auto& [name, value] : options)
                config.setOverride(name, value);
            return textureSettings(&config, upscaledTextureScale(&config, parseUpscaleMode(config.getOption<std::string>("upscale", "off")), screenWidth)).lodBias;
        };
        CHECK(bias({}, 1920) == 0.0f && bias({{"textureLodBias", "-0.5"}}, 1920) == -0.5f && bias({{"textureLodBias", "-99"}}, 1920) == -4.0f);
        CHECK(std::fabs(bias({{"upscale", "fsr"}, {"renderScale", "0.5"}}, 1920) + 1.0f) < 0.001f);
        CHECK(std::fabs(bias({{"upscale", "nis"}, {"renderScale", "0.5"}, {"textureLodBias", "0.25"}}, 1920) + 0.75f) < 0.001f);
        CHECK(std::fabs(bias({{"upscale", "temporal"}, {"renderResolution", "1280x720"}}, 1920) - std::log2(1280.0f / 1920.0f)) < 0.001f);
        CHECK(bias({{"upscale", "temporal"}, {"renderResolution", "1280x720"}}, 0) == 0.0f); // the screen isn't known
        CHECK(bias({{"upscale", "integer"}, {"renderScale", "0.5"}}, 1920) == 0.0f && bias({{"upscale", "sharp"}}, 1920) == 0.0f);
        CHECK(bias({{"renderScale", "0.5"}}, 1920) == 0.0f);

        // which samplers of a game they're for
        const auto sampler = [](VkFilter filter, float maxLod, VkSamplerAddressMode address) {
            VkSamplerCreateInfo info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            info.magFilter = info.minFilter = filter;
            info.mipmapMode                 = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            info.maxLod                     = maxLod;
            info.addressModeU = info.addressModeV = info.addressModeW = address;
            return info;
        };
        const TextureSettings both = {16.0f, -0.5f}, none;
        constexpr auto        REPEAT = VK_SAMPLER_ADDRESS_MODE_REPEAT, CLAMP = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSamplerCreateInfo   info = sampler(VK_FILTER_LINEAR, 12.0f, REPEAT);
        CHECK(applyTextureSettings(info, both, 16.0f, 15.0f) && info.anisotropyEnable && info.maxAnisotropy == 16.0f && info.mipLodBias == -0.5f);
        CHECK(!applyTextureSettings(info = sampler(VK_FILTER_LINEAR, 12.0f, REPEAT), none, 16.0f, 15.0f));
        CHECK(applyTextureSettings(info = sampler(VK_FILTER_LINEAR, 12.0f, REPEAT), both, 8.0f, 15.0f) && info.maxAnisotropy == 8.0f); // what the card can do
        CHECK(applyTextureSettings(info = sampler(VK_FILTER_LINEAR, 12.0f, REPEAT), both, 0.0f, 15.0f) && !info.anisotropyEnable && info.mipLodBias == -0.5f);
        CHECK(applyTextureSettings(info = sampler(VK_FILTER_LINEAR, 12.0f, CLAMP), both, 16.0f, 15.0f) && info.anisotropyEnable && info.mipLodBias == 0.0f);
        CHECK(!applyTextureSettings(info = sampler(VK_FILTER_NEAREST, 12.0f, REPEAT), both, 16.0f, 15.0f) && !info.anisotropyEnable);
        CHECK(!applyTextureSettings(info = sampler(VK_FILTER_LINEAR, 0.0f, REPEAT), both, 16.0f, 15.0f));
        info               = sampler(VK_FILTER_LINEAR, 12.0f, REPEAT);
        info.compareEnable = VK_TRUE;
        CHECK(!applyTextureSettings(info, both, 16.0f, 15.0f) && info.mipLodBias == 0.0f);
        // the game's own is better already
        info                  = sampler(VK_FILTER_LINEAR, 12.0f, REPEAT);
        info.anisotropyEnable = VK_TRUE;
        info.maxAnisotropy    = 16.0f;
        CHECK(!applyTextureSettings(info, {8.0f, 0.0f}, 16.0f, 15.0f) && info.maxAnisotropy == 16.0f);
        info.mipLodBias = -14.8f;
        CHECK(applyTextureSettings(info, both, 16.0f, 15.0f) && info.mipLodBias == -15.0f);
    }

    void testSupersampling()
    {
        const auto size = [](const char* text, uint32_t w, uint32_t h) {
            parseSupersampling(text).scale(w, h);
            return std::to_string(w) + "x" + std::to_string(h);
        };
        for (const char* off : {"off", "", "0", "1", "1.0", "false", "No", " off "})
        {
            std::string error;
            CHECK(!parseSupersampling(off, &error).on() && error.empty());
            CHECK(size(off, 1920, 1080) == "1920x1080");
            CHECK(supersamplingChoice(off) == "off");
        }
        for (const char* wrong : {"abc", "nan", "inf", "-2", "0.5", "2,5", "3840x", "x2160", "3840x2160x", "3840x2160 60", "2.0.0", "0x10", "1e999", "4k", "0x0", "100"})
        {
            std::string error;
            CHECK(!parseSupersampling(wrong, &error).on() && !error.empty());
            CHECK(size(wrong, 1920, 1080) == "1920x1080");
        }
        CHECK(size("2", 1920, 1080) == "3840x2160" && size("on", 1920, 1080) == "3840x2160" && size("2x", 1920, 1080) == "3840x2160");
        CHECK(size("1.5", 1920, 1080) == "2880x1620" && size("1.25", 1366, 768) == "1708x960" && size(" 4.0 ", 1280, 800) == "5120x3200");
        CHECK(size("8", 1920, 1080) == "7680x4320"); // 4 at most
        CHECK(size("4", 5120, 1440) == "16384x4608"); // as large as graphics cards can, in the window's shape
        CHECK(size("4", 0, 0) == "0x0");
        // a resolution: never less than the window's
        CHECK(size("3840x2160", 1920, 1080) == "3840x2160" && size("3840X2160", 1920, 1200) == "3840x2160");
        CHECK(size("1280x720", 1920, 1080) == "1920x1080" && size("2560x1000", 1920, 1080) == "2560x1080" && size("99999x99999", 800, 600) == "16384x16384");
        CHECK(supersamplingChoice("2") == "2" && supersamplingChoice("2.0") == "2" && supersamplingChoice("1.3") == "1.25" && supersamplingChoice("8") == "4");
        CHECK(supersamplingChoice("3840x2160") == "2" && supersamplingChoice("nonsense") == "off");

        // the list of resolutions as Proton makes it: DEVMODEWs in three depths
        auto modes = [](std::vector<std::pair<uint32_t, uint32_t>> sizes) {
            std::vector<unsigned char> list;
            for (uint32_t depth : {8u, 16u, 32u})
                for (auto [w, h] : sizes)
                {
                    std::vector<unsigned char> mode(220, 0);
                    const uint16_t             bytes = 220;
                    std::memcpy(&mode[68], &bytes, 2);
                    std::memcpy(&mode[168], &depth, 4);
                    std::memcpy(&mode[172], &w, 4);
                    std::memcpy(&mode[176], &h, 4);
                    list.insert(list.end(), mode.begin(), mode.end());
                }
            return list;
        };
        auto sizes = [](const std::vector<unsigned char>& list, uint32_t depth) {
            std::string result;
            for (size_t i = 0; i < list.size(); i += 220)
            {
                uint32_t d, w, h;
                std::memcpy(&d, &list[i + 168], 4);
                std::memcpy(&w, &list[i + 172], 4);
                std::memcpy(&h, &list[i + 176], 4);
                if (d == depth)
                    result += std::to_string(w) + "x" + std::to_string(h) + " ";
            }
            return result;
        };
        const std::vector<std::pair<uint32_t, uint32_t>> proton = {{800, 600}, {1024, 768}, {1280, 720}, {1440, 960}, {1920, 800}, {1280, 1024}, {960, 540}, {1920, 1080}};
        uint32_t                                         w = 0, h = 0;
        auto                                             list = modes(proton);
        CHECK(addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("2"), w, h) && w == 3840 && h == 2160);
        for (uint32_t depth : {8u, 16u, 32u})
            CHECK(sizes(list, depth) == "800x600 1024x768 1280x720 2560x1440 3840x2160 1280x1024 960x540 1920x1080 ");
        // Proton's list for a 1080p screen: larger ones for windows, too, and every size of 16:9 stays
        list = modes({{640, 480}, {960, 540}, {800, 600}, {1024, 768}, {1600, 1200}, {1280, 720}, {1600, 900}, {1440, 900}, {1680, 1050}, {1440, 960}, {1920, 800}, {1280, 1024}, {1920, 1080}});
        uint32_t screenW = 0, screenH = 0;
        CHECK(addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("2"), w, h, &screenW, &screenH) && w == 3840 && screenW == 1920 && screenH == 1080);
        CHECK(sizes(list, 32) == "640x480 960x540 800x600 1024x768 1600x1200 1280x720 1600x900 1440x900 1680x1050 3200x1800 3840x2160 2560x1440 1920x1080 ");
        // a small screen: the only size to do without has the screen's shape
        list = modes({{1280, 720}, {800, 600}, {640, 480}, {960, 540}});
        CHECK(addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("2"), w, h) && sizes(list, 32) == "1280x720 800x600 640x480 2560x1440 ");
        // odd sizes are made even, a resolution is taken as it is
        list = modes({{800, 600}, {960, 540}, {1366, 768}});
        CHECK(addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("1.25"), w, h) && w == 1708 && h == 960);
        list = modes(proton);
        CHECK(addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("3840x1600"), w, h) && w == 3840 && h == 1600);
        // a screen that stands upright, and one of the odd shape itself, whose own sizes stay
        list = modes({{600, 800}, {800, 1920}, {1080, 1920}});
        CHECK(addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("2"), w, h) && sizes(list, 32) == "600x800 2160x3840 1080x1920 ");
        list = modes({{960, 640}, {1440, 960}, {1920, 800}, {1920, 1280}, {2160, 1440}});
        CHECK(addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("1.5"), w, h) && sizes(list, 32) == "960x640 1440x960 3240x2160 1920x1280 2160x1440 ");
        // nothing to change, or no such list: it stays exactly as it is
        list             = modes(proton);
        const auto before = list;
        CHECK(!addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("off"), w, h) && list == before);
        CHECK(!addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("1280x720"), w, h) && list == before);
        CHECK(!addSupersampledMode(list.data(), list.size() / 224, 224, parseSupersampling("2"), w, h) && list == before);
        CHECK(!addSupersampledMode(list.data(), 1, 220, parseSupersampling("2"), w, h) && list == before);
        CHECK(!addSupersampledMode(nullptr, 5, 220, parseSupersampling("2"), w, h));
        list[220 * 3 + 68] = 8; // another structure of 220 bytes
        const auto other   = list;
        CHECK(!addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("2"), w, h) && list == other);
        list = modes({{800, 600}, {1920, 1080}});
        CHECK(!addSupersampledMode(list.data(), list.size() / 220, 220, parseSupersampling("2"), w, h) && sizes(list, 32) == "800x600 1920x1080 ");

        // the desktop: what Wine writes about a screen, a DEVMODEW from its 72nd byte on
        auto settings = [](int32_t x, int32_t y, uint32_t width, uint32_t height) {
            std::vector<unsigned char> data(148, 7);
            std::memcpy(&data[4], &x, 4);
            std::memcpy(&data[8], &y, 4);
            std::memcpy(&data[100], &width, 4);
            std::memcpy(&data[104], &height, 4);
            return data;
        };
        auto larger = [&](const char* option, std::vector<unsigned char> data, const ScreenSettings& first = {}, const ScreenSettings& firstLarger = {}) {
            ScreenSettings screen;
            if (!screen.read(data.data(), data.size()) || !screen.enlarge(parseSupersampling(option), first, firstLarger))
                return std::vector<unsigned char>();
            screen.write(data.data());
            return data;
        };
        CHECK(larger("2", settings(0, 0, 1920, 1080)) == settings(0, 0, 3840, 2160));
        CHECK(larger("1.25", settings(0, 0, 1366, 768)) == settings(0, 0, 1708, 960));
        CHECK(larger("2", settings(0, 0, 1080, 1920)) == settings(0, 0, 2160, 3840));
        CHECK(larger("off", settings(0, 0, 1920, 1080)).empty());
        CHECK(larger("1280x720", settings(0, 0, 1920, 1080)).empty());
        // more screens: beside the first, below it, on its left and above it, without gaps
        ScreenSettings first, firstLarger;
        first.width = 1920, first.height = 1080, firstLarger.width = 3840, firstLarger.height = 2160;
        CHECK(larger("2", settings(1920, 0, 1280, 720), first, firstLarger) == settings(3840, 0, 2560, 1440));
        CHECK(larger("2", settings(0, 1080, 1280, 720), first, firstLarger) == settings(0, 2160, 2560, 1440));
        CHECK(larger("2", settings(-1280, 360, 1280, 720), first, firstLarger) == settings(-2560, 720, 2560, 1440));
        CHECK(larger("3840x2160", settings(1920, 0, 2560, 1440), first, firstLarger) == settings(3840, 0, 3840, 2160));
        CHECK(larger("3840x2160", settings(-2560, 0, 2560, 1440), first, firstLarger) == settings(-3840, 0, 3840, 2160));
        CHECK(larger("2", settings(1920, 0, 1280, 720)) == settings(3840, 0, 2560, 1440)); // before the first one is known
        ScreenSettings nothing;
        CHECK(!nothing.read(settings(0, 0, 1920, 1080).data(), 147) && !nothing.read(settings(0, 0, 0, 1080).data(), 148) && !nothing.read(nullptr, 148));

        // whether Proton scales the picture into a swapchain itself, on a screen of 1920x1080
        const auto byProton = [](VkImageUsageFlags usage, uint32_t width, uint32_t height, const char* disabled, VkFormat format = VK_FORMAT_B8G8R8A8_UNORM,
                                 VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, VkExtent2D screen = {1920, 1080}) {
            VkSwapchainCreateInfoKHR info = {};
            info.imageUsage               = usage;
            info.imageExtent              = {width, height};
            info.imageFormat              = format;
            info.imageColorSpace          = colorSpace;
            return scaledByProton(info, disabled, screen);
        };
        constexpr VkImageUsageFlags write = VK_IMAGE_USAGE_STORAGE_BIT, draw = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, copyTo = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                    copyFrom = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        // alone, and with what MangoHud, OBS and frame generation add, with GE-Proton's variable and without one
        for (const VkImageUsageFlags added : {VkImageUsageFlags(0), VkImageUsageFlags(draw), VkImageUsageFlags(copyFrom), VkImageUsageFlags(draw | copyFrom | copyTo)})
            for (const char* disabled : {static_cast<const char*>(nullptr), "0", ""})
                CHECK(byProton(write | added, 1920, 1080, disabled) && byProton(write | added, 1280, 720, disabled));
        CHECK(byProton(write | draw, 1920, 1080, "0", VK_FORMAT_B8G8R8A8_SRGB)); // (with its FSR)
        CHECK(byProton(write | draw, 5760, 1080, "0"));                          // a window on three screens
        CHECK(byProton(write, 1920, 1080, nullptr, VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, {0, 0}));
        // not what DXVK and VKD3D-Proton ask for, a game that writes into its pictures itself, or HDR, which Proton leaves alone
        CHECK(!byProton(draw | copyTo, 3840, 2160, "0") && !byProton(draw | copyTo, 1920, 1080, nullptr) && !byProton(draw | copyTo | copyFrom, 1920, 1080, "1"));
        CHECK(!byProton(write | draw | copyTo, 3840, 2160, nullptr) && !byProton(write | draw, 1920, 2160, nullptr));
        CHECK(!byProton(write | draw, 1920, 1080, "1") && !byProton(write, 1920, 1080, "1"));
        CHECK(!byProton(write | draw, 1920, 1080, "0", VK_FORMAT_R8G8B8A8_UNORM) && !byProton(write | draw, 1920, 1080, nullptr, VK_FORMAT_R16G16B16A16_SFLOAT));
        CHECK(!byProton(write | draw, 1920, 1080, "0", VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_HDR10_ST2084_EXT));
        CHECK(!byProton(write | draw, 1920, 1080, nullptr, VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, {0, 0}));

        // and what its monitor says about itself: 1920x1080 at 144 Hz, as GE-Proton makes it up (with a second block for HDR)
        std::vector<unsigned char> edid = {
            0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x1f, 0x01, 0x04, 0xf5, 0x00,
            0x00, 0x78, 0x06, 0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
            0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x93, 0x7f, 0x80, 0x50, 0x70, 0x38, 0x36, 0x40, 0x08, 0x20, 0x68, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x1e, 0x00, 0x00, 0x00, 0xfc, 0x00};
        edid.resize(256);
        auto monitor = [](const std::vector<unsigned char>& e) {
            uint8_t sum = 0;
            for (size_t i = 0; i < 128; i++)
                sum = uint8_t(sum + e[i]);
            const uint32_t w = e[56] | (e[58] & 0xF0) << 4, h = e[59] | (e[61] & 0xF0) << 4, blankW = e[57] | (e[58] & 15) << 8, blankH = e[60] | (e[61] & 15) << 8;
            const long     rate = std::lround((e[54] | e[55] << 8) * 1e4 / (double(w + blankW) * (h + blankH)));
            return std::to_string(w) + "x" + std::to_string(h) + "@" + std::to_string(rate) + (sum ? " wrong sum" : "");
        };
        auto       biggerMonitor = [&](const char* option, std::vector<unsigned char> e) {
            const auto before = e;
            if (!enlargeMonitor(parseSupersampling(option), e.data(), e.size()))
                return std::string(e == before ? "no" : "changed");
            // the rest is as it was
            for (size_t i = 0; i < e.size(); i++)
                if (e[i] != before[i] && (i < 54 || i > 61) && i != 127)
                    return std::string("other bytes changed");
            return monitor(e);
        };
        CHECK(monitor(edid).substr(0, 13) == "1920x1080@144");
        CHECK(biggerMonitor("1.25", edid) == "2400x1350@144");
        CHECK(biggerMonitor("2", edid).substr(0, 10) == "3840x2160@"); // (144 Hz don't fit into its 16 bits)
        CHECK(biggerMonitor("3840x2160", edid).substr(0, 10) == "3840x2160@" && biggerMonitor("2", edid).find("wrong") == std::string::npos);
        CHECK(biggerMonitor("4", edid) == "no" && biggerMonitor("off", edid) == "no" && biggerMonitor("1280x720", edid) == "no");
        CHECK(!enlargeMonitor(parseSupersampling("2"), edid.data(), 127) && !enlargeMonitor(parseSupersampling("2"), nullptr, 128));
        edid[1] = 0;
        CHECK(biggerMonitor("2", edid) == "no");
        edid[1] = 0xFF, edid[54] = edid[55] = 0; // no timing there
        CHECK(biggerMonitor("2", edid) == "no");
    }

    void testHdrCalibration()
    {
        auto pq = [](float nits) {
            const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
            const float y  = std::pow(nits / 10000.0f, m1);
            return std::pow((c1 + c2 * y) / (1.0f + c3 * y), m2) * 1023.0f;
        };
        // the peak pattern: the square at the nits, the grid of smaller ones at the brightest signal
        const uint32_t size  = 21; // cells of 3 pixels
        auto           at    = [&](const std::vector<uint8_t>& p, uint32_t x, uint32_t y) {
            uint32_t v;
            std::memcpy(&v, &p[(size_t(y) * size + x) * 4], 4);
            return int(v & 1023); // red, PQ
        };
        const auto peak = calibrationPattern(1, 600.0f, size, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT);
        CHECK(peak.size() == size_t(size) * size * 4);
        if (peak.size() == size_t(size) * size * 4)
        {
            CHECK(std::abs(at(peak, 0, 0) - int(std::lround(pq(600.0f)))) <= 1);
            CHECK(at(peak, 3, 3) == 1023 && at(peak, 9, 15) == 1023 && at(peak, 6, 6) != 1023);
        }
        // paper white: the page and the gray bars
        const auto paper = calibrationPattern(2, 200.0f, size, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT);
        CHECK(paper.size() == size_t(size) * size * 4 && std::abs(at(paper, 0, 0) - int(std::lround(pq(200.0f)))) <= 1 && at(paper, 10, 3) < at(paper, 0, 0));
        // scRGB: nits / 80; SDR: nothing to show
        const auto scrgb = calibrationPattern(1, 400.0f, 7, VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
        CHECK(scrgb.size() == 7 * 7 * 8);
        CHECK(calibrationPattern(1, 400.0f, 7, VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR).empty());

        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = hdrtonemap:autohdr\nhdrScreenPeak = 600\nhdrScreenPaperWhite = 150\nhdrCalibration = peak\n");
        Config config;
        // the screen's brightness is what the HDR effects use, unless they have their own
        CHECK(screenPeakBrightness(&config) == 600.0f && autoHdrPeak(&config) == 600.0f && autoHdrPaperWhite(&config) == 150.0f);
        Setting tonemapPeak;
        CHECK(findBuiltinSetting(&config, "hdrPeakBrightness", tonemapPeak) && tonemapPeak.defaults[0] == 600.0 && tonemapPeak.values[0] == 600.0);
        config.setOverride("autoHdrPeakBrightness", "800");
        CHECK(autoHdrPeak(&config) == 800.0f);
        config.removeOverride("autoHdrPeakBrightness");
        RuntimeControl control;
        control.remoteEnabled = false;
        control.start(&config, {});
        control.applyGeneralOptions(&config);
        CHECK(control.hdrCalibration == 0); // the config file can't start a game on the pattern
        bool reload = false, preset = false;
        control.runCommand("set hdrCalibration=paperwhite hdrScreenPaperWhite=180", reload, preset, &config);
        CHECK(control.hdrCalibration == 2 && control.hdrScreenPaperWhite == 180.0f);
        control.runCommand("menu on", reload, preset, &config);
        control.update(&config);
        CHECK(plainText(control.menuDisplay).find("HDR calibration: set hdrScreenPaperWhite") != std::string::npos);
        // saving keeps the brightness, not the pattern
        control.saveSettings(&config);
        const std::string written = readFile(sandbox.dir / "vkPost.conf");
        CHECK(written.find("hdrScreenPaperWhite = 180") != std::string::npos && written.find("hdrCalibration = paperwhite") == std::string::npos);
        CHECK(config.findOverride("hdrCalibration") != nullptr);
        // closing the menu ends it
        control.runCommand("menu off", reload, preset, &config);
        control.menuKey.binding = parseKeyBinding("");
        control.menuOpen = true;
        control.update(&config);
        control.menuOpen = false;
        config.removeOverride("hdrCalibration");
        control.applyGeneralOptions(&config);
        CHECK(control.hdrCalibration == 0);
    }

    // the mouse on the settings menu: a click selects, a click on the selected row changes it, a right click back, the
    // wheel moves, a click on the save line saves
    void testMenuMouse()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\n");
        Config         config;
        RuntimeControl control;
        control.remoteEnabled = false;
        control.start(&config, {});
        control.setSettings(builtinSettings(&config, "cas", "cas"));
        bool reload = false, preset = false;
        control.runCommand("menu on", reload, preset, &config);
        control.setWindow(0, 1280, 720);
        control.update(&config);
        // where a line of the menu is on screen: the box at the margin (12 pixels at scale 1), its line tops
        auto lineOf = [&](int row) {
            for (size_t l = 0; l < control.menuLineRows.size(); l++)
                if (control.menuLineRows[l] == row)
                    return int(l);
            return -1;
        };
        auto click = [&](int line, int left, int right, int wheel) {
            const TextBox box = layoutText(control.visibleMessage(), 1, 96, true);
            CHECK(line >= 0 && size_t(line) < box.lineTops.size());
            if (line < 0 || size_t(line) >= box.lineTops.size())
                return;
            control.pointer.inside      = true;
            control.pointer.x           = 12 + int(box.textLeft) + 8 * 4;
            control.pointer.y           = 12 + int(box.lineTops[size_t(line)]) + 3;
            control.pointer.leftClicks  = left;
            control.pointer.rightClicks = right;
            control.pointer.wheel       = wheel;
            control.pointerInjected     = true;
            control.update(&config);
        };
        // casDenoise is the second setting
        click(lineOf(1), 1, 0, 0);
        CHECK(control.menuSelection == 1 && !config.findOverride("casDenoise"));
        click(lineOf(1), 1, 0, 0);
        CHECK(config.findOverride("casDenoise") && *config.findOverride("casDenoise") == "0.05");
        click(lineOf(1), 0, 1, 0);
        CHECK(!config.findOverride("casDenoise")); // back to the value it had
        click(lineOf(1), 0, 0, -1);
        CHECK(control.menuSelection == 2);
        click(lineOf(2), 1, 0, 0);
        CHECK(config.findOverride("casAntiHalo") != nullptr);
        // the line with the save key
        click(lineOf(menuSaveLine), 1, 0, 0);
        CHECK(readFile(sandbox.dir / "vkPost.conf").find("casAntiHalo = 0.05") != std::string::npos);
        // outside of the box nothing happens
        control.pointer.inside     = true;
        control.pointer.x          = 1200;
        control.pointer.y          = 700;
        control.pointer.leftClicks = 1;
        control.pointerInjected    = true;
        const size_t before        = control.menuSelection;
        control.update(&config);
        CHECK(control.menuSelection == before);
        MessageHit hit;
        CHECK(!hitMessage(control.visibleMessage(), 1280, 720, 0, "top-left", 1200, 700, hit));
        CHECK(hitMessage(control.visibleMessage(), 1280, 720, 0, "top-left", 30, 20, hit) && hit.line == 0);
    }

    // the commands add and remove: effects of the running game, new ones before hud
    void testAddRemove()
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "casSharpness = 0.5\nmine = /shaders/Mine.fx\nMyLook = /presets/look.ini\n");
        Config         config;
        RuntimeControl control;
        control.remoteEnabled = false;
        control.start(&config, {});
        bool       reload = false, preset = false;
        const auto after  = [&](const std::string& command) {
            control.runCommand(command, reload, preset, &config);
            const std::string* effects = config.findOverride("effects");
            return effects ? *effects : std::string();
        };
        CHECK(control.stateText(&config).find("\nlisted=cas\n") != std::string::npos); // without a config's effects it is cas
        CHECK(after("add hud") == "cas:hud");
        CHECK(after("add GRAIN") == "cas:grain:hud");
        CHECK(after("add colorblind") == "cas:grain:hud:colorblind");
        CHECK(after("add mine") == "cas:grain:mine:hud:colorblind");
        CHECK(after("add cas nothing /etc/passwd ../a.fx") == "cas:grain:mine:hud:colorblind");
        CHECK(after("add Vibrance.fx") == "cas:grain:mine:vibrance:hud:colorblind" && *config.findOverride("vibrance") == "Vibrance.fx");
        CHECK(after("remove hud Cas") == "grain:mine:vibrance:colorblind");
        CHECK(after("add hud") == "grain:mine:vibrance:hud:colorblind");
        CHECK(after("remove nothing") == "grain:mine:vibrance:hud:colorblind");
        CHECK(after("remove grain mine vibrance hud colorblind") == "none");
        CHECK(control.stateText(&config).find("\nlisted=\n") != std::string::npos);
        CHECK(after("add MyLook") == "MyLook");
    }

    // the hud effect's areas: from the config, and marked with the mouse next to the menu
    void testHudAreas()
    {
        std::string errors;
        auto        areas = parsePictureAreas(" 0, 90, 25.5, 10 : 50,0,80,5 ", &errors);
        CHECK(errors.empty() && areas.size() == 2);
        CHECK(areas[0].left == 0.0f && areas[0].top == 0.9f && std::fabs(areas[0].right - 0.255f) < 1e-6f && areas[0].bottom == 1.0f);
        CHECK(areas[1].right == 1.0f); // not beyond the picture
        CHECK(parsePictureAreas("", &errors).empty() && errors.empty());
        CHECK(parsePictureAreas("1,2,3:10,10,10,10:a,b,c,d:1,1,0,5:1,1,5%,5:nan,1,1,1", &errors).size() == 1);
        CHECK(errors == "1,2,3, a,b,c,d, 1,1,0,5, 1,1,5%,5, nan,1,1,1");
        std::string many;
        for (int i = 0; i < 20; i++)
            many += "1,1,1,1:";
        CHECK(parsePictureAreas(many).size() == 16);

        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas:hud\n");
        Config         config;
        RuntimeControl control;
        control.remoteEnabled = false;
        control.start(&config, {});
        control.setSettings(builtinSettings(&config, "hud", "hud"));
        bool reload = false, preset = false;
        control.runCommand("menu on", reload, preset, &config);
        control.setWindow(0, 1000, 500);
        control.update(&config);
        auto click = [&](int x, int y, bool left) {
            control.pointer.inside      = true;
            control.pointer.x           = x;
            control.pointer.y           = y;
            control.pointer.leftClicks  = left ? 1 : 0;
            control.pointer.rightClicks = left ? 0 : 1;
            control.pointer.wheel       = 0;
            control.pointerInjected     = true;
            control.update(&config);
        };
        // nothing without hudShow: the areas aren't seen
        click(900, 450, true);
        click(800, 400, true);
        CHECK(!config.findOverride("hudAreas"));
        config.setOverride("hudShow", "on");
        click(900, 450, true);
        CHECK(!config.findOverride("hudAreas"));
        click(800, 400, true);
        CHECK(config.findOverride("hudAreas") && *config.findOverride("hudAreas") == "80,80,10,10");
        click(990, 10, true);
        click(950, 20, true);
        CHECK(*config.findOverride("hudAreas") == "80,80,10,10:95,2,4,2");
        // a click with the other button takes an area away, two of them outside of one mark what isn't HUD
        click(850, 420, false);
        CHECK(*config.findOverride("hudAreas") == "95,2,4,2" && !config.findOverride("hudExceptAreas"));
        click(500, 400, false);
        click(600, 500, false);
        CHECK(config.findOverride("hudExceptAreas") && *config.findOverride("hudExceptAreas") == "50,80,10,20");
        click(550, 450, true);
        CHECK(config.findOverride("hudExceptAreas")->empty());
        // the same corner twice is no area
        click(700, 300, true);
        click(700, 300, true);
        CHECK(*config.findOverride("hudAreas") == "95,2,4,2");
    }

    // the menu and messages in other languages, with Latin-1's letters
    void testTranslations()
    {
        setLanguage("de");
        CHECK(language() == "de" && tr("effects on") == "Effekte an");
        CHECK(tr("saved %1 settings to %2", {"3", "/x.conf"}) == "3 Einstellungen in /x.conf gespeichert");
        CHECK(tr("not a known text %1", {"x"}) == "not a known text x");
        // an argument with %1 or %2 in its own text (a folder's name) stays as it is; a placeholder without an argument too
        CHECK(tr("saved %1 settings to %2", {"%2", "/100%1/x.conf"}) == "%2 Einstellungen in /100%1/x.conf gespeichert");
        CHECK(tr("not a known text %1 %2", {"a"}) == "not a known text a %2");
        // Latin-1 bytes (a shader's labels saved on Windows) count as the overlay draws them, one ? each: the menu's
        // columns stay in line (found by fuzzing)
        CHECK(textLength("\xB0" "C") == 2 && textLength("caf\xE9") == 4 && textLength("caf\xC3\xA9") == 4);
        CHECK(textLength(fitText("\xB0\xB0" "abcdefgh", 6)) == 6 && textLength(fitText("\xB0x", 5)) == 5);
        CHECK(layoutText("\xB0" "C caf\xE9", 1, 0, false).width == layoutText("?C cafe", 1, 0, false).width);
        const std::string menu = settingsMenuText({}, 0, tr("vkPost settings"), {}, "");
        CHECK(menu.find("vkPost-Einstellungen") != std::string::npos && menu.find("Hoch/Runter") != std::string::npos);
        setLanguage("xx");
        CHECK(language() == "en" && tr("effects on") == "effects on");
        const char* lcAll = std::getenv("LC_ALL");
        const std::string savedLcAll = lcAll ? lcAll : "";
        unsetenv("LC_ALL");
        unsetenv("LC_MESSAGES");
        setenv("LANG", "fr_FR.UTF-8", 1);
        setLanguage("auto");
        CHECK(language() == "fr" && tr("+ add") == "+ ajouter");
        setenv("LANG", "C.UTF-8", 1);
        setLanguage("auto");
        CHECK(language() == "en");
        if (lcAll)
            setenv("LC_ALL", savedLcAll.c_str(), 1);
        // every translation has the English text's placeholders, and only letters the font has
        for (const auto& [english, translated] : allTranslations())
        {
            CHECK(translated.size() == languages().size() - 1);
            for (const auto& text : translated)
            {
                for (int n = 1; n <= 9; n++)
                {
                    const std::string p = "%" + std::to_string(n);
                    if ((english.find(p) != std::string::npos) != (text.find(p) != std::string::npos))
                    {
                        std::cerr << "placeholder " << p << " in \"" << text << "\" for \"" << english << "\"\n";
                        CHECK(false);
                    }
                }
                for (size_t i = 0; i < text.size(); i++)
                {
                    const unsigned char c = static_cast<unsigned char>(text[i]);
                    if (c >= 0x80 && (c < 0xC2 || c > 0xC3)) // U+0080 to U+00FF are C2 xx and C3 xx
                    {
                        std::cerr << "not Latin-1: \"" << text << "\"\n";
                        CHECK(false);
                        break;
                    }
                    if (c >= 0xC2)
                        i++;
                }
            }
        }
        // UTF-8 text: counted, cut and wrapped by characters, drawn with the Latin-1 glyphs
        CHECK(textLength("Größe") == 5 && fitText("Größe", 7) == "Größe  " && fitText("Größenänderung", 6) == "Grö...");
        const auto lines = wrapText("eins zwei drei vier", 9);
        CHECK(lines.size() == 2 && lines[0] == "eins zwei" && lines[1] == "drei vier");
        const TextBox accented = layoutText("é", 1), question = layoutText("?", 1);
        CHECK(accented.width == question.width && accented.roles != question.roles);
        setLanguage("en");
    }

    // ICC profiles: a matrix/shaper profile made here, its LUT, the calibration curves, the profile of a monitor
    std::vector<uint8_t> makeIccProfile(const double columns[3][3], bool srgbCurve, double gamma, bool vcgtHalf, bool withMatrix = true)
    {
        auto be32 = [](std::vector<uint8_t>& out, uint32_t v) {
            for (int s = 24; s >= 0; s -= 8)
                out.push_back(uint8_t(v >> s));
        };
        auto fixed = [&](std::vector<uint8_t>& out, double v) { be32(out, uint32_t(int32_t(std::lround(v * 65536.0)))); };
        std::vector<std::pair<std::string, std::vector<uint8_t>>> tags;
        auto add = [&](const std::string& name, const std::string& type, std::vector<uint8_t> body) {
            std::vector<uint8_t> tag(type.begin(), type.end());
            tag.insert(tag.end(), 4, 0);
            tag.insert(tag.end(), body.begin(), body.end());
            while (tag.size() % 4)
                tag.push_back(0);
            tags.push_back({name, tag});
        };
        const char* names[3] = {"rXYZ", "gXYZ", "bXYZ"};
        const char* trcs[3]  = {"rTRC", "gTRC", "bTRC"};
        for (int c = 0; c < 3; c++)
        {
            if (withMatrix)
            {
                std::vector<uint8_t> xyz;
                for (int r = 0; r < 3; r++)
                    fixed(xyz, columns[r][c]);
                add(names[c], "XYZ ", xyz);
            }
            std::vector<uint8_t> curve;
            if (srgbCurve)
            {
                // parametric type 3, the sRGB curve
                curve = {0, 3, 0, 0};
                for (double p : {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045})
                    fixed(curve, p);
                add(trcs[c], "para", curve);
            }
            else
            {
                be32(curve, 1);
                curve.push_back(uint8_t(int(gamma * 256) >> 8));
                curve.push_back(uint8_t(int(gamma * 256)));
                add(trcs[c], "curv", curve);
            }
        }
        if (vcgtHalf)
        {
            std::vector<uint8_t> vcgt;
            be32(vcgt, 1); // formula: gamma, minimum, maximum
            for (int c = 0; c < 3; c++)
            {
                fixed(vcgt, 1.0);
                fixed(vcgt, 0.0);
                fixed(vcgt, 0.5);
            }
            add("vcgt", "vcgt", vcgt);
        }
        std::vector<uint8_t> header(128, 0);
        std::memcpy(&header[12], "mntr", 4);
        std::memcpy(&header[16], "RGB ", 4);
        std::memcpy(&header[20], "XYZ ", 4);
        std::memcpy(&header[36], "acsp", 4);
        header[8] = 2;
        std::vector<uint8_t> table;
        be32(table, uint32_t(tags.size()));
        size_t offset = 128 + 4 + 12 * tags.size();
        std::vector<uint8_t> data;
        for (const auto& [name, tag] : tags)
        {
            table.insert(table.end(), name.begin(), name.end());
            be32(table, uint32_t(offset));
            be32(table, uint32_t(tag.size()));
            offset += tag.size();
            data.insert(data.end(), tag.begin(), tag.end());
        }
        std::vector<uint8_t> profile = header;
        profile.insert(profile.end(), table.begin(), table.end());
        profile.insert(profile.end(), data.begin(), data.end());
        const uint32_t size = uint32_t(profile.size());
        for (int i = 0; i < 4; i++)
            profile[i] = uint8_t(size >> (24 - 8 * i));
        return profile;
    }

    float fromHalf(uint16_t h)
    {
        const uint32_t e = (h >> 10) & 31, m = h & 1023;
        const float    v = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m | 1024), int(e) - 25);
        return (h >> 15) ? -v : v;
    }

    void testScreenProfiles()
    {
        // sRGB's primaries in D50 and its curve: the LUT changes nothing
        const double srgb[3][3] = {{0.4360747, 0.3850649, 0.1430804}, {0.2225045, 0.7168786, 0.0606169}, {0.0139322, 0.0971045, 0.7141733}};
        const IccProfile identity = parseIccProfile(makeIccProfile(srgb, true, 0, false));
        const LutData    lut      = screenProfileLut(identity, true, 9);
        CHECK(lut.size == 9 && lut.rgba.size() == 9 * 9 * 9 * 4 && !lut.png);
        float worst = 0.0f;
        for (int b = 0; b < 9; b++)
            for (int g = 0; g < 9; g++)
                for (int r = 0; r < 9; r++)
                {
                    const size_t i     = (size_t(b) * 81 + size_t(g) * 9 + size_t(r)) * 4;
                    const float  in[3] = {r / 8.0f, g / 8.0f, b / 8.0f};
                    for (int c = 0; c < 3; c++)
                        worst = std::max(worst, std::fabs(fromHalf(lut.rgba[i + size_t(c)]) - in[c]));
                }
        CHECK(worst < 0.004f);
        // the calibration curves (vcgt): half of everything, or left out with screenProfileCurves = off
        const IccProfile halved = parseIccProfile(makeIccProfile(srgb, true, 0, true));
        CHECK(!halved.calibration[0].empty());
        const LutData dim = screenProfileLut(halved, true, 3);
        CHECK(std::fabs(fromHalf(dim.rgba[(26) * 4]) - 0.5f) < 0.01f); // white
        const LutData without = screenProfileLut(halved, false, 3);
        CHECK(std::fabs(fromHalf(without.rgba[(26) * 4]) - 1.0f) < 0.01f);
        // a gamma 2.2 screen: sRGB's middle gray needs a little less than 0.5... and a wider gamut makes red less red
        const double wide[3][3] = {{0.6097559, 0.2052401, 0.1492240}, {0.3111242, 0.6256560, 0.0632197}, {0.0194811, 0.0608902, 0.7448387}};
        const LutData wideLut = screenProfileLut(parseIccProfile(makeIccProfile(wide, false, 2.2, false)), false, 3);
        const float   red[3]  = {fromHalf(wideLut.rgba[2 * 4]), fromHalf(wideLut.rgba[2 * 4 + 1]), fromHalf(wideLut.rgba[2 * 4 + 2])};
        CHECK(red[0] < 0.95f && red[0] > 0.6f && red[1] < 0.3f);
        // what can't be read says why
        auto throwsWith = [](const std::vector<uint8_t>& data, const std::string& text) {
            try
            {
                parseIccProfile(data);
            }
            catch (const std::exception& e)
            {
                return std::string(e.what()).find(text) != std::string::npos;
            }
            return false;
        };
        CHECK(throwsWith(makeIccProfile(srgb, true, 0, false, false), "LUT-based"));
        CHECK(throwsWith(std::vector<uint8_t>(200, 0), "not an ICC profile"));
        // broken profiles (found by fuzzing): a curve table of 4 billion entries in a tag of a few bytes is an error,
        // not gigabytes of memory; a parametric curve that is no number (a negative base to a fractional power) and a
        // calibration formula far outside 0..1 still give a LUT of 0..1
        {
            std::vector<uint8_t> huge = makeIccProfile(srgb, false, 2.2, false);
            // rTRC: the curv's count (after "curv" and 4 reserved bytes) set to 0xFFFFFFFF
            for (size_t i = 0; i + 12 < huge.size(); i++)
                if (std::memcmp(&huge[i], "curv", 4) == 0)
                {
                    huge[i + 8] = huge[i + 9] = huge[i + 10] = huge[i + 11] = 0xFF;
                    break;
                }
            CHECK(throwsWith(huge, "more entries than fit"));
            std::vector<uint8_t> odd = makeIccProfile(srgb, true, 0, true);
            for (size_t i = 0; i + 16 < odd.size(); i++)
                if (std::memcmp(&odd[i], "para", 4) == 0)
                {
                    // b = -2: a x + b is negative for every input, to the power 2.4
                    odd[i + 20] = 0xFF, odd[i + 21] = 0xFE, odd[i + 22] = 0, odd[i + 23] = 0;
                }
            for (size_t i = 0; i + 12 < odd.size(); i++)
                if (std::memcmp(&odd[i], "vcgt", 4) == 0 && i + 24 < odd.size() && odd[i + 11] == 1)
                {
                    // red's maximum: 100
                    odd[i + 20] = 0, odd[i + 21] = 100, odd[i + 22] = 0, odd[i + 23] = 0;
                    break;
                }
            const LutData oddLut = screenProfileLut(parseIccProfile(odd), true, 5);
            bool          inRange = oddLut.rgba.size() == 5 * 5 * 5 * 4;
            for (uint16_t half : oddLut.rgba)
                inRange = inRange && half <= 0x3C00; // no sign, no NaN, not above 1.0
            CHECK(inRange);
        }

        // which file: the monitor's own, else screenProfile; added at the end of the effects
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = cas\nscreenProfile = /profiles/all.icc\nscreenProfile.DP-1 = /profiles/dp1.cube\n");
        Config config;
        CHECK(screenProfileFile(&config, "DP-1") == "/profiles/dp1.cube" && screenProfileFile(&config, "HDMI-A-1") == "/profiles/all.icc"
              && screenProfileFile(&config, "") == "/profiles/all.icc");
        CHECK(withScreenProfile(&config, {"cas"}, "") == std::vector<std::string>({"cas", "screenprofile"}));
        CHECK(withScreenProfile(&config, {"screenprofile", "cas"}, "") == std::vector<std::string>({"screenprofile", "cas"}));
        config.setOverride("screenProfile", "off");
        CHECK(withScreenProfile(&config, {"cas"}, "") == std::vector<std::string>({"cas"}) && screenProfileFile(&config, "DP-1") == "/profiles/dp1.cube");
        // a .cube is read like the lut effect's, an ICC profile from its file
        sandbox.write("p.cube", "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n");
        const LutData cube = loadScreenProfile(&config, (sandbox.dir / "p.cube").string());
        CHECK(cube.size == 2 && cube.dither && cube.tetrahedral);
        const auto bytes = makeIccProfile(srgb, true, 0, false);
        sandbox.write("p.icc", std::string(bytes.begin(), bytes.end()));
        CHECK(loadScreenProfile(&config, (sandbox.dir / "p.icc").string()).size == 33);
        CHECK(builtinEffectName(&config, "screenprofile") == "screenprofile");
    }

} // namespace

// uses up the stack
__attribute__((noinline)) int useUpStack(int n)
{
    volatile char some[2000];
    some[n % 2000] = char(n);
    return n < 0 ? 0 : useUpStack(n + 1) + some[(n + 1) % 2000];
}

// what the compiler can't see through: it would leave out a write to nowhere
int* volatile nowhere = reinterpret_cast<int*>(uintptr_t(8));

int outerSignals = 0;
sigjmp_buf outerPlace;
void outerHandler(int, siginfo_t*, void*)
{
    outerSignals++;
    siglongjmp(outerPlace, 1);
}

void testCrashGuard()
{
    Sandbox sandbox;
    auto    failed = [](const std::string& what) { return what; };

    // errors
    CHECK(contained([]() -> std::string { return "fine"; }, failed) == "fine");
    CHECK(contained([]() -> std::string { throw std::runtime_error("an error"); }, failed) == "an error");
    CHECK(contained([]() -> std::string { throw 1; }, failed) == "an unknown error");
    CHECK(!crashHappened());

    // the crash log
    Logger::remember("GPU: a test");
    crashStep("setting up the effect smaa");
    const std::string path = writeCrashLog("setting up the effects", "an error");
    crashStep("");
    std::ifstream     file(path);
    const std::string log((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(path.find((sandbox.dir / "cache/vkPost/crash/").string()) == 0);
    CHECK(log.find("failed in setting up the effects:\nan error\nIt was setting up the effect smaa.\n") != std::string::npos);
    CHECK(log.find("GPU: a test") != std::string::npos);

    {
        CrashSection section;
        if (!section.armed())
            return; // a build with the sanitizers, which have their own handlers
    }

    // crashes: one after the other, and in a section in a section
    auto crash = []() -> std::string {
        *nowhere = 1;
        return "went on";
    };
    for (int i = 0; i < 3; i++)
    {
        const std::string what = contained(crash, failed);
        CHECK(what.find("it crashed: SIGSEGV (memory at 0x8) in ") == 0);
    }
    CHECK(crashHappened());
    CHECK(contained([]() -> std::string { std::abort(); }, failed).find("it crashed: SIGABRT") == 0);
    CHECK(contained([&]() { return "inside: " + contained(crash, failed); }, failed).find("inside: it crashed: SIGSEGV") == 0);
    CHECK(contained(
              [&]() {
                  contained(crash, failed);
                  return crash();
              },
              failed)
              .find("it crashed: SIGSEGV")
          == 0);
    // a crash while an error is handled doesn't come back to the same place
    CHECK(contained([&]() { return contained(crash, [&](const std::string&) { return crash(); }); }, failed).find("it crashed") == 0);
    CHECK(writeCrashLog("a test", "it crashed").find("/vkPost/crash/") != std::string::npos);

    // a stack that is used up: the program's own, and a thread's, which has a protected page behind it
    auto overflow = []() -> std::string { return std::to_string(useUpStack(1)); };
    auto usedUp   = [&](const std::string& what) { return what.find("it crashed: SIG") == 0 && what.find("the thread's stack is used up") != std::string::npos; };
    auto inThread = [&](size_t size, bool ownSignalStack) {
        struct Data
        {
            std::function<void()> run;
        } data;
        bool good = true;
        data.run  = [&]() {
            std::vector<char> own(64 * 1024);
            stack_t           theirs = {}, now = {};
            theirs.ss_sp             = own.data();
            theirs.ss_size           = own.size();
            if (ownSignalStack)
                sigaltstack(&theirs, nullptr);
            for (int i = 0; i < 3; i++)
                good = good && usedUp(contained(overflow, failed));
            // it's the thread's own again, or none
            sigaltstack(nullptr, &now);
            good              = good && (ownSignalStack ? now.ss_sp == own.data() && !(now.ss_flags & SS_DISABLE) : (now.ss_flags & SS_DISABLE) != 0);
            theirs.ss_flags   = SS_DISABLE;
            sigaltstack(&theirs, nullptr);
        };
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setstacksize(&attributes, size);
        pthread_t thread;
        if (pthread_create(&thread, &attributes, [](void* p) -> void* { static_cast<Data*>(p)->run(); return nullptr; }, &data) != 0)
            return false;
        pthread_join(thread, nullptr);
        return good;
    };
    for (int i = 0; i < 2; i++)
        CHECK(usedUp(contained(overflow, failed)));
    CHECK(inThread(256 * 1024, false));
    CHECK(inThread(2048 * 1024, true));

    // the handler that was there before gets the crashes of other threads, and is back afterwards
    struct sigaction outer = {}, now, original;
    outer.sa_sigaction     = outerHandler;
    outer.sa_flags         = SA_SIGINFO | SA_NODEFER;
    sigaction(SIGSEGV, &outer, &original);
    CHECK(contained(crash, failed).find("it crashed") == 0);
    CHECK(outerSignals == 0);
    contained(
        [&]() {
            std::thread([&]() {
                if (!sigsetjmp(outerPlace, 1))
                    *nowhere = 1;
            }).join();
            return std::string();
        },
        failed);
    CHECK(outerSignals == 1);
    sigaction(SIGSEGV, nullptr, &now);
    CHECK(now.sa_sigaction == outerHandler);
    if (!sigsetjmp(outerPlace, 1))
        *nowhere = 1;
    CHECK(outerSignals == 2);
    // a page that is there but protected is that handler's to fix (Wine, garbage collectors), also in vkPost's section
    static char* page = static_cast<char*>(mmap(nullptr, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    struct sigaction fixing = {};
    fixing.sa_flags         = SA_SIGINFO;
    fixing.sa_sigaction     = [](int, siginfo_t*, void*) { mprotect(page, 4096, PROT_READ | PROT_WRITE); };
    sigaction(SIGSEGV, &fixing, nullptr);
    CHECK(contained(
              [&]() -> std::string {
                  *static_cast<char* volatile>(page) = 1;
                  return "went on";
              },
              failed)
          == "went on");
    munmap(page, 4096);
    // but the page behind a stack isn't one of those
    CHECK(inThread(256 * 1024, false));
    CHECK(inThread(512 * 1024, true));
    CHECK(usedUp(contained(overflow, failed)));
    sigaction(SIGSEGV, &original, nullptr);

    // without a handler a crash outside of a section ends the program as always
    const pid_t child = fork();
    if (child == 0)
    {
        for (int number : {SIGSEGV, SIGABRT})
            signal(number, SIG_DFL);
        contained(
            [&]() {
                std::thread([&]() { *nowhere = 1; }).join();
                return std::string();
            },
            failed);
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);

    // many threads at once
    std::atomic<int>         caughtCrashes{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 16; i++)
        threads.emplace_back([&]() {
            for (int k = 0; k < 200; k++)
                caughtCrashes += contained(crash, failed).find("it crashed") == 0;
        });
    for (auto& thread : threads)
        thread.join();
    CHECK(caughtCrashes == 16 * 200);
}

int main(int argc, char** argv)
{
    // --options: the built-in effects and their options with defaults and ranges, a line each (tests/settings_app_test.py
    // compares the settings app's list with them)
    // --set-options SECTION KEY=VALUE...: a config from the standard input with options set, as the settings menu saves them
    // (the same test compares what the app writes)
    if (argc > 2 && std::string(argv[1]) == "--set-options")
    {
        std::vector<std::pair<std::string, std::string>> values;
        for (int i = 3; i < argc; i++)
        {
            const std::string pair = argv[i];
            values.emplace_back(pair.substr(0, pair.find('=')), pair.substr(pair.find('=') + 1));
        }
        std::stringstream text;
        text << std::cin.rdbuf();
        std::cout << setConfigOptionsInText(text.str(), argv[2], values);
        return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "--options")
    {
        Sandbox sandbox;
        sandbox.write("vkPost.conf", "effects = none\n");
        Config config;
        for (const auto& name : builtinEffectNames())
            std::cout << "effect\t" << name << "\n" << settingsText(builtinSettings(&config, name, name));
        std::cout << settingsText(generalSettings(&config));
        return 0;
    }
    // --setting-names: the names of all of vkPost's settings; --check FILE: what is wrong in a config (tests/check_settings.py)
    if (argc > 1 && std::string(argv[1]) == "--setting-names")
    {
        for (const auto& name : settingNames())
            std::cout << name << "\n";
        return 0;
    }
    if (argc > 2 && std::string(argv[1]) == "--check")
    {
        setenv("VKPOST_CONFIG_FILE", argv[2], 1);
        Config         config;
        RuntimeControl control;
        for (const auto& problem : control.configProblems(&config))
            std::cout << problem << "\n";
        return 0;
    }
    testConfigParsing();
    testSupersampling();
    testUpscaledScreen();
    testTextureSettings();
    testCrashGuard();
    testConfigOverridesAndSaving();
    testSettings();
    testEnvOverrides();
    testBuiltinEffectNames();
    testFloatParsingIgnoresLocale();
    testReshadeNesting();
    testSearchOrderAndVkBasaltFallback();
    testUserConfigsBeforeSystemConfigs();
    testMissingHome();
    testReload();
    testLutCube();
    testKeyBindings();
    testSettingProblems();
    testAppNames();
    testPresets();
    testPresetSwitching();
    testCommands();
    testRemoteControl();
    testDownloadedShaders();
    testAppConfig();
    testTextLayout();
    testPointerBox();
    testPixelFormats();
    testScreenshotFiles();
    testReshadePresets();
    testDiskCache();
    testReshadeTechniques();
    testReshadeConstantCasts();
    testReshadeSettings();
    testReshadeNames();
    testEarlyClear();
    testPerformanceMode();
    testRunRecord();
    testLargerScreen();
    testWindowSizes();
    testWindowKeeper();
    testTimings();
    testFrameLimiter();
    testShaderHotReload();
    testHdrScreenshots();
    testGamepad();
    testMenuEffects();
    testDepthTracker();
    testReshadeWindowsIncludes();
    testReshadeUniforms();
    testReshadePreprocessorEdges();
    testFrameGeneration();
    testHdrCalibration();
    testMenuMouse();
    testHudAreas();
    testAddRemove();
    testTranslations();
    testScreenProfiles();

    std::cout << checks - failures << "/" << checks << " checks passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
