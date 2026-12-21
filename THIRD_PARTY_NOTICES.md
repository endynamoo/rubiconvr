# Third-party notices

Rubicon Eyes (RubiconVR) is MIT-licensed (see [LICENSE](LICENSE)). It vendors or adapts the
following third-party work. Full licence texts are beside the vendored source.

## Vendored source

| Component | Location | License | Copyright |
|---|---|---|---|
| safetyhook | `externals/safetyhook` | BSL-1.0 | Copyright (c) 2023 cursey |
| Zydis (amalgamated in safetyhook) | `externals/safetyhook/Zydis.*` | MIT | Copyright (c) 2014-2023 Florian Bernd, Joel Höner |

safetyhook is vendored as Genkō: Fallen Tsushima has it (commit 088f0ed6b), with Genkō's two
patches in `safetyhook.cpp` (each marked "TsushimaVR patch"); see `externals/safetyhook/PROVENANCE.md`.

## Carried over from Genkō: Fallen Tsushima

Code from [endynamoo/tsushimavr](https://github.com/endynamoo/tsushimavr) (MIT, the same author) is
copied, not linked. Each copied file names its source file and commit in its header.
