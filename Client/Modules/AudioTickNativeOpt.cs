using System;
using System.Collections.Generic;
using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 16B: Pure native x64 zero-marshaling budgeter for
/// `BetterSource.ManualUpdate` (15B prologue, `0x1E390A0`).
/// Skips idle (`_needUpdate == 0`), passes fades/stops at 100%, runs culled sources at 1/8,
/// and optionally staggers non-fading active sources at 1/2 (~55-80 Hz).
/// </summary>
internal sealed unsafe class AudioTickNativeOpt : SingleNativeHookModule
{
    private bool _activeHalfRate = true;

    public static AudioTickNativeOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "audio_tick_native";
    protected override string EnabledMutatorKey => "perfopt:AudioTick.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override bool DisableInHeadless => true;
    protected override string CaveName => "AudioTickBudgetStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_audio_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_audio_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_audio_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_audio_hook_uninstall();

    public bool ActiveHalfRate
    {
        get => IsLocallyInstalled ? NativeSimd.perfopt_audio_hook_get_active_half_rate() != 0 : _activeHalfRate;
        set
        {
            _activeHalfRate = value;
            if (IsLocallyInstalled) NativeSimd.perfopt_audio_hook_set_active_half_rate(value ? 1 : 0);
        }
    }

    public void GetStats(out ulong skipped, out ulong culledSkipped, out ulong activeSkipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, csk = 0, ask = 0, ex = 0; nuint st = 0;
        if (IsLocallyInstalled) NativeSimd.perfopt_audio_hook_get_stats(&sk, &csk, &ask, &ex, &st);
        skipped = sk; culledSkipped = csk; activeSkipped = ask; executed = ex; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static void Initialize(bool initialEnabled, bool activeHalfRate = true) => Instance.InitializeCore(initialEnabled, activeHalfRate);

    private void InitializeCore(bool initialEnabled, bool activeHalfRate)
    {
        _activeHalfRate = activeHalfRate;
        DeferInstall(initialEnabled, InstallDeferred);
    }

    private void InstallDeferred()
    {
        var errors = new List<string>();
        bool muOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::BetterSource),
            nameof(global::BetterSource.ManualUpdate),
            Type.EmptyTypes,
            "BetterSource.ManualUpdate",
            out System.Reflection.MethodBase muMethod,
            out _,
            out IntPtr muPtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            YieldInstall("BetterSource.ManualUpdate", yieldReason);
            return;
        }

        bool needOk = Il2CppLookup.TryGetFieldOffset<global::BetterSource>("_needUpdate", out int offNeed, errors);
        bool fadeOk = Il2CppLookup.TryGetFieldOffset<global::BetterSource>("_isFading", out int offFade, errors);
        bool stopOk = Il2CppLookup.TryGetFieldOffset<global::BetterSource>("_stopScheduled", out int offStop, errors);
        bool cullOk = Il2CppLookup.TryGetFieldOffset<global::BetterSource>("<IsCulled>k__BackingField", out int offCull, errors);

        if (!muOk || !needOk || !fadeOk || !stopOk || !cullOk || muPtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        bool ok = NativeSimd.perfopt_audio_hook_install((nuint)muPtr, offNeed, offFade, offStop, offCull) != 0;
        if (CompleteInstall(
            UserEnabled,
            ok,
            $"BetterSource.ManualUpdate 15B prologue x64 signature mismatch at 0x{muPtr:X}",
            applyInitialParams: () => NativeSimd.perfopt_audio_hook_set_active_half_rate(_activeHalfRate ? 1 : 0),
            logInstalled: () =>
            {
                GetStats(out _, out _, out _, out _, out _, out nuint site);
                Plugin.Log?.LogInfo($"[AudioTickNativeOpt] Installed native x64 BetterSource.ManualUpdate budgeter at 0x{site:X} (ActiveHalfRate={_activeHalfRate}, Enabled={UserEnabled}).");
            }))
        {
            BindPrologueLateGuard(muMethod, "BetterSource.ManualUpdate");
        }
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindBool("perfopt:AudioTick.ActiveHalfRate", () => ActiveHalfRate, v => ActiveHalfRate = v);
    }

    public override object CaptureSnapshot()
    {
        GetStats(out ulong skipped, out ulong culledSkipped, out ulong activeSkipped, out ulong executed, out double skipPct, out nuint site);
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            active_half_rate = ActiveHalfRate,
            skipped,
            culled_skipped = culledSkipped,
            active_skipped = activeSkipped,
            executed,
            skip_pct = skipPct,
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
