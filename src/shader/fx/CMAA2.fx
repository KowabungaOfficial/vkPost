// Conservative Morphological Anti-Aliasing 2 (cmaa2), version 2.3, by Filip Strugar, Intel: finds the edges of the
// image, looks for the shapes that aliasing makes of them (steps, L shapes and Z shapes along longer lines) and blends
// only those, so text, the UI and fine texture detail stay as sharp as they are. Sharper than FXAA, faster than SMAA.
//
// Ported to ReShade FX for vkPost from CMAA2.hlsl of https://github.com/GameTechDev/CMAA2 (the single sample path, with
// the luma computed in place). ReShade FX has no buffers or indirect dispatches: the buffers are R32U textures used as
// arrays, and the passes that work on the candidates found are dispatched for as many as there can be, with the threads
// past the count leaving at once. Colors are kept at 11-11-10 bits of the 0 to 1 signal the effects work on (the gamma
// encoded image for SDR, the HDR10 signal for HDR, see shader/hdr.h). A pixel shader at the end writes the blended pixels
// into the image.
//
// Original code:
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2018, Intel Corporation
//
// Licensed under the Apache License, Version 2.0 ( the "License" );
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Modifications for vkPost (the port to ReShade FX described above) are under the same license.

uniform int cmaa2Quality <
    ui_type = "combo"; ui_items = "low\0medium\0high\0ultra\0";
    ui_label = "cmaa2Quality";
    ui_tooltip = "How weak an edge may be to be smoothed: ultra finds the most";
> = 2;

uniform bool cmaa2ExtraSharpness <
    ui_label = "cmaa2ExtraSharpness";
    ui_tooltip = "Keep text and shapes even sharper, with a bit less anti-aliasing";
> = false;

uniform uint FrameCount < source = "framecount"; >;

#ifndef BUFFER_COLOR_SPACE
#define BUFFER_COLOR_SPACE 1
#endif

#define CMAA2_CS_INPUT_KERNEL_SIZE_X         16
#define CMAA2_CS_INPUT_KERNEL_SIZE_Y         16
#define CMAA2_CS_OUTPUT_KERNEL_SIZE_X        (CMAA2_CS_INPUT_KERNEL_SIZE_X - 2)
#define CMAA2_CS_OUTPUT_KERNEL_SIZE_Y        (CMAA2_CS_INPUT_KERNEL_SIZE_Y - 2)
#define CMAA2_PROCESS_CANDIDATES_NUM_THREADS 128
#define CMAA2_DEFERRED_APPLY_NUM_THREADS     32
#define CMAA2_BLEND_ITEM_SLM_SIZE            768

// the "buffers": textures of the image's width, as many rows as needed, with the original's sizes: candidates and blended
// quads are at most a fourth of the pixels, blend items half of them. What has no room isn't smoothed, and which edges that
// are is another matter in every frame: with an eighth it was seen in pictures full of detail (leaves, noise, sharpened)
#define LIST_W        BUFFER_WIDTH
#define CANDIDATES_H  ((BUFFER_HEIGHT + 3) / 4)
#define LOCATIONS_H   ((BUFFER_HEIGHT + 3) / 4)
#define ITEMS_H       ((BUFFER_HEIGHT + 1) / 2)
#define CANDIDATE_CAPACITY (LIST_W * CANDIDATES_H)
#define LOCATION_CAPACITY  (LIST_W * LOCATIONS_H)
#define ITEM_CAPACITY      (LIST_W * ITEMS_H)
// the passes over the lists: 256 groups wide
#define PROCESS_GROUPS_Y ((CANDIDATE_CAPACITY + CMAA2_PROCESS_CANDIDATES_NUM_THREADS * 256 - 1) / (CMAA2_PROCESS_CANDIDATES_NUM_THREADS * 256))
#define APPLY_GROUPS_Y   ((LOCATION_CAPACITY + CMAA2_DEFERRED_APPLY_NUM_THREADS * 256 - 1) / (CMAA2_DEFERRED_APPLY_NUM_THREADS * 256))

texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; MagFilter = POINT; MinFilter = POINT; };

texture EdgesTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = R32U; };
sampler2D<uint> Edges { Texture = EdgesTex; };
storage2D<uint> EdgesStore { Texture = EdgesTex; };

texture CandidatesTex { Width = LIST_W; Height = CANDIDATES_H; Format = R32U; };
sampler2D<uint> Candidates { Texture = CandidatesTex; };
storage2D<uint> CandidatesStore { Texture = CandidatesTex; };

// 0: the number of candidates (counted by the edge pass)
texture CandidateCountTex { Width = 1; Height = 1; Format = R32U; };
sampler2D<uint> CandidateCount { Texture = CandidateCountTex; };
storage2D<uint> CandidateCountStore { Texture = CandidateCountTex; };

// 0: blended quads, 1: blend items (counted by the candidate pass)
texture ItemCountsTex { Width = 2; Height = 1; Format = R32U; };
sampler2D<uint> ItemCounts { Texture = ItemCountsTex; };
storage2D<uint> ItemCountsStore { Texture = ItemCountsTex; };

// per quad of 2x2 pixels: the last blend item of its list (0xFFFFFFFF for none)
texture HeadsTex { Width = (BUFFER_WIDTH + 1) / 2; Height = (BUFFER_HEIGHT + 1) / 2; Format = R32U; };
sampler2D<uint> Heads { Texture = HeadsTex; };
storage2D<uint> HeadsStore { Texture = HeadsTex; };

