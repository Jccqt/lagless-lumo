// Smooth mode: makes the frame halfway between two real frames of a 30 fps
// game, from the finished pictures alone (no help from the game).
//
// 1. LumaQuarterCS, HalveCS, HalfLumaCS: brightness copies of each frame at
//    1/2, 1/4, 1/8 and 1/16 of its size.
// 2. SearchCS: guesses how each 16x16 block moved, coarsest size first. Each
//    guess is "symmetric": the block sits halfway, so it is looked up at
//    -v/2 in the older frame and +v/2 in the newer one. PropagateCS lets
//    each block try its neighbours' guesses; MedianCS removes odd ones out.
// 3. CostCS: at half size, scores how well each of the 9 nearest block
//    guesses fits around every pixel.
// 4. MarkCS, SpreadMaxCS, SpreadBlurCS: marks areas where none of the
//    guesses fits (something appeared, vanished or changed shape), grows
//    the marks and softens their edges. ConfidenceCS measures how much of
//    the picture is marked.
// 5. motion.hlsl (when "precise motion" is on): per-pixel motion, checked
//    both ways, and how far it can be trusted.
// 6. ComposePS: every pixel blends what the 9 nearby guesses show, each
//    weighted by how near its block is and how well it fits. Neighbouring
//    pixels share their guesses, so edges bend smoothly instead of breaking
//    into pieces. In the "clean" look, marked areas show the newer real
//    frame instead (they move at 30 fps there, but never ghost); in the
//    "fluid" look they stay blended. Still pixels, and HUD pixels that have
//    stayed still for a while (HistoryCS), come straight from the newer
//    frame. If too much is marked (a fast turn), the whole in-between frame
//    is the newer real frame.
//
// Each entry point uses its own registers, so one file can hold them all.

cbuffer FrameGenConstants : register(b0) {
    int2 srcSize;     // size of the texture this pass reads
    int2 dstSize;     // size of the texture this pass writes
    int2 gridSize;    // motion grid at this level: one vector per 4x4 pixels
    int2 parentSize;  // motion grid one level coarser
    int radius;       // search radius, in pixels of this level
    int topLevel;     // 1 on the coarsest level: full search, no parent
    float penalty;    // cost per pixel of straying from the predicted motion
    float halfStep;   // 1: also try half-pixel steps around the best match
    float tau;        // ComposePS: how quickly a poor fit loses weight, in levels
    int style;        // ComposePS: 0 clean (marked areas show the newer frame), 1 fluid
    int precise;      // ComposePS: 1 to use motion.hlsl's checked motion where it is trusted
    int pad;
};

SamplerState linearSampler : register(s0);

Texture2D<float4> rgbIn : register(t0);
Texture2D<float> lumaIn : register(t1);
Texture2D<float> lumaPrev : register(t2);
Texture2D<float> lumaCur : register(t3);
Texture2D<float4> parentField : register(t4);
Texture2D<float4> fieldIn : register(t5);
Texture2D<float4> prevRgb : register(t6);
Texture2D<float4> curRgb : register(t7);
Texture2D<float4> field : register(t8);
Texture2D<float> uncIn : register(t9);
Texture2D<float> confIn : register(t10);
Texture2D<float> histIn : register(t11);
Texture2D<float4> costIn0 : register(t12);
Texture2D<float4> costIn1 : register(t13);
Texture2D<float4> costIn2 : register(t14);
Texture2D<float4> preciseIn : register(t15);  // 1/4 size: halfway motion xy, trust z (motion.hlsl)

RWTexture2D<float> lumaOut : register(u0);
RWTexture2D<float4> fieldOut : register(u1);
RWTexture2D<float> uncOut : register(u2);
RWTexture2D<float> histRW : register(u3);
RWTexture2D<float> confOut : register(u4);
RWTexture2D<float4> costOut0 : register(u5);
RWTexture2D<float4> costOut1 : register(u6);
RWTexture2D<float4> costOut2 : register(u7);

