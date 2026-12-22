# FidelityFX API headers

Copied unchanged from AMD's FidelityFX SDK, [GPUOpen-LibrariesAndSDKs/FidelityFX-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)
tag **v1.1.4** (commit `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`, 2025-05-08), folder `ffx-api/include/ffx_api/`:

- `ffx_api.h`, `ffx_api_types.h`, `ffx_api_loader.h`: the FidelityFX API (five entry points, the chained descriptions)
- `ffx_upscale.h`: the upscaler's descriptions (FSR 3.1; FSR 4 takes the same through AMD's driver)
- `dx12/ffx_api_dx12.h`: the DX12 backend description and the resource helpers

Licence: MIT ([LICENSE.txt](LICENSE.txt), the SDK's own). Only the API headers are here: no AMD source or
binary is compiled into or linked with `rubiconvr.asi`. The mod loads AMD's signed
`amd_fidelityfx_dx12.dll` (the same release's `PrebuiltSignedDLL/`, file version 1.0.1.41314) from beside
itself at run time (src/upscale/FfxLoader.h, docs/UPSCALE.md). The DLL is not in the repository; the release
zip bundles it (docs/UPSCALE.md, "Release").
