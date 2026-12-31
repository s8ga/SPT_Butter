using System;
using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 22A + 22B: Stage 4 `UnityPlayer.dll` light culling & bake-mode fast-paths.
/// 22A replaces the 3-level call chain in `GetLightmappingMode` (`+0x1460200 -> +0x10DDB50 -> +0x144FCF0`)
/// with a zero-frame 46-byte leaf function. 22B reorders `CullLights` (`+0x1479674`) so cheap CL0 fields
/// (`cullingMask` and `intensity`) execute before CL1/CL2 reads and `hasBaked && bakeType==2` checks.
/// </summary>
internal static unsafe class UnityLightCullOpt
{
    private static bool _bakeModeInstalled;
    private static bool _cullLoopInstalled;
    private static volatile bool _userEnabled;
    private static volatile bool _userBakeModeEnabled;
    private static volatile bool _userFastLoopEnabled;
    private static string _healthDetail = "uninitialized";

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool BakeModeInstalled =>
        _bakeModeInstalled && NativeSimd.perfopt_unity_light_bake_mode_is_installed() != 0;

    public static bool CullLoopInstalled =>
        _cullLoopInstalled && NativeSimd.perfopt_unity_light_cull_is_installed() != 0;

    public static bool IsHealthy => BakeModeInstalled && CullLoopInstalled;
    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => IsHealthy && (BakeModeEnabled || FastLoopEnabled);
        set
        {
            _userEnabled = value;
            ApplyNativeStates();
        }
    }

    public static bool BakeModeEnabled
    {
        get => BakeModeInstalled && NativeSimd.perfopt_unity_light_bake_mode_is_patched() != 0;
        set
        {
            _userBakeModeEnabled = value;
            ApplyNativeStates();
        }
    }

    public static bool FastLoopEnabled
    {
        get => CullLoopInstalled && NativeSimd.perfopt_unity_light_cull_is_patched() != 0;
        set
        {
            _userFastLoopEnabled = value;
            ApplyNativeStates();
        }
    }

    private static void ApplyNativeStates()
    {
        bool wantBake = _userEnabled && _userBakeModeEnabled;
        bool wantCull = _userEnabled && _userFastLoopEnabled;
        bool curBake = _bakeModeInstalled && NativeSimd.perfopt_unity_light_bake_mode_is_patched() != 0;
        bool curCull = _cullLoopInstalled && NativeSimd.perfopt_unity_light_cull_is_patched() != 0;
        if (PerfOptFrameDriver.IsInRaid && ((_bakeModeInstalled && wantBake != curBake) || (_cullLoopInstalled && wantCull != curCull)))
        {
            Plugin.Log?.LogWarning("[UnityLightCullOpt] Load-time in-place patch; skipping unsafe mid-raid .text rewrite (change config and restart to toggle).");
            return;
        }
        if (_bakeModeInstalled)
        {
            NativeSimd.perfopt_unity_light_bake_mode_set_enabled(wantBake ? 1 : 0);
        }
        if (_cullLoopInstalled)
        {
            NativeSimd.perfopt_unity_light_cull_set_enabled(wantCull ? 1 : 0);
        }
    }

    public static void Initialize(bool masterEnabled, bool bakeModeEnabled, bool fastLoopEnabled)
    {
        _userEnabled = masterEnabled;
        _userBakeModeEnabled = bakeModeEnabled;
        _userFastLoopEnabled = fastLoopEnabled;

        if (!NativeHookHelper.TryGetUnityTextSection("unity_light_cull", out nuint textBase, out uint textSize, out string textErr))
        {
            _bakeModeInstalled = false;
            _cullLoopInstalled = false;
            _healthDetail = textErr;
            return;
        }

        _bakeModeInstalled = NativeSimd.perfopt_unity_light_bake_mode_install(textBase, textSize) != 0;
        nuint bakeSite = _bakeModeInstalled ? NativeSimd.perfopt_unity_light_bake_mode_get_site() : 0;
        _cullLoopInstalled = NativeSimd.perfopt_unity_light_cull_install(textBase, textSize, bakeSite) != 0;

        if (!_bakeModeInstalled || !_cullLoopInstalled)
        {
            _healthDetail = $"install incomplete (bakeMode={_bakeModeInstalled}, cullLoop={_cullLoopInstalled})";
            Plugin.Log?.LogWarning($"[UpgradeCheck] [unity_light_cull] {_healthDetail}.");
        }
        else
        {
            _healthDetail = "ok";
        }

        ApplyNativeStates();
        nuint cullSite = _cullLoopInstalled ? NativeSimd.perfopt_unity_light_cull_get_site() : 0;
        Plugin.Log?.LogInfo($"[UnityLightCullOpt] Installed 22A+22B (bakeSite=0x{bakeSite:X}, cullSite=0x{cullSite:X}, Enabled={masterEnabled}, Bake={bakeModeEnabled}, FastLoop={fastLoopEnabled}).");
    }

    public static void OnRaidExit() { }

    public static void Shutdown()
    {
        if (_cullLoopInstalled)
        {
            NativeSimd.perfopt_unity_light_cull_uninstall();
            _cullLoopInstalled = false;
        }
        if (_bakeModeInstalled)
        {
            NativeSimd.perfopt_unity_light_bake_mode_uninstall();
            _bakeModeInstalled = false;
        }
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "unity_light_cull";
        public bool Enabled { get => UnityLightCullOpt.Enabled; set => UnityLightCullOpt.Enabled = value; }
        public bool IsHealthy => UnityLightCullOpt.IsHealthy;
        public string HealthDetail => UnityLightCullOpt.HealthDetail;
        public int ActiveNativeHookCount => (_bakeModeInstalled ? 1 : 0) + (_cullLoopInstalled ? 1 : 0);
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => UnityLightCullOpt.OnRaidExit();
        public void Shutdown() => UnityLightCullOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:UnityLightCull.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:UnityLightCull.BakeModeEnabled", () => BakeModeEnabled, v => BakeModeEnabled = v);
            mutators.BindBool("perfopt:UnityLightCull.FastLoopEnabled", () => FastLoopEnabled, v => FastLoopEnabled = v);
        }

        public object CaptureSnapshot()
        {
            nuint bakeSite = _bakeModeInstalled ? NativeSimd.perfopt_unity_light_bake_mode_get_site() : 0;
            nuint cullSite = _cullLoopInstalled ? NativeSimd.perfopt_unity_light_cull_get_site() : 0;
            return new
            {
                enabled = UnityLightCullOpt.Enabled,
                bake_mode_enabled = UnityLightCullOpt.BakeModeEnabled,
                fast_loop_enabled = UnityLightCullOpt.FastLoopEnabled,
                healthy = IsHealthy,
                bake_mode_installed = BakeModeInstalled,
                bake_mode_patched = _bakeModeInstalled && NativeSimd.perfopt_unity_light_bake_mode_is_patched() != 0,
                bake_mode_site = NativeHookHelper.FormatAddress(bakeSite),
                cull_loop_installed = CullLoopInstalled,
                cull_loop_patched = _cullLoopInstalled && NativeSimd.perfopt_unity_light_cull_is_patched() != 0,
                cull_loop_site = NativeHookHelper.FormatAddress(cullSite)
            };
        }
    }
}
