// Smooth mode, precise motion: per-pixel motion between two real frames,
// checked both ways, so the in-between frame can follow it where it can be
// trusted. Our own implementation of the "dense inverse search" idea
// (Kroeger, Timofte, Dai and Van Gool, "Fast Optical Flow using Dense
// Inverse Search", ECCV 2016), tuned on the user's footage.
//
// For each direction (older -> newer, then newer -> older), on brightness
// copies at 1/64, 1/32, 1/16, 1/8 and 1/4 of the frame size, coarsest first:
// 1. PatchStartCS: 8x8 patches every 4 pixels start from the coarser size's
//    motion (none on the coarsest size).
// 2. PatchSpreadCS: each patch tries its four neighbours' motion and keeps
//    whichever fits best.
// 3. PatchRefineCS: Gauss-Newton steps move each patch to where it fits
//    best (brightness differences are compared after removing each patch's
//    mean, so a slow fade doesn't mislead it). A patch that ends up fitting
//    worse than where it started goes back to its start.
//    Steps 2 and 3 run twice.
// 4. DensifyCS: every pixel takes a weighted mean of the patches covering
//    it; a patch that fits this pixel badly counts less.
// Then, at 1/4 size:
// 5. CheckCS: the two directions must agree (moving there and back lands
//    where it started), and the two frames, each moved halfway, must look
//    alike. TrustCS turns both checks into a trust value, shrinks the
//    trusted areas a little (their edges are the riskiest part) and
//    MotionCS softens it.
// frame_gen.hlsl's ComposePS then uses this motion where it is trusted and
// its own soft blend everywhere else.
//
// Positions follow frame_gen.hlsl: a pixel's centre is at (i + 0.5).

cbuffer MotionConstants : register(b0) {
    int2 levelSize;   // brightness size of this level
    int2 patchCount;  // patches across and down
    int2 coarseSize;  // the coarser level's size
    int coarsest;     // 1 on the coarsest level: start from no motion
    int finalStep;    // PatchRefineCS: 1 on the last round (compare with the start)
};

SamplerState linearSampler : register(s0);

Texture2D<float> fromLuma : register(t0);      // the frame the motion starts from
Texture2D<float> toLuma : register(t1);        // the frame it goes to
Texture2D<float4> patchIn : register(t2);      // per patch: motion xy, fit z
Texture2D<float4> patchStart : register(t3);   // per patch: where it started
Texture2D<float2> coarseMotion : register(t4); // the coarser level's motion
Texture2D<float2> forwardMotion : register(t5);  // 1/4 size, older -> newer, 1/4-size pixels
Texture2D<float2> backwardMotion : register(t6); // 1/4 size, newer -> older
Texture2D<float4> checkIn : register(t7);      // halfway motion xy, agreement z, look-alike error w
Texture2D<float> trustIn : register(t8);

RWTexture2D<float4> patchOut : register(u0);
RWTexture2D<float4> patchStartOut : register(u1);
RWTexture2D<float2> motionOut : register(u2);
RWTexture2D<float4> checkOut : register(u3);
RWTexture2D<float> trustOut : register(u4);
RWTexture2D<float4> finalOut : register(u5);   // halfway motion xy (full-size pixels), trust z

static const int kPatch = 8;
static const int kStride = 4;
static const int kSteps = 8;              // Gauss-Newton steps per round
static const float kAgreePixels = 8.0;    // there-and-back error with 1/e^0.5 trust, full-size pixels
static const float kLookLevels = 32.0;    // look-alike error with 1/e trust, 8-bit levels

int2 PatchCorner(int2 i) { return min(i * kStride, levelSize - kPatch); }

float FromAt(int2 p) { return fromLuma.Load(int3(clamp(p, int2(0, 0), levelSize - 1), 0)); }
float ToAt(float2 pos) { return toLuma.SampleLevel(linearSampler, pos / float2(levelSize), 0); }

// Mean squared difference between the patch and where it lands, after each
// has its own mean removed.
float PatchError(int2 corner, float2 u) {
    float s1 = 0.0, s2 = 0.0;
    [unroll] for (int y = 0; y < kPatch; ++y) {
        [unroll] for (int x = 0; x < kPatch; ++x) {
            const int2 p = corner + int2(x, y);
            const float d = ToAt(float2(p) + 0.5 + u) - FromAt(p);
            s1 += d;
            s2 += d * d;
        }
    }
    const float n = float(kPatch * kPatch);
    return (s2 - s1 * s1 / n) / n;
}

