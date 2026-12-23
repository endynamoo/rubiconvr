# Third-party notices

Rubicon Eyes (RubiconVR) is MIT-licensed (see [LICENSE](LICENSE)). It vendors or adapts the
following third-party work. Full licence texts are beside the vendored source.

## Vendored source

| Component | Location | License | Copyright |
|---|---|---|---|
| safetyhook | `externals/safetyhook` | BSL-1.0 | Copyright (c) 2023 cursey |
| Zydis (amalgamated in safetyhook) | `externals/safetyhook/Zydis.*` | MIT | Copyright (c) 2014-2023 Florian Bernd, Joel Höner |
| AMD FidelityFX SDK API headers (v1.1.4) | `third_party/fidelityfx/include` | MIT | Copyright (C) 2024 Advanced Micro Devices, Inc. |
| AMD FidelityFX Super Resolution 1 (EASU, RCAS): the algorithms and their constants, written again in plain HLSL | `src/upscale/SpatialShaders.h` | MIT (the FidelityFX SDK's, `third_party/fidelityfx/LICENSE.txt`) | Copyright (c) 2021-2024 Advanced Micro Devices, Inc. |
| SMAA (Enhanced Subpixel Morphological Antialiasing), the reference shader and its two tables | `third_party/smaa` | MIT | Copyright (C) 2013 Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro, Diego Gutierrez |

The launcher unpacks its updates with code of its own (`src/launcher/Archive.h`), carried over from Genkō, whose decompressor
follows the published structure of `puff` from zlib (Copyright (C) 2002-2013 Mark Adler, zlib licence). It is an altered version, not the original.

The FidelityFX headers are unchanged copies (`third_party/fidelityfx/PROVENANCE.md`); no AMD source or binary
is compiled into or linked with the mod. AMD's signed `amd_fidelityfx_dx12.dll` (the same SDK release, MIT)
is loaded at run time from beside the mod and will be bundled in the release zip, not the repository
(docs/UPSCALE.md). The spatial upscaler's shaders (`src/upscale/SpatialShaders.h`) are our own HLSL, written after
FSR 1's EASU and RCAS (the row above), compiled at run time by Windows' own `d3dcompiler_47.dll`.

The SMAA files are unchanged copies (`third_party/smaa/PROVENANCE.md`). `SMAA.hlsl` and the two tables are built into
`rubiconvr.asi`; the shader is compiled at run time like ours. Its last pass, the blending, is written again after the
reference's in `src/upscale/EdgesShaders.h`.

safetyhook is vendored as Genkō: Fallen Tsushima has it (commit 088f0ed6b), with Genkō's two
patches in `safetyhook.cpp` (each marked "TsushimaVR patch"); see `externals/safetyhook/PROVENANCE.md`.

## Built in, fetched at build time

| Component | From | License | Copyright |
|---|---|---|---|
| OpenXR loader (static, in `rubiconvr.asi` and `RubiconVR.exe`) | [KhronosGroup/OpenXR-SDK](https://github.com/KhronosGroup/OpenXR-SDK), release-1.0.34 | Apache-2.0 | Copyright (c) 2017-2024, The Khronos Group Inc. |
| JsonCpp (inside the OpenXR loader) | the same | public domain or MIT | Copyright (c) 2007-2010 Baptiste Lepilleur and The JsonCpp Authors |

## Bundled binary (releases only)

| File | From | License | Signed by |
|---|---|---|---|
| `amd_fidelityfx_dx12.dll` 1.0.1.41314 | AMD's FidelityFX SDK v1.1.4, `PrebuiltSignedDLL/`, unchanged | MIT | Advanced Micro Devices |

Its SHA-256 is pinned in `tools/check_release_files.ps1`. The licence texts of everything above are in the
release's `licences` folder.

## In the DLSS add-on only, never in the repository or the mod's own download: NVIDIA DLSS

The add-on is a zip of its own (`RubiconVR-v<version>-DLSS.zip`, [docs/DLSS.md](docs/DLSS.md)). In it are NVIDIA's `nvngx_dlss.dll`, unchanged, and our `rubiconvr_dlss.dll`, which has
NVIDIA's NGX library linked in. Both are under the NVIDIA RTX SDKs License, not under this repository's MIT licence. Copyright (c) NVIDIA Corporation. NVIDIA's headers and library
are fetched for the build from [NVIDIA/DLSS](https://github.com/NVIDIA/DLSS/tree/v310.9.16) into a folder outside this repository. This software contains source code provided by
NVIDIA Corporation. The notices of the software inside NVIDIA's DLL are in `third_party/nvidia-dlss/THIRD_PARTY.txt`. NVIDIA has neither made nor endorsed this mod.

## Sound recordings

The recorded sounds of the reload and the holsters (`rubiconvr_sounds.pak`, docs/RELOAD.md) are layered from recordings in the
[Sonniss GDC 2026 Game Audio Bundle](https://sonniss.com/gameaudiogdc/), by 344 Audio, Sonic Bat, SoundBits,
InMotionAudio and Epic Stock Media, under the
[GDC Game Audio bundle licence](https://sonniss.com/gdc-bundle-license/). They are packed inside the release
zip. The recordings are not in this repository and are not covered by its MIT licence: neither the originals nor
the edited sounds may be passed on as sound files, or used to train or develop AI.

## Carried over from Genkō: Fallen Tsushima

Code from [endynamoo/tsushimavr](https://github.com/endynamoo/tsushimavr) (MIT, the same author) is
copied, not linked. Each copied file names its source file and commit in its header.
