#include "presentation.hpp"

#include <algorithm>

#include "config.hpp"

namespace vkPost
{
    std::string PresentationMode::name() const
    {
        switch (kind)
        {
            case BlackFrames: return "black frame insertion";
            case CrtBeam: return "the CRT beam simulator";
            case FrameGeneration: return "frame generation";
            default: return "no extra frames";
        }
    }

    std::string PresentationMode::rate() const
    {
        return std::to_string(extraFrames + 1) + "x";
    }

    PresentationMode configuredPresentation(Config* config, std::vector<std::string>* errors)
    {
        const bool frameGeneration = config->getOption<bool>("frameGeneration", false);
        const bool crtBeam         = config->getOption<bool>("crtBeam", false);
        const bool bfi             = config->getOption<bool>("bfi", false);
        if (errors && int(frameGeneration) + int(crtBeam) + int(bfi) > 1)
            errors->push_back(std::string("only one of frameGeneration, crtBeam and bfi can be on, ")
                              + (frameGeneration ? "frameGeneration" : "crtBeam") + " is used");

        PresentationMode mode;
        if (frameGeneration)
        {
            mode.kind        = PresentationMode::FrameGeneration;
            mode.extraFrames = 1;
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
