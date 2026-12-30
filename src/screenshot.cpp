#include "screenshot.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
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

#include <unistd.h>

#include "avif_writer.hpp"
#include "guarded.hpp"
#include "logger.hpp"
#include "pixels.hpp"
#include "translations.hpp"
#if VKPOST_XCB
#include "x11_client.hpp"
#endif
#if VKPOST_WAYLAND
#include "keyboard_input_wayland.hpp"
#endif

#include "stb_image_write.h"

// stb_image_write's deflate, for the 16 bit PNGs it can't write itself
extern "C" unsigned char* stbi_zlib_compress(unsigned char* data, int data_len, int* out_len, int quality);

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
            std::vector<uint8_t>      pixels;
            uint32_t                  width;
            uint32_t                  height;
            VkFormat                  format;
            VkColorSpaceKHR           colorSpace;
            std::string               path;
            ScreenshotWriter::Options options;
        };

        // the PNG into the clipboard: of the native Wayland game's connection, else of the X server; why not in error
        bool copyToClipboard(const std::string& path, std::string& error)
        {
            std::ifstream        file(path, std::ios::binary);
            std::vector<uint8_t> png((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            if (png.empty())
            {
                error = "can't read " + path;
                return false;
            }
#if VKPOST_WAYLAND
            if (hasWaylandDisplay())
                return copyPngWayland(std::move(png), error);
#endif
#if VKPOST_XCB
            return x11::copyPng(std::move(png), error);
#else
            error = "this build has no clipboard support";
            return false;
#endif
        }

        class Writer
        {
        public:
            // the library is unloaded or the game ends: finishes the screenshots that were taken
            void finish()
            {
                // a child that the game forked has a copy of this, but not the thread
                if (process != getpid())
                    return;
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
                    if (stopping)
                        return;
                    jobs.push_back(std::move(job));
                    if (!thread.joinable())
                    {
                        thread = std::thread([this] { run(); });
                    }
                }
                wake.notify_all();
            }

            std::vector<ScreenshotWriter::Result> takeResults()
            {
                std::lock_guard<std::mutex>           lock(mutex);
                std::vector<ScreenshotWriter::Result> out(results.begin(), results.end());
                results.clear();
                return out;
            }

            void flush()
            {
                std::unique_lock<std::mutex> lock(mutex);
                idle.wait(lock, [this] { return jobs.empty() && !busy; });
            }

        private:
            std::mutex                           mutex;
            std::condition_variable              wake;
            std::condition_variable              idle;
            std::deque<Job>                      jobs;
            std::deque<ScreenshotWriter::Result> results;
            std::thread                          thread;
            const pid_t                          process      = getpid();
            bool                                 stopping     = false;
            bool                                 busy         = false;
            bool                                 avifToldOnce = false;

            ScreenshotWriter::Result write(Job& job)
            {
                ScreenshotWriter::Result result;
                std::vector<uint8_t>     rgb;
                // the HDR file first, from the raw pixels: AVIF, or PNG without libavif
                std::string hdrName, hdrError;
                if (job.options.hdrFile)
                {
                    std::vector<uint16_t> hdr;
                    float                 maxContentLight = 0.0f, maxFrameAverageLight = 0.0f;
                    if (convertToHdr10Rgb16(
                            job.pixels.data(), job.width, job.height, job.format, job.colorSpace, hdr, maxContentLight, maxFrameAverageLight))
                    {
                        const std::string base = job.path.substr(0, job.path.size() - 4) + "_hdr";
                        std::string       why;
                        const bool        avif = job.options.hdrAvif && avifAvailable(&why);
                        if (job.options.hdrAvif && !avif && !avifToldOnce)
                        {
                            avifToldOnce = true;
                            Logger::info("HDR screenshots as PNG: " + why);
                        }
                        const std::string hdrPath = base + (avif ? ".avif" : ".png");
                        hdrError = avif ? writeHdr10Avif(hdrPath, hdr, job.width, job.height, maxContentLight, maxFrameAverageLight)
                                        : writeHdr10Png(hdrPath, hdr, job.width, job.height, maxContentLight, maxFrameAverageLight);
                        if (hdrError.empty())
                            hdrName = std::filesystem::path(hdrPath).filename().string();
                    }
                }
                if (!convertToRgb8(job.pixels.data(), job.width, job.height, job.format, job.colorSpace, rgb))
                {
                    result = {"screenshot failed: unsupported format " + std::to_string(job.format), true};
                }
                else
                {
                    job.pixels        = {}; // free the raw copy before encoding
                    std::string error = writePng(job.path, rgb, job.width, job.height);
                    if (error.empty())
                    {
                        // file name first, the directory can be long and is cut off on screen
                        auto path      = std::filesystem::path(job.path);
                        result.message = tr("screenshot saved: %1", {path.filename().string() + (hdrName.empty() ? "" : " + " + hdrName)}) + "\n"
                                         + path.parent_path().string();
                        if (!hdrError.empty())
                        {
                            result.message += "\nthe HDR file failed: " + hdrError;
                            result.error = true;
                        }
                        if (job.options.clipboard)
                        {
                            std::string why;
                            if (copyToClipboard(job.path, why))
                                result.message += "\n" + tr("screenshot copied to the clipboard");
                            else
                            {
                                result.message += "\nclipboard: " + why;
                                result.error = true;
                            }
                        }
                    }
                    else
                    {
                        result = {"screenshot failed: " + error, true};
                    }
                }
                return result;
            }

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

                    ScreenshotWriter::Result result;
                    // out of memory with a huge picture, for example: an exception that leaves a thread ends the game
                    result = contained([&]() { return write(job); },
                                       [](const std::string& what) {
                                           if (crashHappened())
                                               writeCrashLog("writing a screenshot", what);
                                           return ScreenshotWriter::Result{"screenshot failed: " + what, true};
                                       });
                    // logged by whoever takes the result

                    lock.lock();
                    busy = false;
                    results.push_back(result);
                    if (results.size() > 8)
                        results.pop_front();
                    idle.notify_all();
                }
            }
        };

        Writer& writer()
        {
            // never destroyed: its thread may still run when the program ends (see finish())
            static Writer& instance = *new Writer;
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

    namespace
    {
        uint32_t crc32(const uint8_t* data, size_t size, uint32_t crc = 0)
        {
            static uint32_t table[256];
            static bool     ready = [] {
                for (uint32_t n = 0; n < 256; n++)
                {
                    uint32_t c = n;
                    for (int k = 0; k < 8; k++)
                        c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    table[n] = c;
                }
                return true;
            }();
            (void) ready;
            crc = ~crc;
            for (size_t i = 0; i < size; i++)
                crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
            return ~crc;
        }

        void putBigEndian(std::vector<uint8_t>& out, uint32_t value)
        {
            for (int shift = 24; shift >= 0; shift -= 8)
                out.push_back(uint8_t(value >> shift));
        }

        void putChunk(std::vector<uint8_t>& out, const char type[4], const std::vector<uint8_t>& data)
        {
            putBigEndian(out, uint32_t(data.size()));
            const size_t start = out.size();
            out.insert(out.end(), type, type + 4);
            out.insert(out.end(), data.begin(), data.end());
            putBigEndian(out, crc32(&out[start], out.size() - start));
        }
    } // namespace

    std::string writeHdr10Png(
        const std::string& path, const std::vector<uint16_t>& rgb, uint32_t width, uint32_t height, float maxContentLight, float maxFrameAverageLight)
    {
        if (rgb.size() != size_t(width) * height * 3 || width == 0 || height == 0)
            return "no pixels";
        // rows with the "up" filter: the difference to the row above compresses better than the values themselves
        const size_t         rowBytes = size_t(width) * 6;
        std::vector<uint8_t> raw((rowBytes + 1) * height);
        std::vector<uint8_t> row(rowBytes), above(rowBytes, 0);
        for (uint32_t y = 0; y < height; y++)
        {
            for (size_t x = 0; x < size_t(width) * 3; x++)
            {
                row[x * 2]     = uint8_t(rgb[size_t(y) * width * 3 + x] >> 8);
                row[x * 2 + 1] = uint8_t(rgb[size_t(y) * width * 3 + x]);
            }
            uint8_t* out = &raw[y * (rowBytes + 1)];
            out[0]       = 2;
            for (size_t i = 0; i < rowBytes; i++)
                out[1 + i] = uint8_t(row[i] - above[i]);
            above.swap(row);
        }
        int            compressedSize = 0;
        unsigned char* compressed     = stbi_zlib_compress(raw.data(), int(raw.size()), &compressedSize, 6);
        if (!compressed)
            return "can't compress";

        std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        std::vector<uint8_t> header;
        putBigEndian(header, width);
        putBigEndian(header, height);
        header.insert(header.end(), {16, 2, 0, 0, 0}); // 16 bit RGB, deflate, no interlacing
        putChunk(png, "IHDR", header);
        // cICP: BT.2020 primaries (9), PQ (16), RGB (0), full range: what HDR viewers and browsers go by
        putChunk(png, "cICP", {9, 16, 0, 1});
        // cLLi: the content light level, in 0.0001 cd/m2
        std::vector<uint8_t> light;
        putBigEndian(light, uint32_t(std::lround(std::clamp(maxContentLight, 0.0f, 10000.0f) * 10000.0f)));
        putBigEndian(light, uint32_t(std::lround(std::clamp(maxFrameAverageLight, 0.0f, 10000.0f) * 10000.0f)));
        putChunk(png, "cLLi", light);
        putChunk(png, "IDAT", std::vector<uint8_t>(compressed, compressed + compressedSize));
        std::free(compressed);
        putChunk(png, "IEND", {});

        std::error_code error;
        auto            parent = std::filesystem::path(path).parent_path();
        if (!parent.empty())
            std::filesystem::create_directories(parent, error);
        const std::string tmp  = path + ".tmp";
        FILE*             file = std::fopen(tmp.c_str(), "wb");
        if (!file)
            return "can't write " + tmp + ": " + std::strerror(errno);
        bool ok = std::fwrite(png.data(), 1, png.size(), file) == png.size();
        ok      = std::fclose(file) == 0 && ok;
        if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0)
        {
            std::remove(tmp.c_str());
            return "can't write " + path;
        }
        return std::string();
    }

    namespace ScreenshotWriter
    {
        void queue(std::vector<uint8_t> pixels,
                   uint32_t             width,
                   uint32_t             height,
                   VkFormat             format,
                   VkColorSpaceKHR      colorSpace,
                   std::string          path,
                   Options              options)
        {
            writer().queue(Job{std::move(pixels), width, height, format, colorSpace, std::move(path), options});
        }

        std::vector<Result> takeResults()
        {
            return writer().takeResults();
        }

        void flush()
        {
            writer().flush();
        }

        void finish()
        {
            writer().finish();
        }
    } // namespace ScreenshotWriter
} // namespace vkPost
