#ifndef RESHADE_UNIFORMS_HPP_INCLUDED
#define RESHADE_UNIFORMS_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <variant>

#include "vulkan_include.hpp"
#include "config.hpp"

#include "reshade/effect_module.hpp"

namespace vkPost
{
    void enumerateReshadeUniforms(reshadefx::effect::effect_module module);

    class ReshadeUniform
    {
    public:
        void virtual update(void* mapedBuffer) = 0;
        // whether the shader's DEPTH texture is the game's depth buffer
        virtual void setDepthReady(bool /*ready*/) {}
        virtual ~ReshadeUniform(){};

    protected:
        void setTarget(const reshadefx::effect::uniform& uniformInfo)
        {
            offset = uniformInfo.offset;
            size   = uniformInfo.size;
            type   = uniformInfo.type;
        }
        // writes the values as what the shader declares the uniform as, and no more of them than it has room for
        // (a float for the frame count, one float for a mouse position)
        template<typename T>
        void write(void* buffer, std::initializer_list<T> values) const
        {
            uint32_t at = 0;
            for (const T value : values)
            {
                if ((at + 1) * sizeof(uint32_t) > size || at >= type.components())
                    return;
                uint32_t bits;
                if (type.is_floating_point())
                {
                    const float f = static_cast<float>(value);
                    std::memcpy(&bits, &f, sizeof(bits));
                }
                else if (type.is_boolean())
                    bits = value != T(0) ? 1 : 0;
                else
                    bits = static_cast<uint32_t>(static_cast<int64_t>(value));
                std::memcpy(static_cast<uint8_t*>(buffer) + offset + at * sizeof(uint32_t), &bits, sizeof(bits));
                at++;
            }
        }

        uint32_t        offset = 0;
        uint32_t        size   = 0;
        reshadefx::type type   = {};
    };

    // pConfig: uniforms without a source annotation can be set in the config under their name
    std::vector<std::shared_ptr<ReshadeUniform>> createReshadeUniforms(reshadefx::effect::effect_module module, Config* pConfig);

    // value of the "source" annotation of a uniform, empty if it has none
    std::string getUniformSource(const reshadefx::effect::uniform& uniformInfo);

    // A uniform without a source annotation. ReShade 5+ keeps uniforms without an initializer (and arrays) in the
    // uniform buffer instead of making them specialization constants. Filled from the config or the initializer.
    class StaticUniform : public ReshadeUniform
    {
    public:
        StaticUniform(reshadefx::effect::uniform uniformInfo, Config* pConfig);
        void virtual update(void* mapedBuffer) override;
        virtual ~StaticUniform();

    private:
        std::vector<uint8_t> data;
    };

    class FrameTimeUniform : public ReshadeUniform
    {
    public:
        FrameTimeUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~FrameTimeUniform();

    private:
        std::chrono::time_point<std::chrono::high_resolution_clock> lastFrame;
    };

    class FrameCountUniform : public ReshadeUniform
    {
    public:
        FrameCountUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~FrameCountUniform();

    private:
        uint32_t count = 0;
    };

    class DateUniform : public ReshadeUniform
    {
    public:
        DateUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~DateUniform();
    };

    class TimerUniform : public ReshadeUniform
    {
    public:
        TimerUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~TimerUniform();

    private:
        std::chrono::time_point<std::chrono::high_resolution_clock> start;
        uint32_t                                                    frames = 0;
    };

    class PingPongUniform : public ReshadeUniform
    {
    public:
        PingPongUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~PingPongUniform();

    private:
        std::chrono::time_point<std::chrono::high_resolution_clock> lastFrame;

        float min             = 0.0f;
        float max             = 1.0f;
        float stepMin         = 0.0f;
        float stepMax         = 0.0f;
        float smoothing       = 0.0f;
        float currentValue[2] = {0.0f, 1.0f};
    };

    class RandomUniform : public ReshadeUniform
    {
    public:
        RandomUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~RandomUniform();

    private:
        int max = RAND_MAX;
        int min = 0;
    };

    class KeyUniform : public ReshadeUniform
    {
    public:
        KeyUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~KeyUniform();
    };

    class MouseButtonUniform : public ReshadeUniform
    {
    public:
        MouseButtonUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~MouseButtonUniform();
    };

    class MousePointUniform : public ReshadeUniform
    {
    public:
        MousePointUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~MousePointUniform();
    };

    class MouseDeltaUniform : public ReshadeUniform
    {
    public:
        MouseDeltaUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~MouseDeltaUniform();
    };

    class DepthUniform : public ReshadeUniform
    {
    public:
        DepthUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        void setDepthReady(bool isReady) override { ready = isReady; }
        virtual ~DepthUniform();

    private:
        bool ready = false;
    };

    class RuntimeUniform : public ReshadeUniform
    {
    public:
        RuntimeUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~RuntimeUniform();

    private:
        std::variant<std::monostate, std::vector<float>, std::vector<int32_t>, std::vector<uint32_t>, bool> defaultValue;
        std::string pathname;
        int projId;
        key_t shmKey;
    };
} // namespace vkPost

#endif // RESHADE_UNIFORMS_HPP_INCLUDED
