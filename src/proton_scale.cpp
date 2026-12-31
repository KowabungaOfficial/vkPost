#include "proton_scale.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace vkPost
{
    namespace
    {
        const uint32_t scaleShader[] = {
#include "protonscale.comp.h"
        };

        constexpr size_t   protonWords = 584;
        constexpr uint64_t protonHash  = 0x2ae8d8e31adfbabeull;

        // sets the default of the specialization constant with this id, for a pipeline that is made without one
        void setConstant(std::vector<uint32_t>& code, uint32_t constantId, float value)
        {
            constexpr uint32_t headerWords = 5, opDecorate = 71, opSpecConstant = 50, decorationSpecId = 1;
            uint32_t           result = 0;
            for (size_t at = headerWords; at < code.size();)
            {
                const uint32_t words = code[at] >> 16, op = code[at] & 0xFFFF;
                if (words == 0 || at + words > code.size())
                    return;
                if (op == opDecorate && words == 4 && code[at + 2] == decorationSpecId && code[at + 3] == constantId)
                    result = code[at + 1];
                else if (op == opSpecConstant && words == 4 && result && code[at + 2] == result)
                    std::memcpy(&code[at + 3], &value, sizeof(value));
                at += words;
            }
        }
    } // namespace

    bool isProtonScaleShader(const uint32_t* code, size_t bytes)
    {
        if (!code || bytes != protonWords * sizeof(uint32_t))
            return false;
        uint64_t hash = 0xcbf29ce484222325ull; // FNV-1a, a word at a time
        for (size_t i = 0; i < protonWords; i++)
            hash = (hash ^ code[i]) * 0x100000001b3ull;
        return hash == protonHash;
    }

    std::vector<uint32_t> protonScaleShader(float sharpness)
    {
        std::vector<uint32_t> code(std::begin(scaleShader), std::end(scaleShader));
        setConstant(code, 0, std::clamp(sharpness, 0.0f, 1.0f));
        return code;
    }
} // namespace vkPost
