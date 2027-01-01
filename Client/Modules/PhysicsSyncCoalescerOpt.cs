using System;
using System.Collections.Generic;
using System.Reflection;
using BepInEx.Logging;
using EFT;
using EFT.Ballistics;
using EFT.InventoryLogic;
using Il2CppInterop.Runtime;
using Il2CppInterop.Runtime.Injection;
using Il2CppInterop.Runtime.InteropTypes.Arrays;
using SPT_Butter.Core;
using SPT_Butter.Diagnostics;
using SPT_Butter.Interop;
using SPTushonka.Reflection.Patching;
using UnityEngine;
using UnityEngine.LowLevel;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 2A.4 / Wave 6 P0: Coalesces redundant intra-frame implicit PhysX <c>SyncTransforms</c> barriers
/// (<c>UnityPlayer.dll+0xCF3650</c>) by disabling <c>Physics.autoSyncTransforms</c> during
/// active non-headless raids and replacing them with:
/// 1. A single 50 Hz post-<c>FixedUpdate</c> <c>Physics.SyncTransforms()</c> at the start of <c>EarlyUpdate</c>
///    (re-injected idempotently via a <c>PlayerLoop.SetPlayerLoop</c> hook and guarded by a 2-frame watchdog);
/// 2. A 0-frame pre-shot ballistics guard;
/// 3. Native <c>Player.ArmsLateUpdate</c> <c>Simulation.SyncTransforms (0x1D02F20)</c> elision for AI, same-frame duplicates,
///    and non-wall-clipped LocalPlayer frames (waking immediately when <c>OverlapLn</c> reports overlap).
/// </summary>
internal static unsafe class PhysicsSyncCoalescerOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    private const uint ArmsScanLen = 0x160u;

    private static readonly NativeHookGroup Hooks = new();
    private static readonly NativeHookSlot _armsSyncSlot = Hooks.AddSlot(
        "Player.ArmsLateUpdate(SyncTransforms)",
        en => NativeSimd.perfopt_arms_sync_elide_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_arms_sync_elide_uninstall,
        caves: ("ArmsSyncElideStub", NativeSimd.perfopt_arms_sync_elide_get_cave));

    private static bool _userEnabled = true;
    private static bool _elideAiArmsEnabled;
    private static int _localArmsSyncStride = 0;
    private static bool _raidActive;
    private static bool _shuttingDown;
    private static bool _loopInjected;
    private static bool _inOwnSetPlayerLoop;
    private static bool _autoSyncDisabled;
    private static bool _watchdogTripped;
    private static bool _syncedOnceThisRaid;
    private static uint _lastSyncedFixedEpoch;
    private static int _raidUpdateFrames;
    private static long _raidPhaseSyncsAtEnter;
    private static bool _savedAutoSync = true;
    private static readonly List<string> _t0Errors = new(4);

    private static PlayerLoopSystem _origPlayerLoop;
    private static bool _hasOrigLoop;

    // Keep managed and native IL2CPP delegates rooted for process lifetime.
    private static Action _earlyUpdateManaged;
    private static PlayerLoopSystem.UpdateFunction _earlyUpdateFn;
    private static bool _useNativeEarlyUpdate;
    private static nuint _earlyUpdateFnSlot;
    private static int _maxShotSyncsPerFrame = 1;

    private static ShootShotPatch _shootShotPatch;
    private static ShootParamsPatch _shootParamsPatch;
    private static SetPlayerLoopPatch _setPlayerLoopPatch;

    private static int _lastShotSyncFrame = -1;
    private static int _shotSyncsThisFrame;
    private static long _phaseSyncCount;
    private static long _shotSyncCount;
    private static long _reinjectCount;

    public static bool Enabled
    {
        get => _userEnabled;
        set
        {
            if (_userEnabled == value) return;
            _userEnabled = value;
            ApplyRuntimeState();
        }
    }

    public static bool ElideAiArmsSync
    {
        get => _elideAiArmsEnabled;
        set
        {
            if (_elideAiArmsEnabled == value) return;
            _elideAiArmsEnabled = value;
            ApplyRuntimeState();
        }
    }

    public static int LocalArmsSyncStride
    {
        get => _localArmsSyncStride;
        set
        {
            int clamped = Math.Clamp(value, 0, 8);
            if (_localArmsSyncStride == clamped) return;
            _localArmsSyncStride = clamped;
            ApplyRuntimeState();
        }
    }

    public static int MaxShotSyncsPerFrame
    {
        get => _maxShotSyncsPerFrame;
        set => _maxShotSyncsPerFrame = Math.Clamp(value, 1, 4);
    }

    public static bool IsHealthy => Hooks.IsHealthy;
    public static string HealthDetail => Hooks.HealthDetail;

    public static void Initialize(bool initialEnabled, bool initialElideAiArms, int initialLocalArmsSyncStride = 0, int maxShotSyncsPerFrame = 1)
    {
        _userEnabled = initialEnabled;
        _elideAiArmsEnabled = initialElideAiArms;
        _localArmsSyncStride = Math.Clamp(initialLocalArmsSyncStride, 0, 8);
        _maxShotSyncsPerFrame = Math.Clamp(maxShotSyncsPerFrame, 1, 4);
        _shuttingDown = false;
        _t0Errors.Clear();

        InitNativeEarlyUpdate(_t0Errors);

        // Inject single 50 Hz EarlyUpdate post-FixedUpdate boundary + idempotent PlayerLoop.SetPlayerLoop guard.
        TryInjectPlayerLoop(_t0Errors);
        if (!PatchHelper.TryEnable(ref _setPlayerLoopPatch, "phys_sync_coalescer", out string loopPatchErr))
        {
            _t0Errors.Add($"SetPlayerLoopPatch: {loopPatchErr}");
        }

        // 0-frame ballistics hitbox guard patches.
        if (!PatchHelper.TryEnable(ref _shootShotPatch, "phys_sync_coalescer", out string shotErr))
        {
            _t0Errors.Add($"ShootShotPatch: {shotErr}");
        }
        if (!PatchHelper.TryEnable(ref _shootParamsPatch, "phys_sync_coalescer", out string paramsErr))
        {
            _t0Errors.Add($"ShootParamsPatch: {paramsErr}");
        }

        Hooks.PrepareDeferred();
        ApplyRuntimeState();
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!Hooks.TryBeginDeferredInstall())
        {
            return;
        }

        var errors = new List<string>(_t0Errors);

        // Native dual-callsite ArmsLateUpdate -> PhysicsExtensions.Simulation.SyncTransforms (0x1D02F20)
        _armsSyncSlot.InstallMidFunction(
            typeof(Player),
            nameof(Player.ArmsLateUpdate),
            new[] { typeof(float) },
            (armsPtr, _, errs) =>
            {
                if (!Il2CppLookup.TryGetDirectMethod(
                        typeof(PhysicsExtensions.Simulation),
                        nameof(PhysicsExtensions.Simulation.SyncTransforms),
                        Type.EmptyTypes,
                        out _,
                        out IntPtr simSyncPtr,
                        errs)
                    || simSyncPtr == IntPtr.Zero)
                {
                    return false;
                }
                return NativeSimd.perfopt_arms_sync_elide_install((nuint)armsPtr, ArmsScanLen, (nuint)simSyncPtr) != 0;
            },
            "ArmsLateUpdate dual SyncTransforms (33 C9 E8 -> 0x1D02F20) scan mismatch",
            errors);

        Hooks.FinalizeInstall(errors, customHealthy: () => _armsSyncSlot.IsHealthy || _loopInjected);
        if (errors.Count > 0)
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [phys_sync_coalescer] Partial init: {Hooks.HealthDetail}");
        }

        ApplyRuntimeState();
    }

    private static void InitNativeEarlyUpdate(List<string> errors)
    {
        _useNativeEarlyUpdate = false;
        _earlyUpdateFnSlot = 0;
        if (Il2CppLookup.TryGetDirectMethod(typeof(Physics), nameof(Physics.SyncTransforms), Type.EmptyTypes, out _, out IntPtr fnSync, errors)
            && fnSync != IntPtr.Zero)
        {
            IntPtr fnFrameCount = IntPtr.Zero;
            Il2CppLookup.TryGetDirectMethod(typeof(Time), "get_frameCount", Type.EmptyTypes, out _, out fnFrameCount, null);
            nuint slot = NativeSimd.perfopt_phys_sync_early_get_fn_slot();
            if (slot != 0)
            {
                NativeSimd.perfopt_phys_sync_early_init((nuint)fnSync, (nuint)fnFrameCount);
                _earlyUpdateFnSlot = slot;
                _useNativeEarlyUpdate = true;
            }
        }
    }

    private static long GetPhaseSyncCount()
    {
        long count = _phaseSyncCount;
        if (_useNativeEarlyUpdate)
        {
            ulong nSyncs = 0;
            NativeSimd.perfopt_phys_sync_early_get_stats(&nSyncs, null, null);
            count += (long)nSyncs;
        }
        return count;
    }

    public static void SetRaidActive(bool active)
    {
        bool entering = active && !_raidActive;
        _raidActive = active;
        if (entering)
        {
            _syncedOnceThisRaid = false;
            _raidUpdateFrames = 0;
            _raidPhaseSyncsAtEnter = GetPhaseSyncCount();
            _watchdogTripped = false;
            EnsureCurrentPlayerLoopInjected();
        }
        if (_useNativeEarlyUpdate)
        {
            NativeSimd.perfopt_phys_sync_early_set_state(active ? 1 : 0, _userEnabled ? 1 : 0, entering ? 1 : 0);
        }
        if (_armsSyncSlot.IsLocallyInstalled)
        {
            NativeSimd.perfopt_arms_sync_elide_set_raid_active(active ? 1 : 0);
        }
        ApplyRuntimeState();
    }

    public static void OnRaidUpdate(int frame)
    {
        if (!_raidActive || !_userEnabled) return;

        _raidUpdateFrames++;
        if (_autoSyncDisabled && !_watchdogTripped && _raidUpdateFrames >= 3 && GetPhaseSyncCount() == _raidPhaseSyncsAtEnter)
        {
            _watchdogTripped = true;
            try
            {
                Physics.SyncTransforms();
                Physics.autoSyncTransforms = _savedAutoSync;
            }
            catch { }
            _autoSyncDisabled = false;
            ApplyRuntimeState();
            Plugin.Log?.LogWarning(
                $"[PhysicsSyncCoalescerOpt] Watchdog tripped on raid frame #{_raidUpdateFrames}: 0 EarlyUpdate phase syncs observed; restored Physics.autoSyncTransforms={_savedAutoSync}.");
            return;
        }

        if (_armsSyncSlot.IsLocallyInstalled && !PerfOptFrameDriver.IsHeadless)
        {
            bool canElideUnclipped = _autoSyncDisabled
                && !_watchdogTripped
                && OverlapLnNativeOpt.Instance.Enabled
                && OverlapLnNativeOpt.Instance.Installed;
            NativeSimd.perfopt_arms_sync_elide_set_elide_unclipped_local(canElideUnclipped ? 1 : 0);
        }
    }

    public static void OnRaidExit()
    {
        SetRaidActive(false);
        if (_useNativeEarlyUpdate)
        {
            NativeSimd.perfopt_phys_sync_early_set_state(0, _userEnabled ? 1 : 0, 1);
        }
        _lastShotSyncFrame = -1;
        _shotSyncsThisFrame = 0;
        _syncedOnceThisRaid = false;
        _raidUpdateFrames = 0;
        _watchdogTripped = false;
    }

    public static void Shutdown()
    {
        _shuttingDown = true;
        _userEnabled = false;
        _elideAiArmsEnabled = false;
        _raidActive = false;
        ApplyRuntimeState();

        Hooks.ShutdownAll();

        PatchHelper.SafeDisable(ref _setPlayerLoopPatch);
        PatchHelper.SafeDisable(ref _shootShotPatch);
        PatchHelper.SafeDisable(ref _shootParamsPatch);

        if (_loopInjected && _hasOrigLoop)
        {
            _inOwnSetPlayerLoop = true;
            try { PlayerLoop.SetPlayerLoop(_origPlayerLoop); } catch { }
            finally { _inOwnSetPlayerLoop = false; }
            _loopInjected = false;
            _hasOrigLoop = false;
        }
    }

    public static void TryRegisterCodeCavesWithTelemetry() => Hooks.RegisterAllCaves();

    private static void ApplyRuntimeState()
    {
        bool wantDisableAutoSync = _raidActive && _userEnabled && _loopInjected && !_watchdogTripped;
        if (wantDisableAutoSync)
        {
            if (!_autoSyncDisabled)
            {
                try
                {
                    _savedAutoSync = Physics.autoSyncTransforms;
                    Physics.autoSyncTransforms = false;
                    _autoSyncDisabled = true;
                }
                catch { }
            }
        }
        else if (_autoSyncDisabled)
        {
            try
            {
                Physics.SyncTransforms();
                Physics.autoSyncTransforms = _savedAutoSync;
            }
            catch { }
            _autoSyncDisabled = false;
        }

        if (_useNativeEarlyUpdate)
        {
            NativeSimd.perfopt_phys_sync_early_set_state(_raidActive ? 1 : 0, _userEnabled ? 1 : 0, 0);
        }

        if (_armsSyncSlot.IsLocallyInstalled)
        {
            bool canElideUnclipped = _raidActive
                && _userEnabled
                && _autoSyncDisabled
                && !_watchdogTripped
                && OverlapLnNativeOpt.Instance.Enabled
                && OverlapLnNativeOpt.Instance.Installed
                && !PerfOptFrameDriver.IsHeadless;
            NativeSimd.perfopt_arms_sync_elide_set_elide_ai(_elideAiArmsEnabled ? 1 : 0);
            NativeSimd.perfopt_arms_sync_elide_set_local_stride(_localArmsSyncStride);
            NativeSimd.perfopt_arms_sync_elide_set_elide_unclipped_local(canElideUnclipped ? 1 : 0);
            _armsSyncSlot.SetGate(
                _raidActive && _userEnabled && (_elideAiArmsEnabled || _localArmsSyncStride == 0 || _localArmsSyncStride > 1 || canElideUnclipped) && !PerfOptFrameDriver.IsHeadless);
        }
    }

    private static void OnEarlyUpdateSync()
    {
        if (!_raidActive || !_userEnabled) return;
        uint curEpoch = NativeSimd.perfopt_get_fixed_update_epoch();
        if (!_syncedOnceThisRaid || curEpoch != _lastSyncedFixedEpoch)
        {
            _syncedOnceThisRaid = true;
            _lastSyncedFixedEpoch = curEpoch;
            Physics.SyncTransforms();
            if (_armsSyncSlot.IsLocallyInstalled && !PerfOptFrameDriver.IsHeadless)
            {
                NativeSimd.perfopt_arms_sync_elide_notify_manual_sync((uint)Time.frameCount);
            }
            _phaseSyncCount++;
        }
    }

    private static void PreShotSyncGuard()
    {
        if (!_raidActive || !_userEnabled) return;
        int frame = Time.frameCount;
        if (frame != _lastShotSyncFrame)
        {
            _lastShotSyncFrame = frame;
            _shotSyncsThisFrame = 1;
            Physics.SyncTransforms();
            if (_armsSyncSlot.IsLocallyInstalled && !PerfOptFrameDriver.IsHeadless) NativeSimd.perfopt_arms_sync_elide_notify_manual_sync((uint)frame);
            _shotSyncCount++;
            return;
        }
        if (_shotSyncsThisFrame < _maxShotSyncsPerFrame)
        {
            _shotSyncsThisFrame++;
            Physics.SyncTransforms();
            if (_armsSyncSlot.IsLocallyInstalled && !PerfOptFrameDriver.IsHeadless) NativeSimd.perfopt_arms_sync_elide_notify_manual_sync((uint)frame);
            _shotSyncCount++;
        }
    }

    private static void EnsureEarlyDelegateInitialized(out Il2CppSystem.Type tagType)
    {
        if (!ClassInjector.IsTypeRegisteredInIl2Cpp<PerfOptPhysSyncLoopTag>())
        {
            ClassInjector.RegisterTypeInIl2Cpp<PerfOptPhysSyncLoopTag>();
        }
        tagType = Il2CppType.Of<PerfOptPhysSyncLoopTag>();
        if (_earlyUpdateManaged == null)
        {
            _earlyUpdateManaged = OnEarlyUpdateSync;
            _earlyUpdateFn = _earlyUpdateManaged;
        }
    }

    private static bool ContainsTag(Il2CppReferenceArray<PlayerLoopSystem> subs, Il2CppSystem.Type tagType)
    {
        if (subs == null || tagType == null) return false;
        IntPtr tagPtr = tagType.Pointer;
        string tagName = tagType.FullName;
        for (int i = 0; i < subs.Length; i++)
        {
            Il2CppSystem.Type t = subs[i].type;
            if (t == null) continue;
            if (t.Pointer == tagPtr || string.Equals(t.FullName, tagName, StringComparison.Ordinal))
            {
                return true;
            }
        }
        return false;
    }

    private static bool TryBuildInjectedLoop(PlayerLoopSystem srcLoop, out PlayerLoopSystem outLoop, out bool alreadyPresent, out string error)
    {
        outLoop = srcLoop;
        alreadyPresent = false;
        error = null;

        EnsureEarlyDelegateInitialized(out Il2CppSystem.Type tagType);
        var topSubs = srcLoop.subSystemList;
        if (topSubs == null || topSubs.Length == 0)
        {
            error = "Empty PlayerLoop top subSystemList";
            return false;
        }

        int earlyIdx = -1;
        int preUpdateIdx = -1;
        for (int i = 0; i < topSubs.Length; i++)
        {
            string tName = topSubs[i].type?.FullName;
            if (tName == "UnityEngine.PlayerLoop.EarlyUpdate") earlyIdx = i;
            else if (tName == "UnityEngine.PlayerLoop.PreUpdate") preUpdateIdx = i;
        }

        int targetIdx = earlyIdx >= 0 ? earlyIdx : preUpdateIdx;
        if (targetIdx < 0)
        {
            error = "PlayerLoop EarlyUpdate and PreUpdate phases missing";
            return false;
        }

        var targetSubs = topSubs[targetIdx].subSystemList;
        if (ContainsTag(targetSubs, tagType))
        {
            alreadyPresent = true;
            return true;
        }

        var clonedTop = new Il2CppReferenceArray<PlayerLoopSystem>(topSubs.Length);
        for (int i = 0; i < topSubs.Length; i++)
        {
            PlayerLoopSystem phase = topSubs[i];
            if (i == targetIdx)
            {
                int oldLen = targetSubs != null ? targetSubs.Length : 0;
                var newSubs = new Il2CppReferenceArray<PlayerLoopSystem>(oldLen + 1);
                newSubs[0] = _useNativeEarlyUpdate
                    ? new PlayerLoopSystem
                    {
                        type = tagType,
                        updateFunction = (IntPtr)_earlyUpdateFnSlot
                    }
                    : new PlayerLoopSystem
                    {
                        type = tagType,
                        updateDelegate = _earlyUpdateFn
                    };
                for (int j = 0; j < oldLen; j++)
                {
                    newSubs[j + 1] = targetSubs[j];
                }
                phase.subSystemList = newSubs;
            }
            clonedTop[i] = phase;
        }

        outLoop = new PlayerLoopSystem
        {
            type = srcLoop.type,
            subSystemList = clonedTop,
            updateDelegate = srcLoop.updateDelegate,
            updateFunction = srcLoop.updateFunction,
            loopConditionFunction = srcLoop.loopConditionFunction
        };
        return true;
    }

    private static void TryInjectPlayerLoop(List<string> errors)
    {
        try
        {
            PlayerLoopSystem cur = PlayerLoop.GetCurrentPlayerLoop();
            _origPlayerLoop = cur;
            _hasOrigLoop = true;

            if (!TryBuildInjectedLoop(cur, out PlayerLoopSystem injected, out bool alreadyPresent, out string err))
            {
                errors.Add(err);
                return;
            }

            if (!alreadyPresent)
            {
                _inOwnSetPlayerLoop = true;
                try
                {
                    PlayerLoop.SetPlayerLoop(injected);
                }
                finally
                {
                    _inOwnSetPlayerLoop = false;
                }
            }
            _loopInjected = true;
        }
        catch (Exception ex)
        {
            _loopInjected = false;
            errors.Add($"PlayerLoop inject failed: {ex.Message}");
        }
    }

    private static void EnsureCurrentPlayerLoopInjected()
    {
        if (_inOwnSetPlayerLoop || _shuttingDown) return;
        _inOwnSetPlayerLoop = true;
        try
        {
            PlayerLoopSystem cur = PlayerLoop.GetCurrentPlayerLoop();
            if (!TryBuildInjectedLoop(cur, out PlayerLoopSystem injected, out bool alreadyPresent, out _))
            {
                return;
            }
            _origPlayerLoop = cur;
            _hasOrigLoop = true;
            if (!alreadyPresent)
            {
                PlayerLoop.SetPlayerLoop(injected);
                _reinjectCount++;
            }
            _loopInjected = true;
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogWarning($"[PhysicsSyncCoalescerOpt] PlayerLoop ensure failed: {ex.Message}");
        }
        finally
        {
            _inOwnSetPlayerLoop = false;
        }
    }

    private sealed class PerfOptPhysSyncLoopTag : Il2CppSystem.Object
    {
        public PerfOptPhysSyncLoopTag(IntPtr ptr) : base(ptr) { }
    }

    private sealed class SetPlayerLoopPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
        {
            return typeof(PlayerLoop).GetMethod(
                nameof(PlayerLoop.SetPlayerLoop),
                BindingFlags.Public | BindingFlags.Static,
                null,
                new[] { typeof(PlayerLoopSystem) },
                null);
        }

        [PatchPrefix]
        private static bool Prefix(PlayerLoopSystem loop)
        {
            if (_inOwnSetPlayerLoop || _shuttingDown) return true;
            _origPlayerLoop = loop;
            _hasOrigLoop = true;
            if (!TryBuildInjectedLoop(loop, out PlayerLoopSystem injected, out bool alreadyPresent, out _))
            {
                return true;
            }
            if (alreadyPresent)
            {
                _loopInjected = true;
                return true;
            }
            _inOwnSetPlayerLoop = true;
            try
            {
                PlayerLoop.SetPlayerLoop(injected);
                _loopInjected = true;
                _reinjectCount++;
            }
            finally
            {
                _inOwnSetPlayerLoop = false;
            }
            return false;
        }
    }

    private sealed class ShootShotPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
        {
            MethodInfo[] methods = typeof(BallisticsCalculator).GetMethods(
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly);
            for (int i = 0; i < methods.Length; i++)
            {
                MethodInfo m = methods[i];
                if (!m.Name.EndsWith("Shoot", StringComparison.Ordinal)) continue;
                ParameterInfo[] ps = m.GetParameters();
                if (ps.Length == 1 && ps[0].ParameterType == typeof(Shot))
                {
                    return m;
                }
            }
            return null;
        }

        [PatchPrefix]
        private static void Prefix()
        {
            PreShotSyncGuard();
        }
    }

    private sealed class ShootParamsPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
        {
            MethodInfo[] methods = typeof(BallisticsCalculator).GetMethods(
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly);
            for (int i = 0; i < methods.Length; i++)
            {
                MethodInfo m = methods[i];
                if (!m.Name.EndsWith("Shoot", StringComparison.Ordinal)) continue;
                ParameterInfo[] ps = m.GetParameters();
                if (ps.Length == 9
                    && ps[0].ParameterType == typeof(Ammo)
                    && ps[8].ParameterType == typeof(bool))
                {
                    return m;
                }
            }
            return null;
        }

        [PatchPrefix]
        private static void Prefix()
        {
            PreShotSyncGuard();
        }
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "phys_sync_coalescer";
        public bool Enabled { get => PhysicsSyncCoalescerOpt.Enabled; set => PhysicsSyncCoalescerOpt.Enabled = value; }
        public bool IsHealthy => PhysicsSyncCoalescerOpt.IsHealthy;
        public string HealthDetail => PhysicsSyncCoalescerOpt.HealthDetail;
        public int ActiveNativeHookCount => Hooks.ActiveNativeHookCount;
        public void SetRaidActive(bool inRaid) => PhysicsSyncCoalescerOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => PhysicsSyncCoalescerOpt.TryRegisterCodeCavesWithTelemetry();
        public void InstallDeferredNativeHooks() => PhysicsSyncCoalescerOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) => PhysicsSyncCoalescerOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => PhysicsSyncCoalescerOpt.OnRaidExit();
        public void Shutdown() => PhysicsSyncCoalescerOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:PhysSyncCoalesce.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:PhysSyncCoalesce.ElideAiArmsSync", () => ElideAiArmsSync, v => ElideAiArmsSync = v);
            mutators.BindInt("perfopt:PhysSyncCoalesce.LocalArmsSyncStride", () => LocalArmsSyncStride, v => LocalArmsSyncStride = v);
            mutators.BindInt("perfopt:PhysSyncCoalesce.MaxShotSyncsPerFrame", () => MaxShotSyncsPerFrame, v => MaxShotSyncsPerFrame = v);
        }

        public object CaptureSnapshot()
        {
            ulong elided = 0, execd = 0, total = 0;
            nuint s0 = 0, s1 = 0;
            bool armsInstalled = _armsSyncSlot.IsLocallyInstalled;
            if (armsInstalled)
            {
                NativeSimd.perfopt_arms_sync_elide_get_stats(&elided, &execd, &total, &s0, &s1);
            }
            ulong earlyCalls = 0, earlyEpochSkips = 0;
            if (_useNativeEarlyUpdate)
            {
                NativeSimd.perfopt_phys_sync_early_get_stats(null, &earlyCalls, &earlyEpochSkips);
            }
            bool canElideUnclipped = _raidActive
                && _userEnabled
                && _autoSyncDisabled
                && !_watchdogTripped
                && OverlapLnNativeOpt.Instance.Enabled
                && OverlapLnNativeOpt.Instance.Installed;
            return new
            {
                enabled = Enabled,
                healthy = IsHealthy,
                elide_ai_arms_sync = ElideAiArmsSync,
                elide_unclipped_local = canElideUnclipped,
                local_arms_sync_stride = LocalArmsSyncStride,
                max_shot_syncs_per_frame = MaxShotSyncsPerFrame,
                local_sync_mode = LocalArmsSyncStride == 0 ? "AutoEpoch" : "ManualStride",
                fixed_epoch = NativeSimd.perfopt_get_fixed_update_epoch(),
                loop_injected = _loopInjected,
                native_early_update = _useNativeEarlyUpdate,
                early_calls = earlyCalls,
                early_epoch_skips = earlyEpochSkips,
                reinject_count = _reinjectCount,
                auto_sync_disabled = _autoSyncDisabled,
                watchdog_tripped = _watchdogTripped,
                phase_syncs = GetPhaseSyncCount(),
                shot_syncs = _shotSyncCount,
                arms_sync_installed = armsInstalled,
                arms_sync_elided = elided,
                arms_sync_executed = execd,
                arms_sync_total = total,
                arms_sync_sites = s0 != 0 ? new[] { $"0x{s0:X}", $"0x{s1:X}" } : Array.Empty<string>()
            };
        }
    }
}
