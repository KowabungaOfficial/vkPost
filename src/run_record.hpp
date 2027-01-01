#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace vkPost
{
    class Config;

    // What happened the last time a game ran with vkPost, one small file per game in <cache folder>/vkPost/games: the GPU
    // and its driver, the window, the config files, the effects in use and the ones that failed. `vkpost doctor` reads it
    // to say whether vkPost gets into a game and what went wrong there, and the settings app lists the games by it.
    //
    // "key=value" lines; keys that can come more than once ("error") have a line each. Written when something changes,
    // never per frame. Thread safe.
    class RunRecord
    {
    public:
        // the record of this process, for the app the config found, with its first write(): not for programs that only ask
        // for the drivers (vulkaninfo, Wine's helpers). Without a cache folder nothing is written
        void start(Config* config, const std::string& api);
        bool started() const;

        void set(const std::string& key, const std::string& value);
        // all values of a key that can come more than once
        void setAll(const std::string& key, const std::vector<std::string>& values);
        // the config's files, preset and effects, and the effects that failed
        void setChain(Config* config, const std::vector<std::string>& effects, const std::vector<std::string>& errors,
                      const std::vector<std::string>& problems = {});
        // into the file, if something changed
        void write();

        std::string text() const;

        // <cache folder>/vkPost/games, "" without a cache folder
        static std::string folder();
        // an app's file name in the folder: its name without characters a file name can't have
        static std::string fileName(const std::string& app);
        // What an app drew with the last time: "opengl" (also on Vulkan with Zink) or "vulkan", "" if there's no record of it
        static std::string lastApi(const std::string& app);
        // the oldest files go when there are more than keep
        static void removeOld(const std::string& folder, size_t keep);

    private:
        mutable std::mutex                              mutex;
        std::string                                     path;
        std::map<std::string, std::vector<std::string>> values;
        bool                                            changed = false;
    };

    RunRecord& runRecord();
} // namespace vkPost
