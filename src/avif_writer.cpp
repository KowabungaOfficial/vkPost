#include "avif_writer.hpp"

#include "logger.hpp"

// libavif's header of the version in src/avif/VERSION: only its types are used, the library is loaded at run time (the
// layer must load without it). The library's ABI doesn't change within its soname, libavif.so.16 for the 1.x versions.
#include "avif/avif.h"

#include <dlfcn.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace vkPost
{
    namespace
    {
        struct Avif
        {
            decltype(&avifVersion)             version             = nullptr;
            decltype(&avifCodecName)           codecName           = nullptr;
            decltype(&avifImageCreate)         imageCreate         = nullptr;
            decltype(&avifImageDestroy)        imageDestroy        = nullptr;
            decltype(&avifRGBImageSetDefaults) rgbImageSetDefaults = nullptr;
            decltype(&avifImageRGBToYUV)       imageRGBToYUV       = nullptr;
            decltype(&avifEncoderCreate)       encoderCreate       = nullptr;
            decltype(&avifEncoderWrite)        encoderWrite        = nullptr;
            decltype(&avifEncoderDestroy)      encoderDestroy      = nullptr;
            decltype(&avifRWDataFree)          rwDataFree          = nullptr;
            decltype(&avifResultToString)      resultToString      = nullptr;
        };

        template<typename T>
        bool load(void* library, const char* name, T& pointer)
        {
            void* symbol = dlsym(library, name);
            std::memcpy(&pointer, &symbol, sizeof(void*));
            return symbol != nullptr;
        }

        // nullptr without a libavif that can encode; why in reason
        const Avif* library(std::string* reason = nullptr)
        {
            static std::once_flag once;
            static Avif           avif;
            static std::string    problem;
            std::call_once(once, [] {
                void* lib = dlopen("libavif.so.16", RTLD_NOW | RTLD_LOCAL);
                if (!lib)
                {
                    problem = "libavif (libavif.so.16) isn't installed";
                    return;
                }
                bool ok = load(lib, "avifVersion", avif.version) && load(lib, "avifCodecName", avif.codecName)
                          && load(lib, "avifImageCreate", avif.imageCreate) && load(lib, "avifImageDestroy", avif.imageDestroy)
                          && load(lib, "avifRGBImageSetDefaults", avif.rgbImageSetDefaults) && load(lib, "avifImageRGBToYUV", avif.imageRGBToYUV)
                          && load(lib, "avifEncoderCreate", avif.encoderCreate) && load(lib, "avifEncoderWrite", avif.encoderWrite)
                          && load(lib, "avifEncoderDestroy", avif.encoderDestroy) && load(lib, "avifRWDataFree", avif.rwDataFree)
                          && load(lib, "avifResultToString", avif.resultToString);
                if (!ok || std::strncmp(avif.version(), "1.", 2) != 0)
                {
                    problem = std::string("libavif ") + (ok ? avif.version() : "?") + " isn't a 1.x version";
                    avif    = Avif();
                    return;
                }
                if (!avif.codecName(AVIF_CODEC_CHOICE_AUTO, AVIF_CODEC_FLAG_CAN_ENCODE))
                {
                    problem = std::string("libavif ") + avif.version() + " was built without an AV1 encoder";
                    avif    = Avif();
                    return;
                }
                Logger::debug(std::string("libavif ") + avif.version() + " with " + avif.codecName(AVIF_CODEC_CHOICE_AUTO, AVIF_CODEC_FLAG_CAN_ENCODE)
                              + " for HDR screenshots");
            });
            if (reason)
                *reason = problem;
            return avif.version ? &avif : nullptr;
        }
    } // namespace

    bool avifAvailable(std::string* reason)
    {
        return library(reason) != nullptr;
    }

    std::string writeHdr10Avif(
        const std::string& path, const std::vector<uint16_t>& rgb, uint32_t width, uint32_t height, float maxContentLight, float maxFrameAverageLight)
    {
        std::string reason;
        const Avif* avif = library(&reason);
        if (!avif)
            return reason;
        if (rgb.size() != size_t(width) * height * 3 || width == 0 || height == 0)
            return "no pixels";

        // 12 bits without chroma subsampling: the PQ signal keeps its steps, colors their edges
        avifImage* image = avif->imageCreate(width, height, 12, AVIF_PIXEL_FORMAT_YUV444);
        if (!image)
            return "out of memory";
        image->colorPrimaries          = AVIF_COLOR_PRIMARIES_BT2020;
        image->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SMPTE2084;
        image->matrixCoefficients      = AVIF_MATRIX_COEFFICIENTS_BT2020_NCL;
        image->yuvRange                = AVIF_RANGE_FULL;
        image->clli.maxCLL             = uint16_t(std::min(maxContentLight, 65535.0f));
        image->clli.maxPALL            = uint16_t(std::min(maxFrameAverageLight, 65535.0f));

        // room for fields a newer 1.x version may have added at the end of avifRGBImage, which lives here
        alignas(16) unsigned char rgbStorage[1024] = {};
        avifRGBImage*             source           = reinterpret_cast<avifRGBImage*>(rgbStorage);
        avif->rgbImageSetDefaults(source, image);
        source->depth     = 16;
        source->format    = AVIF_RGB_FORMAT_RGB;
        source->pixels    = reinterpret_cast<uint8_t*>(const_cast<uint16_t*>(rgb.data()));
        source->rowBytes  = width * 6;
        avifResult result = avif->imageRGBToYUV(image, source);

        avifRWData output = AVIF_DATA_EMPTY;
        if (result == AVIF_RESULT_OK)
        {
            avifEncoder* encoder = avif->encoderCreate();
            if (!encoder)
            {
                avif->imageDestroy(image);
                return "out of memory";
            }
            encoder->quality    = 92;
            encoder->speed      = 8; // a second or two for 4K on a few threads
            encoder->maxThreads = 4;
            result              = avif->encoderWrite(encoder, image, &output);
            avif->encoderDestroy(encoder);
        }
        avif->imageDestroy(image);
        if (result != AVIF_RESULT_OK)
        {
            avif->rwDataFree(&output);
            return std::string("libavif: ") + avif->resultToString(result);
        }

        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(output.data), std::streamsize(output.size));
        file.close();
        avif->rwDataFree(&output);
        if (!file)
            return "can't write " + path;
        return "";
    }
} // namespace vkPost
