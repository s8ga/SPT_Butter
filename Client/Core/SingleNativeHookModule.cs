using System;
using System.Reflection;
using SPT_Butter.Interop;

namespace SPT_Butter.Core;

/// <summary>
/// Activation policy governing when a single-point native x64 hook toggles its native gate.
/// </summary>
internal enum NativeHookActivationMode
{
    /// <summary>Armed immediately on successful install; safe to toggle anytime.</summary>
    AlwaysArmed,

    /// <summary>Armed only while <see cref="PerfOptFrameDriver.IsInRaid"/> is true; resets cache on disarm/exit.</summary>
    RaidScoped,

    /// <summary>Load-time in-place `.text` rewrite; blocks unsafe mid-raid toggling.</summary>
    LoadTimeOnly
}

/// <summary>
/// Thin reusable base class for single-point native x64 hook wrappers, centralizing
/// installation state, fail-closed health reporting, activation policy, code-cave
/// registration, cache resets, shutdown, and main `Enabled` mutator binding.
/// </summary>
internal abstract unsafe class SingleNativeHookModule : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
{
    private NativeHookSlot _slot;
    private bool _deferPending;
    private bool _lazyDeferredPending;
    private bool _inDeferredInstall;
    private Action _deferredInstall;
    private volatile bool _userEnabled;
    private volatile bool _presetBypass;
    private string _healthDetail = "uninitialized";

    private NativeHookSlot Slot => _slot ??= new NativeHookSlot(
        Id,
        NativeSetEnabled,
        NativeUninstall,
        NativeIsInstalled,
        ResetNativeCache,
        onLateYieldFn: () =>
        {
            _userEnabled = false;
            _healthDetail = $"late-yielded ({Slot.YieldReason})";
        },
        caves: (CaveName != null && GetCaveFn != null)
            ? new[] { (CaveName, GetCaveFn) }
            : Array.Empty<(string, NativeHookHelper.NativeGetCaveFn)>());

    public abstract string Id { get; }
    protected abstract string EnabledMutatorKey { get; }
    protected virtual string LogTag => GetType().Name;
    protected abstract NativeHookActivationMode ActivationMode { get; }
    protected virtual bool DisableInHeadless => false;
    protected virtual bool InstallOnlyWhenEnabled => false;
    protected virtual string CaveName => null;
    protected virtual NativeHookHelper.NativeGetCaveFn GetCaveFn => null;

    protected bool IsLocallyInstalled => Slot.IsLocallyInstalled;
    protected bool IsLateYielded => Slot.IsLateYielded;
    protected bool UserEnabled => _userEnabled;
    public bool Installed => Slot.IsNativeInstalled;
    public bool Yielded => Slot.IsYielded;
    public bool IsHealthy => _deferPending || _lazyDeferredPending || Slot.IsHealthy;
    public string HealthDetail => _healthDetail;
    public virtual int ActiveNativeHookCount => Slot.ActiveNativeHookCount;

    protected abstract bool NativeIsInstalled();
    protected abstract void NativeSetEnabled(bool enabled);
    protected abstract void NativeUninstall();
    protected virtual bool NativeIsPatched() => NativeIsInstalled() && _userEnabled;
    protected virtual void ResetNativeCache() { }
    protected virtual void RegisterExtraMutators(PerfOptMutatorTable mutators) { }
    public abstract object CaptureSnapshot();

    public bool Enabled
    {
        get => ActivationMode == NativeHookActivationMode.LoadTimeOnly
            ? (Installed && !IsLateYielded && NativeIsPatched())
            : (Installed && !IsLateYielded && _userEnabled && !_presetBypass);
        set
        {
            _userEnabled = value;
            if (value
                && !_presetBypass
                && !IsLocallyInstalled
                && !IsLateYielded
                && !Yielded
                && InstallOnlyWhenEnabled
                && _lazyDeferredPending
                && _deferredInstall != null)
            {
                RunLazyDeferredInstall();
                return;
            }
            if (!IsLocallyInstalled || IsLateYielded)
            {
                return;
            }

            switch (ActivationMode)
            {
                case NativeHookActivationMode.AlwaysArmed:
                    Slot.SetGate(value && !_presetBypass);
                    break;

                case NativeHookActivationMode.RaidScoped:
                    bool active = value && !_presetBypass && PerfOptFrameDriver.IsInRaid && !(DisableInHeadless && PerfOptFrameDriver.IsHeadless);
                    Slot.SetGate(active, resetCacheOnDisable: true);
                    break;

                case NativeHookActivationMode.LoadTimeOnly:
                    if (NativeIsPatched() == value)
                    {
                        return;
                    }
                    if (PerfOptFrameDriver.IsInRaid)
                    {
                        Plugin.Log?.LogWarning($"[{LogTag}] Load-time in-place patch; skipping unsafe mid-raid .text rewrite (change config and restart to toggle).");
                        return;
                    }
                    Slot.SetGate(value);
                    break;
            }
        }
    }

    internal void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        if (!bypass
            && _userEnabled
            && !IsLocallyInstalled
            && !IsLateYielded
            && !Yielded
            && InstallOnlyWhenEnabled
            && _lazyDeferredPending
            && _deferredInstall != null)
        {
            RunLazyDeferredInstall();
            return;
        }
        if (!IsLocallyInstalled || IsLateYielded || ActivationMode == NativeHookActivationMode.LoadTimeOnly) return;