// blend items: the item before it in the list of its quad, and its packed color
texture ItemLinksTex { Width = LIST_W; Height = ITEMS_H; Format = R32U; };
sampler2D<uint> ItemLinks { Texture = ItemLinksTex; };
storage2D<uint> ItemLinksStore { Texture = ItemLinksTex; };
texture ItemColorsTex { Width = LIST_W; Height = ITEMS_H; Format = R32U; };
sampler2D<uint> ItemColors { Texture = ItemColorsTex; };
storage2D<uint> ItemColorsStore { Texture = ItemColorsTex; };

// the quads that have blend items
texture LocationsTex { Width = LIST_W; Height = LOCATIONS_H; Format = R32U; };
sampler2D<uint> Locations { Texture = LocationsTex; };
storage2D<uint> LocationsStore { Texture = LocationsTex; };

// the blended pixels, and which frame wrote them (the frame count + 1)
texture OutputTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; };
sampler Output { Texture = OutputTex; MagFilter = POINT; MinFilter = POINT; };
storage2D OutputStore { Texture = OutputTex; };
texture OutputFrameTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = R32U; };
sampler2D<uint> OutputFrame { Texture = OutputFrameTex; };
storage2D<uint> OutputFrameStore { Texture = OutputFrameTex; };

// ---- the signal the effects work on (see shader/hdr.h)

float3 PqEncode(float3 y)
{
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float3 p = pow(abs(y), m1);
    return sign(y) * pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}

float3 PqDecode(float3 e)
{
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float3 p = pow(min(abs(e), 1.0), 1.0 / m2);
    return sign(e) * pow(max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
}

float3 ToSignal(float3 c)
{
#if BUFFER_COLOR_SPACE == 2
    const float3x3 toBt2020 = float3x3(0.6274040, 0.3292820, 0.0433136, 0.0690970, 0.9195400, 0.0113612, 0.0163916, 0.0880132, 0.8955950);
    return PqEncode(mul(toBt2020, c) * (80.0 / 10000.0));
#else
    return c;
#endif
}

float3 FromSignal(float3 s)
{
#if BUFFER_COLOR_SPACE == 2
    const float3x3 toBt709 = float3x3(1.6604910, -0.5876411, -0.0728499, -0.1245505, 1.1328999, -0.0083494, -0.0181508, -0.1005789, 1.1187297);
    return mul(toBt709, PqDecode(s) * (10000.0 / 80.0));
#else
    return s;
#endif
}

// ---- settings

float EdgeThreshold()
{
    return cmaa2Quality == 0 ? 0.15 : (cmaa2Quality == 1 ? 0.10 : (cmaa2Quality == 2 ? 0.07 : 0.05));
}

float LocalContrastAdaptationAmount()
{
    return cmaa2ExtraSharpness ? 0.15 : 0.10;
}

float SimpleShapeBluriness()
{
    return cmaa2ExtraSharpness ? 0.07 : 0.10;
}

// ---- helpers

int2 ListPosition(uint index)
{
    return int2(index % uint(LIST_W), index / uint(LIST_W));
}

// the image's color as the signal; outside of the image its border
float3 LoadSourceColor(int2 pixelPos, int2 offset)
{
    const int2 at = clamp(pixelPos + offset, int2(0, 0), int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1));
    return ToSignal(tex2Dfetch(BackBuffer, at).rgb);
}

// the luma CMAA2 finds edges with: of the signal, which is about the square root of light the original computes
float LumaForEdges(float3 signal)
{
    return dot(saturate(signal), float3(0.299, 0.587, 0.114));
}

// how .rgba of an edge maps to the edges of a pixel: R right (0x01), G bottom (0x02), B left (0x04), A top (0x08)
uint PackEdges(float4 edges)
{
    return uint(dot(edges, float4(1.0, 2.0, 4.0, 8.0)));
}

float4 UnpackEdgesFlt(uint value)
{
    return float4((value & 0x01u) != 0u ? 1.0 : 0.0, (value & 0x02u) != 0u ? 1.0 : 0.0, (value & 0x04u) != 0u ? 1.0 : 0.0,
                  (value & 0x08u) != 0u ? 1.0 : 0.0);
}

// edges outside of the image are none
uint LoadEdge(int2 pixelPos, int2 offset)
{
    const int2 at = pixelPos + offset;
    if (any(at < 0) || at.x >= BUFFER_WIDTH || at.y >= BUFFER_HEIGHT)
        return 0u;
    return tex2Dfetch(Edges, at);
}

// colors of the signal (0 to 1) at 11, 11 and 10 bits
uint InternalPackColor(float3 color)
{
    const float3 c = saturate(color);
    return uint(c.r * 2047.0 + 0.5) | (uint(c.g * 2047.0 + 0.5) << 11) | (uint(c.b * 1023.0 + 0.5) << 22);
}

float3 InternalUnpackColor(uint value)
{
    return float3(float(value & 0x7FFu) / 2047.0, float((value >> 11) & 0x7FFu) / 2047.0, float(value >> 22) / 1023.0);
}

