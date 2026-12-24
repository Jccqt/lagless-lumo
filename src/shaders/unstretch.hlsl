// Unstretch: sharper pictures from games that stretch twice. Such a game
// draws small, enlarges that to a size in between, then to full size, and
// each step blurs it. The sizes are measured (LiveStretchFinder), so the
// small picture can be solved for and enlarged once, with FSR 1's edge-aware
// filter, instead.
//
// RecoverAcrossPS, RecoverDownPS: the small picture's brightness.
// LeftoverPS: what the two stretches can't explain, such as a HUD drawn at
//             full size on top.
// EnlargePS: the small picture at full size.
// ComposePS: sharpens that a little and adds the difference to the captured
//            picture, except where the leftover says it doesn't apply.
//
// Only brightness changes; NV12 and YUY2 hold less color detail than that.

#define A_GPU 1
#define A_HLSL 1
#include "ffx_a.h"

cbuffer UnstretchConstants : register(b0) {
    uint4 con0;       // EASU constants, from the CPU (see unstretch.cpp)
    uint4 con1;
    uint4 con2;
    uint4 con3;
    int2 size;        // the captured picture
    int2 drawn;       // the picture the game drew; the textures below are bigger
    float sharpness;  // RCAS strength, 0..1
    float leftoverLow;   // leftovers up to this are normal
    float leftoverHigh;  // from this on, keep the captured pixel
    float grain;      // changes around this size or smaller are mostly noise
    float smoothLow;   // neighbours this close are a smooth area: leave it
    float smoothHigh;  // from this on, sharpen fully
    float2 pad;
};

Texture2D<float4> picture : register(t0);
Texture2D<float> input : register(t1);
Texture2D<float> leftover : register(t2);
// Row 0 holds the first input pixel, the rows after it one weight each.
Texture2D<float> tableAcross : register(t3);
Texture2D<float> tableDown : register(t4);
SamplerState linearSampler : register(s0);

static const int kRecoverTaps = 13;  // as in native_grid.h
static const int kEnlargeTaps = 4;

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

float Brightness(int2 p) { return dot(picture.Load(int3(p, 0)).rgb, float3(0.2126, 0.7152, 0.0722)); }

// Both recover passes also fill two pixels past the small picture's edge, so
// the enlarging filter reads the edge there and not old content.
float RecoverAcrossPS(VsOut i) : SV_Target {
    const int2 p = int2(i.pos.xy);
    const int x = min(p.x, drawn.x - 1);
    const int first = int(tableAcross.Load(int3(x, 0, 0)));
    float sum = 0.0;
    [unroll] for (int k = 0; k < kRecoverTaps; ++k) {
        sum += Brightness(int2(first + k, p.y)) * tableAcross.Load(int3(x, 1 + k, 0));
    }
    return sum;
}

float RecoverDownPS(VsOut i) : SV_Target {
    const int2 p = int2(i.pos.xy);
    const int y = min(p.y, drawn.y - 1);
    const int first = int(tableDown.Load(int3(y, 0, 0)));
    float sum = 0.0;
    [unroll] for (int k = 0; k < kRecoverTaps; ++k) {
        sum += input.Load(int3(p.x, first + k, 0)) * tableDown.Load(int3(y, 1 + k, 0));
    }
    return sum;
}

float LeftoverPS(VsOut i) : SV_Target {
    const int2 p = int2(i.pos.xy);
    const int2 first = int2(int(tableAcross.Load(int3(p.x, 0, 0))), int(tableDown.Load(int3(p.y, 0, 0))));
    float sum = 0.0;
    [unroll] for (int y = 0; y < kEnlargeTaps; ++y) {
        float row = 0.0;
        [unroll] for (int x = 0; x < kEnlargeTaps; ++x) {
            row += input.Load(int3(first + int2(x, y), 0)) * tableAcross.Load(int3(p.x, 1 + x, 0));
        }
        sum += row * tableDown.Load(int3(p.y, 1 + y, 0));
    }
    return abs(Brightness(p) - sum);
}

// One channel stands in for all three.
#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) { return input.GatherRed(linearSampler, p); }
AF4 FsrEasuGF(AF2 p) { return input.GatherRed(linearSampler, p); }
AF4 FsrEasuBF(AF2 p) { return input.GatherRed(linearSampler, p); }
#include "ffx_fsr1.h"

float EnlargePS(VsOut i) : SV_Target {
    AF3 c;
    FsrEasuF(c, AU2(i.pos.xy), con0, con1, con2, con3);
    return c.g;
}

float Enlarged(int2 p) { return input.Load(int3(clamp(p, int2(0, 0), size - 1), 0)); }

// FSR 1's sharpener (RCAS) for one channel: as strong as it can be without
// going past the pixels around it. range: how far those pixels differ.
float Sharpened(int2 p, out float range) {
    const float b = Enlarged(p + int2(0, -1)), d = Enlarged(p + int2(-1, 0)), e = Enlarged(p);
    const float f = Enlarged(p + int2(1, 0)), h = Enlarged(p + int2(0, 1));
    const float low = min(min(b, d), min(f, h)), high = max(max(b, d), max(f, h));
    range = max(high, e) - min(low, e);
    const float hitLow = low / max(4.0 * high, 1e-5);
    const float hitHigh = (1.0 - high) / min(4.0 * low - 4.0, -1e-5);
    const float lobe = max(-0.1875, min(max(-hitLow, hitHigh), 0.0)) * sharpness;
    return (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
}

float4 ComposePS(VsOut i) : SV_Target {
    const int2 p = int2(i.pos.xy);
    const float4 captured = picture.Load(int3(p, 0));
    float worst = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            worst = max(worst, leftover.Load(int3(clamp(p + int2(x, y), int2(0, 0), size - 1), 0)));
        }
    }
    const float trust = 1.0 - saturate((worst - leftoverLow) / (leftoverHigh - leftoverLow));
    float range;
    float change = Sharpened(p, range) - Brightness(p);
    change *= abs(change) / (abs(change) + grain) * smoothstep(smoothLow, smoothHigh, range);
    return float4(saturate(captured.rgb + trust * change), 1.0);
}
