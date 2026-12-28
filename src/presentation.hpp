#ifndef PRESENTATION_HPP_INCLUDED
#define PRESENTATION_HPP_INCLUDED

#include <cstdint>
#include <string>
#include <vector>

namespace vkPost
{
    class Config;

    // Frames vkPost presents between the game's, on screens of a higher refresh rate than the game's frame rate:
    // - bfi = on: black frame insertion, bfiFrames (1 to 3) black frames after each of the game's frames, against the blur
    //   of a frame held on the screen
    // - crtBeam = on: the CRT beam simulator, each frame shown as crtBeamFrames (2 to 8) subframes in which a band of
    //   rows moving down lights the picture, like a CRT
    // - frameGeneration = on: a frame between the last frame and this one, presented before this one (twice the frames)
    // Only one at a time (frameGeneration before crtBeam before bfi). extraFrames: presented by vkPost per game frame.
    struct PresentationMode
    {
        enum Kind
        {
            None,
            BlackFrames,
            CrtBeam,
            FrameGeneration,
        };
        Kind     kind        = None;
        uint32_t extraFrames = 0;
        float    crtGamma    = 2.2f;

        bool operator==(const PresentationMode& other) const
        {
            return kind == other.kind && extraFrames == other.extraFrames;
        }
        bool operator!=(const PresentationMode& other) const
        {
            return !(*this == other);
        }
        // for messages: "black frame insertion" ...
        std::string name() const;
        // the frames shown per game frame: "2x" ...
        std::string rate() const;
    };

    // the configured mode; errors: what was wrong (several of them on, values out of range)
    PresentationMode configuredPresentation(Config* config, std::vector<std::string>* errors = nullptr);
} // namespace vkPost

#endif // PRESENTATION_HPP_INCLUDED
