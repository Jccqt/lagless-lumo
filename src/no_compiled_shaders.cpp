// An empty table: every shader is compiled from its source when first used.
// For the tool that makes the real table, and for builds that can't run it.
#include "compiled_shaders.h"

namespace lumo {

const CompiledShader kCompiledShaders[] = {{nullptr, nullptr, nullptr, nullptr, 0}};
const size_t kCompiledShaderCount = 0;

}  // namespace lumo
