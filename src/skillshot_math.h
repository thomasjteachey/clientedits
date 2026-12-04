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

// A: the stage-0 matrix 0x7E2D60 produced for the box with no extra matrix.
// E (out): identity except the upper-left 2x2, = inverse(A'xy) * G, where
// G maps a world offset to (along / T, across / T).
static bool SkillShot_Extra(const float* A, float dirX, float dirY, float T, float* E)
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
    double const g00 =  dirX / T, g01 = -dirY / T;
    double const g10 =  dirY / T, g11 =  dirX / T;
    for (int i = 0; i < 16; ++i) E[i] = 0.0f;
    E[0]  = (float)(ia * g00 + ib * g10);
    E[1]  = (float)(ia * g01 + ib * g11);
    E[4]  = (float)(ic * g00 + id * g10);
    E[5]  = (float)(ic * g01 + id * g11);
    E[10] = 1.0f;
    E[15] = 1.0f;
    return true;
}