// Tuning, in 8-bit brightness levels, checked against the user's footage.
static const float kErrLevels = 16.0;      // a 4x4 area whose best guess misses by more is marked
static const float kGate = 0.20;           // more than this share marked: show the real frame
static const float kStillLevels = 2.0;     // unchanged pixel: copy it exactly
static const float kStillColour = 6.0;     // ... and no colour channel may differ by more
static const int kStillAround = 6;         // ... and this many of the 3x3 around it are unchanged too
static const float kHistoryStill = 4.0;    // "still" for the HUD history
static const float kHistoryFrames = 6.0;   // still this many real frames in a row: treat as HUD
static const float kSpread = 12.0;         // ComposePS: how far a block's guess reaches, in pixels
static const float kCameLevels = 24.0;     // what is new here matches where it came from: something moved in

float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// Each output pixel is the average of a 4x4 block: four bilinear samples,
// each taken where four pixels meet.
[numthreads(8, 8, 1)]
void LumaQuarterCS(uint3 id : SV_DispatchThreadID) {
    if (any(int2(id.xy) >= dstSize)) return;
    const float2 inv = 1.0 / float2(srcSize);
    const float2 base = float2(id.xy) * 4.0;
    float sum = 0.0;
    [unroll] for (int j = 0; j < 2; ++j) {
        [unroll] for (int i = 0; i < 2; ++i) {
            const float2 p = base + float2(1 + 2 * i, 1 + 2 * j);
            sum += Luma(rgbIn.SampleLevel(linearSampler, p * inv, 0).rgb);
        }
    }
    lumaOut[id.xy] = sum * 0.25;
}

// Half size: one bilinear sample where four pixels meet.
[numthreads(8, 8, 1)]
void HalveCS(uint3 id : SV_DispatchThreadID) {
    if (any(int2(id.xy) >= dstSize)) return;
    const float2 p = float2(id.xy) * 2.0 + 1.0;
    lumaOut[id.xy] = lumaIn.SampleLevel(linearSampler, p / float2(srcSize), 0);
}

// Brightness at half size: one bilinear sample where four pixels meet.
[numthreads(8, 8, 1)]
void HalfLumaCS(uint3 id : SV_DispatchThreadID) {
    if (any(int2(id.xy) >= dstSize)) return;
    const float2 p = float2(id.xy) * 2.0 + 1.0;
    lumaOut[id.xy] = Luma(rgbIn.SampleLevel(linearSampler, p / float2(srcSize), 0).rgb);
}

// Mean brightness difference, in 8-bit levels, between a block of the older
// frame moved back by v/2 and the newer frame moved forward by v/2. The
// window is 6x6 pixels around the 4x4 block, so neighbours overlap a little.
float BlockCost(int2 block, float2 v) {
    const float2 inv = 1.0 / float2(srcSize);
    const float2 origin = float2(block * 4) - 0.5;  // centre of the window's first pixel
    const float2 halfV = v * 0.5;
    float cost = 0.0;
    [unroll] for (int y = 0; y < 6; ++y) {
        [unroll] for (int x = 0; x < 6; ++x) {
            const float2 p = origin + float2(x, y);
            const float a = lumaPrev.SampleLevel(linearSampler, (p - halfV) * inv, 0);
            const float b = lumaCur.SampleLevel(linearSampler, (p + halfV) * inv, 0);
            cost += abs(a - b);
        }
    }
    return cost * (255.0 / 36.0);
}

float Stray(float2 v, float2 predicted) {
    return penalty * (abs(v.x - predicted.x) + abs(v.y - predicted.y));
}

