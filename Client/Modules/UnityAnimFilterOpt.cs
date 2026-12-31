using System;
using SPT_Butter.Core;
using SPT_Butter.Diagnostics;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 3 Track 3A: Native <c>UnityPlayer.dll</c> queue filter on
/// <c>PlayableGraph::EvaluateAndWait</c> (<c>+0x10CCE4F</c>) and
/// <c>AnimatorManager::CollectActiveAnimators</c> (<c>+0x8E3628</c>).
/// Strides occluded AI Body/Arms animators with lossless deltaTime accumulation while
/// keeping LocalPlayer, all visible bots (0-frame <c>m_Visible +0x1A1</c> wakeup), and
/// all non-bot scene graphs/animators at 100% rate.
/// </summary>
internal sealed unsafe class UnityAnimFilterOpt : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider
{
    public static UnityAnimFilterOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    private bool _installed;
    private volatile bool _userEnabled = true;
    private volatile bool _presetBypass;
    private volatile bool _filterAiArms = true;
    private uint _midStrideMask = 3u;
    private uint _farStrideMask = 7u;
    private uint _visiblePeriodUs = 16667u;
    private volatile bool _ignoreShadowHwVis = true;
    private bool _pgCaveRegistered;
    private bool _acCaveRegistered;
    private string _healthDetail = "uninitialized";

    public string Id => "unity_anim_filter";
    public bool Installed => _installed && NativeSimd.perfopt_unity_anim_filter_is_installed() != 0;
    public bool IsHealthy => Installed;
    public string HealthDetail => _healthDetail;
    public int ActiveNativeHookCount => Installed ? 2 : 0;

    public static bool IsActiveForSync => Instance._installed && Instance._userEnabled && !Instance._presetBypass;

    public bool Enabled
    {
        get => Installed && _userEnabled && !_presetBypass;
        set
        {
            _userEnabled = value;
            if (_installed)
            {
                bool active = value && !_presetBypass;
                NativeSimd.perfopt_unity_anim_filter_set_enabled(active ? 1 : 0);
                if (!active) NativeSimd.perfopt_unity_anim_filter_clear_bots();
            }
        }
    }

