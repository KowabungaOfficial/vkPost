#include "reshade_uniforms.hpp"

#include <cstring>
#include <ctime>
#include <cstdlib>
#include <cmath>
#include <sys/shm.h>

#include <algorithm>
#include <atomic>
#include <locale>
#include <sstream>
#include <variant>

#include "logger.hpp"
#include "number_text.hpp"

const std::string defaultRuntimePathnamePrefix = "/tmp/shader_runtime_";

namespace vkPost
{
    namespace
    {
        // for tests that compare the pictures of two runs (VKPOST_TEST_FRAME_MS): each frame takes this long for the
        // shaders, whatever it really took; 0 otherwise
        float testFrameMs()
        {
            auto read = [] {
                const char* value = std::getenv("VKPOST_TEST_FRAME_MS");
                return value ? std::max(0.0f, std::strtof(value, nullptr)) : 0.0f;
            };
#if VKPOST_TESTS
            return read(); // (the effect tests change it)
#else
            static const float ms = read();
            return ms;
#endif
        }

        // the shaders' random numbers, one sequence for all of them (two uniforms of a shader have to differ). Not std::rand(),
        // whose sequence is the game's: one that depends on it would play differently with vkPost
        uint32_t randomNumber()
        {
            static std::atomic<uint64_t> count{0};
            // splitmix64
            uint64_t value = (count.fetch_add(1, std::memory_order_relaxed) + 1) * 0x9e3779b97f4a7c15ull;
            value          = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
            value          = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
            return static_cast<uint32_t>((value ^ (value >> 31)) >> 32);
        }
    } // namespace

    std::string getUniformSource(const reshadefx::effect::uniform& uniformInfo)
    {
        auto source =
            std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        return source == uniformInfo.annotations.end() ? std::string() : source->value.string_data;
    }

    void enumerateReshadeUniforms(reshadefx::effect::effect_module module)
    {
        for (auto& uniform : module.uniforms)
        {
            Logger::debug(uniform.name + " source: " + getUniformSource(uniform));
            Logger::debug("size: " + std::to_string(uniform.size));
            Logger::debug("offset: " + std::to_string(uniform.offset));
        }
    }