[numthreads(8, 8, 1)]
void SearchCS(uint3 id : SV_DispatchThreadID) {
    const int2 b = int2(id.xy);
    if (any(b >= gridSize)) return;

    float2 predicted = float2(0.0, 0.0);
    float2 best = float2(0.0, 0.0);
    float bestCost = 1e9;

    if (topLevel != 0) {
        // Coarsest level: try every motion within the radius. A slight
        // preference for small motion settles flat areas (sky, walls).
        [loop] for (int y = -radius; y <= radius; ++y) {
            [loop] for (int x = -radius; x <= radius; ++x) {
                const float2 v = float2(x, y);
                const float c = BlockCost(b, v) + 0.5 * Stray(v, predicted);
                if (c < bestCost) {
                    bestCost = c;
                    best = v;
                }
            }
        }
    } else {
        // Finer levels: start from the coarser level's guesses for this
        // block and its neighbours (each doubled, as the pixels are now
        // half the size), and from "no motion".
        const int2 pb = min(b / 2, parentSize - 1);
        predicted = parentField.Load(int3(pb, 0)).xy * 2.0;
        best = predicted;
        bestCost = BlockCost(b, predicted);
        const int2 offsets[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
        [unroll] for (int k = 0; k < 4; ++k) {
            const int2 q = clamp(pb + offsets[k], int2(0, 0), parentSize - 1);
            const float2 v = parentField.Load(int3(q, 0)).xy * 2.0;
            const float c = BlockCost(b, v) + Stray(v, predicted);
            if (c < bestCost) {
                bestCost = c;
                best = v;
            }
        }
        const float still = BlockCost(b, float2(0.0, 0.0)) + Stray(float2(0.0, 0.0), predicted);
        if (still < bestCost) {
            bestCost = still;
            best = float2(0.0, 0.0);
        }

        // Then look around the best start.
        const float2 start = best;
        [loop] for (int y = -radius; y <= radius; ++y) {
            [loop] for (int x = -radius; x <= radius; ++x) {
                if (x == 0 && y == 0) continue;
                const float2 v = start + float2(x, y);
                const float c = BlockCost(b, v) + Stray(v, predicted);
                if (c < bestCost) {
                    bestCost = c;
                    best = v;
                }
            }
        }
    }

    if (halfStep > 0.0) {
        const float2 start = best;
        const float2 steps[8] = {float2(-0.5, -0.5), float2(0.0, -0.5), float2(0.5, -0.5),
                                 float2(-0.5, 0.0), float2(0.5, 0.0), float2(-0.5, 0.5),
                                 float2(0.0, 0.5), float2(0.5, 0.5)};
        [unroll] for (int k = 0; k < 8; ++k) {
            const float2 v = start + steps[k];
            const float c = BlockCost(b, v) + Stray(v, predicted);
            if (c < bestCost) {
                bestCost = c;
                best = v;
            }
        }
    }

    // Keep how well the chosen motion fits, without the preference term.
    fieldOut[b] = float4(best, BlockCost(b, best), 0.0);
}

// Each block tries the motion of its eight neighbours and keeps whichever
// fits best. A neighbour's motion must fit a little better to win, so a
// block's own good match is kept.
[numthreads(8, 8, 1)]
void PropagateCS(uint3 id : SV_DispatchThreadID) {
    const int2 b = int2(id.xy);
    if (any(b >= gridSize)) return;
    float2 best = fieldIn.Load(int3(b, 0)).xy;
    float bestFit = BlockCost(b, best);
    float bestCost = bestFit;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            const int2 q = clamp(b + int2(x, y), int2(0, 0), gridSize - 1);
            const float2 v = fieldIn.Load(int3(q, 0)).xy;
            const float fit = BlockCost(b, v);
            const float c = fit + 0.5 * penalty;
            if (c < bestCost) {
                bestCost = c;
                bestFit = fit;
                best = v;
            }
        }
    }
    fieldOut[b] = float4(best, bestFit, 0.0);
}

// The vector of the 3x3 neighbourhood closest to all the others (a "vector
// median"): removes single wrong guesses without blurring real edges.
[numthreads(8, 8, 1)]
void MedianCS(uint3 id : SV_DispatchThreadID) {
    const int2 b = int2(id.xy);
    if (any(b >= gridSize)) return;
    float4 v[9];
    [unroll] for (int y = 0; y < 3; ++y) {
        [unroll] for (int x = 0; x < 3; ++x) {
            const int2 q = clamp(b + int2(x - 1, y - 1), int2(0, 0), gridSize - 1);
            v[y * 3 + x] = fieldIn.Load(int3(q, 0));
        }
    }
    float4 best = v[4];
    float bestSum = 1e9;
    [unroll] for (int i = 0; i < 9; ++i) {
        float sum = 0.0;
        [unroll] for (int j = 0; j < 9; ++j) {
            sum += abs(v[i].x - v[j].x) + abs(v[i].y - v[j].y);
        }
        if (sum < bestSum) {
            bestSum = sum;
            best = v[i];
        }
    }
    fieldOut[b] = float4(best.xy, v[4].z, 0.0);
}

