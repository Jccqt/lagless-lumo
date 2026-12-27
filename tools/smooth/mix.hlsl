// The mixing model of model.py as Direct3D 11 shaders. An experiment: the app does not use it.
// This text goes right after src/shaders/frame_gen.hlsl and uses its helpers. The passes, in order:
//
// 0. MixSideCS, only with MIX_ASIDE: the motion on the other side of a nearby edge, at 1/4 size.
// 1. MixCluesCS: the soft blend at full size, and what the network looks at, at 1/4 size.
// 2. MixFirstCS, MixMid0CS, MixMid1CS, MixLastCS: the network, 4 channels in every slice.
// 3. MixPS: mixes the blend, the older and newer picture moved halfway, and the newer real one.
//    With MIX_ASIDE also those two moved like the other side.
//
// shaders.cs sets MIX_S (slices: channels / 4) and MIX_ASIDE (0 or 1) to fit the model.
#ifndef MIX_S
#define MIX_S 4
#endif
#ifndef MIX_ASIDE
#define MIX_ASIDE 0
#endif
#define MIX_IN (3 + MIX_ASIDE)   // slices of clues
#define MIX_OUT (1 + MIX_ASIDE)  // slices of results
#define MIX_MID0 (MIX_S + 36 * MIX_IN * MIX_S)
#define MIX_MID1 (MIX_MID0 + MIX_S + 36 * MIX_S * MIX_S)
#define MIX_LAST (MIX_MID1 + MIX_S + 36 * MIX_S * MIX_S)

cbuffer MixWeights : register(b1) {
    // For each layer: one bias for every output slice, then for every one of the 9 pixels around,
    // every input channel and every output slice, the 4 numbers to multiply by (see shaders.cs).
    float4 mixWeights[MIX_LAST + MIX_OUT + 36 * MIX_S * MIX_OUT];
};

Texture2D<float4> mixBlend : register(t16);
Texture2D<float4> mixShares : register(t17);
Texture2DArray<float4> mixIn : register(t18);
Texture2D<float4> mixSharesMore : register(t18);  // MixPS only, which does not read mixIn
Texture2D<float4> mixSide : register(t19);        // 1/4 size: motion xy, how far from the motion here z
RWTexture2D<float4> mixBlendOut : register(u0);
RWTexture2DArray<float4> mixOut : register(u1);
RWTexture2D<float4> mixSharesOut : register(u2);
RWTexture2D<float4> mixSharesMoreOut : register(u3);
RWTexture2D<float4> mixSideOut : register(u4);

groupshared float4 mixSeen[64];  // brightness of the four pictures
groupshared float mixApart[64];  // how far apart the two moved ones are
#if MIX_ASIDE
groupshared float3 mixSeenSide[64];  // the same for the two moved like the other side

// The trusted motion within 96 pixels that differs most from the motion here. Around a moving
// character, the background follows the motion a bit further out. Copies other() in model.py.
[numthreads(8, 8, 1)]
void MixSideCS(uint3 id : SV_DispatchThreadID) {
    static const int kFar[4] = {4, 8, 16, 24};
    static const int2 kWay[8] = {int2(1, 0), int2(-1, 0), int2(0, 1),  int2(0, -1),
                                 int2(1, 1), int2(1, -1), int2(-1, 1), int2(-1, -1)};
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    const float2 here = preciseIn.Load(int3(c, 0)).xy;
    float2 best = here;
    float most = 2.0;
    [unroll] for (int f = 0; f < 4; ++f) {
        [unroll] for (int w = 0; w < 8; ++w) {
            const float3 m = preciseIn.Load(int3(clamp(c + kWay[w] * kFar[f], int2(0, 0), dstSize - 1), 0)).xyz;
            const float off = length(m.xy - here);
            if (m.z > 0.7 && off > most) {
                best = m.xy;
                most = off;
            }
        }
    }
    mixSideOut[c] = float4(best, clamp(length(best - here) / 32.0, 0.0, 2.0), 0.0);
}