        bool active = _userEnabled && !_presetBypass
            && (ActivationMode == NativeHookActivationMode.AlwaysArmed || PerfOptFrameDriver.IsInRaid)
            && !(DisableInHeadless && PerfOptFrameDriver.IsHeadless);
        Slot.SetGate(active, resetCacheOnDisable: true);
    }

    protected void DeferInstall(bool initialEnabled, Action installAction)
    {
        Slot.Reset();
        _userEnabled = initialEnabled;
        _deferPending = true;
        _lazyDeferredPending = false;
        _healthDetail = "deferred_post_chainloader";
        _deferredInstall = installAction;
    }

    public void InstallDeferredNativeHooks()
    {
        if (!_deferPending)
        {
            return;
        }
        _deferPending = false;
        if (InstallOnlyWhenEnabled && !_userEnabled)
        {
            _lazyDeferredPending = true;
            _healthDetail = "disabled";
            Plugin.Log?.LogInfo($"[{LogTag}] Disabled by config (0 native hooks installed).");
            return;
        }

        _lazyDeferredPending = false;
        Action fn = _deferredInstall;
        _deferredInstall = null;
        _inDeferredInstall = true;
        try
        {
            fn?.Invoke();
        }
        finally
        {
            _inDeferredInstall = false;
        }
    }

    private void RunLazyDeferredInstall()
    {
        _lazyDeferredPending = false;
        Action fn = _deferredInstall;
        _deferredInstall = null;
        _inDeferredInstall = true;
        try
        {
            fn?.Invoke();
        }
        finally
        {
            _inDeferredInstall = false;
        }

        if (IsLocallyInstalled)
        {
            if (PerfOptFrameDriver.IsInRaid && CheckLateHarmonyYield())
            {
                return;
            }
            RegisterCodeCaves();
        }
    }

    protected void BindPrologueLateGuard(MethodBase method, string hookLabel)
        => Slot.AddLateGuard(method, hookLabel);

    protected void AddExtraPrologueLateGuard(MethodBase method, string hookLabel)
        => Slot.AddLateGuard(method, hookLabel);

    protected void ForceLateYield(string hookLabel, string lateOwners)
        => Slot.ForceLateYield(hookLabel, lateOwners);

    protected virtual bool CheckLateHarmonyYield()
        => Slot.CheckLateHarmonyYield();

    public virtual void SetRaidActive(bool inRaid)
    {
        if (!IsLocallyInstalled)
        {
            return;
        }
        if (inRaid && CheckLateHarmonyYield())
        {
            return;
        }
        if (IsLateYielded || ActivationMode != NativeHookActivationMode.RaidScoped)
        {
            return;
        }

        ResetNativeCache();
        bool active = _userEnabled && !_presetBypass && inRaid && !(DisableInHeadless && PerfOptFrameDriver.IsHeadless);
        Slot.SetGate(active);
    }

    public virtual void RegisterCodeCaves() => Slot.RegisterCaves();

    public virtual void OnRaidUpdate(int frame) { }

    public virtual void OnRaidExit()
    {
        if (IsLocallyInstalled)
        {
            ResetNativeCache();
        }
    }

    public void Shutdown()
    {
        _deferPending = false;
        _lazyDeferredPending = false;
        _deferredInstall = null;
        Slot.Shutdown();
    }

    public void RegisterMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindBool(EnabledMutatorKey, () => Enabled, v => Enabled = v);
        RegisterExtraMutators(mutators);
    }

    protected void FailInstall(string detail)
    {
        Slot.Reset();
        _deferPending = false;
        _healthDetail = detail;
        Plugin.Log?.LogWarning($"[UpgradeCheck] [{Id}] {detail}; skipped safely.");
    }

    protected void YieldInstall(string hookName, string reason = "external Harmony patch")
    {
        Slot.MarkYielded(reason);
        _deferPending = false;
        _userEnabled = false;
        _healthDetail = $"yielded ({reason})";
        Il2CppLookup.RecordYieldedSubHook(hookName, reason);
    }

    protected bool TryGetUnityTextSection(out nuint textBase, out uint textSize)
    {
        if (!NativeHookHelper.TryGetUnityTextSection(Id, out textBase, out textSize, out string err))
        {
            Slot.Reset();
            _healthDetail = err;
            return false;
        }
        return true;
    }

    protected bool CompleteInstall(
        bool initialEnabled,
        bool installedOk,
        string failDetail,
        Action applyInitialParams = null,
        Action logInstalled = null)
    {
        if (!installedOk)
        {
            FailInstall(failDetail);
            return false;
        }

        _deferPending = false;
        _healthDetail = "ok";
        if (!_inDeferredInstall)
        {
            _userEnabled = initialEnabled;
        }
        bool userEnabled = _userEnabled;
        applyInitialParams?.Invoke();
        Slot.MarkInstalled();
        bool active = ActivationMode == NativeHookActivationMode.RaidScoped
            ? (userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid && !(DisableInHeadless && PerfOptFrameDriver.IsHeadless))
            : (userEnabled && !_presetBypass);
        Slot.SetGate(active);
        logInstalled?.Invoke();
        return true;
    }
}
