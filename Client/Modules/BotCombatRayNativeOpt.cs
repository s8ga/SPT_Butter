using System;
using System.Collections.Generic;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 15B (Pillar 2 Phase 2): Pure native x64 zero-marshaling cache for
/// `ShootData.CheckFriendlyFire(Vector3 from, Vector3 to)` (`0x1B90380`, 15B prologue).
/// Caches per-`ShootData` friendly-fire linecasts for up to `max_age_frames` (default 6)
/// within `30 cm` muzzle drift / `45 cm` target drift without CoreCLR transitions.
/// </summary>
internal sealed unsafe class BotCombatRayNativeOpt : SingleNativeHookModule
{
    private int _maxAgeFrames = 6;

    public static BotCombatRayNativeOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "bot_combat_ray_native";
    protected override string EnabledMutatorKey => "perfopt:BotCombatRayNative.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override string CaveName => "CheckFriendlyFireCacheStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_ff_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_ff_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_ff_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_ff_hook_uninstall();
    protected override void ResetNativeCache() => NativeSimd.perfopt_ff_cache_reset();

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

    public static void Initialize(bool initialEnabled, int maxAgeFrames = 6) => Instance.InitializeCore(initialEnabled, maxAgeFrames);

    private void InitializeCore(bool initialEnabled, int maxAgeFrames)
    {
        _maxAgeFrames = Math.Clamp(maxAgeFrames, 0, 16);
        var errors = new List<string>();
        bool ffOk = Il2CppLookup.TryGetDirectMethod(
            typeof(global::ShootData),
            nameof(global::ShootData.CheckFriendlyFire),
            new[] { typeof(Vector3), typeof(Vector3) },
            out _,
            out IntPtr ffPtr,
            errors);

        if (!ffOk || ffPtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        bool ok = NativeSimd.perfopt_ff_hook_install((nuint)ffPtr) != 0;
        CompleteInstall(
            initialEnabled,
            ok,
            $"CheckFriendlyFire 15B prologue x64 signature mismatch at 0x{ffPtr:X}",
            applyInitialParams: () => NativeSimd.perfopt_ff_hook_set_max_age(_maxAgeFrames),
            logInstalled: () =>
            {
                GetStats(out _, out _, out _, out nuint site);
                Plugin.Log?.LogInfo($"[BotCombatRayNativeOpt] Installed native x64 CheckFriendlyFire cache at 0x{site:X} (MaxAge={_maxAgeFrames}f, Enabled={initialEnabled}).");
            });
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindInt("perfopt:BotCombatRayNative.MaxAgeFrames", () => MaxAgeFrames, v => MaxAgeFrames = v);
    }

    public override object CaptureSnapshot()
    {
        GetStats(out ulong hits, out ulong misses, out double hitPct, out nuint site);
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            hits,
            misses,
            hit_pct = hitPct,
            max_age_frames = MaxAgeFrames,
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