// As PreciseAt, for the motion of the other side.
float2 SideAt(float2 pos) {
    uint w, h;
    mixSide.GetDimensions(w, h);
    const int2 hi = int2(w, h) - 1;
    const float2 q = pos - 0.5;
    const int2 i = int2(floor(q));
    const float2 f = q - float2(i);
    const float2 a = mixSide.Load(int3(clamp(i, int2(0, 0), hi), 0)).xy;
    const float2 b = mixSide.Load(int3(clamp(i + int2(1, 0), int2(0, 0), hi), 0)).xy;
    const float2 c = mixSide.Load(int3(clamp(i + int2(0, 1), int2(0, 0), hi), 0)).xy;
    const float2 d = mixSide.Load(int3(clamp(i + int2(1, 1), int2(0, 0), hi), 0)).xy;
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}
#endif

// The older and newer picture, both moved halfway by the checked motion.
void Moved(float2 p, float2 motion, out float3 older, out float3 newer) {
    const float2 inv = 1.0 / float2(srcSize);
    older = prevRgb.SampleLevel(linearSampler, (p - 0.5 * motion) * inv, 0).rgb;
    newer = curRgb.SampleLevel(linearSampler, (p + 0.5 * motion) * inv, 0).rgb;
}

// The soft blend of the 9 nearby guesses, as in ComposePS.
float3 SoftBlend(int2 ip) {
    const float2 inv = 1.0 / float2(srcSize);
    const float2 p = float2(ip) + 0.5;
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
        sum += w * 0.5 * (prevRgb.SampleLevel(linearSampler, (p - 0.5 * v) * inv, 0).rgb +
                          curRgb.SampleLevel(linearSampler, (p + 0.5 * v) * inv, 0).rgb);
        weight += w;
    }
    return sum / weight;
}

// srcSize: full size. dstSize: 1/4 size. Every group of 8x8 pixels makes four 1/4-size ones.
[numthreads(8, 8, 1)]
void MixCluesCS(uint3 id : SV_DispatchThreadID, uint3 gt : SV_GroupThreadID, uint t : SV_GroupIndex) {
    const int2 ip = min(int2(id.xy), srcSize - 1);
    const float3 blend = SoftBlend(ip);
    float3 older, newer;
    Moved(float2(ip) + 0.5, PreciseAt((float2(ip) + 0.5) * 0.25).xy, older, newer);
    if (all(int2(id.xy) < srcSize)) mixBlendOut[ip] = float4(blend, 1.0);
    mixSeen[t] = float4(Luma(blend), Luma(older), Luma(newer), Luma(curRgb.Load(int3(ip, 0)).rgb));
    mixApart[t] = Luma(abs(older - newer));
#if MIX_ASIDE
    float3 sideOlder, sideNewer;
    Moved(float2(ip) + 0.5, SideAt((float2(ip) + 0.5) * 0.25), sideOlder, sideNewer);
    mixSeenSide[t] = float3(Luma(sideOlder), Luma(sideNewer), Luma(abs(sideOlder - sideNewer)));
#endif
    GroupMemoryBarrierWithGroupSync();
    if (any(gt.xy >= 2)) return;
    const int2 cell = int2(id.xy / 8) * 2 + int2(gt.xy);
    if (any(cell >= dstSize)) return;
    float4 seen = 0.0;
    float apart = 0.0;
    float3 side = 0.0;
    [unroll] for (uint n = 0; n < 16; ++n) {
        const uint at = (gt.y * 4 + n / 4) * 8 + gt.x * 4 + n % 4;
        seen += mixSeen[at] / 16.0;
        apart += mixApart[at] / 16.0;
#if MIX_ASIDE
        side += mixSeenSide[at] / 16.0;
#endif
    }
    const int2 last = (srcSize + 1) / 2 - 1;
    float fit = 0.0;
    [unroll] for (int m = 0; m < 4; ++m) {
        fit += costIn2.Load(int3(min(cell * 2 + int2(m % 2, m / 2), last), 0)).y * 0.25;
    }
    const float before = lumaPrev.Load(int3(cell, 0));
    mixOut[uint3(cell, 0)] = float4(seen.x - 0.5, seen.y - seen.x, seen.z - seen.x, seen.w - seen.x);
    mixOut[uint3(cell, 1)] = float4(before - seen.x, apart, preciseIn.Load(int3(cell, 0)).z, uncIn.Load(int3(cell, 0)));
#if MIX_ASIDE
    mixOut[uint3(cell, 2)] = float4(clamp(fit / 64.0, 0.0, 2.0), side.x - seen.x, side.y - seen.x, side.z);
    mixOut[uint3(cell, 3)] = float4(mixSide.Load(int3(cell, 0)).z, 0.0, 0.0, 0.0);
#else
    mixOut[uint3(cell, 2)] = float4(clamp(fit / 64.0, 0.0, 2.0), 0.0, 0.0, 0.0);
#endif
}

