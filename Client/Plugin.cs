using System;
using System.Collections.Generic;
using BepInEx;
using BepInEx.Configuration;
using BepInEx.Logging;
using BepInEx.Unity.IL2CPP;
using SPT_Butter.Core;
using SPT_Butter.Diagnostics;
using SPT_Butter.Interop;
using SPT_Butter.Modules;

namespace SPT_Butter;

/// <summary>
/// Main BepInEx 6 IL2CPP plugin entrypoint for <c>SPT_Butter</c>.
/// Boot lifecycle:
/// 1. Bind explicit CoreCLR `NativeLibrary` resolver for `SPT_ButterNative.dll`.
/// 2. Bind user-facing BepInEx configuration entries across CPU, RenderStack, Bot Culling, Physics, AI, and Diagnostics.
/// 3. Initialize all 25 optimization modules (fail-closed per module via `Il2CppLookup` + `PatchHelper`).
/// 4. Start the persistent `PerfOptFrameDriver` raid lifecycle coordinator.
/// 5. Expose runtime mutators (`perfopt:*`), `perfopt/set_all`, snapshot (`telem snap perfopt`), and ETW code-cave ranges to `ODT-Telemetry`.
/// </summary>
[BepInPlugin(ModInfo.Guid, ModInfo.Name, ModInfo.Version)]
[BepInDependency("com.odt.telemetry", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("me.sol.sain", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("com.chazut.orbit", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("com.cj.useFromAnywhere", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("com.janky.hollywoodcam", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("com.janky.hollywoodfx", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("atsuko.bloodandgore", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("com.sledge.pause", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("com.fika.core", BepInDependency.DependencyFlags.SoftDependency)]
[BepInDependency("com.fika.headless", BepInDependency.DependencyFlags.SoftDependency)]
[BepInIncompatibility("com.spt.multicoreai")]
[BepInIncompatibility("itsripper.betterperformance")]
public sealed class Plugin : BasePlugin
{
    internal static new ManualLogSource Log { get; private set; }

    private static readonly PerfOptMutatorTable Mutators = new();
    private static IPerfOptModule[] _registeredModules = Array.Empty<IPerfOptModule>();

    internal sealed class ConfigurationManagerAttributes
    {
        public bool? IsAdvanced;
        public bool? Browsable;
        public int? Order;
        public bool? ReadOnly;
        public bool? HideDefaultButton;
        public bool? HideSettingName;
        public Action<ConfigEntryBase> CustomDrawer;
    }

    public override void Load()
    {
        Log = base.Log;
        Il2CppLookup.ClearYieldedSubHooks();
        if (IL2CPPChainloader.Instance.Plugins.ContainsKey("com.spt.multicoreai"))
        {
            Log.LogError("[SPT_Butter] Incompatible mod 'com.spt.multicoreai' (SPT-MultiCore-AI) is loaded and collides on 10+ native Engine/AI hooks. Disabling SPT_Butter cleanly with zero hooks installed.");
            return;
        }
        if (IL2CPPChainloader.Instance.Plugins.ContainsKey("itsripper.betterperformance"))
        {
            Log.LogError("[SPT_Butter] Incompatible mod 'itsripper.betterperformance' (Better Performance) is loaded and collides on native hostility/physics/profile overhauls. Disabling SPT_Butter cleanly with zero hooks installed.");
            return;
        }
        NativeSimd.InitializeResolver();
        PerfOptFrameDriver.RefreshFikaTopology();

        var advHidden = new ConfigurationManagerAttributes { IsAdvanced = true, Browsable = false };
        var advTag = new ConfigurationManagerAttributes { IsAdvanced = true };

        ConfigEntry<T> BindAdv<T>(string section, string key, T defaultValue, object desc)
            => desc is ConfigDescription cd
                ? Config.Bind(section, key, defaultValue, cd)
                : Config.Bind(section, key, defaultValue, new ConfigDescription((string)desc, null, advTag));

        Config.Bind("0. Performance Preset", "RuntimeStatus", string.Empty,
            new ConfigDescription(
                "Live read-only diagnostic summary of loaded modules, applied native/Harmony patches, yielded sub-hooks, and CPU topology.",
                null,
                new ConfigurationManagerAttributes
                {
                    Order = 110,
                    ReadOnly = true,
                    HideDefaultButton = true,
                    HideSettingName = true,
                    CustomDrawer = DrawRuntimeStatusPanel
                }));

        ConfigEntry<string> cfgPreset = Config.Bind("0. Performance Preset", "Preset", "Fidelity",
            new ConfigDescription(
                "Fidelity (default) = 100% full pose/anim/IK rate on visible unoccluded AI; Balanced60Hz = optional CPU-saving preset (100% smooth translation + 60 Hz pose/anim/IK on unscoped visible >=18m AI, exempting <18m close-combat AI and all active OpticCamera targets); EngineAndPhysicsOnly = bypasses AI pose/anim/combat hooks while keeping all UnityPlayer.dll engine & PhysX caches active (live switchable without restart); Custom = manual values below.",
                new AcceptableValueList<string>("Fidelity", "Balanced60Hz", "EngineAndPhysicsOnly", "Custom"),
                new ConfigurationManagerAttributes { Order = 100 }));
        ConfigEntry<int> cfgVisibleAiTargetHz = Config.Bind("0. Performance Preset", "VisibleAiTargetHz", 0,
            new ConfigDescription(
                "Pose/Animator/IK target Hz for unscoped visible AI beyond VisibleAiFullRateMeters (0 = uncapped Fidelity mode; 30..240 = Hz).",
                new AcceptableValueRange<int>(0, 240),
                new ConfigurationManagerAttributes { Order = 90 }));
        ConfigEntry<float> cfgVisibleAiFullRateMeters = Config.Bind("0. Performance Preset", "VisibleAiFullRateMeters", 18.0f,
            new ConfigDescription(
                "Close-quarters sphere (meters) where unscoped visible AI keep 100% full pose/IK rate alongside all active OpticCamera targets (used by Balanced60Hz/Custom).",
                new AcceptableValueRange<float>(0.0f, 30.0f),
                new ConfigurationManagerAttributes { Order = 80 }));
        ConfigEntry<int> cfgDeathRagdollTargetHz = Config.Bind("0. Performance Preset", "DeathRagdollTargetHz", 60,
            new ConfigDescription(
                "Physics simulation target Hz during fresh near-camera (<18m) death ragdoll falls (default 60 Hz with automatic 1% Low backpressure guard; 15..240 = bounded Hz; 0 = uncapped).",
                new AcceptableValueRange<int>(0, 240),
                new ConfigurationManagerAttributes { Order = 70 }));

        ConfigEntry<bool> cfgCpuAffinity = BindAdv("1. CPU & Threading", "ReleaseHybridCores", true,
            "Release 0xC03C3 core mask lock to all logical cores while keeping Unity MainThread on P-cores (or V-Cache/CCD0 on dual-CCD Ryzen).");
        ConfigEntry<string> cfgCpuPolicy = BindAdv("1. CPU & Threading", "CpuAffinityPolicy", "Auto",
            new ConfigDescription(
                "Auto = Hybrid P-core main / Dual-CCD 3D V-Cache single-CCD lock / Symmetric Dual-CCD MainThread on CCD0; SingleCcd = force single-CCD lock + worker clamp on symmetric Dual-CCD Ryzen; PCoresOnly / PCoresPlus4E / AllUnpinned = manual policies.",
                new AcceptableValueList<string>("Auto", "SingleCcd", "PCoresOnly", "PCoresPlus4E", "AllUnpinned"),
                advTag));
        ConfigEntry<int> cfgJobWorkerCount = BindAdv("1. CPU & Threading", "JobWorkerCount", 0,
            "Override Unity JobQueue active worker count (0 = Unity default; e.g. 16 reduces 35-worker spin/steal contention on hybrid CPUs).");
        ConfigEntry<bool> cfgUnityJobFence = BindAdv("1. CPU & Threading", "EnableUnityJobQueueFenceElision", true,
            "Elide redundant x86-64 TSO Load-Load lock-or-rsp fences inside UnityPlayer.dll JobQueue::Steal loops.");
        ConfigEntry<bool> cfgUnityTransformDispatch = BindAdv("1. CPU & Threading", "EnableUnityTransformDispatch", true,
            "Elide redundant clean-cacheline stores inside UnityPlayer.dll TransformChangeDispatch.");
        ConfigEntry<bool> cfgUnityRendererDirtyScan = BindAdv("2. RenderStack", "EnableUnityRendererDirtyScan", true,
            "Replace scalar byte-loop in UnityPlayer.dll RendererScene::UpdateDirty with AVX2 32B flag scanner.");
        ConfigEntry<bool> cfgGlobalReflection = BindAdv("2. RenderStack", "ThrottleGlobalReflection", true,
            "Throttle GlobalReflection cubemap sky updates after initial 6-frame warmup.");
        ConfigEntry<float> cfgReflectionDelaySec = BindAdv("2. RenderStack", "GlobalReflectionDelaySec", 1.0f,
            "Minimum interval in seconds per cubemap face refresh when GlobalReflection throttling is enabled.");
        ConfigEntry<bool> cfgHideoutFix = BindAdv("2. RenderStack", "FixHideoutRenderStackLeak", true,
            "Unregister HideoutRenderStackController early/late update components on Deinitialize.");
        ConfigEntry<bool> cfgRenderStackPass = BindAdv("2. RenderStack", "EnableRenderStackPassOpt", true,
            "Skip empty Distortion/ScopeMask RenderStack passes, tighten Shells/RainDrops spherical cull, and suppress zero-intensity shadow spots.");
        ConfigEntry<bool> cfgSkipEmptyDistortion = BindAdv("2. RenderStack", "SkipEmptyDistortionPass", true,
            "Clear empty Render Distort Values CommandBuffer when DrawRenderers draws zero visible meshes.");
        ConfigEntry<bool> cfgSkipIdleScopeOverlay = BindAdv("2. RenderStack", "SkipIdleScopeOverlay", false,
            new ConfigDescription(
                "Clear ScopeOverlay buffers once and skip RecordScopeMask while neither an optic sight nor any collimator sight is active (pruned off by default after Wave 3 LOO: 0 hits).",
                null, advHidden));
        ConfigEntry<bool> cfgCullDistantCollimators = BindAdv("2. RenderStack", "CullDistantCollimatorSights", true,
            "Skip ScopeOverlayRenderer.Render (RecordScopeMask) when OpticSight is inactive and no registered CollimatorSight is visible within range.");
        ConfigEntry<bool> cfgCameraLayerHygiene = BindAdv("2. RenderStack", "EnableCameraLayerHygiene", true,
            "Tighten Shells/RainDrops spherical cull distances and suppress shadows on intensity==0 local spots without modifying Camera/Sun culling masks.");
        ConfigEntry<bool> cfgCorpseShadowOpt = BindAdv("2. RenderStack", "EnableCorpseShadowOpt", true,
            "Disable dynamic shadow casting on settled corpse tiny weapon/gear sub-meshes (<15cm) and settled corpses beyond 20m while keeping corpse models 100% visible.");
        ConfigEntry<float> cfgCorpseShadowMaxMeters = BindAdv("2. RenderStack", "CorpseShadowMaxMeters", 20.0f,
            "Distance (meters) beyond which settled corpses stop casting dynamic shadows (5..150m; models remain visible).");
        ConfigEntry<float> cfgCorpseSmallPartMaxM = BindAdv("2. RenderStack", "CorpseSmallPartShadowMaxMeters", 0.15f,
            "Maximum mesh bounds extent (meters) treated as a tiny sub-mesh whose shadow casting is suppressed on settled corpses (default 0.15m).");
        ConfigEntry<bool> cfgBotCull = BindAdv("3. Bot Culling", "EnableBotAnimCull", true,
            "Use AVX2 SIMD frustum+distance classification to strip off-frustum bot IK/FBBIK/Procedural animators.");
        ConfigEntry<bool> cfgUnityAnimFilter = BindAdv("3. Bot Culling", "EnableUnityAnimFilter", true,
            "Wave 3A: Filter occluded AI PlayableGraph::EvaluateAndWait and AnimatorManager::CollectActiveAnimators queues in UnityPlayer.dll with lossless deltaTime accumulation and 0-frame m_Visible wakeup.");
        ConfigEntry<bool> cfgUnityAnimFilterArms = BindAdv("3. Bot Culling", "UnityAnimFilterAiArms", true,
            "Include occluded AI ArmsAnimator (_animators[1]) in UnityAnimFilterOpt striding.");
        ConfigEntry<int> cfgUnityAnimMidMask = BindAdv("3. Bot Culling", "UnityAnimMidStrideMask", 3,
            "Bitmask stride for occluded Tier-1 AI PlayableGraphs/Animators (3 = 1/4 rate).");
        ConfigEntry<int> cfgUnityAnimFarMask = BindAdv("3. Bot Culling", "UnityAnimFarStrideMask", 7,
            "Bitmask stride for occluded Tier-2 far AI and AI ArmsAnimators (7 = 1/8 rate).");
        ConfigEntry<bool> cfgBotPlayableStride = BindAdv("3. Bot Culling", "EnableBotPlayableStride", false,
            new ConfigDescription(
                "Decouple off-frustum/occluded AI PlayableGraph mixer evaluation rate (pruned off by default after Wave 2A LOO: 0 playable hits).",
                null, advHidden));
        ConfigEntry<bool> cfgFarCullCompletely = BindAdv("3. Bot Culling", "FarCullCompletely", false,
            "Use AnimatorCullingMode.CullCompletely on far (>28m) non-combat off-frustum bots.");
        ConfigEntry<bool> cfgBotOcclusionCull = BindAdv("3. Bot Culling", "EnableOcclusionCull", true,
            "Treat in-frustum bots whose SkinnedMeshRenderers remain invisible across consecutive scans as occluded and demote IK/Procedural.");
        ConfigEntry<int> cfgOcclusionConfirmScans = BindAdv("3. Bot Culling", "OcclusionConfirmScans", 3,
            "Consecutive invisible scans required before demoting an in-frustum bot (0-frame wakeup when visible).");
        ConfigEntry<string> cfgVisibleExemptionMode = BindAdv("3. Bot Culling", "VisibleExemptionMode", "Strict100Pct",
            new ConfigDescription(
                "Strict100Pct (default) = 100% full solver rate on all visible unoccluded AI in Fidelity; AngularAdaptive = steps foot-IK batch (EnqueueLocalSceneIkPlayer) at 62.5 Hz on sub-pixel far unscoped visible AI while keeping FBBIK & ArmsLate 100% synced.",
                new AcceptableValueList<string>("Strict100Pct", "AngularAdaptive"),
                advTag));
        ConfigEntry<float> cfgUnscopedIkMinPixels = BindAdv("3. Bot Culling", "UnscopedIkMinScreenPixels", 1.0f,
            "Wave 5 P_11 pixel threshold controlling unscoped visible AI 100% bone-solver cutoff (~28.7m at 720p default FOV; scales automatically with resolution and FOV).");
        ConfigEntry<bool> cfgPhysOverlapCache = BindAdv("4. Physics", "EnableOverlapCache", true,
            "Cache ColliderExtrusion and SimpleCharacterController OverlapSphereNonAlloc results over short spatial/temporal windows.");
        ConfigEntry<int> cfgCeOverlapMaxAge = BindAdv("4. Physics", "CeOverlapMaxAgeFrames", 32,
            "Maximum cache age in frames before refreshing ColliderExtrusion overlap neighbours (invalidates early on >28cm movement).");
        ConfigEntry<int> cfgSccOverlapMaxAge = BindAdv("4. Physics", "SccOverlapMaxAgeFrames", 20,
            "Maximum cache age in frames before refreshing SimpleCharacterController overlap neighbours (invalidates early on >12cm movement).");
        ConfigEntry<float> cfgOverlapCacheMaxDist = BindAdv("4. Physics", "OverlapCacheMaxMoveDist", 0.18f,
            "Maximum movement distance (meters) from cached SimpleCC overlap origin before invalidating.");
        ConfigEntry<float> cfgCeOverlapMaxDist = BindAdv("4. Physics", "CeOverlapCacheMaxMoveDist", 0.28f,
            "Maximum movement distance (meters) from cached ColliderExtrusion overlap origin before invalidating.");
        ConfigEntry<bool> cfgCameraSafePos = BindAdv("4. Physics", "CameraSafePosEnabled", true,
            "Cache CameraState.CalculateSafePosition swept-sphere ColliderExtrusion.RefreshNeighbours overlap checks via conservative triangle-inequality bounds.");
        ConfigEntry<bool> cfgPhysRaycastCache = BindAdv("4. Physics", "EnableRaycastCache", true,
            "Install native x64 GroundCollisionRaycast cache with slope-guarded XZ/Y split tolerance.");
        ConfigEntry<bool> cfgGroundRayTierAware = BindAdv("4. Physics", "GroundRaycastTierAwareEnabled", true,
            "Use per-MovementContext cache and tier-aware AI flat tolerances (up to 1.0m occluded, 0.45m >8m non-combat) while keeping 0.22m/24f for LocalPlayer and strict slope guards.");
        ConfigEntry<int> cfgRaycastCacheMaxAge = BindAdv("4. Physics", "GroundRayFlatMaxAgeFrames", 24,
            "Maximum cache age in frames on flat ground (normal.y >= 0.95) for GroundCollisionRaycast; slopes stay capped at 8 frames.");
        ConfigEntry<float> cfgGroundFlatMaxXzDist = BindAdv("4. Physics", "GroundRaycastFlatMaxXzDist", 0.22f,
            "Maximum XZ drift (meters) on dead-flat ground (normal.y >= 0.98) for native GroundCollisionRaycast cache.");
        ConfigEntry<bool> cfgSccNativeGround = BindAdv("4. Physics", "EnableSccNativeGroundShortCircuit", true,
            "Install zero-marshaling native x64 short-circuit stub at SimpleCharacterController.Move tail when _isGrounded is already true.");
        ConfigEntry<bool> cfgSccGroundCache = BindAdv("4. Physics", "EnableSccGroundRaycastCache", true,
            "Cache (! _isGrounded) tail raycasts in native C with split XZ (12cm) + Y (2cm) tolerance and micro-stationary negative guard.");
        ConfigEntry<bool> cfgBotCastNative = BindAdv("4. Physics", "EnableBotCastNativeRayCache", true,
            "Install zero-marshaling native x64 raycast cache inside BotMover.CastFromPos (zero managed transitions).");
        ConfigEntry<int> cfgBotCastMaxAge = BindAdv("4. Physics", "BotCastMaxAgeFrames", 24,
            "Maximum cache age in frames for native BotMover.CastFromPos ground raycast cache.");
        ConfigEntry<float> cfgBotCastMaxXzDist = BindAdv("4. Physics", "BotCastMaxXzDist", 0.25f,
            "Maximum XZ drift (meters) for native BotMover.CastFromPos ground raycast cache.");
        ConfigEntry<bool> cfgOverlapLnNative = BindAdv("4. Physics", "EnableOverlapLnNativeCache", true,
            "Install zero-marshaling native x64 spatial+direction cache on FirearmController.OverlapLn (LocalPlayer clear-only <=1.5cm/1.6deg/3f, AI <=8cm/5.7deg/12f).");
        ConfigEntry<int> cfgOverlapLnLocalMaxAge = BindAdv("4. Physics", "OverlapLnLocalMaxAgeFrames", 3,
            "Maximum cache age in frames for LocalPlayer clear-only OverlapLn results.");
        ConfigEntry<int> cfgOverlapLnBotMaxAge = BindAdv("4. Physics", "OverlapLnBotMaxAgeFrames", 24,
            "Maximum cache age in frames for AI bot OverlapLn results.");
        ConfigEntry<bool> cfgAudioTickNative = BindAdv("5. AI & World Loop", "EnableAudioTickNativeOpt", true,
            "Install native x64 BetterSource.ManualUpdate budgeter (idle skip, 100% fades/stops, 1/8 culled, 1/2 active).");
        ConfigEntry<bool> cfgAudioActiveHalfRate = BindAdv("5. AI & World Loop", "AudioTickActiveHalfRate", true,
            "Stagger non-fading active BetterSource.ManualUpdate calls at 1/2 frame rate (~55-80 Hz).");
        ConfigEntry<bool> cfgAudioPosCache = BindAdv("5. AI & World Loop", "EnableAudioSourcePosCache", true,
            "Wave 3B.3: Install native x64 cache on AudioSourceCullingHandler.GetPosition eliminating mid-frame Transform::SyncPositionJobWait stalls.");
        ConfigEntry<int> cfgAudioPosMaxAge = BindAdv("5. AI & World Loop", "AudioSourcePosCacheMaxAgeFrames", 16,
            "Maximum cache age in frames (staggered across sources) before refreshing AudioSource positions.");
        ConfigEntry<bool> cfgCullingFenceOpt = BindAdv("2. RenderStack", "EnablePerfectCullingFenceElision", true,
            "Elide redundant x86-64 TSO lock-or-rsp fences inside PerfectCullingCrossSceneGroup.UpdateSwitchQueuesMT.");
        ConfigEntry<bool> cfgUnityLightCount = BindAdv("2. RenderStack", "EnableUnityLightCountOpt", true,
            "Replace O(N) m_AllLights walk in LightManager::PrepareLightCulling with O(1) active light count.");
        ConfigEntry<bool> cfgUnityLightCull = BindAdv("2. RenderStack", "EnableUnityLightCullOpt", true,
            "Accelerate UnityEngine CullLights via pure-leaf GetLightmappingMode and cacheline-0 cullingMask/intensity checks.");
        ConfigEntry<bool> cfgUnityLightBakeMode = BindAdv("2. RenderStack", "UnityLightBakeModeFastPath", true,
            "Replace 3-level GetLightmappingMode chain with zero-frame 46B leaf fast-path.");
        ConfigEntry<bool> cfgUnityLightCullLoop = BindAdv("2. RenderStack", "UnityLightCullFastLoop", true,
            "Check light cullingMask and intensity in cacheline-0 before cold CL1/CL2 reads in CullLights.");
        ConfigEntry<bool> cfgUnityCullLod = BindAdv("2. RenderStack", "EnableUnityCullLodOpt", true,
            "Accelerate LODGroupManager::CalculateLODJob, CullScene::FilterRenderers, and CullScene::FrustumCull12Planes with AVX2 and software prefetch.");
        ConfigEntry<bool> cfgUnityLodCalcJob = BindAdv("2. RenderStack", "UnityLodCalcJobFastPath", true,
            "Enable AVX2 8-wide distance and software-prefetched LODGroupManager::CalculateLODJob.");
        ConfigEntry<bool> cfgUnityCullFilter = BindAdv("2. RenderStack", "UnityCullFilterFastPath", true,
            "Enable software-prefetched CullScene::FilterRenderers.");
        ConfigEntry<bool> cfgUnityFrustumCull = BindAdv("2. RenderStack", "UnityFrustumCullFastPath", true,
            "Enable AVX2 12-plane hoisted CullScene::FrustumCull12Planes.");
        ConfigEntry<bool> cfgUnityHotpath = BindAdv("2. RenderStack", "EnableUnityHotpathOpt", true,
            "Enable zero-trampoline in-place UnityPlayer.dll hotpath rewrites (BuildVisibleNodes dedup, CheckEntityIdVersion leaf, Transform::IsDirty leaf, Playable::CreateFrameData leaf) and worker spin tuning.");
        ConfigEntry<bool> cfgUnityVisNodesDedup = BindAdv("2. RenderStack", "UnityVisNodesDedupFastPath", true,
            "Skip duplicate shadow-flag and AreAllMaterialsReady checks in MeshRenderer::BuildVisibleNodes.");
        ConfigEntry<string> cfgUnityVisNodesPrefetchMode = BindAdv("2. RenderStack", "UnityVisNodesPrefetchMode", "Auto",
            "Wave 5 topology auto-calibration (Auto / On / Off): Auto disables two-stage lookahead prefetch on >=64 MB 3D V-Cache CPUs and enables on standard L3 caches.");
        ConfigEntry<bool> cfgUnityEntityIdCheck = BindAdv("2. RenderStack", "UnityEntityIdCheckFastPath", true,
            "Zero-stack pure-leaf fast path for UnityEngine CheckEntityIdVersion.");
        ConfigEntry<bool> cfgUnityTransformDirty = BindAdv("2. RenderStack", "UnityTransformDirtyFastPath", true,
            "Zero-stack leaf fast path for UnityEngine Transform::IsDirty when clean.");
        ConfigEntry<bool> cfgUnityPlayableCreateFd = BindAdv("2. RenderStack", "UnityPlayableCreateFdFastPath", true,
            "Zero-stack, zero-frame leaf rewrite of Playable::CreateFrameData with GetPlayState inlined.");
        ConfigEntry<bool> cfgUnityJobSpin = BindAdv("2. RenderStack", "UnityJobSpinFastPath", true,
            "Increase JobQueue::ProcessJobs worker spin threshold before WaitOnAddress sleep to reduce thread wakeups.");
        ConfigEntry<int> cfgUnityJobSpinCount = BindAdv("2. RenderStack", "UnityJobSpinCount", 0,
            "Worker spin iterations (0 = Auto hardware topology calibration -> 10 if ActiveWorkers > LogicalCores else 20; 10..127 manual override).");
        ConfigEntry<bool> cfgBotsControllerOpt = BindAdv("5. AI & World Loop", "EnableBotsControllerOpt", true,
            "Eliminate 6 per-frame Action allocations in BotsController.UpdateByUnity and stagger BotGroupHostility sweeps.");
        ConfigEntry<int> cfgHostilityStride = BindAdv("5. AI & World Loop", "BotGroupHostilityStrideFrames", 4,
            "Legacy frame stride fallback for background BotGroupHostility sweeps when dirty gate is disabled.");
        ConfigEntry<bool> cfgHostilityDeLinq = BindAdv("5. AI & World Loop", "BotGroupHostilityDeLinq", true,
            "Wave 6 (P3): Replace Enumerable.Contains<BotOwner> inside BotGroupHostility.UpdateHostilityStatusForAllPlayers with direct native List<T> scan.");
        ConfigEntry<bool> cfgHostilityDirtyGate = BindAdv("5. AI & World Loop", "BotGroupHostilityDirtyGate", true,
            "Wave 6 (P3): Wake BotGroupHostility immediately (0-frame) on player/group/enemy/rule changes and relax clean background polling.");
        ConfigEntry<int> cfgHostilityFallbackMs = BindAdv("5. AI & World Loop", "BotGroupHostilityFallbackMs", 333,
            "Wave 6 (P3): Passive background re-evaluation interval (ms) when dirty gate is enabled and state is clean.");
        ConfigEntry<bool> cfgPhysSimOpt = BindAdv("4. Physics", "EnablePhysicsSimOpt", true,
            "Wave 6 (P0): Wall-clock Hz cap and dormant all-sleeping early-out for PhysicsExtensions+Simulation.Update (exempts vehicles, airdrops, tripwires, broken doors, grenades, and fresh near-camera death ragdolls during fall).");
        ConfigEntry<int> cfgPhysSimTargetHz = BindAdv("4. Physics", "PhysicsSimTargetHz", 55,
            "Wave 6 (P0): Target simulation Hz for settled/distant cosmetic rigidbodies after the fresh-fall grace window (0 = uncapped).");
        ConfigEntry<int> cfgPhysSimPriorityHz = BindAdv("4. Physics", "PhysicsSimPriorityTargetHz", 65,
            "Wave 7A: High-priority simulation Hz cap for active grenades, near-camera vehicles (<=45m), and non-cosmetic exempt rigidbodies (0 = uncapped; 65 Hz stays above Unity's 50 Hz physics tick while capping 100-160 Hz storms).");
        ConfigEntry<bool> cfgPhysSimSleepSkip = BindAdv("4. Physics", "PhysicsSimSleepSkip", true,
            "Wave 6 (P0): Elide full-scene Physics.Simulate when all tracked cosmetic rigidbodies are sleeping.");
        ConfigEntry<int> cfgPhysSimFreshGraceMs = BindAdv("4. Physics", "PhysicsSimFreshGraceMs", 650,
            "Wave 6 (P0): Duration (ms) after spawn during which near-player (<18m) cosmetic rigidbodies (death ragdolls) run at 100% uncapped full frame rate.");
        ConfigEntry<bool> cfgArmorLogOpt = BindAdv("5. AI & World Loop", "SuppressArmorBlockedLog", true,
            "Wave 6 (Item D): Bypass only the single unconditional '>>> Shot blocked by armor piece' Debug.Log call site inside ArmorComponent.SetPenetrationStatus.");
        ConfigEntry<bool> cfgMgBeltOpt = BindAdv("2. RenderStack", "EnableMgBeltOpt", true,
            "Gate off-screen, distant, and idle stationary weapon MgBelt.LateUpdate spline/transform updates.");
        ConfigEntry<float> cfgMgBeltMaxDist = BindAdv("2. RenderStack", "MgBeltMaxDistMeters", 0.0f,
            "Maximum distance from camera before visible active MgBelts suspend physics (0 = AutoPixel P_11 scaling ~45m at 720p 1x; >0 manual meters).");
        ConfigEntry<bool> cfgBotLateTick = BindAdv("5. AI & World Loop", "EnableBotLateTickNativeOpt", true,
            "Install zero-marshaling native x64 gates skipping occluded AI WeaponOverlapping, striding >8m visible WOV, and time-slicing AI TriggerSearcher.");
        ConfigEntry<bool> cfgSkipCombatWov = BindAdv("5. AI & World Loop", "SkipCombatWeaponOverlap", true,
            "Skip WeaponOverlapping barrel-retraction animation for occluded AI bots even while in combat.");
        ConfigEntry<bool> cfgStrideVisibleWov = BindAdv("5. AI & World Loop", "StrideVisibleWeaponOverlap", true,
            "Time-slice visible >8m AI WeaponOverlapping at 1/4 round-robin (25 Hz at 100 FPS).");
        ConfigEntry<bool> cfgTrigBudget = BindAdv("5. AI & World Loop", "EnableTriggerSearcherBudget", true,
            "Time-slice AI UpdateTriggerColliderSearcher natively (25 Hz visible/combat AI, 6.25 Hz occluded patrol AI).");
        ConfigEntry<bool> cfgTrigLocalHalfRate = BindAdv("5. AI & World Loop", "TrigLocalHalfRate", true,
            "Run local player UpdateTriggerColliderSearcher at half frame rate (50-60 Hz) for multi-meter trigger zones.");
        ConfigEntry<int> cfgTrigLocalStaticMaxAge = BindAdv("5. AI & World Loop", "TrigLocalStaticMaxAge", 6,
            "While the local player is completely still (<=2cm moved, <=0.3deg turned, stance unchanged) re-run the interaction search only every N frames; 0 disables the static gate.");
        ConfigEntry<int> cfgTrigAiStaticMaxAge = BindAdv("5. AI & World Loop", "TrigAiStaticMaxAge", 32,
            "While an AI bot is stationary (<=4cm moved) re-run UpdateTriggerColliderSearcher only every N frames and stride visible >8m patrol AI at 1/8; 0 disables.");
        ConfigEntry<bool> cfgMotionBudget = BindAdv("5. AI & World Loop", "EnableMotionBudget", true,
            "Losslessly accumulate and time-slice MovementContext.DirectApplyMotion for occluded >8m AI bots (25 Hz patrol / 50 Hz combat).");
        ConfigEntry<bool> cfgMotionSkipCombat = BindAdv("5. AI & World Loop", "MotionSkipOccludedCombat", true,
            "Allow 1/2 (50 Hz) motion-accumulating striding for occluded >8m AI bots in combat.");
        ConfigEntry<bool> cfgVisualPassBudget = BindAdv("5. AI & World Loop", "EnableVisualPassBudget", true,
            "Time-slice Player.VisualPass (incl. LocalSceneIk enqueue) natively at 25 Hz for occluded non-combat >8m AI bots.");
        ConfigEntry<bool> cfgIkBatchBudget = BindAdv("5. AI & World Loop", "EnableIkBatchBudget", true,
            "Distance-tier visible AI EnqueueLocalSceneIkPlayer natively (<=12m 100%, 12-30m 50%, >30m 25%, occluded skip).");
        ConfigEntry<bool> cfgFbbikBudget = BindAdv("5. AI & World Loop", "EnableFbbikBudget", true,
            "Distance-tier visible AI FBBIKUpdate natively (<=12m 100%, 12-30m 50%, >30m 25%, occluded skip).");
        ConfigEntry<bool> cfgLimitMotionBudget = BindAdv("5. AI & World Loop", "EnableLimitMotionBudget", true,
            "Stride MovementContext.LimitMotionXZ penetration checks for occluded and stationary AI while preserving exact Velocity and 100% full-rate checks for all visible moving & prone AI.");
        ConfigEntry<bool> cfgArmsLateBudget = BindAdv("5. AI & World Loop", "EnableArmsLateBudget", true,
            "Stride Player.ArmsLateUpdate natively for occluded AI (1/8 patrol, 1/4 combat) and Animator-locked Balanced60Hz AI while keeping LocalPlayer and visible Fidelity AI 100%.");
        ConfigEntry<bool> cfgBoundedCombat = BindAdv("5. AI & World Loop", "BoundedCombatCadence", true,
            "Cap >=15m and >=30m combat AI animation/IK/arms/motion cadence while keeping <15m CQB at 100% full rate.");
        ConfigEntry<bool> cfgCoverPairOpt = BindAdv("5. AI & World Loop", "EnableCombatCoverPairOpt", true,
            "Enable Wave 2B.3 CoverFindGraphSearchData.GetCover burst de-spiker and E-core DOD BotsPairData.UpdateDist pool.");
        ConfigEntry<bool> cfgCoverBurst = BindAdv("5. AI & World Loop", "CoverBurstDeSpiker", true,
            "De-spike synchronized multi-bot CoverFindGraphSearchData.GetCover storms beyond CoverMaxSearchesPerFrame (preserving <8m CQB 100%).");
        ConfigEntry<int> cfgCoverMaxPerFrame = BindAdv("5. AI & World Loop", "CoverMaxSearchesPerFrame", 12,
            "Safety ceiling on uncached synchronous CoverFindGraphSearchData.GetCover searches per frame (microsecond budget governs normal burst deferral).");
        ConfigEntry<int> cfgCoverFrameBudgetUs = BindAdv("5. AI & World Loop", "CoverFrameBudgetUs", 250,
            "Wave 5 QPC microsecond frame budget for uncached CoverFindGraphSearchData.GetCover burst searches (always admits >=1/frame; preserves <8m CQB 100%).");
        ConfigEntry<bool> cfgEcorePair = BindAdv("5. AI & World Loop", "EcorePairwiseDistPool", false,
            new ConfigDescription(
                "Offload BotsPairData.UpdateDist O(N^2) pairwise math onto a dedicated E-core .NET 10 DOD worker thread (pruned off by default after Wave 2B LOO: 0 pair hits / 0.00 ms gain).",
                null, advHidden));
        ConfigEntry<bool> cfgVisionAsyncBatch = BindAdv("5. AI & World Loop", "EnableVisionAsyncBatch", false,
            new ConfigDescription(
                "Use zero-wait persistent RaycastCommand.ScheduleBatch to verify >=15m unobstructed AI vision rays on worker threads (pruned off by default after Wave 2B LOO: 0 unobstructed >=15m enqueues).",
                null, advHidden));
        ConfigEntry<bool> cfgPhysSyncCoalesce = BindAdv("4. Physics", "EnablePhysicsSyncCoalescer", true,
            "Coalesce redundant intra-frame implicit PhysX SyncTransforms bursts into 3 deterministic phase boundaries plus 0-frame pre-shot ballistics guard.");
        ConfigEntry<bool> cfgElideAiArmsSync = BindAdv("4. Physics", "ElideAiArmsSyncTransforms", false,
            new ConfigDescription(
                "Elide redundant PhysicsExtensions.Simulation.SyncTransforms calls inside AI Player.ArmsLateUpdate (pruned off by default after Wave 2A LOO: AI never enters sync path).",
                null, advHidden));
        ConfigEntry<int> cfgLocalArmsSyncStride = BindAdv("4. Physics", "LocalArmsSyncStride", 0,
            "Wave 5: LocalPlayer ArmsLateUpdate Simulation.SyncTransforms cadence (0 = AutoEpoch: sync at most once per FixedUpdate physics tick + 0-frame PreShotSyncGuard; 1..8 = manual frame stride).");
        ConfigEntry<int> cfgMaxShotSyncsPerFrame = BindAdv("4. Physics", "MaxShotSyncsPerFrame", 1,
            new ConfigDescription(
                "Wave 7A: Maximum pre-shot Physics.SyncTransforms barriers permitted per frame during gunfire bursts (1..4).",
                new AcceptableValueRange<int>(1, 4), advTag));
        ConfigEntry<bool> cfgIdleModHooks = BindAdv("5. AI & World Loop", "EnableIdleModHookCoalescer", true,
            "Wave 3B.1: Suppress idle in-raid SPTushonka.Debugging NoclipCommand.LateUpdatePatch detours with 0-frame noclip wakeup.");
        ConfigEntry<bool> cfgSuppressDebugNoclip = BindAdv("5. AI & World Loop", "SuppressIdleDebugNoclip", true,
            "Suspend SPTushonka.Debugging NoclipCommand.LateUpdatePatch Harmony detour while Noclip is disabled (noclip toggle wakes immediately).");
        ConfigEntry<bool> cfgSuppressOrphanedDetours = BindAdv("5. AI & World Loop", "SuppressOrphanedHarmonyDetours", false,
            "Suspend 0-patch orphaned HarmonyX IL2CPP native detours automatically when unpatched or disabled (opt-in; disabled by default for dynamic-patching mod compatibility).");
        ConfigEntry<bool> cfgBotHearingPath = BindAdv("5. AI & World Loop", "EnableBotHearingPathOpt", true,
            "Deduplicate gunshot BotHearingSensor path searches per BotsGroup, cache CheckOnDestinationsPrev across groups, and cap synchronous NavMesh calls per frame.");
        ConfigEntry<int> cfgHearingMaxPaths = BindAdv("5. AI & World Loop", "BotHearingMaxPathsPerFrame", 12,
            "Safety ceiling on uncached synchronous CheckOnDestinationsPrev NavMesh path queries permitted per frame.");
        ConfigEntry<int> cfgHearingFrameBudgetUs = BindAdv("5. AI & World Loop", "BotHearingFrameBudgetUs", 250,
            "Wave 5 microsecond frame budget for uncached CheckOnDestinationsPrev NavMesh queries (always admits >=1/frame).");
        ConfigEntry<bool> cfgCycleMeter = Config.Bind("6. Diagnostics", "EnableCycleMeter", true,
            new ConfigDescription(
                "Measure per-frame MainThread On-CPU cycles via QueryThreadCycleTime (immune to OS/Defender preemptions and PresentWait).",
                null, advTag));
        ConfigEntry<float> cfgShadowVerifyRate = Config.Bind("6. Diagnostics", "ShadowVerifyRate", 0.0f,
            new ConfigDescription(
                "Diagnostic sampler rate (0.0 = OFF, 0.0..1.0) cross-checking GroundRaycast/BotCast/OverlapCache hits against live PhysX.",
                null, advTag));

        ConfigEntry<bool> cfgFps3LowFix = Config.Bind("7. Bonus & Misc", "FixFps3OnePercentLow", true,
            new ConfigDescription(
                "Optional bonus feature: fix console 'fps 3' 1% Low FPS counter (stuck at 0 in vanilla EFT 1.3.5) via a zero-alloc QPC sliding window without allocating the legacy graph Texture2D. Set false to unpatch completely with zero overhead.",
                null,
                new ConfigurationManagerAttributes { Order = 30 }));
        ConfigEntry<string> cfgFps3LowMode = Config.Bind("7. Bonus & Misc", "Fps3LowCalculationMode", "Percentile",
            new ConfigDescription(
                "1% Low calculation mode for 'fps 3': Percentile = 99th-percentile frametime cutoff (RTSS/FrameView standard; ignores <1% isolated micro-hitches); TailAverage = CVaR 0.99 mean of the slowest 1% frames (strict hitch detector).",
                new AcceptableValueList<string>("Percentile", "TailAverage"),
                new ConfigurationManagerAttributes { Order = 25 }));
        ConfigEntry<float> cfgFps3LowWindowSec = Config.Bind("7. Bonus & Misc", "Fps3LowWindowSeconds", 5.0f,
            new ConfigDescription(
                "Sliding time window (seconds) for the console 'fps 3' 1% Low FPS readout.",
                new AcceptableValueRange<float>(1.0f, 60.0f),
                new ConfigurationManagerAttributes { Order = 24 }));
        ConfigEntry<float> cfgFps3LowIgnoreHitchSec = BindAdv("7. Bonus & Misc", "Fps3LowIgnoreHitchSec", 2.0f,
            new ConfigDescription(
                "Skip single-frame stalls longer than this threshold (seconds) so loading/Alt-Tab freezes do not pollute the 'fps 3' 1% Low window.",
                new AcceptableValueRange<float>(0.25f, 10.0f),
                advTag));
        ConfigEntry<float> cfgFps3LowUpdateIntervalSec = BindAdv("7. Bonus & Misc", "Fps3LowUpdateIntervalSec", 0.5f,
            new ConfigDescription(
                "Minimum recompute interval (seconds) for the console 'fps 3' 1% Low FPS readout.",
                new AcceptableValueRange<float>(0.1f, 2.0f),
                advTag));
        ConfigEntry<bool> cfgAiFriendlyFireGuard = Config.Bind("7. Bonus & Misc", "EnableAiFriendlyFireGuard", false,
            new ConfigDescription(
                "Optional bonus feature (disabled by default): native x64 AI barrel/capsule friendly-fire guard and ShootData.CheckFriendlyFire linecast cache. Set false (default) for zero hooks installed and zero runtime overhead.",
                null,
                new ConfigurationManagerAttributes { Order = 10 }));
        ConfigEntry<int> cfgBotCombatFfMaxAge = BindAdv("7. Bonus & Misc", "BotCombatFfMaxAgeFrames", 2,
            new ConfigDescription(
                "Maximum cache age in frames for blocked (hold-fire) ShootData.CheckFriendlyFire hits when EnableAiFriendlyFireGuard is enabled; clear-to-shoot results are never cached across frames.",
                new AcceptableValueRange<int>(0, 16),
                advTag));

        static int ParseCpuPolicy(string s) => s switch
        {
            "PCoresOnly" => 1,
            "PCoresPlus4E" => 2,
            "AllUnpinned" => 3,
            "SingleCcd" => 4,
            _ => 0
        };
        CpuAffinityOpt.Initialize(cfgCpuAffinity.Value);
        CpuAffinityOpt.Policy = ParseCpuPolicy(cfgCpuPolicy.Value);
        cfgCpuAffinity.SettingChanged += (_, _) => CpuAffinityOpt.Enabled = cfgCpuAffinity.Value;
        cfgCpuPolicy.SettingChanged += (_, _) => CpuAffinityOpt.Policy = ParseCpuPolicy(cfgCpuPolicy.Value);
        if (cfgJobWorkerCount.Value > 0)
        {
            CpuAffinityOpt.JobWorkerCount = cfgJobWorkerCount.Value;
        }
        cfgJobWorkerCount.SettingChanged += (_, _) => CpuAffinityOpt.JobWorkerCount = cfgJobWorkerCount.Value;
        GlobalReflectionOpt.Initialize(cfgGlobalReflection.Value, cfgReflectionDelaySec.Value);
        BotAnimCullOpt.Initialize(
            cfgBotCull.Value,
            cfgFarCullCompletely.Value,
            cfgBotOcclusionCull.Value,
            cfgOcclusionConfirmScans.Value,
            cfgVisibleExemptionMode.Value,
            cfgUnscopedIkMinPixels.Value,
            cfgPreset.Value,
            cfgVisibleAiTargetHz.Value,
            cfgVisibleAiFullRateMeters.Value);

        bool updatingPreset = false;
        cfgPreset.SettingChanged += (_, _) =>
        {
            if (updatingPreset) return;
            updatingPreset = true;
            try
            {
                BotAnimCullOpt.ApplyPreset(cfgPreset.Value, cfgVisibleAiTargetHz.Value, cfgVisibleAiFullRateMeters.Value);
                cfgVisibleAiTargetHz.Value = BotAnimCullOpt.VisibleAiTargetHz;
                cfgVisibleAiFullRateMeters.Value = BotAnimCullOpt.VisibleAiFullRateMeters;
            }
            finally { updatingPreset = false; }
        };
        void OnVisibleCapSettingChanged(object sender, EventArgs args)
        {
            if (updatingPreset) return;
            if (string.Equals(cfgPreset.Value, "EngineAndPhysicsOnly", StringComparison.OrdinalIgnoreCase)) return;
            updatingPreset = true;
            try
            {
                int hz = cfgVisibleAiTargetHz.Value;
                float m = cfgVisibleAiFullRateMeters.Value;
                string inferred = hz <= 0
                    ? "Fidelity"
                    : (hz == 60 && MathF.Abs(m - 18.0f) < 0.05f ? "Balanced60Hz" : "Custom");
                cfgPreset.Value = inferred;
                BotAnimCullOpt.ApplyPreset(inferred, hz, m);
            }
            finally { updatingPreset = false; }
        }
        cfgVisibleAiTargetHz.SettingChanged += OnVisibleCapSettingChanged;
        cfgVisibleAiFullRateMeters.SettingChanged += OnVisibleCapSettingChanged;
        cfgVisibleExemptionMode.SettingChanged += (_, _) =>
            BotAnimCullOpt.VisibleExemptionMode = string.Equals(cfgVisibleExemptionMode.Value, "AngularAdaptive", StringComparison.OrdinalIgnoreCase) ? 1 : 0;
        cfgUnscopedIkMinPixels.SettingChanged += (_, _) =>
            BotAnimCullOpt.UnscopedIkMinPixels = cfgUnscopedIkMinPixels.Value;
        BotAnimCullOpt.AnimStrideEnabled = cfgBotPlayableStride.Value;
        UnityAnimFilterOpt.Initialize(cfgUnityAnimFilter.Value, cfgUnityAnimFilterArms.Value, cfgUnityAnimMidMask.Value, cfgUnityAnimFarMask.Value);
        cfgUnityAnimFilter.SettingChanged += (_, _) => UnityAnimFilterOpt.Instance.Enabled = cfgUnityAnimFilter.Value;
        cfgUnityAnimFilterArms.SettingChanged += (_, _) => UnityAnimFilterOpt.Instance.FilterAiArms = cfgUnityAnimFilterArms.Value;
        HideoutLeakFix.Initialize(cfgHideoutFix.Value);
        RenderStackPassOpt.Initialize(cfgRenderStackPass.Value, cfgSkipEmptyDistortion.Value, cfgCameraLayerHygiene.Value, cfgSkipIdleScopeOverlay.Value, cfgCullDistantCollimators.Value);
        cfgCameraLayerHygiene.SettingChanged += (_, _) => RenderStackPassOpt.CameraLayerHygiene = cfgCameraLayerHygiene.Value;
        CorpseShadowOpt.Initialize(cfgCorpseShadowOpt.Value, cfgCorpseShadowMaxMeters.Value, cfgCorpseSmallPartMaxM.Value);
        cfgCorpseShadowOpt.SettingChanged += (_, _) => CorpseShadowOpt.Enabled = cfgCorpseShadowOpt.Value;
        cfgCorpseShadowMaxMeters.SettingChanged += (_, _) => CorpseShadowOpt.MaxMeters = cfgCorpseShadowMaxMeters.Value;
        cfgCorpseSmallPartMaxM.SettingChanged += (_, _) => CorpseShadowOpt.SmallPartMaxMeters = cfgCorpseSmallPartMaxM.Value;
        MgBeltOpt.Initialize(cfgMgBeltOpt.Value, cfgMgBeltMaxDist.Value);
        PhysicsOverlapCacheOpt.Initialize(cfgPhysOverlapCache.Value, cfgCeOverlapMaxAge.Value, cfgSccOverlapMaxAge.Value, cfgOverlapCacheMaxDist.Value, cfgCeOverlapMaxDist.Value, cfgCameraSafePos.Value);
        PhysicsRaycastCacheOpt.Initialize(cfgPhysRaycastCache.Value, cfgRaycastCacheMaxAge.Value, cfgGroundFlatMaxXzDist.Value, cfgGroundRayTierAware.Value);
        SimpleCcNativeGroundOpt.Initialize(cfgSccNativeGround.Value, cfgSccGroundCache.Value);
        BotCastNativeOpt.Initialize(cfgBotCastNative.Value, cfgBotCastMaxAge.Value, cfgBotCastMaxXzDist.Value);
        BotCombatRayNativeOpt.Initialize(cfgAiFriendlyFireGuard.Value, cfgBotCombatFfMaxAge.Value);
        cfgAiFriendlyFireGuard.SettingChanged += (_, _) => BotCombatRayNativeOpt.Instance.Enabled = cfgAiFriendlyFireGuard.Value;
        cfgBotCombatFfMaxAge.SettingChanged += (_, _) => BotCombatRayNativeOpt.Instance.MaxAgeFrames = cfgBotCombatFfMaxAge.Value;
        OverlapLnNativeOpt.Initialize(cfgOverlapLnNative.Value, cfgOverlapLnLocalMaxAge.Value, cfgOverlapLnBotMaxAge.Value);
        AudioTickNativeOpt.Initialize(cfgAudioTickNative.Value, cfgAudioActiveHalfRate.Value);
        AudioSourceCullNativeOpt.Initialize(cfgAudioPosCache.Value, cfgAudioPosMaxAge.Value);
        PerfectCullingFenceOpt.Initialize(cfgCullingFenceOpt.Value);
        UnityLightCountOpt.Initialize(cfgUnityLightCount.Value);
        UnityJobQueueFenceOpt.Initialize(cfgUnityJobFence.Value);
        UnityTransformDispatchOpt.Initialize(cfgUnityTransformDispatch.Value);
        UnityRendererDirtyScanOpt.Initialize(cfgUnityRendererDirtyScan.Value);
        UnityLightCullOpt.Initialize(cfgUnityLightCull.Value, cfgUnityLightBakeMode.Value, cfgUnityLightCullLoop.Value);
        UnityCullLodOpt.Initialize(cfgUnityCullLod.Value, cfgUnityLodCalcJob.Value, cfgUnityCullFilter.Value, cfgUnityFrustumCull.Value);
        UnityHotpathOpt.Initialize(cfgUnityHotpath.Value, cfgUnityVisNodesDedup.Value, cfgUnityEntityIdCheck.Value, cfgUnityTransformDirty.Value, cfgUnityPlayableCreateFd.Value, cfgUnityJobSpin.Value, cfgUnityJobSpinCount.Value, cfgUnityVisNodesPrefetchMode.Value);
        BotsControllerOpt.Initialize(cfgBotsControllerOpt.Value, cfgHostilityStride.Value, cfgHostilityDeLinq.Value, cfgHostilityDirtyGate.Value, cfgHostilityFallbackMs.Value);
        PhysicsSimOpt.Initialize(cfgPhysSimOpt.Value, cfgPhysSimTargetHz.Value, cfgPhysSimSleepSkip.Value, cfgPhysSimFreshGraceMs.Value, cfgDeathRagdollTargetHz.Value, cfgPhysSimPriorityHz.Value);
        cfgPhysSimOpt.SettingChanged += (_, _) => PhysicsSimOpt.Enabled = cfgPhysSimOpt.Value;
        cfgPhysSimTargetHz.SettingChanged += (_, _) => PhysicsSimOpt.TargetHz = cfgPhysSimTargetHz.Value;
        cfgPhysSimPriorityHz.SettingChanged += (_, _) => PhysicsSimOpt.PriorityTargetHz = cfgPhysSimPriorityHz.Value;
        cfgDeathRagdollTargetHz.SettingChanged += (_, _) => PhysicsSimOpt.FreshNearTargetHz = cfgDeathRagdollTargetHz.Value;
        cfgPhysSimSleepSkip.SettingChanged += (_, _) => PhysicsSimOpt.SleepSkipEnabled = cfgPhysSimSleepSkip.Value;
        cfgPhysSimFreshGraceMs.SettingChanged += (_, _) => PhysicsSimOpt.FreshGraceMs = cfgPhysSimFreshGraceMs.Value;
        ArmorLogOpt.Initialize(cfgArmorLogOpt.Value);
        BotHearingPathOpt.Initialize(cfgBotHearingPath.Value, cfgHearingMaxPaths.Value, cfgHearingFrameBudgetUs.Value);
        cfgBotHearingPath.SettingChanged += (_, _) => BotHearingPathOpt.Enabled = cfgBotHearingPath.Value;
        cfgHearingMaxPaths.SettingChanged += (_, _) => BotHearingPathOpt.MaxPathsPerFrame = cfgHearingMaxPaths.Value;
        cfgHearingFrameBudgetUs.SettingChanged += (_, _) => BotHearingPathOpt.FrameBudgetUs = cfgHearingFrameBudgetUs.Value;
        BotLateTickNativeOpt.Initialize(
            cfgBotLateTick.Value,
            cfgSkipCombatWov.Value,
            cfgStrideVisibleWov.Value,
            cfgTrigBudget.Value,
            cfgMotionBudget.Value,
            cfgMotionSkipCombat.Value,
            cfgVisualPassBudget.Value,
            cfgIkBatchBudget.Value,
            cfgFbbikBudget.Value,
            cfgTrigLocalHalfRate.Value,
            cfgTrigLocalStaticMaxAge.Value,
            cfgTrigAiStaticMaxAge.Value,
            cfgLimitMotionBudget.Value,
            cfgArmsLateBudget.Value,
            cfgBoundedCombat.Value);
        CombatCoverPairOpt.Initialize(cfgCoverPairOpt.Value, cfgCoverBurst.Value, cfgEcorePair.Value, cfgCoverMaxPerFrame.Value, cfgCoverFrameBudgetUs.Value);
        cfgStrideVisibleWov.SettingChanged += (_, _) => BotLateTickNativeOpt.StrideVisibleWov = cfgStrideVisibleWov.Value;
        cfgIkBatchBudget.SettingChanged += (_, _) => BotLateTickNativeOpt.IkBatchBudgetEnabled = cfgIkBatchBudget.Value;
        cfgFbbikBudget.SettingChanged += (_, _) => BotLateTickNativeOpt.FbbikBudgetEnabled = cfgFbbikBudget.Value;
        cfgLimitMotionBudget.SettingChanged += (_, _) => BotLateTickNativeOpt.LimitMotionBudgetEnabled = cfgLimitMotionBudget.Value;
        cfgArmsLateBudget.SettingChanged += (_, _) => BotLateTickNativeOpt.ArmsLateBudgetEnabled = cfgArmsLateBudget.Value;
        VisionAsyncRayBatchOpt.Initialize(cfgVisionAsyncBatch.Value);
        PhysicsSyncCoalescerOpt.Initialize(cfgPhysSyncCoalesce.Value, cfgElideAiArmsSync.Value, cfgLocalArmsSyncStride.Value, cfgMaxShotSyncsPerFrame.Value);
        cfgPhysSyncCoalesce.SettingChanged += (_, _) => PhysicsSyncCoalescerOpt.Enabled = cfgPhysSyncCoalesce.Value;
        cfgMaxShotSyncsPerFrame.SettingChanged += (_, _) => PhysicsSyncCoalescerOpt.MaxShotSyncsPerFrame = cfgMaxShotSyncsPerFrame.Value;
        IdleModHookCoalescerOpt.Initialize(cfgIdleModHooks.Value, false, cfgSuppressDebugNoclip.Value, cfgSuppressOrphanedDetours.Value);
        CycleMeterOpt.Initialize(cfgCycleMeter.Value, cfgShadowVerifyRate.Value);
        FpsCounterLowFixOpt.Initialize(
            cfgFps3LowFix.Value,
            cfgFps3LowMode.Value,
            cfgFps3LowWindowSec.Value,
            cfgFps3LowIgnoreHitchSec.Value,
            cfgFps3LowUpdateIntervalSec.Value);
        cfgFps3LowFix.SettingChanged += (_, _) => FpsCounterLowFixOpt.Enabled = cfgFps3LowFix.Value;
        cfgFps3LowMode.SettingChanged += (_, _) => FpsCounterLowFixOpt.CalculationMode = cfgFps3LowMode.Value;
        cfgFps3LowWindowSec.SettingChanged += (_, _) => FpsCounterLowFixOpt.WindowSeconds = cfgFps3LowWindowSec.Value;
        cfgFps3LowIgnoreHitchSec.SettingChanged += (_, _) => FpsCounterLowFixOpt.IgnoreHitchAboveSeconds = cfgFps3LowIgnoreHitchSec.Value;
        cfgFps3LowUpdateIntervalSec.SettingChanged += (_, _) => FpsCounterLowFixOpt.UpdateIntervalSeconds = cfgFps3LowUpdateIntervalSec.Value;
        BotAnimCullOpt.SyncPresetBypassToModules();

        _registeredModules = new[]
        {
            CpuAffinityOpt.Module,
            GlobalReflectionOpt.Module,
            BotAnimCullOpt.Module,
            UnityAnimFilterOpt.Module,
            HideoutLeakFix.Module,
            RenderStackPassOpt.Module,
            CorpseShadowOpt.Module,
            MgBeltOpt.Module,
            PhysicsOverlapCacheOpt.Module,
            PhysicsRaycastCacheOpt.Module,
            SimpleCcNativeGroundOpt.Module,
            BotCastNativeOpt.Module,
            BotCombatRayNativeOpt.Module,
            OverlapLnNativeOpt.Module,
            AudioTickNativeOpt.Module,
            AudioSourceCullNativeOpt.Module,
            PerfectCullingFenceOpt.Module,
            UnityLightCountOpt.Module,
            UnityJobQueueFenceOpt.Module,
            UnityTransformDispatchOpt.Module,
            UnityRendererDirtyScanOpt.Module,
            UnityLightCullOpt.Module,
            UnityCullLodOpt.Module,
            UnityHotpathOpt.Module,
            BotsControllerOpt.Module,
            PhysicsSimOpt.Module,
            ArmorLogOpt.Module,
            BotHearingPathOpt.Module,
            BotLateTickNativeOpt.Module,
            CombatCoverPairOpt.Module,
            VisionAsyncRayBatchOpt.Module,
            PhysicsSyncCoalescerOpt.Module,
            IdleModHookCoalescerOpt.Module,
            CycleMeterOpt.Module,
            FpsCounterLowFixOpt.Module
        };

        for (int i = 0; i < _registeredModules.Length; i++)
        {
            _registeredModules[i].RegisterMutators(Mutators);
        }

        PerfOptFrameDriver.Initialize(_registeredModules);
        if (cfgVisionAsyncBatch.Value)
        {
            PerfOptFrameDriver.EnsureLateDriverAttached();
        }
        RegisterTelemetry();

        GetPatchCounts(out int activeCount, out int healthyCount, out int nativePatchCount, out int harmonyPatchCount);
        string[] yieldedHooks = Il2CppLookup.GetYieldedSubHookDetails();
        string yieldedStr = yieldedHooks.Length == 0 ? "none" : string.Join("; ", yieldedHooks);
        string[] detectedMods = Il2CppLookup.GetDetectedInteropMods();
        string detectedStr = detectedMods.Length == 0 ? "none" : string.Join("; ", detectedMods);

        Log.LogInfo($"[{ModInfo.Name}] Phase 1 loaded v{ModInfo.DisplayVersion}: Engine & Harmony active; deferring GameAssembly native hooks to post-chainloader frame 1 (Healthy={healthyCount}/{_registeredModules.Length}, Active={activeCount}/{_registeredModules.Length}, AppliedPatches={nativePatchCount + harmonyPatchCount} [Native={nativePatchCount}, Harmony={harmonyPatchCount}], DetectedMods={detectedMods.Length} [{detectedStr}], Yielded={yieldedHooks.Length} [{yieldedStr}], Topology={PerfOptFrameDriver.Topology}, CPU={CpuAffinityOpt.TopologySummary}, OrigMask=0x{CpuAffinityOpt.OriginalMask:X}, CurMask=0x{CpuAffinityOpt.ReadCurrentProcessMask():X}).");
    }

    internal static void OnPostChainloaderHooksReady()
    {
        if (TelemetryBusBridge.IsAvailable)
        {
            for (int i = 0; i < _registeredModules.Length; i++)
            {
                if (_registeredModules[i] is ICodeCaveProvider provider)
                {
                    provider.RegisterCodeCaves();
                }
            }
        }

        GetPatchCounts(out int activeCount, out int healthyCount, out int nativePatchCount, out int harmonyPatchCount);
        string[] yieldedHooks = Il2CppLookup.GetYieldedSubHookDetails();
        string yieldedStr = yieldedHooks.Length == 0 ? "none" : string.Join("; ", yieldedHooks);
        string[] detectedMods = Il2CppLookup.GetDetectedInteropMods();
        string detectedStr = detectedMods.Length == 0 ? "none" : string.Join("; ", detectedMods);

        Log?.LogInfo($"[{ModInfo.Name}] Loaded v{ModInfo.DisplayVersion} (Post-Chainloader Ready: Healthy={healthyCount}/{_registeredModules.Length}, Active={activeCount}/{_registeredModules.Length}, AppliedPatches={nativePatchCount + harmonyPatchCount} [Native={nativePatchCount}, Harmony={harmonyPatchCount}], DetectedMods={detectedMods.Length} [{detectedStr}], Yielded={yieldedHooks.Length} [{yieldedStr}], Topology={PerfOptFrameDriver.Topology}, CPU={CpuAffinityOpt.TopologySummary}, OrigMask=0x{CpuAffinityOpt.OriginalMask:X}, CurMask=0x{CpuAffinityOpt.ReadCurrentProcessMask():X}).");
    }

    internal static void GetPatchCounts(out int activeModules, out int healthyModules, out int nativeHooks, out int harmonyPatches)
    {
        activeModules = 0;
        healthyModules = 0;
        nativeHooks = 0;
        for (int i = 0; i < _registeredModules.Length; i++)
        {
            IPerfOptModule m = _registeredModules[i];
            if (m.IsHealthy) healthyModules++;
            if (m.Enabled) activeModules++;
            nativeHooks += m.ActiveNativeHookCount;
        }
        harmonyPatches = PatchHelper.ActivePatchCount;
    }

    private static void DrawRuntimeStatusPanel(ConfigEntryBase _)
    {
        try
        {
            GetPatchCounts(out int active, out int healthy, out int nativeHooks, out int harmonyPatches);
            int totalPatches = nativeHooks + harmonyPatches;
            string[] detectedMods = Il2CppLookup.GetDetectedInteropMods();
            string detectedStr = detectedMods.Length == 0 ? "none" : string.Join(", ", detectedMods);
            string[] yielded = Il2CppLookup.GetYieldedSubHookDetails();
            string yieldedStr = yielded.Length == 0 ? "none" : string.Join(", ", yielded);
            int workers = 0;
            try { workers = Unity.Jobs.LowLevel.Unsafe.JobsUtility.JobWorkerCount; } catch { }

            string summary =
                $"{ModInfo.Name} v{ModInfo.DisplayVersion} | Topology: {PerfOptFrameDriver.Topology} | Preset: {BotAnimCullOpt.ActivePresetName}\n" +
                $"Modules: {healthy}/{_registeredModules.Length} Healthy ({active} Active) | Applied Patches: {totalPatches} ({nativeHooks} Native x64, {harmonyPatches} Harmony)\n" +
                $"Detected Interop Mods ({detectedMods.Length}): {detectedStr}\n" +
                $"Yielded Sub-Hooks ({yielded.Length}): {yieldedStr}\n" +
                $"CPU: {CpuAffinityOpt.TopologySummary} | Policy: {CpuAffinityOpt.PolicyName} | Mask: 0x{CpuAffinityOpt.ReadCurrentProcessMask():X} | Workers: {workers}";

            UnityEngine.GUILayout.Label(summary);
        }
        catch { }
    }

    /// <summary>
    /// Shuts down the frame driver first, then tears down all modules in reverse registration order
    /// so cross-module hooks restore clean original code before backing buffers are freed.
    /// </summary>
    public override bool Unload()
    {
        PerfOptFrameDriver.Shutdown();
        for (int i = _registeredModules.Length - 1; i >= 0; i--)
        {
            try { _registeredModules[i].Shutdown(); } catch { }
        }
        return base.Unload();
    }

    private static void RegisterTelemetry()
    {
        if (!TelemetryBusBridge.IsAvailable)
        {
            Log?.LogInfo("[SPT_Butter] ODT-Telemetry not present; TelemetryBus integration skipped.");
            return;
        }

        for (int i = 0; i < _registeredModules.Length; i++)
        {
            if (_registeredModules[i] is ICodeCaveProvider provider)
            {
                provider.RegisterCodeCaves();
            }
        }
        TelemetryBusBridge.RegisterSnapshot("perfopt", _ => GetTelemetryState(), ModInfo.Guid);

        TelemetryBusBridge.RegisterMutator(
            "perfopt:",
            "SPT_Butter runtime optimization hot switches",
            Mutators.Get,
            Mutators.Set,
            Mutators.Restore,
            ModInfo.Guid);

        TelemetryBusBridge.RegisterAction(
            "perfopt",
            "set_all",
            args =>
            {
                bool enabled = true;
                if (args != null && args.TryGetValue("enabled", out object val) && val != null)
                {
                    enabled = Convert.ToBoolean(val);
                }
                for (int i = 0; i < _registeredModules.Length; i++)
                {
                    _registeredModules[i].Enabled = enabled;
                }
                return GetTelemetryState();
            },
            ModInfo.Guid,
            "enabled");
    }

    public static object GetTelemetryState()
    {
        int healthy = 0;
        var degraded = new List<string>();
        for (int i = 0; i < _registeredModules.Length; i++)
        {
            IPerfOptModule m = _registeredModules[i];
            if (m.IsHealthy) healthy++;
            else degraded.Add($"{m.Id}: {m.HealthDetail}");
        }

        GetPatchCounts(out int activeCount, out _, out int nativeHookCount, out int harmonyPatchCount);
        string[] yieldedHooks = Il2CppLookup.GetYieldedSubHooks();
        string[] yieldedDetails = Il2CppLookup.GetYieldedSubHookDetails();
        string[] detectedMods = Il2CppLookup.GetDetectedInteropMods();

        return new
        {
            version = ModInfo.DisplayVersion,
            topology = PerfOptFrameDriver.Topology.ToString(),
            is_headless = PerfOptFrameDriver.IsHeadless,
            is_fika_loaded = PerfOptFrameDriver.IsFikaLoaded,
            has_remote_human_peers = PerfOptFrameDriver.HasRemoteHumanPeers,
            detected_interop_mods = detectedMods,
            yielded_sub_hooks = yieldedHooks,
            yielded_sub_hooks_detail = yieldedDetails,
            applied_patches = new
            {
                total = nativeHookCount + harmonyPatchCount,
                native = nativeHookCount,
                harmony = harmonyPatchCount,
                yielded = yieldedHooks.Length,
                active_modules = activeCount
            },
            health = new
            {
                healthy_modules = healthy,
                total_modules = _registeredModules.Length,
                degraded_count = degraded.Count,
                degraded_modules = degraded
            },
            cpu_affinity = CpuAffinityOpt.Module.CaptureSnapshot(),
            global_reflection = GlobalReflectionOpt.Module.CaptureSnapshot(),
            bot_cull = BotAnimCullOpt.Module.CaptureSnapshot(),
            unity_anim_filter = UnityAnimFilterOpt.Module.CaptureSnapshot(),
            hideout_fix = HideoutLeakFix.Module.CaptureSnapshot(),
            render_stack_pass = RenderStackPassOpt.Module.CaptureSnapshot(),
            corpse_shadow_opt = CorpseShadowOpt.Module.CaptureSnapshot(),
            phys_overlap_cache = PhysicsOverlapCacheOpt.Module.CaptureSnapshot(),
            phys_raycast_cache = PhysicsRaycastCacheOpt.Module.CaptureSnapshot(),
            scc_native_ground = SimpleCcNativeGroundOpt.Module.CaptureSnapshot(),
            bot_cast_native = BotCastNativeOpt.Module.CaptureSnapshot(),
            bot_combat_ray_native = BotCombatRayNativeOpt.Module.CaptureSnapshot(),
            overlap_ln_native = OverlapLnNativeOpt.Module.CaptureSnapshot(),
            audio_tick_native = AudioTickNativeOpt.Module.CaptureSnapshot(),
            audio_pos_cache = AudioSourceCullNativeOpt.Module.CaptureSnapshot(),
            perfect_culling_fence = PerfectCullingFenceOpt.Module.CaptureSnapshot(),
            unity_light_count = UnityLightCountOpt.Module.CaptureSnapshot(),
            unity_job_queue_fence = UnityJobQueueFenceOpt.Module.CaptureSnapshot(),
            unity_transform_dispatch = UnityTransformDispatchOpt.Module.CaptureSnapshot(),
            unity_renderer_dirty_scan = UnityRendererDirtyScanOpt.Module.CaptureSnapshot(),
            unity_light_cull = UnityLightCullOpt.Module.CaptureSnapshot(),
            unity_cull_lod = UnityCullLodOpt.Module.CaptureSnapshot(),
            unity_hotpath = UnityHotpathOpt.Module.CaptureSnapshot(),
            bots_controller_opt = BotsControllerOpt.Module.CaptureSnapshot(),
            physics_sim_opt = PhysicsSimOpt.Module.CaptureSnapshot(),
            armor_log_opt = ArmorLogOpt.Module.CaptureSnapshot(),
            bot_hearing_path = BotHearingPathOpt.Module.CaptureSnapshot(),
            mg_belt_opt = MgBeltOpt.Module.CaptureSnapshot(),
            bot_late_tick = BotLateTickNativeOpt.Module.CaptureSnapshot(),
            cover_pair_opt = CombatCoverPairOpt.Module.CaptureSnapshot(),
            vision_async_batch = VisionAsyncRayBatchOpt.Module.CaptureSnapshot(),
            phys_sync_coalescer = PhysicsSyncCoalescerOpt.Module.CaptureSnapshot(),
            idle_mod_hooks = IdleModHookCoalescerOpt.Module.CaptureSnapshot(),
            cycle_meter = CycleMeterOpt.Module.CaptureSnapshot(),
            fps_counter_low_fix = FpsCounterLowFixOpt.Module.CaptureSnapshot()
        };
    }
}
