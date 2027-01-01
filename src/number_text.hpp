#pragma once

#include <algorithm>
#include <ios>
#include <locale>
#include <sstream>
#include <string>

namespace vkPost
{
    // Numbers and letters as they are in configs and shaders, whatever language the game has set for its process: printf and
    // the streams would write 0,7 in a German one (0٫7 in a Persian one), and std::tolower leaves the I in a Turkish one.

    // like "%.<digits>g", with fixed: "%.<digits>f", with scientific: "%.<digits>e"
    inline std::string numberText(double value, int digits, std::ios_base::fmtflags format = std::ios_base::fmtflags())
    {
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        stream.setf(format, std::ios_base::floatfield);
        stream.precision(digits);
        stream << value;
        return stream.str();
    }

    inline char lowerCase(char c)
    {
        return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    }
    inline std::string lowerCase(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](char c) { return lowerCase(c); });
        return text;
    }

    inline bool isBlank(char c)
    {
        return c == ' ' || (c >= '\t' && c <= '\r');
    }
} // namespace vkPost