void StoreColorSample(int2 pixelPos, float3 color, bool isComplexShape)
{
    if (any(pixelPos < 0) || pixelPos.x >= BUFFER_WIDTH || pixelPos.y >= BUFFER_HEIGHT)
        return;
    const uint counterIndex = atomicAdd(ItemCountsStore, int2(1, 0), 1u);
    if (counterIndex >= uint(ITEM_CAPACITY))
        return;

    // quad coordinates
    const int2 quadPos  = pixelPos / 2;
    // 2x2 inter-quad coordinates
    const uint offsetXY = uint(pixelPos.y % 2) * 2u + uint(pixelPos.x % 2);
    // {2 bits for 2x2 quad location}, {3 bits for MSAA sample index}, {1 bit for isComplexShape flag}, {26 bits for the index}
    const uint header = (offsetXY << 30) | ((isComplexShape ? 1u : 0u) << 26);

    const uint originalIndex = atomicExchange(HeadsStore, quadPos, counterIndex | header);
    tex2Dstore(ItemLinksStore, ListPosition(counterIndex), originalIndex);
    tex2Dstore(ItemColorsStore, ListPosition(counterIndex), InternalPackColor(color));

    // the first one of the quad: a location to apply
    if (originalIndex == 0xFFFFFFFFu)
    {
        const uint edgeListCounter = atomicAdd(ItemCountsStore, int2(0, 0), 1u);
        if (edgeListCounter < uint(LOCATION_CAPACITY))
            tex2Dstore(LocationsStore, ListPosition(edgeListCounter), (uint(quadPos.x) << 16) | uint(quadPos.y));
    }
}

// ---- 0: the counters of this frame start at zero

void ResetCS(uint3 id : SV_DispatchThreadID)
{
    tex2Dstore(CandidateCountStore, int2(0, 0), 0u);
    tex2Dstore(ItemCountsStore, int2(0, 0), 0u);
    tex2Dstore(ItemCountsStore, int2(1, 0), 0u);
}

// ---- 1: edge detection

float2 ComputeEdgeLuma(int x, int y, float pixelLumas[8])
{
    float2 temp;
    temp.x = abs(pixelLumas[x + y * 3] - pixelLumas[x + 1 + y * 3]);
    temp.y = abs(pixelLumas[x + y * 3] - pixelLumas[x + (y + 1) * 3]);
    return temp;
}

groupshared float4 g_groupShared2x2FracEdgesH[CMAA2_CS_INPUT_KERNEL_SIZE_X * CMAA2_CS_INPUT_KERNEL_SIZE_Y];
groupshared float4 g_groupShared2x2FracEdgesV[CMAA2_CS_INPUT_KERNEL_SIZE_X * CMAA2_CS_INPUT_KERNEL_SIZE_Y];

void GroupsharedLoadQuadHV(uint addr, out float2 e00, out float2 e10, out float2 e01, out float2 e11)
{
    const float4 valH = g_groupShared2x2FracEdgesH[addr];
    const float4 valV = g_groupShared2x2FracEdgesV[addr];
    e00 = float2(valV.x, valH.x);
    e10 = float2(valV.y, valH.y);
    e01 = float2(valV.z, valH.z);
    e11 = float2(valV.w, valH.w);
}

// the 4x4 neighborhood of edges as an array of 16: [x][y] is n[x * 4 + y]
float ComputeLocalContrastV(int x, int y, float2 n[16])
{
    return max(max(n[(x + 1) * 4 + (y + 0)].y, n[(x + 1) * 4 + (y + 1)].y), max(n[(x + 2) * 4 + (y + 0)].y, n[(x + 2) * 4 + (y + 1)].y))
           * LocalContrastAdaptationAmount();
}

float ComputeLocalContrastH(int x, int y, float2 n[16])
{
    return max(max(n[(x + 0) * 4 + (y + 1)].x, n[(x + 1) * 4 + (y + 1)].x), max(n[(x + 0) * 4 + (y + 2)].x, n[(x + 1) * 4 + (y + 2)].x))
           * LocalContrastAdaptationAmount();
}

