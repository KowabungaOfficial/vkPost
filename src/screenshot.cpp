#include "screenshot.hpp"

#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "logger.hpp"
#include "pixels.hpp"

#include "stb_image_write.h"

namespace vkPost
{
    namespace
    {
        std::string getEnv(const char* name)
        {
            const char* value = std::getenv(name);
            return value ? std::string(value) : std::string();
        }

        // XDG_PICTURES_DIR="$HOME/Pictures" from user-dirs.dirs
        std::string readPicturesDir(const std::string& home)
        {
            std::string configHome = getEnv("XDG_CONFIG_HOME");
            if (configHome.empty())
            {
                configHome = home + "/.config";
            }
            std::ifstream file(configHome + "/user-dirs.dirs");
            std::string   line;
            while (std::getline(file, line))
            {
                const std::string key = "XDG_PICTURES_DIR=";
                if (line.rfind(key, 0) != 0)
                    continue;
                std::string value = line.substr(key.size());
                if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                {
                    value = value.substr(1, value.size() - 2);
                }
                if (value.rfind("$HOME", 0) == 0)
                {
                    value = home + value.substr(5);
                }
                if (!value.empty() && value[0] == '/')
                {
                    return value;
                }
            }
            return std::string();
        }

        struct Job
        {
            std::vector<uint8_t> pixels;
            uint32_t             width;
            uint32_t             height;
            VkFormat             format;
            VkColorSpaceKHR      colorSpace;
            std::string          path;
        };

        class Writer
        {
        public:
            ~Writer()
            {
                // runs when the layer is unloaded or the game exits: finish the screenshots that were taken
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    stopping = true;
                }
                wake.notify_all();
                if (thread.joinable())
                {
                    thread.join();
                }
            }

            void queue(Job job)
            {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    jobs.push_back(std::move(job));
                    if (!thread.joinable())
                    {
                        thread = std::thread([this] { run(); });
                    }
                }
                wake.notify_all();
            }

            std::vector<std::string> takeResults()
            {
                std::lock_guard<std::mutex> lock(mutex);
                std::vector<std::string>    out(results.begin(), results.end());
                results.clear();
                return out;
            }

            void flush()
            {
                std::unique_lock<std::mutex> lock(mutex);
                idle.wait(lock, [this] { return jobs.empty() && !busy; });
            }

        private:
            std::mutex              mutex;
            std::condition_variable wake;
            std::condition_variable idle;
            std::deque<Job>         jobs;
            std::deque<std::string> results;
            std::thread             thread;
            bool                    stopping = false;
            bool                    busy     = false;

            void run()
            {
                std::unique_lock<std::mutex> lock(mutex);
                while (true)
                {
                    wake.wait(lock, [this] { return stopping || !jobs.empty(); });
                    if (jobs.empty())
                    {
                        if (stopping)
                            return;
                        continue;
                    }
                    Job job = std::move(jobs.front());
                    jobs.pop_front();
                    busy = true;
                    lock.unlock();

                    std::string          message;
                    std::vector<uint8_t> rgb;
                    if (!convertToRgb8(job.pixels.data(), job.width, job.height, job.format, job.colorSpace, rgb))
                    {
                        message = "screenshot failed: unsupported format " + std::to_string(job.format);
                    }
                    else
                    {
                        job.pixels        = {}; // free the raw copy before encoding
                        std::string error = writePng(job.path, rgb, job.width, job.height);
                        if (error.empty())
                        {
                            // file name first, the directory can be long and is cut off on screen
                            auto path = std::filesystem::path(job.path);
                            message   = "screenshot saved: " + path.filename().string() + "\nin " + path.parent_path().string();
                        }
                        else
                        {
                            message = "screenshot failed: " + error;
                        }
                    }
                    // logged by whoever takes the result

                    lock.lock();
                    busy = false;
                    results.push_back(message);
                    if (results.size() > 8)
                        results.pop_front();
                    idle.notify_all();
                }
            }
        };

        Writer& writer()
        {
            static Writer instance;
            return instance;
        }
    } // namespace

    std::string getDefaultScreenshotDirectory()
    {
        std::string home = getEnv("HOME");
        if (home.empty())
        {
            return "/tmp/vkPost";
        }
        std::string pictures = readPicturesDir(home);
        if (pictures.empty())
        {
            pictures = home + "/Pictures";
        }
        return pictures + "/vkPost";
    }

    std::string makeScreenshotPath(const std::string& directory, const std::string& appName, const std::string& suffix)
    {
        auto now = std::chrono::system_clock::now();
        auto ms  = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;

        std::time_t time  = std::chrono::system_clock::to_time_t(now);
        struct tm   local = {};
        localtime_r(&time, &local);
        char stamp[64];
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &local);
        char millis[8];
        std::snprintf(millis, sizeof(millis), "-%03d", int(ms));

        // keep the file name portable: no path separators or odd characters from the application name
        std::string name = appName.empty() ? "vkPost" : appName;
        for (auto& c : name)
        {
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == ' '))
                c = '_';
        }
        std::string dir = directory;
        while (dir.size() > 1 && dir.back() == '/')
            dir.pop_back();
        return dir + "/" + name + "_" + stamp + millis + suffix + ".png";
    }

    std::string writePng(const std::string& path, const std::vector<uint8_t>& rgb, uint32_t width, uint32_t height)
    {
        std::error_code error;
        auto            parent = std::filesystem::path(path).parent_path();
        if (!parent.empty())
        {
            std::filesystem::create_directories(parent, error);
            if (error)
            {
                return "can't create " + parent.string() + ": " + error.message();
            }
        }

        // write to a temporary file first, so nothing ever sees a half written PNG
        std::string tmp  = path + ".tmp";
        FILE*       file = std::fopen(tmp.c_str(), "wb");
        if (!file)
        {
            return "can't write " + tmp + ": " + std::strerror(errno);
        }
        auto writeFunc = [](void* context, void* data, int size) { std::fwrite(data, 1, size, static_cast<FILE*>(context)); };
        int  ok        = stbi_write_png_to_func(writeFunc, file, int(width), int(height), 3, rgb.data(), int(width * 3));
        bool writeOk   = std::ferror(file) == 0;
        writeOk        = (std::fclose(file) == 0) && writeOk;
        if (!ok || !writeOk)
        {
            std::remove(tmp.c_str());
            return "can't write " + path;
        }
        if (std::rename(tmp.c_str(), path.c_str()) != 0)
        {
            std::remove(tmp.c_str());
            return "can't rename " + tmp + ": " + std::strerror(errno);
        }
        return std::string();
    }

    namespace ScreenshotWriter
    {
        void queue(std::vector<uint8_t> pixels, uint32_t width, uint32_t height, VkFormat format, VkColorSpaceKHR colorSpace, std::string path)
        {
            writer().queue(Job{std::move(pixels), width, height, format, colorSpace, std::move(path)});
        }

        std::vector<std::string> takeResults()
        {
            return writer().takeResults();
        }

        void flush()
        {
            writer().flush();
        }
    } // namespace ScreenshotWriter
} // namespace vkPost
