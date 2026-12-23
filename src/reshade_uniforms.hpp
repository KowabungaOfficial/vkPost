#ifndef RESHADE_UNIFORMS_HPP_INCLUDED
#define RESHADE_UNIFORMS_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <chrono>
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
        virtual ~ReshadeUniform(){};

    protected:
        uint32_t offset;
        uint32_t size;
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
        int32_t count = 0;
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
        float max             = 0.0f;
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
        int max = 0;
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
        virtual ~DepthUniform();
    };

    class RuntimeUniform : public ReshadeUniform
    {
    public:
        RuntimeUniform(reshadefx::effect::uniform uniformInfo);
        void virtual update(void* mapedBuffer) override;
        virtual ~RuntimeUniform();

    private:
        reshadefx::type type;
        std::variant<std::monostate, std::vector<float>, std::vector<int32_t>, std::vector<uint32_t>, bool> defaultValue;
        std::string pathname;
        int projId;
        key_t shmKey;
    };
} // namespace vkPost

#endif // RESHADE_UNIFORMS_HPP_INCLUDED