void EdgesColor2x2CS(uint3 groupID : SV_GroupID, uint3 groupThreadID : SV_GroupThreadID)
{
    // screen position in the input (expanded) kernel (shifted one 2x2 block up/left)
    const int2 pixelPos = (int2(groupID.xy) * int2(CMAA2_CS_OUTPUT_KERNEL_SIZE_X, CMAA2_CS_OUTPUT_KERNEL_SIZE_Y) + int2(groupThreadID.xy) - int2(1, 1)) * 2;

    const uint rowStride2x2  = CMAA2_CS_INPUT_KERNEL_SIZE_X;
    const uint centerAddr2x2 = groupThreadID.x + groupThreadID.y * rowStride2x2;
    const bool inOutputKernel = !(groupThreadID.x == (CMAA2_CS_INPUT_KERNEL_SIZE_X - 1) || groupThreadID.x == 0
                                  || groupThreadID.y == (CMAA2_CS_INPUT_KERNEL_SIZE_Y - 1) || groupThreadID.y == 0);

    float pixelLumas[8];
    [unroll] for (int i = 0; i < 8; i++)
        pixelLumas[i] = LumaForEdges(LoadSourceColor(pixelPos, int2(i % 3, i / 3)));

    const float2 qe0 = ComputeEdgeLuma(0, 0, pixelLumas);
    const float2 qe1 = ComputeEdgeLuma(1, 0, pixelLumas);
    const float2 qe2 = ComputeEdgeLuma(0, 1, pixelLumas);
    const float2 qe3 = ComputeEdgeLuma(1, 1, pixelLumas);

    g_groupShared2x2FracEdgesV[centerAddr2x2] = float4(qe0.x, qe1.x, qe2.x, qe3.x);
    g_groupShared2x2FracEdgesH[centerAddr2x2] = float4(qe0.y, qe1.y, qe2.y, qe3.y);

    barrier();

    uint outEdges[4] = { 0u, 0u, 0u, 0u };
    [branch] if (inOutputKernel)
    {
        float2 topRow     = g_groupShared2x2FracEdgesH[centerAddr2x2 - rowStride2x2].zw; // top row's bottom edge
        float2 leftColumn = g_groupShared2x2FracEdgesV[centerAddr2x2 - 1].yw;            // left column's right edge

        const bool someNonZeroEdges = any((float4(qe0, qe1) + float4(qe2, qe3) + float4(topRow.x, topRow.y, leftColumn.x, leftColumn.y)) != 0.0);

        [branch] if (someNonZeroEdges)
        {
            tex2Dstore(HeadsStore, pixelPos / 2, 0xFFFFFFFFu);

            // local contrast adaptation
            float2 d0, d1, d2;
            float2 n[16];
            GroupsharedLoadQuadHV(centerAddr2x2 - rowStride2x2 - 1, d0, d1, d2, n[0 * 4 + 0]);
            GroupsharedLoadQuadHV(centerAddr2x2 - rowStride2x2, d0, d1, n[1 * 4 + 0], n[2 * 4 + 0]);
            GroupsharedLoadQuadHV(centerAddr2x2 - rowStride2x2 + 1, d0, d1, n[3 * 4 + 0], d2);
            GroupsharedLoadQuadHV(centerAddr2x2 - 1, d0, n[0 * 4 + 1], d1, n[0 * 4 + 2]);
            GroupsharedLoadQuadHV(centerAddr2x2 + 1, n[3 * 4 + 1], d0, n[3 * 4 + 2], d1);
            GroupsharedLoadQuadHV(centerAddr2x2 - 1 + rowStride2x2, d0, n[0 * 4 + 3], d1, d2);
            GroupsharedLoadQuadHV(centerAddr2x2 + rowStride2x2, n[1 * 4 + 3], n[2 * 4 + 3], d0, d1);
            n[1 * 4 + 0].y = topRow.x;
            n[2 * 4 + 0].y = topRow.y;
            n[0 * 4 + 1].x = leftColumn.x;
            n[0 * 4 + 2].x = leftColumn.y;
            n[1 * 4 + 1]   = qe0;
            n[2 * 4 + 1]   = qe1;
            n[1 * 4 + 2]   = qe2;
            n[2 * 4 + 2]   = qe3;

            const float threshold = EdgeThreshold();
            topRow.x     = (topRow.x - ComputeLocalContrastH(0, -1, n)) > threshold ? 1.0 : 0.0;
            topRow.y     = (topRow.y - ComputeLocalContrastH(1, -1, n)) > threshold ? 1.0 : 0.0;
            leftColumn.x = (leftColumn.x - ComputeLocalContrastV(-1, 0, n)) > threshold ? 1.0 : 0.0;
            leftColumn.y = (leftColumn.y - ComputeLocalContrastV(-1, 1, n)) > threshold ? 1.0 : 0.0;

            float4 ce[4];
            ce[0].x = (qe0.x - ComputeLocalContrastV(0, 0, n)) > threshold ? 1.0 : 0.0;
            ce[0].y = (qe0.y - ComputeLocalContrastH(0, 0, n)) > threshold ? 1.0 : 0.0;
            ce[1].x = (qe1.x - ComputeLocalContrastV(1, 0, n)) > threshold ? 1.0 : 0.0;
            ce[1].y = (qe1.y - ComputeLocalContrastH(1, 0, n)) > threshold ? 1.0 : 0.0;
            ce[2].x = (qe2.x - ComputeLocalContrastV(0, 1, n)) > threshold ? 1.0 : 0.0;
            ce[2].y = (qe2.y - ComputeLocalContrastH(0, 1, n)) > threshold ? 1.0 : 0.0;
            ce[3].x = (qe3.x - ComputeLocalContrastV(1, 1, n)) > threshold ? 1.0 : 0.0;
            ce[3].y = (qe3.y - ComputeLocalContrastH(1, 1, n)) > threshold ? 1.0 : 0.0;

            ce[0].z = leftColumn.x;
            ce[1].z = ce[0].x;
            ce[2].z = leftColumn.y;
            ce[3].z = ce[2].x;

            ce[0].w = topRow.x;
            ce[1].w = topRow.y;
            ce[2].w = ce[0].y;
            ce[3].w = ce[1].y;

            [unroll] for (int q = 0; q < 4; q++)
            {
                const int2   localPixelPos = pixelPos + int2(q % 2, q / 2);
                const float4 edges         = ce[q];

                const bool isCandidate = (edges.x * edges.y + edges.y * edges.z + edges.z * edges.w + edges.w * edges.x) != 0.0;
                if (isCandidate && localPixelPos.x < BUFFER_WIDTH && localPixelPos.y < BUFFER_HEIGHT)
                {
                    const uint counterIndex = atomicAdd(CandidateCountStore, int2(0, 0), 1u);
                    if (counterIndex < uint(CANDIDATE_CAPACITY))
                        tex2Dstore(CandidatesStore, ListPosition(counterIndex), (uint(localPixelPos.x) << 18) | uint(localPixelPos.y));
                }
                outEdges[q] = PackEdges(edges);
            }
        }

        [unroll] for (int q = 0; q < 4; q++)
        {
            const int2 at = pixelPos + int2(q % 2, q / 2);
            if (at.x < BUFFER_WIDTH && at.y < BUFFER_HEIGHT)
                tex2Dstore(EdgesStore, at, outEdges[q]);
        }
    }
}