    internal void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        if (_installed)
        {
            bool active = _userEnabled && !_presetBypass;
            NativeSimd.perfopt_unity_anim_filter_set_enabled(active ? 1 : 0);
            if (!active) NativeSimd.perfopt_unity_anim_filter_clear_bots();
        }
    }

    public bool FilterAiArms
    {
        get => _installed ? NativeSimd.perfopt_unity_anim_filter_get_filter_ai_arms() != 0 : _filterAiArms;
        set
        {
            _filterAiArms = value;
            if (_installed) NativeSimd.perfopt_unity_anim_filter_set_filter_ai_arms(value ? 1 : 0);
        }
    }

    public int MidStrideMask
    {
        get => (int)_midStrideMask;
        set
        {
            _midStrideMask = (uint)Math.Clamp(value, 0, 15);
            if (_installed) NativeSimd.perfopt_unity_anim_filter_set_stride_masks(_midStrideMask, _farStrideMask);
        }
    }

    public int FarStrideMask
    {
        get => (int)_farStrideMask;
        set
        {
            _farStrideMask = (uint)Math.Clamp(value, 0, 31);
            if (_installed) NativeSimd.perfopt_unity_anim_filter_set_stride_masks(_midStrideMask, _farStrideMask);
        }
    }

    public uint VisiblePeriodUs
    {
        get => _installed ? NativeSimd.perfopt_unity_anim_filter_get_visible_period_us() : _visiblePeriodUs;
        set
        {
            _visiblePeriodUs = value > 250000u ? 250000u : value;
            if (_installed) NativeSimd.perfopt_unity_anim_filter_set_visible_period_us(_visiblePeriodUs);
        }
    }

    public bool IgnoreShadowHwVis
    {
        get => _installed ? NativeSimd.perfopt_unity_anim_filter_get_ignore_hw_visible() != 0 : _ignoreShadowHwVis;
        set
        {
            _ignoreShadowHwVis = value;
            if (_installed) NativeSimd.perfopt_unity_anim_filter_set_ignore_hw_visible(value ? 1 : 0);
        }
    }

    public static void Initialize(bool initialEnabled, bool filterAiArms = true, int midStrideMask = 3, int farStrideMask = 7)
        => Instance.InitializeCore(initialEnabled, filterAiArms, midStrideMask, farStrideMask);

    private void InitializeCore(bool initialEnabled, bool filterAiArms, int midStrideMask, int farStrideMask)
    {
        _userEnabled = initialEnabled;
        _filterAiArms = filterAiArms;
        _midStrideMask = (uint)Math.Clamp(midStrideMask, 0, 15);
        _farStrideMask = (uint)Math.Clamp(farStrideMask, 0, 31);

        if (!NativeHookHelper.TryGetUnityTextSection(Id, out nuint textBase, out uint textSize, out string err))
        {
            _installed = false;
            _healthDetail = err;
            return;
        }

        _installed = NativeSimd.perfopt_unity_anim_filter_install(textBase, textSize) != 0;
        if (!_installed)
        {
            _healthDetail = "UnityPlayer.dll PlayableGraph::EvaluateAndWait / CollectActiveAnimators anchor mismatch";
            Plugin.Log?.LogWarning($"[UpgradeCheck] [{Id}] {_healthDetail}; skipped safely.");
            return;
        }

        _healthDetail = "ok";
        NativeSimd.perfopt_unity_anim_filter_set_filter_ai_arms(_filterAiArms ? 1 : 0);
        NativeSimd.perfopt_unity_anim_filter_set_stride_masks(_midStrideMask, _farStrideMask);
        NativeSimd.perfopt_unity_anim_filter_set_visible_period_us(_visiblePeriodUs);
        NativeSimd.perfopt_unity_anim_filter_set_ignore_hw_visible(_ignoreShadowHwVis ? 1 : 0);
        NativeSimd.perfopt_unity_anim_filter_set_enabled((_userEnabled && !_presetBypass) ? 1 : 0);
        NativeSimd.perfopt_unity_anim_filter_set_raid_active(PerfOptFrameDriver.IsInRaid ? 1 : 0);
        RegisterCodeCaves();

        nuint pgSite = 0, acSite = 0;
        NativeSimd.perfopt_unity_anim_filter_get_stats(null, null, null, null, null, null, &pgSite, &acSite);
        Plugin.Log?.LogInfo(
            $"[UnityAnimFilterOpt] Installed PlayableGraph (0x{pgSite:X}) + CollectAnimators (0x{acSite:X}) filter (FilterAiArms={_filterAiArms}, MidMask={_midStrideMask}, FarMask={_farStrideMask}, Enabled={_userEnabled}).");
    }

    public static void SyncBots(int count, nuint* bodyAnims, nuint* armsAnims, nuint* bodyGraphs, nuint* armsGraphs, nuint* phaseKeys, byte* tiers, byte* buckets)
    {
        if (!Instance._installed) return;
        NativeSimd.perfopt_unity_anim_filter_sync_bots_ex(count, bodyAnims, armsAnims, bodyGraphs, armsGraphs, phaseKeys, tiers, buckets);
    }

    public static void ClearBots()
    {
        if (Instance._installed) NativeSimd.perfopt_unity_anim_filter_clear_bots();
    }

    public void SetRaidActive(bool inRaid)
    {
        if (_installed) NativeSimd.perfopt_unity_anim_filter_set_raid_active(inRaid ? 1 : 0);
    }

    public void RegisterCodeCaves()
    {
        NativeHookHelper.TryRegisterCave(ref _pgCaveRegistered, _installed, "UnityPlayableEvalFilterStub", NativeSimd.perfopt_unity_anim_filter_get_pg_cave);
        NativeHookHelper.TryRegisterCave(ref _acCaveRegistered, _installed, "UnityAnimCollectFilterStub", NativeSimd.perfopt_unity_anim_filter_get_ac_cave);
    }

    public void OnRaidUpdate(int frame) { }

    public void OnRaidExit() => ClearBots();

    public void Shutdown()
    {
        _userEnabled = false;
        if (_installed)
        {
            NativeSimd.perfopt_unity_anim_filter_uninstall();
            _installed = false;
        }
    }

    public void RegisterMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindBool("perfopt:UnityAnimFilter.Enabled", () => Enabled, v => Enabled = v);
        mutators.BindBool("perfopt:UnityAnimFilter.FilterAiArms", () => FilterAiArms, v => FilterAiArms = v);
        mutators.BindInt("perfopt:UnityAnimFilter.MidStrideMask", () => MidStrideMask, v => MidStrideMask = v);
        mutators.BindInt("perfopt:UnityAnimFilter.FarStrideMask", () => FarStrideMask, v => FarStrideMask = v);
        mutators.BindBool("perfopt:UnityAnimFilter.IgnoreShadowHwVis", () => IgnoreShadowHwVis, v => IgnoreShadowHwVis = v);
    }

    public object CaptureSnapshot()
    {
        ulong pgEmit = 0, pgSkip = 0, pgFlush = 0, pgFenceSkip = 0, animKeep = 0, animSkip = 0;
        nuint pgSite = 0, acSite = 0;
        if (_installed)
        {
            NativeSimd.perfopt_unity_anim_filter_get_stats(
                &pgEmit, &pgSkip, &pgFlush, &pgFenceSkip, &animKeep, &animSkip, &pgSite, &acSite);
        }
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            filter_ai_arms = FilterAiArms,
            mid_stride_mask = MidStrideMask,
            far_stride_mask = FarStrideMask,
            visible_period_us = VisiblePeriodUs,
            ignore_shadow_hw_vis = IgnoreShadowHwVis,
            pg_emitted = pgEmit,
            pg_skipped = pgSkip,
            pg_skip_pct = NativeHookHelper.ComputePct(pgSkip, pgEmit + pgSkip),
            pg_dt_flushes = pgFlush,
            pg_fence_skips = pgFenceSkip,
            anim_kept = animKeep,
            anim_skipped = animSkip,
            anim_skip_pct = NativeHookHelper.ComputePct(animSkip, animKeep + animSkip),
            pg_site = NativeHookHelper.FormatAddress(pgSite),
            ac_site = NativeHookHelper.FormatAddress(acSite)
        };
    }
}
