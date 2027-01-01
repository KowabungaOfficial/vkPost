#include "icc_profile.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>

#include "config.hpp"
#include "number_text.hpp"

namespace vkPost
{
    namespace
    {
        // the offsets come from the file: checked in 64 bits, also in the 32-bit build where size_t would wrap around
        uint32_t be32(const std::vector<uint8_t>& d, uint64_t at)
        {
            if (at + 4 > d.size())
                throw std::runtime_error("the profile is cut off");
            return uint32_t(d[at]) << 24 | uint32_t(d[at + 1]) << 16 | uint32_t(d[at + 2]) << 8 | d[at + 3];
        }

        uint16_t be16(const std::vector<uint8_t>& d, uint64_t at)
        {
            if (at + 2 > d.size())
                throw std::runtime_error("the profile is cut off");
            return uint16_t(d[at] << 8 | d[at + 1]);
        }

        double s15Fixed16(const std::vector<uint8_t>& d, uint64_t at)
        {
            return double(int32_t(be32(d, at))) / 65536.0;
        }

        std::string signature(const std::vector<uint8_t>& d, uint64_t at)
        {
            if (at + 4 > d.size())
                throw std::runtime_error("the profile is cut off");
            return std::string(reinterpret_cast<const char*>(&d[at]), 4);
        }

        struct Tag
        {
            uint64_t offset;
            uint64_t size;
        };

        // samples of a curve, linear interpolation in between
        double sample(const std::vector<double>& curve, double x)
        {
            if (curve.empty())
                return x;
            x              = (std::isnan(x) ? 0.0 : std::clamp(x, 0.0, 1.0)) * double(curve.size() - 1);
            const size_t i = std::min(size_t(x), curve.size() - 1);
            const size_t j = std::min(i + 1, curve.size() - 1);
            const double t = x - double(i);
            return curve[i] * (1.0 - t) + curve[j] * t;
        }

        // the input of a rising curve for an output (the largest rise if it isn't strictly rising)
        double inverse(const std::vector<double>& curve, double y)
        {
            if (curve.empty())
                return y;
            if (y <= curve.front())
                return 0.0;
            if (y >= curve.back())
                return 1.0;
            const auto   it   = std::lower_bound(curve.begin(), curve.end(), y);
            const size_t j    = size_t(it - curve.begin());
            const size_t i    = j ? j - 1 : 0;
            const double span = curve[j] - curve[i];
            const double t    = span > 0.0 ? (y - curve[i]) / span : 0.0;
            return (double(i) + t) / double(curve.size() - 1);
        }

        constexpr size_t curveSamples = 4096;

