<p align="center">
  <img src="StaticAssets/logo.jpg" alt="SPT_Butter Logo" width="220" />
</p>

<h1 align="center">SPT_Butter (<code>v0.33.0</code>)</h1>

High-FPS, low-stutter CPU & Unity engine optimization plugin for **Single Player Tarkov (SPT 5.0.0 / 5.0.1)** and **Project Fika (Host / Client / Headless)** built cleanly from hardware PMC/ETW telemetry forensics, AVX2+FMA3 vectorized spatial classification, and zero-marshaling x64 native hooks (`SPT_Butter.Client.dll` + `SPT_ButterNative.dll`).

> **Install Only ONE Performance Optimization Mod**: Do **not** stack `SPT_Butter` alongside other broad engine/AI performance overhauls (such as `SPT-MultiCore-AI` or `Better Performance`). Running multiple plugins that patch the same Unity/PhysX/AI loops causes redundant detours or conflicts. Pick one optimizer and let `SPT_Butter` handle your engine + AI stack cleanly.

> **Zero Visual Compromise by Default**: Unlike aggressive config edits that cut shadow distance, foliage, or LODs, `SPT_Butter` achieves its gains by eliminating wasted redundant physics queries, off-screen/occluded AI animation work, Unity scene traversal bottlenecks, and managed-to-native marshaling overhead.

---

## Expected Gains (CPU vs. GPU Bound)

- **Where `SPT_Butter` delivers major FPS gains (CPU / Main-Thread Bound)**: Heavy AI raids (`Streets`, `Customs`, `Reserve`, `Lighthouse`, Fika Host / Headless), scoping with PiP optics in bot-dense areas, and mid-to-late raid firefight spikes where Unity's main thread (`PlayerLoop` / AI / animation / PhysX queries) is the bottleneck.
- **Where average FPS will NOT increase (GPU Bound)**: If your GPU is pinned at **`95–99%` utilization** (4K, high supersampling/SSAA, heavy post-processing/lighting/visibility shader mods, or VRAM saturation where GPU frame time exceeds CPU main-thread frame time), **no CPU optimization mod can raise your average framerate ceiling**. In GPU-bound setups, `SPT_Butter` still stabilizes **1% lows** and eliminates AI spawn/combat main-thread hitches, or unlocks higher headroom once graphics load is lowered.
- **Quick Bottleneck Self-Check**: Temporarily drop resolution to `1080p` or `0.5x` resampling — if FPS jumps significantly, you were GPU-bound; if FPS barely moves, you are CPU main-thread bound (where `SPT_Butter` shines).

---

## Requirements

| Component | Target Build | Notes |
|---|---|---|
| **SPT** | `5.0.0` / `5.0.1` (`BepInEx 6 IL2CPP 6.0.0-be.94+`) | Client-side BepInEx plugin (`com.s8.butter`) |
| **Escape From Tarkov** | `1.3.5.48982` (`Unity 6000.5.7.7227382`) | Signature-validated x64 native hooks |
| **CPU / OS** | Windows 10/11 x64 (`AVX2 + FMA3`) | Auto-calibrates hybrid/L3 cache topology on startup |

> **Fail-Closed Version Safety**: Every native x64 patch verifies exact machine-code prologues and instruction bytes before installing. On future EFT/Unity updates where a signature shifts, affected hooks cleanly disable themselves with a clear `[UpgradeCheck]` log notice rather than risking instability.

---

## Installation

1. Download **`SPT_Butter-v0.33.0-SPT5.0.x.zip`** from the [Releases](../../releases) page.
2. Make sure you have **only one** performance optimization mod installed (remove `Better Performance` / `SPT-MultiCore-AI` if present).
3. Extract the archive into your **SPT 5.0.x root directory** so files land at:
   - `BepInEx/plugins/SPT_Butter/SPT_Butter.Client.dll`
   - `BepInEx/plugins/SPT_Butter/SPT_ButterNative.dll`
4. Launch the game normally. No manual `.cfg` edits are needed (`Fidelity` preset is active by default; config is stored at `BepInEx/config/com.s8.butter.cfg`).

---

## Key Optimization Pillars

