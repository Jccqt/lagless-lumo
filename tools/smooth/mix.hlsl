// The mixing model of model.py as Direct3D 11 shaders. An experiment: the app does not use it.
// This text goes right after src/shaders/frame_gen.hlsl and uses its helpers. The passes, in order:
//
// 1. MixCluesCS: the soft blend at full size, and what the network looks at, at 1/4 size.
// 2. MixFirstCS, MixMid0CS, MixMid1CS, MixLastCS: the network, 16 channels in 4 slices.
// 3. MixPS: mixes the blend, the older and newer picture moved halfway, and the newer real one.

cbuffer MixWeights : register(b1) {
    // For each layer: one bias for every output slice, then for every one of the 9 pixels around,
    // every input channel and every output slice, the 4 numbers to multiply by (see shaders.cs).
    float4 mixWeights[1741];
};

Texture2D<float4> mixBlend : register(t16);
Texture2D<float4> mixShares : register(t17);
Texture2DArray<float4> mixIn : register(t18);
RWTexture2D<float4> mixBlendOut : register(u0);
RWTexture2DArray<float4> mixOut : register(u1);
RWTexture2D<float4> mixSharesOut : register(u2);

groupshared float4 mixSeen[64];  // brightness of the four pictures
groupshared float mixApart[64];  // how far apart the two moved ones are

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
    GroupMemoryBarrierWithGroupSync();
    if (any(gt.xy >= 2)) return;
    const int2 cell = int2(id.xy / 8) * 2 + int2(gt.xy);
    if (any(cell >= dstSize)) return;
    float4 seen = 0.0;
    float apart = 0.0;
    [unroll] for (uint n = 0; n < 16; ++n) {
        const uint at = (gt.y * 4 + n / 4) * 8 + gt.x * 4 + n % 4;
        seen += mixSeen[at] / 16.0;
        apart += mixApart[at] / 16.0;
    }
    const int2 last = (srcSize + 1) / 2 - 1;
    float fit = 0.0;
    [unroll] for (int m = 0; m < 4; ++m) {
        fit += costIn2.Load(int3(min(cell * 2 + int2(m % 2, m / 2), last), 0)).y * 0.25;
    }
    const float before = lumaPrev.Load(int3(cell, 0));
    mixOut[uint3(cell, 0)] = float4(seen.x - 0.5, seen.y - seen.x, seen.z - seen.x, seen.w - seen.x);
    mixOut[uint3(cell, 1)] = float4(before - seen.x, apart, preciseIn.Load(int3(cell, 0)).z, uncIn.Load(int3(cell, 0)));
    mixOut[uint3(cell, 2)] = float4(clamp(fit / 64.0, 0.0, 2.0), 0.0, 0.0, 0.0);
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
    MIX_LAYER(0, 3, 4)
    [unroll] for (int k = 0; k < 4; ++k) mixOut[uint3(c, k)] = max(o[k], 0.0);
}

[numthreads(8, 8, 1)]
void MixMid0CS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    MIX_LAYER(436, 4, 4)
    [unroll] for (int k = 0; k < 4; ++k) mixOut[uint3(c, k)] = max(o[k], 0.0) + mixIn.Load(int4(c, k, 0));
}

[numthreads(8, 8, 1)]
void MixMid1CS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    MIX_LAYER(1016, 4, 4)
    [unroll] for (int k = 0; k < 4; ++k) mixOut[uint3(c, k)] = max(o[k], 0.0) + mixIn.Load(int4(c, k, 0));
}

[numthreads(8, 8, 1)]
void MixLastCS(uint3 id : SV_DispatchThreadID) {
    const int2 c = int2(id.xy);
    if (any(c >= dstSize)) return;
    MIX_LAYER(1596, 4, 1)
    mixSharesOut[c] = o[0];
}

// Takes the place of ComposePS, with the same checks first.
float4 MixPS(VsOut i) : SV_Target {
    const int2 ip = int2(i.pos.xy);
    const float2 p = i.pos.xy;
    const float3 real = curRgb.Load(int3(ip, 0)).rgb;
    if (confIn.Load(int3(0, 0, 0)) > kGate) return float4(real, 1.0);
    if (IsStill(ip) || IsHud(ip)) return float4(real, 1.0);
    const float4 m = PreciseAt(p * 0.25);
    float3 older, newer;
    Moved(p, m.xy, older, newer);
    const float marked = uncIn.Load(int3(min(ip / 4, dstSize - 1), 0));
    const float left = 1.0 - marked;
    // What Smooth mode would take from each picture, changed by the network.
    float4 k = float4((1.0 - m.z) * left, m.z * left * 0.5, m.z * left * 0.5, marked) + 1e-3;
    k *= exp(mixShares.SampleLevel(linearSampler, p / (float2(dstSize) * 4.0), 0));
    k /= dot(k, 1.0);
    return float4(k.x * mixBlend.Load(int3(ip, 0)).rgb + k.y * older + k.z * newer + k.w * real, 1.0);
}
