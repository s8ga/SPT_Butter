using System;
using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 23 (`23A` + `23B` + `23C`): Stage 4 `UnityPlayer.dll` Culling &amp; LOD
/// AVX2/software-prefetch JobQueue accelerators (`CalculateLODJob`, `CullScene::FilterRenderers`,
/// and `CullScene::FrustumCull12Planes`), installed once at load time and toggled via atomic
/// data-gating for zero runtime `.text` rewrites across worker threads.
/// </summary>
internal static unsafe class UnityCullLodOpt
{
    private static bool _lodInstalled;
    private static bool _filterInstalled;
    private static bool _frustumInstalled;
    private static volatile bool _userEnabled;
    private static volatile bool _userLodEnabled;
    private static volatile bool _userFilterEnabled;
    private static volatile bool _userFrustumEnabled;
    private static string _healthDetail = "uninitialized";

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool LodCalcInstalled => _lodInstalled && NativeSimd.perfopt_unity_lod_calc_job_is_installed() != 0;
    public static bool CullFilterInstalled => _filterInstalled && NativeSimd.perfopt_unity_cull_filter_is_installed() != 0;
    public static bool FrustumCullInstalled => _frustumInstalled && NativeSimd.perfopt_unity_frustum_cull_is_installed() != 0;

    public static bool IsHealthy => LodCalcInstalled && CullFilterInstalled && FrustumCullInstalled;
    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => IsHealthy && _userEnabled;
        set
        {
            _userEnabled = value;
            ApplyNativeStates(PerfOptFrameDriver.IsInRaid);
        }
    }

    public static bool LodCalcJobEnabled
    {
        get => LodCalcInstalled && _userLodEnabled;
        set
        {
            _userLodEnabled = value;
            ApplyNativeStates(PerfOptFrameDriver.IsInRaid);
        }
    }

    public static bool CullFilterEnabled
    {
        get => CullFilterInstalled && _userFilterEnabled;
        set
        {
            _userFilterEnabled = value;
            ApplyNativeStates(PerfOptFrameDriver.IsInRaid);
        }
    }

    public static bool FrustumCullEnabled
    {
        get => FrustumCullInstalled && _userFrustumEnabled;
        set
        {
            _userFrustumEnabled = value;
            ApplyNativeStates(PerfOptFrameDriver.IsInRaid);
        }
    }

    internal static void SetRaidActive(bool inRaid)
    {
        ApplyNativeStates(inRaid);
    }

    private static void ApplyNativeStates(bool inRaid)
    {
        if (_lodInstalled)
        {
            NativeSimd.perfopt_unity_lod_calc_job_set_enabled((inRaid && _userEnabled && _userLodEnabled) ? 1 : 0);
        }
        if (_filterInstalled)
        {
            NativeSimd.perfopt_unity_cull_filter_set_enabled((inRaid && _userEnabled && _userFilterEnabled) ? 1 : 0);
        }
        if (_frustumInstalled)
        {
            NativeSimd.perfopt_unity_frustum_cull_set_enabled((inRaid && _userEnabled && _userFrustumEnabled) ? 1 : 0);
        }
    }

    public static void Initialize(bool masterEnabled, bool lodEnabled, bool filterEnabled, bool frustumEnabled)
    {
        _userEnabled = masterEnabled;
        _userLodEnabled = lodEnabled;
        _userFilterEnabled = filterEnabled;
        _userFrustumEnabled = frustumEnabled;

        if (!NativeHookHelper.TryGetUnityTextSection("unity_cull_lod", out nuint textBase, out uint textSize, out string textErr))
        {
            _lodInstalled = false;
            _filterInstalled = false;
            _frustumInstalled = false;
            _healthDetail = textErr;
            return;
        }

        _lodInstalled = NativeSimd.perfopt_unity_lod_calc_job_install(textBase, textSize) != 0;
        _filterInstalled = NativeSimd.perfopt_unity_cull_filter_install(textBase, textSize) != 0;
        _frustumInstalled = NativeSimd.perfopt_unity_frustum_cull_install(textBase, textSize) != 0;

        if (!_lodInstalled || !_filterInstalled || !_frustumInstalled)
        {
            _healthDetail = $"install incomplete (lod={_lodInstalled}, filter={_filterInstalled}, frustum={_frustumInstalled})";
            Plugin.Log?.LogWarning($"[UpgradeCheck] [unity_cull_lod] {_healthDetail}.");
        }
        else
        {
            _healthDetail = "ok";
        }

        ApplyNativeStates(PerfOptFrameDriver.IsInRaid);
        TryRegisterCodeCavesWithTelemetry();

        ulong c1 = 0, i1 = 0, e1 = 0, c2 = 0, i2 = 0, e2 = 0, c3 = 0, i3 = 0, e3 = 0;
        nuint s1 = 0, s2 = 0, s3 = 0;
        if (_lodInstalled) NativeSimd.perfopt_unity_lod_calc_job_get_stats(&c1, &i1, &e1, &s1);
        if (_filterInstalled) NativeSimd.perfopt_unity_cull_filter_get_stats(&c2, &i2, &e2, &s2);
        if (_frustumInstalled) NativeSimd.perfopt_unity_frustum_cull_get_stats(&c3, &i3, &e3, &s3);
        Plugin.Log?.LogInfo(
            $"[UnityCullLodOpt] Installed 23A/23B/23C (lod=0x{s1:X}, filter=0x{s2:X}, frustum=0x{s3:X}, Enabled={masterEnabled}, Lod={lodEnabled}, Filter={filterEnabled}, Frustum={frustumEnabled}).");
    }

    private static bool _lodCaveRegistered;
    private static bool _filterCaveRegistered;
    private static bool _frustumCaveRegistered;

    public static void TryRegisterCodeCavesWithTelemetry()
    {
        NativeHookHelper.TryRegisterCave(
            ref _lodCaveRegistered, _lodInstalled, "UnityLodCalcJobStub", NativeSimd.perfopt_unity_lod_calc_job_get_cave);
        NativeHookHelper.TryRegisterCave(
            ref _filterCaveRegistered, _filterInstalled, "UnityCullFilterStub", NativeSimd.perfopt_unity_cull_filter_get_cave);
        NativeHookHelper.TryRegisterCave(
            ref _frustumCaveRegistered, _frustumInstalled, "UnityFrustumCullStub", NativeSimd.perfopt_unity_frustum_cull_get_cave);
    }

    public static void OnRaidExit() { }

    public static void Shutdown()
    {
        if (_frustumInstalled)
        {
            NativeSimd.perfopt_unity_frustum_cull_uninstall();
            _frustumInstalled = false;
        }
        if (_filterInstalled)
        {
            NativeSimd.perfopt_unity_cull_filter_uninstall();
            _filterInstalled = false;
        }
        if (_lodInstalled)
        {
            NativeSimd.perfopt_unity_lod_calc_job_uninstall();
            _lodInstalled = false;
        }
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider
    {
        public string Id => "unity_cull_lod";
        public bool Enabled { get => UnityCullLodOpt.Enabled; set => UnityCullLodOpt.Enabled = value; }
        public bool IsHealthy => UnityCullLodOpt.IsHealthy;
        public string HealthDetail => UnityCullLodOpt.HealthDetail;
        public int ActiveNativeHookCount => (_lodInstalled ? 1 : 0) + (_filterInstalled ? 1 : 0) + (_frustumInstalled ? 1 : 0);
        public void SetRaidActive(bool inRaid) => UnityCullLodOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => UnityCullLodOpt.TryRegisterCodeCavesWithTelemetry();
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => UnityCullLodOpt.OnRaidExit();
        public void Shutdown() => UnityCullLodOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:UnityCullLod.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:UnityCullLod.LodCalcJobEnabled", () => LodCalcJobEnabled, v => LodCalcJobEnabled = v);
            mutators.BindBool("perfopt:UnityCullLod.CullFilterEnabled", () => CullFilterEnabled, v => CullFilterEnabled = v);
            mutators.BindBool("perfopt:UnityCullLod.FrustumCullEnabled", () => FrustumCullEnabled, v => FrustumCullEnabled = v);
        }

        public object CaptureSnapshot()
        {
            ulong c1 = 0, i1 = 0, e1 = 0, c2 = 0, i2 = 0, e2 = 0, c3 = 0, i3 = 0, e3 = 0;
            nuint s1 = 0, s2 = 0, s3 = 0;
            if (_lodInstalled) NativeSimd.perfopt_unity_lod_calc_job_get_stats(&c1, &i1, &e1, &s1);
            if (_filterInstalled) NativeSimd.perfopt_unity_cull_filter_get_stats(&c2, &i2, &e2, &s2);
            if (_frustumInstalled) NativeSimd.perfopt_unity_frustum_cull_get_stats(&c3, &i3, &e3, &s3);

            return new
            {
                enabled = UnityCullLodOpt.Enabled,
                healthy = IsHealthy,
                lod_calc = new
                {
                    installed = LodCalcInstalled,
                    patched = _lodInstalled && NativeSimd.perfopt_unity_lod_calc_job_is_patched() != 0,
                    calls = c1,
                    items = i1,
                    site = NativeHookHelper.FormatAddress(s1)
                },
                cull_filter = new
                {
                    installed = CullFilterInstalled,
                    patched = _filterInstalled && NativeSimd.perfopt_unity_cull_filter_is_patched() != 0,
                    calls = c2,
                    items = i2,
                    emitted = e2,
                    site = NativeHookHelper.FormatAddress(s2)
                },
                frustum_cull = new
                {
                    installed = FrustumCullInstalled,
                    patched = _frustumInstalled && NativeSimd.perfopt_unity_frustum_cull_is_patched() != 0,
                    calls = c3,
                    items = i3,
                    emitted = e3,
                    site = NativeHookHelper.FormatAddress(s3)
                }
            };
        }
    }
}