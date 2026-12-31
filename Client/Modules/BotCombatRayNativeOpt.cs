using System;
using System.Collections.Generic;
using EFT;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 15B (Pillar 2 Phase 2): Pure native x64 zero-marshaling cache and
/// 3-gate live barrel/analytic capsule friendly-fire guard for
/// `ShootData.CheckFriendlyFire` (`0x1B90380`), `ShootData.Shoot` (`0x1B90560`),
/// and `ShootData.ManualUpdate` (`0x1B901D0`).
/// </summary>
internal sealed unsafe class BotCombatRayNativeOpt : SingleNativeHookModule
{
    private int _maxAgeFrames = 2;
    private bool _muzzleGuardReady;
    private bool _auxHooksInstalled;
    private bool _shootAuxInstalled;
    private bool _manualAuxInstalled;
    private bool _shootAuxYielded;
    private bool _manualAuxYielded;
    private bool _shootCaveRegistered;
    private bool _manualCaveRegistered;
    private System.Reflection.MethodBase _shootMethod;
    private System.Reflection.MethodBase _manualMethod;

    public static BotCombatRayNativeOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "bot_combat_ray_native";
    public override int ActiveNativeHookCount => IsLateYielded ? 0 : ((Installed ? 1 : 0) + (_shootAuxInstalled ? 1 : 0) + (_manualAuxInstalled ? 1 : 0));
    protected override string EnabledMutatorKey => "perfopt:BotCombatRayNative.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override string CaveName => "CheckFriendlyFireCacheStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_ff_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_ff_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_ff_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall()
    {
        NativeSimd.perfopt_ff_hook_set_guard_config(null);
        NativeSimd.perfopt_ff_hook_set_sync_fn(0, 0);
        NativeSimd.perfopt_ff_hook_uninstall();
        _muzzleGuardReady = false;
        _auxHooksInstalled = false;
        _shootAuxInstalled = false;
        _manualAuxInstalled = false;
    }
    protected override void ResetNativeCache() => NativeSimd.perfopt_ff_cache_reset();

    protected override bool CheckLateHarmonyYield()
    {
        if (base.CheckLateHarmonyYield()) return true;
        if (_shootAuxInstalled && _shootMethod != null && Il2CppLookup.IsHarmonyPatched(_shootMethod, out string shootOwners))
        {
            ForceLateYield("ShootData.Shoot", shootOwners);
            return true;
        }
        if (_manualAuxInstalled && _manualMethod != null && Il2CppLookup.IsHarmonyPatched(_manualMethod, out string manualOwners))
        {
            ForceLateYield("ShootData.ManualUpdate", manualOwners);
            return true;
        }
        return false;
    }

    public override void SetRaidActive(bool inRaid)
    {
        base.SetRaidActive(inRaid);
        if (inRaid && !IsLateYielded && IsLocallyInstalled && _muzzleGuardReady)
        {
            NativeSimd.perfopt_ff_hook_set_wall_mask(ResolveWallLosMask());
        }
    }

    public override void RegisterCodeCaves()
    {
        base.RegisterCodeCaves();
        NativeHookHelper.TryRegisterCave(ref _shootCaveRegistered, _shootAuxInstalled, "ShootDataShootGuardStub", NativeSimd.perfopt_ff_shoot_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _manualCaveRegistered, _manualAuxInstalled, "ShootDataManualUpdateGuardStub", NativeSimd.perfopt_ff_manual_hook_get_cave);
    }

    public int MaxAgeFrames
    {
        get => IsLocallyInstalled ? NativeSimd.perfopt_ff_hook_get_max_age() : _maxAgeFrames;
        set
        {
            _maxAgeFrames = Math.Clamp(value, 0, 16);
            if (IsLocallyInstalled) NativeSimd.perfopt_ff_hook_set_max_age(_maxAgeFrames);
        }
    }

    public void GetStats(out ulong hits, out ulong misses, out double hitPct, out nuint site)
    {
        ulong h = 0, m = 0; nuint st = 0;
        if (IsLocallyInstalled) NativeSimd.perfopt_ff_hook_get_stats(&h, &m, &st);
        hits = h; misses = m; site = st;
        hitPct = NativeHookHelper.ComputePct(h, h + m);
    }

    private static int ResolveWallLosMask()
    {
        int mask = 0;
        try
        {
            mask = global::LayersMaskController.HighPolyWithTerrainMask.value;
            if (mask == 0)
            {
                int terr = LayerMask.NameToLayer("Terrain");
                int hp = LayerMask.NameToLayer("HighPolyCollider");
                if (terr >= 0) mask |= 1 << terr;
                if (hp >= 0) mask |= 1 << hp;
            }
            int door = LayerMask.NameToLayer("DoorLowPolyCollider");
            if (door >= 0) mask |= 1 << door;
        }
        catch { }
        return mask;
    }

