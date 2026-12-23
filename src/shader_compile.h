// Hands out the shaders built into the .exe: compiled ones (see
// compiled_shaders.h), or else compiled here from the embedded source files
// (see embedded_files.h).
#pragma once

#include <d3dcommon.h>
#include <wrl/client.h>

namespace lumo {

// The compiled code of one entry point of an embedded file, for example
// CompileEmbedded("frame_gen.hlsl", "SearchCS", "cs_5_0"). An #include
// "name" finds other embedded files. Logs and returns null on failure.
Microsoft::WRL::ComPtr<ID3DBlob> CompileEmbedded(const char* file, const char* entry,
                                                 const char* target);

// How many shaders had to be compiled from source since the app started.
// 0 unless one is missing from tools/compile_shaders.
int ShadersCompiledFromSource();

}  // namespace lumo
