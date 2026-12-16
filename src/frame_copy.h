// Copies a captured frame out of its Media Foundation buffer, for the
// screenshot and recording workers. The live picture never waits on these.
#pragma once

#include <cstdint>
#include <vector>

#include "video_capture.h"

namespace lumo {

// Copies the frame into one tightly packed NV12 image (the Y plane, then the
// UV plane), width and height rounded down to even numbers. YUY2 frames are
// converted. Returns false for a short or unknown frame.
bool CopyFrameToNv12(IMFSample* sample, const FrameFormat& format, std::vector<uint8_t>& nv12,
                     UINT32& width, UINT32& height);

// Turns a tight NV12 image into 24-bit BGR rows (bottom row last), with the
// same BT.709 colors the screen shows.
void Nv12ToBgr(const uint8_t* nv12, UINT32 width, UINT32 height, bool fullRange,
               std::vector<uint8_t>& bgr);

}  // namespace lumo