    public static void Initialize(bool initialEnabled, int maxAgeFrames = 2) => Instance.InitializeCore(initialEnabled, maxAgeFrames);

    private void InitializeCore(bool initialEnabled, int maxAgeFrames)
    {
        _maxAgeFrames = Math.Clamp(maxAgeFrames, 0, 16);
        _shootAuxInstalled = false;
        _manualAuxInstalled = false;
        _shootAuxYielded = false;
        _manualAuxYielded = false;
        _shootMethod = null;
        _manualMethod = null;
        DeferInstall(initialEnabled, InstallDeferred);
    }

    private void InstallDeferred()
    {
        var errors = new List<string>();
        bool ffOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::ShootData),
            nameof(global::ShootData.CheckFriendlyFire),
            new[] { typeof(Vector3), typeof(Vector3) },
            "ShootData.CheckFriendlyFire",
            out System.Reflection.MethodBase ffMethod,
            out _,
            out IntPtr ffPtr,
            out bool ffYielded,
            out string ffReason,
            errors);

        if (ffYielded)
        {
            YieldInstall("ShootData.CheckFriendlyFire", ffReason);
            return;
        }

        if (!ffOk || ffPtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        bool syncOk = Il2CppLookup.TryGetDirectMethod(
            typeof(global::PhysicsExtensions.Simulation),
            nameof(global::PhysicsExtensions.Simulation.SyncTransforms),
            Type.EmptyTypes,
            out IntPtr syncMi,
            out IntPtr syncFn,
            null);

        var guardErrors = new List<string>();
        IntPtr fcKlass = Il2CppInterop.Runtime.Il2CppClassPointerStore<EFT.Player.FirearmController>.NativeClassPtr;
        IntPtr aiFcKlass = Il2CppInterop.Runtime.Il2CppClassPointerStore<global::AIFirearmController>.NativeClassPtr;
        if (fcKlass == IntPtr.Zero && aiFcKlass == IntPtr.Zero)
        {
            guardErrors.Add("FirearmController/AIFirearmController NativeClassPtr is zero");
        }

        bool coreFieldsOk =
            Il2CppLookup.TryGetFieldOffset<global::ShootData>("_owner", out int offSdOwner, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::ShootData>("_player", out int offSdPlayer, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::ShootData>("_gameWorld", out int offSdGameWorld, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::ShootData>("Shooting", out int offSdShooting, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<BotOwner>("Memory", out int offBotMemory, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<BotOwner>("BotsGroup", out int offBotGroup, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.BotMemory>("_goalEnemy", out int offMemGoalEnemy, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::EnemyInfo>("Person", out int offEnemyPerson, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player>("_handsController", out int offPlayerHands, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player>("_isDeadAlready", out int offPlayerIsDead, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player>("PlayerId", out int offPlayerId, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player>("Profile", out int offPlayerProfile, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player>("AIData", out int offPlayerAiData, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player>("PlayerBones", out int offPlayerBones, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Profile>("Info", out int offProfileInfo, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.ProfileInfo>("Side", out int offInfoSide, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::AIData>("_botOwner", out int offAiDataBotOwner, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::PlayerBones>("WeaponRoot", out int offPbWeaponRoot, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::PlayerBones>("BodyTransform", out int offPbBodyTf, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<global::PlayerBones>("Head", out int offPbHeadTf, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player.ItemHandsController>("WeaponRoot", out int offFcWeaponRoot, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.Player.FirearmController>("Fireport", out int offFcFireport, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.GameWorld>("AllAlivePlayersList", out int offGwAliveList, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<EFT.Player>>("_items", out int offListItems, guardErrors)
            & Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<EFT.Player>>("_size", out int offListSize, guardErrors);

        bool coreMethodsOk =
            Il2CppLookup.TryGetDirectMethod(typeof(EFT.Player), nameof(EFT.Player.MouseLook), new[] { typeof(bool) }, out IntPtr mlMi, out IntPtr mlFn, guardErrors)
            & Il2CppLookup.TryGetDirectMethod(typeof(Transform), "get_position", Type.EmptyTypes, out IntPtr tfPosMi, out IntPtr tfPosFn, guardErrors)
            & Il2CppLookup.TryGetDirectMethod(typeof(EFT.BifacialTransform), "get_position", Type.EmptyTypes, out IntPtr bfPosMi, out IntPtr bfPosFn, guardErrors)
            & Il2CppLookup.TryGetDirectMethod(typeof(EFT.Player.FirearmController), "get_WeaponDirection", Type.EmptyTypes, out IntPtr wdirMi, out IntPtr wdirFn, guardErrors)
            & Il2CppLookup.TryGetDirectMethod(typeof(global::AIFirearmController), "get_WeaponDirection", Type.EmptyTypes, out IntPtr aiWdirMi, out IntPtr aiWdirFn, guardErrors)
            & Il2CppLookup.TryGetDirectMethod(typeof(Physics), nameof(Physics.Linecast), new[] { typeof(Vector3), typeof(Vector3), typeof(int), typeof(QueryTriggerInteraction) }, out IntPtr lcMi, out IntPtr lcFn, guardErrors)
            & Il2CppLookup.TryGetDirectMethod(typeof(global::ShootData), nameof(global::ShootData.EndShoot), Type.EmptyTypes, out IntPtr endShootMi, out IntPtr endShootFn, guardErrors);

        bool shootAuxOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::ShootData),
            nameof(global::ShootData.Shoot),
            Type.EmptyTypes,
            "ShootData.Shoot",
            out System.Reflection.MethodBase shootMethod,
            out _,
            out IntPtr shootPtr,
            out bool shootYielded,
            out _,
            guardErrors);
        if (shootYielded)
        {
            _shootAuxYielded = true;
        }

        bool manualAuxOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::ShootData),
            nameof(global::ShootData.ManualUpdate),
            Type.EmptyTypes,
            "ShootData.ManualUpdate",
            out System.Reflection.MethodBase manualMethod,
            out _,
            out IntPtr manualPtr,
            out bool manualYielded,
            out _,
            guardErrors);
        if (manualYielded)
        {
            _manualAuxYielded = true;
        }

        bool muzzleGuardOk =
            (fcKlass != IntPtr.Zero || aiFcKlass != IntPtr.Zero)
            && coreFieldsOk
            && coreMethodsOk
            && mlFn != IntPtr.Zero
            && tfPosFn != IntPtr.Zero
            && bfPosFn != IntPtr.Zero
            && wdirFn != IntPtr.Zero;

        int arrFirstOff = Il2CppLookup.ArrayDataOffset;
        int cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;

        bool ok = NativeSimd.perfopt_ff_hook_install((nuint)ffPtr) != 0;
        if (CompleteInstall(
            UserEnabled,
            ok,
            $"CheckFriendlyFire 15B prologue x64 signature mismatch at 0x{ffPtr:X}",
            applyInitialParams: () =>
            {
                NativeSimd.perfopt_ff_hook_set_max_age(_maxAgeFrames);
                if (syncOk && syncFn != IntPtr.Zero)
                {
                    NativeSimd.perfopt_ff_hook_set_sync_fn((nuint)syncFn, (nuint)syncMi);
                }
                if (muzzleGuardOk)
                {
                    var cfg = new NativeSimd.PerfOptFfGuardConfig
                    {
                        SdOwnerOff = offSdOwner,
                        SdPlayerOff = offSdPlayer,
                        SdGameWorldOff = offSdGameWorld,
                        SdShootingOff = offSdShooting,
                        BotMemoryOff = offBotMemory,
                        BotGroupOff = offBotGroup,
                        MemGoalEnemyOff = offMemGoalEnemy,
                        EnemyPersonOff = offEnemyPerson,
                        PlayerHandsOff = offPlayerHands,
                        PlayerIsDeadOff = offPlayerIsDead,
                        PlayerIdOff = offPlayerId,
                        PlayerProfileOff = offPlayerProfile,
                        PlayerAiDataOff = offPlayerAiData,
                        PlayerBonesOff = offPlayerBones,
                        ProfileInfoOff = offProfileInfo,
                        InfoSideOff = offInfoSide,
                        AiDataBotOwnerOff = offAiDataBotOwner,
                        PbWeaponRootOff = offPbWeaponRoot,
                        PbBodyTfOff = offPbBodyTf,
                        FcWeaponRootOff = offFcWeaponRoot,
                        FcFireportOff = offFcFireport,
                        GwAliveListOff = offGwAliveList,
                        ListItemsOff = offListItems,
                        ListSizeOff = offListSize,
                        ArrayFirstOff = arrFirstOff,
                        CachedPtrOff = cachedPtrOff,
                        WallLosMask = ResolveWallLosMask(),
                        PbHeadTfOff = offPbHeadTf,
                        FirearmCtrlKlass = (nuint)fcKlass,
                        AiFirearmCtrlKlass = (nuint)aiFcKlass,
                        MouseLookFn = (nuint)mlFn,
                        MouseLookMi = (nuint)mlMi,
                        TfGetPosFn = (nuint)tfPosFn,
                        TfGetPosMi = (nuint)tfPosMi,
                        BfGetPosFn = (nuint)bfPosFn,
                        BfGetPosMi = (nuint)bfPosMi,
                        FcGetWdirFn = (nuint)wdirFn,
                        FcGetWdirMi = (nuint)wdirMi,
                        AiGetWdirFn = (nuint)aiWdirFn,
                        AiGetWdirMi = (nuint)aiWdirMi,
                        LinecastFn = (nuint)lcFn,
                        LinecastMi = (nuint)lcMi,
                        SdEndShootFn = (nuint)endShootFn,
                        SdEndShootMi = (nuint)endShootMi,
                    };
                    NativeSimd.perfopt_ff_hook_set_guard_config(&cfg);
                    _muzzleGuardReady = true;
                }
                nuint reqShoot = (shootAuxOk && shootPtr != IntPtr.Zero) ? (nuint)shootPtr : 0;
                nuint reqManual = (manualAuxOk && manualPtr != IntPtr.Zero) ? (nuint)manualPtr : 0;
                if (reqShoot != 0 || reqManual != 0)
                {
                    _auxHooksInstalled = NativeSimd.perfopt_ff_aux_hooks_install(reqShoot, reqManual) != 0;
                    if (!_auxHooksInstalled)
                    {
                        guardErrors.Add($"AuxGuard prologue signature mismatch (Shoot=0x{reqShoot:X}, ManualUpdate=0x{reqManual:X})");
                    }
                    else
                    {
                        _shootAuxInstalled = reqShoot != 0;
                        _manualAuxInstalled = reqManual != 0;
                        if (_shootAuxInstalled) _shootMethod = shootMethod;
                        if (_manualAuxInstalled) _manualMethod = manualMethod;
                        RegisterCodeCaves();
                    }
                }
            },
            logInstalled: () =>
            {
                GetStats(out _, out _, out _, out nuint site);
                Plugin.Log?.LogInfo($"[BotCombatRayNativeOpt] Installed native x64 CheckFriendlyFire cache at 0x{site:X} (MaxAge={_maxAgeFrames}f, Clear0Frame=True, PreSync={(syncOk && syncFn != IntPtr.Zero)}, MuzzleGuard={_muzzleGuardReady}, AuxShoot={(_shootAuxInstalled ? "ok" : (_shootAuxYielded ? "yielded" : "off"))}, AuxManual={(_manualAuxInstalled ? "ok" : (_manualAuxYielded ? "yielded" : "off"))}, Enabled={UserEnabled}).");
                if ((!_muzzleGuardReady || (!_auxHooksInstalled && (!_shootAuxYielded || !_manualAuxYielded))) && guardErrors.Count > 0)
                {
                    Plugin.Log?.LogWarning($"[BotCombatRayNativeOpt] Guard fallback detail: {string.Join("; ", guardErrors)}");
                }
            }))
        {
            BindPrologueLateGuard(ffMethod, "ShootData.CheckFriendlyFire");
        }
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindInt("perfopt:BotCombatRayNative.MaxAgeFrames", () => MaxAgeFrames, v => MaxAgeFrames = v);
    }

    public override object CaptureSnapshot()
    {
        GetStats(out ulong hits, out ulong misses, out double hitPct, out nuint site);
        ulong mlRefreshes = 0, mChecks = 0, mBlocks = 0, allySweepBlocks = 0, shootBlocks = 0, midburstAborts = 0;
        if (IsLocallyInstalled)
        {
            NativeSimd.perfopt_ff_hook_get_guard_stats(
                &mlRefreshes,
                &mChecks,
                &mBlocks,
                &allySweepBlocks,
                &shootBlocks,
                &midburstAborts);
        }
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            muzzle_guard_ready = _muzzleGuardReady,
            aux_hooks_installed = _auxHooksInstalled,
            hits,
            misses,
            hit_pct = hitPct,
            max_age_frames = MaxAgeFrames,
            mouselook_refreshes = mlRefreshes,
            muzzle_checks = mChecks,
            muzzle_blocks = mBlocks,
            ally_sweep_blocks = allySweepBlocks,
            shoot_blocks = shootBlocks,
            midburst_aborts = midburstAborts,
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
