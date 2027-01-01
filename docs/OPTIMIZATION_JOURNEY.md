# Optimization Journey: White-Box Bottleneck Discovery & Lessons Learned

This document chronicles how `SPT_Butter` was engineered step-by-step using `1000 Hz` Windows ETW callstack sampling, Intel hardware PMC profiling (`LLCMisses`, `InstructionsRetired`, `BranchMispredictions`), static/dynamic `GameAssembly.dll` + `UnityPlayer.dll` disassembly, and deterministic A/B benchmarking.

Our engineering rule was simple: **every optimization must prove a clear net gain in controlled back-to-back A/B testing with zero visual degradation and full AI-ecosystem compatibility — anything net-negative or inside noise was rejected and documented.**

---

## Phase 1 — Exposing Why SPT Was CPU-Bound

Initial profiling on dense AI raids (`24–32` bots on Streets of Tarkov and Customs) showed GPU utilization idling at **`12%–20%`** while MainThread frame times hovered around **`10–15 ms` (`65–95 FPS`)**. ETW calltrees revealed four distinct structural bottlenecks:

1. **Core Affinity Contention on Hybrid P/E CPUs**: EFT's hardcoded worker mask triggered heavy `ZwAlertThreadByThreadIdEx` contention between Unity `JobQueue` workers and the MainThread (`~18%` MainThread wait overhead).
2. **Occluded & Off-Frustum AI Updating Full Skeletons**: Bots behind walls or behind the camera still ran full `Animator`, `PlayableGraph`, `FBBIKUpdate`, `WeaponOverlapping`, and spatial audio geometry checks every frame.
3. **Physics & Raycast Spam + IL2CPP Marshaling Tax**: Tight per-bot loops fired thousands of `GroundCollisionRaycast`, `ColliderExtrusion.RefreshNeighbours`, `BotMover.CastFromPos`, `OverlapLn`, and implicit `Physics.SyncTransforms()` calls every frame.
4. **Spiky Firefight & Unity `PostLateUpdate` Walls**: Hearing gunfire caused multiple bots to run `NavMesh.CalculatePath` on the same frame (`1% Low` `10–30 ms` spikes), while `UnityPlayer.dll` spent large budgets traversing dirty renderers, lights, cull lists, and `PlayableGraph` mixers (`70%–99%` LLC cache misses).

---

## Phase 2 — Key Breakthroughs & What Actually Worked

### 1. Replacing Managed Detours with Native x64 Hooks + SIMD SoA
- **Discovery**: C# Harmony hooks on `SimpleCharacterController.Move` and `ColliderExtrusion` looked promising in isolation but actually *regressed* frame time (`+0.10–0.20 ms`) because IL2CPP Reverse-P/Invoke marshaling overhead outweighed the work saved.
- **Fix**: Moved hot-path caches and decision logic entirely into `SPT_ButterNative.dll` via x64 code-caves, cutting cache hit cost to **~4.5 ns** and achieving **`78%–99.9%`** hit rates on `GroundCollisionRaycast` (`26–48×` query reduction) and `CameraState.CalculateSafePosition` (`99.97%` hit rate).

### 2. Dual-Frustum AVX2+FMA3 Classification & Visual Exemption
- **Discovery**: Early camera-frustum culling relied solely on `MainCamera` and occasionally stepped visible distant bots when peeking through foliage or scoped in with a PiP optic (`OpticCamera`).
- **Fix**: Built a zero-allocation `MainCamera ∪ OpticCamera` dual-frustum extractor + AVX2+FMA3 SoA classifier (`perfopt_bot_simd.c`), paired with screen-space pixel projection (`P_11`) scaling. Scoped targets and close-range AI run **100% full rate**, while occluded/off-frustum bots cleanly drop to budgeted cadences with **0-frame wakeup** on sight.

### 3. Wall-Clock `Hz` & `FixedUpdate` Physics Epoch Scheduling
- **Discovery**: Frame-count striding (`frame & 3`) breaks down across varying frame rates (at 45 FPS a `1/4` stride runs AI at 11 Hz; at 200 FPS it still runs at 50 Hz!). Similarly, a fixed `EarlyUpdate` `Physics.SyncTransforms` stride wastes work between `FixedUpdate` physics ticks.
- **Fix**: Migrated all AI/audio/cache timers to wall-clock microsecond (`us`) accumulators with pointer-hash phase staggering (preventing multi-bot frame clustering), and replaced static sync strides with a **`FixedUpdate` epoch counter** so implicit transforms sync at most once per physics step (plus zero-delay explicit sync on every shot).

