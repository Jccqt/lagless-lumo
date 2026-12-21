# AMD FidelityFX Super Resolution 1.0

`ffx_a.h` and `ffx_fsr1.h` are copied unchanged from AMD's
[FidelityFX-FSR](https://github.com/GPUOpen-Effects/FidelityFX-FSR) repository (folder `ffx-fsr`).
They are under the MIT license in `LICENSE.txt`.

Lagless Lumo uses two of their passes: EASU (the edge-aware upscaler) and RCAS (the sharpener).
The shaders that call them are in `src/shaders/fsr1.hlsl`.
