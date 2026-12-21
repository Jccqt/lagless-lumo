// --self-test: runs the upscaler and Smooth mode on made-up pictures with
// Windows' software GPU (WARP), so it works on any PC and on the build
// server. Prints the results and returns 0 when everything passed.
#pragma once

namespace lumo {

int RunSelfTest();

}  // namespace lumo
