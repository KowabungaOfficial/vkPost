#include "image_resize.h"

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#if defined(VKPOST_SYSTEM_STB) && !__has_include(<stb_image_resize2.h>)
// older system stb packages only have the deprecated stb_image_resize.h
#include "stb_image_resize.h"

int vkpost_resize_uint8(const unsigned char* input, int inputWidth, int inputHeight, unsigned char* output, int outputWidth, int outputHeight, int channels)
{
    return stbir_resize_uint8(input, inputWidth, inputHeight, 0, output, outputWidth, outputHeight, 0, channels);
}
#else
#include "stb_image_resize2.h"

int vkpost_resize_uint8(const unsigned char* input, int inputWidth, int inputHeight, unsigned char* output, int outputWidth, int outputHeight, int channels)
{
    // the channel count values 1 to 4 are the matching stbir_pixel_layout values
    return stbir_resize_uint8_linear(input, inputWidth, inputHeight, 0, output, outputWidth, outputHeight, 0, (stbir_pixel_layout) channels) != 0;
}
#endif