### 4. Shooting & Cover Microsecond Budgeters (`1% Low` Rescue)
- **Discovery**: Periodic `+9–13 ms` single-frame spikes during gunfights traced directly to `BotHearingSensor` triggering simultaneous `NavMesh.CalculatePath` calls for many nearby bots in one frame, plus `CoverFindGraphSearchData.GetCover` bursts.
- **Fix**: Added frame-local QPC microsecond budgeters (`250 us` budget, guaranteeing at least 1 query/frame to prevent starvation) plus firing-sound spatial deduplication (`BotHearingPathOpt`), crushing combat `1% Low` spikes.

### 5. `UnityPlayer.dll` Cache Locality, Culling Fast Paths & Static `.pdata`
- **Discovery**: Hardware PMC (`cache` profile) exposed severe L3/LLC cache misses inside `PlayableGraph::TraverseMixersJob` (`92%–96%` miss), `Playable::CreateFrameData` (`99.6%` miss -> dropped `387×` misses via targeted prefetching), and `MeshRenderer::BuildVisibleNodes` (`70.7%` miss), plus redundant memory fences inside `JobQueue::Steal`.
- **Fix**: Vectorized `RendererScene::UpdateDirty` (`vpcmpeqb` + `vpmovmskb`, `~4.4×`), replaced `LightManager::PrepareLightCulling` $O(N)$ list walks with $O(1)$ counters, decoupled off-screen `PlayableGraph` evaluation (`UnityAnimFilterOpt`), added CPUID L3-aware prefetch gating, and moved hot stubs into static `.pdata`-covered `.text` in `perfopt_stubs.S` for clean profiling visibility.

### 6. `v0.30.0–v0.31.0`: Smooth `Balanced60Hz` + `Update` Stage Compression
- **Discovery**: On crowded maps (`Streets`, `Customs`, `Factory` CQB), rendering `24–32` visible AI at `140–190 Hz` burned heavy `PreLateUpdate` skeleton/IK CPU time beyond what players visually perceive beyond `18m`. Meanwhile `Update` ETW revealed `Physics.Simulate` running continuously for minor decorative props, `BotGroupHostility` evaluating LINQ `Enumerable.Contains` every frame, and `ArmorComponent` logging debug strings in combat.
- **Fix**:
  - **`Balanced60Hz`**: Lockstep `60 Hz` visible pose/Anim/IK beyond `18m` while keeping `DirectApplyMotion` translation at **`100%` render FPS** and `OpticCamera`/`<18m` at **`100%`**.
  - **`PhysicsSimOpt`**: Wall-clock `Physics.Simulate` capping strictly on decorative rigidbodies (exempting vehicles, doors, airdrops, tripwires).
  - **`BotGroupHostility` De-LINQ**: $O(1)$ native pointer set + event dirty-gating (`94.8%–97.1%` skip rate).
  - **`ArmorLogOpt`**: Single call-site bypass eliminating combat log I/O jitter.