// ---- 2: the shapes of the candidates, and their blending

float4 ComputeSimpleShapeBlendValues(float4 edges, float4 edgesLeft, float4 edgesRight, float4 edgesTop, float4 edgesBottom)
{
    // a 3x3 kernel for higher quality handling of L-based shapes (still rather basic and conservative)
    float fromRight = edges.r;
    float fromBelow = edges.g;
    float fromLeft  = edges.b;
    float fromAbove = edges.a;

    float blurCoeff = SimpleShapeBluriness();

    const float numberOfEdges          = dot(edges, float4(1.0, 1.0, 1.0, 1.0));
    const float numberOfEdgesAllAround = dot(edgesLeft.bga + edgesRight.rga + edgesTop.rba + edgesBottom.rgb, float3(1.0, 1.0, 1.0));

    // L-like step shape
    if (numberOfEdges == 2.0)
    {
        blurCoeff *= 0.75;
        const float k = 0.9;
        fromRight += k * (edges.g * edgesTop.r * (1.0 - edgesLeft.g) + edges.a * edgesBottom.r * (1.0 - edgesLeft.a));
        fromBelow += k * (edges.b * edgesRight.g * (1.0 - edgesTop.b) + edges.r * edgesLeft.g * (1.0 - edgesTop.r));
        fromLeft += k * (edges.a * edgesBottom.b * (1.0 - edgesRight.a) + edges.g * edgesTop.b * (1.0 - edgesRight.g));
        fromAbove += k * (edges.r * edgesLeft.a * (1.0 - edgesBottom.r) + edges.b * edgesRight.a * (1.0 - edgesBottom.b));
    }

    // dampen the blurring effect when lots of neighbouring edges - additionally preserves text and texture detail
    blurCoeff *= cmaa2ExtraSharpness ? saturate(1.15 - numberOfEdgesAllAround / 8.0) : saturate(1.30 - numberOfEdgesAllAround / 10.0);

    return float4(fromLeft, fromAbove, fromRight, fromBelow) * blurCoeff;
}

void FindZLineLengths(out float lineLengthLeft, out float lineLengthRight, int2 screenPos, bool horizontal, bool invertedZShape, float2 stepRight)
{
    uint maskTraceLeft  = horizontal ? 0x08u : 0x04u; // tracing the top or left edge
    uint maskTraceRight = horizontal ? 0x02u : 0x01u; // tracing the bottom or right edge
    if (invertedZShape)
    {
        const uint temp = maskTraceLeft;
        maskTraceLeft   = maskTraceRight;
        maskTraceRight  = temp;
    }

    const float maxLineLength = 86.0;
    bool        continueLeft  = true;
    bool        continueRight = true;
    lineLengthLeft  = 1.0;
    lineLengthRight = 1.0;
    [loop] for (int guard = 0; guard < 128; guard++)
    {
        const uint edgeLeft  = LoadEdge(int2(float2(screenPos) - stepRight * lineLengthLeft), int2(0, 0));
        const uint edgeRight = LoadEdge(int2(float2(screenPos) + stepRight * (lineLengthRight + 1.0)), int2(0, 0));

        continueLeft  = continueLeft && ((edgeLeft & maskTraceLeft) == maskTraceLeft);
        continueRight = continueRight && ((edgeRight & maskTraceRight) == maskTraceRight);

        lineLengthLeft += continueLeft ? 1.0 : 0.0;
        lineLengthRight += continueRight ? 1.0 : 0.0;

        float maxLR = max(lineLengthRight, lineLengthLeft);
        if (!continueLeft && !continueRight)
            maxLR = maxLineLength;

        const float limit = cmaa2ExtraSharpness ? (1.20 * min(lineLengthRight, lineLengthLeft) - 0.20) : (1.25 * min(lineLengthRight, lineLengthLeft) - 0.25);
        if (maxLR >= min(maxLineLength, limit))
            break;
    }
}

groupshared uint  g_groupSharedBlendItemCount;
groupshared uint2 g_groupSharedBlendItems[CMAA2_BLEND_ITEM_SLM_SIZE];

