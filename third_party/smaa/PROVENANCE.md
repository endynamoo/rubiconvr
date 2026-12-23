# SMAA: the reference shader and its two tables

Copied unchanged, byte for byte, from the authors' repository, [iryoku/smaa](https://github.com/iryoku/smaa), commit
`71c806a838bdd7d517df19192a20f0c61b3ca29d` (the head of `master` on 2026-12-23):

| File | There | SHA-256 |
|---|---|---|
| `SMAA.hlsl` | `SMAA.hlsl` | `4db53d92ef0b45661f8450303589ffabce93c352cae4282a6f32dd2b80efbeb9` |
| `AreaTex.h` | `Textures/AreaTex.h` | `1933bf43ce86ba71f7ed5f0fa94b148610c634dc3395b9bc67a817d51ee73af2` |
| `SearchTex.h` | `Textures/SearchTex.h` | `1fac315ab5f87b60083c9b8387af17f056204d3d1bf21500f2acc5b3e8c1a37a` |
| `LICENSE.txt` | `LICENSE.txt` | `2b848b67ba50ac40b53e11cf1ccdaee2a190ca83b4652cba695a5f1ce81f52ae` |

"SMAA: Enhanced Subpixel Morphological Antialiasing", Jorge Jimenez, Jose I. Echevarria, Tiago Sousa and Diego Gutierrez, Eurographics
2012. Licence: MIT ([LICENSE.txt](LICENSE.txt)).

`.gitattributes` keeps the four files' line endings as they came, so the hashes can be checked.

**How it is used** (docs/UPSCALE.md "Smooth edges"): the build puts `SMAA.hlsl` into `rubiconvr.asi` as bytes (CMakeLists.txt); at start the
mod puts its own lines before and after it (`src/upscale/EdgesShaders.h`: the settings, how a texture is read, the entry points) and compiles
the whole with Windows' `d3dcompiler_47.dll`. Edge detection (by colour) and the blending weights are the reference's own functions. The last pass,
the blending, is written again after the reference's, for images that have no _SRGB view.
