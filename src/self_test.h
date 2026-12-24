// --self-test: runs the upscaler and Smooth mode on made-up pictures with
// Windows' software GPU (WARP), so it works on any PC and on the build
// server. Prints the results and returns 0 when everything passed.
#pragma once

#include <string>

namespace lumo {

// onGpu: use the PC's graphics card instead, which also gives real timing.
int RunSelfTest(bool onGpu = false);

// --unstretch-picture: measures a saved screenshot and sharpens it with the
// same code and graphics card steps as the live picture. Returns 0 when it
// wrote a picture, 3 when it found no two stretches, 1 when it failed.
int RunUnstretchPicture(const std::wstring& in, const std::wstring& out);

}  // namespace lumo