bool CollectBlendZs(int2 screenPos, bool horizontal, bool invertedZShape, float shapeQualityScore, float lineLengthLeft, float lineLengthRight)
{
    const float symmetryCorrectionOffset = 0.22;
    const float dampeningEffect          = cmaa2ExtraSharpness ? 0.11 : 0.15;

    const float leftOdd  = symmetryCorrectionOffset * (lineLengthLeft % 2.0);
    const float rightOdd = symmetryCorrectionOffset * (lineLengthRight % 2.0);

    const float dampenEffect = saturate((lineLengthLeft + lineLengthRight - shapeQualityScore) * dampeningEffect);

    const float loopFrom = -floor((lineLengthLeft + 1.0) / 2.0) + 1.0;
    const float loopTo   = floor((lineLengthRight + 1.0) / 2.0);

    const uint blendItemCount = uint(loopTo - loopFrom + 1.0);
    uint       itemIndex      = atomicAdd(g_groupSharedBlendItemCount, blendItemCount);
    if ((itemIndex + blendItemCount) > uint(CMAA2_BLEND_ITEM_SLM_SIZE))
        return false;

    const float totalLength = (loopTo - loopFrom) + 1.0 - leftOdd - rightOdd;
    const float lerpStep    = 1.0 / totalLength;
    const float lerpFromK   = (0.5 - leftOdd - loopFrom) * lerpStep;

    const uint itemHeader    = (uint(screenPos.x) << 18) | uint(screenPos.y);
    const uint itemValStatic = ((horizontal ? 1u : 0u) << 31) | ((invertedZShape ? 1u : 0u) << 30);

    [loop] for (float i = loopFrom; i <= loopTo; i++)
    {
        const float secondPart = (i > 0.0) ? 1.0 : 0.0;
        const float srcOffset  = 1.0 - secondPart * 2.0;
        float       lerpK      = (lerpStep * i + lerpFromK) * srcOffset + secondPart;
        lerpK *= dampenEffect;

        uint2 encodedItem;
        encodedItem.x = itemHeader;
        encodedItem.y = itemValStatic | (uint(i + 256.0) << 20) | (uint(srcOffset + 256.0) << 10) | uint(saturate(lerpK) * 1023.0 + 0.5);
        g_groupSharedBlendItems[itemIndex] = encodedItem;
        itemIndex++;
    }
    return true;
}

void BlendZs(int2 screenPos, bool horizontal, bool invertedZShape, float shapeQualityScore, float lineLengthLeft, float lineLengthRight, float2 stepRight)
{
    const float symmetryCorrectionOffset = 0.22;
    const float dampeningEffect          = cmaa2ExtraSharpness ? 0.11 : 0.15;

    float2 blendDir = horizontal ? float2(0.0, -1.0) : float2(-1.0, 0.0);
    if (invertedZShape)
        blendDir = -blendDir;

    const float leftOdd  = symmetryCorrectionOffset * (lineLengthLeft % 2.0);
    const float rightOdd = symmetryCorrectionOffset * (lineLengthRight % 2.0);

    const float dampenEffect = saturate((lineLengthLeft + lineLengthRight - shapeQualityScore) * dampeningEffect);

    const float loopFrom = -floor((lineLengthLeft + 1.0) / 2.0) + 1.0;
    const float loopTo   = floor((lineLengthRight + 1.0) / 2.0);

    const float totalLength = (loopTo - loopFrom) + 1.0 - leftOdd - rightOdd;
    const float lerpStep    = 1.0 / totalLength;
    const float lerpFromK   = (0.5 - leftOdd - loopFrom) * lerpStep;

    [loop] for (float i = loopFrom; i <= loopTo; i++)
    {
        const float secondPart = (i > 0.0) ? 1.0 : 0.0;
        const float srcOffset  = 1.0 - secondPart * 2.0;
        float       lerpK      = (lerpStep * i + lerpFromK) * srcOffset + secondPart;
        lerpK *= dampenEffect;

        const int2   pixelPos    = int2(float2(screenPos) + stepRight * i);
        const float3 colorCenter = LoadSourceColor(pixelPos, int2(0, 0));
        const float3 colorFrom   = LoadSourceColor(int2(float2(pixelPos) + blendDir * srcOffset), int2(0, 0));
        StoreColorSample(pixelPos, lerp(colorCenter, colorFrom, lerpK), true);
    }
}

void DetectZsHorizontal(float4 edges, float4 edgesM1P0, float4 edgesP1P0, float4 edgesP2P0, out float invertedZScore, out float normalZScore)
{
    invertedZScore = edges.r * edges.g * edgesP1P0.a;
    invertedZScore *= 2.0 + ((edgesM1P0.g + edgesP2P0.a)) - (edges.a + edgesP1P0.g) - 0.7 * (edgesP2P0.g + edgesM1P0.a + edges.b + edgesP1P0.r);

    normalZScore = edges.r * edges.a * edgesP1P0.g;
    normalZScore *= 2.0 + ((edgesM1P0.a + edgesP2P0.g)) - (edges.g + edgesP1P0.a) - 0.7 * (edgesP2P0.a + edgesM1P0.g + edges.b + edgesP1P0.r);
}

