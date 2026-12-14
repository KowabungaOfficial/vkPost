// Unit tests for the parts of vkPost that don't need a GPU: config parsing, config reloading, LUT parsing, key bindings.
// Run with: meson setup build -Dtests=true && meson test -C build

#include "config.hpp"
#include "keyboard_input.hpp"
#include "logger.hpp"
#include "lut_cube.hpp"

#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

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
            unsetenv("VKPOST_CONFIG_FILE");
            unsetenv("VKPOST_CONFIG");
            unsetenv("VKBASALT_CONFIG_FILE");
            unsetenv("VKBASALT_CONFIG");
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
} // namespace

int main()
{
    testConfigParsing();
    testEnvOverrides();
    testFloatParsingIgnoresLocale();
    testSearchOrderAndVkBasaltFallback();
    testUserConfigsBeforeSystemConfigs();
    testMissingHome();
    testReload();
    testLutCube();
    testKeyBindings();

    std::cout << checks - failures << "/" << checks << " checks passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