### 7. `v0.32.0`: Multi-Mod Coexistence, Project Fika 3-Topology & Dual-CCD Scheduling
- **Discovery**: Community testing across multi-mod and co-op setups surfaced four real-world edge cases: (1) disabling dead `Player` components broke corpse persistence on Fika Clients and Headless hosts; (2) `Fika.Headless` spoofs `SystemInfo.graphicsDeviceType = Direct3D11`, requiring reflection-based topology detection; (3) aggressive whole-module yielding sacrificed unrelated optimizations when an external mod only patched one sub-method (e.g., `ShootData.Shoot` or `Player.VisualPass`); and (4) asymmetric AMD X3D dual-CCD CPUs suffered cross-CCD latency spikes unless MainThread and Unity `JobWorkers` stayed on the V-Cache CCD.
- **Fix**:
  - **Fika 3-Topology + Headless `CoverBurstDeSpiker`**: Zero-dependency reflection detection for `FikaHost`, `FikaClient`, and `FikaHeadless`; skips `DisableDeadPlayer` under Fika, pauses `MotionBudget` with remote human peers, protects bots within `120 m` of teammates, enables `PhysicsSyncCoalescerOpt` + `CoverBurstDeSpiker` on Headless, and adds the live `EngineAndPhysicsOnly` F12 preset.
  - **Per-Sub-Hook Yielding & Health Transparency**: Yields only individual colliding sub-hooks (`ShootData.Shoot`, `AddEnemyAction`, `VisualPass`, `FBBIKUpdate`, `Simulation.Update`, `CorpseShadowOpt`) and displays detected interop mods, exact Harmony yield owners, and live native/Harmony patch counts in startup logs, F12, and telemetry.
  - **AMD Dual-CCD / 3D V-Cache & Idle Hook Cleanup**: Added `RelationCache` L3 slice scheduling (`maxL3SliceMB >= 32 && ccdThreads >= 12`), retired `SuppressIdleConfigManager` completely, and fixed `SuppressOrphanedHarmonyDetours` to restore `sharedBodyGuard.Original` cleanly.

### 8. `v0.33.0`: `1080p` Pareto Bottlenecks & `7. Bonus & Misc` Isolation
- **Discovery**: Clean `1,000 Hz` WPR profiling at `1920×1080` (`Fidelity`) pinpointed three hidden tail-frame bottlenecks: (1) Streets BTR `WheelDrive`/`VehicleSuspension` rigidbodies stayed awake continuously and triggered `any_exempt == 1` in `PhysicsSimOpt`, forcing `100%` uncapped `Physics.Simulate` (`3,790/3,790` frames, `skip_pct` `2.4%–2.7%`); (2) `PhysicsSyncCoalescerOpt`'s `EarlyUpdate[0]` managed delegate paid `0.19–0.43 ms/f` in `IL_STUB_ReversePInvoke`, while `MaxShotSyncsPerFrame = 4` caused `WaitForActiveSimulationJobs` spikes during gunfire; and (3) `BotHearingPathOpt`'s Harmony wrappers generated `+1.02 ms/f` marshaling spikes in `bigmap` firefights.
- **Fix**:
  - **Bounded `PriorityTargetHz = 65 Hz` (`PhysicsSimOpt`)**: Classified `WheelDrive.OnEnable` and `VehicleSuspension.SuspensionOn` as `RB_FLAG_VEHICLE` (`<= 45m` at `65 Hz`, `> 45m` at `55 Hz`), raising Streets skip rate from `2.42%–2.67%` to `54.4%–61.2%` and removing `Physics.Simulate` from the `w68` Top 40.
  - **Zero-CLR Native `EarlyUpdate` + `MaxShotSyncsPerFrame = 1`**: Replaced the managed `EarlyUpdate[0]` delegate with a native C `PlayerLoopSystem.updateFunction` pointer (`0` `IL_STUB_ReversePInvoke` transitions) and tightened pre-shot syncs to `1/frame` (`-0.428 ms` mean / `-3.046 ms` CVaR99 on Streets gunfire).
  - **Zero-ReversePInvoke Native `BotHearingPathOpt`**: Replaced Harmony wrappers on `AddPointToSearch` and `CheckOnDestinationsPrev` with lock-free 15B native x64 hooks (with `_PlacesForCheck` live-object GC validation and SAIN `_goalEnemy` bypass), improving `bigmap` live-firefight `p50` `8.54 -> 7.93 ms` and `CVaR99` `11.62 -> 10.85 ms`.
  - **`7. Bonus & Misc` Isolation**: Relocated `FixFps3OnePercentLow` and `EnableAiFriendlyFireGuard` (default `false`, lazy zero-hook install) into `7. Bonus & Misc`.

---

## Phase 3 — Rejected Experiments (Negative Results We Measured & Cut)

Every candidate below failed controlled A/B testing (`< 0.08 ms/f` net gain or negative `1% Low` / cache regression) and was explicitly cut:

| Experiment | Target | Why It Failed A/B |
|---|---|---|
| **Managed `WeaponOverlapping` / `SimpleCC.Move` / `TriggerSearcher` Hooks** | Managed wrappers | IL2CPP→CLR marshaling tax exceeded the skipped C++ work; moving these to pure native x64 later succeeded cleanly |
| **`Clouds.LateUpdate` 1/4 Throttle** | Sky/clouds | Vanilla engine already lazy-bakes; throttling caused `+55 FPS` `1% Low` pacing spikes for `0.005 ms` gain |
| **`MeshRenderer` Static Shadow Spatial Culling** | Distant shadow casters | Toggling `MeshRenderer.enabled` on `LODGroup` objects churned Unity C++ scene dirty lists (`-1.3 to -3.2 FPS` net loss) |
| **`SimpleCharacterController.ResolvePenetration` Static Pose Cache** | Dynamic bot separation | Bots walk continuously; `<=1.5 mm` cache hit rate was only `7.8%–9.6%` (`-4.2 FPS` net loss from cache table overhead) |
| **Native `Collider.get_bounds` Broadphase** | Penetration pre-check | Calling `Collider.get_bounds` forced implicit Unity transform syncs (`+4.2%–4.7%` ETW overhead) |
| **`TriggerColliderSearcher` AI Static Gate** | Stay triggers | Ambient map triggers stay active on AI `97%–99.95%` of frames, yielding `0.05%–2.9%` skip rate |
| **`AICoreController.Update` Manual Throttling** | Bot brain tick | Vanilla C++ `AICoreController` already early-exits quickly; manual accumulators hurt live-AI `Update` net time and risked brain timing drift |
| **`BotPathFinderCorePoints` Negative Cache** | Failed paths | Superseded by upstream `BotHearingPathOpt` deduplication; ablation showed `-0.30 ms` faster with fail-cache removed |
| **`EnemyPartVision` `<=2`-frame Ray Cache** | Vision raycasts | Bots query visibility per bone once every `6–7` frames, resulting in **`0%`** cache hits inside a safe `<=2`-frame window |
| **Micro-Leaf Unity Loop Prefetch Tweaks** | 70–200B Unity leaf functions | Ablation variance (`±0.3 ms`) exceeded `<0.05 ms` theoretical ceiling; pruned per Amdahl's Law |
| **`SafeDeadLayerMask` `cullingMask` Stripping** | Camera & directional Sun masks (`v0.8.0` → removed `v0.31.1`) | Looked like a free `-51..-60 SetPass` / `-15 ShadowCasters` win in a single-spot Streets snapshot, but EFT actually renders barbed-wire fences (`Fence_concrete_*_bruno_*`) on `Triggers(13)` and grates/vehicle/building glass on `TransparentCollider(30)` across maps; removed in favor of native `UnityCullLodOpt` |
| **`GetCover == null` Negative Caching** | `CoverFindGraphSearchData.GetCover` (`v0.32.0` candidate) | Live telemetry across 15,000-frame raids showed only `284–510` `cover_executed` calls (`< 0.01 ms/f` average cost); rejected statically in favor of surgical Fika Headless `CoverBurstDeSpiker` budget deferral only |

---

## Key Takeaways for Modders & Engine Optimizers

1. **Profile first, hypothesize second**: Most "obvious" bottlenecks (like `Clouds.LateUpdate` or per-brain `AICoreController`) already had fast early-exits or caused downstream dirty-flag storms when touched.
2. **Respect IL2CPP boundaries**: Never put a C# Harmony Prefix in front of a `>1,000 calls/sec` native method — push hot-path guards into native x64 code or batch once per frame.
3. **Always bracket live A/B runs**: Single-boot progression tests on live AI suffer from combat state drift; use deterministic replay tracks + bracketed `OFF -> ON -> OFF` phases to verify true net wins.
4. **Tail frame pacing matters more than peak FPS**: Eliminating 40 ms `SyncTransform` / `NavMesh.CalculatePath` spikes transforms gameplay feel far more than chasing an extra 2% average FPS.
5. **Treat unexpected `ShadowCasters` drops as red flags, not free wins**: Never strip `Camera`/`Light` `cullingMask` layers based on a single-scene snapshot, and never rely solely on full-frame pixel MAE to verify visual parity — thin wire fences and window glass disappear silently while changing average pixel error by almost zero. Always inspect per-layer active renderers and paired close-up screenshots (`v0.31.1` hotfix lesson).