void ProcessCandidatesCS(uint3 groupID : SV_GroupID, uint3 groupThreadID : SV_GroupThreadID)
{
    if (groupThreadID.x == 0u)
        g_groupSharedBlendItemCount = 0u;
    barrier();

    const uint candidate     = (groupID.y * 256u + groupID.x) * uint(CMAA2_PROCESS_CANDIDATES_NUM_THREADS) + groupThreadID.x;
    const uint numCandidates = min(tex2Dfetch(CandidateCount, int2(0, 0)), uint(CANDIDATE_CAPACITY));
    [branch] if (candidate < numCandidates)
    {
        const uint pixelID  = tex2Dfetch(Candidates, ListPosition(candidate));
        const int2 pixelPos = int2(int(pixelID >> 18), int(pixelID & 0x3FFFu));

        const float4 edges       = UnpackEdgesFlt(LoadEdge(pixelPos, int2(0, 0)));
        const float4 edgesLeft   = UnpackEdgesFlt(LoadEdge(pixelPos, int2(-1, 0)));
        const float4 edgesRight  = UnpackEdgesFlt(LoadEdge(pixelPos, int2(1, 0)));
        const float4 edgesBottom = UnpackEdgesFlt(LoadEdge(pixelPos, int2(0, 1)));
        const float4 edgesTop    = UnpackEdgesFlt(LoadEdge(pixelPos, int2(0, -1)));

        // the simple shapes: a blend with the neighbors across the edges
        {
            const float4 blendVal     = ComputeSimpleShapeBlendValues(edges, edgesLeft, edgesRight, edgesTop, edgesBottom);
            const float  centerWeight = 1.0 - dot(blendVal, float4(1.0, 1.0, 1.0, 1.0));

            float3 outColor = LoadSourceColor(pixelPos, int2(0, 0)) * centerWeight;
            if (blendVal.x > 0.0) // from left
                outColor += blendVal.x * LoadSourceColor(pixelPos, int2(-1, 0));
            if (blendVal.y > 0.0) // from above
                outColor += blendVal.y * LoadSourceColor(pixelPos, int2(0, -1));
            if (blendVal.z > 0.0) // from right
                outColor += blendVal.z * LoadSourceColor(pixelPos, int2(1, 0));
            if (blendVal.w > 0.0) // from below
                outColor += blendVal.w * LoadSourceColor(pixelPos, int2(0, 1));

            StoreColorSample(pixelPos, outColor, false);
        }

        // Z shapes along longer lines
        {
            float invertedZScore;
            float normalZScore;
            float maxScore;
            bool  horizontal = true;
            bool  invertedZ  = false;
            {
                const float4 edgesP2P0 = UnpackEdgesFlt(LoadEdge(pixelPos, int2(2, 0)));
                DetectZsHorizontal(edges, edgesLeft, edgesRight, edgesP2P0, invertedZScore, normalZScore);
                maxScore = max(invertedZScore, normalZScore);
                if (maxScore > 0.0)
                    invertedZ = invertedZScore > normalZScore;
            }
            {
                const float4 edgesP2P0 = UnpackEdgesFlt(LoadEdge(pixelPos, int2(0, -2)));
                DetectZsHorizontal(edges.argb, edgesBottom.argb, edgesTop.argb, edgesP2P0.argb, invertedZScore, normalZScore);
                const float vertScore = max(invertedZScore, normalZScore);
                if (vertScore > maxScore)
                {
                    maxScore   = vertScore;
                    horizontal = false;
                    invertedZ  = invertedZScore > normalZScore;
                }
            }

            if (maxScore > 0.0)
            {
                // 0 - best quality, 1 - some edges missing but ok, 2 & 3 - dubious but better than nothing
                const float shapeQualityScore = cmaa2ExtraSharpness ? round(clamp(4.0 - maxScore, 0.0, 3.0)) : floor(clamp(4.0 - maxScore, 0.0, 3.0));

                const float2 stepRight = horizontal ? float2(1.0, 0.0) : float2(0.0, -1.0);
                float        lineLengthLeft, lineLengthRight;
                FindZLineLengths(lineLengthLeft, lineLengthRight, pixelPos, horizontal, invertedZ, stepRight);

                lineLengthLeft -= shapeQualityScore;
                lineLengthRight -= shapeQualityScore;

                if ((lineLengthLeft + lineLengthRight) >= 5.0)
                {
                    if (!CollectBlendZs(pixelPos, horizontal, invertedZ, shapeQualityScore, lineLengthLeft, lineLengthRight))
                        BlendZs(pixelPos, horizontal, invertedZ, shapeQualityScore, lineLengthLeft, lineLengthRight, stepRight);
                }
            }
        }
    }

    // the blend items collected by the group, done by all of its threads
    barrier();

    const uint totalItemCount = min(uint(CMAA2_BLEND_ITEM_SLM_SIZE), g_groupSharedBlendItemCount);
    const uint loops = (totalItemCount + (uint(CMAA2_PROCESS_CANDIDATES_NUM_THREADS) - 1u) - groupThreadID.x) / uint(CMAA2_PROCESS_CANDIDATES_NUM_THREADS);
    [loop] for (uint loop = 0u; loop < loops; loop++)
    {
        const uint  index   = loop * uint(CMAA2_PROCESS_CANDIDATES_NUM_THREADS) + groupThreadID.x;
        const uint2 itemVal = g_groupSharedBlendItems[index];

        const int2  startingPos    = int2(int(itemVal.x >> 18), int(itemVal.x & 0x3FFFu));
        const bool  itemHorizontal = ((itemVal.y >> 31) & 1u) != 0u;
        const bool  itemInvertedZ  = ((itemVal.y >> 30) & 1u) != 0u;
        const float itemStepIndex  = float((itemVal.y >> 20) & 0x3FFu) - 256.0;
        const float itemSrcOffset  = float((itemVal.y >> 10) & 0x3FFu) - 256.0;
        const float itemLerpK      = float(itemVal.y & 0x3FFu) / 1023.0;

        const float2 itemStepRight = itemHorizontal ? float2(1.0, 0.0) : float2(0.0, -1.0);
        float2       itemBlendDir  = itemHorizontal ? float2(0.0, -1.0) : float2(-1.0, 0.0);
        if (itemInvertedZ)
            itemBlendDir = -itemBlendDir;

        const int2   itemPixelPos = int2(float2(startingPos) + itemStepRight * itemStepIndex);
        const float3 colorCenter  = LoadSourceColor(itemPixelPos, int2(0, 0));
        const float3 colorFrom    = LoadSourceColor(int2(float2(itemPixelPos) + itemBlendDir * itemSrcOffset), int2(0, 0));
        StoreColorSample(itemPixelPos, lerp(colorCenter, colorFrom, itemLerpK), true);
    }
}

