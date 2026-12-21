// Files built into the .exe (the shader sources). The table is generated
// from the files themselves by cmake/embed_files.cmake.
#pragma once

#include <cstddef>

namespace lumo {

struct EmbeddedFile {
    const char* name;           // file name without folders, e.g. "frame_gen.hlsl"
    const unsigned char* data;  // the bytes, followed by a 0
    size_t size;                // without the 0
};

extern const EmbeddedFile kEmbeddedFiles[];
extern const size_t kEmbeddedFileCount;

const EmbeddedFile* FindEmbeddedFile(const char* name);

}  // namespace lumo