// The block grid holds one guess per 16x16 pixels, centred at 16 * i + 8.
// The block nearest a full-size position (pixel edges at whole numbers).
int2 NearestBlock(float2 pos) {
    return clamp(int2(round((pos - 8.0) / 16.0)), int2(0, 0), gridSize - 1);
}

// Candidate k (0..8) of the 3x3 blocks around a block, and its guess in
// full-size pixels.
int2 CandidateBlock(int2 nearest, int k) {
    return clamp(nearest + int2(k % 3 - 1, k / 3 - 1), int2(0, 0), gridSize - 1);
}
float2 CandidateMotion(int2 block) { return field.Load(int3(block, 0)).xy * 4.0; }

// At half size (srcSize): for each pixel, how well each of the 9 nearby
// guesses fits over the 3x3 half-size pixels around it, in levels, and the
// best of them. lumaPrev/lumaCur: half-size brightness; field: block guesses.
[numthreads(8, 8, 1)]
void CostCS(uint3 id : SV_DispatchThreadID) {
    const int2 q = int2(id.xy);
    if (any(q >= srcSize)) return;
    const float2 inv = 1.0 / float2(srcSize);
    const int2 nearest = NearestBlock(float2(q) * 2.0 + 1.0);
    float c[9];
    float best = 1e9;
    [unroll] for (int k = 0; k < 9; ++k) {
        const float2 v = CandidateMotion(CandidateBlock(nearest, k)) * 0.25;  // half of v, at half size
        float sum = 0.0;
        [unroll] for (int y = -1; y <= 1; ++y) {
            [unroll] for (int x = -1; x <= 1; ++x) {
                const float2 p = float2(q) + 0.5 + float2(x, y);
                sum += abs(lumaPrev.SampleLevel(linearSampler, (p - v) * inv, 0) -
                           lumaCur.SampleLevel(linearSampler, (p + v) * inv, 0));
            }
        }
        c[k] = sum * (255.0 / 9.0);
        best = min(best, c[k]);
    }
    costOut0[q] = float4(c[0], c[1], c[2], c[3]);
    costOut1[q] = float4(c[4], c[5], c[6], c[7]);
    costOut2[q] = float4(c[8], best, 0.0, 0.0);
}

// One value per 4x4 pixels (dstSize): 1 where even the best guess misses.
// Reads the best fit at half size (costIn2.y, srcSize).
[numthreads(8, 8, 1)]
void MarkCS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    float sum = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            sum += costIn2.Load(int3(min(c * 2 + int2(x, y), srcSize - 1), 0)).y;
        }
    }
    uncOut[c] = sum * 0.25 > kErrLevels ? 1.0 : 0.0;
}

// Grows the marks by two cells: the largest of the 5x5 around.
[numthreads(8, 8, 1)]
void SpreadMaxCS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    float m = 0.0;
    [unroll] for (int y = -2; y <= 2; ++y) {
        [unroll] for (int x = -2; x <= 2; ++x) {
            m = max(m, uncIn.Load(int3(clamp(c + int2(x, y), int2(0, 0), dstSize - 1), 0)));
        }
    }
    uncOut[c] = m;
}

// Softens the edge of the marks: the mean of the 5x5 around, a bit stronger.
[numthreads(8, 8, 1)]
void SpreadBlurCS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    float s = 0.0;
    [unroll] for (int y = -2; y <= 2; ++y) {
        [unroll] for (int x = -2; x <= 2; ++x) {
            s += uncIn.Load(int3(clamp(c + int2(x, y), int2(0, 0), dstSize - 1), 0));
        }
    }
    uncOut[c] = saturate(s / 25.0 * 1.5);
}

