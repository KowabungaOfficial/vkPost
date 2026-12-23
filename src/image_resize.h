#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Resizes an 8 bit image with 1 to 4 channels with stb_image_resize2.h (bundled or the system one), or the deprecated
// stb_image_resize.h of older system stb packages.
// Returns 0 on failure.
int vkpost_resize_uint8(const unsigned char* input, int inputWidth, int inputHeight, unsigned char* output, int outputWidth, int outputHeight, int channels);

#ifdef __cplusplus
}
#endif
