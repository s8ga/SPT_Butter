using System;
using System.Collections.Generic;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 10B-1: Pure native x64 zero-marshaling OverlapSphereNonAlloc caches for
/// `ColliderExtrusion.RefreshNeighbours` (0x1CF6EE0) and
/// `SimpleCharacterController.UpdateNeighboursColliders` (0x1D0CB80).
/// Eliminates ~278k managed-native Harmony transitions per raid and splits movement
/// tolerance (`ceMaxMoveDist = 0.28m` for ColliderExtrusion vs `0.12m` for SimpleCC).
/// </summary>
internal static unsafe class PhysicsOverlapCacheOpt
{
    private const uint CeCalcThroughMotionScanStart = 0x100u;
    private const uint CeCalcThroughMotionScanEnd = 0x240u;
    private const uint CeCalc0ScanStart = 0x100u;
    private const uint CeCalc0ScanEnd = 0x220u;
    private const uint CeCalc3ScanStart = 0x40u;
    private const uint CeCalc3ScanEnd = 0xE0u;
    private const uint CamSafePosScanStart = 0x200u;
    private const uint CamSafePosScanEnd = 0x2E0u;
    private const uint SccResolvePenetrationScanStart = 0x80u;
    private const uint SccResolvePenetrationScanEnd = 0x200u;

    private static int _arrDataOffset = Il2CppLookup.FallbackArrayDataOffset;
    private static int _cachedPtrOffset = Il2CppLookup.FallbackCachedPtrOffset;
    private static int _ceArrOffset = -1;
    private static int _ceCountOffset = -1;
    private static int _ceHaloOffset = -1;
    private static int _sccHaloOffset = -1;
    private static int _caArrOffset = -1;
    private static int _caCountOffset = -1;
    private static bool _offsetsValid;

    private static bool _deferPending;
    private static bool _ceInstalled;
    private static bool _ceCamInstalled;
    private static bool _sccInstalled;
    private static bool _ceYielded;
    private static bool _ceCamYielded;
    private static bool _sccYielded;
    private static volatile bool _userEnabled;
    private static volatile bool _camUserEnabled = true;
    private static bool _isHealthy;
    private static string _healthDetail = "uninitialized";

