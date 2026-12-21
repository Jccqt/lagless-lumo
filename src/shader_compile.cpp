#include "shader_compile.h"

#include <d3dcompiler.h>

#include <cstring>

#include "embedded_files.h"
#include "log.h"

namespace lumo {

const EmbeddedFile* FindEmbeddedFile(const char* name) {
    for (size_t i = 0; i < kEmbeddedFileCount; ++i) {
        if (std::strcmp(kEmbeddedFiles[i].name, name) == 0) return &kEmbeddedFiles[i];
    }
    return nullptr;
}

namespace {

// Serves #include "file" from the embedded files. The data is static, so
// Close has nothing to free.
class EmbeddedInclude : public ID3DInclude {
public:
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data,
                           UINT* bytes) override {
        const EmbeddedFile* f = FindEmbeddedFile(name);
        if (!f) return E_FAIL;
        *data = f->data;
        *bytes = static_cast<UINT>(f->size);
        return S_OK;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

}  // namespace

Microsoft::WRL::ComPtr<ID3DBlob> CompileEmbedded(const char* file, const char* entry,
                                                 const char* target) {
    const EmbeddedFile* f = FindEmbeddedFile(file);
    if (!f) {
        Log(L"Shader file %S is missing from the app.", file);
        return nullptr;
    }
    EmbeddedInclude include;
    Microsoft::WRL::ComPtr<ID3DBlob> code;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    const HRESULT hr = D3DCompile(f->data, f->size, file, nullptr, &include, entry, target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr)) {
        if (errors) {
            Log(L"Shader %S in %S failed to compile: %S", entry, file,
                static_cast<const char*>(errors->GetBufferPointer()));
        } else {
            Log(L"Shader %S in %S failed to compile: %s", entry, file, HrToString(hr).c_str());
        }
        return nullptr;
    }
    return code;
}

}  // namespace lumo
