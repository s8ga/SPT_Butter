using System;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using Unity.Jobs.LowLevel.Unsafe;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 24 (`24B/24C/24D/24E`): Zero-trampoline, load-time in-place `UnityPlayer.dll` hotpath rewrites.
/// - `24B`: `MeshRenderer::BuildVisibleNodes` (`+0x12DE17D`) skips duplicate `AreAllMaterialsReady` & `[r15+0xAC]` check.
/// - `24C`: `CheckEntityIdVersion` (`+0x17D1E0`, 853 callers) zero-stack pure-leaf fast path + cold error tail.
/// - `24D`: `Transform::IsDirty` (`+0x11710B0`) zero-stack fast path when fence `[r8+0x68] == 0`.
/// - `24E`: `Playable::CreateFrameData` (`+0x10CBE90`) pure-leaf zero-stack, zero-PSF rewrite with `GetPlayState` inlined.
/// - `28A`: `MeshRenderer::BuildVisibleNodes` (`+0x12DE0E1`) two-stage lookahead software prefetch.
/// </summary>
internal static unsafe class UnityHotpathOpt
{
    private static bool _visNodesInstalled;
    private static bool _visNodesPrefetchInstalled;
    private static bool _visNodesPrefetchCaveRegistered;
    private static bool _entityIdInstalled;
    private static bool _transformDirtyInstalled;
    private static bool _playableCreateFdInstalled;
    private static bool _jobSpinInstalled;

    private static volatile bool _userEnabled;
    private static volatile bool _userVisNodesEnabled;
    private static volatile bool _userVisNodesPrefetchEnabled;
    private static volatile bool _userEntityIdEnabled;
    private static volatile bool _userTransformDirtyEnabled;
    private static volatile bool _userPlayableCreateFdEnabled;
    private static volatile bool _userJobSpinEnabled;
    private static string _visNodesPrefetchMode = "Auto";
    private static string _jobSpinMode = "Auto";
    private static uint _calibratedL3Mb;
    private static int _calibratedWorkers;
    private static int _calibratedCores;
    private static int _jobSpinCount = 20;
    private static string _healthDetail = "uninitialized";

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool VisNodesInstalled =>
        _visNodesInstalled && NativeSimd.perfopt_unity_visnodes_dedup_is_installed() != 0;

    public static bool VisNodesPrefetchInstalled =>
        _visNodesPrefetchInstalled && NativeSimd.perfopt_unity_visnodes_prefetch_is_installed() != 0;

    public static bool EntityIdInstalled =>
        _entityIdInstalled && NativeSimd.perfopt_unity_entity_id_check_is_installed() != 0;

    public static bool TransformDirtyInstalled =>
        _transformDirtyInstalled && NativeSimd.perfopt_unity_transform_dirty_is_installed() != 0;

    public static bool PlayableCreateFdInstalled =>
        _playableCreateFdInstalled && NativeSimd.perfopt_unity_playable_create_fd_is_installed() != 0;

    public static bool JobSpinInstalled =>
        _jobSpinInstalled && NativeSimd.perfopt_unity_job_spin_is_installed() != 0;

