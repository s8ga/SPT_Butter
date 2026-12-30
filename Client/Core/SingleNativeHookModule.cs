using System;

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
internal abstract unsafe class SingleNativeHookModule : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider
{
    private bool _installed;
    private volatile bool _userEnabled;
    private string _healthDetail = "uninitialized";
    private bool _caveRegistered;

    public abstract string Id { get; }
    protected abstract string EnabledMutatorKey { get; }
    protected virtual string LogTag => GetType().Name;
    protected abstract NativeHookActivationMode ActivationMode { get; }
    protected virtual string CaveName => null;
    protected virtual NativeHookHelper.NativeGetCaveFn GetCaveFn => null;

    protected bool IsLocallyInstalled => _installed;
    public bool Installed => _installed && NativeIsInstalled();
    public bool IsHealthy => Installed;
    public string HealthDetail => _healthDetail;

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
            ? (Installed && NativeIsPatched())
            : (Installed && _userEnabled);
        set
        {
            _userEnabled = value;
            if (!_installed)
            {
                return;
            }

            switch (ActivationMode)
            {
                case NativeHookActivationMode.AlwaysArmed:
                    NativeSetEnabled(value);
                    break;

                case NativeHookActivationMode.RaidScoped:
                    bool active = value && PerfOptFrameDriver.IsInRaid;
                    NativeSetEnabled(active);
                    if (!active)
                    {
                        ResetNativeCache();
                    }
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
                    NativeSetEnabled(value);
                    break;
            }
        }
    }

    public virtual void SetRaidActive(bool inRaid)
    {
        if (ActivationMode != NativeHookActivationMode.RaidScoped || !_installed)
        {
            return;
        }

        ResetNativeCache();
        NativeSetEnabled(_userEnabled && inRaid);
    }

    public virtual void RegisterCodeCaves()
    {
        if (CaveName != null && GetCaveFn != null)
        {
            NativeHookHelper.TryRegisterCave(ref _caveRegistered, _installed, CaveName, GetCaveFn);
        }
    }

    public virtual void OnRaidUpdate(int frame) { }

    public virtual void OnRaidExit()
    {
        if (_installed)
        {
            ResetNativeCache();
        }
    }

    public void Shutdown()
    {
        if (_installed)
        {
            NativeUninstall();
            _installed = false;
        }
    }

    public void RegisterMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindBool(EnabledMutatorKey, () => Enabled, v => Enabled = v);
        RegisterExtraMutators(mutators);
    }

    protected void FailInstall(string detail)
    {
        _installed = false;
        _healthDetail = detail;
        Plugin.Log?.LogWarning($"[UpgradeCheck] [{Id}] {detail}; skipped safely.");
    }

    protected bool TryGetUnityTextSection(out nuint textBase, out uint textSize)
    {
        if (!NativeHookHelper.TryGetUnityTextSection(Id, out textBase, out textSize, out string err))
        {
            _installed = false;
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

        _installed = true;
        _healthDetail = "ok";
        _userEnabled = initialEnabled;
        applyInitialParams?.Invoke();
        bool active = ActivationMode == NativeHookActivationMode.RaidScoped
            ? (initialEnabled && PerfOptFrameDriver.IsInRaid)
            : initialEnabled;
        NativeSetEnabled(active);
        RegisterCodeCaves();
        logInstalled?.Invoke();
        return true;
    }
}