    std::vector<std::shared_ptr<ReshadeUniform>> createReshadeUniforms(reshadefx::effect::effect_module module, Config* pConfig)
    {
        std::vector<std::shared_ptr<ReshadeUniform>> uniforms;
        for (auto& uniform : module.uniforms)
        {
            const std::string source = getUniformSource(uniform);
            if (source.empty())
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new StaticUniform(uniform, pConfig)));
                continue;
            }
            if (source == "frametime")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new FrameTimeUniform(uniform)));
            }
            else if (source == "framecount")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new FrameCountUniform(uniform)));
            }
            else if (source == "date")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new DateUniform(uniform)));
            }
            else if (source == "timer")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new TimerUniform(uniform)));
            }
            else if (source == "pingpong")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new PingPongUniform(uniform)));
            }
            else if (source == "random")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new RandomUniform(uniform)));
            }
            else if (source == "key")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new KeyUniform(uniform)));
            }
            else if (source == "mousebutton")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new MouseButtonUniform(uniform)));
            }
            else if (source == "mousepoint")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new MousePointUniform(uniform)));
            }
            else if (source == "mousedelta")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new MouseDeltaUniform(uniform)));
            }
            else if (source == "bufready_depth")
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new DepthUniform(uniform)));
            }
            else if (!source.empty())
            {
                uniforms.push_back(std::shared_ptr<ReshadeUniform>(new RuntimeUniform(uniform)));
            }
        }
        return uniforms;
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    FrameTimeUniform::FrameTimeUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "frametime")
        {
            Logger::err("Tried to create a FrameTimeUniform from a non frametime uniform_info");
        }
        lastFrame = std::chrono::high_resolution_clock::now();
        setTarget(uniformInfo);
    }
    void FrameTimeUniform::update(void* mapedBuffer)
    {
        auto                                     currentFrame = std::chrono::high_resolution_clock::now();
        std::chrono::duration<float, std::milli> duration     = currentFrame - lastFrame;
        lastFrame                                             = currentFrame;
        float frametime                                       = testFrameMs() > 0.0f ? testFrameMs() : duration.count();
        write(mapedBuffer, {frametime});
    }
    FrameTimeUniform::~FrameTimeUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    FrameCountUniform::FrameCountUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "framecount")
        {
            Logger::err("Tried to create a FrameCountUniform from a non framecount uniform_info");
        }
        setTarget(uniformInfo);
    }
    void FrameCountUniform::update(void* mapedBuffer)
    {
        // (as in ReShade: a bool is every other frame)
        write(mapedBuffer, {type.is_boolean() ? uint32_t(count % 2 == 0) : count});
        count++;
    }
    FrameCountUniform::~FrameCountUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    DateUniform::DateUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "date")
        {
            Logger::err("Tried to create a DateUniform from a non date uniform_info");
        }
        setTarget(uniformInfo);
    }
    void DateUniform::update(void* mapedBuffer)
    {
        auto        now         = std::chrono::system_clock::now();
        std::time_t nowC        = std::chrono::system_clock::to_time_t(now);
        struct tm   localTime   = {};
        localtime_r(&nowC, &localTime); // std::localtime isn't thread-safe and the game may call it too
        struct tm*  currentTime = &localTime;
        float       year        = 1900.0f + static_cast<float>(currentTime->tm_year);
        float       month       = 1.0f + static_cast<float>(currentTime->tm_mon);
        float       day         = static_cast<float>(currentTime->tm_mday);
        float       seconds     = static_cast<float>((currentTime->tm_hour * 60 + currentTime->tm_min) * 60 + currentTime->tm_sec);
        write(mapedBuffer, {year, month, day, seconds});
    }
    DateUniform::~DateUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    TimerUniform::TimerUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "timer")
        {
            Logger::err("Tried to create a TimerUniform from a non timer uniform_info");
        }
        start  = std::chrono::high_resolution_clock::now();
        setTarget(uniformInfo);
    }
    void TimerUniform::update(void* mapedBuffer)
    {
        auto                                     currentFrame = std::chrono::high_resolution_clock::now();
        std::chrono::duration<float, std::milli> duration     = currentFrame - start;
        float                                    timer        = testFrameMs() > 0.0f ? testFrameMs() * float(++frames) : duration.count();
        write(mapedBuffer, {timer});
    }
    TimerUniform::~TimerUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    PingPongUniform::PingPongUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "pingpong")
        {
            Logger::err("Tried to create a PingPongUniform from a non pingpong uniform_info");
        }
        if (auto minAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "min"; });
            minAnnotation != uniformInfo.annotations.end())
        {
            min = minAnnotation->type.is_floating_point() ? minAnnotation->value.as_float[0] : static_cast<float>(minAnnotation->value.as_int[0]);
        }
        if (auto maxAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "max"; });
            maxAnnotation != uniformInfo.annotations.end())
        {
            max = maxAnnotation->type.is_floating_point() ? maxAnnotation->value.as_float[0] : static_cast<float>(maxAnnotation->value.as_int[0]);
        }
        if (auto smoothingAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "smoothing"; });
            smoothingAnnotation != uniformInfo.annotations.end())
        {
            smoothing = smoothingAnnotation->type.is_floating_point() ? smoothingAnnotation->value.as_float[0]
                                                                      : static_cast<float>(smoothingAnnotation->value.as_int[0]);
        }
        if (auto stepAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "step"; });
            stepAnnotation != uniformInfo.annotations.end())
        {
            stepMin =
                stepAnnotation->type.is_floating_point() ? stepAnnotation->value.as_float[0] : static_cast<float>(stepAnnotation->value.as_int[0]);
            stepMax =
                stepAnnotation->type.is_floating_point() ? stepAnnotation->value.as_float[1] : static_cast<float>(stepAnnotation->value.as_int[1]);
        }

        lastFrame = std::chrono::high_resolution_clock::now();

        setTarget(uniformInfo);
    }
    void PingPongUniform::update(void* mapedBuffer)
    {
        auto currentFrame = std::chrono::high_resolution_clock::now();

        std::chrono::duration<float, std::ratio<1>> frameTime = currentFrame - lastFrame;
        // (it was the time since the start before, so that the value went back and forth faster and faster)
        lastFrame = currentFrame;
        if (testFrameMs() > 0.0f)
            frameTime = std::chrono::duration<float, std::ratio<1>>(testFrameMs() / 1000.0f);

        float increment = stepMax == 0 ? stepMin : (stepMin + std::fmod(static_cast<float>(randomNumber()), stepMax - stepMin + 1.0f));
        if (currentValue[1] >= 0)
        {
            increment = std::max(increment - std::max(0.0f, smoothing - (max - currentValue[0])), 0.05f);
            increment *= frameTime.count();

            if ((currentValue[0] += increment) >= max)
            {
                currentValue[0] = max, currentValue[1] = -1.0f;
            }
        }
        else
        {
            increment = std::max(increment - std::max(0.0f, smoothing - (currentValue[0] - min)), 0.05f);
            increment *= frameTime.count();

            if ((currentValue[0] -= increment) <= min)
            {
                currentValue[0] = min, currentValue[1] = 1.0f;
            }
        }
        write(mapedBuffer, {currentValue[0], currentValue[1]});
    }
    PingPongUniform::~PingPongUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    RandomUniform::RandomUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "random")
        {
            Logger::err("Tried to create a RandomUniform from a non random uniform_info");
        }
        if (auto minAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "min"; });
            minAnnotation != uniformInfo.annotations.end())
        {
            min = minAnnotation->type.is_integral() ? minAnnotation->value.as_int[0] : static_cast<int>(minAnnotation->value.as_float[0]);
        }
        if (auto maxAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "max"; });
            maxAnnotation != uniformInfo.annotations.end())
        {
            max = maxAnnotation->type.is_integral() ? maxAnnotation->value.as_int[0] : static_cast<int>(maxAnnotation->value.as_float[0]);
        }
        setTarget(uniformInfo);
    }
    void RandomUniform::update(void* mapedBuffer)
    {
        // (a shader may have min and max the wrong way round)
        const int64_t low = std::min(min, max), high = std::max(min, max);
        int32_t       value = static_cast<int32_t>(low + int64_t(randomNumber()) % (high - low + 1));
        write(mapedBuffer, {value});
    }
    RandomUniform::~RandomUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    KeyUniform::KeyUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "key")
        {
            Logger::err("Tried to create a KeyUniform from a non key uniform_info");
        }
        setTarget(uniformInfo);
    }
    void KeyUniform::update(void* mapedBuffer)
    {
        write(mapedBuffer, {0}); // TODO
    }
    KeyUniform::~KeyUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    MouseButtonUniform::MouseButtonUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "mousebutton")
        {
            Logger::err("Tried to create a MouseButtonUniform from a non mousebutton uniform_info");
        }
        setTarget(uniformInfo);
    }
    void MouseButtonUniform::update(void* mapedBuffer)
    {
        write(mapedBuffer, {0}); // TODO
    }
    MouseButtonUniform::~MouseButtonUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    MousePointUniform::MousePointUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "mousepoint")
        {
            Logger::err("Tried to create a MousePointUniform from a non mousepoint uniform_info");
        }
        setTarget(uniformInfo);
    }
    void MousePointUniform::update(void* mapedBuffer)
    {
        write(mapedBuffer, {0.0f, 0.0f}); // TODO
    }
    MousePointUniform::~MousePointUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    MouseDeltaUniform::MouseDeltaUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "mousedelta")
        {
            Logger::err("Tried to create a MouseDeltaUniform from a non mousedelta uniform_info");
        }
        setTarget(uniformInfo);
    }
    void MouseDeltaUniform::update(void* mapedBuffer)
    {
        write(mapedBuffer, {0.0f, 0.0f}); // TODO
    }
    MouseDeltaUniform::~MouseDeltaUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    DepthUniform::DepthUniform(reshadefx::effect::uniform uniformInfo)
    {
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (source->value.string_data != "bufready_depth")
        {
            Logger::err("Tried to create a DepthUniform from a non bufready_depth uniform_info");
        }
        setTarget(uniformInfo);
    }
    void DepthUniform::update(void* mapedBuffer)
    {
        write(mapedBuffer, {uint32_t(ready)});
    }
    DepthUniform::~DepthUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    RuntimeUniform::RuntimeUniform(reshadefx::effect::uniform uniformInfo)
    {
        setTarget(uniformInfo);
        auto source = std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "source"; });
        if (auto pathnameAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "pathname"; });
            pathnameAnnotation != uniformInfo.annotations.end())
        {
            pathname = pathnameAnnotation->value.string_data;
        }
        else
        {
            pathname = defaultRuntimePathnamePrefix + source->value.string_data;
        }

        projId = 0;
        if (auto projIdAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "projId"; });
            projIdAnnotation != uniformInfo.annotations.end())
        {
            projId = projIdAnnotation->value.as_int[0];
        }
        shmKey = ftok(pathname.c_str(), projId);

        if (auto defaultValueAnnotation =
                std::find_if(uniformInfo.annotations.begin(), uniformInfo.annotations.end(), [](const auto& a) { return a.name == "defaultValue"; });
            defaultValueAnnotation != uniformInfo.annotations.end())
        {
            reshadefx::constant value = defaultValueAnnotation->value;
            if (type.is_floating_point()) {
                defaultValue = std::vector<float>(value.as_float, value.as_float + type.components());
                Logger::debug("Found float* runtime uniform: " + pathname + " " + std::to_string(projId) +
                    " of size " + std::to_string(type.components()) + "\n");
            } else if (type.is_boolean()) {
                defaultValue = std::vector<uint32_t>(value.as_uint, value.as_uint + type.components());
                Logger::debug("Found bool* runtime uniform: " + pathname + " " + std::to_string(projId) +
                    " of size " + std::to_string(type.components()) + "\n");
            } else if (type.is_numeric()) {
                if (type.is_signed()) {
                    defaultValue = std::vector<int32_t>(value.as_int, value.as_int + type.components());
                    Logger::debug("Found int32_t* runtime uniform: " + pathname + " " + std::to_string(projId) +
                        " of size " + std::to_string(type.components()) + "\n");
                } else {
                    defaultValue = std::vector<uint32_t>(value.as_uint, value.as_uint + type.components());
                    Logger::debug("Found uint32_t* runtime uniform: " + pathname + " " + std::to_string(projId) +
                        " of size " + std::to_string(type.components()) + "\n");
                }
            } else {
                Logger::err("Tried to create a runtime uniform variable of an unsupported type");
            }
        }
    }
    void RuntimeUniform::update(void* mapedBuffer)
    {
        std::variant<std::monostate, std::vector<float>, std::vector<int32_t>, std::vector<uint32_t>, bool> value;
        if (shmKey != -1) {
            int   shmId  = shmget(shmKey, size, 0444); // read-only
            void* shmPtr = shmId != -1 ? shmat(shmId, nullptr, SHM_RDONLY) : (void*) -1;
            if (shmPtr != (void*) -1) {
                if (type.is_floating_point()) {
                    float* raw_ptr = static_cast<float*>(shmPtr);
                    value = std::vector<float>(raw_ptr, raw_ptr + type.components());
                } else if (type.is_boolean()) {
                    bool* raw_ptr = static_cast<bool*>(shmPtr);

                    // convert to a uint32_t vector, that's how the reshade uniform code understands booleans
                    std::vector<uint32_t> bools_as_uint;
                    for(size_t i = 0; i < type.components(); ++i) {
                        bools_as_uint.push_back(static_cast<uint32_t>(raw_ptr[i]));
                    }
                    value = bools_as_uint;
                } else if (type.is_numeric()) {
                    if (type.is_signed()) {
                        int32_t* raw_ptr = static_cast<int32_t*>(shmPtr);
                        value = std::vector<int32_t>(raw_ptr, raw_ptr + type.components());
                    } else {
                        uint32_t* raw_ptr = static_cast<uint32_t*>(shmPtr);
                        value = std::vector<uint32_t>(raw_ptr, raw_ptr + type.components());
                    }
                }
                shmdt(shmPtr);
            }
        }
        if (std::holds_alternative<std::monostate>(value)) {
            value = defaultValue;
        }
        if (std::holds_alternative<std::vector<float>>(value)) {
            std::vector<float>& vec = std::get<std::vector<float>>(value);
            std::memcpy((uint8_t*) mapedBuffer + offset, vec.data(), vec.size() * sizeof(float));
        } else if (std::holds_alternative<std::vector<int32_t>>(value)) {
            std::vector<int32_t>& vec = std::get<std::vector<int32_t>>(value);
            std::memcpy((uint8_t*) mapedBuffer + offset, vec.data(), vec.size() * sizeof(int32_t));
        } else if (std::holds_alternative<std::vector<uint32_t>>(value)) {
            std::vector<uint32_t>& vec = std::get<std::vector<uint32_t>>(value);
            std::memcpy((uint8_t*) mapedBuffer + offset, vec.data(), vec.size() * sizeof(uint32_t));
        }
    }
    RuntimeUniform::~RuntimeUniform()
    {
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    StaticUniform::StaticUniform(reshadefx::effect::uniform uniformInfo, Config* pConfig)
    {
        setTarget(uniformInfo);
        data   = std::vector<uint8_t>(size, 0);

        const reshadefx::type& type        = uniformInfo.type;
        const uint32_t         components  = type.components();
        const uint32_t         arrayLength = type.is_bounded_array() ? std::max<uint32_t>(type.array_length, 1u) : 1u;

        // the values as 32 bit words, components() per array element
        std::vector<uint32_t> values(components * arrayLength, 0);
        if (uniformInfo.has_initializer_value)
        {
            for (uint32_t a = 0; a < arrayLength; a++)
            {
                const reshadefx::constant& value =
                    type.is_array() ? (a < uniformInfo.initializer_value.array_data.size() ? uniformInfo.initializer_value.array_data[a]
                                                                                           : reshadefx::constant())
                                    : uniformInfo.initializer_value;
                for (uint32_t c = 0; c < components && c < 16; c++)
                {
                    values[a * components + c] = value.as_uint[c];
                }
            }
        }

        // the config can set scalars and vectors: name = 1.0 or name = 0.5,0.5,1.0
        const std::string configValue = pConfig ? pConfig->getOption<std::string>(uniformInfo.name) : std::string();
        if (!configValue.empty() && !type.is_array() && !type.is_matrix())
        {
            std::stringstream stream(configValue);
            stream.imbue(std::locale::classic());
            std::string item;
            for (uint32_t c = 0; c < components && std::getline(stream, item, ','); c++)
            {
                std::stringstream itemStream(item);
                itemStream.imbue(std::locale::classic());
                if (type.is_floating_point())
                {
                    float f = 0.0f;
                    itemStream >> f;
                    std::memcpy(&values[c], &f, sizeof(f));
                }
                else if (type.is_boolean())
                {
                    std::string lower = item;
                    lower = lowerCase(lower);
                    lower.erase(0, lower.find_first_not_of(" \t"));
                    lower.erase(lower.find_last_not_of(" \t") + 1);
                    values[c] = (lower == "true" || lower == "1" || lower == "on" || lower == "yes") ? 1 : 0;
                }
                else
                {
                    int64_t i = 0;
                    itemStream >> i;
                    values[c] = static_cast<uint32_t>(i);
                }
            }
        }

        // same layout as ReShade: rows of matrices and elements of arrays are 16 byte aligned
        auto write = [&](size_t byteOffset, uint32_t value) {
            if (byteOffset + sizeof(uint32_t) <= data.size())
            {
                std::memcpy(data.data() + byteOffset, &value, sizeof(uint32_t));
            }
        };
        for (uint32_t a = 0; a < arrayLength; a++)
        {
            if (type.is_matrix())
            {
                for (uint32_t row = 0; row < type.rows; row++)
                    for (uint32_t col = 0; col < type.cols; col++)
                        write((a * type.rows * 4 + row * 4 + col) * 4, values[a * components + row * type.cols + col]);
            }
            else if (arrayLength > 1)
            {
                for (uint32_t c = 0; c < components; c++)
                    write((a * 4 + c) * 4, values[a * components + c]);
            }
            else
            {
                for (uint32_t c = 0; c < components; c++)
                    write(c * 4, values[c]);
            }
        }
    }

    void StaticUniform::update(void* mapedBuffer)
    {
        std::memcpy((uint8_t*) mapedBuffer + offset, data.data(), data.size());
    }

    StaticUniform::~StaticUniform()
    {
    }
} // namespace vkPost
