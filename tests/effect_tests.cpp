// Runs the built-in effects of the Vulkan layer on images in the formats of SDR and HDR swapchains (scRGB float and
// HDR10) on the machine's Vulkan device (lavapipe in CI), and checks the pixels they write: settings that change
// nothing keep the image, highlights above 1.0 aren't clipped, colors outside of BT.709 stay, anti-aliasing smooths HDR
// edges without overshooting, and the effects work as intended.
//
// usage: vkpost-effect-tests [effect...]

// the loader's functions, before the layer's headers declare Vulkan without prototypes
#include <vulkan/vulkan.h>

#include "number_text.hpp"
#include "test_locale.hpp"
#include "config.hpp"
#include "effect_cas.hpp"
#include "effect_color.hpp"
#include "effect_deband.hpp"
#include "effect_dls.hpp"
#include "effect_fxaa.hpp"
#include "effect_grain.hpp"
#include "effect_lut.hpp"
#include "effect_rcas.hpp"
#include "effect_smaa.hpp"
#include "effect_upscale.hpp"
#include "effect_vignette.hpp"
#include "effect_reshade.hpp"
#include "reshade_common.hpp"
#include "effect_simple.hpp"
#include "effect_params.hpp"
#include "settings.hpp"
#include "shader_sources.hpp"
#include "format.hpp"
#include "command_buffer.hpp"
#include "logical_device.hpp"
#include "vkdispatch.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <chrono>
#include <thread>
#include <vector>

#include <unistd.h>

using namespace vkPost;

namespace
{
    int passed = 0;
    int failed = 0;

