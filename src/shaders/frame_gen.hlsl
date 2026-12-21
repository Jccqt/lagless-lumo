// Smooth mode: makes the frame halfway between two real frames of a 30 fps
// game, from the finished pictures alone (no help from the game).
//
// 1. LumaQuarterCS, HalveCS: a small brightness copy of each frame at 1/4,
//    1/8 and 1/16 of its size.
// 2. SearchCS: guesses how each 4x4 block moved, coarsest size first. Each
//    guess is "symmetric": the block sits halfway, so it is looked up at
//    -v/2 in the older frame and +v/2 in the newer one. That fills every
//    pixel of the in-between frame exactly once, with no holes.
//    PropagateCS then lets each block try its neighbours' guesses, which
//    spreads good guesses into flat or repeating areas (run twice a level).
// 3. MedianCS: replaces odd guesses with the most typical one nearby.
// 4. WarpPS: draws the in-between frame at full size from both real frames.
//    Pixels that did not change are copied exactly, so a still HUD stays
//    sharp, and where the motion guess fits worse than "no motion" the
//    pixel falls back towards a plain mix.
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

RWTexture2D<float> lumaOut : register(u0);
RWTexture2D<float4> fieldOut : register(u1);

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

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

// Draws the in-between frame at the real frames' own size.
float4 WarpPS(VsOut i) : SV_Target {
    const float2 p = i.pos.xy;  // pixel centre
    const float2 inv = 1.0 / float2(srcSize);

    // The final grid has one vector per 16x16 pixels, in quarter-size pixels.
    const float4 f = field.SampleLevel(linearSampler, p / (float2(gridSize) * 16.0), 0);
    const float2 v = f.xy * 4.0;

    const int3 ip = int3(int2(p), 0);
    const float3 a0 = prevRgb.Load(ip).rgb;
    const float3 b0 = curRgb.Load(ip).rgb;
    const float still = abs(Luma(a0) - Luma(b0)) * 255.0;
    if (still < 1.5) return float4(b0, 1.0);  // unchanged: copy it exactly

    const float3 a = prevRgb.SampleLevel(linearSampler, (p - 0.5 * v) * inv, 0).rgb;
    const float3 b = curRgb.SampleLevel(linearSampler, (p + 0.5 * v) * inv, 0).rgb;
    const float moved = abs(Luma(a) - Luma(b)) * 255.0;

    // Where following the motion fits worse than standing still (an object
    // uncovering what was behind it, or a wrong guess), lean towards a
    // plain mix of the two frames, which never tears or smears.
    const float w = saturate((moved - still) / 16.0);
    return float4(lerp(0.5 * (a + b), 0.5 * (a0 + b0), w), 1.0);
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