    public static bool IsHealthy =>
        VisNodesInstalled && VisNodesPrefetchInstalled && EntityIdInstalled && TransformDirtyInstalled && PlayableCreateFdInstalled && JobSpinInstalled;

    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => IsHealthy && (VisNodesEnabled || VisNodesPrefetchEnabled || EntityIdEnabled || TransformDirtyEnabled || PlayableCreateFdEnabled || JobSpinEnabled);
        set
        {
            _userEnabled = value;
            ApplyNativeStates();
        }
    }

    public static bool VisNodesEnabled
    {
        get => VisNodesInstalled && NativeSimd.perfopt_unity_visnodes_dedup_is_patched() != 0;
        set
        {
            _userVisNodesEnabled = value;
            ApplyNativeStates();
        }
    }

    public static bool VisNodesPrefetchEnabled
    {
        get => VisNodesPrefetchInstalled && NativeSimd.perfopt_unity_visnodes_prefetch_is_enabled() != 0;
        set
        {
            _userVisNodesPrefetchEnabled = value;
            if (_visNodesPrefetchInstalled)
            {
                NativeSimd.perfopt_unity_visnodes_prefetch_set_enabled((_userEnabled && _userVisNodesPrefetchEnabled) ? 1 : 0);
            }
        }
    }

    public static bool EntityIdEnabled
    {
        get => EntityIdInstalled && NativeSimd.perfopt_unity_entity_id_check_is_patched() != 0;
        set
        {
            _userEntityIdEnabled = value;
            ApplyNativeStates();
        }
    }

    public static bool TransformDirtyEnabled
    {
        get => TransformDirtyInstalled && NativeSimd.perfopt_unity_transform_dirty_is_patched() != 0;
        set
        {
            _userTransformDirtyEnabled = value;
            ApplyNativeStates();
        }
    }

    public static bool PlayableCreateFdEnabled
    {
        get => PlayableCreateFdInstalled && NativeSimd.perfopt_unity_playable_create_fd_is_patched() != 0;
        set
        {
            _userPlayableCreateFdEnabled = value;
            ApplyNativeStates();
        }
    }

    public static bool JobSpinEnabled
    {
        get => JobSpinInstalled && NativeSimd.perfopt_unity_job_spin_is_patched() != 0;
        set
        {
            _userJobSpinEnabled = value;
            ApplyNativeStates();
        }
    }

    public static int JobSpinCount
    {
        get => JobSpinInstalled ? (int)NativeSimd.perfopt_unity_job_spin_get_count() : _jobSpinCount;
        set
        {
            _jobSpinCount = Math.Clamp(value, 10, 127);
            if (_jobSpinInstalled && !PerfOptFrameDriver.IsInRaid)
            {
                NativeSimd.perfopt_unity_job_spin_set_count((uint)_jobSpinCount);
            }
        }
    }

    private static void ApplyNativeStates()
    {
        bool wantVis = _userEnabled && _userVisNodesEnabled;
        bool wantVisPf = _userEnabled && _userVisNodesPrefetchEnabled;
        bool wantEid = _userEnabled && _userEntityIdEnabled;
        bool wantXdm = _userEnabled && _userTransformDirtyEnabled;
        bool wantPfd = _userEnabled && _userPlayableCreateFdEnabled;
        bool wantSpin = _userEnabled && _userJobSpinEnabled;

        // Data-gated stub allows lock-free runtime toggling even inside raids.
        if (_visNodesPrefetchInstalled)
        {
            NativeSimd.perfopt_unity_visnodes_prefetch_set_enabled(wantVisPf ? 1 : 0);
        }

        bool curVis = _visNodesInstalled && NativeSimd.perfopt_unity_visnodes_dedup_is_patched() != 0;
        bool curEid = _entityIdInstalled && NativeSimd.perfopt_unity_entity_id_check_is_patched() != 0;
        bool curXdm = _transformDirtyInstalled && NativeSimd.perfopt_unity_transform_dirty_is_patched() != 0;
        bool curPfd = _playableCreateFdInstalled && NativeSimd.perfopt_unity_playable_create_fd_is_patched() != 0;
        bool curSpin = _jobSpinInstalled && NativeSimd.perfopt_unity_job_spin_is_patched() != 0;

        if (PerfOptFrameDriver.IsInRaid && (
                (_visNodesInstalled && wantVis != curVis) ||
                (_entityIdInstalled && wantEid != curEid) ||
                (_transformDirtyInstalled && wantXdm != curXdm) ||
                (_playableCreateFdInstalled && wantPfd != curPfd) ||
                (_jobSpinInstalled && wantSpin != curSpin)))
        {
            Plugin.Log?.LogWarning("[UnityHotpathOpt] Load-time in-place patch; skipping unsafe mid-raid .text rewrite (change config and restart to toggle).");
            return;
        }

        if (_visNodesInstalled) NativeSimd.perfopt_unity_visnodes_dedup_set_enabled(wantVis ? 1 : 0);
        if (_entityIdInstalled) NativeSimd.perfopt_unity_entity_id_check_set_enabled(wantEid ? 1 : 0);
        if (_transformDirtyInstalled) NativeSimd.perfopt_unity_transform_dirty_set_enabled(wantXdm ? 1 : 0);
        if (_playableCreateFdInstalled) NativeSimd.perfopt_unity_playable_create_fd_set_enabled(wantPfd ? 1 : 0);
        if (_jobSpinInstalled) NativeSimd.perfopt_unity_job_spin_set_enabled(wantSpin ? 1 : 0);
    }

    public static void Initialize(
        bool masterEnabled,
        bool visNodesEnabled,
        bool entityIdEnabled,
        bool transformDirtyEnabled,
        bool playableCreateFdEnabled,
        bool jobSpinEnabled = true,
        int jobSpinCount = 0,
        string visNodesPrefetchMode = "Auto")
    {
        uint maxL3Mb = CpuAffinityOpt.MaxL3SliceMB;
        int activeWorkers = 0;
        try { activeWorkers = JobsUtility.JobWorkerCount; } catch { }
        int logicalCores = CpuAffinityOpt.EffectiveLogicalCoreCount;
        int autoPrefetch = 1, autoSpin = 20;
        NativeSimd.perfopt_auto_calibrate_topology(maxL3Mb, activeWorkers, logicalCores, &autoPrefetch, &autoSpin);

        _calibratedL3Mb = maxL3Mb;
        _calibratedWorkers = activeWorkers;
        _calibratedCores = logicalCores;

        string pfMode = string.IsNullOrWhiteSpace(visNodesPrefetchMode) ? "Auto" : visNodesPrefetchMode.Trim();
        bool visNodesPrefetchEnabled;
        if (string.Equals(pfMode, "On", StringComparison.OrdinalIgnoreCase)
            || string.Equals(pfMode, "True", StringComparison.OrdinalIgnoreCase))
        {
            _visNodesPrefetchMode = "On";
            visNodesPrefetchEnabled = true;
        }
        else if (string.Equals(pfMode, "Off", StringComparison.OrdinalIgnoreCase)
                 || string.Equals(pfMode, "False", StringComparison.OrdinalIgnoreCase))
        {
            _visNodesPrefetchMode = "Off";
            visNodesPrefetchEnabled = false;
        }
        else
        {
            _visNodesPrefetchMode = "Auto";
            visNodesPrefetchEnabled = autoPrefetch != 0;
        }

        if (jobSpinCount <= 0)
        {
            _jobSpinMode = "Auto";
            _jobSpinCount = Math.Clamp(autoSpin, 10, 127);
        }
        else
        {
            _jobSpinMode = "Manual";
            _jobSpinCount = Math.Clamp(jobSpinCount, 10, 127);
        }

        _userEnabled = masterEnabled;
        _userVisNodesEnabled = visNodesEnabled;
        _userVisNodesPrefetchEnabled = visNodesPrefetchEnabled;
        _userEntityIdEnabled = entityIdEnabled;
        _userTransformDirtyEnabled = transformDirtyEnabled;
        _userPlayableCreateFdEnabled = playableCreateFdEnabled;
        _userJobSpinEnabled = jobSpinEnabled;

        if (!NativeHookHelper.TryGetUnityTextSection("unity_hotpath", out nuint textBase, out uint textSize, out string textErr))
        {
            _visNodesInstalled = false;
            _visNodesPrefetchInstalled = false;
            _entityIdInstalled = false;
            _transformDirtyInstalled = false;
            _playableCreateFdInstalled = false;
            _jobSpinInstalled = false;
            _healthDetail = textErr;
            return;
        }

        _visNodesInstalled = NativeSimd.perfopt_unity_visnodes_dedup_install(textBase, textSize) != 0;
        _visNodesPrefetchInstalled = NativeSimd.perfopt_unity_visnodes_prefetch_install(textBase, textSize) != 0;
        _entityIdInstalled = NativeSimd.perfopt_unity_entity_id_check_install(textBase, textSize) != 0;
        _transformDirtyInstalled = NativeSimd.perfopt_unity_transform_dirty_install(textBase, textSize) != 0;
        _playableCreateFdInstalled = NativeSimd.perfopt_unity_playable_create_fd_install(textBase, textSize) != 0;
        _jobSpinInstalled = NativeSimd.perfopt_unity_job_spin_install(textBase, textSize, (uint)_jobSpinCount) != 0;

        if (!IsHealthy)
        {
            _healthDetail = $"install incomplete (vis={_visNodesInstalled}, vis_pf={_visNodesPrefetchInstalled}, eid={_entityIdInstalled}, xdirty={_transformDirtyInstalled}, pfd={_playableCreateFdInstalled}, spin={_jobSpinInstalled})";
            Plugin.Log?.LogWarning($"[UpgradeCheck] [unity_hotpath] {_healthDetail}.");
        }
        else
        {
            _healthDetail = "ok";
        }

        ApplyNativeStates();

        nuint visSite = _visNodesInstalled ? NativeSimd.perfopt_unity_visnodes_dedup_get_site() : 0;
        nuint visPfSite = _visNodesPrefetchInstalled ? NativeSimd.perfopt_unity_visnodes_prefetch_get_site() : 0;
        nuint eidSite = _entityIdInstalled ? NativeSimd.perfopt_unity_entity_id_check_get_site() : 0;
        nuint xdmSite = _transformDirtyInstalled ? NativeSimd.perfopt_unity_transform_dirty_get_site() : 0;
        nuint pfdSite = _playableCreateFdInstalled ? NativeSimd.perfopt_unity_playable_create_fd_get_site() : 0;
        nuint spinSite = _jobSpinInstalled ? NativeSimd.perfopt_unity_job_spin_get_site() : 0;
        Plugin.Log?.LogInfo(
            $"[UnityHotpathOpt] Installed 24B-28A (vis=0x{visSite:X}, vis_pf=0x{visPfSite:X}[{_visNodesPrefetchMode}->{VisNodesPrefetchEnabled}], eid=0x{eidSite:X}, xdirty=0x{xdmSite:X}, pfd=0x{pfdSite:X}, spin=0x{spinSite:X}[{_jobSpinMode}->{JobSpinCount}], L3={_calibratedL3Mb}MB, Workers={_calibratedWorkers}/{_calibratedCores}, Enabled={masterEnabled}).");
    }

    public static void OnRaidExit() { }

    public static void Shutdown()
    {
        if (_jobSpinInstalled)
        {
            NativeSimd.perfopt_unity_job_spin_uninstall();
            _jobSpinInstalled = false;
        }
        if (_playableCreateFdInstalled)
        {
            NativeSimd.perfopt_unity_playable_create_fd_uninstall();
            _playableCreateFdInstalled = false;
        }
        if (_transformDirtyInstalled)
        {
            NativeSimd.perfopt_unity_transform_dirty_uninstall();
            _transformDirtyInstalled = false;
        }
        if (_entityIdInstalled)
        {
            NativeSimd.perfopt_unity_entity_id_check_uninstall();
            _entityIdInstalled = false;
        }
        if (_visNodesPrefetchInstalled)
        {
            NativeSimd.perfopt_unity_visnodes_prefetch_uninstall();
            _visNodesPrefetchInstalled = false;
        }
        if (_visNodesInstalled)
        {
            NativeSimd.perfopt_unity_visnodes_dedup_uninstall();
            _visNodesInstalled = false;
        }
    }

    private sealed class ModuleAdapter : IPerfOptModule, ICodeCaveProvider
    {
        public string Id => "unity_hotpath";
        public bool Enabled { get => UnityHotpathOpt.Enabled; set => UnityHotpathOpt.Enabled = value; }
        public bool IsHealthy => UnityHotpathOpt.IsHealthy;
        public string HealthDetail => UnityHotpathOpt.HealthDetail;
        public int ActiveNativeHookCount =>
            (_visNodesInstalled ? 1 : 0) + (_visNodesPrefetchInstalled ? 1 : 0) + (_entityIdInstalled ? 1 : 0)
            + (_transformDirtyInstalled ? 1 : 0) + (_playableCreateFdInstalled ? 1 : 0) + (_jobSpinInstalled ? 1 : 0);
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => UnityHotpathOpt.OnRaidExit();
        public void Shutdown() => UnityHotpathOpt.Shutdown();
        public void RegisterCodeCaves() =>
            NativeHookHelper.TryRegisterCave(ref _visNodesPrefetchCaveRegistered, _visNodesPrefetchInstalled, "UnityVisNodesPrefetchStub", NativeSimd.perfopt_unity_visnodes_prefetch_get_cave);

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:UnityHotpath.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:UnityHotpath.VisNodesEnabled", () => VisNodesEnabled, v => VisNodesEnabled = v);
            mutators.BindBool("perfopt:UnityHotpath.VisNodesPrefetch", () => VisNodesPrefetchEnabled, v => VisNodesPrefetchEnabled = v);
            mutators.BindBool("perfopt:UnityHotpath.EntityIdEnabled", () => EntityIdEnabled, v => EntityIdEnabled = v);
            mutators.BindBool("perfopt:UnityHotpath.TransformDirtyEnabled", () => TransformDirtyEnabled, v => TransformDirtyEnabled = v);
            mutators.BindBool("perfopt:UnityHotpath.PlayableCreateFdEnabled", () => PlayableCreateFdEnabled, v => PlayableCreateFdEnabled = v);
            mutators.BindBool("perfopt:UnityHotpath.JobSpinEnabled", () => JobSpinEnabled, v => JobSpinEnabled = v);
            mutators.BindInt("perfopt:UnityHotpath.JobSpinCount", () => JobSpinCount, v => JobSpinCount = v);
        }

        public object CaptureSnapshot()
        {
            nuint visSite = _visNodesInstalled ? NativeSimd.perfopt_unity_visnodes_dedup_get_site() : 0;
            nuint visPfSite = _visNodesPrefetchInstalled ? NativeSimd.perfopt_unity_visnodes_prefetch_get_site() : 0;
            nuint eidSite = _entityIdInstalled ? NativeSimd.perfopt_unity_entity_id_check_get_site() : 0;
            nuint xdmSite = _transformDirtyInstalled ? NativeSimd.perfopt_unity_transform_dirty_get_site() : 0;
            nuint pfdSite = _playableCreateFdInstalled ? NativeSimd.perfopt_unity_playable_create_fd_get_site() : 0;
            nuint spinSite = _jobSpinInstalled ? NativeSimd.perfopt_unity_job_spin_get_site() : 0;
            return new
            {
                enabled = UnityHotpathOpt.Enabled,
                vis_nodes_enabled = UnityHotpathOpt.VisNodesEnabled,
                vis_nodes_prefetch_enabled = UnityHotpathOpt.VisNodesPrefetchEnabled,
                vis_nodes_prefetch_mode = _visNodesPrefetchMode,
                entity_id_enabled = UnityHotpathOpt.EntityIdEnabled,
                transform_dirty_enabled = UnityHotpathOpt.TransformDirtyEnabled,
                playable_create_fd_enabled = UnityHotpathOpt.PlayableCreateFdEnabled,
                job_spin_enabled = UnityHotpathOpt.JobSpinEnabled,
                healthy = IsHealthy,
                vis_nodes_installed = VisNodesInstalled,
                vis_nodes_patched = _visNodesInstalled && NativeSimd.perfopt_unity_visnodes_dedup_is_patched() != 0,
                vis_nodes_site = NativeHookHelper.FormatAddress(visSite),
                vis_nodes_prefetch_installed = VisNodesPrefetchInstalled,
                vis_nodes_prefetch_site = NativeHookHelper.FormatAddress(visPfSite),
                entity_id_installed = EntityIdInstalled,
                entity_id_patched = _entityIdInstalled && NativeSimd.perfopt_unity_entity_id_check_is_patched() != 0,
                entity_id_site = NativeHookHelper.FormatAddress(eidSite),
                transform_dirty_installed = TransformDirtyInstalled,
                transform_dirty_patched = _transformDirtyInstalled && NativeSimd.perfopt_unity_transform_dirty_is_patched() != 0,
                transform_dirty_site = NativeHookHelper.FormatAddress(xdmSite),
                playable_create_fd_installed = PlayableCreateFdInstalled,
                playable_create_fd_patched = _playableCreateFdInstalled && NativeSimd.perfopt_unity_playable_create_fd_is_patched() != 0,
                playable_create_fd_site = NativeHookHelper.FormatAddress(pfdSite),
                job_spin_installed = JobSpinInstalled,
                job_spin_patched = _jobSpinInstalled && NativeSimd.perfopt_unity_job_spin_is_patched() != 0,
                job_spin_mode = _jobSpinMode,
                job_spin_count = UnityHotpathOpt.JobSpinCount,
                calibrated_l3_mb = _calibratedL3Mb,
                calibrated_workers = _calibratedWorkers,
                calibrated_cores = _calibratedCores,
                job_spin_site = NativeHookHelper.FormatAddress(spinSite)
            };
        }
    }
}
