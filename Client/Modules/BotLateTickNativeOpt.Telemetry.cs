using System;
using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

internal static unsafe partial class BotLateTickNativeOpt
{
    public static bool WovInstalled => _wovInstalled && NativeSimd.perfopt_wov_hook_is_installed() != 0;
    public static bool TrigInstalled => _trigInstalled && NativeSimd.perfopt_trig_budget_hook_is_installed() != 0;
    public static bool MotionInstalled => _motionInstalled && NativeSimd.perfopt_motion_hook_is_installed() != 0;
    public static bool VPassInstalled => _vpassInstalled && NativeSimd.perfopt_vpass_hook_is_installed() != 0;
    public static bool IkBatchInstalled => _ikBatchInstalled && NativeSimd.perfopt_ik_batch_hook_is_installed() != 0;
    public static bool FbbikInstalled => _fbbikInstalled && NativeSimd.perfopt_fbbik_hook_is_installed() != 0;
    public static bool LimitMotionInstalled => _limitMotionInstalled && NativeSimd.perfopt_limit_motion_is_installed() != 0;
    public static bool ArmsLateInstalled => _armsLateInstalled && NativeSimd.perfopt_arms_late_hook_is_installed() != 0;
    public static bool AnyHookInstalled => WovInstalled || TrigInstalled || MotionInstalled || VPassInstalled || IkBatchInstalled || FbbikInstalled || LimitMotionInstalled || ArmsLateInstalled;
    public static bool IsHealthy => _deferPending
        || ((WovInstalled || _wovYielded)
            && (TrigInstalled || _trigYielded)
            && (MotionInstalled || _motionYielded)
            && (VPassInstalled || _vpassYielded)
            && (IkBatchInstalled || _ikBatchYielded)
            && (FbbikInstalled || _fbbikYielded)
            && (LimitMotionInstalled || _limitMotionYielded)
            && (ArmsLateInstalled || _armsLateYielded));
    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => AnyHookInstalled && _userEnabled && !_presetBypass;
        set
        {
            _userEnabled = value;
            ApplySubHookEnableFlags(PerfOptFrameDriver.IsInRaid);
        }
    }

    public static bool TriggerBudgetEnabled
    {
        get => TrigInstalled && !_trigLateYielded && _userEnabled && !_presetBypass && _trigUserEnabled;
        set
        {
            _trigUserEnabled = value;
            if (_trigInstalled)
            {
                NativeSimd.perfopt_trig_budget_hook_set_enabled((value && !_trigLateYielded && _userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    public static bool TrigLocalHalfRate
    {
        get => _trigInstalled ? NativeSimd.perfopt_trig_budget_hook_get_local_half_rate() != 0 : _trigLocalHalfRate;
        set
        {
            _trigLocalHalfRate = value;
            if (_trigInstalled) NativeSimd.perfopt_trig_budget_hook_set_local_half_rate(value ? 1 : 0);
        }
    }

    /// <summary>Max age (frames) of the last executed local interaction search while the player is still (0 = off).</summary>
    public static int TrigLocalStaticMaxAge
    {
        get => _trigInstalled ? NativeSimd.perfopt_trig_budget_hook_get_local_static_max_age() : _trigLocalStaticMaxAge;
        set
        {
            _trigLocalStaticMaxAge = Math.Clamp(value, 0, 64);
            ApplyTrigLocalStatic();
        }
    }

    public static bool TrigLocalStaticReady => _trigInstalled && NativeSimd.perfopt_trig_budget_hook_local_static_ready() != 0;

    public static ulong TrigLocalStaticSkipped
    {
        get
        {
            ulong s = 0;
            if (_trigInstalled) NativeSimd.perfopt_trig_budget_hook_get_local_static_stats(&s);
            return s;
        }
    }

    private static void ApplyTrigLocalStatic()
    {
        if (!_trigInstalled) return;
        NativeSimd.perfopt_trig_budget_hook_set_local_static(
            _trigLocalStaticMaxAge, _trigStaticPlayerMcOff, _trigStaticPosOff, _trigStaticRotOff, _trigStaticPoseOff);
    }

    /// <summary>Max age (frames) of the last executed AI interaction search while stationary (&lt;= 4 cm drift; 0 = off).</summary>
    public static int TrigAiStaticMaxAge
    {
        get => _trigInstalled ? NativeSimd.perfopt_trig_budget_hook_get_ai_static_max_age() : _trigAiStaticMaxAge;
        set
        {
            _trigAiStaticMaxAge = Math.Clamp(value, 0, 120);
            ApplyTrigAiStatic();
        }
    }

    public static ulong TrigAiStaticSkipped
    {
        get
        {
            ulong s = 0;
            if (_trigInstalled) NativeSimd.perfopt_trig_budget_hook_get_ai_static_stats(&s);
            return s;
        }
    }

    private static void ApplyTrigAiStatic()
    {
        if (!_trigInstalled) return;
        NativeSimd.perfopt_trig_budget_hook_set_ai_static_max_age(_trigAiStaticMaxAge);
    }

    public static bool IkBatchBudgetEnabled
    {
        get => IkBatchInstalled && !_ikBatchLateYielded && _userEnabled && !_presetBypass && _ikBatchUserEnabled;
        set
        {
            _ikBatchUserEnabled = value;
            if (_ikBatchInstalled)
            {
                NativeSimd.perfopt_ik_batch_hook_set_enabled((value && !_ikBatchLateYielded && _userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    public static bool FbbikBudgetEnabled
    {
        get => FbbikInstalled && !_fbbikLateYielded && _userEnabled && !_presetBypass && _fbbikUserEnabled;
        set
        {
            _fbbikUserEnabled = value;
            if (_fbbikInstalled)
            {
                NativeSimd.perfopt_fbbik_hook_set_enabled((value && !_fbbikLateYielded && _userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    public static bool MotionBudgetEnabled
    {
        get => MotionInstalled && _userEnabled && !_presetBypass && _motionUserEnabled && !_remotePeersActive;
        set
        {
            _motionUserEnabled = value;
            if (_motionInstalled)
            {
                NativeSimd.perfopt_motion_hook_set_enabled((value && _userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid && !_remotePeersActive) ? 1 : 0);
            }
        }
    }

    public static bool MotionSkipCombat
    {
        get => _motionInstalled ? NativeSimd.perfopt_motion_hook_get_skip_combat() != 0 : _motionSkipCombat;
        set
        {
            _motionSkipCombat = value;
            if (_motionInstalled) NativeSimd.perfopt_motion_hook_set_skip_combat(value ? 1 : 0);
        }
    }

    public static bool VisualPassBudgetEnabled
    {
        get => VPassInstalled && !_vpassLateYielded && _userEnabled && !_presetBypass && _vpassUserEnabled;
        set
        {
            _vpassUserEnabled = value;
            if (_vpassInstalled)
            {
                NativeSimd.perfopt_vpass_hook_set_enabled((value && !_vpassLateYielded && _userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    public static bool StrideVisibleWov
    {
        get => _wovInstalled ? NativeSimd.perfopt_wov_hook_get_stride_visible() != 0 : _strideVisibleWov;
        set
        {
            _strideVisibleWov = value;
            if (_wovInstalled) NativeSimd.perfopt_wov_hook_set_stride_visible(value ? 1 : 0);
        }
    }

    public static bool LimitMotionBudgetEnabled
    {
        get => LimitMotionInstalled && !_limitMotionLateYielded && _userEnabled && !_presetBypass && _limitMotionUserEnabled;
        set
        {
            _limitMotionUserEnabled = value;
            if (_limitMotionInstalled)
            {
                NativeSimd.perfopt_set_limit_motion_enabled((value && !_limitMotionLateYielded && _userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    public static void GetLimitMotionStats(out ulong skipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0;
        if (_limitMotionInstalled) NativeSimd.perfopt_get_limit_motion_stats(&sk, &ex);
        skipped = sk; executed = ex; site = _limitMotionSite;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static bool SkipCombatWeaponOverlap
    {
        get => _wovInstalled ? NativeSimd.perfopt_wov_hook_get_skip_combat() != 0 : _skipCombatWov;
        set
        {
            _skipCombatWov = value;
            if (_wovInstalled) NativeSimd.perfopt_wov_hook_set_skip_combat(value ? 1 : 0);
        }
    }

    public static bool NeedsBotSync =>
        !BotAnimCullOpt.EngineAndPhysicsOnly
        && (Enabled
            || (PhysicsRaycastCacheOpt.Instance.Enabled && PhysicsRaycastCacheOpt.Instance.TierAwareEnabled)
            || CombatCoverPairOpt.Enabled);

    public static void GetWovStats(out ulong skipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0; nuint st = 0;
        if (_wovInstalled) NativeSimd.perfopt_wov_hook_get_stats(&sk, &ex, &st);
        skipped = sk; executed = ex; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static void GetTrigStats(out ulong skipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0; nuint st = 0;
        if (_trigInstalled) NativeSimd.perfopt_trig_budget_hook_get_stats(&sk, &ex, &st);
        skipped = sk; executed = ex; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static void GetMotionStats(out ulong skipped, out ulong executed, out ulong flushed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0, fl = 0; nuint st = 0;
        if (_motionInstalled) NativeSimd.perfopt_motion_hook_get_stats(&sk, &ex, &fl, &st);
        skipped = sk; executed = ex; flushed = fl; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static void GetVPassStats(out ulong skipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0; nuint st = 0;
        if (_vpassInstalled) NativeSimd.perfopt_vpass_hook_get_stats(&sk, &ex, &st);
        skipped = sk; executed = ex; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static void GetIkBatchStats(out ulong skipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0; nuint st = 0;
        if (_ikBatchInstalled) NativeSimd.perfopt_ik_batch_hook_get_stats(&sk, &ex, &st);
        skipped = sk; executed = ex; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static void GetFbbikStats(out ulong skipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0; nuint st = 0;
        if (_fbbikInstalled) NativeSimd.perfopt_fbbik_hook_get_stats(&sk, &ex, &st);
        skipped = sk; executed = ex; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static bool BoundedCombatCadence
    {
        get => NativeSimd.perfopt_bot_late_get_bounded_combat() != 0;
        set
        {
            _boundedCombatCadence = value;
            NativeSimd.perfopt_bot_late_set_bounded_combat(value ? 1 : 0);
        }
    }

    public static bool ArmsLateBudgetEnabled
    {
        get => ArmsLateInstalled && !_armsLateLateYielded && _userEnabled && !_presetBypass && _armsLateUserEnabled;
        set
        {
            _armsLateUserEnabled = value;
            if (_armsLateInstalled)
            {
                NativeSimd.perfopt_arms_late_hook_set_enabled((value && !_armsLateLateYielded && _userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    public static void GetArmsLateStats(out ulong skipped, out ulong executed, out double skipPct, out nuint site)
    {
        ulong sk = 0, ex = 0; nuint st = 0;
        if (_armsLateInstalled) NativeSimd.perfopt_arms_late_hook_get_stats(&sk, &ex, &st);
        skipped = sk; executed = ex; site = st;
        skipPct = NativeHookHelper.ComputePct(sk, sk + ex);
    }

    public static void TryRegisterCodeCavesWithTelemetry()
    {
        NativeHookHelper.TryRegisterCave(ref _wovCaveRegistered, _wovInstalled, "WeaponOverlapNativeStub", NativeSimd.perfopt_wov_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _trigCaveRegistered, _trigInstalled, "TriggerSearcherBudgetStub", NativeSimd.perfopt_trig_budget_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _motionCaveRegistered, _motionInstalled, "DirectApplyMotionBudgetStub", NativeSimd.perfopt_motion_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _vpassCaveRegistered, _vpassInstalled, "VisualPassBudgetStub", NativeSimd.perfopt_vpass_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _ikBatchCaveRegistered, _ikBatchInstalled, "IkBatchBudgetStub", NativeSimd.perfopt_ik_batch_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _fbbikCaveRegistered, _fbbikInstalled, "FbbikBudgetStub", NativeSimd.perfopt_fbbik_hook_get_cave);
        NativeHookHelper.TryRegisterCave(ref _limitMotionCaveRegistered, _limitMotionInstalled, "LimitMotionXzBudgetStub", NativeSimd.perfopt_limit_motion_get_cave);
        NativeHookHelper.TryRegisterCave(ref _armsLateCaveRegistered, _armsLateInstalled, "ArmsLateBudgetStub", NativeSimd.perfopt_arms_late_hook_get_cave);
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "bot_late_tick";
        public bool Enabled { get => BotLateTickNativeOpt.Enabled; set => BotLateTickNativeOpt.Enabled = value; }
        public bool IsHealthy => BotLateTickNativeOpt.IsHealthy;
        public string HealthDetail => BotLateTickNativeOpt.HealthDetail;
        public int ActiveNativeHookCount =>
            (WovInstalled ? 1 : 0)
            + (TrigInstalled && !_trigLateYielded ? 1 : 0)
            + (MotionInstalled ? 1 : 0)
            + (VPassInstalled && !_vpassLateYielded ? 1 : 0)
            + (IkBatchInstalled && !_ikBatchLateYielded ? 1 : 0)
            + (FbbikInstalled && !_fbbikLateYielded ? 1 : 0)
            + (LimitMotionInstalled && !_limitMotionLateYielded ? 1 : 0)
            + (ArmsLateInstalled && !_armsLateLateYielded ? 1 : 0);
        public void SetRaidActive(bool inRaid) => BotLateTickNativeOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => BotLateTickNativeOpt.TryRegisterCodeCavesWithTelemetry();
        public void InstallDeferredNativeHooks() => BotLateTickNativeOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => BotLateTickNativeOpt.OnRaidExit();
        public void Shutdown() => BotLateTickNativeOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:BotLateTick.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:BotLateTick.WeaponOverlapEnabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:BotLateTick.SkipCombatWeaponOverlap", () => SkipCombatWeaponOverlap, v => SkipCombatWeaponOverlap = v);
            mutators.BindBool("perfopt:BotLateTick.StrideVisibleWov", () => StrideVisibleWov, v => StrideVisibleWov = v);
            mutators.BindBool("perfopt:BotLateTick.TriggerBudgetEnabled", () => TriggerBudgetEnabled, v => TriggerBudgetEnabled = v);
            mutators.BindBool("perfopt:BotLateTick.TrigLocalHalfRate", () => TrigLocalHalfRate, v => TrigLocalHalfRate = v);
            mutators.BindInt("perfopt:BotLateTick.TrigLocalStaticMaxAge", () => TrigLocalStaticMaxAge, v => TrigLocalStaticMaxAge = v);
            mutators.BindInt("perfopt:BotLateTickNative.TrigAiStaticMaxAge", () => TrigAiStaticMaxAge, v => TrigAiStaticMaxAge = v);
            mutators.BindBool("perfopt:BotLateTick.MotionBudgetEnabled", () => MotionBudgetEnabled, v => MotionBudgetEnabled = v);
            mutators.BindBool("perfopt:BotLateTick.MotionSkipCombat", () => MotionSkipCombat, v => MotionSkipCombat = v);
            mutators.BindBool("perfopt:BotLateTick.VisualPassBudgetEnabled", () => VisualPassBudgetEnabled, v => VisualPassBudgetEnabled = v);
            mutators.BindBool("perfopt:BotLateTick.IkBatchBudgetEnabled", () => IkBatchBudgetEnabled, v => IkBatchBudgetEnabled = v);
            mutators.BindBool("perfopt:BotLateTick.FbbikBudgetEnabled", () => FbbikBudgetEnabled, v => FbbikBudgetEnabled = v);
            mutators.BindBool("perfopt:BotLateTick.LimitMotionBudgetEnabled", () => LimitMotionBudgetEnabled, v => LimitMotionBudgetEnabled = v);
            mutators.BindBool("perfopt:BotLateTick.ArmsLateBudgetEnabled", () => ArmsLateBudgetEnabled, v => ArmsLateBudgetEnabled = v);
            mutators.BindBool("perfopt:BotLateTick.BoundedCombatCadence", () => BoundedCombatCadence, v => BoundedCombatCadence = v);
        }

        public object CaptureSnapshot()
        {
            GetWovStats(out ulong wovSkip, out ulong wovExec, out double wovPct, out nuint wovSite);
            GetTrigStats(out ulong trigSkip, out ulong trigExec, out double trigPct, out nuint trigSite);
            GetMotionStats(out ulong motSkip, out ulong motExec, out ulong motFlush, out double motPct, out nuint motSite);
            GetVPassStats(out ulong vpSkip, out ulong vpExec, out double vpPct, out nuint vpSite);
            GetIkBatchStats(out ulong ikSkip, out ulong ikExec, out double ikPct, out nuint ikSite);
            GetFbbikStats(out ulong fbSkip, out ulong fbExec, out double fbPct, out nuint fbSite);
            GetLimitMotionStats(out ulong lmSkip, out ulong lmExec, out double lmPct, out nuint lmSite);
            GetArmsLateStats(out ulong armSkip, out ulong armExec, out double armPct, out nuint armSite);
            return new
            {
                enabled = BotLateTickNativeOpt.Enabled,
                healthy = IsHealthy,
                needs_bot_sync = NeedsBotSync,
                wov_enabled = BotLateTickNativeOpt.Enabled,
                wov_stride_visible = StrideVisibleWov,
                wov_skip_combat = SkipCombatWeaponOverlap,
                wov_site = NativeHookHelper.FormatAddress(wovSite),
                wov_skipped = wovSkip,
                wov_executed = wovExec,
                wov_skip_pct = wovPct,
                trig_enabled = TriggerBudgetEnabled,
                trig_local_half_rate = TrigLocalHalfRate,
                trig_local_static_max_age = TrigLocalStaticMaxAge,
                trig_local_static_ready = TrigLocalStaticReady,
                trig_local_static_skipped = BotLateTickNativeOpt.TrigLocalStaticSkipped,
                trig_ai_static_max_age = TrigAiStaticMaxAge,
                trig_ai_static_skipped = BotLateTickNativeOpt.TrigAiStaticSkipped,
                trig_site = NativeHookHelper.FormatAddress(trigSite),
                trig_skipped = trigSkip,
                trig_executed = trigExec,
                trig_skip_pct = trigPct,
                motion_enabled = MotionBudgetEnabled,
                motion_skip_combat = MotionSkipCombat,
                motion_site = NativeHookHelper.FormatAddress(motSite),
                motion_skipped = motSkip,
                motion_executed = motExec,
                motion_flushed = motFlush,
                motion_skip_pct = motPct,
                limit_motion_enabled = LimitMotionBudgetEnabled,
                limit_motion_site = NativeHookHelper.FormatAddress(lmSite),
                limit_motion_skipped = lmSkip,
                limit_motion_executed = lmExec,
                limit_motion_skip_pct = lmPct,
                vpass_enabled = VisualPassBudgetEnabled,
                vpass_site = NativeHookHelper.FormatAddress(vpSite),
                vpass_skipped = vpSkip,
                vpass_executed = vpExec,
                vpass_skip_pct = vpPct,
                ik_enabled = IkBatchBudgetEnabled,
                ik_site = NativeHookHelper.FormatAddress(ikSite),
                ik_skipped = ikSkip,
                ik_executed = ikExec,
                ik_skip_pct = ikPct,
                fbbik_enabled = FbbikBudgetEnabled,
                fbbik_site = NativeHookHelper.FormatAddress(fbSite),
                fbbik_skipped = fbSkip,
                fbbik_executed = fbExec,
                fbbik_skip_pct = fbPct,
                arms_late_enabled = ArmsLateBudgetEnabled,
                bounded_combat_cadence = BoundedCombatCadence,
                arms_late_site = NativeHookHelper.FormatAddress(armSite),
                arms_late_skipped = armSkip,
                arms_late_executed = armExec,
                arms_late_skip_pct = armPct
            };
        }
    }
}
