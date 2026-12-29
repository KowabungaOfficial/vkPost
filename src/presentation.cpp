#include "presentation.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "config.hpp"

namespace vkPost
{
    std::string PresentationMode::name() const
    {
        switch (kind)
        {
            case BlackFrames: return "black frame insertion";
            case CrtBeam: return "the CRT beam simulator";
            case FrameGeneration: return adaptive ? "adaptive frame generation" : "frame generation";
            default: return "no extra frames";
        }
    }

    std::string PresentationMode::rate() const
    {
        return (adaptive ? "up to " : "") + std::to_string(extraFrames + 1) + "x";
    }

    uint32_t adaptiveFrameRate(double gameFrameNs, double refreshHz, uint32_t most, uint32_t current)
    {
        most = std::max(1u, most);
        if (gameFrameNs <= 0.0 || refreshHz <= 0.0)
            return std::clamp<uint32_t>(current, 1, most);
        // how many refreshes a game frame takes: that many frames fit (a game a little faster than that, by up to 5%, is
        // slowed to it by vsync, which is hardly seen; one at exactly half the refresh rate measures either side of 2)
        const double refreshes = gameFrameNs * refreshHz / 1e9;
        uint32_t     wanted    = uint32_t(std::clamp(std::floor(refreshes + 0.05), 1.0, double(most)));
        // fewer only once the game is clearly faster than the current number fits: the margin against switching back and
        // forth around one number
        if (current >= 1 && current <= most && wanted < current && refreshes > double(current) - 0.12)
            wanted = current;
        return wanted;
    }

    PresentationMode configuredPresentation(Config* config, std::vector<std::string>* errors)
    {
        // frameGeneration: off, on (2), 2, 3, 4 or adaptive
        std::string generation = config->getOption<std::string>("frameGeneration", "off");
        std::transform(generation.begin(), generation.end(), generation.begin(), [](unsigned char c) { return std::tolower(c); });
        uint32_t generated = 0;
        bool     adaptive  = false;
        if (generation == "on" || generation == "true" || generation == "yes" || generation == "1" || generation == "2" || generation == "2x")
            generated = 1;
        else if (generation == "3" || generation == "3x")
            generated = 2;
        else if (generation == "4" || generation == "4x")
            generated = 3;
        else if (generation == "adaptive" || generation == "auto")
        {
            adaptive       = true;
            const int most = config->getOption<int>("frameGenerationMax", 4);
            if (errors && (most < 2 || most > 4))
                errors->push_back("frameGenerationMax: " + std::to_string(most) + " is not 2 to 4");
            generated = uint32_t(std::clamp(most, 2, 4) - 1);
        }
        else if (!(generation == "off" || generation == "false" || generation == "no" || generation == "0" || generation.empty()))
        {
            if (errors)
                errors->push_back("frameGeneration is off, on, 3, 4 or adaptive, not " + generation);
        }
        const bool frameGeneration = generated > 0;
        const bool crtBeam         = config->getOption<bool>("crtBeam", false);
        const bool bfi             = config->getOption<bool>("bfi", false);
        if (errors && int(frameGeneration) + int(crtBeam) + int(bfi) > 1)
            errors->push_back(std::string("only one of frameGeneration, crtBeam and bfi can be on, ")
                              + (frameGeneration ? "frameGeneration" : "crtBeam") + " is used");

        PresentationMode mode;
        if (frameGeneration)
        {
            mode.kind        = PresentationMode::FrameGeneration;
            mode.extraFrames = generated;
            mode.adaptive    = adaptive;
        }
        else if (crtBeam)
        {
            const int frames = config->getOption<int>("crtBeamFrames", 2);
            if (errors && (frames < 2 || frames > 8))
                errors->push_back("crtBeamFrames: " + std::to_string(frames) + " is not 2 to 8");
            mode.kind        = PresentationMode::CrtBeam;
            mode.extraFrames = uint32_t(std::clamp(frames, 2, 8) - 1);
            mode.crtGamma    = std::clamp(config->getOption<float>("crtBeamGamma", 2.2f), 1.0f, 3.0f);
        }
        else if (bfi)
        {
            const int frames = config->getOption<int>("bfiFrames", 1);
            if (errors && (frames < 1 || frames > 3))
                errors->push_back("bfiFrames: " + std::to_string(frames) + " is not 1 to 3");
            mode.kind        = PresentationMode::BlackFrames;
            mode.extraFrames = uint32_t(std::clamp(frames, 1, 3));
        }
        return mode;
    }
} // namespace vkPost
