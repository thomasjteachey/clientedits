// skillshot_math.h - the geometry behind the skillshot arrow (skillshot.cpp),
// kept free of Windows and Wow.exe so selftest-style harnesses can include it.
//
// The client's ground-target decal (0x7E4370) projects one texture onto the
// terrain inside an axis-aligned box. 0x7E2D60 builds the stage-0 texture
// matrix A for that box (row vectors, D3D style):
//     uv = (p - boxCenter) * A' + 0.5       A' = A's linear part
// and lets the caller append an extra matrix E BEFORE the +0.5:
//     uv = (p - boxCenter) * A' * E + 0.5
// (0x4C2370 is this = this * arg, and 0x7E2D60 adds the 0.5 afterwards).
//
// So the arrow keeps the stock box/projection and only supplies E: the box is
// a square centred on the arrow's midpoint, and E turns "world offset from the
// centre" into "offset along the arrow / across it", divided by the texture's
// world size. A' is read back at runtime, so neither its fixed -90 degree
// rotation nor its handedness has to be known here.
#pragma once
#include <math.h>

struct SkillShotBox {
    float minX, minY, minZ, maxX, maxY, maxZ;   // the CAaBox layout 0x7E4370 reads
};

// Texture layout, shared with tools/make_arrow.py: the arrow runs along +u
// (left to right in the image), tail at kArrowU0, tip at kArrowU1, centred on
// v = 0.5. The texture's world size is length / (kArrowU1 - kArrowU0).
static const float kArrowU0 = 0.16f;
static const float kArrowU1 = 0.84f;

// Line art (SkillShot-Line, scripts/make_skillshot_arrow.py --style line): the
// same u layout, a body whose half-width is kLineHalfV in v and a head
// kLineHeadV wide. The across scale is chosen so the body's half-width is the
// spell's radius, whatever the length. The corners of a long, narrow diagonal
// arrow's box do sample outside [0,1] (|v - 0.5| reaches 0.005 * length / width
// + 0.025): that is safe because the reticle textures are CLAMPED - the stock
// loop at 0x4FAE35 builds CGxTexFlags 0x681BE0(filter 1, wrapU 0, wrapV 0, ...)
// and TexCreateHook reuses those flags - and every edge texel is alpha 0.
static const float kLineHalfV = 0.01f;
static const float kLineHeadV = 0.025f;
static const float kMinLineHalfWidth = 0.25f;

// px, py: the caster. dirX, dirY: unit direction. length: yards.
// zLo, zHi: height band the decal may land on.
// Fills the box and the 4x4 extra matrix. Returns false if the client's own
// matrix A (as returned by 0x7E2D60 for that box) is degenerate.
static bool SkillShot_Box(float px, float py, float dirX, float dirY, float length,
                          float zLo, float zHi, SkillShotBox* box, float* texSize)
{
    float const T  = length / (kArrowU1 - kArrowU0);   // texture side, yards
    float const cx = px + dirX * length * 0.5f;         // texture centre = arrow midpoint
    float const cy = py + dirY * length * 0.5f;
    // The texture square, turned to the arrow, must cover every box point
    // (or the corners would sample outside [0,1]): half-side <= T / (2*sqrt2).
    float const h = T * 0.35355339f * 0.995f;
    box->minX = cx - h; box->maxX = cx + h;
    box->minY = cy - h; box->maxY = cy + h;
    box->minZ = zLo;    box->maxZ = zHi;
    *texSize = T;
    return true;
}

// A line: the box is the arrow's own bounding box (half a yard of margin),
// so its corners stay near the band. Tu = texture length along the arrow,
// Tv = texture size across it, both in yards.
static bool SkillShot_LineBox(float px, float py, float dirX, float dirY, float length,
                              float halfWidth, float zLo, float zHi, SkillShotBox* box,
                              float* Tu, float* Tv)
{
    float const tu = length / (kArrowU1 - kArrowU0);
    float const tv = halfWidth / kLineHalfV;
    float const head = kLineHeadV * tv;
    float const cx = px + dirX * length * 0.5f;
    float const cy = py + dirY * length * 0.5f;
    float const ax = fabsf(dirX), ay = fabsf(dirY);
    float const ex = length * 0.5f * ax + head * ay + 0.5f;
    float const ey = length * 0.5f * ay + head * ax + 0.5f;
    box->minX = cx - ex; box->maxX = cx + ex;
    box->minY = cy - ey; box->maxY = cy + ey;
    box->minZ = zLo;     box->maxZ = zHi;
    *Tu = tu;
    *Tv = tv;
    return true;
}

// A: the stage-0 matrix 0x7E2D60 produced for the box with no extra matrix.
// E (out): identity except the upper-left 2x2, = inverse(A'xy) * G, where
// G maps a world offset to (along / Tu, across / Tv).
static bool SkillShot_Extra(const float* A, float dirX, float dirY, float Tu, float Tv, float* E)
{
    // world (dx, dy) -> (u, v) = (dx, dy) * [[a, b], [c, d]]
    double const a = A[0], b = A[1], c = A[4], d = A[5];
    double const det = a * d - b * c;
    if (!(fabs(det) > 1e-12))
        return false;
    double const ia =  d / det, ib = -b / det;     // inverse of [[a, b], [c, d]]
    double const ic = -c / det, id =  a / det;
    // G: rows are x and y; columns u (along) and v (across).
    // along = dx*dirX + dy*dirY, across = -dx*dirY + dy*dirX
    double const g00 =  dirX / Tu, g01 = -dirY / Tv;
    double const g10 =  dirY / Tu, g11 =  dirX / Tv;
    for (int i = 0; i < 16; ++i) E[i] = 0.0f;
    E[0]  = (float)(ia * g00 + ib * g10);
    E[1]  = (float)(ia * g01 + ib * g11);
    E[4]  = (float)(ic * g00 + id * g10);
    E[5]  = (float)(ic * g01 + id * g11);
    E[10] = 1.0f;
    E[15] = 1.0f;
    return true;
}
