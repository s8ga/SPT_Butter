using System;
using System.Collections.Generic;
using System.Reflection;
using SPT_Butter.Interop;

namespace SPT_Butter.Core;

/// <summary>
/// Single source of truth for an individual native x64 hook's T0 -> T1 -> T2 lifecycle:
/// deferred installation, harmony/detour yielding, T2 raid-enter late-yield disarming,
/// code-cave registration, and compile-time private uninstall protection when late-yielded.
/// </summary>
internal sealed class NativeHookSlot
{
    private readonly Action<bool> _setEnabledFn;
    private readonly Action _uninstallFn;
    private readonly Action _secondaryUninstallFn;
    private readonly Func<bool> _nativeIsInstalledFn;
    private readonly Action _resetCacheFn;
    private readonly Action _onLateYieldFn;
    private readonly Func<int> _customHookCountFn;
    private readonly (string CaveName, NativeHookHelper.NativeGetCaveFn GetCaveFn)[] _caves;
    private readonly bool[] _caveRegistered;
    private readonly List<(MethodBase Method, string Label)> _lateGuards = new(2);

    private bool _installed;
    private bool _yielded;
    private bool _lateYielded;
    private string _yieldReason = string.Empty;

    public NativeHookSlot(
        string hookLabel,
        Action<bool> setEnabledFn,
        Action uninstallFn,
        Func<bool> nativeIsInstalledFn = null,
        Action resetCacheFn = null,
        Action onLateYieldFn = null,
        Func<int> customHookCountFn = null,
        Action secondaryUninstallFn = null,
        bool isRequired = true,
        params (string CaveName, NativeHookHelper.NativeGetCaveFn GetCaveFn)[] caves)
    {
        HookLabel = hookLabel;
        IsRequired = isRequired;
        _setEnabledFn = setEnabledFn;
        _uninstallFn = uninstallFn;
        _secondaryUninstallFn = secondaryUninstallFn;
        _nativeIsInstalledFn = nativeIsInstalledFn;
        _resetCacheFn = resetCacheFn;
        _onLateYieldFn = onLateYieldFn;
        _customHookCountFn = customHookCountFn;
        _caves = caves ?? Array.Empty<(string, NativeHookHelper.NativeGetCaveFn)>();
        _caveRegistered = _caves.Length > 0 ? new bool[_caves.Length] : Array.Empty<bool>();
    }

    public string HookLabel { get; }
    public bool IsRequired { get; }
    public bool IsLocallyInstalled => _installed;
    public bool IsNativeInstalled => _installed && (_nativeIsInstalledFn == null || _nativeIsInstalledFn());
    public bool IsActiveInstalled => _installed && !_lateYielded && (_nativeIsInstalledFn == null || _nativeIsInstalledFn());
    public bool IsYielded => _yielded;
    public bool IsLateYielded => _lateYielded;
    public string YieldReason => _yieldReason;
    public bool IsHealthy => IsActiveInstalled || _yielded;
    public int ActiveNativeHookCount => IsActiveInstalled ? (_customHookCountFn != null ? _customHookCountFn() : 1) : 0;

    public void Reset()
    {
        _installed = false;
        _yielded = false;
        _lateYielded = false;
        _yieldReason = string.Empty;
        _lateGuards.Clear();
        if (_caveRegistered.Length > 0)
        {
            Array.Clear(_caveRegistered, 0, _caveRegistered.Length);
        }
    }

    public void MarkInstalled()
    {
        _installed = true;
        _yielded = false;
        _lateYielded = false;
        _yieldReason = string.Empty;
        RegisterCaves();
    }

    public void MarkYielded(string reason)
    {
        _installed = false;
        _yielded = true;
        _yieldReason = reason ?? string.Empty;
    }

    public void AddLateGuard(MethodBase method, string hookLabel = null)
    {
        if (method == null)
        {
            return;
        }
        for (int i = 0; i < _lateGuards.Count; i++)
        {
            if (ReferenceEquals(_lateGuards[i].Method, method) || Equals(_lateGuards[i].Method, method))
            {
                return;
            }
        }
        _lateGuards.Add((method, hookLabel ?? HookLabel));
    }

