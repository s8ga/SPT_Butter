using System;
using System.Collections.Generic;
using System.Reflection;
using BepInEx.Unity.IL2CPP;
using EFT;
using HarmonyLib;
using HarmonyLib.Public.Patching;
using Il2CppInterop.Runtime;
using Il2CppInterop.Runtime.Runtime.VersionSpecific.MethodInfo;
using SPT_Butter.Core;
using SPTushonka.Reflection.Patching;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 3B.1: Suppresses idle BepInEx Reverse-PInvoke / IMGUI shells during active raids
/// with 0-frame instant wakeup and full feature parity:
/// - `ConfigurationManager`: suspends `ConfigurationManagerBehaviour` while `!DisplayingWindow`,
///   invoking `ConfigurationManager.Update()` synchronously whenever `Input.anyKeyDown` or
///   `DisplayingWindow` becomes true (F12 opens on the exact same frame).
/// - `SPTushonka.Debugging`: suspends `NoclipCommand.LateUpdatePatch`'s `EFT.Player.LateUpdate`
///   Harmony detour ONLY when it is the sole Postfix on `EFT.Player.LateUpdate` and
///   `NoclipCommand._enabled == false`, cleanly re-attaching it the instant `noclip` toggles on.
/// </summary>
internal static class IdleModHookCoalescerOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    private static volatile bool _userEnabled = true;
    private static volatile bool _suppressConfigManager = true;
    private static volatile bool _suppressDebugNoclip = true;
    private static volatile bool _suppressOrphanedDetours = true;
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

    // ConfigurationManager soft-reflection state
    private static bool _cmReady;
    private static Behaviour _cmBehaviour;
    private static Func<bool> _cmGetDisplaying;
    private static Action _cmUpdate;
    private static MethodInfo _cmSetDisplayingMethod;
    private static CmDisplayingSetPatch _cmSetPatch;
    private static bool _cmSuppressed;
    private static long _cmSuppressFrames;

    // SPTushonka.Debugging NoclipCommand soft-reflection state
    private static bool _noclipReady;
    private static MethodBase _playerLateUpdateMethod;
    private static MethodInfo _noclipPostfixMethod;
    private static MethodInfo _noclipToggleMethod;
    private static NoclipTogglePatch _noclipTogglePatch;
    private static FieldInfo _noclipEnabledField;
    private static MethodPatcher _noclipPatcher;
    private static Il2CppPatcherMeta _noclipMeta;
    private static bool _noclipSuspended;
    private static long _noclipSuspendCount;
    private static long _noclipRestoreCount;

    // Orphaned 0-patch HarmonyX IL2CPP detour state
    private static readonly object _orphanLock = new();
    private static readonly Dictionary<MethodBase, MethodPatcher> _suspendedOrphans = new();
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

    public static bool SuppressConfigManager
    {
        get => _suppressConfigManager;
        set
        {
            if (_suppressConfigManager == value) return;
            _suppressConfigManager = value;
            if (!value) EnsureCmEnabled(true);
        }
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
                ScanAndSuppressOrphanedDetours();
            }
        }
    }

    public static void Initialize(
        bool initialEnabled,
        bool suppressConfigManager = true,
        bool suppressDebugNoclip = true,
        bool suppressOrphanedDetours = true)
    {
        _userEnabled = initialEnabled;
        _suppressConfigManager = suppressConfigManager;
        _suppressDebugNoclip = suppressDebugNoclip;
        _suppressOrphanedDetours = suppressOrphanedDetours;
        _lateInitDone = false;
        _healthDetail = "deferred_until_raid";
        Plugin.Log?.LogInfo(
            $"[IdleModHookCoalescerOpt] Initialized (Enabled={initialEnabled}, SuppressConfigManager=deferred/{suppressConfigManager}, SuppressDebugNoclip=deferred/{suppressDebugNoclip}, SuppressOrphanedDetours=deferred/{suppressOrphanedDetours}).");
    }

    private static void EnsureLateInitialized()
    {
        if (_lateInitDone) return;
        _lateInitDone = true;

        TryInitConfigManager();
        TryInitDebugNoclip();
        TryInitOrphanedDetourCoalescer();

        if (_userEnabled && _suppressOrphanedDetours)
        {
            ScanAndSuppressOrphanedDetours();
        }

        _healthDetail = $"cm={_cmReady}, noclip={_noclipReady}, orphan={_orphanPatchHealthy}";
        Plugin.Log?.LogInfo(
            $"[IdleModHookCoalescerOpt] Late-bound init (SuppressConfigManager={_cmReady}/{_suppressConfigManager}, SuppressDebugNoclip={_noclipReady}/{_suppressDebugNoclip}, SuppressOrphanedDetours={_orphanPatchHealthy}/{_suppressOrphanedDetours}, initial_orphans={_orphanSuspendCount}).");
    }

    private static void TryInitConfigManager()
    {
        try
        {
            if (!IL2CPPChainloader.Instance.Plugins.TryGetValue("com.bepis.bepinex.configurationmanager", out var pluginInfo))
            {
                return;
            }
            object cmPlugin = pluginInfo?.Instance;
            if (cmPlugin == null) return;

            Type cmType = cmPlugin.GetType();
            PropertyInfo propDisp = cmType.GetProperty("DisplayingWindow", BindingFlags.Public | BindingFlags.Instance);
            MethodInfo mGetDisp = propDisp?.GetGetMethod(true);
            MethodInfo mSetDisp = propDisp?.GetSetMethod(true);
            MethodInfo mUpdate = cmType.GetMethod("Update", BindingFlags.NonPublic | BindingFlags.Public | BindingFlags.Instance, null, Type.EmptyTypes, null);
            Type behType = cmType.GetNestedType("ConfigurationManagerBehaviour", BindingFlags.NonPublic | BindingFlags.Public);
            if (mGetDisp == null || mUpdate == null || behType == null) return;

            Type utilsType = typeof(IL2CPPChainloader).Assembly.GetType("BepInEx.Unity.IL2CPP.Utils.Il2CppUtils");
            FieldInfo mgrGoField = utilsType?.GetField("managerGo", BindingFlags.NonPublic | BindingFlags.Static);
            GameObject mgrGo = mgrGoField?.GetValue(null) as GameObject;
            UnityEngine.Component comp = (mgrGo != null && mgrGo.Pointer != IntPtr.Zero)
                ? mgrGo.GetComponent(Il2CppType.From(behType))
                : null;
            _cmBehaviour = comp?.TryCast<Behaviour>();
            if (_cmBehaviour == null || _cmBehaviour.Pointer == IntPtr.Zero) return;

            _cmGetDisplaying = (Func<bool>)Delegate.CreateDelegate(typeof(Func<bool>), cmPlugin, mGetDisp);
            _cmUpdate = (Action)Delegate.CreateDelegate(typeof(Action), cmPlugin, mUpdate);

            if (mSetDisp != null)
            {
                _cmSetDisplayingMethod = mSetDisp;
                PatchHelper.TryEnable(ref _cmSetPatch, "idle_mod_hooks", out _);
            }
            _cmReady = true;
        }
        catch (Exception ex)
        {
            Plugin.Log?.LogDebug($"[IdleModHookCoalescerOpt] ConfigManager init skipped: {ex.Message}");
            _cmReady = false;
        }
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

    private sealed class CmDisplayingSetPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod() => _cmSetDisplayingMethod;

        [PatchPostfix]
        private static void Postfix(bool value)
        {
            if (value && _cmSuppressed)
            {
                EnsureCmEnabled(true);
            }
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

    private static void EnsureCmEnabled(bool enabled)
    {
        if (!_cmReady || _cmBehaviour == null || _cmBehaviour.Pointer == IntPtr.Zero)
        {
            _cmReady = false;
            _cmSuppressed = false;
            return;
        }
        try
        {
            if (_cmBehaviour.enabled != enabled)
            {
                _cmBehaviour.enabled = enabled;
            }
            _cmSuppressed = !enabled;
        }
        catch
        {
            _cmBehaviour = null;
            _cmReady = false;
            _cmSuppressed = false;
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

    private static bool TryDetachIl2CppDetour(MethodPatcher patcher, Il2CppPatcherMeta meta)
    {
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
            if (guard != null) meta.PropGuardOriginal.SetValue(guard, IntPtr.Zero);
        }
        detour.Dispose();
        meta.FieldNativeDetour.SetValue(patcher, null);
        return true;
    }

    private static bool TryReattachIl2CppDetour(MethodPatcher patcher)
    {
        if (patcher == null) return false;
        patcher.DetourTo(null);
        return true;
    }

    private static void TryInitOrphanedDetourCoalescer()
    {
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
                if (TryDetachIl2CppDetour(patcher, meta))
                {
                    _suspendedOrphans[original] = patcher;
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

    private static void RestoreAllOrphanedDetours()
    {
        List<KeyValuePair<MethodBase, MethodPatcher>> snapshot;
        lock (_orphanLock)
        {
            if (_suspendedOrphans.Count == 0) return;
            snapshot = new List<KeyValuePair<MethodBase, MethodPatcher>>(_suspendedOrphans);
            _suspendedOrphans.Clear();
        }

        foreach (KeyValuePair<MethodBase, MethodPatcher> kv in snapshot)
        {
            try
            {
                if (TryReattachIl2CppDetour(kv.Value))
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
                lock (_orphanLock)
                {
                    _suspendedOrphans.Remove(original);
                }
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
            if (TryDetachIl2CppDetour(_noclipPatcher, _noclipMeta))
            {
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
            TryReattachIl2CppDetour(_noclipPatcher);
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

        if (_cmReady)
        {
            bool wantSuppressCm = _userEnabled && _suppressConfigManager && !_cmGetDisplaying();
            if (wantSuppressCm)
            {
                if (Input.anyKeyDown)
                {
                    try { _cmUpdate(); } catch { }
                    if (_cmGetDisplaying())
                    {
                        EnsureCmEnabled(true);
                    }
                    else
                    {
                        EnsureCmEnabled(false);
                        if (_cmSuppressed) _cmSuppressFrames++;
                    }
                }
                else
                {
                    EnsureCmEnabled(false);
                    if (_cmSuppressed) _cmSuppressFrames++;
                }
            }
            else
            {
                EnsureCmEnabled(true);
            }
        }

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
        EnsureCmEnabled(true);
        RestoreNoclipDetour();
        RestoreAllOrphanedDetours();
    }

    public static void OnRaidExit() => EnsureCmEnabled(true);

    public static void Shutdown()
    {
        _userEnabled = false;
        RestoreAll();
        PatchHelper.SafeDisable(ref _cmSetPatch);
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
                cm_ready = _cmReady,
                suppress_cm = SuppressConfigManager,
                cm_suppressed_now = _cmSuppressed,
                cm_suppressed_frames = _cmSuppressFrames,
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