// One 3x3 layer whose numbers start at base. ins, outs: slices of 4 channels.
#define MIX_LAYER(base, ins, outs) \
    float4 o[outs]; \
    [unroll] for (int s = 0; s < outs; ++s) o[s] = mixWeights[base + s]; \
    [unroll] for (int n = 0; n < 9; ++n) { \
        const int2 at = clamp(c + int2(n % 3 - 1, n / 3 - 1), int2(0, 0), dstSize - 1); \
        [unroll] for (int i = 0; i < ins; ++i) { \
            const float4 v = mixIn.Load(int4(at, i, 0)); \
            const int from = base + outs + (n * ins + i) * 4 * outs; \
            [unroll] for (int r = 0; r < outs; ++r) { \
                o[r] += v.x * mixWeights[from + r] + v.y * mixWeights[from + outs + r] + \
                        v.z * mixWeights[from + 2 * outs + r] + v.w * mixWeights[from + 3 * outs + r]; \
            } \
        } \
    }

[numthreads(8, 8, 1)]
void MixFirstCS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    MIX_LAYER(0, MIX_IN, MIX_S)
    [unroll] for (int k = 0; k < MIX_S; ++k) mixOut[uint3(c, k)] = max(o[k], 0.0);
}

[numthreads(8, 8, 1)]
void MixMid0CS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    MIX_LAYER(MIX_MID0, MIX_S, MIX_S)
    [unroll] for (int k = 0; k < MIX_S; ++k) mixOut[uint3(c, k)] = max(o[k], 0.0) + mixIn.Load(int4(c, k, 0));
}

[numthreads(8, 8, 1)]
void MixMid1CS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    MIX_LAYER(MIX_MID1, MIX_S, MIX_S)
    [unroll] for (int k = 0; k < MIX_S; ++k) mixOut[uint3(c, k)] = max(o[k], 0.0) + mixIn.Load(int4(c, k, 0));
}

[numthreads(8, 8, 1)]
void MixLastCS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    MIX_LAYER(MIX_LAST, MIX_S, MIX_OUT)
    mixSharesOut[c] = o[0];
#if MIX_ASIDE
    mixSharesMoreOut[c] = o[1];
#endif
}

// Takes the place of ComposePS, with the same checks first.
float4 MixPS(VsOut i) : SV_Target {
    const int2 ip = int2(i.pos.xy);
    const float2 p = i.pos.xy;
    const float3 real = curRgb.Load(int3(ip, 0)).rgb;
    if (confIn.Load(int3(0, 0, 0)) > kGate) return float4(real, 1.0);
    if (histIn.Load(int3(ip, 0)) >= kHistoryFrames || IsStill(ip)) return float4(real, 1.0);
    const float4 m = PreciseAt(p * 0.25);
    float3 older, newer;
    Moved(p, m.xy, older, newer);
    const float marked = uncIn.Load(int3(min(ip / 4, dstSize - 1), 0));
    const float left = 1.0 - marked;
    // What Smooth mode would take from each picture, changed by the network.
    float4 k = float4((1.0 - m.z) * left, m.z * left * 0.5, m.z * left * 0.5, marked) + 1e-3;
    k *= exp(mixShares.SampleLevel(linearSampler, p / (float2(dstSize) * 4.0), 0));
    float3 sum = k.x * mixBlend.Load(int3(ip, 0)).rgb + k.y * older + k.z * newer + k.w * real;
    float total = dot(k, 1.0);
#if MIX_ASIDE
    float3 sideOlder, sideNewer;
    Moved(p, SideAt(p * 0.25), sideOlder, sideNewer);
    const float2 s = 1e-3 * exp(mixSharesMore.SampleLevel(linearSampler, p / (float2(dstSize) * 4.0), 0).xy);
    sum += s.x * sideOlder + s.y * sideNewer;
    total += s.x + s.y;
#endif
    return float4(sum / total, 1.0);
}