    public bool InstallPrologue(
        Type type,
        string methodName,
        Type[] paramTypes,
        Func<IntPtr, IntPtr, List<string>, bool> installCallback,
        string mismatchError,
        List<string> errors)
    {
        bool resolvedOk = Il2CppLookup.TryResolvePrologueTarget(
            type,
            methodName,
            paramTypes,
            HookLabel,
            out MethodBase resolvedMethod,
            out IntPtr miPtr,
            out IntPtr fnPtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            MarkYielded(yieldReason);
            return false;
        }

        if (!resolvedOk || fnPtr == IntPtr.Zero)
        {
            return false;
        }

        int errCountBefore = errors?.Count ?? 0;
        bool ok = installCallback(fnPtr, miPtr, errors);
        if (ok)
        {
            _installed = true;
            AddLateGuard(resolvedMethod, HookLabel);
            RegisterCaves();
            return true;
        }

        if (!string.IsNullOrEmpty(mismatchError) && (errors == null || errors.Count == errCountBefore))
        {
            errors?.Add(mismatchError);
        }
        return false;
    }

    public bool InstallMidFunction(
        Type type,
        string methodName,
        Type[] paramTypes,
        Func<IntPtr, IntPtr, List<string>, bool> installCallback,
        string mismatchError,
        List<string> errors)
    {
        bool resolvedOk = Il2CppLookup.TryResolveMidFunctionTarget(
            type,
            methodName,
            paramTypes,
            HookLabel,
            out IntPtr miPtr,
            out IntPtr fnPtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            MarkYielded(yieldReason);
            return false;
        }

        if (!resolvedOk || fnPtr == IntPtr.Zero)
        {
            return false;
        }

        int errCountBefore = errors?.Count ?? 0;
        bool ok = installCallback(fnPtr, miPtr, errors);
        if (ok)
        {
            _installed = true;
            RegisterCaves();
            return true;
        }

        if (!string.IsNullOrEmpty(mismatchError) && (errors == null || errors.Count == errCountBefore))
        {
            errors?.Add(mismatchError);
        }
        return false;
    }

    public void SetGate(bool wantActive, bool resetCacheOnDisable = false)
    {
        if (!_installed)
        {
            return;
        }
        bool eff = wantActive && !_lateYielded;
        _setEnabledFn?.Invoke(eff);
        if (!eff && resetCacheOnDisable)
        {
            _resetCacheFn?.Invoke();
        }
    }

    public void ForceLateYield(string hookLabel, string lateOwners)
    {
        if (_lateYielded)
        {
            return;
        }
        _lateYielded = true;
        _yielded = true;
        _yieldReason = lateOwners ?? string.Empty;
        if (_installed)
        {
            _setEnabledFn?.Invoke(false);
            _resetCacheFn?.Invoke();
        }
        _onLateYieldFn?.Invoke();
        Il2CppLookup.RecordYieldedSubHook(hookLabel ?? HookLabel, $"late:{lateOwners}");
    }

    public bool CheckLateHarmonyYield()
    {
        if (!_installed || _lateYielded || _lateGuards.Count == 0)
        {
            return _lateYielded;
        }

        for (int i = 0; i < _lateGuards.Count; i++)
        {
            (MethodBase method, string label) = _lateGuards[i];
            if (method != null && Il2CppLookup.IsHarmonyPatched(method, out string owners))
            {
                ForceLateYield(label ?? HookLabel, owners);
                return true;
            }
        }
        return false;
    }

    public void RegisterCaves()
    {
        if (!_installed || _caves.Length == 0)
        {
            return;
        }
        for (int i = 0; i < _caves.Length; i++)
        {
            if (_caves[i].CaveName != null && _caves[i].GetCaveFn != null)
            {
                NativeHookHelper.TryRegisterCave(ref _caveRegistered[i], true, _caves[i].CaveName, _caves[i].GetCaveFn);
            }
        }
    }

    public void Shutdown()
    {
        _lateGuards.Clear();
        if (_caveRegistered.Length > 0)
        {
            Array.Clear(_caveRegistered, 0, _caveRegistered.Length);
        }
        if (!_installed)
        {
            return;
        }
        if (_lateYielded)
        {
            _setEnabledFn?.Invoke(false);
            _resetCacheFn?.Invoke();
        }
        else
        {
            _uninstallFn?.Invoke();
            _secondaryUninstallFn?.Invoke();
        }
        _installed = false;
    }
}

/// <summary>
/// Deterministic collection of <see cref="NativeHookSlot"/> instances owned by a module,
/// managing T0->T1 deferral, health detail aggregation, T2 late-yield sweeps, and reverse teardown.
/// </summary>
internal sealed class NativeHookGroup
{
    private readonly List<NativeHookSlot> _slots = new(8);
    private Func<bool> _customHealthy;

