#pragma once

#include <string>
#include <vector>

namespace vkPost
{
    class Config;

    // A setting of an effect in the chain, for the settings menu and `vkpost settings`: a built-in effect's option, a
    // ReShade shader's uniform (with its ui_ annotations) or a RetroArch shader's parameter. The same for Vulkan and
    // OpenGL.
    struct Setting
    {
        enum class Type
        {
            Float,
            Int,
            Bool,
            Choice, // one of choices: built-in options store the name, ReShade combos the index
        };

        std::string effect;  // the entry of "effects" it belongs to
        std::string key;     // the config option ("casSharpness", "Vibrance.Vibrance")
        std::string label;   // what the menu shows
        std::string tooltip; // ui_tooltip
        Type        type       = Type::Float;
        int         components = 1;
        std::vector<double>      values;   // per component; the index for Choice
        std::vector<double>      defaults; // what it is without a value in the config
        double                   min  = 0.0;
        double                   max  = 1.0;
        double                   step = 0.01;
        std::vector<std::string> choices;
        bool                     choiceByName = false; // the config value of a Choice is its name, else its index
        bool                     live         = false; // changes without rebuilding the effect (RetroArch parameters)

        // the value for the config: "0.4", "on", "0.2,0.5,1", "luma" or "2"
        std::string configValue() const;
        // what the menu shows for a component
        std::string shownValue(int component) const;
        // one step up (direction 1) or down (-1), coarse is ten steps; within min and max
        void nudge(int component, int direction, bool coarse);
        // reads a value written like the config's (the same as configValue's), false if it doesn't fit
        bool parse(const std::string& text);
        bool isDefault() const;
    };

    // the group of the menu with vkPost's own options that change while the game runs (fpsLimit), after the effects'
    inline const char* const generalSettingsGroup = "vkPost";
    std::vector<Setting> generalSettings(Config* config);

    // the settings of a built-in effect ("cas", "smaa", ...), with their values from the config; entry is the name in
    // "effects" (the same unless the config gives a built-in effect a name of its own)
    std::vector<Setting> builtinSettings(Config* config, const std::string& entry, const std::string& builtin);

    // the setting of a built-in effect's option (casSharpness), whether that effect is in use or not; false for others
    bool findBuiltinSetting(Config* config, const std::string& key, Setting& setting);

    // the names of the settings of the menu: vkPost's own and the built-in effects'
    std::vector<std::string> menuSettingNames();

    // A line per setting, tab separated, for the remote control's settings file and `vkpost settings`:
    //   effect key type components value min max step label choices(|-separated) live
    std::string settingsText(const std::vector<Setting>& settings);

    // the menu's lines: a title, the effects with their settings (a window around the selected one), and the keys;
    // lineRows: for each line of the text the row it shows (a component of a setting), -1 for none, menuSaveLine for the
    // line with the save key (the mouse clicks on them)
    constexpr int menuSaveLine = -2;
    std::string   settingsMenuText(const std::vector<Setting>& settings, size_t selected, const std::string& title,
                                   const std::vector<std::string>& changed, const std::string& status, std::vector<int>* lineRows = nullptr);

    std::string formatNumber(double value, double step);
} // namespace vkPost
