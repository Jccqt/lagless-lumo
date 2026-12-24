#include "frame_copy.h"

#include <mfapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace lumo {

using Microsoft::WRL::ComPtr;

namespace {

// Locks a buffer for reading and unlocks it when done.
class BufferLock {
public:
    explicit BufferLock(IMFMediaBuffer* buffer) : buffer_(buffer) {}
    ~BufferLock() {
        if (buffer2d_) buffer2d_->Unlock2D();
        else if (locked_) buffer_->Unlock();
    }
    BufferLock(const BufferLock&) = delete;
    BufferLock& operator=(const BufferLock&) = delete;

    bool Lock(const FrameFormat& f, const BYTE*& data, LONG& pitch, DWORD& length) {
        ComPtr<IMF2DBuffer> b2d;
        BYTE* p = nullptr;
        if (SUCCEEDED(buffer_->QueryInterface(IID_PPV_ARGS(&b2d))) &&
            SUCCEEDED(b2d->Lock2D(&p, &pitch))) {
            buffer2d_ = b2d;
            data = p;
            if (FAILED(buffer_->GetCurrentLength(&length))) length = 0;
            return true;
        }
        DWORD maxLength = 0;
        if (FAILED(buffer_->Lock(&p, &maxLength, &length))) return false;
        locked_ = true;
        pitch = f.stride;
        if (pitch < 0) p += static_cast<ptrdiff_t>(-pitch) * (f.height - 1);  // bottom-up
        data = p;
        DWORD needed = static_cast<DWORD>(std::abs(pitch)) * f.height;
        if (f.subtype == MFVideoFormat_NV12) needed = needed * 3 / 2;
        return length >= needed;
    }

private:
    IMFMediaBuffer* buffer_;
    ComPtr<IMF2DBuffer> buffer2d_;
    bool locked_ = false;
};

uint8_t Clamp(int v) { return static_cast<uint8_t>(std::clamp(v, 0, 255)); }

}  // namespace

bool CopyFrameToNv12(IMFSample* sample, const FrameFormat& f, std::vector<uint8_t>& nv12,
                     UINT32& width, UINT32& height) {
    if (!sample || f.width < 2 || f.height < 2) return false;
    if (f.subtype != MFVideoFormat_NV12 && f.subtype != MFVideoFormat_YUY2) return false;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->GetBufferByIndex(0, &buffer))) return false;

    const BYTE* data = nullptr;
    LONG pitch = 0;
    DWORD length = 0;
    BufferLock lock(buffer.Get());
    if (!lock.Lock(f, data, pitch, length)) return false;

    width = f.width & ~1u;
    height = f.height & ~1u;
    nv12.resize(static_cast<size_t>(width) * height * 3 / 2);
    uint8_t* y = nv12.data();
    uint8_t* uv = y + static_cast<size_t>(width) * height;

    if (f.subtype == MFVideoFormat_NV12) {
        // Some drivers pad the Y plane to a multiple of 16 rows; the length shows that.
        UINT32 yRows = f.height;
        const UINT32 paddedRows = (f.height + 15) & ~15u;
        if (pitch > 0 && paddedRows != f.height &&
            length >= static_cast<DWORD>(pitch) * paddedRows * 3 / 2) {
            yRows = paddedRows;
        }
        for (UINT32 r = 0; r < height; ++r) {
            std::memcpy(y + static_cast<size_t>(r) * width,
                        data + static_cast<ptrdiff_t>(r) * pitch, width);
        }
        const BYTE* srcUv = data + static_cast<ptrdiff_t>(pitch) * yRows;
        for (UINT32 r = 0; r < height / 2; ++r) {
            std::memcpy(uv + static_cast<size_t>(r) * width,
                        srcUv + static_cast<ptrdiff_t>(r) * pitch, width);
        }
        return true;
    }

    // YUY2: Y0 U Y1 V. The color of two rows is averaged into one.
    for (UINT32 r = 0; r < height; r += 2) {
        const BYTE* a = data + static_cast<ptrdiff_t>(r) * pitch;
        const BYTE* b = a + pitch;
        uint8_t* ya = y + static_cast<size_t>(r) * width;
        uint8_t* yb = ya + width;
        uint8_t* c = uv + static_cast<size_t>(r / 2) * width;
        for (UINT32 x = 0; x < width; x += 2) {
            const BYTE* pa = a + x * 2;
            const BYTE* pb = b + x * 2;
            ya[x] = pa[0];
            ya[x + 1] = pa[2];
            yb[x] = pb[0];
            yb[x + 1] = pb[2];
            c[x] = static_cast<uint8_t>((pa[1] + pb[1] + 1) / 2);
            c[x + 1] = static_cast<uint8_t>((pa[3] + pb[3] + 1) / 2);
        }
    }
    return true;
}

bool CopyStretchLines(IMFSample* sample, const FrameFormat& f, StretchLines& lines) {
    if (!sample || f.width < 2 || f.height < 2) return false;
    if (f.subtype != MFVideoFormat_NV12 && f.subtype != MFVideoFormat_YUY2) return false;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->GetBufferByIndex(0, &buffer))) return false;
    const BYTE* data = nullptr;
    LONG pitch = 0;
    DWORD length = 0;
    BufferLock lock(buffer.Get());
    if (!lock.Lock(f, data, pitch, length)) return false;
    SampleStretchLines(data, pitch, static_cast<int>(f.width), static_cast<int>(f.height),
                       f.subtype == MFVideoFormat_YUY2 ? 2 : 1, lines);
    return true;
}

void Nv12ToBgr(const uint8_t* nv12, UINT32 width, UINT32 height, bool fullRange,
               std::vector<uint8_t>& bgr) {
    const size_t rowBytes = static_cast<size_t>(width) * 3;
    bgr.resize(rowBytes * height);
    const uint8_t* yPlane = nv12;
    const uint8_t* uvPlane = nv12 + static_cast<size_t>(width) * height;
    // Fixed point, 16 bits after the point.
    const int yOff = fullRange ? 0 : 16;
    const int yMul = fullRange ? 65536 : 76309;   // 255/219
    const int cMul = fullRange ? 65536 : 74606;   // 255/224
    const int rv = 103206, gu = -12275, gv = -30677, bu = 121609;  // BT.709
    for (UINT32 r = 0; r < height; ++r) {
        const uint8_t* yRow = yPlane + static_cast<size_t>(r) * width;
        const uint8_t* cRow = uvPlane + static_cast<size_t>(r / 2) * width;
        uint8_t* out = bgr.data() + rowBytes * r;
        for (UINT32 x = 0; x < width; ++x) {
            const int yy = (yRow[x] - yOff) * yMul;
            const int u = ((cRow[x & ~1u] - 128) * cMul) >> 16;
            const int v = ((cRow[x | 1u] - 128) * cMul) >> 16;
            out[x * 3 + 0] = Clamp((yy + bu * u + 32768) >> 16);
            out[x * 3 + 1] = Clamp((yy + gu * u + gv * v + 32768) >> 16);
            out[x * 3 + 2] = Clamp((yy + rv * v + 32768) >> 16);
        }
    }
}

}  // namespace lumo
