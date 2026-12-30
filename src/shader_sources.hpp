#pragma once

#include <vector>
#include <cstdint>

namespace vkPost
{
    const std::vector<uint32_t> autohdr_frag = {
#include "autohdr.frag.h"
    };

    const std::vector<uint32_t> cas_frag = {
#include "cas.frag.h"
    };

    const std::vector<uint32_t> color_frag = {
#include "color.frag.h"
    };

    const std::vector<uint32_t> colorblind_frag = {
#include "colorblind.frag.h"
    };

    const std::vector<uint32_t> easu_frag = {
#include "easu.frag.h"
    };

    const std::vector<uint32_t> crtbeam_frag = {
#include "crtbeam.frag.h"
    };

    const std::vector<uint32_t> nisscale_frag = {
#include "nisscale.frag.h"
    };

    const std::vector<uint32_t> upscale_frag = {
#include "upscale.frag.h"
    };

    const std::vector<uint32_t> supersample_frag = {
#include "supersample.frag.h"
    };

    const std::vector<uint32_t> hdrtonemap_frag = {
#include "hdrtonemap.frag.h"
    };

    const std::vector<uint32_t> nis_frag = {
#include "nis.frag.h"
    };

    const std::vector<uint32_t> deband_frag = {
#include "deband.frag.h"
    };

    const std::vector<uint32_t> dls_frag = {
#include "dls.frag.h"
    };

    const std::vector<uint32_t> full_screen_triangle_vert = {
#include "full_screen_triangle.vert.h"
    };

    const std::vector<uint32_t> fxaa_frag = {
#include "fxaa.frag.h"
    };

    const std::vector<uint32_t> grain_frag = {
#include "grain.frag.h"
    };

    const std::vector<uint32_t> rcas_frag = {
#include "rcas.frag.h"
    };

    const std::vector<uint32_t> vignette_frag = {
#include "vignette.frag.h"
    };

    const std::vector<uint32_t> lut_frag = {
#include "lut.frag.h"
    };

    const std::vector<uint32_t> smaa_blend_frag = {
#include "smaa_blend.frag.h"
    };

    const std::vector<uint32_t> smaa_blend_vert = {
#include "smaa_blend.vert.h"
    };

    const std::vector<uint32_t> smaa_edge_color_frag = {
#include "smaa_edge_color.frag.h"
    };

    const std::vector<uint32_t> smaa_edge_luma_frag = {
#include "smaa_edge_luma.frag.h"
    };

    const std::vector<uint32_t> smaa_edge_depth_frag = {
#include "smaa_edge_depth.frag.h"
    };

    const std::vector<uint32_t> smaa_edge_vert = {
#include "smaa_edge.vert.h"
    };

    const std::vector<uint32_t> smaa_neighbor_frag = {
#include "smaa_neighbor.frag.h"
    };

    const std::vector<uint32_t> smaa_neighbor_vert = {
#include "smaa_neighbor.vert.h"
    };
} // namespace vkPost