    void check(bool ok, const std::string& name, const std::string& detail = "")
    {
        if (ok)
        {
            passed++;
            // VKPOST_TEST_VERBOSE=1: the numbers of the checks that pass too
            static const bool verbose = std::getenv("VKPOST_TEST_VERBOSE") != nullptr;
            if (verbose)
                std::printf("ok    %s%s%s\n", name.c_str(), detail.empty() ? "" : ": ", detail.c_str());
        }
        else
        {
            failed++;
            std::printf("FAIL  %s%s%s\n", name.c_str(), detail.empty() ? "" : ": ", detail.c_str());
        }
    }

#define VK(call)                                                                                                                   \
    do                                                                                                                             \
    {                                                                                                                              \
        VkResult result_ = (call);                                                                                                 \
        if (result_ != VK_SUCCESS)                                                                                                 \
        {                                                                                                                          \
            std::printf("%s failed: %d\n", #call, result_);                                                                        \
            std::exit(2);                                                                                                          \
        }                                                                                                                          \
    } while (0)

    struct Color
    {
        float r, g, b;
        bool  operator==(const Color& o) const { return r == o.r && g == o.g && b == o.b; }
        bool  operator!=(const Color& o) const { return !(*this == o); }
    };

    uint16_t floatToHalf(float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        const uint32_t sign     = (bits >> 16) & 0x8000;
        const int32_t  exponent = int32_t((bits >> 23) & 0xFF) - 127 + 15;
        uint32_t       mantissa = bits & 0x7FFFFF;
        if (exponent <= 0)
            return static_cast<uint16_t>(sign); // tiny values are 0 here
        if (exponent >= 31)
            return static_cast<uint16_t>(sign | 0x7BFF);
        // round to nearest
        mantissa += 0x1000;
        if (mantissa & 0x800000)
            return static_cast<uint16_t>(sign | ((exponent + 1) << 10));
        return static_cast<uint16_t>(sign | (exponent << 10) | (mantissa >> 13));
    }

    float halfToFloat(uint16_t half)
    {
        const uint32_t sign     = (half & 0x8000u) << 16;
        const uint32_t exponent = (half >> 10) & 0x1F;
        const uint32_t mantissa = half & 0x3FF;
        uint32_t       bits;
        if (exponent == 0)
        {
            const float value = std::ldexp(static_cast<float>(mantissa), -24);
            return sign ? -value : value;
        }
        if (exponent == 31)
            bits = sign | 0x7F800000 | (mantissa << 13);
        else
            bits = sign | ((exponent - 15 + 127) << 23) | (mantissa << 13);
        float value;
        std::memcpy(&value, &bits, 4);
        return value;
    }

    // the formats of the tested swapchains
    struct Format
    {
        VkFormat    format;
        const char* name;
        size_t      texelSize;
        bool        hdr;    // values above 1.0 (scRGB)
        float       step;   // the smallest step of a channel, for tolerances
    };
    const Format scrgb  = {VK_FORMAT_R16G16B16A16_SFLOAT, "scRGB", 8, true, 0.0f};
    const Format hdr10  = {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "HDR10", 4, false, 1.0f / 1023.0f};
    const Format sdr    = {VK_FORMAT_R8G8B8A8_UNORM, "SDR", 4, false, 1.0f / 255.0f};

    void encode(const Format& format, const Color& c, uint8_t* out)
    {
        if (format.format == VK_FORMAT_R16G16B16A16_SFLOAT)
        {
            uint16_t texel[4] = {floatToHalf(c.r), floatToHalf(c.g), floatToHalf(c.b), floatToHalf(1.0f)};
            std::memcpy(out, texel, 8);
        }
        else if (format.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32)
        {
            auto     q     = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 1023.0f)); };
            uint32_t texel = q(c.r) | (q(c.g) << 10) | (q(c.b) << 20) | (3u << 30);
            std::memcpy(out, &texel, 4);
        }
        else
        {
            auto q = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            out[0] = q(c.r);
            out[1] = q(c.g);
            out[2] = q(c.b);
            out[3] = 255;
        }
    }

    Color decode(const Format& format, const uint8_t* in)
    {
        if (format.format == VK_FORMAT_R16G16B16A16_SFLOAT)
        {
            uint16_t texel[4];
            std::memcpy(texel, in, 8);
            return {halfToFloat(texel[0]), halfToFloat(texel[1]), halfToFloat(texel[2])};
        }
        if (format.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32)
        {
            uint32_t texel;
            std::memcpy(&texel, in, 4);
            return {(texel & 1023) / 1023.0f, ((texel >> 10) & 1023) / 1023.0f, ((texel >> 20) & 1023) / 1023.0f};
        }
        return {in[0] / 255.0f, in[1] / 255.0f, in[2] / 255.0f};
    }

    constexpr uint32_t size = 64;
    using Image             = std::vector<Color>; // size x size, row by row

    Image flat(Color c)
    {
        return Image(size * size, c);
    }

    // a staircase edge between a dark and a bright side, as a rasterized polygon edge looks
    Image edge(Color dark, Color bright)
    {
        Image image(size * size);
        for (uint32_t y = 0; y < size; y++)
            for (uint32_t x = 0; x < size; x++)
                image[y * size + x] = (x * 2 + y / 3 > size + 8) ? bright : dark;
        return image;
    }

    struct Gpu
    {
        VkInstance       instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkDevice         device   = VK_NULL_HANDLE;
        VkQueue          queue    = VK_NULL_HANDLE;
        uint32_t         family   = 0;
        LogicalDevice    logical  = {};

        Gpu()
        {
            VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
            app.pApplicationName  = "vkpost-effect-tests";
            app.apiVersion        = VK_API_VERSION_1_2; // image format lists, which the layer uses, are core
            // the surface extension: the swapchain extension needs it
            const char*          instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME};
            VkInstanceCreateInfo instanceInfo         = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
            instanceInfo.pApplicationInfo             = &app;
            instanceInfo.enabledExtensionCount        = 1;
            instanceInfo.ppEnabledExtensionNames      = instanceExtensions;
            uint32_t count = 0;
            // 77: skipped (meson), for machines without Vulkan
            if (vkCreateInstance(&instanceInfo, nullptr, &instance) != VK_SUCCESS || vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS
                || count == 0)
            {
                std::printf("no Vulkan device, skipped\n");
                std::exit(77);
            }
            std::vector<VkPhysicalDevice> devices(count);
            VK(vkEnumeratePhysicalDevices(instance, &count, devices.data()));
            physical = devices[0];
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(physical, &properties);
            std::printf("device: %s\n", properties.deviceName);

            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
            for (uint32_t i = 0; i < familyCount; i++)
            {
                if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
                {
                    family = i;
                    break;
                }
            }

            // what the layer enables in a game's device, and the swapchain extension for the present layout effects use
            VkPhysicalDeviceFeatures supported;
            vkGetPhysicalDeviceFeatures(physical, &supported);
            VkPhysicalDeviceFeatures features          = {};
            features.shaderImageGatherExtended         = supported.shaderImageGatherExtended;
            features.shaderStorageImageExtendedFormats = supported.shaderStorageImageExtendedFormats;
            const float             priority           = 1.0f;
            VkDeviceQueueCreateInfo queueInfo          = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            queueInfo.queueFamilyIndex                 = family;
            queueInfo.queueCount                       = 1;
            queueInfo.pQueuePriorities                 = &priority;
            const char*        extensions[]            = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
            VkDeviceCreateInfo deviceInfo              = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
            deviceInfo.queueCreateInfoCount            = 1;
            deviceInfo.pQueueCreateInfos               = &queueInfo;
            deviceInfo.enabledExtensionCount           = 1;
            deviceInfo.ppEnabledExtensionNames         = extensions;
            deviceInfo.pEnabledFeatures                = &features;
            VK(vkCreateDevice(physical, &deviceInfo, nullptr, &device));
            vkGetDeviceQueue(device, family, 0, &queue);

            fillDispatchTableInstance(instance, vkGetInstanceProcAddr, &logical.vki);
            fillDispatchTableDevice(device, vkGetDeviceProcAddr, &logical.vkd);
            logical.instance                    = instance;
            logical.device                      = device;
            logical.physicalDevice              = physical;
            logical.queue                       = queue;
            logical.uploadQueue                 = queue;
            logical.queueFamilyIndex            = family;
            logical.supportsMutableFormat       = false;
            logical.storageImageExtendedFormats = features.shaderStorageImageExtendedFormats;
            VkCommandPoolCreateInfo poolInfo    = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            poolInfo.queueFamilyIndex           = family;
            VK(vkCreateCommandPool(device, &poolInfo, nullptr, &logical.commandPool));
        }

        ~Gpu()
        {
            vkDeviceWaitIdle(device);
            vkDestroyCommandPool(device, logical.commandPool, nullptr);
            vkDestroyDevice(device, nullptr);
            vkDestroyInstance(instance, nullptr);
        }

        uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags)
        {
            VkPhysicalDeviceMemoryProperties memory;
            vkGetPhysicalDeviceMemoryProperties(physical, &memory);
            for (uint32_t i = 0; i < memory.memoryTypeCount; i++)
                if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags)
                    return i;
            std::printf("no memory type\n");
            std::exit(2);
        }

        struct Buffer
        {
            VkBuffer       buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            void*          data   = nullptr;
        };
        Buffer createBuffer(VkDeviceSize bytes, VkBufferUsageFlags usage)
        {
            Buffer             b;
            VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size               = bytes;
            info.usage              = usage;
            VK(vkCreateBuffer(device, &info, nullptr, &b.buffer));
            VkMemoryRequirements requirements;
            vkGetBufferMemoryRequirements(device, b.buffer, &requirements);
            VkMemoryAllocateInfo allocate = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize       = requirements.size;
            allocate.memoryTypeIndex =
                memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VK(vkAllocateMemory(device, &allocate, nullptr, &b.memory));
            VK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
            VK(vkMapMemory(device, b.memory, 0, bytes, 0, &b.data));
            return b;
        }
        void destroy(Buffer& b)
        {
            vkDestroyBuffer(device, b.buffer, nullptr);
            vkFreeMemory(device, b.memory, nullptr);
        }

        struct GpuImage
        {
            VkImage        image  = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
        };
        GpuImage createImage(VkFormat format)
        {
            GpuImage          img;
            VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            info.imageType         = VK_IMAGE_TYPE_2D;
            info.format            = format;
            info.extent            = {size, size, 1};
            info.mipLevels         = 1;
            info.arrayLayers       = 1;
            info.samples           = VK_SAMPLE_COUNT_1_BIT;
            info.tiling            = VK_IMAGE_TILING_OPTIMAL;
            info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                         | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            VK(vkCreateImage(device, &info, nullptr, &img.image));
            VkMemoryRequirements requirements;
            vkGetImageMemoryRequirements(device, img.image, &requirements);
            VkMemoryAllocateInfo allocate = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize       = requirements.size;
            allocate.memoryTypeIndex      = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VK(vkAllocateMemory(device, &allocate, nullptr, &img.memory));
            VK(vkBindImageMemory(device, img.image, img.memory, 0));
            return img;
        }
        void destroy(GpuImage& img)
        {
            vkDestroyImage(device, img.image, nullptr);
            vkFreeMemory(device, img.memory, nullptr);
        }

        void barrier(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to)
        {
            VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask        = VK_ACCESS_MEMORY_WRITE_BIT;
            b.dstAccessMask        = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            b.oldLayout            = from;
            b.newLayout            = to;
            b.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            b.image                = image;
            b.subresourceRange     = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        }

        void submit(const std::function<void(VkCommandBuffer)>& record)
        {
            VkCommandBuffer          cb    = allocateCommandBuffer(&logical, 1)[0];
            VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            VK(vkBeginCommandBuffer(cb, &begin));
            record(cb);
            VK(vkEndCommandBuffer(cb));
            VkSubmitInfo submitInfo       = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submitInfo.commandBufferCount = 1;
            submitInfo.pCommandBuffers    = &cb;
            VK(vkQueueSubmit(queue, 1, &submitInfo, VK_NULL_HANDLE));
            VK(vkQueueWaitIdle(queue));
            vkFreeCommandBuffers(device, logical.commandPool, 1, &cb);
        }

        using Factory = std::function<std::unique_ptr<Effect>(LogicalDevice*, VkFormat, VkExtent2D, std::vector<VkImage>, std::vector<VkImage>, Config*)>;

        // the effect's output for the input image; the effect reads its settings from config
        Image run(const Factory& factory, const Format& format, const Image& input, Config* config)
        {
            return runFrames(factory, format, input, config, 1)[0];
        }

        // the outputs of frames frames in a row
        std::vector<Image> runFrames(const Factory& factory, const Format& format, const Image& input, Config* config, int frames)
        {
            return runSequence(factory, format, std::vector<Image>(frames, input), config);
        }

        // the outputs of one frame for each input, in a row (temporal effects)
        // pausesMs: how long to wait before each frame (a game that stopped presenting, effects turned off)
        std::vector<Image> runSequence(const Factory&               factory,
                                       const Format&                format,
                                       const std::vector<Image>&    inputs,
                                       Config*                      config,
                                       const std::vector<uint32_t>& pausesMs = {})
        {
            const VkDeviceSize bytes  = size * size * format.texelSize;
            Buffer             upload = createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            Buffer             read   = createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

            GpuImage in  = createImage(format.format);
            GpuImage out = createImage(format.format);

            VkBufferImageCopy copy = {};
            copy.imageSubresource  = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent       = {size, size, 1};
            auto uploadInput       = [&](const Image& input, VkImageLayout from) {
                for (uint32_t i = 0; i < size * size; i++)
                    encode(format, input[i], static_cast<uint8_t*>(upload.data) + i * format.texelSize);
                submit([&](VkCommandBuffer cb) {
                    barrier(cb, in.image, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                    vkCmdCopyBufferToImage(cb, upload.buffer, in.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                    barrier(cb, in.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                });
            };
            uploadInput(inputs[0], VK_IMAGE_LAYOUT_UNDEFINED);

            std::vector<Image> results;
            {
                std::unique_ptr<Effect> effect = factory(&logical, format.format, {size, size}, {in.image}, {out.image}, config);
                for (size_t frame = 0; frame < inputs.size(); frame++)
                {
                    if (frame > 0 && &inputs[frame] != &inputs[frame - 1] && inputs[frame] != inputs[frame - 1])
                        uploadInput(inputs[frame], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                    if (frame < pausesMs.size() && pausesMs[frame])
                        std::this_thread::sleep_for(std::chrono::milliseconds(pausesMs[frame]));
                    // as the layer does before every frame
                    effect->updateEffect(0);
                    if (effect->needsSetup())
                        submit([&](VkCommandBuffer cb) { effect->recordSetup(0, cb); });
                    submit([&](VkCommandBuffer cb) {
                        effect->applyEffect(0, cb);
                        barrier(cb, out.image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                        vkCmdCopyImageToBuffer(cb, out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, read.buffer, 1, &copy);
                    });
                    Image result;
                    for (uint32_t i = 0; i < size * size; i++)
                        result.push_back(decode(format, static_cast<const uint8_t*>(read.data) + i * format.texelSize));
                    results.push_back(result);
                }
            }
            destroy(in);
            destroy(out);
            destroy(upload);
            destroy(read);
            return results;
        }
    };

    // the config of one run: only the given settings
    std::unique_ptr<Config> configWith(const std::string& settings)
    {
        setenv("VKPOST_CONFIG", settings.c_str(), 1);
        auto config = std::make_unique<Config>();
        unsetenv("VKPOST_CONFIG");
        return config;
    }

    // a built-in effect of one fragment shader; encoding -1: from the format (float scRGB, else SDR)
    Gpu::Factory fragmentFactory(const std::vector<uint32_t>& code, SpecConstants (*constants)(Config*, int), int encoding = -1)
    {
        return [&code, constants, encoding](LogicalDevice* d, VkFormat f, VkExtent2D e, std::vector<VkImage> i, std::vector<VkImage> o, Config* c) {
            const int used = encoding >= 0 ? encoding : (isFloatFormat(f) ? 1 : 0);
            return std::unique_ptr<Effect>(new FragmentEffect(d, f, e, i, o, c, code, constants(c, used)));
        };
    }

    // a built-in effect written in ReShade FX (taa, cmaa2), with the color space of the format's swapchains
    Gpu::Factory reshadeFactory(const std::string& name, VkColorSpaceKHR hdr10 = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
    {
        return [name, hdr10](LogicalDevice* d, VkFormat f, VkExtent2D e, std::vector<VkImage> i, std::vector<VkImage> o, Config* c) {
            const VkColorSpaceKHR space = isFloatFormat(f) ? VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT : hdr10;
            return std::unique_ptr<Effect>(new ReshadeEffect(d, f, e, i, o, c, name, space));
        };
    }

    // several effects in a row, with images between them: made(input, output, the game's image) for each of them
    class Chain : public Effect
    {
    public:
        using Make = std::function<std::unique_ptr<Effect>(std::vector<VkImage>, std::vector<VkImage>, std::vector<VkImage>)>;
        Chain(Gpu& gpu, VkFormat format, std::vector<VkImage> input, std::vector<VkImage> output, const std::vector<Make>& makes) : gpu(gpu)
        {
            for (size_t i = 0; i < makes.size(); i++)
            {
                const std::vector<VkImage> in = i == 0 ? input : std::vector<VkImage>{between.back().image};
                if (i + 1 < makes.size())
                    between.push_back(gpu.createImage(format));
                effects.push_back(makes[i](in, i + 1 < makes.size() ? std::vector<VkImage>{between.back().image} : output, input));
            }
        }
        ~Chain()
        {
            effects.clear();
            for (auto& image : between)
                gpu.destroy(image);
        }
        void applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override
        {
            for (auto& effect : effects)
                effect->applyEffect(imageIndex, commandBuffer);
        }
        void updateEffect(uint32_t imageIndex) override
        {
            for (auto& effect : effects)
                effect->updateEffect(imageIndex);
        }

    private:
        Gpu&                                 gpu;
        std::vector<Gpu::GpuImage>           between;
        std::vector<std::unique_ptr<Effect>> effects;
    };

    template<class T> Gpu::Factory factory()
    {
        return [](LogicalDevice* d, VkFormat f, VkExtent2D e, std::vector<VkImage> i, std::vector<VkImage> o, Config* c) {
            return std::unique_ptr<Effect>(new T(d, f, e, i, o, c));
        };
    }

    bool finite(const Image& image)
    {
        return std::all_of(image.begin(), image.end(), [](const Color& c) { return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b); });
    }

    float maxDifference(const Image& a, const Image& b, bool relative)
    {
        float worst = 0.0f;
        for (size_t i = 0; i < a.size(); i++)
        {
            const float pa[3] = {a[i].r, a[i].g, a[i].b};
            const float pb[3] = {b[i].r, b[i].g, b[i].b};
            for (int c = 0; c < 3; c++)
            {
                float d = std::fabs(pa[c] - pb[c]);
                if (relative)
                    d /= std::max(std::fabs(pa[c]), 0.05f);
                worst = std::max(worst, d);
            }
        }
        return worst;
    }

    std::string describe(const Color& c)
    {
        char text[96];
        std::snprintf(text, sizeof(text), "(%.4g, %.4g, %.4g)", c.r, c.g, c.b);
        return text;
    }

    struct Named
    {
        const char*  name;
        Gpu::Factory factory;
        std::string  settings; // that change nothing on a flat image
    };
} // namespace

int main(int argc, char** argv)
{
    // only the settings of each run, no config files
    char dir[] = "/tmp/vkpost-effect-tests-XXXXXX";
    if (!mkdtemp(dir))
        return 2;
    const std::string work = dir;
    setenv("XDG_CONFIG_HOME", work.c_str(), 1);
    setenv("XDG_CACHE_HOME", work.c_str(), 1);
    std::ofstream(work + "/empty.conf").close();
    setenv("VKPOST_CONFIG_FILE", (work + "/empty.conf").c_str(), 1);
    setenv("VKPOST_LOG_LEVEL", "warn", 1);

    // LUTs: one that changes nothing and one that inverts the colors
    {
        std::ofstream identity(work + "/identity.cube");
        identity.imbue(std::locale::classic());
        identity << "LUT_3D_SIZE 17\n";
        for (int b = 0; b < 17; b++)
            for (int g = 0; g < 17; g++)
                for (int r = 0; r < 17; r++)
                    identity << r / 16.0 << " " << g / 16.0 << " " << b / 16.0 << "\n";
        std::ofstream invert(work + "/invert.cube");
        invert.imbue(std::locale::classic());
        invert << "LUT_3D_SIZE 2\n";
        for (int b = 0; b < 2; b++)
            for (int g = 0; g < 2; g++)
                for (int r = 0; r < 2; r++)
                {
                    invert << 1 - r << " " << 1 - g << " " << 1 - b << "\n";
                }
        // everything to 0.5, which is between two steps of 8 bits (127.5); and to 0
        std::ofstream half(work + "/half.cube");
        half.imbue(std::locale::classic());
        half << "LUT_3D_SIZE 2\n";
        for (int i = 0; i < 8; i++)
            half << "0.5 0.5 0.5\n";
        std::ofstream black(work + "/black.cube");
        black.imbue(std::locale::classic());
        black << "LUT_3D_SIZE 2\n";
        for (int i = 0; i < 8; i++)
            black << "0 0 0\n";
        // red = red * green, blue = blue: tetrahedral and trilinear interpolation differ in the cell
        std::ofstream product(work + "/product.cube");
        product.imbue(std::locale::classic());
        product << "LUT_3D_SIZE 2\n";
        for (int b = 0; b < 2; b++)
            for (int g = 0; g < 2; g++)
                for (int r = 0; r < 2; r++)
                    product << r * g << " 0 " << b << "\n";
    }

    const std::vector<Named> effects = {
        {"cas", factory<CasEffect>(), "casSharpness=0.8"},
        {"dls", factory<DlsEffect>(), "dlsSharpness=0.8"},
        {"fxaa", factory<FxaaEffect>(), ""},
        {"smaa", factory<SmaaEffect>(), ""},
        {"deband", factory<DebandEffect>(), ""},
        {"color", factory<ColorEffect>(), ""},
        {"lut", factory<LutEffect>(), "lutFile=" + work + "/identity.cube"},
        {"rcas", factory<RcasEffect>(), "rcasSharpness=1"},
        {"vignette", factory<VignetteEffect>(), "vignetteStrength=0"},
        {"grain", factory<GrainEffect>(), "grainIntensity=0"},
        {"colorblind", fragmentFactory(colorblind_frag, colorblindConstants), "colorblindStrength=0"},
        {"hdrtonemap", fragmentFactory(hdrtonemap_frag, hdrToneMapConstants), "hdrPeakBrightness=10000"},
        {"nis", fragmentFactory(nis_frag, nisConstants), "nisSharpness=1"},
        {"taa", reshadeFactory("taa"), ""},
        {"cmaa2", reshadeFactory("cmaa2"), ""},
        {"hud", reshadeFactory("hud"), ""},
        {"oled", reshadeFactory("oled"), ""},
    };
    auto effectNamed = [&](const char* name) -> const Named& {
        return *std::find_if(effects.begin(), effects.end(), [&](const Named& e) { return std::strcmp(e.name, name) == 0; });
    };
    auto selected = [&](const char* name) {
        if (argc < 2)
            return true;
        for (int i = 1; i < argc; i++)
            if (std::strcmp(argv[i], name) == 0)
                return true;
        return false;
    };

    Gpu gpu;

    // ---- every effect keeps a flat image as it is, in every format; HDR highlights and colors outside BT.709 stay
    struct Case
    {
        const Format* format;
        Color         color;
        const char*   what;
    };
    const std::vector<Case> flats = {
        {&sdr, {0.25f, 0.5f, 0.75f}, "color"},
        {&hdr10, {0.58f, 0.58f, 0.58f}, "gray of 200 nits"},
        {&hdr10, {0.75f, 0.4f, 0.3f}, "highlight"},
        {&scrgb, {0.25f, 0.25f, 0.25f}, "gray of 20 nits"},
        {&scrgb, {12.5f, 12.5f, 12.5f}, "gray of 1000 nits"},
        {&scrgb, {6.0f, 1.0f, 0.5f}, "saturated highlight"},
        {&scrgb, {-0.03f, 0.5f, 0.2f}, "green outside of BT.709"},
    };
    for (const auto& effect : effects)
    {
        if (!selected(effect.name))
            continue;
        for (const auto& flatCase : flats)
        {
            const std::string name   = std::string(effect.name) + " " + flatCase.format->name + " flat " + flatCase.what;
            auto              config = configWith(effect.settings);
            const Image       input  = flat(flatCase.color);
            const Image       output = gpu.run(effect.factory, *flatCase.format, input, config.get());
            const bool        hdr    = flatCase.format->hdr;
            // a step of the format (and the dither of deband), or 1% for float; deband dithers float images at the steps of
            // 10 bits of the HDR10 signal, a few % in the dark
            const bool  dithers   = std::strcmp(effect.name, "deband") == 0;
            const float tolerance = hdr ? (dithers ? 0.08f : 0.012f) : 2.5f * flatCase.format->step;
            const float diff      = maxDifference(input, output, hdr);
            check(finite(output) && diff <= tolerance, name,
                  "got " + describe(output[size * size / 2 + size / 2]) + " for " + describe(flatCase.color) + ", difference " + std::to_string(diff));
        }
    }

    // ---- anti-aliasing smooths an HDR edge and stays within its colors
    for (const auto& effect : effects)
    {
        if (std::strcmp(effect.name, "fxaa") != 0 && std::strcmp(effect.name, "smaa") != 0 && std::strcmp(effect.name, "cmaa2") != 0)
            continue;
        if (!selected(effect.name))
            continue;
        for (const Format* format : {&scrgb, &hdr10, &sdr})
        {
            const Color dark   = format->hdr ? Color{0.1f, 0.1f, 0.1f} : Color{0.1f, 0.1f, 0.1f};
            const Color bright = format->hdr ? Color{10.0f, 10.0f, 10.0f} : Color{0.9f, 0.9f, 0.9f};
            auto        config = configWith("smaaEdgeDetection=luma");
            const Image output = gpu.run(effect.factory, *format, edge(dark, bright), config.get());
            int         between = 0;
            bool        inside  = finite(output);
            for (const Color& c : output)
            {
                if (c.g > dark.g * 1.05f + format->step * 2 && c.g < bright.g * 0.95f - format->step * 2)
                    between++;
                inside = inside && c.g >= dark.g * 0.99f - format->step && c.g <= bright.g * 1.01f + format->step;
            }
            check(between >= 16 && inside, std::string(effect.name) + " " + format->name + " smooths an edge",
                  std::to_string(between) + " pixels between the sides" + (inside ? "" : ", values outside of the edge's colors"));
        }
    }

    // ---- sharpening changes an HDR edge, but doesn't clip it
    for (const char* name : {"cas", "dls", "rcas"})
    {
        if (!selected(name))
            continue;
        const auto& effect = effectNamed(name);
        auto        config = configWith(effect.settings);
        const Image input  = edge({0.5f, 0.5f, 0.5f}, {8.0f, 8.0f, 8.0f});
        const Image output = gpu.run(effect.factory, scrgb, input, config.get());
        float       highest = 0.0f;
        for (const Color& c : output)
            highest = std::max(highest, c.g);
        check(finite(output) && maxDifference(input, output, true) > 0.01f && highest > 7.9f,
              std::string(name) + " scRGB sharpens an edge, highlights stay", "highest value " + std::to_string(highest));
    }

    // ---- the color effect works on HDR: no saturation makes gray of about the same brightness, above 1.0
    if (selected("color"))
    {
        auto        config = configWith("colorSaturation=0");
        const Image output = gpu.run(effects[5].factory, scrgb, flat({6.0f, 1.0f, 0.5f}), config.get());
        const Color c      = output[0];
        check(finite(output) && std::fabs(c.r - c.g) < 0.02f * c.g && std::fabs(c.b - c.g) < 0.02f * c.g && c.g > 1.0f && c.g < 6.0f,
              "color scRGB saturation 0 is a bright gray", describe(c));
        auto        brighter = configWith("colorBrightness=0.05");
        const Image lifted   = gpu.run(effects[5].factory, scrgb, flat({12.5f, 12.5f, 12.5f}), brighter.get());
        check(lifted[0].g > 12.5f * 1.1f, "color scRGB brightness lifts highlights", describe(lifted[0]));
        auto        sdrConfig = configWith("colorSaturation=0");
        const Image gray      = gpu.run(effects[5].factory, sdr, flat({0.8f, 0.2f, 0.2f}), sdrConfig.get());
        check(std::fabs(gray[0].r - gray[0].g) < 2 * sdr.step, "color SDR saturation 0 is gray", describe(gray[0]));
    }

    // ---- a LUT inverts the HDR10 signal; for scRGB it works on the same signal
    if (selected("lut"))
    {
        auto        config = configWith("lutFile=" + work + "/invert.cube");
        const Image output = gpu.run(effects[6].factory, hdr10, flat({0.75f, 0.5f, 0.25f}), config.get());
        check(std::fabs(output[0].r - 0.25f) < 3 * hdr10.step && std::fabs(output[0].b - 0.75f) < 3 * hdr10.step, "lut HDR10 inverts the PQ signal",
              describe(output[0]));
        const Image fromScrgb = gpu.run(effects[6].factory, scrgb, flat({12.5f, 12.5f, 12.5f}), config.get());
        // 1000 nits is about 0.75 in PQ, inverted 0.25 is about 5.3 nits, 0.066 in scRGB
        check(finite(fromScrgb) && fromScrgb[0].g > 0.04f && fromScrgb[0].g < 0.1f, "lut scRGB works on the PQ signal", describe(fromScrgb[0]));
    }

    // ---- a LUT whose result falls between two steps is dithered to both (a smooth gradient instead of bands), black stays
    // black, and the interpolation in the shader is the one asked for
    if (selected("lut"))
    {
        for (const bool dither : {true, false})
        {
            auto        config = configWith("lutFile=" + work + "/half.cube" + (dither ? "" : ";lutDither=off"));
            const Image output = gpu.run(effects[6].factory, sdr, flat({0.3f, 0.6f, 0.9f}), config.get());
            double      sum = 0.0;
            float       lowest = 1.0f, highest = 0.0f;
            for (const Color& c : output)
            {
                sum += c.g;
                lowest  = std::min(lowest, c.g);
                highest = std::max(highest, c.g);
            }
            const double mean = sum / output.size();
            if (dither)
                check(std::fabs(mean - 0.5) < 0.15 * sdr.step && highest - lowest > 0.5f * sdr.step && highest - lowest < 2.5f * sdr.step,
                      "lut SDR dithers a result between two steps",
                      "mean " + std::to_string(mean * 255) + " of 255, " + std::to_string(lowest * 255) + " .. " + std::to_string(highest * 255));
            else
                check(highest == lowest, "lut SDR lutDither=off", std::to_string(lowest * 255) + " .. " + std::to_string(highest * 255));
        }
        auto        blackConfig = configWith("lutFile=" + work + "/black.cube");
        const Image blackOut    = gpu.run(effects[6].factory, sdr, flat({0.3f, 0.6f, 0.9f}), blackConfig.get());
        float       brightest   = 0.0f;
        for (const Color& c : blackOut)
            brightest = std::max({brightest, c.r, c.g, c.b});
        check(brightest == 0.0f, "lut SDR dithering keeps black", "brightest " + std::to_string(brightest * 255) + " of 255");

        // the input is 128/255 in red and green: red * green interpolated in the cell is about 0.5 tetrahedral, 0.25 trilinear
        const float f = 128.0f / 255.0f;
        for (const char* interpolation : {"tetrahedral", "trilinear"})
        {
            auto        config   = configWith("lutFile=" + work + "/product.cube;lutDither=off;lutInterpolation=" + interpolation);
            const Image output   = gpu.run(effects[6].factory, sdr, flat({f, f, 0.0f}), config.get());
            const float expected = std::strcmp(interpolation, "tetrahedral") == 0 ? f : f * f;
            check(std::fabs(output[0].r - expected) < 2 * sdr.step, std::string("lut SDR ") + interpolation + " interpolation",
                  "red " + std::to_string(output[0].r) + ", expected " + std::to_string(expected));
        }
    }

    // ---- rcas sharpens an SDR edge within 0 and 1
    for (const char* sharpener : {"rcas"})
    {
        if (!selected(sharpener))
            continue;
        auto        config = configWith(effectNamed(sharpener).settings);
        const Image input  = edge({0.2f, 0.2f, 0.2f}, {0.8f, 0.8f, 0.8f});
        const Image output = gpu.run(effectNamed(sharpener).factory, sdr, input, config.get());
        float       lowest = 1.0f, highest = 0.0f;
        for (const Color& c : output)
        {
            lowest  = std::min(lowest, c.g);
            highest = std::max(highest, c.g);
        }
        check(lowest < 0.19f && highest > 0.81f && lowest >= 0.0f && highest <= 1.0f, std::string(sharpener) + " SDR sharpens an edge",
              "range " + std::to_string(lowest) + " .. " + std::to_string(highest));
    }

    // ---- vignette: the center stays, the corners get darker, in HDR as much as in SDR
    if (selected("vignette"))
    {
        auto       config = configWith("vignetteStrength=0.5;vignetteRadius=0.3;vignetteSoftness=0.7");
        const auto center = size * (size / 2) + size / 2;
        const Image sdrOut = gpu.run(effectNamed("vignette").factory, sdr, flat({0.5f, 0.5f, 0.5f}), config.get());
        const float sdrCorner = sdrOut[0].g / 0.5f;
        check(std::fabs(sdrOut[center].g - 0.5f) < 2 * sdr.step && sdrCorner < 0.7f, "vignette SDR darkens the corners",
              "center " + describe(sdrOut[center]) + ", corner " + describe(sdrOut[0]));
        const Image hdrOut = gpu.run(effectNamed("vignette").factory, scrgb, flat({12.5f, 12.5f, 12.5f}), config.get());
        const float hdrCorner = hdrOut[0].g / 12.5f;
        check(finite(hdrOut) && std::fabs(hdrOut[center].g - 12.5f) < 0.02f * 12.5f && std::fabs(hdrCorner - std::pow(sdrCorner, 2.2f)) < 0.03f,
              "vignette scRGB darkens the light like SDR", "corner factor " + std::to_string(hdrCorner) + ", SDR " + std::to_string(sdrCorner));
        Gpu::Factory hdr10Vignette = [](LogicalDevice* d, VkFormat f, VkExtent2D e, std::vector<VkImage> i, std::vector<VkImage> o, Config* c) {
            return std::unique_ptr<Effect>(new VignetteEffect(d, f, e, i, o, c, true));
        };
        const Image pqOut = gpu.run(hdr10Vignette, hdr10, flat({0.75f, 0.75f, 0.75f}), config.get());
        check(std::fabs(pqOut[center].g - 0.75f) < 2 * hdr10.step && pqOut[0].g < 0.75f && pqOut[0].g > 0.5f, "vignette HDR10 darkens the light",
              "corner " + describe(pqOut[0]));
    }

    // ---- grain: noise in the mid tones around the image, new for every frame, in SDR and HDR
    if (selected("grain"))
    {
        auto config = configWith("grainIntensity=0.5");
        for (const Case& c : std::vector<Case>{{&sdr, {0.5f, 0.5f, 0.5f}, "gray"}, {&scrgb, {12.5f, 12.5f, 12.5f}, "gray of 1000 nits"},
                                               {&hdr10, {0.5f, 0.5f, 0.5f}, "gray of 92 nits"}})
        {
            const auto frames = gpu.runFrames(effectNamed("grain").factory, *c.format, flat(c.color), config.get(), 2);
            double     sum = 0.0, squares = 0.0;
            int        changed = 0;
            for (size_t i = 0; i < frames[0].size(); i++)
            {
                const double v = frames[0][i].g / c.color.g;
                sum += v;
                squares += v * v;
                if (frames[0][i].g != frames[1][i].g)
                    changed++;
            }
            const double mean = sum / frames[0].size();
            const double deviation = std::sqrt(std::max(0.0, squares / frames[0].size() - mean * mean));
            check(finite(frames[0]) && std::fabs(mean - 1.0) < 0.03 && deviation > 0.01 && changed > int(size * size / 2),
                  std::string("grain ") + c.format->name + " " + c.what,
                  "mean " + std::to_string(mean) + ", deviation " + std::to_string(deviation) + ", " + std::to_string(changed) + " pixels changed");
        }
    }


    // ---- nis sharpens detail (NVIDIA Image Scaling leaves lone step edges alone, against ringing): the contrast of fine
    // stripes goes up, within 0 and 1 for SDR, without clipping HDR
    if (selected("nis"))
    {
        auto stripes = [](float low, float high) {
            Image image(size * size);
            for (uint32_t y = 0; y < size; y++)
                for (uint32_t x = 0; x < size; x++)
                {
                    const float t        = 0.5f + 0.5f * std::sin((x + 0.3f * y) * 1.3f) * std::sin(y * 0.7f);
                    const float v        = low + (high - low) * t;
                    image[y * size + x] = {v, v, v};
                }
            return image;
        };
        auto contrast = [](const Image& image) {
            double sum = 0.0, squares = 0.0;
            for (const Color& c : image)
            {
                sum += c.g;
                squares += c.g * c.g;
            }
            const double mean = sum / image.size();
            return std::sqrt(std::max(0.0, squares / image.size() - mean * mean));
        };
        for (const float sharpness : {0.5f, 1.0f})
        {
            auto        config = configWith("nisSharpness=" + numberText(sharpness, 6));
            const Image input  = stripes(0.3f, 0.6f);
            const Image output = gpu.run(effectNamed("nis").factory, sdr, input, config.get());
            float       lowest = 1.0f, highest = 0.0f;
            for (const Color& c : output)
                lowest = std::min(lowest, c.g), highest = std::max(highest, c.g);
            check(contrast(output) > 1.05 * contrast(input) && lowest >= 0.0f && highest <= 1.0f,
                  "nis SDR sharpens detail, sharpness " + std::to_string(sharpness),
                  "contrast " + std::to_string(contrast(input)) + " before, " + std::to_string(contrast(output)) + " after");
        }
        auto        config = configWith("nisSharpness=0.5");
        const Image hdrIn  = stripes(1.0f, 6.0f);
        const Image hdrOut = gpu.run(effectNamed("nis").factory, scrgb, hdrIn, config.get());
        check(finite(hdrOut) && contrast(hdrOut) > 1.03 * contrast(hdrIn), "nis scRGB sharpens detail in highlights",
              "contrast " + std::to_string(contrast(hdrIn)) + " before, " + std::to_string(contrast(hdrOut)) + " after");
        auto        none   = configWith("nisSharpness=0");
        const Image softer = gpu.run(effectNamed("nis").factory, sdr, stripes(0.3f, 0.6f), none.get());
        check(contrast(softer) < 1.10 * contrast(stripes(0.3f, 0.6f)), "nis SDR sharpness 0 sharpens little",
              "contrast " + std::to_string(contrast(softer)));
    }

    // ---- deband: bands of a slow gradient get smoother (the average of each column is closer to the gradient without
    // bands), a hard edge stays as it is
    if (selected("deband"))
    {
        auto  config = configWith("");
        Image banded(size * size), ideal(size * size);
        for (uint32_t y = 0; y < size; y++)
            for (uint32_t x = 0; x < size; x++)
            {
                const float v           = 0.30f + 0.04f * x / (size - 1);
                ideal[y * size + x]     = {v, v, v};
                const float q           = std::round(v * 255.0f) / 255.0f;
                banded[y * size + x]    = {q, q, q};
            }
        const Image output = gpu.run(effectNamed("deband").factory, sdr, banded, config.get());
        auto        error  = [&](const Image& image) {
            double sum = 0.0;
            // the middle columns, away from the borders where the samples are clamped
            for (uint32_t x = 16; x < size - 16; x++)
            {
                double column = 0.0;
                for (uint32_t y = 0; y < size; y++)
                    column += image[y * size + x].g;
                sum += std::fabs(column / size - ideal[x].g);
            }
            return sum / (size - 32);
        };
        const double before = error(banded), after = error(output);
        check(finite(output) && after < 0.6 * before, "deband SDR smooths the bands of a gradient",
              "mean error " + std::to_string(before * 255) + " steps before, " + std::to_string(after * 255) + " after");

        const Image edged = gpu.run(effectNamed("deband").factory, sdr, edge({0.2f, 0.2f, 0.2f}, {0.8f, 0.8f, 0.8f}), config.get());
        int         between = 0;
        for (const Color& c : edged)
            if (c.g > 0.22f && c.g < 0.78f)
                between++;
        check(between == 0, "deband SDR keeps a hard edge", std::to_string(between) + " pixels between the sides");
    }

    // ---- taa: keeps a still image, steadies noise that changes every frame, and follows moving content with the
    // motion it estimates (no ghosts)
    if (selected("taa"))
    {
        // a texture like a game's: smooth random detail at a few scales (value noise), moved by (dx, dy) pixels
        auto noiseAt = [](float u, float v, float scale, uint32_t salt) {
            auto lattice = [&](int x, int y) {
                uint32_t h = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ salt * 83492791u;
                h ^= h >> 13;
                h *= 0x5bd1e995u;
                h ^= h >> 15;
                return (h & 0xffffff) / 16777216.0f;
            };
            const float x = u / scale, y = v / scale;
            const int   x0 = int(std::floor(x)), y0 = int(std::floor(y));
            float       fx = x - x0, fy = y - y0;
            fx = fx * fx * (3 - 2 * fx);
            fy = fy * fy * (3 - 2 * fy);
            const float a = lattice(x0, y0) + (lattice(x0 + 1, y0) - lattice(x0, y0)) * fx;
            const float b = lattice(x0, y0 + 1) + (lattice(x0 + 1, y0 + 1) - lattice(x0, y0 + 1)) * fx;
            return a + (b - a) * fy;
        };
        auto texture = [&](float dx, float dy, float low, float high) {
            Image image(size * size);
            for (uint32_t y = 0; y < size; y++)
                for (uint32_t x = 0; x < size; x++)
                {
                    const float u = x - dx, v = y - dy;
                    const float t = 0.5f * noiseAt(u, v, 12.0f, 1) + 0.3f * noiseAt(u, v, 5.0f, 2) + 0.2f * noiseAt(u, v, 2.0f, 3);
                    const float c = low + (high - low) * t;
                    image[y * size + x] = {c, c * 0.9f, c * 0.8f};
                }
            return image;
        };
        // the mean difference in the middle of the image (the border sees content that came from outside)
        auto difference = [](const Image& a, const Image& b) {
            double sum = 0.0;
            int    count = 0;
            for (uint32_t y = 12; y < size - 12; y++)
                for (uint32_t x = 12; x < size - 12; x++, count++)
                    sum += std::fabs(a[y * size + x].g - b[y * size + x].g);
            return sum / count;
        };
        const auto& taa = effectNamed("taa");

        auto        still  = configWith("taaSharpen=0");
        const Image image  = texture(0, 0, 0.2f, 0.8f);
        const auto  frames = gpu.runFrames(taa.factory, sdr, image, still.get(), 6);
        check(difference(frames[0], image) < 0.5 * sdr.step && difference(frames[5], image) < 1.5 * sdr.step, "taa SDR keeps a still image",
              "difference " + std::to_string(difference(frames[5], image) * 255) + " steps");

        // noise of every frame: the output is closer to the clean image than the input
        std::vector<Image> noisy;
        uint32_t           seed = 12345;
        auto               random = [&]() {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8) / 16777216.0f - 0.5f;
        };
        for (int f = 0; f < 12; f++)
        {
            Image frame = image;
            for (auto& c : frame)
            {
                const float n = 0.12f * random();
                c             = {c.r + n, c.g + n, c.b + n};
            }
            noisy.push_back(frame);
        }
        const auto steadied = gpu.runSequence(taa.factory, sdr, noisy, still.get());
        const double before = difference(noisy.back(), image), after = difference(steadied.back(), image);
        check(after < 0.65 * before, "taa SDR steadies noise that changes every frame",
              "difference to the clean image " + std::to_string(before * 255) + " steps in, " + std::to_string(after * 255) + " out");

        // moving content: with the estimated motion the result is the current frame, without it the history doesn't fit
        std::vector<Image> moving;
        for (int f = 0; f < 10; f++)
            moving.push_back(texture(3.0f * f, 2.0f * f, 0.2f, 0.8f));
        const auto   followed = gpu.runSequence(taa.factory, sdr, moving, still.get());
        auto         fixed    = configWith("taaSharpen=0;taaMotionEstimation=off");
        const auto   unfollowed = gpu.runSequence(taa.factory, sdr, moving, fixed.get());
        const double withMotion = difference(followed.back(), moving.back()), withoutMotion = difference(unfollowed.back(), moving.back());
        check(withMotion < 2.5 * sdr.step && withMotion < 0.6 * withoutMotion, "taa SDR follows moving content",
              "difference to the frame " + std::to_string(withMotion * 255) + " steps with motion estimation, "
                  + std::to_string(withoutMotion * 255) + " without");

        // frame generation (shader/fx/FrameGen.fx, with taa's motion estimation): its frame is the one half way between
        // the last frame and this one, not this one and not the two blended
        {
            const auto         framegen = reshadeFactory(frameGenerationEffect);
            std::vector<Image> panning;
            for (int f = 0; f < 6; f++)
                panning.push_back(texture(6.0f * f, 4.0f * f, 0.2f, 0.8f));
            const auto generated = gpu.runSequence(framegen, sdr, panning, still.get());
            const Image halfway  = texture(6.0f * 4.5f, 4.0f * 4.5f, 0.2f, 0.8f);
            Image       blend(size * size);
            for (size_t p = 0; p < blend.size(); p++)
                blend[p] = {0.5f * (panning[4][p].r + panning[5][p].r), 0.5f * (panning[4][p].g + panning[5][p].g), 0.5f * (panning[4][p].b + panning[5][p].b)};
            const double toHalfway = difference(generated.back(), halfway), toBlend = difference(generated.back(), blend),
                         toFrame = difference(generated.back(), panning[5]);
            check(toHalfway < 2.5 * sdr.step && toHalfway < 0.6 * toBlend && toHalfway < 0.6 * toFrame, "frame generation SDR is half way",
                  "difference to the frame half way " + std::to_string(toHalfway * 255) + " steps, to the two blended "
                      + std::to_string(toBlend * 255) + ", to this frame " + std::to_string(toFrame * 255));
            check(difference(generated[0], panning[0]) < 0.5 * sdr.step, "frame generation SDR's first frame is the frame itself", "");
            const auto resumed = gpu.runSequence(framegen, sdr, panning, still.get(), {0, 0, 0, 0, 0, 300});
            check(difference(resumed.back(), panning[5]) < 0.5 * sdr.step, "frame generation SDR after a pause is the frame itself", "");
            const auto pq = gpu.runFrames(reshadeFactory(frameGenerationEffect, VK_COLOR_SPACE_HDR10_ST2084_EXT), hdr10, texture(0, 0, 0.5f, 0.75f), still.get(), 3);
            check(maxDifference(texture(0, 0, 0.5f, 0.75f), pq.back(), false) < 2.0f / 1023.0f, "frame generation HDR10 keeps a still image", "");
        }

        // 3x and 4x: each generated frame is its part of the way (k / n) between the last frame and this one
        for (const auto& phase : std::vector<std::pair<uint32_t, uint32_t>>{{1, 3}, {2, 3}, {1, 4}, {3, 4}})
        {
            const auto         framegen = reshadeFactory(frameGenerationEffectName(phase.first, phase.second));
            std::vector<Image> panning;
            for (int f = 0; f < 6; f++)
                panning.push_back(texture(6.0f * f, 4.0f * f, 0.2f, 0.8f));
            const auto   generated = gpu.runSequence(framegen, sdr, panning, still.get());
            const float  t         = 4.0f + float(phase.first) / float(phase.second);
            const double toPhase   = difference(generated.back(), texture(6.0f * t, 4.0f * t, 0.2f, 0.8f));
            const double toHalfway = difference(generated.back(), texture(6.0f * 4.5f, 4.0f * 4.5f, 0.2f, 0.8f));
            const std::string name = "frame generation SDR " + std::to_string(phase.first) + "/" + std::to_string(phase.second) + " of the way";
            check(toPhase < 2.5 * sdr.step && toPhase < 0.75 * toHalfway, name,
                  "difference to the frame " + std::to_string(phase.first) + "/" + std::to_string(phase.second) + " of the way "
                      + std::to_string(toPhase * 255) + " steps, to the one half way " + std::to_string(toHalfway * 255));
        }

        // temporal upscaling (shader/fx/TemporalUpscale.fx), here from the same size: like taa it keeps a still image,
        // steadies noise and follows moving content
        {
            const auto   temporal = reshadeFactory(temporalUpscaleEffectName(size, size, 0));
            const auto   kept     = gpu.runFrames(temporal, sdr, image, still.get(), 6);
            const double keptBy   = difference(kept.back(), image);
            check(difference(kept[0], image) < 1.0 * sdr.step && keptBy < 1.5 * sdr.step, "temporal upscaling SDR keeps a still image",
                  "difference " + std::to_string(keptBy * 255) + " steps");
            const auto   calmed      = gpu.runSequence(temporal, sdr, noisy, still.get());
            const double calmedAfter = difference(calmed.back(), image);
            check(calmedAfter < 0.75 * before, "temporal upscaling SDR steadies noise that changes every frame",
                  "difference to the clean image " + std::to_string(before * 255) + " steps in, " + std::to_string(calmedAfter * 255) + " out");
            const auto   tracked = gpu.runSequence(temporal, sdr, moving, still.get());
            const double off     = difference(tracked.back(), moving.back());
            check(off < 3.0 * sdr.step, "temporal upscaling SDR follows moving content", "difference to the frame " + std::to_string(off * 255) + " steps");
            const auto pq = gpu.runFrames(reshadeFactory(temporalUpscaleEffectName(size, size, 0), VK_COLOR_SPACE_HDR10_ST2084_EXT), hdr10,
                                          texture(0, 0, 0.5f, 0.75f), still.get(), 4);
            check(difference(pq.back(), texture(0, 0, 0.5f, 0.75f)) < 2.0 * hdr10.step, "temporal upscaling HDR10 keeps a still image",
                  std::to_string(difference(pq.back(), texture(0, 0, 0.5f, 0.75f)) * 1023) + " steps");
            const auto hdr = gpu.runFrames(temporal, scrgb, texture(0, 0, 4.0f, 12.0f), still.get(), 4);
            float      top = 0.0f;
            for (const Color& c : hdr.back())
                top = std::max(top, c.r);
            const float apart = maxDifference(texture(0, 0, 4.0f, 12.0f), hdr.back(), true);
            check(finite(hdr.back()) && top > 11.0f && apart < 0.03f, "temporal upscaling scRGB keeps highlights",
                  "brightest " + std::to_string(top) + ", difference " + std::to_string(apart));
        }

        // frames from before a pause (the effects were off, the game stopped) are another picture: none of them is used
        std::vector<Image> paused(6, image);
        paused.push_back(noisy[3]);
        const auto   continued = gpu.runSequence(taa.factory, sdr, paused, still.get());
        const auto   resumed   = gpu.runSequence(taa.factory, sdr, paused, still.get(), {0, 0, 0, 0, 0, 0, 300});
        const double blended = difference(continued.back(), noisy[3]), fresh = difference(resumed.back(), noisy[3]);
        check(fresh < 0.5 * sdr.step && blended > 2.0 * fresh + sdr.step, "taa SDR starts over after a pause",
              "difference to the frame after a pause " + std::to_string(fresh * 255) + " steps, without one " + std::to_string(blended * 255));

        // HDR: highlights stay, in both kinds of HDR
        const Image bright = texture(0, 0, 4.0f, 12.0f);
        const auto  hdr    = gpu.runFrames(taa.factory, scrgb, bright, still.get(), 4);
        float       highest = 0.0f;
        for (const Color& c : hdr.back())
            highest = std::max(highest, c.r);
        check(finite(hdr.back()) && highest > 11.0f && maxDifference(bright, hdr.back(), true) < 0.03f, "taa scRGB keeps highlights",
              "brightest " + std::to_string(highest) + ", difference " + std::to_string(maxDifference(bright, hdr.back(), true)));
        const auto pq = gpu.runFrames(reshadeFactory("taa", VK_COLOR_SPACE_HDR10_ST2084_EXT), hdr10, texture(0, 0, 0.5f, 0.75f), still.get(), 4);
        check(difference(pq.back(), texture(0, 0, 0.5f, 0.75f)) < 2.0 * hdr10.step, "taa HDR10 keeps a still image",
              std::to_string(difference(pq.back(), texture(0, 0, 0.5f, 0.75f)) * 1023) + " steps");
    }

    // ---- hud: an effect that changes everything (the inverted picture), then hud: the game's own pixels where the HUD is
    if (selected("hud"))
    {
        // a scene of random blocks that moves by (dx, dy), with stripes like letters in the top left corner that stay
        const int hudFrom = 2, hudTo = 16;
        auto      scene   = [&](int dx, int dy, float low, float high, bool withHud = true) {
            Image image(size * size);
            for (int y = 0; y < int(size); y++)
                for (int x = 0; x < int(size); x++)
                {
                    uint32_t h = uint32_t((x + dx) / 4) * 73856093u ^ uint32_t((y + dy) / 4) * 19349663u;
                    h ^= h >> 13;
                    h *= 0x5bd1e995u;
                    h ^= h >> 15;
                    float v = 0.2f + 0.6f * float(h & 0xffff) / 65535.0f;
                    if (withHud && x >= hudFrom && x < hudTo && y >= hudFrom && y < hudTo)
                        v = (x / 2) % 2 ? 1.0f : 0.0f;
                    v                   = low + (high - low) * (high > 1.0f ? std::pow(v, 2.5f) : v); // scRGB is linear
                    image[y * size + x] = {v, v, v};
                }
            return image;
        };
        enum Alpha
        {
            NoAlpha,
            FrameGeneration,
            Upscaling
        };
        auto hudChain = [&](VkColorSpaceKHR hdr10Space, Config* config, Alpha after) {
            return [&gpu, hdr10Space, config, after](LogicalDevice* d, VkFormat f, VkExtent2D e, std::vector<VkImage> in, std::vector<VkImage> out, Config*) {
                const VkColorSpaceKHR    space = isFloatFormat(f) ? VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT : hdr10Space;
                std::vector<Chain::Make> makes;
                makes.push_back([=](auto i, auto o, auto) { return std::unique_ptr<Effect>(new LutEffect(d, f, e, i, o, config)); });
                makes.push_back([=](auto i, auto o, auto game) {
                    return std::unique_ptr<Effect>(new ReshadeEffect(d, f, e, i, o, config, "hud", space, true, game, after != NoAlpha));
                });
                if (after != NoAlpha)
                    makes.push_back([=](auto i, auto o, auto) {
                        return std::unique_ptr<Effect>(new ReshadeEffect(d, f, e, i, o, config,
                                                                         after == FrameGeneration ? frameGenerationEffectName(1, 2, true)
                                                                                                  : temporalUpscaleEffectName(size, size, 0, true),
                                                                         space));
                    });
                return std::unique_ptr<Effect>(new Chain(gpu, f, in, out, makes));
            };
        };
        // how far a part of the result is from another picture, at most
        auto apart = [](const Image& a, const Image& b, int x0, int y0, int x1, int y1) {
            float most = 0.0f;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++)
                    most = std::max(most, std::fabs(a[y * size + x].g - b[y * size + x].g));
            return most;
        };
        const std::string invert = "lutDither=off;lutFile=" + work + "/invert.cube";
        auto              config = configWith(invert + ";hudSensitivity=1");
        auto              lut    = [&](const Format& format, const Image& image) { return gpu.run(effectNamed("lut").factory, format, image, config.get()); };
        for (const auto& [format, space, low, high] : {std::tuple(&sdr, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, 0.1f, 0.9f),
                                                       std::tuple(&hdr10, VK_COLOR_SPACE_HDR10_ST2084_EXT, 0.1f, 0.7f),
                                                       std::tuple(&scrgb, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT, 0.05f, 6.0f)})
        {
            const std::string  name = std::string("hud ") + format->name + " ";
            std::vector<Image> moving, standing;
            for (int f = 0; f < 90; f++)
            {
                moving.push_back(scene(3 * f, 2 * f, low, high));
                standing.push_back(scene(0, 0, low, high));
            }
            // (what the inverting LUT makes of HDR differs, so it is measured)
            auto        run      = [&](const std::vector<Image>& frames) { return gpu.runSequence(hudChain(space, config.get(), NoAlpha), *format, frames, config.get()); };
            const float close    = format->hdr && isFloatFormat(format->format) ? 0.01f : 1.5f * format->step;
            const auto  found    = run(moving);
            const Image inverted = lut(*format, moving.back());
            check(apart(found.back(), moving.back(), hudFrom, hudFrom, hudTo, hudTo) <= close, name + "keeps the effects off what stays while the scene moves",
                  "up to " + std::to_string(apart(found.back(), moving.back(), hudFrom, hudFrom, hudTo, hudTo)) + " from the game's picture");
            check(apart(found.back(), inverted, 40, 40, size, size) <= close, name + "leaves the scene to the effects",
                  "up to " + std::to_string(apart(found.back(), inverted, 40, 40, size, size)) + " from the effects' picture");
            const auto  still         = run(standing);
            const Image stillInverted = lut(*format, standing.back());
            check(apart(still.back(), stillInverted, 0, 0, size, size) <= close, name + "learns nothing from a picture that stands still",
                  "up to " + std::to_string(apart(still.back(), stillInverted, 0, 0, size, size)) + " from the effects' picture");
        }

        // the HUD disappears: the effects are back there once the scene moves
        std::vector<Image> gone;
        for (int f = 0; f < 120; f++)
            gone.push_back(scene(3 * f, 2 * f, 0.1f, 0.9f, f < 90));
        const auto  after         = gpu.runSequence(hudChain(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, config.get(), NoAlpha), sdr, gone, config.get());
        const Image afterInverted = lut(sdr, gone.back());
        check(apart(after.back(), afterInverted, 0, 0, size, size) <= 1.5f * sdr.step, "hud SDR ends where the HUD disappeared",
              "up to " + std::to_string(apart(after.back(), afterInverted, 0, 0, size, size)) + " from the effects' picture");

        // the areas of the config: always HUD, never HUD, and only them without the detection
        const Image image    = scene(0, 0, 0.1f, 0.9f, false);
        const Image inverted = lut(sdr, image);
        auto        areas    = configWith(invert + ";hudDetect=off;hudAreas=50,50,50,50;hudExceptAreas=0,0,10,10");
        const Image marked   = gpu.run(hudChain(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, areas.get(), NoAlpha), sdr, image, areas.get());
        check(apart(marked, image, 32, 32, size, size) <= 1.5f * sdr.step && apart(marked, inverted, 0, 0, size, 23) <= 1.5f * sdr.step
                  && apart(marked, inverted, 0, 0, 23, size) <= 1.5f * sdr.step,
              "hud SDR hudAreas", "from the game's picture inside " + std::to_string(apart(marked, image, 32, 32, size, size)));
        auto               excepted = configWith(invert + ";hudSensitivity=1;hudExceptAreas=0,0,40,40");
        std::vector<Image> moving;
        for (int f = 0; f < 90; f++)
            moving.push_back(scene(3 * f, 2 * f, 0.1f, 0.9f));
        const auto notHud = gpu.runSequence(hudChain(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, excepted.get(), NoAlpha), sdr, moving, excepted.get());
        check(apart(notHud.back(), lut(sdr, moving.back()), 0, 0, 25, 25) <= 1.5f * sdr.step, "hud SDR hudExceptAreas",
              std::to_string(apart(notHud.back(), lut(sdr, moving.back()), 0, 0, 25, 25)));

        // frame generation and temporal upscaling after it leave the HUD where it is
        for (const auto& [what, name] : {std::pair(FrameGeneration, "frame generation"), std::pair(Upscaling, "temporal upscaling")})
        {
            const auto  result = gpu.runSequence(hudChain(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, config.get(), what), sdr, moving, config.get());
            const float off    = apart(result.back(), moving.back(), hudFrom + 1, hudFrom + 1, hudTo - 1, hudTo - 1);
            check(off <= 2.5f * sdr.step, std::string("hud SDR with ") + name + ": the HUD stays", "up to " + std::to_string(off) + " from the game's picture");
        }
    }

    // ---- oled: what stands still is dimmed after a while, what moves isn't. A frame is a quarter of a second here.
    if (selected("oled"))
    {
        setenv("VKPOST_TEST_FRAME_MS", "250", 1);
        const int hudFrom = 4, hudTo = 24;
        // random blocks that move by (dx, dy), under a sky of one color, with bars like letters in the top left corner that stay
        auto scene = [&](int dx, int dy, float high, int number = 0, bool sky = true) {
            Image image(size * size);
            for (int y = 0; y < int(size); y++)
                for (int x = 0; x < int(size); x++)
                {
                    uint32_t h = uint32_t((x + dx) / 4) * 73856093u ^ uint32_t((y + dy) / 4) * 19349663u;
                    h ^= h >> 13;
                    h *= 0x5bd1e995u;
                    h ^= h >> 15;
                    float v = 0.2f + 0.6f * float(h & 0xffff) / 65535.0f;
                    if (sky && y < 30 && x >= 40)
                        v = 0.7f;
                    if (x >= hudFrom && x < hudTo && y >= hudFrom && y < hudTo)
                        v = (x / 4) % 2 ? 0.95f : 0.05f;
                    // a number in the HUD
                    if (number && x >= 12 && x < 16 && y >= 8 && y < 20)
                        v = number % 2 ? 0.5f : 0.3f;
                    v                   = high * (high > 1.0f ? std::pow(v, 2.5f) : v);
                    image[y * size + x] = {v, v, v};
                }
            return image;
        };
        // how much of its light a part of the picture has left, on average of its bright pixels
        auto light = [&](const Format& format, const Image& result, const Image& input, int x0, int y0, int x1, int y1) {
            auto linear = [&](float v) {
                if (isFloatFormat(format.format))
                    return v;
                if (&format != &hdr10)
                    return std::pow(v, 2.2f);
                const float p = std::pow(v, 1.0f / 78.84375f);
                return std::pow(std::max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f);
            };
            float sum = 0.0f, of = 0.0f;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++)
                {
                    sum += linear(result[y * size + x].g);
                    of += linear(input[y * size + x].g);
                }
            return sum / of;
        };
        auto config = configWith("oledDelay=8;oledDimming=0.5");
        for (const auto& [format, space, high] : {std::tuple(&sdr, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, 1.0f),
                                                  std::tuple(&hdr10, VK_COLOR_SPACE_HDR10_ST2084_EXT, 0.7f), std::tuple(&scrgb, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT, 6.0f)})
        {
            const std::string name = std::string("oled ") + format->name + " ";
            auto              run  = [&](const std::vector<Image>& frames) { return gpu.runSequence(reshadeFactory("oled", space), *format, frames, config.get()); };
            // 30 seconds of a scene that moves slowly, two pixels a second
            std::vector<Image> moving;
            for (int f = 0; f < 120; f++)
                moving.push_back(scene(f / 2, f / 3, high));
            const auto  result = run(moving);
            const float early  = light(*format, result[28], moving[28], hudFrom, hudFrom, hudTo, hudTo);
            const float hud    = light(*format, result.back(), moving.back(), hudFrom + 2, hudFrom + 2, hudTo - 2, hudTo - 2);
            const float blocks = light(*format, result.back(), moving.back(), 0, 40, size, size);
            const float sky    = light(*format, result.back(), moving.back(), 58, 2, size, 20);
            check(early > 0.995f, name + "waits before it dims", std::to_string(early) + " of the light");
            check(hud > 0.49f && hud < 0.56f, name + "dims what stands still while the scene moves", std::to_string(hud) + " of the light");
            check(blocks > 0.995f, name + "leaves what moves as it is", std::to_string(blocks) + " of the light");
            check(sky > 0.995f, name + "leaves a sky of one color as it is", std::to_string(sky) + " of the light");
            // nobody sees a step
            float step = 0.0f;
            for (size_t f = 1; f < result.size(); f++)
                step = std::max(step, std::fabs(light(*format, result[f], moving[f], hudFrom + 2, hudFrom + 2, hudTo - 2, hudTo - 2)
                                                - light(*format, result[f - 1], moving[f - 1], hudFrom + 2, hudFrom + 2, hudTo - 2, hudTo - 2)));
            check(step < 0.03f, name + "dims slowly", "up to " + std::to_string(step) + " of the light at once");
            if (format != &sdr)
                continue;

            // a number changes: bright at once, with the HUD around it, and dimmed again sooner than the first time
            auto               half = configWith("oledDelay=30;oledDimming=0.5");
            std::vector<Image> numbers;
            for (int f = 0; f < 300; f++)
                numbers.push_back(scene(f / 2, f / 3, high, f < 180 ? 1 : 2));
            const auto  counted = gpu.runSequence(reshadeFactory("oled", space), *format, numbers, half.get());
            const float before  = light(*format, counted[179], numbers[179], 13, 10, 15, 18);
            const float at      = light(*format, counted[180], numbers[180], 13, 10, 15, 18);
            const float beside  = light(*format, counted[186], numbers[186], 8, 8, 12, 20);
            const float again   = light(*format, counted.back(), numbers.back(), 13, 10, 15, 18);
            check(before < 0.56f && at > 0.9f && beside > 0.7f && again < 0.56f, name + "a number that changes lights up with what's around it",
                  std::to_string(before) + ", then " + std::to_string(at) + " and " + std::to_string(beside) + " beside it, then " + std::to_string(again));

            // a picture that stands still as a whole takes five times as long, and comes back as soon as the scene moves again
            std::vector<Image> paused;
            for (int f = 0; f < 260; f++)
                paused.push_back(scene(f < 250 ? 0 : 7 * (f - 249), 0, high));
            const auto  stood = run(paused);
            const float soon  = light(*format, stood[60], paused[60], 0, 32, size, size);
            const float late  = light(*format, stood[249], paused[249], 0, 32, size, size);
            const float back  = light(*format, stood[251], paused[251], 0, 32, size, size);
            check(soon > 0.995f && late < 0.56f && back > 0.95f, name + "a picture that stands still",
                  std::to_string(soon) + " after 15 seconds, " + std::to_string(late) + " after a minute, " + std::to_string(back) + " when it moves again");

            // something passes in front of a picture that stands still: no trail is left behind it
            std::vector<Image> passing;
            for (int f = 0; f < 260; f++)
            {
                passing.push_back(scene(0, 0, high));
                const int left = (f - 240) * 8;
                for (int y = 44; y < 56 && f >= 240; y++)
                    for (int x = std::max(left, 0); x < std::min(left + 8, int(size)); x++)
                        passing.back()[y * size + x] = {1.0f, 0.1f, 0.1f};
            }
            for (int f = 0; f < 60; f++)
                passing.push_back(passing[0]);
            const auto  passed = run(passing);
            const float trail  = light(*format, passed.back(), passing.back(), 0, 44, size, 56);
            check(trail < 0.6f, name + "leaves no trail behind what passes by", std::to_string(trail) + " of the light");

            // every setting does something
            auto none = configWith("oledDelay=8;oledDimming=0"), shown = configWith("oledDelay=8;oledShow=on"), later = configWith("oledDelay=60");
            check(maxDifference(gpu.runSequence(reshadeFactory("oled", space), *format, moving, none.get()).back(), moving.back(), false) <= 1.5f * format->step,
                  name + "oledDimming = 0 changes nothing");
            check(maxDifference(gpu.runSequence(reshadeFactory("oled", space), *format, moving, later.get()).back(), moving.back(), false) <= 1.5f * format->step,
                  name + "oledDelay");
            const Image marked = gpu.runSequence(reshadeFactory("oled", space), *format, moving, shown.get()).back();
            check(marked[12 * size + 10].r > marked[12 * size + 10].g + 0.1f && maxDifference({marked[50 * size + 40]}, {moving.back()[50 * size + 40]}, false) <= 1.5f * format->step,
                  name + "oledShow");
        }
        unsetenv("VKPOST_TEST_FRAME_MS");
    }

    // ---- supersampling: the picture scaled down, in linear light, with nothing brighter or darker than it was
    if (selected("supersampling"))
    {
        // the output is in the first small x small pixels
        auto scaled = [](uint32_t small, VkColorSpaceKHR hdr = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) -> Gpu::Factory {
            return [small, hdr](LogicalDevice* d, VkFormat f, VkExtent2D e, std::vector<VkImage> i, std::vector<VkImage> o, Config* c) {
                VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
                info.imageArrayLayers         = 1;
                info.imageSharingMode         = VK_SHARING_MODE_EXCLUSIVE;
                return std::unique_ptr<Effect>(new SupersampleEffect(
                    d, f, e, {small, small}, i, o, info, c, isFloatFormat(f) ? 1 : hdr == VK_COLOR_SPACE_HDR10_ST2084_EXT ? 2 : 0));
            };
        };
        // the largest and smallest red of the output's pixels from (from, from) to (to, to)
        auto range = [](const Image& image, uint32_t from, uint32_t to) {
            float low = 1e9f, high = -1e9f;
            for (uint32_t y = from; y < to; y++)
                for (uint32_t x = from; x < to; x++)
                {
                    low  = std::min(low, image[y * size + x].r);
                    high = std::max(high, image[y * size + x].r);
                }
            return std::pair<float, float>(low, high);
        };
        auto picture = [](auto&& at) {
            Image image(size * size);
            for (uint32_t y = 0; y < size; y++)
                for (uint32_t x = 0; x < size; x++)
                {
                    const float v       = at(x, y);
                    image[y * size + x] = {v, v, v};
                }
            return image;
        };
        for (const char* sharpness : {"0", "0.7", "1"})
        {
            auto config = configWith(std::string("supersamplingSharpness=") + sharpness);
            for (uint32_t small : {51u, 32u, 16u})
            {
                const std::string name = "supersampling " + std::to_string(size) + " to " + std::to_string(small) + ", sharpness " + sharpness;
                // one color stays, in every format (scRGB: a highlight of 12 times SDR white, and a color outside of BT.709)
                struct
                {
                    const Format&   format;
                    VkColorSpaceKHR space;
                    Color           color;
                } flats[] = {{sdr, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, {0.8f, 0.4f, 0.02f}},
                             {hdr10, VK_COLOR_SPACE_HDR10_ST2084_EXT, {0.75f, 0.5f, 0.1f}},
                             {scrgb, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT, {30.0f, 1.0f, -0.2f}}};
                for (const auto& flat : flats)
                {
                    const Image output = gpu.run(scaled(small, flat.space), flat.format, Image(size * size, flat.color), config.get());
                    float       off    = 0.0f;
                    for (uint32_t y = 0; y < small; y++)
                        for (uint32_t x = 0; x < small; x++)
                        {
                            const Color& c = output[y * size + x];
                            off            = std::max({off, std::abs(c.r / flat.color.r - 1.0f), std::abs(c.g / flat.color.g - 1.0f), std::abs(c.b - flat.color.b)});
                        }
                    check(off < 0.03f, name + " keeps one color in " + flat.format.name, "off by up to " + std::to_string(off));
                }
                // an edge gets no halo, and stays an edge
                const Image edge     = gpu.run(scaled(small), sdr, picture([](uint32_t x, uint32_t) { return x < size / 2 ? 0.2f : 0.7f; }), config.get());
                const auto  [low, high] = range(edge, 0, small);
                check(low > 0.19f && high < 0.71f && edge[small / 2 * size].r < 0.21f && edge[small / 2 * size + small - 1].r > 0.69f,
                      name + " leaves no halo at an edge", std::to_string(low) + " to " + std::to_string(high));
            }
            // black and white pixels in turns: half of the light, which is 0.735 of SDR's signal and not 0.5
            const Image board    = gpu.run(scaled(32), sdr, picture([](uint32_t x, uint32_t y) { return (x + y) % 2 ? 1.0f : 0.0f; }), config.get());
            const auto  [low, high] = range(board, 2, 30);
            check(low > 0.725f && high < 0.745f, std::string("supersampling averages light, sharpness ") + sharpness,
                  std::to_string(low) + " to " + std::to_string(high) + " instead of 0.735");
        }
        // fine detail, waves of 2.5 pixels of the window: the default keeps nearly as much of it as the plain average of each
        // pixel's 2x2 (DSR without its smoothness), the highest setting more, the lowest one is soft
        {
            auto light  = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
            auto signal = [](float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; };
            const Image waves = picture([](uint32_t x, uint32_t) { return 0.5f + 0.2f * std::sin(float(x) * 2.0f * 3.14159265f / 5.0f); });
            auto        strength = [&](auto&& at) {
                float sum = 0.0f, squares = 0.0f;
                for (uint32_t x = 3; x < 28; x++) // (ten waves)
                {
                    const float v = at(x);
                    sum += v;
                    squares += v * v;
                }
                return std::sqrt(squares / 25.0f - sum * sum / 625.0f);
            };
            const float average = strength([&](uint32_t x) { return signal((light(waves[2 * x].r) + light(waves[2 * x + 1].r)) / 2.0f); });
            float       kept[3];
            int         n = 0;
            for (const char* sharpness : {"0", "0.7", "1"})
            {
                auto        config = configWith(std::string("supersamplingSharpness=") + sharpness);
                const Image output = gpu.run(scaled(32), sdr, waves, config.get());
                kept[n++]          = strength([&](uint32_t x) { return output[16 * size + x].r; }) / average;
            }
            check(kept[0] < 0.6f && kept[1] > 0.88f && kept[1] < 1.05f && kept[2] > 1.1f, "supersampling's sharpness",
                  std::to_string(kept[0]) + ", " + std::to_string(kept[1]) + " and " + std::to_string(kept[2]) + " of the average's detail");
        }
        // thin lines that are between two of the window's pixels everywhere: all of them are there, as strong as each other
        auto        config = configWith("");
        const Image lines  = gpu.run(scaled(16), sdr, picture([](uint32_t x, uint32_t) { return x % 4 == 1 ? 1.0f : 0.0f; }), config.get());
        const auto  [low, high] = range(lines, 2, 14);
        check(low > 0.4f && high - low < 0.02f, "supersampling keeps lines thinner than a pixel", std::to_string(low) + " to " + std::to_string(high));
    }

    // ---- cmaa2 keeps fine detail (1 pixel wide lines, like text) as it is, unlike a blur
    if (selected("cmaa2"))
    {
        Image lines(size * size);
        for (uint32_t y = 0; y < size; y++)
            for (uint32_t x = 0; x < size; x++)
            {
                const float v        = (x % 2 == 0) ? 0.9f : 0.1f;
                lines[y * size + x] = {v, v, v};
            }
        auto        config = configWith("");
        const Image output = gpu.run(effectNamed("cmaa2").factory, sdr, lines, config.get());
        check(maxDifference(lines, output, false) < 0.05f, "cmaa2 SDR keeps 1 pixel wide lines",
              "difference " + std::to_string(maxDifference(lines, output, false)));
        auto        ultra   = configWith("cmaa2Quality=ultra;cmaa2ExtraSharpness=on");
        const Image smooths = gpu.run(effectNamed("cmaa2").factory, sdr, edge({0.1f, 0.1f, 0.1f}, {0.9f, 0.9f, 0.9f}), ultra.get());
        check(maxDifference(edge({0.1f, 0.1f, 0.1f}, {0.9f, 0.9f, 0.9f}), smooths, false) > 0.1f, "cmaa2 SDR ultra with extra sharpness still smooths an edge");

        // a picture full of slanted lines: every one is smoothed, down to the last row and column. (The lists of the edges
        // once had half the room they need, and which edges were left out was another matter in every frame.)
        Image stripes(size * size);
        for (uint32_t y = 0; y < size; y++)
            for (uint32_t x = 0; x < size; x++)
            {
                const float v         = ((x + y / 2) % 8 < 4) ? 0.9f : 0.1f;
                stripes[y * size + x] = {v, v, v};
            }
        const Image smooth = gpu.run(effectNamed("cmaa2").factory, sdr, stripes, config.get());
        float       apart  = 0.0f; // the largest difference between two places with the same lines around them
        float       done   = 0.0f;
        for (uint32_t y = 16; y < size - 16; y++)
            for (uint32_t x = 16; x < size - 16; x++)
            {
                const uint32_t at = y * size + x;
                done              = std::max(done, std::abs(smooth[at].r - stripes[at].r));
                apart             = std::max({apart, std::abs(smooth[at].r - smooth[(16 + y % 16) * size + 16 + x % 8].r)});
            }
        check(done > 0.1f && apart < 0.02f, "cmaa2 SDR smooths every edge of a picture full of them",
              "changes up to " + std::to_string(done) + ", places with the same lines differ by up to " + std::to_string(apart));
    }

    // ---- lutStrength mixes the LUT's result with the image; colorTint moves white between green and magenta
    if (selected("lut"))
    {
        auto        config = configWith("lutFile=" + work + "/invert.cube;lutStrength=0.5;lutDither=off");
        const Image output = gpu.run(effectNamed("lut").factory, sdr, flat({0.8f, 0.2f, 0.6f}), config.get());
        check(std::fabs(output[0].r - 0.5f) < 2 * sdr.step && std::fabs(output[0].g - 0.5f) < 2 * sdr.step, "lut SDR lutStrength=0.5 is halfway",
              describe(output[0]));
    }
    if (selected("color"))
    {
        auto        magenta = configWith("colorTint=1");
        const Image tinted  = gpu.run(effectNamed("color").factory, sdr, flat({0.5f, 0.5f, 0.5f}), magenta.get());
        check(tinted[0].g < 0.48f && tinted[0].r > 0.51f && tinted[0].b > 0.51f, "color SDR colorTint makes white more magenta", describe(tinted[0]));
    }

    // ---- colorblind: simulation with the matrices of Machado et al., correction that makes confused colors differ
    if (selected("colorblind"))
    {
        auto srgbToLinear = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
        auto linearToSrgb = [](float c) {
            c = std::clamp(c, 0.0f, 1.0f);
            return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
        };
        // deuteranopia, as the shader simulates it, on SDR values
        const float deutan[3][3] = {{0.367322f, 0.860646f, -0.227968f}, {0.280085f, 0.672501f, 0.047413f}, {-0.011820f, 0.042940f, 0.968881f}};
        auto        seenByDeutan = [&](const Color& c) {
            const float l[3] = {srgbToLinear(c.r), srgbToLinear(c.g), srgbToLinear(c.b)};
            float       out[3];
            for (int r = 0; r < 3; r++)
                out[r] = linearToSrgb(deutan[r][0] * l[0] + deutan[r][1] * l[1] + deutan[r][2] * l[2]);
            return Color{out[0], out[1], out[2]};
        };
        auto distance = [](const Color& a, const Color& b) {
            return std::sqrt((a.r - b.r) * (a.r - b.r) + (a.g - b.g) * (a.g - b.g) + (a.b - b.b) * (a.b - b.b));
        };
        const auto& effect = effectNamed("colorblind");

        auto        simulate = configWith("colorblindType=deuteranopia;colorblindMode=simulate");
        const Image red      = gpu.run(effect.factory, sdr, flat({1.0f, 0.0f, 0.0f}), simulate.get());
        const Color expected = seenByDeutan({1.0f, 0.0f, 0.0f});
        check(distance(red[0], expected) < 3 * sdr.step, "colorblind SDR simulates deuteranopia",
              "red is " + describe(red[0]) + ", expected " + describe(expected));

        // a red and a green that look alike without green cones: corrected, they look different to them
        const Color reddish = {0.75f, 0.45f, 0.35f}, greenish = {0.55f, 0.55f, 0.33f};
        auto        correct = configWith("colorblindType=deutan;colorblindMode=correct");
        const Image a       = gpu.run(effect.factory, sdr, flat(reddish), correct.get());
        const Image b       = gpu.run(effect.factory, sdr, flat(greenish), correct.get());
        const float before  = distance(seenByDeutan(reddish), seenByDeutan(greenish));
        const float after   = distance(seenByDeutan(a[0]), seenByDeutan(b[0]));
        check(after > 1.5f * before, "colorblind SDR correction separates confused colors",
              "difference seen " + std::to_string(before) + " before, " + std::to_string(after) + " after");

        auto        gray   = configWith("colorblindType=achromatopsia;colorblindMode=simulate");
        const Image grayed = gpu.run(effect.factory, sdr, flat({0.8f, 0.2f, 0.4f}), gray.get());
        check(std::fabs(grayed[0].r - grayed[0].g) <= sdr.step && std::fabs(grayed[0].b - grayed[0].g) <= sdr.step, "colorblind SDR achromatopsia is gray",
              describe(grayed[0]));

        // HDR: a highlight keeps its light, gray stays gray at 1000 nits
        auto        protan = configWith("colorblindType=protanopia;colorblindMode=simulate");
        const Image high   = gpu.run(effect.factory, scrgb, flat({12.5f, 12.5f, 12.5f}), protan.get());
        check(finite(high) && std::fabs(high[0].g - 12.5f) < 0.02f * 12.5f && std::fabs(high[0].r - 12.5f) < 0.02f * 12.5f,
              "colorblind scRGB keeps a gray highlight", describe(high[0]));
        auto        tritan    = configWith("colorblindType=tritanopia");
        const Image pq        = gpu.run(fragmentFactory(colorblind_frag, colorblindConstants, 2), hdr10, flat({0.75f, 0.75f, 0.75f}), tritan.get());
        const Image pqColored = gpu.run(fragmentFactory(colorblind_frag, colorblindConstants, 2), hdr10, flat({0.75f, 0.6f, 0.4f}), tritan.get());
        check(std::fabs(pq[0].g - 0.75f) < 2 * hdr10.step && std::fabs(pq[0].b - 0.75f) < 2 * hdr10.step, "colorblind HDR10 keeps 1000-nit gray",
              describe(pq[0]));
        check(maxDifference(flat({0.75f, 0.6f, 0.4f}), pqColored, false) > 2 * hdr10.step && pqColored[0].r <= 1.0f,
              "colorblind HDR10 corrects colors of highlights", describe(pqColored[0]));
    }

    // ---- hdrtonemap: highlights above the screen's peak are rolled off to it, what is below the knee stays, raised blacks
    // become black, SDR images are passed on
    if (selected("hdrtonemap"))
    {
        auto pqOf = [](float nits) {
            const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
            const float y  = std::pow(std::max(nits, 0.0f) / 10000.0f, m1);
            return std::pow((c1 + c2 * y) / (1.0f + c3 * y), m2);
        };
        auto nitsOf = [](float signal) {
            const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
            const float p  = std::pow(std::clamp(signal, 0.0f, 1.0f), 1.0f / m2);
            return 10000.0f * std::pow(std::max(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
        };
        const auto pqFactory = fragmentFactory(hdrtonemap_frag, hdrToneMapConstants, 2);
        auto       screen    = configWith("hdrPeakBrightness=600");
        // HDR10: 4000 nits of the game fit below the screen's 600, 100 nits stay, the order of brightness stays
        const Image bright = gpu.run(pqFactory, hdr10, flat({pqOf(4000), pqOf(4000), pqOf(4000)}), screen.get());
        const Image peakIn = gpu.run(pqFactory, hdr10, flat({pqOf(10000), pqOf(10000), pqOf(10000)}), screen.get());
        const Image mid    = gpu.run(pqFactory, hdr10, flat({pqOf(100), pqOf(100), pqOf(100)}), screen.get());
        check(nitsOf(bright[0].g) < 600.0f && nitsOf(bright[0].g) > 450.0f && nitsOf(peakIn[0].g) <= 605.0f && nitsOf(peakIn[0].g) > nitsOf(bright[0].g),
              "hdrtonemap HDR10 rolls highlights off to the screen's peak",
              std::to_string(nitsOf(bright[0].g)) + " nits for 4000, " + std::to_string(nitsOf(peakIn[0].g)) + " for 10000");
        check(std::fabs(nitsOf(mid[0].g) - 100.0f) < 3.0f, "hdrtonemap HDR10 keeps what is below the knee", std::to_string(nitsOf(mid[0].g)) + " nits");
        // a colored highlight keeps its hue (the channels keep their ratios)
        const Image colored = gpu.run(pqFactory, hdr10, flat({pqOf(4000), pqOf(1000), pqOf(250)}), screen.get());
        const float ratio   = nitsOf(colored[0].g) / std::max(nitsOf(colored[0].r), 1e-3f);
        check(std::fabs(ratio - 0.25f) < 0.03f && nitsOf(colored[0].r) < 605.0f, "hdrtonemap HDR10 keeps the hue of highlights",
              "green/red " + std::to_string(ratio));
        // raised blacks, saturation
        auto        black = configWith("hdrBlackLevel=0.5");
        const Image gray  = gpu.run(pqFactory, hdr10, flat({pqOf(0.5f), pqOf(0.5f), pqOf(0.5f)}), black.get());
        check(nitsOf(gray[0].g) < 0.02f, "hdrtonemap HDR10 makes raised blacks black", std::to_string(nitsOf(gray[0].g)) + " nits");
        auto        flatColor = configWith("hdrSaturation=0");
        const Image grayed    = gpu.run(pqFactory, hdr10, flat({pqOf(300), pqOf(100), pqOf(50)}), flatColor.get());
        check(std::fabs(grayed[0].r - grayed[0].g) <= hdr10.step && std::fabs(grayed[0].b - grayed[0].g) <= hdr10.step,
              "hdrtonemap HDR10 saturation 0 is gray", describe(grayed[0]));
        // scRGB: 50.0 is 4000 nits
        const Image sc = gpu.run(fragmentFactory(hdrtonemap_frag, hdrToneMapConstants, 1), scrgb, flat({50.0f, 50.0f, 50.0f}), screen.get());
        check(finite(sc) && sc[0].g * 80.0f < 605.0f && sc[0].g * 80.0f > 450.0f, "hdrtonemap scRGB rolls highlights off",
              std::to_string(sc[0].g * 80.0f) + " nits");
        // SDR: as it is
        const Image picture = flat({0.9f, 0.4f, 0.1f});
        const Image sdrOut  = gpu.run(fragmentFactory(hdrtonemap_frag, hdrToneMapConstants, 0), sdr, picture, screen.get());
        check(maxDifference(picture, sdrOut, false) <= sdr.step, "hdrtonemap SDR is passed on", describe(sdrOut[0]));
    }

    // ---- every setting of every effect, in SDR and in both kinds of HDR: its lowest and its highest value and each of its
    // choices make different pictures of numbers, its default written out is the same as without it, and values beyond what
    // it takes give a picture, too
    // (once is enough: not again for the run in another language)
    if (selected("settings") && !std::getenv("VKPOST_TEST_LOCALE"))
    {
        // what a setting needs around it to show something
        const std::map<std::string, std::string> needs = {
            {"casAntiHalo", "casSharpness=2.5"}, {"casLumaOnly", "casSharpness=2"}, {"casDenoise", "casSharpness=2"}, {"rcasDenoise", "rcasSharpness=1"}, {"dlsDenoise", "dlsSharpness=1"},
            {"debandThreshold", "debandWeber=0.5"}, {"debandWeber", "debandThreshold=16"}, {"debandRange", "debandThreshold=16;debandWeber=0.5"},
            {"debandIterations", "debandThreshold=16;debandWeber=0.5;debandRange=24"}, {"lutInterpolation", "lutFile=" + work + "/product.cube;lutDither=off"},
            {"lutDither", "lutFile=" + work + "/half.cube"}, {"lutStrength", "lutFile=" + work + "/invert.cube"}, {"grainSize", "grainIntensity=1"}, {"grainColored", "grainIntensity=1"},
            {"vignetteSoftness", "vignetteStrength=1;vignetteRadius=0.3"}, {"vignetteRadius", "vignetteStrength=1"}, {"smaaCornerRounding", "smaaThreshold=0.01"}, {"smaaEdgeDetection", "smaaThreshold=0.03"}, {"smaaMaxSearchStepsDiag", "smaaThreshold=0.01"},
            {"smaaMaxSearchSteps", "smaaCornerRounding=0;smaaMaxSearchStepsDiag=0"}, {"hudShow", "hudAreas=0,0,50,50"}, {"hdrGamePeak", "hdrPeakBrightness=300"},
            {"taaSharpen", "taaBlend=0.9"}};
        // these need depth or moving pictures (above, and tests/settings_test.py)
        const std::vector<std::string> elsewhere = {"smaaDepthThreshold", "taaBlend",       "taaMotionEstimation", "hudDetect",
                                                    "hudSensitivity",     "oledDimming",    "oledDelay",           "oledShow"};
        // colors with fine and coarse structure, edges and gradients
        auto pattern = [](const Format& format) {
            const float most = &format == &scrgb ? 8.0f : &format == &hdr10 ? 0.85f : 1.0f;
            Image       image(size * size);
            for (uint32_t y = 0; y < size; y++)
                for (uint32_t x = 0; x < size; x++)
                {
                    Color c = {float(x) / size, float(y) / size, 1.0f - float(x + y) / (2 * size)};
                    if (x >= size / 2 && y < size / 2) // lines, strong ones at the top and faint ones at the bottom
                    {
                        const float contrast = 1.0f - 2.0f * float(y) / size;
                        c = (x * 2 + y / 3) % 24 < 12 ? Color{0.05f, 0.06f, 0.05f} : Color{0.05f + 0.65f * contrast, 0.06f + 0.54f * contrast, 0.05f + 0.45f * contrast};
                    }
                    else if (x < size / 2 && y >= size / 2) // noise
                        c = {0.4f + 0.05f * ((x * 7 + y * 13) % 5), 0.5f + 0.04f * ((x * 3 + y * 5) % 7), 0.45f};
                    else if (x >= size / 2) // bands, one step of 8 bits each
                        c = {0.3f + float(x / 6) / 255.0f, 0.3f + float(x / 6) / 255.0f, 0.3f + float(y / 6) / 255.0f};
                    image[y * size + x] = {c.r * most, c.g * most, c.b * most};
                }
            return image;
        };
        for (const auto& effect : effects)
        {
            for (const Format* format : {&sdr, &scrgb, &hdr10})
            {
                // the encoding that the layer tells the effects that have one
                Gpu::Factory factory = effect.factory;
                const std::string effectName = effect.name;
                if (format == &hdr10 && effectName == "colorblind")
                    factory = fragmentFactory(colorblind_frag, colorblindConstants, 2);
                else if (format == &hdr10 && effectName == "hdrtonemap")
                    factory = fragmentFactory(hdrtonemap_frag, hdrToneMapConstants, 2);
                else if (format == &hdr10 && effectName == "nis")
                    factory = fragmentFactory(nis_frag, nisConstants, 2);
                else if (format == &hdr10 && (effectName == "taa" || effectName == "cmaa2" || effectName == "hud" || effectName == "oled"))
                    factory = reshadeFactory(effectName, VK_COLOR_SPACE_HDR10_ST2084_EXT);
                if (effectName == "hdrtonemap" && format == &sdr)
                    continue; // (nothing to do)
                const Image input = pattern(*format);
                auto        defaults = configWith("");
                for (const Setting& setting : builtinSettings(defaults.get(), effectName, effectName))
                {
                    if (std::find(elsewhere.begin(), elsewhere.end(), setting.key) != elsewhere.end() || (setting.key == "lutDither" && format == &scrgb))
                        continue; // (float numbers have no steps to dither)
                    const auto        need = needs.find(setting.key);
                    const std::string base = need != needs.end() ? need->second : effectName == "lut" ? "lutFile=" + work + "/invert.cube" : std::string();
                    auto picture = [&](const std::string& value) {
                        auto config = configWith(base + (value.empty() ? "" : ";" + setting.key + "=" + value));
                        return gpu.runFrames(factory, *format, input, config.get(), 3).back();
                    };
                    std::vector<std::string> values = setting.choices;
                    if (setting.type == Setting::Type::Bool)
                        values = {"off", "on"};
                    else if (values.empty())
                        values = {numberText(setting.min, 6), numberText(setting.max, 6)};
                    const std::string  name = effectName + " " + format->name + " " + setting.key;
                    std::vector<Image> pictures;
                    std::string        problem;
                    for (const auto& value : values)
                    {
                        if (value == "depth") // (there is none here)
                            continue;
                        pictures.push_back(picture(value));
                        if (!finite(pictures.back()))
                            problem += value + " isn't a picture of numbers; ";
                        if (pictures.size() > 1 && maxDifference(pictures[pictures.size() - 2], pictures.back(), false) <= 0.4f * format->step)
                            problem += value + " is like the value before it; ";
                    }
                    const bool moves = effectName == "grain";
                    if (!moves && maxDifference(picture(""), picture(setting.configValue()), false) > 0.0f)
                        problem += "its default, " + setting.configValue() + ", isn't what it is without it; ";
                    if (setting.type == Setting::Type::Float || setting.type == Setting::Type::Int)
                        for (const char* value : {"-1e9", "1e9", "-0.0001", "1e-9"})
                            if (!finite(picture(value)))
                                problem += std::string(value) + " isn't a picture of numbers; ";
                    check(problem.empty(), name + " does something", problem);
                }
            }
        }
    }

    std::filesystem::remove_all(work);
    std::printf("%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
