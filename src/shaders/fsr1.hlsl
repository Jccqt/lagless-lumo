// AMD FidelityFX Super Resolution 1.0, as two full-screen pixel passes:
// EASU, the edge-aware upscaler, then RCAS, the sharpener. Both run on the
// finished picture, so they need nothing from the game.

#define A_GPU 1
#define A_HLSL 1
#include "ffx_a.h"

cbuffer FsrConstants : register(b1) {
    uint4 con0;      // EASU constants, from the CPU (see upscaler.cpp)
    uint4 con1;
    uint4 con2;
    uint4 con3;
    uint4 rcasCon;   // RCAS sharpness
    int4 outOffset;  // where the picture starts in the window (RCAS)
};

Texture2D<float4> fsrIn : register(t0);
SamplerState linearSampler : register(s0);

#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) { return fsrIn.GatherRed(linearSampler, p); }
AF4 FsrEasuGF(AF2 p) { return fsrIn.GatherGreen(linearSampler, p); }
AF4 FsrEasuBF(AF2 p) { return fsrIn.GatherBlue(linearSampler, p); }

#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { return fsrIn.Load(int3(p, 0)); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}

#include "ffx_fsr1.h"

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

// Upscales into a texture the size of the picture on screen.
float4 EasuPS(VsOut i) : SV_Target {
    AF3 c;
    FsrEasuF(c, AU2(i.pos.xy), con0, con1, con2, con3);
    return float4(c, 1.0);
}

// Sharpens that texture onto the window, at the picture's place.
float4 RcasPS(VsOut i) : SV_Target {
    const int2 p = int2(i.pos.xy) - outOffset.xy;
    AF1 r, g, b;
    FsrRcasF(r, g, b, AU2(max(p, int2(0, 0))), rcasCon);
    return float4(r, g, b, 1.0);
}
