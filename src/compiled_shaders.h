// The shaders, compiled when the app is built (see tools/compile_shaders).
// Compiling them takes about 14 seconds, far too long for the live picture
// to wait for when Smooth mode is turned on.
#pragma once

#include <cstddef>

namespace lumo {

struct CompiledShader {
    const char* file;    // e.g. "frame_gen.hlsl"
    const char* entry;   // e.g. "SearchCS"
    const char* target;  // e.g. "cs_5_0"
    const unsigned char* code;
    size_t size;
};

extern const CompiledShader kCompiledShaders[];
extern const size_t kCompiledShaderCount;

}  // namespace lumo
