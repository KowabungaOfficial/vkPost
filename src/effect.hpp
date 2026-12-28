#ifndef EFFECT_HPP_INCLUDED
#define EFFECT_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>

#include "vulkan_include.hpp"
#include "settings.hpp"

namespace vkPost
{
    class Effect
    {
    public:
        void virtual applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) = 0;
        // called once per frame before the command buffer of imageIndex is submitted, after its previous submission finished
        void virtual updateEffect(uint32_t /*imageIndex*/){};
        void virtual useDepthImage(VkImageView depthImageView){};
        // the effect reads the depth buffer (depthCapture): it is made readable for the effects only then
        virtual bool usesDepth() const { return false; }
        // work that runs once, before the first frame with the effect (ReShade techniques that only fill textures):
        // recordSetup records it in a command buffer that is submitted before the effect's own one
        bool virtual needsSetup() { return false; }
        void virtual recordSetup(uint32_t /*imageIndex*/, VkCommandBuffer /*commandBuffer*/){};
        // the settings of a ReShade or RetroArch shader, for the settings menu (built-in effects' come from the config)
        virtual const std::vector<Setting>* settings() const { return nullptr; }
        // effects that record new commands every frame (a RetroArch shader's filter chain): the chain's command buffer of
        // an image is recorded again before each of its submissions
        virtual bool recordsEveryFrame() const { return false; }
        // takes the config's new settings without being built again (RetroArch parameters); false: build it again
        virtual bool updateSettings(class Config* /*config*/) { return false; }
        virtual ~Effect(){};

    private:
    };
} // namespace vkPost

#endif // EFFECT_HPP_INCLUDED
