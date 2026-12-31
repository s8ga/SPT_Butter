using System;
using System.Collections.Generic;
using System.Reflection;
using EFT;
using HarmonyLib;
using HarmonyLib.Public.Patching;
using Il2CppInterop.Runtime.Runtime.VersionSpecific.MethodInfo;
using SPT_Butter.Core;
using SPTushonka.Reflection.Patching;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 3B.1 / v0.32.0: Suppresses idle in-raid <c>SPTushonka.Debugging</c>
/// <c>NoclipCommand.LateUpdatePatch</c> detours with 0-frame instant wakeup, plus opt-in
/// (default false) 0-patch orphaned IL2CPP Harmony detour coalescing with full
/// <c>sharedBodyGuard.Original</c> save/restore on re-patch.
/// Never touches any component on <c>BepInEx_Manager</c> (<c>SuppressIdleConfigManager</c> retired as safe no-op).
/// </summary>
internal static class IdleModHookCoalescerOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    private static volatile bool _userEnabled = true;
    private static volatile bool _suppressDebugNoclip = true;
    private static volatile bool _suppressOrphanedDetours = false;
    private static bool _lateInitDone;

    private static Type _cachedPatcherType;
    private static Il2CppPatcherMeta _cachedPatcherMeta;

    private sealed class Il2CppPatcherMeta
    {
        public FieldInfo FieldNativeDetour;
        public FieldInfo FieldOrigNativeInfo;
        public FieldInfo FieldModNativeInfo;
        public FieldInfo FieldSharedBodyGuard;
        public PropertyInfo PropGuardOriginal;
    }

    private sealed class SuspendedOrphanEntry
    {
        public MethodPatcher Patcher;
        public Il2CppPatcherMeta Meta;
        public IntPtr SavedGuardOriginal;
    }

    // SPTushonka.Debugging NoclipCommand soft-reflection state
    private static bool _noclipReady;
    private static MethodBase _playerLateUpdateMethod;
    private static MethodInfo _noclipPostfixMethod;
    private static MethodInfo _noclipToggleMethod;
    private static NoclipTogglePatch _noclipTogglePatch;
    private static FieldInfo _noclipEnabledField;
    private static MethodPatcher _noclipPatcher;
    private static Il2CppPatcherMeta _noclipMeta;
    private static IntPtr _noclipSavedGuardOriginal;
    private static bool _noclipSuspended;
    private static long _noclipSuspendCount;
    private static long _noclipRestoreCount;

    // Orphaned 0-patch HarmonyX IL2CPP detour state (opt-in, default false)
    private static readonly object _orphanLock = new();
    private static readonly Dictionary<MethodBase, SuspendedOrphanEntry> _suspendedOrphans = new();
    private static HarmonyUpdateWrapperPatch _orphanPatch;
    private static MethodInfo _updateWrapperMethod;
    private static bool _orphanPatchHealthy;
    private static long _orphanSuspendCount;
    private static long _orphanRestoreCount;

    private static string _healthDetail = "uninitialized";

    public static bool Enabled
    {
        get => _userEnabled;
        set
        {
            if (_userEnabled == value) return;
            _userEnabled = value;
            if (!value)
            {
                RestoreAll();
            }
            else if (_lateInitDone && _suppressOrphanedDetours)
            {
                ScanAndSuppressOrphanedDetours();
            }
        }
    }

    /// <summary>Retired no-op retained solely for legacy telemetry/config compatibility (never touches BepInEx_Manager).</summary>
    public static bool SuppressConfigManager
    {
        get => false;
        set { _ = value; }
    }

    public static bool SuppressDebugNoclip
    {
        get => _suppressDebugNoclip;
        set
        {
            if (_suppressDebugNoclip == value) return;
            _suppressDebugNoclip = value;
            if (!value) RestoreNoclipDetour();
        }
    }

    public static bool SuppressOrphanedDetours
    {
        get => _suppressOrphanedDetours;
        set
        {
            if (_suppressOrphanedDetours == value) return;
            _suppressOrphanedDetours = value;
            if (!value)
            {
                RestoreAllOrphanedDetours();
            }
            else if (_userEnabled && _lateInitDone)
            {
                EnsureOrphanPatchEnabled();
                ScanAndSuppressOrphanedDetours();
            }
        }
    }

    public static void Initialize(
        bool initialEnabled,
        bool suppressConfigManager = false,
        bool suppressDebugNoclip = true,
        bool suppressOrphanedDetours = false)
    {
        _ = suppressConfigManager; // Retired: never mutate BepInEx_Manager components even if legacy .cfg had true.
        _userEnabled = initialEnabled;
        _suppressDebugNoclip = suppressDebugNoclip;
        _suppressOrphanedDetours = suppressOrphanedDetours;
        _lateInitDone = false;
        _healthDetail = "deferred_until_raid";
        Plugin.Log?.LogInfo(
            $"[IdleModHookCoalescerOpt] Initialized (Enabled={initialEnabled}, SuppressConfigManager=retired, SuppressDebugNoclip=deferred/{suppressDebugNoclip}, SuppressOrphanedDetours=deferred/{suppressOrphanedDetours}).");
    }

    private static void EnsureLateInitialized()
    {
        if (_lateInitDone) return;
        _lateInitDone = true;

        TryInitDebugNoclip();
        if (_suppressOrphanedDetours)
        {
            EnsureOrphanPatchEnabled();
            if (_userEnabled)
            {
                ScanAndSuppressOrphanedDetours();
            }
        }

        _healthDetail = $"cm=retired, noclip={_noclipReady}, orphan={_orphanPatchHealthy}";
        Plugin.Log?.LogInfo(
            $"[IdleModHookCoalescerOpt] Late-bound init (SuppressConfigManager=retired, SuppressDebugNoclip={_noclipReady}/{_suppressDebugNoclip}, SuppressOrphanedDetours={_orphanPatchHealthy}/{_suppressOrphanedDetours}, initial_orphans={_orphanSuspendCount}).");
    }

    private static void TryInitDebugNoclip()
    {
        try
        {
            Assembly dbgAsm = null;
            foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
            {
                if (string.Equals(a.GetName().Name, "SPTushonka.Debugging", StringComparison.OrdinalIgnoreCase))
                {
                    dbgAsm = a;
                    break;
                }
            }
            if (dbgAsm == null) return;

            Type noclipType = dbgAsm.GetType("SPTushonka.Debugging.Commands.NoclipCommand");
            Type latePatchType = noclipType?.GetNestedType("LateUpdatePatch", BindingFlags.Public | BindingFlags.NonPublic);
            _noclipToggleMethod = noclipType?.GetMethod("Toggle", BindingFlags.Public | BindingFlags.Static, null, Type.EmptyTypes, null);
            _noclipEnabledField = noclipType?.GetField("_enabled", BindingFlags.NonPublic | BindingFlags.Static);
            _noclipPostfixMethod = latePatchType?.GetMethod("Postfix", BindingFlags.Public | BindingFlags.Static);
            _playerLateUpdateMethod = typeof(Player).GetMethod(
                nameof(Player.LateUpdate),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                Type.EmptyTypes,
                null);

            if (_noclipToggleMethod == null || _noclipEnabledField == null || _noclipPostfixMethod == null || _playerLateUpdateMethod == null)
            {
                return;
            }

            if (!IsOnlyNoclipPostfixInstalled())
            {
                Plugin.Log?.LogInfo("[IdleModHookCoalescerOpt] EFT.Player.LateUpdate has additional Harmony patches; keeping active for compatibility.");
                return;
            }

            if (!TryGetIl2CppPatcherFields(_playerLateUpdateMethod, out MethodPatcher patcher, out Il2CppPatcherMeta meta))
            {
                return;
            }

            PatchHelper.TryEnable(ref _noclipTogglePatch, "idle_mod_hooks", out _);

            _noclipPatcher = patcher;
            _noclipMeta = meta;
            _noclipReady = true;
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogDebug($"[IdleModHookCoalescerOpt] DebugNoclip init skipped: {ex.Message}");
            _noclipReady = false;
        }
    }

    private static bool IsOnlyNoclipPostfixInstalled()
    {
        if (_playerLateUpdateMethod == null || _noclipPostfixMethod == null) return false;
        var info = Harmony.GetPatchInfo(_playerLateUpdateMethod);
        return info != null
            && info.Prefixes.Count == 0
            && info.Transpilers.Count == 0
            && info.Finalizers.Count == 0
            && info.Postfixes.Count == 1
            && info.Postfixes[0].PatchMethod == _noclipPostfixMethod;
    }

    private static bool IsNoclipActive()
    {
        try
        {
            return _noclipEnabledField != null && _noclipEnabledField.GetValue(null) is bool b && b;
        }
        catch
        {
            return true;
        }
    }

    private sealed class NoclipTogglePatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod() => _noclipToggleMethod;

        [PatchPostfix]
        private static void Postfix()
        {
            if (_noclipSuspended && IsNoclipActive())
            {
                RestoreNoclipDetour();
            }
        }
    }

    private static bool TryGetIl2CppPatcherFields(MethodBase method, out MethodPatcher patcher, out Il2CppPatcherMeta meta)
    {
        patcher = null;
        meta = null;
        if (method == null) return false;

        patcher = HarmonyLib.Public.Patching.PatchManager.GetMethodPatcher(method);
        if (patcher == null) return false;

        Type pt = patcher.GetType();
        if (pt == _cachedPatcherType && _cachedPatcherMeta != null)
        {
            meta = _cachedPatcherMeta;
            return true;
        }

        const BindingFlags PrivInst = BindingFlags.NonPublic | BindingFlags.Instance;
        FieldInfo fDetour = pt.GetField("nativeDetour", PrivInst);
        FieldInfo fOrig = pt.GetField("originalNativeMethodInfo", PrivInst);
        FieldInfo fMod = pt.GetField("modifiedNativeMethodInfo", PrivInst);
        if (fDetour == null || fOrig == null || fMod == null)
        {
            return false;
        }

        FieldInfo fGuard = pt.GetField("sharedBodyGuard", PrivInst);
        PropertyInfo pGuardOrig = fGuard?.FieldType.GetProperty("Original", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);
        meta = new Il2CppPatcherMeta
        {
            FieldNativeDetour = fDetour,
            FieldOrigNativeInfo = fOrig,
            FieldModNativeInfo = fMod,
            FieldSharedBodyGuard = fGuard,
            PropGuardOriginal = pGuardOrig
        };
        _cachedPatcherType = pt;
        _cachedPatcherMeta = meta;
        return true;
    }

    private static bool TryDetachIl2CppDetour(MethodPatcher patcher, Il2CppPatcherMeta meta, out IntPtr savedGuardOriginal)
    {
        savedGuardOriginal = IntPtr.Zero;
        if (patcher == null || meta == null) return false;
        if (meta.FieldNativeDetour.GetValue(patcher) is not IDisposable detour)
        {
            return false;
        }
        if (meta.FieldOrigNativeInfo.GetValue(patcher) is not INativeMethodInfoStruct origInfo
            || meta.FieldModNativeInfo.GetValue(patcher) is not INativeMethodInfoStruct modInfo)
        {
            return false;
        }

        modInfo.MethodPointer = origInfo.MethodPointer;
        if (meta.FieldSharedBodyGuard != null && meta.PropGuardOriginal != null)
        {
            object guard = meta.FieldSharedBodyGuard.GetValue(patcher);
            if (guard != null)
            {
                if (meta.PropGuardOriginal.GetValue(guard) is IntPtr prevOrig)
                {
                    savedGuardOriginal = prevOrig;
                }
                meta.PropGuardOriginal.SetValue(guard, IntPtr.Zero);
            }
        }
        detour.Dispose();
        meta.FieldNativeDetour.SetValue(patcher, null);
        return true;
    }

    private static bool TryReattachIl2CppDetour(MethodPatcher patcher, Il2CppPatcherMeta meta, IntPtr savedGuardOriginal)
    {
        if (patcher == null) return false;
        patcher.DetourTo(null);
        if (meta?.FieldSharedBodyGuard != null && meta.PropGuardOriginal != null)
        {
            try
            {
                object guard = meta.FieldSharedBodyGuard.GetValue(patcher);
                if (guard != null
                    && meta.PropGuardOriginal.GetValue(guard) is IntPtr curOrig
                    && curOrig == IntPtr.Zero)
                {
                    IntPtr fallback = savedGuardOriginal;
                    if (fallback == IntPtr.Zero && meta.FieldOrigNativeInfo.GetValue(patcher) is INativeMethodInfoStruct origInfo)
                    {
                        fallback = origInfo.MethodPointer;
                    }
                    if (fallback != IntPtr.Zero)
                    {
                        meta.PropGuardOriginal.SetValue(guard, fallback);
                    }
                }
            }
            catch { }
        }
        return true;
    }

    private static void EnsureOrphanPatchEnabled()
    {
        if (_orphanPatchHealthy) return;
        try
        {
            Type patchFunctionsType = typeof(Harmony).Assembly.GetType("HarmonyLib.PatchFunctions");
            _updateWrapperMethod = patchFunctionsType?.GetMethod(
                "UpdateWrapper",
                BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic,
                null,
                new[] { typeof(MethodBase), typeof(PatchInfo) },
                null);
            if (_updateWrapperMethod == null)
            {
                _orphanPatchHealthy = false;
                return;
            }
            _orphanPatchHealthy = PatchHelper.TryEnable(ref _orphanPatch, "idle_mod_hooks", out _);
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogDebug($"[IdleModHookCoalescerOpt] Orphan detour coalescer init skipped: {ex.Message}");
            _orphanPatchHealthy = false;
        }
    }

    private static bool HasAnyPatches(Patches info)
    {
        if (info == null) return false;
        return (info.Prefixes?.Count ?? 0) > 0
            || (info.Postfixes?.Count ?? 0) > 0
            || (info.Transpilers?.Count ?? 0) > 0
            || (info.Finalizers?.Count ?? 0) > 0
            || (info.ILManipulators?.Count ?? 0) > 0;
    }

    private static bool HasAnyPatchInfo(PatchInfo info)
    {
        if (info == null) return false;
        return (info.prefixes?.Length ?? 0) > 0
            || (info.postfixes?.Length ?? 0) > 0
            || (info.transpilers?.Length ?? 0) > 0
            || (info.finalizers?.Length ?? 0) > 0
            || (info.ilmanipulators?.Length ?? 0) > 0;
    }

    private static void ScanAndSuppressOrphanedDetours()
    {
        try
        {
            foreach (MethodBase method in Harmony.GetAllPatchedMethods())
            {
                if (method == null) continue;
                if (_noclipSuspended && method == _playerLateUpdateMethod) continue;
                if (!HasAnyPatches(Harmony.GetPatchInfo(method)))
                {
                    TrySuspendOrphanedDetour(method);
                }
            }
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogDebug($"[IdleModHookCoalescerOpt] ScanAndSuppressOrphanedDetours skipped: {ex.Message}");
        }
    }

    private static void TrySuspendOrphanedDetour(MethodBase original)
    {
        if (original == null) return;
        lock (_orphanLock)
        {
            if (_suspendedOrphans.ContainsKey(original)) return;
        }

        try
        {
            if (!TryGetIl2CppPatcherFields(original, out MethodPatcher patcher, out Il2CppPatcherMeta meta))
            {
                return;
            }

            bool detached = false;
            lock (_orphanLock)
            {
                if (_suspendedOrphans.ContainsKey(original)) return;
                if (TryDetachIl2CppDetour(patcher, meta, out IntPtr savedGuard))
                {
                    _suspendedOrphans[original] = new SuspendedOrphanEntry
                    {
                        Patcher = patcher,
                        Meta = meta,
                        SavedGuardOriginal = savedGuard
                    };
                    _orphanSuspendCount++;
                    detached = true;
                }
            }
            if (detached)
            {
                Plugin.Log?.LogDebug($"[IdleModHookCoalescerOpt] Suspended 0-patch orphaned IL2CPP detour: {original.DeclaringType?.Name}.{original.Name}");
            }
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogDebug($"[IdleModHookCoalescerOpt] TrySuspendOrphanedDetour({original.Name}) skipped cleanly: {ex.Message}");
        }
    }

    private static void RestoreOrphanedDetour(MethodBase original)
    {
        if (original == null) return;
        SuspendedOrphanEntry entry;
        lock (_orphanLock)
        {
            if (!_suspendedOrphans.TryGetValue(original, out entry)) return;
            _suspendedOrphans.Remove(original);
        }

        try
        {
            if (TryReattachIl2CppDetour(entry.Patcher, entry.Meta, entry.SavedGuardOriginal))
            {
                _orphanRestoreCount++;
            }
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogWarning($"[IdleModHookCoalescerOpt] RestoreOrphanedDetour({original.Name}) failed: {ex.Message}");
        }
    }

    private static void RestoreAllOrphanedDetours()
    {
        List<KeyValuePair<MethodBase, SuspendedOrphanEntry>> snapshot;
        lock (_orphanLock)
        {
            if (_suspendedOrphans.Count == 0) return;
            snapshot = new List<KeyValuePair<MethodBase, SuspendedOrphanEntry>>(_suspendedOrphans);
            _suspendedOrphans.Clear();
        }

        foreach (KeyValuePair<MethodBase, SuspendedOrphanEntry> kv in snapshot)
        {
            try
            {
                if (TryReattachIl2CppDetour(kv.Value.Patcher, kv.Value.Meta, kv.Value.SavedGuardOriginal))
                {
                    _orphanRestoreCount++;
                }
            }
            catch (Exception ex)
            {
                Plugin.Log?.LogWarning($"[IdleModHookCoalescerOpt] RestoreOrphanedDetour({kv.Key?.Name}) failed: {ex.Message}");
            }
        }
    }

    private sealed class HarmonyUpdateWrapperPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod() => _updateWrapperMethod;

        [PatchPrefix]
        private static void Prefix(MethodBase original, PatchInfo patchInfo)
        {
            if (original != null && HasAnyPatchInfo(patchInfo))
            {
                RestoreOrphanedDetour(original);
            }
        }

        [PatchPostfix]
        private static void Postfix(MethodBase original, PatchInfo patchInfo)
        {
            if (!_userEnabled || !_suppressOrphanedDetours || original == null)
            {
                return;
            }
            if (!HasAnyPatchInfo(patchInfo))
            {
                TrySuspendOrphanedDetour(original);
            }
        }
    }

    private static void SuspendNoclipDetour()
    {
        if (_noclipSuspended || !_noclipReady || _noclipPatcher == null || _noclipMeta == null || IsNoclipActive() || !IsOnlyNoclipPostfixInstalled())
        {
            return;
        }
        try
        {
            if (TryDetachIl2CppDetour(_noclipPatcher, _noclipMeta, out IntPtr savedGuard))
            {
                _noclipSavedGuardOriginal = savedGuard;
                _noclipSuspended = true;
                _noclipSuspendCount++;
            }
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogWarning($"[IdleModHookCoalescerOpt] SuspendNoclipDetour failed cleanly: {ex.Message}");
            _noclipReady = false;
        }
    }

    private static void RestoreNoclipDetour()
    {
        if (!_noclipSuspended || _noclipPatcher == null) return;
        try
        {
            TryReattachIl2CppDetour(_noclipPatcher, _noclipMeta, _noclipSavedGuardOriginal);
            _noclipSavedGuardOriginal = IntPtr.Zero;
            _noclipSuspended = false;
            _noclipRestoreCount++;
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogWarning($"[IdleModHookCoalescerOpt] RestoreNoclipDetour failed: {ex.Message}");
            _noclipSuspended = false;
        }
    }

    public static void OnRaidUpdate(int frame)
    {
        if (PerfOptFrameDriver.IsHeadless) return;

        EnsureLateInitialized();

        if (_noclipReady)
        {
            bool wantSuspendNoclip = _userEnabled && _suppressDebugNoclip && !IsNoclipActive();
            if (wantSuspendNoclip)
            {
                if (!_noclipSuspended) SuspendNoclipDetour();
            }
            else if (_noclipSuspended)
            {
                RestoreNoclipDetour();
            }
        }
    }

    private static void RestoreAll()
    {
        RestoreNoclipDetour();
        RestoreAllOrphanedDetours();
    }

    public static void OnRaidExit() { }

    public static void Shutdown()
    {
        _userEnabled = false;
        RestoreAll();
        PatchHelper.SafeDisable(ref _noclipTogglePatch);
        PatchHelper.SafeDisable(ref _orphanPatch);
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "idle_mod_hooks";
        public bool Enabled { get => IdleModHookCoalescerOpt.Enabled; set => IdleModHookCoalescerOpt.Enabled = value; }
        public bool IsHealthy => true;
        public string HealthDetail => _healthDetail;
        public void OnRaidUpdate(int frame) => IdleModHookCoalescerOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => IdleModHookCoalescerOpt.OnRaidExit();
        public void Shutdown() => IdleModHookCoalescerOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:IdleModHooks.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:IdleModHooks.SuppressConfigManager", () => SuppressConfigManager, v => SuppressConfigManager = v);
            mutators.BindBool("perfopt:IdleModHooks.SuppressDebugNoclip", () => SuppressDebugNoclip, v => SuppressDebugNoclip = v);
            mutators.BindBool("perfopt:IdleModHooks.SuppressOrphanedDetours", () => SuppressOrphanedDetours, v => SuppressOrphanedDetours = v);
        }

        public object CaptureSnapshot()
        {
            int suspendedOrphansNow;
            lock (_orphanLock)
            {
                suspendedOrphansNow = _suspendedOrphans.Count;
            }
            return new
            {
                enabled = Enabled,
                healthy = true,
                cm_ready = false,
                suppress_cm = false,
                cm_retired = true,
                noclip_ready = _noclipReady,
                suppress_noclip = SuppressDebugNoclip,
                noclip_suspended_now = _noclipSuspended,
                noclip_suspend_count = _noclipSuspendCount,
                noclip_restore_count = _noclipRestoreCount,
                suppress_orphaned_detours = SuppressOrphanedDetours,
                orphan_patch_healthy = _orphanPatchHealthy,
                orphan_suspended_now = suspendedOrphansNow,
                orphan_suspend_count = _orphanSuspendCount,
                orphan_restore_count = _orphanRestoreCount
            };
        }
    }
}
