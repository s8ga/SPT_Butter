using System;
using System.Collections.Generic;
using System.Reflection;
using BepInEx.Unity.IL2CPP;
using Il2CppInterop.Runtime;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 13A / Wave 7B-2: Native zero-ReversePInvoke deduplication, spatial/temporal cache,
/// and per-frame synchronous NavMesh budgeter for firearm-animation-triggered <c>BotHearingSensor</c>
/// -> <c>BotsGroup</c> path storms inside <c>PreLateUpdate</c>.
/// Operates strictly downstream of <c>BotHearingSensor</c>/<c>OnMakingShot</c> for 100% custom AI brain layers &amp; SAIN compatibility.
/// </summary>
internal static unsafe class BotHearingPathOpt
{
    private const float DefaultMaxYDiff = 3.5f;

    private static readonly NativeHookGroup Hooks = new();
    private static readonly NativeHookSlot _hearingSlot = Hooks.AddSlot(
        "BotsGroup.AddPointToSearch+CheckOnDestinationsPrev",
        en => NativeSimd.perfopt_bot_hearing_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_bot_hearing_hook_uninstall,
        resetCacheFn: () => NativeSimd.perfopt_bot_hearing_set_raid_active(0),
        onLateYieldFn: () => _enabled = false,
        customHookCountFn: () => 2,
        caves: new[]
        {
            ("BotHearingAddPointStub", (NativeHookHelper.NativeGetCaveFn)NativeSimd.perfopt_bot_hearing_add_get_cave),
            ("BotHearingCheckPrevStub", (NativeHookHelper.NativeGetCaveFn)NativeSimd.perfopt_bot_hearing_prev_get_cave)
        });

    private static volatile bool _enabled = true;
    private static volatile bool _presetBypass;
    private static bool _sainLoaded;
    private static int _maxPathsPerFrame = 12;
    private static int _frameBudgetUs = 250;