        // curv or para: linear light at curveSamples inputs
        std::vector<double> readCurve(const std::vector<uint8_t>& d, const Tag& tag, const char* name)
        {
            const std::string   type = signature(d, tag.offset);
            std::vector<double> curve(curveSamples);
            auto                fill = [&](auto f) {
                for (size_t i = 0; i < curveSamples; i++)
                {
                    // not a number (a parametric curve of a negative number to a fractional power) is 0
                    const double value = f(double(i) / double(curveSamples - 1));
                    curve[i]           = std::isnan(value) ? 0.0 : std::clamp(value, 0.0, 1.0);
                }
            };
            if (type == "curv")
            {
                const uint32_t count = be32(d, tag.offset + 8);
                if (count == 0)
                    fill([](double x) { return x; });
                else if (count == 1)
                {
                    const double gamma = be16(d, tag.offset + 12) / 256.0;
                    fill([gamma](double x) { return std::pow(x, gamma); });
                }
                else
                {
                    // the table has to fit into the tag (a broken count asked for gigabytes)
                    if (12 + 2 * uint64_t(count) > tag.size)
                        throw std::runtime_error(std::string(name) + "'s curve has more entries than fit into it");
                    std::vector<double> table(count);
                    for (uint32_t i = 0; i < count; i++)
                        table[i] = be16(d, tag.offset + 12 + 2 * uint64_t(i)) / 65535.0;
                    fill([&](double x) { return sample(table, x); });
                }
            }
            else if (type == "para")
            {
                const uint16_t   function     = be16(d, tag.offset + 8);
                static const int parameters[] = {1, 3, 4, 5, 7};
                if (function > 4)
                    throw std::runtime_error(std::string(name) + " has a parametric curve of an unknown type");
                double p[7] = {};
                for (int i = 0; i < parameters[function]; i++)
                    p[i] = s15Fixed16(d, tag.offset + 12 + 4 * uint64_t(i));
                const double g = p[0], a = p[1], b = p[2], c = p[3], dd = p[4];
                switch (function)
                {
                    case 0: fill([=](double x) { return std::pow(x, g); }); break;
                    case 1: fill([=](double x) { return x >= -b / a ? std::pow(a * x + b, g) : 0.0; }); break;
                    case 2: fill([=](double x) { return x >= -b / a ? std::pow(a * x + b, g) + c : c; }); break;
                    case 3: fill([=](double x) { return x >= dd ? std::pow(a * x + b, g) : c * x; }); break;
                    case 4:
                    {
                        const double d4 = p[4], e4 = p[5], f4 = p[6];
                        fill([=](double x) { return x >= d4 ? std::pow(a * x + b, g) + e4 : c * x + f4; });
                        break;
                    }
                }
            }
            else
            {
                throw std::runtime_error(std::string(name) + " is a " + type + " curve, not curv or para");
            }
            return curve;
        }

        // vcgt (Apple's): a table per channel, or gamma, minimum and maximum
        std::array<std::vector<double>, 3> readCalibration(const std::vector<uint8_t>& d, const Tag& tag)
        {
            std::array<std::vector<double>, 3> curves;
            const uint32_t                     kind = be32(d, tag.offset + 8);
            if (kind == 0)
            {
                const uint16_t channels = be16(d, tag.offset + 12), count = be16(d, tag.offset + 14), bytes = be16(d, tag.offset + 16);
                if ((channels != 1 && channels != 3) || count < 2 || (bytes != 1 && bytes != 2))
                    throw std::runtime_error("the vcgt tag has a table vkPost can't read");
                uint64_t at = tag.offset + 18;
                for (int c = 0; c < channels; c++)
                {
                    curves[c].resize(count);
                    for (uint16_t i = 0; i < count; i++, at += bytes)
                        curves[c][i] =
                            bytes == 2 ? be16(d, at) / 65535.0 : (at < d.size() ? d[at] / 255.0 : throw std::runtime_error("the profile is cut off"));
                }
                if (channels == 1)
                    curves[1] = curves[2] = curves[0];
            }
            else if (kind == 1)
            {
                for (int c = 0; c < 3; c++)
                {
                    const double gamma = s15Fixed16(d, tag.offset + 12 + 12 * uint64_t(c));
                    const double low   = s15Fixed16(d, tag.offset + 16 + 12 * uint64_t(c));
                    const double high  = s15Fixed16(d, tag.offset + 20 + 12 * uint64_t(c));
                    curves[c].resize(256);
                    for (int i = 0; i < 256; i++)
                        curves[c][i] = low + (high - low) * std::pow(i / 255.0, gamma);
                }
            }
            else
            {
                throw std::runtime_error("the vcgt tag is of an unknown kind");
            }
            return curves;
        }

        std::string readDescription(const std::vector<uint8_t>& d, const Tag& tag)
        {
            const std::string type = signature(d, tag.offset);
            if (type == "desc")
            {
                const uint32_t length = be32(d, tag.offset + 8);
                if (tag.offset + 12 + length > d.size() || length == 0)
                    return "";
                return std::string(reinterpret_cast<const char*>(&d[size_t(tag.offset + 12)]), length - 1);
            }
            if (type == "mluc")
            {
                // the first record, UTF-16BE: the ASCII characters of it
                const uint32_t records = be32(d, tag.offset + 8);
                if (records == 0)
                    return "";
                const uint32_t length = be32(d, tag.offset + 20), offset = be32(d, tag.offset + 24);
                std::string    text;
                for (uint64_t i = 0; i + 1 < length && tag.offset + offset + i + 1 < d.size(); i += 2)
                {
                    const uint16_t c = be16(d, tag.offset + offset + i);
                    text += c >= 0x20 && c < 0x7F ? char(c) : '?';
                }
                return text;
            }
            return "";
        }