    public bool IsPending { get; private set; }
    public string HealthDetail { get; set; } = "uninitialized";
    public IReadOnlyList<NativeHookSlot> Slots => _slots;

    public NativeHookSlot AddSlot(
        string hookLabel,
        Action<bool> setEnabledFn,
        Action uninstallFn,
        Func<bool> nativeIsInstalledFn = null,
        Action resetCacheFn = null,
        Action onLateYieldFn = null,
        Func<int> customHookCountFn = null,
        Action secondaryUninstallFn = null,
        bool isRequired = true,
        params (string CaveName, NativeHookHelper.NativeGetCaveFn GetCaveFn)[] caves)
    {
        var slot = new NativeHookSlot(
            hookLabel,
            setEnabledFn,
            uninstallFn,
            nativeIsInstalledFn,
            resetCacheFn,
            onLateYieldFn,
            customHookCountFn,
            secondaryUninstallFn,
            isRequired,
            caves);
        _slots.Add(slot);
        return slot;
    }

    public void PrepareDeferred()
    {
        IsPending = true;
        HealthDetail = "deferred_post_chainloader";
        _customHealthy = null;
        for (int i = 0; i < _slots.Count; i++)
        {
            _slots[i].Reset();
        }
    }

    public bool TryBeginDeferredInstall()
    {
        if (!IsPending)
        {
            return false;
        }
        IsPending = false;
        return true;
    }

    public void FinalizeInstall(List<string> errors, Func<bool> customHealthy = null, string okDetail = "ok")
    {
        _customHealthy = customHealthy;
        bool healthy = ComputeSlotsHealthy();
        if (!healthy)
        {
            HealthDetail = (errors != null && errors.Count > 0) ? string.Join("; ", errors) : "hook install failed";
            return;
        }

        if (errors != null && errors.Count > 0)
        {
            HealthDetail = string.Join("; ", errors);
            return;
        }

        bool allYielded = _slots.Count > 0;
        string firstReason = null;
        for (int i = 0; i < _slots.Count; i++)
        {
            if (_slots[i].IsRequired && !_slots[i].IsYielded)
            {
                allYielded = false;
                break;
            }
            if (_slots[i].IsYielded && firstReason == null && !string.IsNullOrEmpty(_slots[i].YieldReason))
            {
                firstReason = _slots[i].YieldReason;
            }
        }

        HealthDetail = (allYielded && !string.IsNullOrEmpty(firstReason))
            ? $"yielded ({firstReason})"
            : (okDetail ?? "ok");
    }

    public bool CheckRaidEnterLateYields()
    {
        bool anyNewLateYield = false;
        bool anyRequiredActive = false;
        string lastReason = null;

        for (int i = 0; i < _slots.Count; i++)
        {
            NativeHookSlot s = _slots[i];
            if (s.CheckLateHarmonyYield())
            {
                anyNewLateYield = true;
                lastReason = s.YieldReason;
            }
            if (s.IsRequired && s.IsLocallyInstalled && !s.IsLateYielded)
            {
                anyRequiredActive = true;
            }
        }

        if (anyNewLateYield && !anyRequiredActive && !string.IsNullOrEmpty(lastReason))
        {
            HealthDetail = $"late-yielded ({lastReason})";
        }
        return anyNewLateYield;
    }

    public bool IsHealthy => IsPending || ComputeSlotsHealthy();

    public bool AnyActiveInstalled
    {
        get
        {
            for (int i = 0; i < _slots.Count; i++)
            {
                if (_slots[i].IsActiveInstalled)
                {
                    return true;
                }
            }
            return false;
        }
    }

    public int ActiveNativeHookCount
    {
        get
        {
            int sum = 0;
            for (int i = 0; i < _slots.Count; i++)
            {
                sum += _slots[i].ActiveNativeHookCount;
            }
            return sum;
        }
    }

    public void RegisterAllCaves()
    {
        for (int i = 0; i < _slots.Count; i++)
        {
            _slots[i].RegisterCaves();
        }
    }

    public void ShutdownAll()
    {
        IsPending = false;
        for (int i = _slots.Count - 1; i >= 0; i--)
        {
            _slots[i].Shutdown();
        }
    }

    private bool ComputeSlotsHealthy()
    {
        if (_customHealthy != null)
        {
            return _customHealthy();
        }
        for (int i = 0; i < _slots.Count; i++)
        {
            if (_slots[i].IsRequired && !_slots[i].IsHealthy)
            {
                return false;
            }
        }
        return true;
    }
}
