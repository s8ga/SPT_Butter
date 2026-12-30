# Architecture & Engineering Design (`SPT_Butter`)

`SPT_Butter` splits responsibilities strictly along performance and safety boundaries between **Managed Control (`Client/`)** and **Native Hotpath Execution (`Native/`)**.

---

## 1. Two-Layer Runtime Model

```text
+-------------------------------------------------------------------+
|  Client/ (.NET 10 / BepInEx 6 IL2CPP)                             |
|  - Plugin lifecycle & F12 ConfigurationManager presets            |
|  - Dual-Frustum matrix extraction (MainCamera + OpticCamera)      |
|  - One-shot IL2CPP RVA resolution & fail-closed byte validation   |
|  - Single-point & high-level frame hooks (Hostility, Hearing,     |
|    Hideout cleanup, Render stack pass hygiene)                    |
+-------------------------------+-----------------------------------+
                                | P/Invoke (once/frame SoA upload + init)
                                v
+-------------------------------------------------------------------+
|  Native/ (MinGW-LLVM C + x64 ASM: SPT_ButterNative.dll)           |
|  - AVX2+FMA3 vectorized dual-frustum & distance classifier        |
|  - Pure C/x64 trampoline detours (zero CLR bounce per call)       |
|  - Static PE .pdata unwind descriptors (perfopt_stubs.S)          |
|  - Lock-free/SoA spatial caches (GroundRay, BotCast, Overlap,     |
|    ColliderExtrusion, SimpleCC, AudioSource 4-way cache)          |
|  - Direct UnityPlayer.dll engine hotpath patches                  |
+-------------------------------------------------------------------+
```

### Why Avoid C# Harmony Detours on High-Frequency Methods?
In IL2CPP, a Harmony `Prefix`/`Postfix` on a method called 1,000–10,000 times per frame forces **every single call** to transition across `GameAssembly -> Il2CppInterop Reverse-P/Invoke Trampoline -> CoreCLR`. Measurements showed that on `SimpleCharacterController.Move` and `ColliderExtrusion.RefreshNeighbours`, managed detour marshaling alone can cost more CPU time than the native work it tries to skip.

`SPT_Butter` solves this by pushing hot-path checks down into `SPT_ButterNative.dll` via inline x64 code-caves (`perfopt_patch_util.c` + `perfopt_stubs.S`), reducing hit latency to **~3–5 nanoseconds** with zero managed allocations or CLR transitions.

---

## 2. Native Code Layout (`Native/`)

| File Group | Responsibility |
|---|---|
| `perfopt_patch_util.c/.h` | Fail-closed x64 pattern validation, RIP-relative instruction relocation, and trampoline installation |
| `perfopt_stubs.S` | Readable `.intel_syntax noprefix` x64 register-preserving entry stubs with `.seh_proc` / `.seh_endproc` `.pdata` metadata |
| `perfopt_bot_simd.c`, `perfopt_simd.h` | AVX2+FMA3 8-wide SoA dual-frustum (`MainCamera ∪ OpticCamera`) + pixel-projection + distance/occlusion classifier |
| `perfopt_overlap_cache.c`, `perfopt_raycast_cache.c` | Quantitative spatial/temporal caches with wall-clock TTL and slope-normal ground projection |
| `perfopt_*_hook.c` | Self-contained native hooks (`BotMotion`, `BotLateTick`, `BotsCtrl`, `PhysSim`, `Audio`, `ArmorLog`, etc.) |
| `perfopt_unity_*.c` | Verified `UnityPlayer.dll` RVA patches (`AnimFilter`, `CullLodOpt`, `HotpathOpt`, `CullingFence`) |
| `tests/test_part1..6*.c` | Standalone host C/SIMD + x64 mock verification suites |

---

## 3. Fail-Closed Safety & Stack Unwinding

1. **Exact Prologue & Signature Verification**: Before patching any `GameAssembly.dll` or `UnityPlayer.dll` address, `perfopt_patch_util.c` checks exact byte sequences. Mismatches abort that single hook cleanly without writing memory.
2. **PE32+ Exception & ETW Unwinding (`.pdata`)**: Windows kernel ETW/WPR stack walkers cannot traverse dynamically `VirtualAlloc`-allocated JIT caves reliably unless registered in static PE `.pdata`. Hot stubs live inside `SPT_ButterNative.dll`'s `.text` section via `perfopt_stubs.S` (`RUNTIME_FUNCTION` emitted at link time), maintaining >90% ETW callstack coverage cleanly.
3. **PE Import Hygiene**: `SPT_ButterNative.dll` links strictly against `KERNEL32.dll` and `msvcrt.dll` (`-fuse-ld=lld`, zero MSVC runtime dependency, reproducible SHA-256).

---

## 4. Running the Open-Source Native Unit Tests

All SIMD math, wall-clock `Hz` accumulators, `FixedUpdate` physics epoch gating, cache eviction/collision logic, `P_11` screen-space projection scaling, and x64 machine-code stub boundaries are covered by standalone C tests in [`Native/tests/`](../Native/tests/):

```powershell
# Compiles Native DLL + runs all C/SIMD/hook unit test suites + builds plugin & zip
.\Package.ps1
```

Every test suite runs automatically during `Package.ps1` (unless `-SkipTests` is passed) and on every commit in GitHub Actions.