        // 3x3 matrices
        using Matrix = std::array<std::array<double, 3>, 3>;

        Matrix multiply(const Matrix& a, const Matrix& b)
        {
            Matrix m = {};
            for (int r = 0; r < 3; r++)
                for (int c = 0; c < 3; c++)
                    for (int k = 0; k < 3; k++)
                        m[r][c] += a[r][k] * b[k][c];
            return m;
        }

        bool invert(const Matrix& m, Matrix& out)
        {
            const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                               + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            if (std::fabs(det) < 1e-12)
                return false;
            out[0] = {(m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det,
                      (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det,
                      (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det};
            out[1] = {(m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det,
                      (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det,
                      (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det};
            out[2] = {(m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det,
                      (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det,
                      (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det};
            return true;
        }

        double srgbDecode(double v)
        {
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        }

        std::string lower(std::string text)
        {
            text = lowerCase(text);
            return text;
        }
    } // namespace

    IccProfile parseIccProfile(const std::vector<uint8_t>& d)
    {
        if (d.size() < 132 || signature(d, 36) != "acsp")
            throw std::runtime_error("not an ICC profile");
        if (signature(d, 16) != "RGB ")
            throw std::runtime_error("not an RGB profile (it is for " + signature(d, 16) + ")");
        if (signature(d, 20) != "XYZ ")
            throw std::runtime_error("the profile's connection space is " + signature(d, 20) + ", vkPost reads XYZ ones");

        std::map<std::string, Tag> tags;
        const uint32_t             count = be32(d, 128);
        if (count > 1000)
            throw std::runtime_error("the profile has " + std::to_string(count) + " tags, it is broken");
        for (uint32_t i = 0; i < count; i++)
        {
            const uint64_t    at   = 132 + 12 * uint64_t(i);
            const std::string name = signature(d, at);
            const Tag         tag  = {be32(d, at + 4), be32(d, at + 8)};
            if (tag.offset + tag.size > d.size() || tag.size < 8)
                throw std::runtime_error("the profile's " + name + " tag is outside of the file");
            tags[name] = tag;
        }

        IccProfile profile;
        if (tags.count("desc"))
            profile.description = readDescription(d, tags["desc"]);
        const char* columns[3] = {"rXYZ", "gXYZ", "bXYZ"};
        const char* trcs[3]    = {"rTRC", "gTRC", "bTRC"};
        for (int c = 0; c < 3; c++)
        {
            if (!tags.count(columns[c]) || !tags.count(trcs[c]))
                throw std::runtime_error("not a matrix/shaper profile (no rXYZ and rTRC tags, a LUT-based one): export a 3D LUT (.cube) from the "
                                         "calibration software and set screenProfile to it");
            const Tag& tag = tags[columns[c]];
            if (signature(d, tag.offset) != "XYZ ")
                throw std::runtime_error(std::string(columns[c]) + " isn't an XYZ tag");
            for (int r = 0; r < 3; r++)
                profile.toXyz[r][c] = s15Fixed16(d, tag.offset + 8 + 4 * uint64_t(r));
            profile.curves[c] = readCurve(d, tags[trcs[c]], trcs[c]);
        }
        if (tags.count("vcgt"))
            profile.calibration = readCalibration(d, tags["vcgt"]);
        return profile;
    }

    IccProfile readIccProfile(const std::string& path)
    {
        // (reading a named pipe would wait for ever, and some devices never end)
        std::error_code ignored;
        if (std::filesystem::exists(path, ignored) && !std::filesystem::is_regular_file(path, ignored))
            throw std::runtime_error(path + " isn't a file");
        std::ifstream file(path, std::ios::binary);
        if (!file)
            throw std::runtime_error("can't read " + path);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        try
        {
            return parseIccProfile(data);
        }
        catch (const std::exception& e)
        {
            throw std::runtime_error(path + ": " + e.what());
        }
    }

    LutData screenProfileLut(const IccProfile& profile, bool calibration, int size)
    {
        // sRGB (D65) to XYZ adapted to D50 with Bradford, the connection space of the profile
        const Matrix srgbToXyzD50 = {{{0.4360747, 0.3850649, 0.1430804}, {0.2225045, 0.7168786, 0.0606169}, {0.0139322, 0.0971045, 0.7141733}}};
        Matrix       xyzToScreen;
        if (!invert(profile.toXyz, xyzToScreen))
            throw std::runtime_error("the profile's primaries can't be inverted");
        const Matrix toScreen = multiply(xyzToScreen, srgbToXyzD50);

        LutData lut;
        lut.size = size;
        lut.png  = false;
        lut.rgba.reserve(size_t(size) * size * size * 4);
        for (int b = 0; b < size; b++)
        {
            for (int g = 0; g < size; g++)
            {
                for (int r = 0; r < size; r++)
                {
                    const double in[3] = {srgbDecode(double(r) / (size - 1)), srgbDecode(double(g) / (size - 1)), srgbDecode(double(b) / (size - 1))};
                    for (int c = 0; c < 3; c++)
                    {
                        // out of the screen's gamut: clipped
                        const double linear = std::clamp(toScreen[c][0] * in[0] + toScreen[c][1] * in[1] + toScreen[c][2] * in[2], 0.0, 1.0);
                        double       value  = inverse(profile.curves[c], linear);
                        if (calibration && !profile.calibration[c].empty())
                            value = sample(profile.calibration[c], value);
                        // what the graphics card's output can be: 0 to 1 (vcgt formulas can go outside or be no number)
                        lut.rgba.push_back(halfFloat(float(std::isnan(value) ? 0.0 : std::clamp(value, 0.0, 1.0))));
                    }
                    lut.rgba.push_back(halfFloat(1.0f));
                }
            }
        }
        return lut;
    }

    std::string screenProfileFile(Config* config, const std::string& monitor)
    {
        // ~/ is the home folder
        auto expand = [](const std::string& path) {
            const char* home = std::getenv("HOME");
            return path.rfind("~/", 0) == 0 && home ? std::string(home) + path.substr(1) : path;
        };
        if (!monitor.empty())
        {
            const std::string own = config->getOption<std::string>("screenProfile." + monitor, "");
            if (!own.empty())
                return lower(own) == "off" || lower(own) == "none" ? "" : expand(own);
        }
        const std::string file = config->getOption<std::string>("screenProfile", "");
        return lower(file) == "off" || lower(file) == "none" ? "" : expand(file);
    }

    std::vector<std::string> withScreenProfile(Config* config, std::vector<std::string> effects, const std::string& monitor)
    {
        const bool listed =
            std::any_of(effects.begin(), effects.end(), [&](const std::string& e) { return builtinEffectName(config, e) == "screenprofile"; });
        if (!listed && !screenProfileFile(config, monitor).empty())
            effects.push_back("screenprofile");
        return effects;
    }

    LutData loadScreenProfile(Config* config, const std::string& file)
    {
        const std::string name = lower(file);
        auto              ends = [&](const char* suffix) {
            const size_t n = std::strlen(suffix);
            return name.size() >= n && name.compare(name.size() - n, n, suffix) == 0;
        };
        LutData lut;
        if (ends(".cube") || ends(".png"))
            lut = loadLutFile(file);
        else
            lut = screenProfileLut(readIccProfile(file), config->getOption<bool>("screenProfileCurves", true));
        lut.dither      = true;
        lut.tetrahedral = true;
        lut.strength    = 1.0f;
        return lut;
    }
} // namespace vkPost
