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
    // - frameGeneration = on (or 2), 3, 4: one, two or three frames between the last frame and this one, presented before
    //   this one (two, three or four times the frames); adaptive: as many as fit the screen's refresh rate, up to four
    //   times (frameGenerationMax), chosen again while the game runs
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
        uint32_t extraFrames = 0; // the most there are (frame generation's adaptive mode chooses fewer)
        float    crtGamma    = 2.2f;
        bool     adaptive    = false; // frameGeneration = adaptive

        // whether a swapchain made for one of them fits the other (crtGamma is only the shader's)
        bool operator==(const PresentationMode& other) const
        {
            return kind == other.kind && extraFrames == other.extraFrames && adaptive == other.adaptive;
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

    // frame generation's adaptive mode: the frames to show per game frame (1 to most, 1 is none generated) for a game that
    // takes gameFrameNs to make a frame, on a screen of refreshHz; fewer than current only once the game is clearly faster
    // than current fits (a margin against switching back and forth)
    uint32_t adaptiveFrameRate(double gameFrameNs, double refreshHz, uint32_t most, uint32_t current);
} // namespace vkPost

#endif // PRESENTATION_HPP_INCLUDED