// ---- 3: the colors of each pixel's blend items, averaged into the output

void DeferredColorApply2x2CS(uint3 groupID : SV_GroupID, uint3 groupThreadID : SV_GroupThreadID)
{
    const uint numCandidates       = min(tex2Dfetch(ItemCounts, int2(0, 0)), uint(LOCATION_CAPACITY));
    const uint currentCandidate    = (groupID.y * 256u + groupID.x) * uint(CMAA2_DEFERRED_APPLY_NUM_THREADS) + groupThreadID.y;
    const uint currentQuadOffsetXY = groupThreadID.x;
    if (currentCandidate >= numCandidates)
        return;

    const uint pixelID  = tex2Dfetch(Locations, ListPosition(currentCandidate));
    const int2 quadPos  = int2(int(pixelID >> 16), int(pixelID & 0xFFFFu));
    const int2 pixelPos = quadPos * 2 + int2(int(currentQuadOffsetXY % 2u), int(currentQuadOffsetXY / 2u));
    if (pixelPos.x >= BUFFER_WIDTH || pixelPos.y >= BUFFER_HEIGHT)
        return;

    uint   counterIndexWithHeader = tex2Dfetch(Heads, quadPos);
    float4 outColors              = 0.0;
    // the loop is limited so that bad data can't hang the GPU
    [loop] for (uint i = 0u; (counterIndexWithHeader != 0xFFFFFFFFu) && (i < 32u); i++)
    {
        const uint offsetXY       = (counterIndexWithHeader >> 30) & 0x03u;
        const bool isComplexShape = ((counterIndexWithHeader >> 26) & 0x01u) != 0u;
        const uint index          = counterIndexWithHeader & ((1u << 26) - 1u);
        if (index >= uint(ITEM_CAPACITY))
            break;
        const uint link  = tex2Dfetch(ItemLinks, ListPosition(index));
        const uint color = tex2Dfetch(ItemColors, ListPosition(index));
        counterIndexWithHeader = link;

        if (offsetXY == currentQuadOffsetXY)
        {
            const float weight = 0.8 + (isComplexShape ? 1.0 : 0.0);
            outColors += float4(InternalUnpackColor(color) * weight, weight);
        }
    }

    if (outColors.a == 0.0)
        return;
    tex2Dstore(OutputStore, pixelPos, float4(outColors.rgb / outColors.a, 1.0));
    tex2Dstore(OutputFrameStore, pixelPos, FrameCount + 1u);
}

// ---- 4: the image, with the pixels CMAA2 blended this frame

void PostProcessVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position   = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PS_Apply(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2   pixel    = int2(vpos.xy);
    const float4 original = tex2Dfetch(BackBuffer, pixel);
    if (tex2Dfetch(OutputFrame, pixel) != FrameCount + 1u)
        return original;
    return float4(FromSignal(tex2Dfetch(Output, pixel).rgb), original.a);
}

technique CMAA2 <
    ui_tooltip = "Conservative Morphological Anti-Aliasing 2 by Intel";
>
{
    pass Reset { ComputeShader = ResetCS<1, 1>; DispatchSizeX = 1; DispatchSizeY = 1; }
    pass Edges
    {
        ComputeShader = EdgesColor2x2CS<CMAA2_CS_INPUT_KERNEL_SIZE_X, CMAA2_CS_INPUT_KERNEL_SIZE_Y>;
        DispatchSizeX = ((BUFFER_WIDTH + 1) / 2 + CMAA2_CS_OUTPUT_KERNEL_SIZE_X - 1) / CMAA2_CS_OUTPUT_KERNEL_SIZE_X;
        DispatchSizeY = ((BUFFER_HEIGHT + 1) / 2 + CMAA2_CS_OUTPUT_KERNEL_SIZE_Y - 1) / CMAA2_CS_OUTPUT_KERNEL_SIZE_Y;
    }
    pass ProcessCandidates
    {
        ComputeShader = ProcessCandidatesCS<CMAA2_PROCESS_CANDIDATES_NUM_THREADS, 1>;
        DispatchSizeX = 256;
        DispatchSizeY = PROCESS_GROUPS_Y;
    }
    pass DeferredColorApply
    {
        ComputeShader = DeferredColorApply2x2CS<4, CMAA2_DEFERRED_APPLY_NUM_THREADS>;
        DispatchSizeX = 256;
        DispatchSizeY = APPLY_GROUPS_Y;
    }
    pass Apply { VertexShader = PostProcessVS; PixelShader = PS_Apply; }
}