// Bilinear read of a motion texture with Load, clamped at the edges
// (pos: a position in that texture's pixels, centres at i + 0.5).
float2 MotionAt(Texture2D<float2> t, float2 pos, int2 size) {
    const float2 q = pos - 0.5;
    const int2 i = int2(floor(q));
    const float2 f = q - float2(i);
    const int2 hi = size - 1;
    const float2 a = t.Load(int3(clamp(i, int2(0, 0), hi), 0));
    const float2 b = t.Load(int3(clamp(i + int2(1, 0), int2(0, 0), hi), 0));
    const float2 c = t.Load(int3(clamp(i + int2(0, 1), int2(0, 0), hi), 0));
    const float2 d = t.Load(int3(clamp(i + int2(1, 1), int2(0, 0), hi), 0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

[numthreads(8, 8, 1)]
void PatchStartCS(uint3 id : SV_DispatchThreadID) {
    const int2 i = int2(id.xy);
    if (any(i >= patchCount)) return;
    const int2 corner = PatchCorner(i);
    float2 u = float2(0.0, 0.0);
    if (coarsest == 0) {
        const float2 ratio = float2(coarseSize) / float2(levelSize);
        const float2 centre = float2(corner) + kPatch * 0.5;
        u = MotionAt(coarseMotion, centre * ratio, coarseSize) / ratio;
    }
    const float4 start = float4(u, PatchError(corner, u), 0.0);
    patchOut[i] = start;
    patchStartOut[i] = start;
}

[numthreads(8, 8, 1)]
void PatchSpreadCS(uint3 id : SV_DispatchThreadID) {
    const int2 i = int2(id.xy);
    if (any(i >= patchCount)) return;
    const int2 corner = PatchCorner(i);
    float4 best = patchIn.Load(int3(i, 0));
    const int2 offsets[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
    [unroll] for (int k = 0; k < 4; ++k) {
        const int2 j = clamp(i + offsets[k], int2(0, 0), patchCount - 1);
        const float2 u = patchIn.Load(int3(j, 0)).xy;
        const float e = PatchError(corner, u);
        if (e < best.z) best = float4(u, e, 0.0);
    }
    patchOut[i] = best;
}

[numthreads(8, 8, 1)]
void PatchRefineCS(uint3 id : SV_DispatchThreadID) {
    const int2 i = int2(id.xy);
    if (any(i >= patchCount)) return;
    const int2 corner = PatchCorner(i);

    // The patch's gradients with their means removed, and the 2x2 matrix
    // they make (the same for every step: the "inverse" in inverse search).
    float gxMean = 0.0, gyMean = 0.0, hxx = 0.0, hyy = 0.0, hxy = 0.0;
    [unroll] for (int y = 0; y < kPatch; ++y) {
        [unroll] for (int x = 0; x < kPatch; ++x) {
            const int2 p = corner + int2(x, y);
            const float gx = 0.5 * (FromAt(p + int2(1, 0)) - FromAt(p - int2(1, 0)));
            const float gy = 0.5 * (FromAt(p + int2(0, 1)) - FromAt(p - int2(0, 1)));
            gxMean += gx;
            gyMean += gy;
            hxx += gx * gx;
            hyy += gy * gy;
            hxy += gx * gy;
        }
    }
    const float n = float(kPatch * kPatch);
    gxMean /= n;
    gyMean /= n;
    hxx = hxx - n * gxMean * gxMean + 1e-4;
    hyy = hyy - n * gyMean * gyMean + 1e-4;
    hxy = hxy - n * gxMean * gyMean;
    const float det = hxx * hyy - hxy * hxy;

    float2 u = patchIn.Load(int3(i, 0)).xy;
    [loop] for (int s = 0; s < kSteps; ++s) {
        float bx = 0.0, by = 0.0;
        [unroll] for (int y = 0; y < kPatch; ++y) {
            [unroll] for (int x = 0; x < kPatch; ++x) {
                const int2 p = corner + int2(x, y);
                const float gx = 0.5 * (FromAt(p + int2(1, 0)) - FromAt(p - int2(1, 0))) - gxMean;
                const float gy = 0.5 * (FromAt(p + int2(0, 1)) - FromAt(p - int2(0, 1))) - gyMean;
                // With mean-free gradients, the patch means drop out.
                const float d = ToAt(float2(p) + 0.5 + u) - FromAt(p);
                bx += gx * d;
                by += gy * d;
            }
        }
        if (det > 1e-12) u -= float2(hyy * bx - hxy * by, hxx * by - hxy * bx) / det;
    }
    float e = PatchError(corner, u);
    if (finalStep != 0) {
        const float4 start = patchStart.Load(int3(i, 0));
        if (e > start.z) {
            u = start.xy;
            e = start.z;
        }
    }
    patchOut[i] = float4(u, e, 0.0);
}

[numthreads(8, 8, 1)]
void DensifyCS(uint3 id : SV_DispatchThreadID) {
    const int2 p = int2(id.xy);
    if (any(p >= levelSize)) return;
    const float here = FromAt(p);
    const int2 nearest = p / kStride;
    float2 sum = float2(0.0, 0.0);
    float weight = 0.0;
    [unroll] for (int dy = -1; dy <= 1; ++dy) {
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            const int2 i = nearest + int2(dx, dy);
            if (any(i < 0) || any(i >= patchCount)) continue;
            const int2 corner = PatchCorner(i);
            if (any(p < corner) || any(p >= corner + kPatch)) continue;
            const float2 u = patchIn.Load(int3(i, 0)).xy;
            const float miss = abs(ToAt(float2(p) + 0.5 + u) - here) * 255.0;
            const float w = 1.0 / max(1.0, miss);
            sum += w * u;
            weight += w;
        }
    }
    motionOut[p] = weight > 0.0 ? sum / weight : float2(0.0, 0.0);
}

// 1/4 size. fromLuma: older frame, toLuma: newer frame. Writes the halfway
// motion in full-size pixels.
[numthreads(8, 8, 1)]
void CheckCS(uint3 id : SV_DispatchThreadID) {
    const int2 p = int2(id.xy);
    if (any(p >= levelSize)) return;
    const float2 centre = float2(p) + 0.5;
    // DensifyCS writes 1/4-size pixels; four of them make a full-size pixel.
    const float2 fwdQ = forwardMotion.Load(int3(p, 0));
    const float2 bwdQ = backwardMotion.Load(int3(p, 0));
    const float2 there = 4.0 * (fwdQ + MotionAt(backwardMotion, centre + fwdQ, levelSize));
    const float2 back = 4.0 * (bwdQ + MotionAt(forwardMotion, centre + bwdQ, levelSize));
    const float agree = exp(-(dot(there, there) + dot(back, back)) /
                            (2.0 * kAgreePixels * kAgreePixels));
    const float2 fwd = 4.0 * fwdQ;
    const float2 bwd = 4.0 * bwdQ;
    const float2 v = 0.5 * (fwd - bwd);
    const float2 h = v * 0.125;  // half the motion, in 1/4-size pixels
    const float older = fromLuma.SampleLevel(linearSampler, (centre - h) / float2(levelSize), 0);
    const float newer = toLuma.SampleLevel(linearSampler, (centre + h) / float2(levelSize), 0);
    checkOut[p] = float4(v, agree, abs(older - newer) * 255.0);
}

// Trust: agreement times how alike the two halfway pictures look (their
// error averaged over 3x3), then the smallest trust of the 3x3 around.
[numthreads(8, 8, 1)]
void TrustCS(uint3 id : SV_DispatchThreadID) {
    const int2 p = int2(id.xy);
    if (any(p >= levelSize)) return;
    const int2 hi = levelSize - 1;
    float lowest = 1.0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const int2 q = clamp(p + int2(x, y), int2(0, 0), hi);
            float err = 0.0;
            [unroll] for (int b = -1; b <= 1; ++b) {
                [unroll] for (int a = -1; a <= 1; ++a) {
                    err += checkIn.Load(int3(clamp(q + int2(a, b), int2(0, 0), hi), 0)).w;
                }
            }
            const float t = checkIn.Load(int3(q, 0)).z * exp(-(err / 9.0) / kLookLevels);
            lowest = min(lowest, t);
        }
    }
    trustOut[p] = lowest;
}

// Softens the trust over 5x5 and packs it with the halfway motion.
[numthreads(8, 8, 1)]
void MotionCS(uint3 id : SV_DispatchThreadID) {
    const int2 p = int2(id.xy);
    if (any(p >= levelSize)) return;
    const int2 hi = levelSize - 1;
    float s = 0.0;
    [unroll] for (int y = -2; y <= 2; ++y) {
        [unroll] for (int x = -2; x <= 2; ++x) {
            s += trustIn.Load(int3(clamp(p + int2(x, y), int2(0, 0), hi), 0));
        }
    }
    finalOut[p] = float4(checkIn.Load(int3(p, 0)).xy, s / 25.0, 0.0);
}
