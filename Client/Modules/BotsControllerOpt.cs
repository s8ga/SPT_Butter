using System;
using System.Collections.Generic;
using System.Reflection;
using System.Threading;
using EFT;
using Il2CppInterop.Runtime.InteropTypes.Arrays;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using SPTushonka.Reflection.Patching;

namespace SPT_Butter.Modules;

/// <summary>
/// Eliminates the 6 per-frame Boehm GC <c>new Il2CppSystem.Action(...)</c> allocations and
/// BepInEx <c>IL_STUB_ReversePInvoke</c> round-trips in <c>EFT.BotsController.UpdateByUnity</c>
/// and <c>BotGroupHostility.UpdateHostilityStatusForAllPlayers</c> via pure native x64 15-byte
/// prologue hooks (`Native/perfopt_bots_ctrl_hook.c`), preserving <c>AICoreController.Update</c>
/// and <c>custom AI brain layers</c> custom brain layers 100%.
/// </summary>
internal static unsafe class BotsControllerOpt
{
    private static bool _deferPending;
    private static bool _updateInstalled;
    private static bool _hostilityInstalled;
    private static bool _delinqInstalled;
    private static bool _updateYielded;
    private static bool _hostilityYielded;
    private static bool _updateLateYielded;
    private static bool _hostilityLateYielded;
    private static MethodBase _updateMethod;
    private static MethodBase _hostilityMethod;
    private static MethodBase _addEnemyMethod;
    private static MethodBase _remEnemyMethod;
    private static MethodBase _neutralsMethod;
    private static BotEnemiesSetInfoPatch _enemiesSetInfoPatch;
    private static BotEnemiesRemovePatch _enemiesRemovePatch;
    private static readonly List<string> _t0Errors = new(2);
    private static long _sortedInfosExpansions;
    private static int _eventMask;
    private static bool _updateCaveRegistered;
    private static bool _hostilityCaveRegistered;
    private static bool _dispatchReady;
    private static bool _worldStampOffsetsValid;
    private static string _healthDetail = "uninitialized";

    private static volatile bool _enabled = true;
    private static volatile bool _presetBypass;
    private static volatile bool _delinqEnabled = true;
    private static volatile bool _dirtyGateEnabled = true;
    private static int _hostilityStride = 4;
    private static int _hostilityFallbackMs = 333;