// The share of the picture that is marked, by one group of 256 threads.
groupshared float partialSums[256];
[numthreads(16, 16, 1)]
void ConfidenceCS(uint3 gtid : SV_GroupThreadID) {
    const uint t = gtid.y * 16 + gtid.x;
    float s = 0.0;
    for (int y = int(gtid.y); y < dstSize.y; y += 16) {
        for (int x = int(gtid.x); x < dstSize.x; x += 16) {
            s += uncIn.Load(int3(x, y, 0));
        }
    }
    partialSums[t] = s;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint n = 128; n > 0; n >>= 1) {
        if (t < n) partialSums[t] += partialSums[t + n];
        GroupMemoryBarrierWithGroupSync();
    }
    if (t == 0) confOut[int2(0, 0)] = partialSums[0] / float(max(dstSize.x * dstSize.y, 1));
}

// Counts, per pixel, how many real frames in a row it has stayed still.
// Run with every new real frame, before the newer frame becomes "previous".
[numthreads(8, 8, 1)]
void HistoryCS(uint3 id : SV_DispatchThreadID) {
    const int2 p = int2(id.xy);
    if (any(p >= srcSize)) return;
    const float d = abs(Luma(prevRgb.Load(int3(p, 0)).rgb) - Luma(curRgb.Load(int3(p, 0)).rgb)) * 255.0;
    histRW[p] = d < kHistoryStill ? min(histRW[p] + 1.0, 255.0) : 0.0;
}

