# safetyhook (vendored)

[cursey/safetyhook](https://github.com/cursey/safetyhook), BSL-1.0 (`LICENSE`), amalgamated
(`safetyhook.hpp`, `safetyhook.cpp`, with Zydis in `Zydis.h`, `Zydis.c`, MIT).

Copied byte for byte from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
`externals/safetyhook/` at commit 088f0ed6b, with its two patches (each marked "TsushimaVR patch"
in `safetyhook.cpp`):

1. **2026-12-09, mid hooks while other threads run the hooked code:** the stub's return slot gets
   the trampoline before the jump to the stub is written (upstream wrote it after: a thread in the
   hooked code in between returned to address 0).
2. **2026-12-21, the start-up hang** (Genkō's `docs/STARTUP-HANG.md`): one thread freeze
   (`execute_while_frozen`) at a time in the process, and each freeze resumes only the threads it
   suspended. Two freezes at once suspended each other and the game stayed suspended. Counters:
   `safetyhook::freeze_stats()`. Tested by `tests/freeze_race_selftest.cpp`.

Do not update from upstream without carrying both patches over and running the self-test.
