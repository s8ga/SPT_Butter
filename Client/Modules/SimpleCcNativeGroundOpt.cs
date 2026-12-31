using System;
using System.Collections.Generic;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Installs an upgrade-resilient, zero-marshaling native x64 short-circuit stub at the tail of
/// `SimpleCharacterController.Move` (`Move+0x4F9` in EFT 1.3.5, generalized across `0x380..0x700`
/// and non-volatile GPRs / disp8+disp32) so `_isGrounded || PhysicsScene.Raycast(...)` short-circuits
/// in ~1 ns without CoreCLR transition overhead.
/// </summary>
internal sealed unsafe class SimpleCcNativeGroundOpt : SingleNativeHookModule
{
    // Wide scan window covering Move tail across minor EFT codegen shifts while still enforcing a unique 1-match signature
    private const uint ScanStartOffset = 0x380u;
    private const uint ScanEndOffset = 0x700u;

    private int _isGroundedOffset = -1;
    private int _isAbsGroundedOffset = -1;
    private IntPtr _moveBasePtr = IntPtr.Zero;
    private bool _cacheEnabled = true;

    public static SimpleCcNativeGroundOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "scc_native_ground";
    protected override string EnabledMutatorKey => "perfopt:SccNativeGround.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override string CaveName => "SimpleCcMoveGroundStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_scc_ground_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_scc_ground_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_scc_ground_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_scc_ground_hook_uninstall();
    protected override void ResetNativeCache() => NativeSimd.perfopt_scc_ground_cache_reset();

    public bool CacheEnabled
    {
        get => Installed ? NativeSimd.perfopt_scc_ground_is_cache_enabled() != 0 : _cacheEnabled;
        set
        {
            _cacheEnabled = value;
            if (IsLocallyInstalled)
            {
                NativeSimd.perfopt_scc_ground_set_cache_enabled(value ? 1 : 0);
            }
        }
    }

    public void GetStats(out ulong hits, out ulong cacheHits, out ulong negCacheHits, out ulong misses, out double hitPct, out nuint callSite)
    {
        ulong h = 0, ch = 0, nch = 0, m = 0;
        nuint site = 0;
        if (IsLocallyInstalled)
        {
            NativeSimd.perfopt_scc_ground_hook_get_stats(&h, &m, &site);
            NativeSimd.perfopt_scc_ground_hook_get_cache_hits(&ch);
            NativeSimd.perfopt_scc_ground_hook_get_neg_cache_hits(&nch);
        }
        hits = h;
        cacheHits = ch;
        negCacheHits = nch;
        misses = m;
        ulong total = h + ch + nch + m;
        hitPct = NativeHookHelper.ComputePct(h + ch + nch, total);
        callSite = site;
    }

    public static void Initialize(bool initialEnabled, bool cacheEnabled = true)
        => Instance.InitializeCore(initialEnabled, cacheEnabled);

    private void InitializeCore(bool initialEnabled, bool cacheEnabled)
    {
        _cacheEnabled = cacheEnabled;
        DeferInstall(initialEnabled, InstallDeferred);
    }

    private void InstallDeferred()
    {
        var errors = new List<string>();
        bool fieldsOk =
            Il2CppLookup.TryGetFieldOffset<global::SimpleCharacterController>("_isGrounded", out _isGroundedOffset, errors)
            & Il2CppLookup.TryGetFieldOffset<global::SimpleCharacterController>("_isAbsoluteGrounded", out _isAbsGroundedOffset, errors);

        bool methodOk = Il2CppLookup.TryResolveMidFunctionTarget(
            typeof(global::SimpleCharacterController),
            nameof(global::SimpleCharacterController.Move),
            new[] { typeof(Vector3), typeof(float) },
            "SimpleCharacterController.Move",
            out _,
            out _moveBasePtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            YieldInstall("SimpleCharacterController.Move", yieldReason);
            return;
        }

        if (!fieldsOk || !methodOk || _moveBasePtr == IntPtr.Zero)
        {
            FailInstall($"Metadata changed ({string.Join("; ", errors)})");
            return;
        }

        bool ok = NativeSimd.perfopt_scc_ground_hook_install(
            (nuint)_moveBasePtr,
            ScanStartOffset,
            ScanEndOffset,
            _isGroundedOffset,
            _isAbsGroundedOffset) != 0;

        CompleteInstall(
            UserEnabled,
            ok,
            $"x64 signature mismatch in Move [0x{ScanStartOffset:X}..0x{ScanEndOffset:X}] (offG=0x{_isGroundedOffset:X}, offA=0x{_isAbsGroundedOffset:X})",
            applyInitialParams: () => NativeSimd.perfopt_scc_ground_set_cache_enabled(_cacheEnabled ? 1 : 0),
            logInstalled: () =>
            {
                GetStats(out _, out _, out _, out _, out _, out nuint site);
                Plugin.Log?.LogInfo($"[SimpleCcNativeGroundOpt] Installed native x64 short-circuit at 0x{site:X} (Move=0x{_moveBasePtr:X}+0x{(ulong)site - (ulong)_moveBasePtr:X}, _isGrounded=+0x{_isGroundedOffset:X}, Enabled={UserEnabled}, CacheEnabled={_cacheEnabled}, RaidArmed={PerfOptFrameDriver.IsInRaid}).");
            });
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindBool("perfopt:SccNativeGround.CacheEnabled", () => CacheEnabled, v => CacheEnabled = v);
    }

    public override object CaptureSnapshot()
    {
        GetStats(out ulong hits, out ulong cacheHits, out ulong negCacheHits, out ulong misses, out double hitPct, out nuint site);
        return new
        {
            installed = Installed,
            healthy = IsHealthy,
            enabled = Enabled,
            cache_enabled = CacheEnabled,
            call_site = NativeHookHelper.FormatAddress(site),
            hits,
            cache_hits = cacheHits,
            neg_cache_hits = negCacheHits,
            misses,
            hit_pct = hitPct
        };
    }
}
