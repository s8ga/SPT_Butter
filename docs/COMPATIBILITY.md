# Safety Invariants & Runtime Coexistence (`SPT_Butter`)

`SPT_Butter` is engineered with strict subsystem boundaries so EFT gameplay, ballistics, quests, custom AI layers, and server/client synchronization remain unaltered.

---

## Core Design Invariants

| Domain | Behavior & Guarantee |
|---|---|
| **AI Brain & Custom Layer Neutrality** | Preserves `StandartBotBrain`, `AICoreController`, `AICoreStrategy`, `BotOwner` properties, and `BotsController.UpdateByUnity` dispatch order. Off-frustum culling never destroys or detaches active bot controllers, keeping custom brain extensions and AI task schedulers functioning normally. |
| **AI Perception & Combat Reaction** | Keeps `EnemyPartVision` linecasts and CQB responsiveness intact with automatic **0-frame wakeup** upon entering sight (`MainCamera ∪ OpticCamera`), close-quarters radius, or active combat states. |
| **Ballistics & Local Player Physics** | `LocalPlayer` animations, weapon arms, and `PreShotSyncGuard` physics transform syncs always run at **100% full rate with zero frame delay** — hit registration and recoil/movement feel are untouched. |
| **Picture-in-Picture (`OpticCamera`) Fidelity** | Any AI inside an active scoped `OpticCamera` frustum runs at full `100%` animation/pose rate regardless of distance (`0–1000 m`), eliminating distant scoped animation stepping. |
| **Headless / `-batchmode` Safety** | Automatically bypasses camera, rendering, audio, corpse shadow, and `MainCamera`-dependent hooks when running under `Fika.Headless` or `-batchmode`, piercing `Direct3D11` graphics spoofing via reflection while keeping headless `PhysicsSyncCoalescerOpt` and `CoverBurstDeSpiker` active. |
| **Project Fika 3-Topology Support** | Detects `SinglePlayer`, `FikaHost`, `FikaClient`, and `FikaHeadless` via zero-dependency reflection (`FikaBackendUtils`). Disables `CorpseShadowOpt.DisableDeadPlayer` (`player.enabled = false`) under Fika so corpses persist and remain lootable across peers, pauses `MotionBudget` when remote human players are present, and protects all bots within `120 m` of remote human teammates at full animation fidelity. |
| **Non-Raid `GameWorld` Exclusion** | Skips raid hooks on `NarrateGameWorld`, `NarratePlayer`, `HideoutPlayer`, and menu/tutorial worlds so hideout and non-raid scenes stay untouched. |
| **AMD Dual-CCD / 3D V-Cache Scheduling** | Inspects L3 cache slice topology via `GetLogicalProcessorInformationEx` (`maxL3SliceMB >= 32 && ccdThreads >= 12`). On asymmetric X3D dual-CCD CPUs (e.g., 7950X3D/9950X3D), pins process + MainThread to the V-Cache CCD and clamps `JobWorkerCount <= ccdThreads - 2`; on symmetric dual-CCD CPUs, pins MainThread to CCD0 with optional `SingleCcd` policy in F12. |
| **Physics Simulation Exemptions** | `PhysicsSimOpt` throttles only non-critical decorative rigidbodies while exempting vehicles, airdrops, tripwires, doors, and freshly activated objects, and freezes simulation clocks cleanly during pause (`dt_us == 0`). |
| **Fail-Closed Prologue Checks & Sub-Hook Yielding** | Every native hook verifies exact target machine-code bytes before installation (`VirtualQuery`-guarded `MethodInfo->methodPointer` dispatch). `GameAssembly.dll` native hooks install post-chainloader on Frame 1 with unified Harmony + external native-detour detection across all prologue and mid-function targets, plus raid-enter pass-through disarm for lazy patchers, so third-party mods coexist automatically without requiring a hardcoded `SoftDependency` whitelist. If another plugin has already patched a specific method (e.g. `ShootData.Shoot`, `BotGroupHostility.AddEnemyAction`, `Player.VisualPass`, `PhysicsExtensions.Simulation.Update`), only that sub-hook yields cleanly to the external owner while preserving remaining hooks, and both detected interop mods and yielded owner GUIDs are surfaced in the startup log, raid-enter log summary, and F12 status panel. |

---

## Verified Mod Coexistence (`SPT 5.0.x`)

Live and static compatibility status for popular SPT 5.0 client/server mods:

| Mod | Status | Notes |
|---|---|---|
| **Project Fika (`Fika.Core 3.0.0`, `Fika.Headless 2.0.0`)** | **Verified Live** | Tested live in both `FikaHost + FikaClient` and `FikaHeadless + FikaClient`; corpses persist and remain lootable, `Topology` auto-switches (`FikaHost` / `FikaClient` / `FikaHeadless`), and `CoverBurstDeSpiker` activates on Headless. |
| **SAIN (`5.0.0-rc5.1`) + custom AI brain layers (`2.0.0`)** | **Verified Live** | `SPT_Butter` automatically yields `BotGroupHostility.AddEnemyAction` to SAIN while keeping `RemoveEnemyAction`, `BotsController` dispatch, and SAIN-aware `BotHearingPathOpt` (`_goalEnemy` bypass) intact; optional `EnableAiFriendlyFireGuard` is disabled by default (`0` hooks/overhead) and automatically yields `ShootData.Shoot` to SAIN if manually enabled. |
| **Atsuko's DBBAG (`5.7.0`)** | **Verified Live** | Tested live alongside `SPT_Butter`; automatically yields `CorpseShadowOpt` when DBBAG (`atsuko.bloodandgore`) is present. |
| **HollywoodFX (`com.janky.hollywoodfx`)** | **Compatible (Prologue-Guarded / Static Audit)** | Automatically checks ragdoll rigidbody sleep state before culling dead-player shadow renderers when `com.janky.hollywoodfx` is loaded. |
| **HollywoodCam (`1.4.0`)** | **Verified Live** | Automatically yields `Player.VisualPass`, `Player.EnqueueLocalSceneIkPlayer`, and `Player.FBBIKUpdate` while retaining `WOV`, `Trig`, `Motion`, `LimitMotion`, and `ArmsLate`. |
| **SledgePause (`0.9.17`)** | **Verified Live** | Automatically yields `PhysicsExtensions.Simulation.Update` and freezes wall-clock microsecond accumulators when paused (`dt_us == 0`). |
| **UseItemsAnywhere (`3.0.2`)** | **Verified Live** | Full coexistence with zero hook collisions. |
| **CJ-SPT Skills-Extended (`5.0.x-dev`)** | **Compatible (Prologue-Guarded / Static Audit)** | Zero native or Harmony hook overlap. *Note*: Skills-Extended's default setting `Automatic garbage collection during raids = true` re-enables Unity incremental GC during raids; disable that option inside Skills-Extended if you prefer SPT's default in-raid GC behavior. |
| **Better Performance (`itsripper.betterperformance`) & SPT-MultiCore-AI** | **Incompatible (Hard-Blocked)** | Overhaul the same native hostility/physics/AI paths; `SPT_Butter` declares `[BepInIncompatibility]` and cleanly disables itself with zero hooks if present. |