### 1. Dual-Frustum AVX2 AI Culling & Smooth `Balanced60Hz` Pose Cap
- **`Fidelity` (Default)**: All visible unoccluded AI run at **100% full pose, `Animator`, and IK cadence** (only distant unscoped AI whose limbs project smaller than ~1 screen pixel throttle bone IK to `62.5 Hz`, while `VisualPass`, `Animator`, and movement stay at `100%`). Occluded and off-frustum AI aggressively throttle animation/IK/audio work with **zero-frame instant wakeup** the moment they re-enter sight or scope (`MainCamera ∪ OpticCamera`).
- **`Balanced60Hz` (Optional F12 Preset — Extra CPU Headroom)**:
  - **100% Full-Rate World Translation**: Visible AI movement (`MovementContext.DirectApplyMotion`) always updates at full render FPS — zero 60 Hz warping or ghosting when tracking targets.
  - **Lockstep `60 Hz` Wall-Clock Pose**: Beyond CQB range (`>= 18.0 m` default), unscoped visible AI synchronize `PlayableGraph`, `Animator`, `VisualPass`, `FBBIKUpdate`, `EnqueueLocalSceneIkPlayer`, and `ArmsLateUpdate` onto a staggered `60 Hz` (`16,667 us`) wall-clock cadence with lossless `deltaTime` accumulation.
  - **Full-Rate Exemptions (`0`-Frame Wakeup)**: `LocalPlayer`, all active PiP `OpticCamera` targets (`0–1000 m`), and CQB AI (`< 18.0 m`) always execute at `100%`.

### 2. Zero-CLR Native Physics Caches & Coalesced PhysX Sync
- Native x64 spatial/temporal caches inside `SPT_ButterNative.dll` eliminate managed IL2CPP-to-CoreCLR bounce for `GroundCollisionRaycast`, `ColliderExtrusion.RefreshNeighbours`, `SimpleCharacterController`, `BotMover.CastFromPos`, `OverlapLn`, and `CameraState.CalculateSafePosition`.
- Coalesces redundant per-frame `Physics.SyncTransforms` bursts via `FixedUpdate` epoch tracking and a `50 Hz` `EarlyUpdate` cadence while keeping explicit `0`-frame syncs on every shot (`PreShotSyncGuard`).
- Rate-limits non-critical decorative rigidbody `Physics.Simulate` bursts (`PhysicsSimOpt`) while exempting vehicles, airdrops, tripwires, doors, and freshly spawned physics objects.