    private static bool EffectiveEnabled => _enabled && !_presetBypass;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool Enabled
    {
        get => EffectiveEnabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            ApplyEnableFlags(PerfOptFrameDriver.IsInRaid);
        }
    }

    internal static void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        ApplyEnableFlags(PerfOptFrameDriver.IsInRaid);
        if (bypass) ResetState();
    }

    public static int HostilityStride
    {
        get => _hostilityInstalled ? NativeSimd.perfopt_hostility_hook_get_stride() : _hostilityStride;
        set
        {
            int clamped = Math.Clamp(value, 1, 16);
            _hostilityStride = clamped;
            if (_hostilityInstalled) NativeSimd.perfopt_hostility_hook_set_stride(clamped);
        }
    }

    public static bool HostilityDeLinqEnabled
    {
        get => _delinqEnabled;
        set
        {
            _delinqEnabled = value;
            ApplyP3Flags(PerfOptFrameDriver.IsInRaid);
        }
    }

    public static bool HostilityDirtyGateEnabled
    {
        get => _dirtyGateEnabled;
        set
        {
            _dirtyGateEnabled = value;
            ApplyP3Flags(PerfOptFrameDriver.IsInRaid);
        }
    }

    public static int HostilityFallbackMs
    {
        get => _hostilityInstalled ? NativeSimd.perfopt_hostility_get_fallback_ms() : _hostilityFallbackMs;
        set
        {
            int c = Math.Clamp(value, 0, 2000);
            _hostilityFallbackMs = c;
            if (_hostilityInstalled) NativeSimd.perfopt_hostility_set_fallback_ms(c);
        }
    }

    public static bool DispatchReady => _dispatchReady;
    public static bool IsHealthy => _deferPending || ((_updateInstalled || _updateYielded) && (_hostilityInstalled || _hostilityYielded));
    public static string HealthDetail => _healthDetail;

    public static long DirectDispatchFrames
    {
        get
        {
            if (!_updateInstalled) return 0;
            ulong d = 0, fb = 0; nuint st = 0;
            NativeSimd.perfopt_bots_ctrl_update_hook_get_stats(&d, &fb, &st);
            return (long)d;
        }
    }

    public static long FallbackDispatchFrames
    {
        get
        {
            if (!_updateInstalled) return 0;
            ulong d = 0, fb = 0; nuint st = 0;
            NativeSimd.perfopt_bots_ctrl_update_hook_get_stats(&d, &fb, &st);
            return (long)fb;
        }
    }

    public static long HostilityExecuted
    {
        get
        {
            if (!_hostilityInstalled) return 0;
            ulong sk = 0, ex = 0; nuint st = 0;
            NativeSimd.perfopt_hostility_hook_get_stats(&sk, &ex, &st);
            return (long)ex;
        }
    }

    public static long HostilitySkipped
    {
        get
        {
            if (!_hostilityInstalled) return 0;
            ulong sk = 0, ex = 0; nuint st = 0;
            NativeSimd.perfopt_hostility_hook_get_stats(&sk, &ex, &st);
            return (long)sk;
        }
    }

    public static double HostilitySkipPct
    {
        get
        {
            long exec = HostilityExecuted;
            long skip = HostilitySkipped;
            return NativeHookHelper.ComputePct((ulong)skip, (ulong)(skip + exec));
        }
    }

    public static void Initialize(
        bool initialEnabled,
        int hostilityStride,
        bool delinqEnabled = true,
        bool dirtyGateEnabled = true,
        int fallbackMs = 333)
    {
        _updateInstalled = false;
        _hostilityInstalled = false;
        _delinqInstalled = false;
        _updateYielded = false;
        _hostilityYielded = false;
        _updateLateYielded = false;
        _hostilityLateYielded = false;
        _updateMethod = null;
        _hostilityMethod = null;
        _addEnemyMethod = null;
        _remEnemyMethod = null;
        _neutralsMethod = null;
        _eventMask = 0;
        _dispatchReady = false;
        _t0Errors.Clear();

        _enabled = initialEnabled;
        _hostilityStride = Math.Clamp(hostilityStride, 1, 16);
        _delinqEnabled = delinqEnabled;
        _dirtyGateEnabled = dirtyGateEnabled;
        _hostilityFallbackMs = Math.Clamp(fallbackMs, 0, 2000);

        bool enemiesSetOk = PatchHelper.TryEnable(ref _enemiesSetInfoPatch, "bots_controller_opt", out string errSetInfo);
        bool enemiesRemOk = PatchHelper.TryEnable(ref _enemiesRemovePatch, "bots_controller_opt", out string errRemInfo);
        if (!enemiesSetOk && !string.IsNullOrEmpty(errSetInfo)) _t0Errors.Add(errSetInfo);
        if (!enemiesRemOk && !string.IsNullOrEmpty(errRemInfo)) _t0Errors.Add(errRemInfo);

        _deferPending = true;
        _healthDetail = "deferred_post_chainloader";
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!_deferPending)
        {
            return;
        }
        _deferPending = false;

        int cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;
        var errors = new List<string>(_t0Errors);

        bool updTargetOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(BotsController),
            "UpdateByUnity",
            Type.EmptyTypes,
            "BotsController.UpdateByUnity",
            out MethodBase updMethod,
            out _,
            out IntPtr fnUpdateByUnity,
            out _updateYielded,
            out _,
            errors);

        if (!_updateYielded && updTargetOk && fnUpdateByUnity != IntPtr.Zero)
        {
            bool fieldsOk =
                Il2CppLookup.TryGetFieldOffset<BotsController>("ArtilleryZonesController", out int offArtillery, errors)
                & Il2CppLookup.TryGetFieldOffset<BotsController>("AICoreController", out int offAiCore, errors)
                & Il2CppLookup.TryGetFieldOffset<BotsController>("BotSmokesVisionSystem", out int offSmokes, errors)
                & Il2CppLookup.TryGetFieldOffset<BotsController>("AiTaskManager", out int offTaskMgr, errors)
                & Il2CppLookup.TryGetFieldOffset<BotsController>("Bots", out int offBots, errors)
                & Il2CppLookup.TryGetFieldOffset<BotsController>("EventsController", out int offEvents, errors);

            bool methodsOk =
                Il2CppLookup.TryGetDirectMethod(typeof(BotArtilleryZonesController), "ManualUpdate", Type.EmptyTypes, out IntPtr miArtillery, out IntPtr fnArtillery, errors)
                & Il2CppLookup.TryGetDirectMethod(typeof(global::AICoreController), "Update", Type.EmptyTypes, out IntPtr miAiCore, out IntPtr fnAiCore, errors)
                & Il2CppLookup.TryGetDirectMethod(typeof(BotsSmokesVisionSystem), "Update", Type.EmptyTypes, out IntPtr miSmokes, out IntPtr fnSmokes, errors)
                & Il2CppLookup.TryGetDirectMethod(typeof(global::AITaskManager), "Update", Type.EmptyTypes, out IntPtr miTaskMgr, out IntPtr fnTaskMgr, errors)
                & Il2CppLookup.TryGetDirectMethod(typeof(global::BotsList), "UpdateByUnity", Type.EmptyTypes, out IntPtr miBots, out IntPtr fnBots, errors)
                & Il2CppLookup.TryGetDirectMethod(typeof(global::BotsEventsController), "ManualUpdate", Type.EmptyTypes, out IntPtr miEvents, out IntPtr fnEvents, errors);

            _dispatchReady = fieldsOk && methodsOk;
            if (_dispatchReady)
            {
                int* offs = stackalloc int[6] { offArtillery, offAiCore, offSmokes, offTaskMgr, offBots, offEvents };
                nuint* fns = stackalloc nuint[6] { (nuint)fnArtillery, (nuint)fnAiCore, (nuint)fnSmokes, (nuint)fnTaskMgr, (nuint)fnBots, (nuint)fnEvents };
                nuint* mis = stackalloc nuint[6] { (nuint)miArtillery, (nuint)miAiCore, (nuint)miSmokes, (nuint)miTaskMgr, (nuint)miBots, (nuint)miEvents };
                _updateInstalled = NativeSimd.perfopt_bots_ctrl_update_hook_install(
                    (nuint)fnUpdateByUnity, offs, fns, mis) != 0;
                if (_updateInstalled)
                {
                    _updateMethod = updMethod;
                }
                else
                {
                    errors.Add("BotsController.UpdateByUnity 15B prologue x64 signature mismatch");
                }
            }
        }

        bool hosTargetOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::BotGroupHostility),
            "UpdateHostilityStatusForAllPlayers",
            Type.EmptyTypes,
            "BotGroupHostility.UpdateHostilityStatusForAllPlayers",
            out MethodBase hosMethod,
            out _,
            out IntPtr fnHostility,
            out _hostilityYielded,
            out _,
            errors);

        if (!_hostilityYielded && hosTargetOk && fnHostility != IntPtr.Zero)
        {
            _worldStampOffsetsValid =
                Il2CppLookup.TryGetFieldOffset<GameWorld>("RegisteredPlayers", out int offGwRegPlayers, errors)
                & Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<IPlayer>>("_size", out int offListSize, errors)
                & Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<IPlayer>>("_version", out int offListVersion, errors);

            if (_worldStampOffsetsValid)
            {
                _hostilityInstalled = NativeSimd.perfopt_hostility_hook_install(
                    (nuint)fnHostility, offGwRegPlayers, offListSize, offListVersion, cachedPtrOff) != 0;
                if (!_hostilityInstalled)
                {
                    errors.Add("BotGroupHostility.UpdateHostilityStatusForAllPlayers 15B prologue x64 signature mismatch");
                }
                else
                {
                    _hostilityMethod = hosMethod;
                    NativeSimd.perfopt_hostility_hook_set_stride(_hostilityStride);
                    NativeSimd.perfopt_hostility_set_fallback_ms(_hostilityFallbackMs);
                    ConfigureHostilityP3(fnHostility);
                }
            }
        }

        _enabled = _enabled && (_updateInstalled || _hostilityInstalled);
        ApplyEnableFlags(PerfOptFrameDriver.IsInRaid);
        TryRegisterCodeCavesWithTelemetry();

        _healthDetail = IsHealthy ? "ok" : string.Join("; ", errors);
        if (IsHealthy)
        {
            nuint updSite = 0, hosSite = 0;
            if (_updateInstalled) NativeSimd.perfopt_bots_ctrl_update_hook_get_stats(null, null, &updSite);
            if (_hostilityInstalled) NativeSimd.perfopt_hostility_hook_get_stats(null, null, &hosSite);
            Plugin.Log?.LogInfo($"[BotsControllerOpt] Installed zero-CLR native 15B hooks (UpdateByUnity=0x{updSite:X}, Hostility=0x{hosSite:X}, Stride={_hostilityStride}, DeLinq={_delinqInstalled}, EventMask=0x{_eventMask:X}, FallbackMs={_hostilityFallbackMs}, Enabled={_enabled}).");
        }
        else
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [bots_controller_opt] Failed native hook install ({_healthDetail}).");
        }
    }

    internal static void SetRaidActive(bool inRaid)
    {
        if (inRaid)
        {
            if (_updateInstalled && !_updateLateYielded && _updateMethod != null
                && Il2CppLookup.IsHarmonyPatched(_updateMethod, out string updOwners))
            {
                _updateLateYielded = true;
                _updateYielded = true;
                NativeSimd.perfopt_bots_ctrl_update_hook_set_enabled(0);
                Il2CppLookup.RecordYieldedSubHook("BotsController.UpdateByUnity", $"late:{updOwners}");
            }

            if (_hostilityInstalled && !_hostilityLateYielded)
            {
                string lateLabel = null;
                string lateOwners = null;
                if (_hostilityMethod != null && Il2CppLookup.IsHarmonyPatched(_hostilityMethod, out string hOwn))
                {
                    lateLabel = "BotGroupHostility.UpdateHostilityStatusForAllPlayers";
                    lateOwners = hOwn;
                }
                else if (_addEnemyMethod != null && Il2CppLookup.IsHarmonyPatched(_addEnemyMethod, out string addOwn))
                {
                    lateLabel = "BotGroupHostility.AddEnemyAction";
                    lateOwners = addOwn;
                }
                else if (_remEnemyMethod != null && Il2CppLookup.IsHarmonyPatched(_remEnemyMethod, out string remOwn))
                {
                    lateLabel = "BotGroupHostility.RemoveEnemyAction";
                    lateOwners = remOwn;
                }
                else if (_neutralsMethod != null && Il2CppLookup.IsHarmonyPatched(_neutralsMethod, out string neuOwn))
                {
                    lateLabel = "BotGroupHostility.NeutralsToAdd";
                    lateOwners = neuOwn;
                }

                if (lateLabel != null)
                {
                    _hostilityLateYielded = true;
                    _hostilityYielded = true;
                    NativeSimd.perfopt_hostility_hook_set_enabled(0);
                    NativeSimd.perfopt_hostility_p3_set_enabled(0, 0);
                    NativeSimd.perfopt_hostility_hook_reset_cache();
                    Il2CppLookup.RecordYieldedSubHook(lateLabel, $"late:{lateOwners}");
                }
            }
        }
        else if (_hostilityInstalled)
        {
            NativeSimd.perfopt_hostility_hook_reset_cache();
        }
        ApplyEnableFlags(inRaid);
    }

    private static void ConfigureHostilityP3(IntPtr fnHostility)
    {
        int offGwAlive = -1;
        Il2CppLookup.TryGetFieldOffset<GameWorld>("AllAlivePlayersList", out offGwAlive, null);
        int offListItems = 0x10;
        Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<BotOwner>>("_items", out offListItems, null);
        int offOwnedGrp = -1;
        Il2CppLookup.TryGetFieldOffset<global::BotGroupHostility>("OwnedGroup", out offOwnedGrp, null);
        int offInner = -1;
        Il2CppLookup.TryGetFieldOffset<global::BotGroupHostility>("<InnerHostilityData>k__BackingField", out offInner, null);
        int offMembers = -1;
        Il2CppLookup.TryGetFieldOffset<global::BotsGroup>("_members", out offMembers, null);

        int offHsCount = -1;
        Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.HashSet<int>>("_count", out offHsCount, null);
        int offDictCount = -1, offDictVer = -1;
        Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.Dictionary<int, float>>("_count", out offDictCount, null);
        Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.Dictionary<int, float>>("_version", out offDictVer, null);

        string[] hsNames =
        {
            "<EnemiesByHit>k__BackingField",
            "<NeutralsByVsRF>k__BackingField",
            "<BotKillersByWitness>k__BackingField",
            "<EnemiesByWarn>k__BackingField",
            "<EnemiesByFollowGetHit>k__BackingField",
            "<EnemiesByMarkOfUnknownDistance>k__BackingField",
            "<NeutralsByFollow>k__BackingField",
            "<EnemiesByAiPlaceAllEnemy>k__BackingField",
            "<EnemiesByKhorovod>k__BackingField",
            "<EnemiesByMigrate>k__BackingField",
            "<AlliesBySentryAcces>k__BackingField"
        };
        int* collOffs = stackalloc int[12];
        int* collKind = stackalloc int[12];
        int collCnt = 0;
        if (offHsCount > 0)
        {
            for (int i = 0; i < hsNames.Length && collCnt < 12; i++)
            {
                if (Il2CppLookup.TryGetFieldOffset<global::BotGroupInnerHostilityData>(hsNames[i], out int fOff, null) && fOff > 0)
                {
                    collOffs[collCnt] = fOff;
                    collKind[collCnt] = 0;
                    collCnt++;
                }
            }
        }
        if (offDictCount > 0 && collCnt < 12
            && Il2CppLookup.TryGetFieldOffset<global::BotGroupInnerHostilityData>("<EnemiesByHitVsRF>k__BackingField", out int rfOff, null) && rfOff > 0)
        {
            collOffs[collCnt] = rfOff;
            collKind[collCnt] = 1;
            collCnt++;
        }

        string[] boolNames = { "PmcLostLeader", "PmcBearLostLeader", "PmcUsecLostLeader", "CalledForHelp" };
        int* boolOffs = stackalloc int[4];
        int boolCnt = 0;
        for (int i = 0; i < boolNames.Length && boolCnt < 4; i++)
        {
            if (Il2CppLookup.TryGetFieldOffset<global::BotGroupInnerHostilityData>(boolNames[i], out int bOff, null) && bOff > 0)
            {
                boolOffs[boolCnt++] = bOff;
            }
        }

        NativeSimd.perfopt_hostility_set_dirty_layout(
            offGwAlive, offListItems, 0x20, offOwnedGrp, offInner, offMembers,
            offHsCount, offDictCount, offDictVer,
            collOffs, collKind, collCnt, boolOffs, boolCnt);

        // Locate exact Enumerable.Contains<BotOwner> E8 target inside UpdateHostilityStatusForAllPlayers (+0x5B4).
        // GenericSharedBody shares native code across reference instantiations, so resolve by exact call target verification.
        nuint containsTarget = 0;
        byte* fn = (byte*)fnHostility;
        for (uint off = 0x480; off <= 0x6C0; off++)
        {
            if (fn[off] == 0xE8 && off >= 16
                && fn[off - 14] == 0x4C && fn[off - 13] == 0x8B && fn[off - 12] == 0x05
                && fn[off - 7] == 0x48 && fn[off - 6] == 0x8B && fn[off - 5] == 0xD7
                && fn[off - 4] == 0x49 && fn[off - 3] == 0x8B && fn[off - 2] == 0x4E && fn[off - 1] == 0x30
                && fn[off + 5] == 0x84 && fn[off + 6] == 0xC0)
            {
                int rel = *(int*)(fn + off + 1);
                containsTarget = (nuint)((long)(fn + off + 5) + rel);
                break;
            }
        }
        if (containsTarget != 0 && offListItems > 0 && offMembers > 0)
        {
            _delinqInstalled = NativeSimd.perfopt_hostility_delinq_install((nuint)fnHostility, containsTarget) != 0;
        }

        IntPtr fnAddEnemy = IntPtr.Zero;
        Il2CppLookup.TryResolveUniquePrologueTargetByName(
            typeof(global::BotGroupHostility),
            "AddEnemyAction",
            "BotGroupHostility.AddEnemyAction",
            out MethodBase addEnemyMethod,
            out _,
            out fnAddEnemy,
            out _,
            out _,
            null);

        IntPtr fnRemEnemy = IntPtr.Zero;
        Il2CppLookup.TryResolveUniquePrologueTargetByName(
            typeof(global::BotGroupHostility),
            "RemoveEnemyAction",
            "BotGroupHostility.RemoveEnemyAction",
            out MethodBase remEnemyMethod,
            out _,
            out fnRemEnemy,
            out _,
            out _,
            null);

        IntPtr fnNeutrals = IntPtr.Zero;
        Il2CppLookup.TryResolveUniquePrologueTargetByName(
            typeof(global::BotGroupHostility),
            "NeutralsToAdd",
            "BotGroupHostility.NeutralsToAdd",
            out MethodBase neutralsMethod,
            out _,
            out fnNeutrals,
            out _,
            out _,
            null);

        _eventMask = NativeSimd.perfopt_hostility_event_hooks_install((nuint)fnAddEnemy, (nuint)fnRemEnemy, (nuint)fnNeutrals);
        _addEnemyMethod = (_eventMask & 1) != 0 ? addEnemyMethod : null;
        _remEnemyMethod = (_eventMask & 2) != 0 ? remEnemyMethod : null;
        _neutralsMethod = (_eventMask & 4) != 0 ? neutralsMethod : null;
    }

    private static void ApplyEnableFlags(bool inRaid)
    {
        bool active = EffectiveEnabled && inRaid;
        if (_updateInstalled) NativeSimd.perfopt_bots_ctrl_update_hook_set_enabled((active && !_updateLateYielded) ? 1 : 0);
        if (_hostilityInstalled) NativeSimd.perfopt_hostility_hook_set_enabled((active && !_hostilityLateYielded) ? 1 : 0);
        ApplyP3Flags(inRaid);
    }

    private static void ApplyP3Flags(bool inRaid)
    {
        if (!_hostilityInstalled) return;
        bool active = EffectiveEnabled && inRaid && !_hostilityLateYielded;
        NativeSimd.perfopt_hostility_p3_set_enabled(
            (active && _delinqEnabled) ? 1 : 0,
            (active && _dirtyGateEnabled) ? 1 : 0);
    }

    public static void ResetState()
    {
        if (_hostilityInstalled) NativeSimd.perfopt_hostility_hook_reset_cache();
    }

    public static void Shutdown()
    {
        _deferPending = false;
        _enabled = false;
        if (_hostilityInstalled)
        {
            if (_hostilityLateYielded)
            {
                NativeSimd.perfopt_hostility_hook_set_enabled(0);
                NativeSimd.perfopt_hostility_p3_set_enabled(0, 0);
            }
            else
            {
                NativeSimd.perfopt_hostility_p3_uninstall();
                NativeSimd.perfopt_hostility_hook_uninstall();
            }
            _hostilityInstalled = false;
            _delinqInstalled = false;
            _eventMask = 0;
        }
        if (_updateInstalled)
        {
            if (_updateLateYielded)
            {
                NativeSimd.perfopt_bots_ctrl_update_hook_set_enabled(0);
            }
            else
            {
                NativeSimd.perfopt_bots_ctrl_update_hook_uninstall();
            }
            _updateInstalled = false;
        }
        PatchHelper.SafeDisable(ref _enemiesRemovePatch);
        PatchHelper.SafeDisable(ref _enemiesSetInfoPatch);
        NativeSimd.perfopt_bots_ctrl_set_gameworld(0);
    }

    private static void TryRegisterCodeCavesWithTelemetry()
    {
        NativeHookHelper.TryRegisterCave(ref _updateCaveRegistered, _updateInstalled, "BotsCtrlUpdateNativeStub", NativeSimd.perfopt_bots_ctrl_update_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _hostilityCaveRegistered, _hostilityInstalled, "BotGroupHostilityNativeStub", NativeSimd.perfopt_hostility_hook_get_cave);
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "bots_controller_opt";
        public bool Enabled { get => BotsControllerOpt.Enabled; set => BotsControllerOpt.Enabled = value; }
        public bool IsHealthy => BotsControllerOpt.IsHealthy;
        public string HealthDetail => BotsControllerOpt.HealthDetail;
        public int ActiveNativeHookCount =>
            (_updateInstalled && !_updateLateYielded ? 1 : 0)
            + ((_hostilityInstalled && !_hostilityLateYielded)
                ? (1 + (_delinqInstalled ? 1 : 0) + System.Numerics.BitOperations.PopCount((uint)_eventMask))
                : 0);
        public void SetRaidActive(bool inRaid) => BotsControllerOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => BotsControllerOpt.TryRegisterCodeCavesWithTelemetry();
        public void InstallDeferredNativeHooks() => BotsControllerOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => ResetState();
        public void Shutdown() => BotsControllerOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:BotsControllerOpt.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindInt("perfopt:BotsControllerOpt.HostilityStride", () => HostilityStride, v => HostilityStride = v);
            mutators.BindBool("perfopt:BotsControllerOpt.HostilityDeLinqEnabled", () => HostilityDeLinqEnabled, v => HostilityDeLinqEnabled = v);
            mutators.BindBool("perfopt:BotsControllerOpt.HostilityDirtyGateEnabled", () => HostilityDirtyGateEnabled, v => HostilityDirtyGateEnabled = v);
            mutators.BindInt("perfopt:BotsControllerOpt.HostilityFallbackMs", () => HostilityFallbackMs, v => HostilityFallbackMs = v);
        }

        public object CaptureSnapshot()
        {
            ulong dir = 0, fb = 0, hSkip = 0, hExec = 0;
            ulong cFast = 0, cFb = 0, dWake = 0, evAdd = 0, evRem = 0, evNeu = 0;
            int delinqInst = 0, evMask = 0;
            nuint updSite = 0, hosSite = 0;
            if (_updateInstalled) NativeSimd.perfopt_bots_ctrl_update_hook_get_stats(&dir, &fb, &updSite);
            if (_hostilityInstalled)
            {
                NativeSimd.perfopt_hostility_hook_get_stats(&hSkip, &hExec, &hosSite);
                NativeSimd.perfopt_hostility_p3_get_stats(&cFast, &cFb, &dWake, &evAdd, &evRem, &evNeu, &delinqInst, &evMask);
            }
            return new
            {
                enabled = BotsControllerOpt.Enabled,
                healthy = IsHealthy,
                native_hooks = true,
                dispatch_ready = DispatchReady,
                update_site = NativeHookHelper.FormatAddress(updSite),
                direct_dispatch_frames = dir,
                fallback_dispatch_frames = fb,
                hostility_site = NativeHookHelper.FormatAddress(hosSite),
                hostility_stride = HostilityStride,
                hostility_executed = hExec,
                hostility_skipped = hSkip,
                hostility_skip_pct = NativeHookHelper.ComputePct(hSkip, hSkip + hExec),
                hostility_delinq_installed = delinqInst != 0,
                hostility_delinq_enabled = HostilityDeLinqEnabled,
                hostility_dirty_gate_enabled = HostilityDirtyGateEnabled,
                hostility_fallback_ms = HostilityFallbackMs,
                hostility_contains_fast = cFast,
                hostility_contains_fallback = cFb,
                hostility_dirty_wakeups = dWake,
                hostility_event_mask = evMask,
                hostility_events_add = evAdd,
                hostility_events_rem = evRem,
                hostility_events_neutral = evNeu,
                sorted_infos_expansions = Interlocked.Read(ref _sortedInfosExpansions)
            };
        }
    }

    private static void EnsureSortedInfosCapacity(global::BotEnemiesController inst)
    {
        if (!EffectiveEnabled || inst == null) return;
        int count = inst._countEnemies;
        if (count < 0) count = 0;
        int needed = count + 4;
        var arr = inst.SortedInfos;
        int oldLen = arr?.Length ?? 0;
        if (arr == null || oldLen < needed)
        {
            int newLen = Math.Max(256, Math.Max(oldLen * 2, needed * 2));
            var expanded = new Il2CppReferenceArray<global::EnemyInfo>(newLen);
            for (int i = 0; i < oldLen; i++)
            {
                expanded[i] = arr[i];
            }
            inst.SortedInfos = expanded;
            Interlocked.Increment(ref _sortedInfosExpansions);
        }
    }

    private sealed class BotEnemiesSetInfoPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(global::BotEnemiesController).GetMethod(
                nameof(global::BotEnemiesController.SetInfo),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[] { typeof(IPlayer), typeof(global::EnemyInfo) },
                null);

        [PatchPrefix]
        private static void Prefix(global::BotEnemiesController __instance)
            => EnsureSortedInfosCapacity(__instance);
    }

    private sealed class BotEnemiesRemovePatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(global::BotEnemiesController).GetMethod(
                nameof(global::BotEnemiesController.Remove),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[] { typeof(IPlayer) },
                null);

        [PatchPrefix]
        private static bool Prefix(global::BotEnemiesController __instance, IPlayer info)
        {
            if (!EffectiveEnabled || __instance == null) return true;
            if (info == null) return false;
            try
            {
                var dict = __instance._EnemyInfos_k__BackingField;
                if (dict != null && !dict.ContainsKey(info)) return false;
                EnsureSortedInfosCapacity(__instance);
            }
            catch { }
            return true;
        }
    }
}
