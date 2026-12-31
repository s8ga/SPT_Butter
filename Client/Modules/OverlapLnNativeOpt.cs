using System;
using System.Collections.Generic;
using EFT;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 16A: Pure native x64 zero-marshaling spatial+direction cache for
/// `EFT.Player+FirearmController.OverlapLn` (14B prologue, `0x779B70`).
/// Local player caches ONLY clear (0.0f) results (<=1.5 cm, <=1.6 deg, <=3f);
/// AI bots cache within <=8 cm, <=5.7 deg, <=12f.
/// </summary>
internal sealed unsafe class OverlapLnNativeOpt : SingleNativeHookModule
{
    private int _localMaxAge = 3;
    private int _botMaxAge = 24;

    public static OverlapLnNativeOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "overlap_ln_native";
    protected override string EnabledMutatorKey => "perfopt:OverlapLn.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override string CaveName => "OverlapLnCacheStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_ovln_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_ovln_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_ovln_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_ovln_hook_uninstall();
    protected override void ResetNativeCache() => NativeSimd.perfopt_ovln_cache_reset();

    public int LocalMaxAge
    {
        get => _localMaxAge;
        set
        {
            _localMaxAge = Math.Clamp(value, 0, 16);
            if (IsLocallyInstalled) NativeSimd.perfopt_ovln_hook_set_params(_localMaxAge, _botMaxAge);
        }
    }

    public int BotMaxAge
    {
        get => _botMaxAge;
        set
        {
            _botMaxAge = Math.Clamp(value, 0, 60);
            if (IsLocallyInstalled) NativeSimd.perfopt_ovln_hook_set_params(_localMaxAge, _botMaxAge);
        }
    }

    public void GetStats(out ulong hits, out ulong localHits, out ulong botHits, out ulong misses, out double hitPct, out nuint site)
    {
        ulong h = 0, lh = 0, bh = 0, m = 0; nuint st = 0;
        if (IsLocallyInstalled) NativeSimd.perfopt_ovln_hook_get_stats(&h, &lh, &bh, &m, &st);
        hits = h; localHits = lh; botHits = bh; misses = m; site = st;
        hitPct = NativeHookHelper.ComputePct(h, h + m);
    }

    public static void Initialize(bool initialEnabled, int localMaxAge = 3, int botMaxAge = 24)
        => Instance.InitializeCore(initialEnabled, localMaxAge, botMaxAge);

    private void InitializeCore(bool initialEnabled, int localMaxAge, int botMaxAge)
    {
        _localMaxAge = Math.Clamp(localMaxAge, 0, 16);
        _botMaxAge = Math.Clamp(botMaxAge, 0, 60);
        DeferInstall(initialEnabled, InstallDeferred);
    }

    private void InstallDeferred()
    {
        var errors = new List<string>();
        bool ovlnOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(Player.FirearmController),
            nameof(Player.FirearmController.OverlapLn),
            new[] { typeof(Vector3), typeof(float), typeof(bool).MakeByRefType(), typeof(Il2CppSystem.Nullable<Vector3>) },
            "FirearmController.OverlapLn",
            out System.Reflection.MethodBase ovlnMethod,
            out _,
            out IntPtr ovlnPtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            YieldInstall("FirearmController.OverlapLn", yieldReason);
            return;
        }

        bool getUpOk = Il2CppLookup.TryGetDirectMethod(
            typeof(Transform),
            "get_up",
            Type.EmptyTypes,
            out _,
            out IntPtr getUpPtr,
            errors);

        bool wrOk = Il2CppLookup.TryGetFieldOffset<Player.AbstractHandsController>(
            "<WeaponRoot>k__BackingField", out int offWeaponRoot, errors);

        bool fcPlayerOk = Il2CppLookup.TryGetFieldOffset<Player.FirearmController>(
            "_player", out int offFcPlayer, errors);

        if (!ovlnOk || !getUpOk || !wrOk || !fcPlayerOk || ovlnPtr == IntPtr.Zero || getUpPtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        bool ok = NativeSimd.perfopt_ovln_hook_install(
            (nuint)ovlnPtr, (nuint)getUpPtr, offWeaponRoot, offFcPlayer) != 0;

        if (CompleteInstall(
            UserEnabled,
            ok,
            $"OverlapLn 14B prologue x64 signature mismatch at 0x{ovlnPtr:X}",
            applyInitialParams: () => NativeSimd.perfopt_ovln_hook_set_params(_localMaxAge, _botMaxAge),
            logInstalled: () =>
            {
                GetStats(out _, out _, out _, out _, out _, out nuint site);
                Plugin.Log?.LogInfo($"[OverlapLnNativeOpt] Installed native x64 OverlapLn cache at 0x{site:X} (GetUp=0x{getUpPtr:X}, WR=+0x{offWeaponRoot:X}, Player=+0x{offFcPlayer:X}, LocalMaxAge={_localMaxAge}f, BotMaxAge={_botMaxAge}f, Enabled={UserEnabled}).");
            }))
        {
            BindPrologueLateGuard(ovlnMethod, "FirearmController.OverlapLn");
        }
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindInt("perfopt:OverlapLn.LocalMaxAge", () => LocalMaxAge, v => LocalMaxAge = v);
        mutators.BindInt("perfopt:OverlapLn.BotMaxAge", () => BotMaxAge, v => BotMaxAge = v);
    }

    public override object CaptureSnapshot()
    {
        GetStats(out ulong hits, out ulong localHits, out ulong botHits, out ulong misses, out double hitPct, out nuint site);
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            hits,
            local_hits = localHits,
            bot_hits = botHits,
            misses,
            hit_pct = hitPct,
            local_max_age = LocalMaxAge,
            bot_max_age = BotMaxAge,
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