### 3. Combat Spike Suppression & Unity Engine Hotpaths
- **Event-Driven AI Hostility**: Replaces per-frame LINQ allocation inside `BotGroupHostility` with $O(1)$ pointer-set checks and event dirty-gating (`94.8%–97.1%` scan elision).
- **Zero-CLR Native Hearing Path & Microsecond Budgeters**: Pure native 15B x64 deduplication and spatial-pair path caching for `BotsGroup.AddPointToSearch` / `CheckOnDestinationsPrev` (`BotHearingPathOpt`, zero `IL_STUB_ReversePInvoke`) plus `250 us` QPC budgets for `CoverFindGraphSearchData.GetCover` to crush firefight stutter spikes.
- **Native `EarlyUpdate` & BTR/Grenade Bounded Physics**: Runs `PhysicsSyncCoalescerOpt` `EarlyUpdate[0]` directly through a native C `PlayerLoopSystem.updateFunction` slot (`MaxShotSyncsPerFrame = 1`), and classifies BTR `WheelDrive` / `VehicleSuspension` (`PhysicsSimOpt` `PriorityTargetHz = 65 Hz`, still above Unity's `50 Hz` physics tick) so Streets BTR wheels never bypass rigidbody simulation throttling.
- **`UnityPlayer.dll` Engine Paths**: Lock-free & AVX2 paths in `RendererScene::UpdateDirty`, `LODGroupManager::CalculateLODJob`, `CullScene::FilterRenderers`, `CullLights`, `JobQueue::Steal`, `MeshRenderer::BuildVisibleNodes`, and static PE `.pdata` unwind support for clean profiling stack traces.

### 4. `7. Bonus & Misc` (Isolated Optional QoL & Diagnostics)
- **`FixFps3OnePercentLow`** (Default `true`): Fixes EFT's console `fps 3` `1% Low FPS` readout (stuck at `0` in vanilla 1.3.5) via a zero-allocation QPC sliding window without allocating the legacy graph `Texture2D` (can be disabled live in F12 with zero residue).
- **`EnableAiFriendlyFireGuard`** (Default `false`): Optional native AI barrel/capsule friendly-fire guard and `ShootData.CheckFriendlyFire` linecast cache. Installs **0 native hooks, 0 patched bytes, and 0 runtime overhead** when disabled, and supports live F12 toggle-on lazy installation.

---

## Configuration (F12 Menu)

Press **F12** in-game (BepInEx ConfigurationManager) to switch presets live without restarting:

| Preset | Unscoped Visible `>= 18m` AI Pose/IK | Active Optic Scope & `< 18m` AI | World Translation (`DirectApplyMotion`) | Best For |
|---|---|---|---|---|
| **`Fidelity`** *(Default)* | Uncapped (`62.5 Hz` sub-pixel far IK only) | `100%` full rate | `100%` full rate | Zero visual/animation tradeoff |
| **`Balanced60Hz`** | Lockstep `60 Hz` (`16.67 ms`) | `100%` full rate | `100%` full rate | Maximum FPS & smoother `1% Low` in heavy AI |
| **`EngineAndPhysicsOnly`** | `100%` vanilla AI pose/anim/combat (bypassed live) | `100%` vanilla AI | `100%` vanilla AI | Strictest AI-mod isolation while keeping Unity/PhysX gains |
| **`Custom`** | Custom `VisibleAiTargetHz` & `VisibleAiFullRateMeters` | `100%` full rate | `100%` full rate | Per-system fine tuning |

---

## Measured Benchmarks (`Intel Core Ultra 7 265K + RTX 5080, 64 GB`)

### `1920×1080` Full-Duration Live-AI Replay (`6` Maps, `66s–152s` per map)
> Deterministic live-AI replay tracks (`pause_ai=false`, `block_damage=true`). Full tables in [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md).
> - **`Fidelity` vs `NoMod` (6-Map Geomean)**: **`+41.5%` Avg FPS** | **`+41.1%` p50** | **`+22.4%` 1% Low** | **`+17.7%` 0.1% Low**
> - **`Balanced60Hz` vs `NoMod` (6-Map Geomean)**: **`+54.5%` Avg FPS** | **`+57.3%` p50** | **`+41.6%` 1% Low** | **`+37.4%` 0.1% Low**

| Map | AI | `NoMod` (`Avg / 1%L`) | `Fidelity` (`Avg / 1%L`) | `Balanced60Hz` (`Avg / 1%L`) | `Balanced60Hz` Speedup |
|---|---:|---:|---:|---:|---:|
| **`Streets of Tarkov`** (`83s`) | 32 | `69.0` / `41.5` | **`114.1`** / `64.9` | **`124.1`** / **`66.2`** | **`+79.9%`** |
| **`Interchange`** (`68s`) | 32 | `93.1` / `55.4` | **`157.2`** / `83.7` | **`165.1`** / **`87.8`** | **`+77.3%`** |
| **`Customs`** (`74s`) | 32 | `72.4` / `43.3` | **`102.1`** / `54.0` | **`109.2`** / **`58.5`** | **`+50.8%`** |
| **`Factory`** (`66s`) | 24 | `95.9` / `51.6` | **`126.7`** / `50.5` | **`150.4`** / **`80.6`** | **`+56.8%`** |
| **`Labs`** (`106s`) | 24 | `97.5` / `46.9` | **`120.9`** / `51.9` | **`134.1`** / **`59.2`** | **`+37.5%`** |
| **`Icebreaker`** (`152s`) | 24 | `121.2` / `78.8` | **`150.5`** / `83.1` | **`159.0`** / **`94.3`** | **`+31.2%`** |

---

## Safety & Coexistence Guarantees

- **Zero Visual Degradation**: Default `Fidelity` mode keeps lighting, shadows, particles, `OpticCamera` scopes, and visible AI skeletons completely intact.
- **AI Logic & Headless Neutrality**: Preserves vanilla `BotOwner`, `AICoreController`, and `StandartBotBrain` dispatch order; automatically skips camera/render hooks in headless (`-batchmode`) environments.
- **Fail-Closed Collision Protection**: Validates x64 prologues before every hook and disables cleanly if an external plugin has already patched colliding native entrypoints.

See [`docs/COMPATIBILITY.md`](docs/COMPATIBILITY.md) for architectural details.

---

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — Native/C# design, zero-trampoline stubs, `.pdata` unwinding, and unit tests
- [`docs/OPTIMIZATION_JOURNEY.md`](docs/OPTIMIZATION_JOURNEY.md) — Full white-box profiling log: every bottleneck found, fixed, and rejected (and why)
- [`docs/COMPATIBILITY.md`](docs/COMPATIBILITY.md) — Safety invariants, AI brain neutrality, and headless behavior
- [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md) — Full `1080p` & `720p` deterministic benchmark tables & methodology

---

## Building From Source (One-Click Packaging)

Prerequisites:
- **.NET 10 SDK** (`dotnet --version` `>= 10.0`)
- **MinGW-w64 LLVM Clang + lld** (`clang` targeting `x86_64-w64-windows-gnu`, zero MSVC required)

No local SPT installation or manual DLL copying is required — NuGet resolves all SPT/BepInEx/GameLib references automatically:

```powershell
# Compiles Native DLL, runs all C/SIMD unit tests, builds C# plugin via NuGet, and outputs dist/SPT_Butter-v0.33.0-SPT5.0.x.zip
.\Package.ps1
```

Optional flags:
- `.\Package.ps1 -SptPath "D:\Games\SPT5"` — Build against a local SPT 5.0 install instead of NuGet
- `.\CopyReferences.ps1 -SptPath "D:\Games\SPT5"` — Snapshot reference DLLs into `References\Client\` for completely offline builds
- `.\Package.ps1 -SkipTests` — Skip native C unit test execution

---

## License

Licensed under the [MIT License](LICENSE).
