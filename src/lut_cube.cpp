#include "lut_cube.hpp"

#include "logger.hpp"

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace vkPost
{
    LutCube::LutCube()
    {
    }

    LutCube::LutCube(const std::string& file)
    {
        std::ifstream cubeStream(file);
        if (!cubeStream.good())
        {
            throw std::runtime_error("lut cube file " + file + " does not exist or can't be read");
        }

        std::string line;

        while (std::getline(cubeStream, line))
        {
            parseLine(line);
        }

        if (size == 0)
        {
            throw std::runtime_error("lut cube file " + file + " has no LUT_3D_SIZE, only 3D cube LUTs are supported");
        }
        if (entriesRead != (size_t) size * size * size)
        {
            throw std::runtime_error("lut cube file " + file + " has " + std::to_string(entriesRead) + " entries, expected "
                                     + std::to_string(size * size * size));
        }
    }

    void LutCube::parseLine(const std::string& line)
    {
        // Always parse numbers like C does: the game may have set a locale where the decimal separator is a comma
        std::istringstream stream(line);
        stream.imbue(std::locale::classic());

        std::string keyword;
        if (!(stream >> keyword) || keyword[0] == '#')
        {
            return;
        }

        if (keyword == "LUT_3D_SIZE")
        {
            int newSize = 0;
            if (!(stream >> newSize) || newSize < 2 || newSize > 256)
            {
                throw std::runtime_error("invalid LUT_3D_SIZE in lut cube file");
            }
            size      = newSize;
            colorCube = std::vector<unsigned char>((size_t) size * size * size * 4, 255);
            colorCubeFloat = std::vector<float>((size_t) size * size * size * 4, 1.0f);
            return;
        }
        if (keyword == "LUT_1D_SIZE")
        {
            throw std::runtime_error("1D cube LUTs are not supported, please use a 3D LUT");
        }
        if (keyword == "DOMAIN_MIN")
        {
            stream >> minX >> minY >> minZ;
            return;
        }
        if (keyword == "DOMAIN_MAX")
        {
            stream >> maxX >> maxY >> maxZ;
            return;
        }

        // data lines start with a number, keywords like TITLE are skipped
        char first = keyword[0];
        if (!(std::isdigit((unsigned char) first) || first == '-' || first == '+' || first == '.'))
        {
            return;
        }

        std::istringstream dataStream(line);
        dataStream.imbue(std::locale::classic());
        float r, g, b;
        if (!(dataStream >> r >> g >> b))
        {
            throw std::runtime_error("invalid line in lut cube file: " + line);
        }
        if (size == 0)
        {
            throw std::runtime_error("lut cube file has data before LUT_3D_SIZE");
        }
        if (entriesRead >= (size_t) size * size * size)
        {
            throw std::runtime_error("lut cube file has more entries than LUT_3D_SIZE allows");
        }

        writeColor(entriesRead, toByte(r, minX, maxX), toByte(g, minY, maxY), toByte(b, minZ, maxZ));
        auto normalize = [](float value, float min, float max) {
            const float range = max - min;
            return std::clamp(range != 0.0f ? (value - min) / range : 0.0f, 0.0f, 1.0f);
        };
        colorCubeFloat[entriesRead * 4 + 0] = normalize(r, minX, maxX);
        colorCubeFloat[entriesRead * 4 + 1] = normalize(g, minY, maxY);
        colorCubeFloat[entriesRead * 4 + 2] = normalize(b, minZ, maxZ);
        entriesRead++;
    }

    unsigned char LutCube::toByte(float value, float min, float max)
    {
        float range = max - min;
        float normalized = range != 0.0f ? (value - min) / range : 0.0f;
        normalized = std::clamp(normalized, 0.0f, 1.0f);
        return (unsigned char) std::lround(normalized * 255.0f);
    }

    void LutCube::writeColor(size_t index, unsigned char r, unsigned char g, unsigned char b)
    {
        // entries are ordered with red changing fastest, which is exactly the memory layout of the 3D image
        static const size_t colorSize = 4; // 4 bytes per point in the cube, rgba

        size_t location = index * colorSize;

        colorCube[location + 0] = r;
        colorCube[location + 1] = g;
        colorCube[location + 2] = b;
    }
} // namespace vkPost