// Bilinear read of the 1/4-size checked motion (pos in its pixels, centres
// at i + 0.5), with Load so it works whatever filtering the card offers.
float4 PreciseAt(float2 pos) {
    uint w, h;
    preciseIn.GetDimensions(w, h);
    const int2 hi = int2(w, h) - 1;
    const float2 q = pos - 0.5;
    const int2 i = int2(floor(q));
    const float2 f = q - float2(i);
    const float4 a = preciseIn.Load(int3(clamp(i, int2(0, 0), hi), 0));
    const float4 b = preciseIn.Load(int3(clamp(i + int2(1, 0), int2(0, 0), hi), 0));
    const float4 c = preciseIn.Load(int3(clamp(i + int2(0, 1), int2(0, 0), hi), 0));
    const float4 d = preciseIn.Load(int3(clamp(i + int2(1, 1), int2(0, 0), hi), 0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Whether a pixel looks the same in both real frames.
bool Unchanged(int2 p) {
    p = clamp(p, int2(0, 0), srcSize - 1);
    const float3 d = (prevRgb.Load(int3(p, 0)).rgb - curRgb.Load(int3(p, 0)).rgb) * 255.0;
    return abs(Luma(d)) < kStillLevels && max(abs(d.r), max(abs(d.g), abs(d.b))) < kStillColour;
}

// A pixel is still when it and most pixels around it are unchanged. In moving
// text and edges, single pixels match by chance: copying those leaves specks.
bool IsStill(int2 p) {
    if (!Unchanged(p)) return false;
    int same = 0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            same += Unchanged(p + int2(x, y)) ? 1 : 0;
        }
    }
    return same >= kStillAround;
}

// Whether what the newer frame shows around a pixel was somewhere else in the
// older one, a nearby guess away. True for a character that walked there, not
// for HUD text that just changed.
bool CameFromElsewhere(int2 ip) {
    const float2 inv = 1.0 / float2(srcSize);
    const int2 nearest = NearestBlock(float2(ip / 2) * 2.0 + 1.0);
    float now[9];
    [unroll] for (int n = 0; n < 9; ++n) {
        const int2 at = clamp(ip + int2(n % 3 - 1, n / 3 - 1) * 2, int2(0, 0), srcSize - 1);
        now[n] = Luma(curRgb.Load(int3(at, 0)).rgb);
    }
    float best = 1e9;
    [loop] for (int k = 0; k < 9; ++k) {
        const float2 v = CandidateMotion(CandidateBlock(nearest, k));
        if (dot(v, v) <= 1.0) continue;
        float off = 0.0;
        [unroll] for (int m = 0; m < 9; ++m) {
            const float2 at = float2(ip) + 0.5 + float2(m % 3 - 1, m / 3 - 1) * 2.0 - v;
            off += abs(Luma(prevRgb.SampleLevel(linearSampler, at * inv, 0).rgb) - now[m]);
        }
        best = min(best, off * (255.0 / 9.0));
    }
    return best < kCameLevels;
}

// A pixel that was still for a while counts as HUD. The background just ahead
// of a walking character was still too, but it is not HUD: copying it would
// put the character's front edge in its new place while the rest is halfway.
bool IsHud(int2 ip) {
    if (histIn.Load(int3(ip, 0)) < kHistoryFrames) return false;
    const float d = Luma(prevRgb.Load(int3(ip, 0)).rgb) - Luma(curRgb.Load(int3(ip, 0)).rgb);
    [branch] if (abs(d) * 255.0 < kHistoryStill) return true;
    return !CameFromElsewhere(ip);
}

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

// Draws the in-between frame at the real frames' own size (srcSize).
// dstSize: the marks' size; gridSize: the block grid's.
float4 ComposePS(VsOut i) : SV_Target {
    const int2 ip = int2(i.pos.xy);
    const float2 p = i.pos.xy;  // pixel centre
    const float2 inv = 1.0 / float2(srcSize);
    const float3 b0 = curRgb.Load(int3(ip, 0)).rgb;

    // Too much of the picture can't be followed (a fast turn, a cut): show
    // the newer real frame rather than a broken guess.
    if (confIn.Load(int3(0, 0, 0)) > kGate) return float4(b0, 1.0);

    // Still pixels, and HUD pixels that have been still for a while, come
    // straight from the newer frame, so text and icons stay crisp.
    if (IsStill(ip) || IsHud(ip)) return float4(b0, 1.0);

    // The half-size pixel holding this one decides which 9 guesses to use,
    // so the scores in the cost textures match them.
    const int2 q = ip / 2;
    const int2 nearest = NearestBlock(float2(q) * 2.0 + 1.0);
    const float4 c0 = costIn0.Load(int3(q, 0));
    const float4 c1 = costIn1.Load(int3(q, 0));
    const float4 c2 = costIn2.Load(int3(q, 0));
    const float cost[9] = {c0.x, c0.y, c0.z, c0.w, c1.x, c1.y, c1.z, c1.w, c2.x};
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 1e-6;
    [unroll] for (int k = 0; k < 9; ++k) {
        const int2 block = CandidateBlock(nearest, k);
        const float2 v = CandidateMotion(block);
        const float2 d = float2(block * 16 + 8) - p;
        const float w = exp(-dot(d, d) / (2.0 * kSpread * kSpread)) * exp(-cost[k] / tau);
        const float3 a = prevRgb.SampleLevel(linearSampler, (p - 0.5 * v) * inv, 0).rgb;
        const float3 b = curRgb.SampleLevel(linearSampler, (p + 0.5 * v) * inv, 0).rgb;
        sum += w * 0.5 * (a + b);
        weight += w;
    }
    float3 color = sum / weight;
    if (precise != 0) {
        // Where the per-pixel motion passed its checks, follow it instead,
        // as far as it is trusted.
        const float4 m = PreciseAt(p * 0.25);
        if (m.z > 0.001) {
            const float3 a = prevRgb.SampleLevel(linearSampler, (p - 0.5 * m.xy) * inv, 0).rgb;
            const float3 b = curRgb.SampleLevel(linearSampler, (p + 0.5 * m.xy) * inv, 0).rgb;
            color = lerp(color, 0.5 * (a + b), m.z);
        }
    }
    if (style == 0) {
        // Clean look: where no guess fits, show the newer real frame. This
        // comes last, so precise motion never brings a see-through double
        // back into those areas.
        const float u = uncIn.Load(int3(min(ip / 4, dstSize - 1), 0));
        color = lerp(color, b0, u);
    }
    return float4(color, 1.0);
}

// One triangle that covers the whole target (the self-test draws with it;
// the app uses the renderer's own copy).
VsOut FullscreenVS(uint id : SV_VertexID) {
    VsOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float4 CopyPS(VsOut i) : SV_Target {
    return rgbIn.SampleLevel(linearSampler, i.uv, 0);
}
