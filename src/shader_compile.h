// Compiles the shader files built into the .exe (see embedded_files.h).
#pragma once

#include <d3dcommon.h>
#include <wrl/client.h>

namespace lumo {

// Compiles one entry point of an embedded file, for example
// CompileEmbedded("frame_gen.hlsl", "SearchCS", "cs_5_0"). An #include
// "name" finds other embedded files. Logs and returns null on failure.
Microsoft::WRL::ComPtr<ID3DBlob> CompileEmbedded(const char* file, const char* entry,
                                                 const char* target);

}  // namespace lumo