    private static bool EffectiveEnabled => _enabled && !_presetBypass && !_hearingSlot.IsLateYielded;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool Enabled
    {
        get => EffectiveEnabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            SyncGate();
        }
    }

    internal static void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        SyncGate();
    }

    private static void SyncGate()
    {
        bool gate = EffectiveEnabled && PerfOptFrameDriver.IsInRaid;
        _hearingSlot.SetGate(gate);
    }

    public static int MaxPathsPerFrame
    {
        get => _maxPathsPerFrame;
        set
        {
            _maxPathsPerFrame = Math.Clamp(value, 0, 16);
            if (_hearingSlot.IsLocallyInstalled)
            {
                NativeSimd.perfopt_bot_hearing_set_budget(_maxPathsPerFrame, _frameBudgetUs);
            }
        }
    }

    public static int FrameBudgetUs
    {
        get => _frameBudgetUs;
        set
        {
            _frameBudgetUs = Math.Clamp(value, 0, 10000);
            if (_hearingSlot.IsLocallyInstalled)
            {
                NativeSimd.perfopt_bot_hearing_set_budget(_maxPathsPerFrame, _frameBudgetUs);
            }
        }
    }

    public static bool IsHealthy => Hooks.IsHealthy;
    public static string HealthDetail => Hooks.HealthDetail;

    public static void Initialize(bool initialEnabled, int maxPathsPerFrame = 12, int frameBudgetUs = 250)
    {
        _enabled = initialEnabled;
        _maxPathsPerFrame = Math.Clamp(maxPathsPerFrame, 0, 16);
        _frameBudgetUs = Math.Clamp(frameBudgetUs, 0, 10000);
        try
        {
            _sainLoaded = IL2CPPChainloader.Instance.Plugins.ContainsKey("me.sol.sain")
                || IL2CPPChainloader.Instance.Plugins.ContainsKey("SAIN");
        }
        catch
        {
            _sainLoaded = false;
        }
        Hooks.PrepareDeferred();
    }

    internal static void RefreshPostChainloaderInterop()
    {
        _sainLoaded = Il2CppLookup.IsPluginLoaded("me.sol.sain")
            || Il2CppLookup.IsPluginLoaded("SAIN");
        if (_hearingSlot.IsLocallyInstalled)
        {
            NativeSimd.perfopt_bot_hearing_set_sain_loaded(_sainLoaded ? 1 : 0);
        }
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!Hooks.TryBeginDeferredInstall())
        {
            return;
        }

        var errors = new List<string>();
        bool okAdd = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::BotsGroup),
            nameof(global::BotsGroup.AddPointToSearch),
            new[]
            {
                typeof(Vector3),
                typeof(float),
                typeof(EFT.BotOwner),
                typeof(bool),
                typeof(bool)
            },
            "BotsGroup.AddPointToSearch",
            out MethodBase addMethod,
            out _,
            out IntPtr fnAdd,
            out bool addYielded,
            out string addReason,
            errors);

        bool okPrev = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::BotsGroup),
            nameof(global::BotsGroup.CheckOnDestinationsPrev),
            new[] { typeof(Vector3), typeof(global::PlaceForCheck) },
            "BotsGroup.CheckOnDestinationsPrev",
            out MethodBase prevMethod,
            out _,
            out IntPtr fnPrev,
            out bool prevYielded,
            out string prevReason,
            errors);

        if (addYielded || prevYielded)
        {
            _hearingSlot.MarkYielded(addYielded ? addReason : prevReason);
            _enabled = false;
            Hooks.FinalizeInstall(errors);
            return;
        }

        IntPtr klassPlace = Il2CppClassPointerStore<global::PlaceForCheck>.NativeClassPtr;
        if (klassPlace == IntPtr.Zero)
        {
            errors.Add("PlaceForCheck.NativeClassPtr == 0");
        }

        int* offs = stackalloc int[13];
        for (int i = 0; i < 13; i++) offs[i] = -1;

        bool offsOk = okAdd && okPrev && fnAdd != IntPtr.Zero && fnPrev != IntPtr.Zero && klassPlace != IntPtr.Zero;
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::BotsGroup>("<PlacesForCheck>k__BackingField", out offs[0], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<global::PlaceForCheck>>("_items", out offs[1], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<global::PlaceForCheck>>("_size", out offs[2], errors);
        offs[3] = Il2CppLookup.ArrayDataOffset;
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::PlaceForCheck>("BasePoint", out offs[4], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::PlaceForCheck>("Reacheble", out offs[5], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::PlaceForCheck>("_isCome", out offs[6], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::PlaceForCheck>("<Point>k__BackingField", out offs[7], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::PlaceForCheck>("ConnectionGroupId", out offs[8], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::CustomNavigationPoint>("_groupPoint", out offs[9], errors);
        offsOk &= Il2CppLookup.TryGetFieldOffset<global::GroupPoint>("_position", out offs[10], errors);
        Il2CppLookup.TryGetFieldOffset<EFT.BotOwner>("<Memory>k__BackingField", out offs[11], null);
        Il2CppLookup.TryGetFieldOffset<EFT.BotMemory>("_goalEnemy", out offs[12], null);

        if (!offsOk)
        {
            _enabled = false;
            Hooks.FinalizeInstall(errors);
            Plugin.Log?.LogWarning($"[UpgradeCheck] [bot_hearing_path] Missing native targets/offsets ({Hooks.HealthDetail}).");
            return;
        }

        if (NativeSimd.perfopt_bot_hearing_hook_install((nuint)fnAdd, (nuint)fnPrev, (nuint)klassPlace, offs) == 0)
        {
            errors.Add("BotsGroup.AddPointToSearch / CheckOnDestinationsPrev 15B prologue signature mismatch");
            _enabled = false;
            Hooks.FinalizeInstall(errors);
            Plugin.Log?.LogWarning($"[UpgradeCheck] [bot_hearing_path] Native install failed ({Hooks.HealthDetail}).");
            return;
        }

        _hearingSlot.MarkInstalled();
        _hearingSlot.AddLateGuard(addMethod, "BotsGroup.AddPointToSearch");
        _hearingSlot.AddLateGuard(prevMethod, "BotsGroup.CheckOnDestinationsPrev");

        NativeSimd.perfopt_bot_hearing_set_sain_loaded(_sainLoaded ? 1 : 0);
        NativeSimd.perfopt_bot_hearing_set_budget(_maxPathsPerFrame, _frameBudgetUs);
        NativeSimd.perfopt_bot_hearing_set_max_y_diff(ReadMaxYDiff());
        SyncGate();

        Hooks.FinalizeInstall(errors, okDetail: "ok (native 15B x2)");
        nuint addSite = 0, prevSite = 0;
        NativeSimd.perfopt_bot_hearing_get_stats(null, null, null, null, null, &addSite, &prevSite);
        Plugin.Log?.LogInfo(
            $"[BotHearingPathOpt] Installed zero-ReversePInvoke native 15B hooks (AddPoint=0x{addSite:X}, CheckPrev=0x{prevSite:X}, MaxPaths={_maxPathsPerFrame}, BudgetUs={_frameBudgetUs}, SAIN={_sainLoaded}, Enabled={EffectiveEnabled}).");
    }

    internal static void SetRaidActive(bool inRaid)
    {
        if (!_hearingSlot.IsLocallyInstalled) return;
        if (inRaid && Hooks.CheckRaidEnterLateYields()) return;
        if (_hearingSlot.IsLateYielded) return;
        NativeSimd.perfopt_bot_hearing_set_raid_active(inRaid ? 1 : 0);
        if (inRaid)
        {
            NativeSimd.perfopt_bot_hearing_set_max_y_diff(ReadMaxYDiff());
        }
        SyncGate();
    }

    public static void ClearCaches()
    {
        if (_hearingSlot.IsLocallyInstalled)
        {
            NativeSimd.perfopt_bot_hearing_clear_caches();
        }
    }

    public static void OnRaidExit()
    {
        SetRaidActive(false);
    }

    public static void Shutdown()
    {
        _enabled = false;
        Hooks.ShutdownAll();
    }

    private static float ReadMaxYDiff()
    {
        try
        {
            var core = global::BotInternalSettingsController.Core;
            if (core != null)
            {
                float v = core.MAX_Y_DIFF_TO_PROTECT;
                if (v > 0.01f && v < 100f) return v;
            }
        }
        catch { }
        return DefaultMaxYDiff;
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "bot_hearing_path";
        public bool Enabled { get => BotHearingPathOpt.Enabled; set => BotHearingPathOpt.Enabled = value; }
        public bool IsHealthy => BotHearingPathOpt.IsHealthy;
        public string HealthDetail => BotHearingPathOpt.HealthDetail;
        public int ActiveNativeHookCount => Hooks.ActiveNativeHookCount;
        public void SetRaidActive(bool inRaid) => BotHearingPathOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => Hooks.RegisterAllCaves();
        public void InstallDeferredNativeHooks() => BotHearingPathOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => BotHearingPathOpt.OnRaidExit();
        public void Shutdown() => BotHearingPathOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:BotHearingPath.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindInt("perfopt:BotHearingPath.MaxPathsPerFrame", () => MaxPathsPerFrame, v => MaxPathsPerFrame = v);
            mutators.BindInt("perfopt:BotHearingPath.FrameBudgetUs", () => FrameBudgetUs, v => FrameBudgetUs = v);
        }

        public object CaptureSnapshot()
        {
            ulong tot = 0, dedup = 0, hit = 0, thr = 0, calc = 0;
            nuint addSite = 0, prevSite = 0;
            if (_hearingSlot.IsLocallyInstalled)
            {
                NativeSimd.perfopt_bot_hearing_get_stats(&tot, &dedup, &hit, &thr, &calc, &addSite, &prevSite);
            }
            return new
            {
                enabled = Enabled,
                healthy = IsHealthy,
                max_paths_per_frame = MaxPathsPerFrame,
                frame_budget_us = FrameBudgetUs,
                add_site = NativeHookHelper.FormatAddress(addSite),
                prev_site = NativeHookHelper.FormatAddress(prevSite),
                total_calls = tot,
                group_dedup_hits = dedup,
                path_cache_hits = hit,
                budget_throttled = thr,
                paths_calculated = calc
            };
        }
    }
}
