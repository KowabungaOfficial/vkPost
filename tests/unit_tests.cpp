// Unit tests for the parts of vkPost that don't need a GPU: config parsing, config reloading, LUT parsing, key bindings.
// Run with: meson setup build -Dtests=true && meson test -C build

#include "app_info.hpp"
#include "config.hpp"
#include "disk_cache.hpp"
#include "keyboard_input.hpp"
#include "logger.hpp"
#include "lut_cube.hpp"
#include "pixels.hpp"
#include "reshade_common.hpp"
#include "remote_control.hpp"
#include "reshade_preset.hpp"
#include "runtime_control.hpp"
#include "settings.hpp"
#include "effect_params.hpp"
#include "frame_limiter.hpp"
#include "reshade/effect_codegen.hpp"
#include "reshade/effect_parser.hpp"
#include "reshade/effect_preprocessor.hpp"
#include "screenshot.hpp"

#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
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

        // saved into the active preset's section of the file in use; VKPOST_CONFIG still wins for its options
        const Config::SaveResult saved = config.saveOptions({{"casSharpness", "1.2"}, {"grainSize", "2"}});
        CHECK(saved.saved && saved.section == "sharp" && saved.path == (sandbox.dir / "config/vkPost/vkPost.conf").string());
        CHECK(saved.shadowed == std::vector<std::string>{"grainSize"});
        const std::string written = readFile(sandbox.dir / "config/vkPost/vkPost.conf");
        CHECK(written.find("[sharp]\ncasSharpness = 1.2\ngrainSize = 2\n") != std::string::npos);
        CHECK(written.find("# vkPost config\neffects = cas\ncasSharpness = 0.4 # how sharp\n") == 0);
        CHECK(config.fileChanged());
        config.reload();
        CHECK(config.getOption<float>("casSharpness") == 1.2f);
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

        std::setlocale(LC_ALL, "C");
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
            // only files: a link isn't followed but removed, as is a pipe (reading it would block); a folder stays; lines
            // longer than 512 characters aren't commands
            sandbox.write("secret.txt", "off\n");
            fs::create_symlink(sandbox.dir / "secret.txt", folder + "/commands/150-link");
            CHECK(mkfifo((folder + "/commands/160-fifo").c_str(), 0600) == 0);
            fs::create_directories(folder + "/commands/170-folder");
            std::ofstream(folder + "/commands/180-long") << std::string(600, 'x') << "\ntoggle\n";
            const auto odd = remote.poll(1600000000);
            CHECK(odd.size() == 1 && odd[0] == "toggle");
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
        CHECK(results.size() == 2 && results[0].rfind("screenshot saved: a.png", 0) == 0 && results[1].rfind("screenshot failed", 0) == 0);
        CHECK(ScreenshotWriter::takeResults().empty());
    }
} // namespace

extern "C" int stbi_write_png(char const* filename, int w, int h, int comp, const void* data, int stride_in_bytes);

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

        CHECK(parseColorblindType("Deutan") == 1 && parseColorblindType("protanomaly") == 0 && parseColorblindType("2") == 2
              && parseColorblindType("achromatopsia") == 3 && parseColorblindType("purple") == -1);
        CHECK(builtinEffectName(&config, "Colorblind") == "colorblind");
    }
} // namespace

int main()
{
    testConfigParsing();
    testConfigOverridesAndSaving();
    testSettings();
    testEnvOverrides();
    testBuiltinEffectNames();
    testFloatParsingIgnoresLocale();
    testSearchOrderAndVkBasaltFallback();
    testUserConfigsBeforeSystemConfigs();
    testMissingHome();
    testReload();
    testLutCube();
    testKeyBindings();
    testAppNames();
    testPresets();
    testPresetSwitching();
    testCommands();
    testRemoteControl();
    testDownloadedShaders();
    testAppConfig();
    testTextLayout();
    testPixelFormats();
    testScreenshotFiles();
    testReshadePresets();
    testDiskCache();
    testReshadeTechniques();
    testReshadeConstantCasts();
    testReshadeSettings();
    testTimings();
    testFrameLimiter();
    testReshadeWindowsIncludes();
    testReshadePreprocessorEdges();

    std::cout << checks - failures << "/" << checks << " checks passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
