#ifndef LUT_CUBE_HPP_INCLUDED
#define LUT_CUBE_HPP_INCLUDED

#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <cstdlib>

namespace vkPost
{
    /*
       reads .cube files
       returns a vector of bytes
       one byte is one color value
       4 bytes stand for rgba
       the alpha value is always 255

       size will be set according to the size in the file, which can be in [2,256]
       the cube will have the dimentions size * size * size

       so the vector will have a length of size*size*size*4

       Throws std::runtime_error if the file can't be read or isn't a valid 3D cube LUT.

       See: https://wwwimages2.adobe.com/content/dam/acom/en/products/speedgrade/cc/pdfs/cube-lut-specification-1.0.pdf
    */
    class LutCube
    {
    public:
        std::vector<unsigned char> colorCube;
        std::vector<float>         colorCubeFloat; // the same, normalized to 0..1 but not rounded to bytes
        int                        size = 0;

        LutCube(const std::string& file);
        LutCube();

    private:
        float minX = 0.0f;
        float minY = 0.0f;
        float minZ = 0.0f;

        float maxX = 1.0f;
        float maxY = 1.0f;
        float maxZ = 1.0f;

        size_t entriesRead = 0;

        void writeColor(size_t index, unsigned char r, unsigned char g, unsigned char b);

        void parseLine(const std::string& line);

        static unsigned char toByte(float value, float min, float max);
    };

} // namespace vkPost
#endif // LUT_CUBE_HPP_INCLUDED
