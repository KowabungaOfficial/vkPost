#pragma once

#include <string>
#include <vector>

namespace vkPost
{
    class Config;

    // What is wrong with a setting of a config: a name that is none of vkPost's but nearly one (casSharpnes), or a value that
    // the setting can't have (osdPosition = middle), for which its default is used. Empty if it's fine, and for names that
    // may be something else's (a shader, a shader's setting).
    std::string settingProblem(Config* config, const std::string& key, const std::string& value);

    // the names of all settings of vkPost's (for the tests: each one that the code reads, and no others)
    std::vector<std::string> settingNames();
} // namespace vkPost
