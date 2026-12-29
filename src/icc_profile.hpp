#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "effect_params.hpp"

namespace vkPost
{
    // A display's ICC profile (v2 or v4) of the matrix/shaper kind that calibration software writes: the primaries
    // (rXYZ, gXYZ, bXYZ in the D50 connection space), a tone curve per channel (rTRC, gTRC, bTRC) and the calibration
    // curves for the graphics card (vcgt) if there are any. LUT-based profiles without the matrix tags can't be read:
    // export a 3D LUT (.cube) for them from the calibration software instead.
    struct IccProfile
    {
        std::string                          description;
        std::array<std::array<double, 3>, 3> toXyz = {};  // linear display RGB to XYZ (D50), the columns are r, g, b
        std::array<std::vector<double>, 3>   curves;      // the tone curves: linear light at evenly spaced inputs 0..1
        std::array<std::vector<double>, 3>   calibration; // vcgt: the output at evenly spaced inputs 0..1, empty if none
    };

    // reads a profile; throws std::runtime_error with a message for the user
    IccProfile readIccProfile(const std::string& path);
    IccProfile parseIccProfile(const std::vector<uint8_t>& data);

    // The 3D LUT that shows the game's sRGB colors as the profile describes the screen: sRGB to XYZ, into the screen's
    // linear RGB (out of gamut clipped), through the inverse tone curves and, with calibration, the vcgt curves.
    // size^3 entries like a .cube (red fastest).
    LutData screenProfileLut(const IccProfile& profile, bool calibration, int size = 33);

    // The screen profile of the window's monitor: screenProfile.<monitor> (e.g. screenProfile.DP-1) if the monitor's name
    // is known and the option is set, else screenProfile; an ICC profile (.icc, .icm) or a 3D LUT (.cube, .png). Empty if
    // none is set. screenProfileCurves = off leaves out an ICC profile's calibration curves (when the desktop loads
    // them into the graphics card already).
    std::string screenProfileFile(Config* config, const std::string& monitor);
    // the LUT for that file; throws std::runtime_error with a message for the user
    LutData loadScreenProfile(Config* config, const std::string& file);

    // The effects with the screen profile at the end, for a picture in SDR: added when a screen profile is set and
    // screenprofile isn't in the effects already (the calibration of the screen comes after what the effects do).
    std::vector<std::string> withScreenProfile(Config* config, std::vector<std::string> effects, const std::string& monitor);
} // namespace vkPost