    private static int _ceMaxAgeFrames = 32;
    private static int _sccMaxAgeFrames = 20;
    private static float _sccMaxMoveDist = 0.18f;
    private static float _ceMaxMoveDist = 0.28f;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool OffsetsValid => _offsetsValid;
    public static bool CeInstalled => _ceInstalled && NativeSimd.perfopt_overlap_ce_hook_is_installed() != 0;
    public static bool CeCamInstalled => _ceCamInstalled && NativeSimd.perfopt_overlap_ce_cam_hook_is_installed() != 0;
    public static bool SccInstalled => _sccInstalled && NativeSimd.perfopt_overlap_scc_hook_is_installed() != 0;
    public static bool IsHealthy => _deferPending || _isHealthy;
    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => (CeInstalled || SccInstalled) && _userEnabled;
        set
        {
            _userEnabled = value;
            int flag = (value && PerfOptFrameDriver.IsInRaid) ? 1 : 0;
            if (_ceInstalled) NativeSimd.perfopt_overlap_ce_hook_set_enabled(flag);
            if (_ceCamInstalled) NativeSimd.perfopt_overlap_ce_cam_hook_set_enabled((flag != 0 && _camUserEnabled) ? 1 : 0);
            if (_sccInstalled) NativeSimd.perfopt_overlap_scc_hook_set_enabled(flag);
            if (flag == 0) NativeSimd.perfopt_overlap_cache_reset();
        }
    }

    public static bool CameraEnabled
    {
        get => CeCamInstalled && _userEnabled && _camUserEnabled;
        set
        {
            _camUserEnabled = value;
            if (_ceCamInstalled)
            {
                NativeSimd.perfopt_overlap_ce_cam_hook_set_enabled((value && _userEnabled && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    internal static void SetRaidActive(bool inRaid)
    {
        NativeSimd.perfopt_overlap_cache_reset();
        int flag = (_userEnabled && inRaid) ? 1 : 0;
        if (_ceInstalled) NativeSimd.perfopt_overlap_ce_hook_set_enabled(flag);
        if (_ceCamInstalled) NativeSimd.perfopt_overlap_ce_cam_hook_set_enabled((flag != 0 && _camUserEnabled) ? 1 : 0);
        if (_sccInstalled) NativeSimd.perfopt_overlap_scc_hook_set_enabled(flag);
    }

    public static int MaxAgeFrames
    {
        get => _sccMaxAgeFrames;
        set
        {
            _sccMaxAgeFrames = Math.Clamp(value, 1, 60);
            _ceMaxAgeFrames = Math.Clamp(value + 12, 1, 60);
            ApplyParams();
        }
    }

    public static int CeMaxAgeFrames
    {
        get => _ceMaxAgeFrames;
        set
        {
            _ceMaxAgeFrames = Math.Clamp(value, 1, 60);
            ApplyParams();
        }
    }

    public static int SccMaxAgeFrames
    {
        get => _sccMaxAgeFrames;
        set
        {
            _sccMaxAgeFrames = Math.Clamp(value, 1, 60);
            ApplyParams();
        }
    }

    public static float MaxMoveDist
    {
        get => _sccMaxMoveDist;
        set
        {
            _sccMaxMoveDist = Math.Clamp(value, 0.02f, 0.25f);
            ApplyParams();
        }
    }

    public static float CeMaxMoveDist
    {
        get => _ceMaxMoveDist;
        set
        {
            _ceMaxMoveDist = Math.Clamp(value, 0.02f, 0.45f);
            ApplyParams();
        }
    }

    private static void ApplyParams()
    {
        NativeSimd.perfopt_overlap_ce_hook_set_params(_ceMaxAgeFrames, _ceMaxMoveDist);
        NativeSimd.perfopt_overlap_scc_hook_set_params(_sccMaxAgeFrames, _sccMaxMoveDist);
    }

    public static void GetCeStats(out ulong hits, out ulong misses, out double hitPct, out nuint site, out uint siteCount)
    {
        ulong h = 0, m = 0;
        nuint s = 0;
        uint sc = 0;
        if (_ceInstalled) NativeSimd.perfopt_overlap_ce_hook_get_stats(&h, &m, &s, &sc);
        hits = h; misses = m; site = s; siteCount = sc;
        hitPct = NativeHookHelper.ComputePct(h, h + m);
    }

    public static void GetCeCamStats(out ulong hits, out ulong misses, out double hitPct, out nuint site)
    {
        ulong h = 0, m = 0;
        nuint s = 0;
        if (_ceCamInstalled) NativeSimd.perfopt_overlap_ce_cam_hook_get_stats(&h, &m, &s);
        hits = h; misses = m; site = s;
        hitPct = NativeHookHelper.ComputePct(h, h + m);
    }

    public static void GetSccStats(out ulong hits, out ulong misses, out double hitPct, out nuint site)
    {
        ulong h = 0, m = 0;
        nuint s = 0;
        if (_sccInstalled) NativeSimd.perfopt_overlap_scc_hook_get_stats(&h, &m, &s);
        hits = h; misses = m; site = s;
        hitPct = NativeHookHelper.ComputePct(h, h + m);
    }

    public static void Initialize(bool initialEnabled, int ceMaxAgeFrames, int sccMaxAgeFrames, float sccMaxMoveDist, float ceMaxMoveDist, bool cameraEnabled = true)
    {
        _ceInstalled = false;
        _ceCamInstalled = false;
        _sccInstalled = false;
        _ceYielded = false;
        _ceCamYielded = false;
        _sccYielded = false;
        _userEnabled = initialEnabled;
        _camUserEnabled = cameraEnabled;
        _ceMaxAgeFrames = Math.Clamp(ceMaxAgeFrames, 1, 60);
        _sccMaxAgeFrames = Math.Clamp(sccMaxAgeFrames, 1, 60);
        _sccMaxMoveDist = Math.Clamp(sccMaxMoveDist, 0.02f, 0.25f);
        _ceMaxMoveDist = Math.Clamp(ceMaxMoveDist, 0.02f, 0.45f);
        NativeSimd.perfopt_overlap_cache_reset();
        _deferPending = true;
        _isHealthy = false;
        _healthDetail = "deferred_post_chainloader";
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!_deferPending)
        {
            return;
        }
        _deferPending = false;

        var errors = new List<string>();
        if (!ResolveOffsets(errors))
        {
            _isHealthy = false;
            _healthDetail = string.Join("; ", errors);
            Plugin.Log?.LogWarning($"[UpgradeCheck] [phys_overlap_cache] Offset resolution failed ({_healthDetail}); native hooks skipped safely.");
            return;
        }

        // 1) Resolve & install ColliderExtrusion.RefreshNeighbours callers
        bool ceTargetOk = Il2CppLookup.TryGetDirectMethod(
            typeof(global::ColliderExtrusion),
            nameof(global::ColliderExtrusion.RefreshNeighbours),
            new[] { typeof(Vector3), typeof(Vector3) },
            out _,
            out IntPtr ceRefreshPtr,
            errors);

        bool ceCtmOk = Il2CppLookup.TryResolveMidFunctionTarget(
            typeof(global::ColliderExtrusion),
            nameof(global::ColliderExtrusion.CalculateThroughMotion),
            new[] { typeof(Vector3) },
            "ColliderExtrusion.CalculateThroughMotion",
            out _,
            out IntPtr ceCtmPtr,
            out _ceYielded,
            out _,
            errors);

        if (!_ceYielded && ceTargetOk && ceCtmOk && ceRefreshPtr != IntPtr.Zero && ceCtmPtr != IntPtr.Zero)
        {
            var callerBases = stackalloc nuint[3];
            var scanStarts = stackalloc uint[3];
            var scanEnds = stackalloc uint[3];
            int cnt = 1;
            callerBases[0] = (nuint)ceCtmPtr;
            scanStarts[0] = CeCalcThroughMotionScanStart;
            scanEnds[0] = CeCalcThroughMotionScanEnd;

            if (Il2CppLookup.TryGetDirectMethod(
                    typeof(global::ColliderExtrusion),
                    nameof(global::ColliderExtrusion.Calculate),
                    Type.EmptyTypes,
                    out _,
                    out IntPtr ceCalc0Ptr)
                && ceCalc0Ptr != IntPtr.Zero
                && Il2CppLookup.IsAddressInGameAssembly(ceCalc0Ptr))
            {
                callerBases[cnt] = (nuint)ceCalc0Ptr;
                scanStarts[cnt] = CeCalc0ScanStart;
                scanEnds[cnt] = CeCalc0ScanEnd;
                cnt++;
            }

            if (Il2CppLookup.TryGetDirectMethod(
                    typeof(global::ColliderExtrusion),
                    nameof(global::ColliderExtrusion.Calculate),
                    new[] { typeof(Vector3), typeof(Quaternion), typeof(float) },
                    out _,
                    out IntPtr ceCalc3Ptr)
                && ceCalc3Ptr != IntPtr.Zero
                && Il2CppLookup.IsAddressInGameAssembly(ceCalc3Ptr))
            {
                callerBases[cnt] = (nuint)ceCalc3Ptr;
                scanStarts[cnt] = CeCalc3ScanStart;
                scanEnds[cnt] = CeCalc3ScanEnd;
                cnt++;
            }

            int ceSites = NativeSimd.perfopt_overlap_ce_hook_install(
                callerBases,
                scanStarts,
                scanEnds,
                cnt,
                (nuint)ceRefreshPtr,
                _ceArrOffset,
                _ceCountOffset,
                _ceHaloOffset,
                _arrDataOffset,
                _cachedPtrOffset);

            _ceInstalled = ceSites > 0;
            if (!_ceInstalled)
            {
                errors.Add($"CE RefreshNeighbours x64 callsite mismatch (Refresh=0x{ceRefreshPtr:X})");
            }
            else if (Il2CppLookup.TryResolveMidFunctionTarget(
                         typeof(global::EFT.CameraControl.CameraState),
                         nameof(global::EFT.CameraControl.CameraState.CalculateSafePosition),
                         new[] { typeof(global::ColliderExtrusion), typeof(Vector3), typeof(Quaternion), typeof(Vector3) },
                         "CameraState.CalculateSafePosition",
                         out _,
                         out IntPtr camSafePosPtr,
                         out _ceCamYielded,
                         out _,
                         errors) && camSafePosPtr != IntPtr.Zero)
            {
                _ceCamInstalled = NativeSimd.perfopt_overlap_ce_cam_hook_install(
                    (nuint)camSafePosPtr, CamSafePosScanStart, CamSafePosScanEnd) != 0;
                if (!_ceCamInstalled)
                {
                    errors.Add($"CameraState.CalculateSafePosition RefreshNeighbours callsite mismatch (Calc=0x{camSafePosPtr:X})");
                }
            }
        }

        // 2) Resolve & install SimpleCharacterController.UpdateNeighboursColliders inside ResolvePenetration (8-arg)
        bool sccTargetOk = Il2CppLookup.TryGetDirectMethod(
            typeof(global::SimpleCharacterController),
            nameof(global::SimpleCharacterController.UpdateNeighboursColliders),
            new[] { typeof(Collider), typeof(global::SimpleCharacterController.CollidersArray), typeof(Vector3) },
            out _,
            out IntPtr sccUpdPtr,
            errors);

        bool sccResOk = Il2CppLookup.TryResolveMidFunctionTarget(
            typeof(global::SimpleCharacterController),
            nameof(global::SimpleCharacterController.ResolvePenetration),
            new[]
            {
                typeof(Collider),
                typeof(global::SimpleCharacterController.CollidersArray),
                typeof(Vector3),
                typeof(float),
                typeof(bool),
                typeof(Vector3).MakeByRefType(),
                typeof(Vector3).MakeByRefType(),
                typeof(bool).MakeByRefType()
            },
            "SimpleCharacterController.ResolvePenetration",
            out _,
            out IntPtr sccResolvePtr,
            out _sccYielded,
            out _,
            errors);

        if (!_sccYielded && sccTargetOk && sccResOk && sccUpdPtr != IntPtr.Zero && sccResolvePtr != IntPtr.Zero)
        {
            _sccInstalled = NativeSimd.perfopt_overlap_scc_hook_install(
                (nuint)sccResolvePtr,
                SccResolvePenetrationScanStart,
                SccResolvePenetrationScanEnd,
                (nuint)sccUpdPtr,
                _sccHaloOffset,
                _caArrOffset,
                _caCountOffset,
                _arrDataOffset,
                _cachedPtrOffset) != 0;

            if (!_sccInstalled)
            {
                errors.Add($"SCC UpdateNeighboursColliders x64 callsite mismatch (Upd=0x{sccUpdPtr:X})");
            }
        }

        ApplyParams();
        _isHealthy = _offsetsValid
            && (_ceInstalled || _ceYielded)
            && (_ceCamInstalled || _ceCamYielded || _ceYielded)
            && (_sccInstalled || _sccYielded);
        _healthDetail = _isHealthy ? "ok" : string.Join("; ", errors);
        Enabled = _userEnabled && _isHealthy;
        TryRegisterCodeCavesWithTelemetry();

        GetCeStats(out _, out _, out _, out nuint ceSite, out uint ceSiteCount);
        GetCeCamStats(out _, out _, out _, out nuint ceCamSite);
        GetSccStats(out _, out _, out _, out nuint sccSite);
        if (_isHealthy)
        {
            Plugin.Log?.LogInfo($"[PhysicsOverlapCacheOpt] Installed native x64 hooks (CE sites={ceSiteCount} primary=0x{ceSite:X} cam=0x{ceCamSite:X} move={_ceMaxMoveDist:F2}m, SCC site=0x{sccSite:X} move={_sccMaxMoveDist:F2}m, Enabled={Enabled}, CamEnabled={_camUserEnabled}).");
        }
        else
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [phys_overlap_cache] Partial/failed native hook install ({_healthDetail}).");
        }
    }

    private static bool _ceCaveRegistered;
    private static bool _sccCaveRegistered;

    public static void TryRegisterCodeCavesWithTelemetry()
    {
        NativeHookHelper.TryRegisterCave(
            ref _ceCaveRegistered, _ceInstalled, "CeOverlapNativeStub", NativeSimd.perfopt_overlap_ce_hook_get_cave);
        NativeHookHelper.TryRegisterCave(
            ref _sccCaveRegistered, _sccInstalled, "SccOverlapNativeStub", NativeSimd.perfopt_overlap_scc_hook_get_cave);
    }

    public static void OnRaidExit()
    {
        NativeSimd.perfopt_overlap_cache_reset();
    }

    public static void Shutdown()
    {
        _deferPending = false;
        _ceCamInstalled = false;
        if (_sccInstalled)
        {
            NativeSimd.perfopt_overlap_scc_hook_uninstall();
            _sccInstalled = false;
        }
        if (_ceInstalled)
        {
            NativeSimd.perfopt_overlap_ce_hook_uninstall();
            _ceInstalled = false;
        }
        NativeSimd.perfopt_overlap_cache_reset();
    }

    private static bool ResolveOffsets(List<string> errors)
    {
        if (_offsetsValid) return true;
        _arrDataOffset = Il2CppLookup.ArrayDataOffset;
        _cachedPtrOffset = Il2CppLookup.UnityObjectCachedPtrOffset;

        bool ok =
            Il2CppLookup.TryGetFieldOffset<global::ColliderExtrusion>("_neighboursColliders", out _ceArrOffset, errors)
            & Il2CppLookup.TryGetFieldOffset<global::ColliderExtrusion>("_neighboursCount", out _ceCountOffset, errors)
            & Il2CppLookup.TryGetFieldOffset<global::ColliderExtrusion>("_castHalo", out _ceHaloOffset, errors)
            & Il2CppLookup.TryGetFieldOffset<global::SimpleCharacterController>("_castHalo", out _sccHaloOffset, errors)
            & Il2CppLookup.TryGetFieldOffset<global::SimpleCharacterController.CollidersArray>("colliders", out _caArrOffset, errors)
            & Il2CppLookup.TryGetFieldOffset<global::SimpleCharacterController.CollidersArray>("count", out _caCountOffset, errors);

        _offsetsValid = ok;
        return ok;
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "phys_overlap_cache";
        public bool Enabled { get => PhysicsOverlapCacheOpt.Enabled; set => PhysicsOverlapCacheOpt.Enabled = value; }
        public bool IsHealthy => PhysicsOverlapCacheOpt.IsHealthy;
        public string HealthDetail => PhysicsOverlapCacheOpt.HealthDetail;
        public int ActiveNativeHookCount => (_ceInstalled ? 1 : 0) + (_ceCamInstalled ? 1 : 0) + (_sccInstalled ? 1 : 0);
        public void SetRaidActive(bool inRaid) => PhysicsOverlapCacheOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => PhysicsOverlapCacheOpt.TryRegisterCodeCavesWithTelemetry();
        public void InstallDeferredNativeHooks() => PhysicsOverlapCacheOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => PhysicsOverlapCacheOpt.OnRaidExit();
        public void Shutdown() => PhysicsOverlapCacheOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:PhysOverlapCache.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:PhysOverlapCache.CameraEnabled", () => CameraEnabled, v => CameraEnabled = v);
            mutators.BindInt("perfopt:PhysOverlapCache.MaxAgeFrames", () => MaxAgeFrames, v => MaxAgeFrames = v);
            mutators.BindInt("perfopt:PhysOverlapCache.CeMaxAgeFrames", () => CeMaxAgeFrames, v => CeMaxAgeFrames = v);
            mutators.BindInt("perfopt:PhysOverlapCache.SccMaxAgeFrames", () => SccMaxAgeFrames, v => SccMaxAgeFrames = v);
            mutators.BindFloat("perfopt:PhysOverlapCache.MaxMoveDist", () => MaxMoveDist, v => MaxMoveDist = v);
            mutators.BindFloat("perfopt:PhysOverlapCache.CeMaxMoveDist", () => CeMaxMoveDist, v => CeMaxMoveDist = v);
        }

        public object CaptureSnapshot()
        {
            GetCeStats(out ulong ceHits, out ulong ceMisses, out double cePct, out nuint ceSite, out uint ceSiteCount);
            GetCeCamStats(out ulong ceCamHits, out ulong ceCamMisses, out double ceCamPct, out nuint ceCamSite);
            GetSccStats(out ulong sccHits, out ulong sccMisses, out double sccPct, out nuint sccSite);
            return new
            {
                enabled = PhysicsOverlapCacheOpt.Enabled,
                healthy = IsHealthy,
                offsets_valid = OffsetsValid,
                native_ce_installed = CeInstalled,
                native_ce_cam_installed = CeCamInstalled,
                ce_cam_enabled = CameraEnabled,
                native_scc_installed = SccInstalled,
                ce_site = NativeHookHelper.FormatAddress(ceSite),
                ce_site_count = ceSiteCount,
                ce_cam_site = NativeHookHelper.FormatAddress(ceCamSite),
                scc_site = NativeHookHelper.FormatAddress(sccSite),
                ce_max_age_frames = CeMaxAgeFrames,
                scc_max_age_frames = SccMaxAgeFrames,
                scc_max_move_dist = MaxMoveDist,
                ce_max_move_dist = CeMaxMoveDist,
                ce_hits = ceHits,
                ce_misses = ceMisses,
                ce_hit_pct = cePct,
                ce_cam_hits = ceCamHits,
                ce_cam_misses = ceCamMisses,
                ce_cam_hit_pct = ceCamPct,
                scc_hits = sccHits,
                scc_misses = sccMisses,
                scc_hit_pct = sccPct
            };
        }
    }
}
