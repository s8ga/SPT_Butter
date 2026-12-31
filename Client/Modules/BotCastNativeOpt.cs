using System;
using System.Collections.Generic;
using EFT;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Installs a zero-marshaling native x64 raycast cache hook inside `BotMover.CastFromPos`
/// (`0x1ACB0A0` + `0x23D` calling `Physics.Raycast(Ray, out RaycastHit, float, int)`), caching
/// `ground_dy` per `BotMover` within tight XZ (`<= 30 cm`) and Y (`<= 2 cm`) tolerances for
/// `<= 8` frames without CoreCLR marshaling overhead.
/// </summary>
internal sealed unsafe class BotCastNativeOpt : SingleNativeHookModule
{
    private const uint ScanStartOffset = 0x120u;
    private const uint ScanEndOffset = 0x380u;

    private IntPtr _castBasePtr = IntPtr.Zero;
    private IntPtr _raycastTargetPtr = IntPtr.Zero;
    private int _maxAgeFrames = 24;
    private float _maxXzDist = 0.25f;

    public static BotCastNativeOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "bot_cast_native";
    protected override string EnabledMutatorKey => "perfopt:BotCastNative.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override string CaveName => "BotCastNativeRayStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_bot_ray_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_bot_ray_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_bot_ray_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_bot_ray_hook_uninstall();
    protected override void ResetNativeCache() => NativeSimd.perfopt_bot_ray_cache_reset();

    public int MaxAgeFrames
    {
        get => _maxAgeFrames;
        set
        {
            _maxAgeFrames = Math.Clamp(value, 1, 60);
            if (IsLocallyInstalled) NativeSimd.perfopt_bot_ray_hook_set_params(_maxAgeFrames, _maxXzDist);
        }
    }

    public float MaxXzDist
    {
        get => _maxXzDist;
        set
        {
            _maxXzDist = Math.Clamp(value, 0.05f, 0.80f);
            if (IsLocallyInstalled) NativeSimd.perfopt_bot_ray_hook_set_params(_maxAgeFrames, _maxXzDist);
        }
    }

    public void GetStats(out ulong hits, out ulong misses, out double hitPct, out nuint callSite)
    {
        ulong h = 0, m = 0;
        nuint site = 0;
        if (IsLocallyInstalled)
        {
            NativeSimd.perfopt_bot_ray_hook_get_stats(&h, &m, &site);
        }
        hits = h;
        misses = m;
        hitPct = NativeHookHelper.ComputePct(h, h + m);
        callSite = site;
    }

    public static void Initialize(bool initialEnabled, int maxAgeFrames = 24, float maxXzDist = 0.25f)
        => Instance.InitializeCore(initialEnabled, maxAgeFrames, maxXzDist);

    private void InitializeCore(bool initialEnabled, int maxAgeFrames, float maxXzDist)
    {
        _maxAgeFrames = Math.Clamp(maxAgeFrames, 1, 60);
        _maxXzDist = Math.Clamp(maxXzDist, 0.05f, 0.80f);
        DeferInstall(initialEnabled, InstallDeferred);
    }

    private void InstallDeferred()
    {
        var errors = new List<string>();
        bool castOk = Il2CppLookup.TryResolveMidFunctionTarget(
            typeof(global::BotMover),
            nameof(global::BotMover.CastFromPos),
            new[] { typeof(Vector3), typeof(bool) },
            "BotMover.CastFromPos",
            out _,
            out _castBasePtr,
            out bool castYielded,
            out string castReason,
            errors);

        if (castYielded)
        {
            YieldInstall("BotMover.CastFromPos", castReason);
            return;
        }

        bool rayOk = Il2CppLookup.TryGetDirectMethod(
            typeof(Physics),
            nameof(Physics.Raycast),
            new[] { typeof(Ray), typeof(RaycastHit).MakeByRefType(), typeof(float), typeof(int) },
            out _,
            out _raycastTargetPtr,
            errors);

        if (!castOk || !rayOk || _castBasePtr == IntPtr.Zero || _raycastTargetPtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        bool ok = NativeSimd.perfopt_bot_ray_hook_install(
            (nuint)_castBasePtr,
            ScanStartOffset,
            ScanEndOffset,
            (nuint)_raycastTargetPtr) != 0;

        CompleteInstall(
            UserEnabled,
            ok,
            $"x64 callsite mismatch in BotMover.CastFromPos [0x{ScanStartOffset:X}..0x{ScanEndOffset:X}] (target=0x{_raycastTargetPtr:X})",
            applyInitialParams: () => NativeSimd.perfopt_bot_ray_hook_set_params(_maxAgeFrames, _maxXzDist),
            logInstalled: () =>
            {
                GetStats(out _, out _, out _, out nuint site);
                Plugin.Log?.LogInfo($"[BotCastNativeOpt] Installed native x64 raycast cache at 0x{site:X} (CastFromPos=0x{_castBasePtr:X}+0x{(ulong)site - (ulong)_castBasePtr:X}, Enabled={UserEnabled}, RaidArmed={PerfOptFrameDriver.IsInRaid}).");
            });
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindInt("perfopt:BotCastNative.MaxAgeFrames", () => MaxAgeFrames, v => MaxAgeFrames = v);
    }

    public override object CaptureSnapshot()
    {
        GetStats(out ulong hits, out ulong misses, out double hitPct, out nuint site);
        return new
        {
            installed = Installed,
            healthy = IsHealthy,
            enabled = Enabled,
            call_site = NativeHookHelper.FormatAddress(site),
            max_age_frames = MaxAgeFrames,
            max_xz_dist = MaxXzDist,
            hits,
            misses,
            hit_pct = hitPct
        };
    }
}
