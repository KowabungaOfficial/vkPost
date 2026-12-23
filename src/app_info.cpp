#include "app_info.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include <limits.h>
#include <unistd.h>

namespace vkPost
{
    namespace
    {
        std::string baseName(const std::string& path)
        {
            // Windows paths use backslashes, Wine passes them through unchanged
            size_t slash = path.find_last_of("/\\");
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        std::string toLower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
            return text;
        }

        bool endsWithExe(const std::string& name)
        {
            return name.size() > 4 && toLower(name.substr(name.size() - 4)) == ".exe";
        }

        bool isWine(const std::string& exeName)
        {
            // wine, wine64, wine-preloader, wine64-preloader and the Proton builds of them
            return exeName.rfind("wine", 0) == 0;
        }
    } // namespace

    std::string detectAppName(const std::string& exePath, const std::vector<std::string>& args)
    {
        std::string exeName = baseName(exePath);

        if (isWine(exeName) || exeName.empty())
        {
            for (const auto& arg : args)
            {
                std::string name = baseName(arg);
                if (endsWithExe(name))
                {
                    return name.substr(0, name.size() - 4);
                }
            }
        }

        if (exeName.empty() && !args.empty())
        {
            exeName = baseName(args[0]);
        }
        if (endsWithExe(exeName))
        {
            exeName = exeName.substr(0, exeName.size() - 4);
        }
        return exeName;
    }

    std::string currentAppName()
    {
        const char* overrideName = std::getenv("VKPOST_APP_NAME");
        if (overrideName && *overrideName)
        {
            return overrideName;
        }

        std::string exePath;
        char        buffer[PATH_MAX];
        ssize_t     length = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
        if (length > 0)
        {
            exePath.assign(buffer, length);
        }

        std::vector<std::string> args;
        std::ifstream            cmdline("/proc/self/cmdline", std::ios::binary);
        std::string              arg;
        while (std::getline(cmdline, arg, '\0'))
        {
            args.push_back(arg);
        }

        return detectAppName(exePath, args);
    }
} // namespace vkPost
