using System;
using System.Collections.Generic;
using EFT;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 10B-2: Pure native x64 zero-marshaling slope-guarded world-space cache
/// inside `EFT.MovementContext.GroundCollisionRaycast` (`0x888A90` + `0x8F` calling
/// `PhysicsExtensions.Raycast`). Eliminates ~175k managed transitions/raid and lifts hit
/// rate via `12 cm XZ / 2 cm Y` tolerance on flat ground (`normal.y >= 0.95`) while
/// keeping strict `1.5 cm 3D` tolerance on stairs/slopes and never caching air misses.
/// </summary>
internal sealed unsafe class PhysicsRaycastCacheOpt : SingleNativeHookModule
{
    private IntPtr _mcGroundBasePtr = IntPtr.Zero;
    private volatile bool _tierAwareEnabled = true;
    private int _maxAgeFrames = 24;
    private float _flatMaxXzDist = 0.22f;

    public static PhysicsRaycastCacheOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "phys_raycast_cache";
    protected override string EnabledMutatorKey => "perfopt:PhysRaycastCache.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override string CaveName => "GroundCollisionNativeRayStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_ground_ray_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_ground_ray_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_ground_ray_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_ground_ray_hook_uninstall();
    protected override void ResetNativeCache() => NativeSimd.perfopt_ground_ray_cache_reset();

    public bool TierAwareEnabled
    {
        get => IsLocallyInstalled && _tierAwareEnabled;
        set
        {
            _tierAwareEnabled = value;
            if (IsLocallyInstalled) NativeSimd.perfopt_set_ground_ray_tier_enabled(value ? 1 : 0);
        }
    }

    public int MaxAgeFrames
    {
        get => _maxAgeFrames;
        set
        {
            _maxAgeFrames = Math.Clamp(value, 1, 60);
            if (IsLocallyInstalled) NativeSimd.perfopt_ground_ray_hook_set_params(_maxAgeFrames, _flatMaxXzDist);
        }
    }

    public float FlatMaxXzDist
    {
        get => _flatMaxXzDist;
        set
        {
            _flatMaxXzDist = Math.Clamp(value, 0.015f, 0.25f);
            if (IsLocallyInstalled) NativeSimd.perfopt_ground_ray_hook_set_params(_maxAgeFrames, _flatMaxXzDist);
        }
    }

    public void GetStats(out ulong hits, out ulong flatHits, out ulong misses, out ulong aiTierHits, out double hitPct, out nuint callSite)
    {
        ulong h = 0, fh = 0, m = 0, th = 0;
        nuint site = 0;
        if (IsLocallyInstalled)
        {
            NativeSimd.perfopt_ground_ray_hook_get_stats(&h, &fh, &m, &site);
            NativeSimd.perfopt_get_ground_ray_tier_hits(&th);
        }
        hits = h; flatHits = fh; misses = m; aiTierHits = th; callSite = site;
        hitPct = NativeHookHelper.ComputePct(h, h + m);
    }

    public static void Initialize(bool initialEnabled, int maxAgeFrames, float flatMaxXzDist, bool tierAwareEnabled = true)
        => Instance.InitializeCore(initialEnabled, maxAgeFrames, flatMaxXzDist, tierAwareEnabled);

    private void InitializeCore(bool initialEnabled, int maxAgeFrames, float flatMaxXzDist, bool tierAwareEnabled)
    {
        _maxAgeFrames = Math.Clamp(maxAgeFrames, 1, 60);
        _flatMaxXzDist = Math.Clamp(flatMaxXzDist, 0.015f, 0.25f);
        _tierAwareEnabled = tierAwareEnabled;
        DeferInstall(initialEnabled, InstallDeferred);
    }

    private void InstallDeferred()
    {
        var errors = new List<string>();
        bool mcOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(MovementContext),
            nameof(MovementContext.GroundCollisionRaycast),
            new[] { typeof(Ray), typeof(float), typeof(float), typeof(float), typeof(RaycastHit).MakeByRefType() },
            "MovementContext.GroundCollisionRaycast",
            out System.Reflection.MethodBase mcMethod,
            out _,
            out _mcGroundBasePtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            YieldInstall("MovementContext.GroundCollisionRaycast", yieldReason);
            return;
        }

        bool playerOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("_player", out int offMcPlayer, errors);

        if (!mcOk || !playerOk || _mcGroundBasePtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        nuint installedSite = 0;
        bool ok = NativeSimd.perfopt_install_ground_ray_hook((nuint)_mcGroundBasePtr, offMcPlayer, &installedSite) != 0;

        if (CompleteInstall(
            UserEnabled,
            ok,
            $"x64 10B prologue/mask mismatch in GroundCollisionRaycast (base=0x{_mcGroundBasePtr:X})",
            applyInitialParams: () =>
            {
                NativeSimd.perfopt_ground_ray_hook_set_params(_maxAgeFrames, _flatMaxXzDist);
                NativeSimd.perfopt_set_ground_ray_tier_enabled(_tierAwareEnabled ? 1 : 0);
            },
            logInstalled: () =>
            {
                GetStats(out _, out _, out _, out _, out _, out nuint site);
                Plugin.Log?.LogInfo($"[PhysicsRaycastCacheOpt] Installed native x64 GroundCollisionRaycast prologue cache at 0x{site:X} (FlatXZ={_flatMaxXzDist:F2}m, TierAware={_tierAwareEnabled}, Enabled={UserEnabled}, RaidArmed={PerfOptFrameDriver.IsInRaid}).");
            }))
        {
            BindPrologueLateGuard(mcMethod, "MovementContext.GroundCollisionRaycast");
        }
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindBool("perfopt:PhysRaycastCache.TierAwareEnabled", () => TierAwareEnabled, v => TierAwareEnabled = v);
        mutators.BindInt("perfopt:PhysRaycastCache.MaxAgeFrames", () => MaxAgeFrames, v => MaxAgeFrames = v);
        mutators.BindFloat("perfopt:PhysRaycastCache.FlatMaxXzDist", () => FlatMaxXzDist, v => FlatMaxXzDist = v);
    }

    public override object CaptureSnapshot()
    {
        GetStats(out ulong hits, out ulong flatHits, out ulong misses, out ulong aiTierHits, out double hitPct, out nuint site);
        return new
        {
            enabled = Enabled,
            tier_aware_enabled = TierAwareEnabled,
            healthy = IsHealthy,
            native_installed = Installed,
            call_site = NativeHookHelper.FormatAddress(site),
            max_age_frames = MaxAgeFrames,
            flat_max_xz_dist = FlatMaxXzDist,
            ground_hits = hits,
            flat_hits = flatHits,
            ai_tier_hits = aiTierHits,
            ground_misses = misses,
            ground_hit_pct = hitPct
        };
    }
}
