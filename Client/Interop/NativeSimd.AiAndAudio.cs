using System.Runtime.InteropServices;

namespace SPT_Butter.Interop;

internal static unsafe partial class NativeSimd
{
    // -------------------------------------------------------------------------
    // Shared Native AI Bot State Table, WOV, VisualPass, IK Batch & FBBIK (`perfopt_bot_late_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_late_set_frame(uint frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_late_clear_bots();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_late_set_shoot_offset(int shootdataShootingOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_late_sync_bots(
        int count,
        nuint* playerPtrs,
        byte* flags);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_late_sync_bots_ex(
        int count,
        nuint* playerPtrs,
        byte* flags,
        nuint* shootDataPtrs,
        byte* shootingWarm);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_late_set_bounded_combat(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bot_late_get_bounded_combat();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_late_set_visible_period_us(uint periodUs);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern uint perfopt_bot_late_get_visible_period_us();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_wov_hook_install(
        nuint manualLateBase,
        uint scanStartOff,
        uint scanEndOff,
        int fcPlayerOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_wov_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_wov_hook_set_skip_combat(int skipCombat);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_wov_hook_get_skip_combat();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_wov_hook_set_stride_visible(int strideVisible);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_wov_hook_get_stride_visible();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_wov_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_wov_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_wov_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_wov_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_wov_hook_uninstall();

    // -------------------------------------------------------------------------
    // Player.UpdateTriggerColliderSearcher Budgeter + Static Gates (`perfopt_bot_trig_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_trig_budget_hook_install(nuint updateTrigBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_set_local_half_rate(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_trig_budget_hook_get_local_half_rate();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_trig_budget_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_trig_budget_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_set_local_static(
        int maxAgeFrames, int playerMcOff, int mcPrevPosOff, int mcRotOff, int mcPoseOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_trig_budget_hook_get_local_static_max_age();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_trig_budget_hook_local_static_ready();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_get_local_static_stats(ulong* outStaticSkipped);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_set_ai_static_max_age(int maxAgeFrames);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_trig_budget_hook_get_ai_static_max_age();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_get_ai_static_stats(ulong* outAiStaticSkipped);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_trig_budget_hook_set_local_player(nuint playerPtr);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_trig_budget_hook_get_local_player();

    // -------------------------------------------------------------------------
    // DirectApplyMotion Accumulator & LimitMotionXZ Strider (`perfopt_bot_motion_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_motion_hook_install(
        nuint playerLateBase,
        uint scanStartOff,
        uint scanEndOff,
        int mcPlayerOff,
        int mcMotionOff,
        int mcDtOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_motion_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_motion_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_motion_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_motion_hook_set_skip_combat(int skipCombat);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_motion_hook_get_skip_combat();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_motion_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        ulong* outFlushed,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_motion_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_motion_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_install_limit_motion_hook(
        nuint fnAddr,
        int mcPlayerOff,
        int mcVelOff,
        int playerOvmgrOff,
        int ovmgrProneOff,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_uninstall_limit_motion_hook();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_set_limit_motion_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_limit_motion_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_limit_motion_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_get_limit_motion_stats(
        ulong* outSkipped,
        ulong* outExecuted);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_limit_motion_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    // -------------------------------------------------------------------------
    // Player.VisualPass / EnqueueLocalSceneIkPlayer / FBBIKUpdate (`perfopt_bot_late_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_vpass_hook_install(nuint visualPassBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vpass_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_vpass_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_vpass_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vpass_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vpass_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vpass_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ik_batch_hook_install(nuint enqueueIkBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ik_batch_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ik_batch_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ik_batch_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ik_batch_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ik_batch_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ik_batch_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_fbbik_hook_install(nuint fbbikUpdateBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_fbbik_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_fbbik_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_fbbik_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_fbbik_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_fbbik_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_fbbik_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_arms_late_hook_install(nuint armsLateBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_late_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_arms_late_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_arms_late_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_late_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_late_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_late_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_arms_sync_elide_install(
        nuint armsLateAddr,
        uint scanLen,
        nuint syncTargetAddr);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_set_raid_active(int active);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_arms_sync_elide_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_arms_sync_elide_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_get_stats(
        ulong* outElided,
        ulong* outExecuted,
        ulong* outTotal,
        nuint* outSite0,
        nuint* outSite1);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_set_elide_ai(int elideAi);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_set_local_stride(int stride);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_arms_sync_elide_get_local_stride();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_notify_manual_sync(uint frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_elide_set_elide_unclipped_local(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_arms_sync_notify_local_overlap(int isOverlapping);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    [SuppressGCTransition]
    public static extern void perfopt_notify_fixed_update_step();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern uint perfopt_get_fixed_update_epoch();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sync_early_init(nuint physSyncFn, nuint timeFrameFn);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_phys_sync_early_get_fn_slot();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sync_early_set_state(int raidActive, int enabled, int resetEpochSync);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sync_early_get_stats(
        ulong* outPhaseSyncs,
        ulong* outEarlyCalls,
        ulong* outEpochSkips);

    // -------------------------------------------------------------------------
    // Native BotsControllerOpt (`perfopt_bots_ctrl_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bots_ctrl_set_gameworld(nuint gwPtr);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bots_ctrl_update_hook_install(
        nuint updateByUnityBase,
        int* fieldOffs,
        nuint* fnPtrs,
        nuint* miPtrs);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bots_ctrl_update_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bots_ctrl_update_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bots_ctrl_update_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bots_ctrl_update_hook_get_stats(
        ulong* outDirect,
        ulong* outFallback,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bots_ctrl_update_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bots_ctrl_update_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_hostility_hook_install(
        nuint hostilityBase,
        int gwRegPlayersOff,
        int listSizeOff,
        int listVerOff,
        int cachedPtrOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_hook_set_stride(int stride);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_hostility_hook_get_stride();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_hostility_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_hostility_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_hook_get_stats(
        ulong* outSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_hook_reset_cache();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_hook_uninstall();

    // -------------------------------------------------------------------------
    // BetterSource.ManualUpdate Audio Tick Budgeter (`perfopt_audio_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_hook_set_frame(uint frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_hook_install(
        nuint manualUpdateBase,
        int offNeedUpdate,
        int offIsFading,
        int offStopScheduled,
        int offIsCulled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_hook_set_active_half_rate(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_hook_get_active_half_rate();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_hook_get_stats(
        ulong* outSkipped,
        ulong* outCulledSkipped,
        ulong* outActiveSkipped,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_pos_hook_set_frame(uint frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_pos_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_pos_hook_set_max_age(int maxAgeFrames);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_pos_hook_get_max_age();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_pos_hook_install(nuint getPosBase, int cachedPtrOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_pos_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_pos_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_audio_pos_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_pos_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_pos_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_audio_pos_hook_uninstall();

    // -------------------------------------------------------------------------
    // PerfectCullingCrossSceneGroup TSO Fence Elision (`perfopt_culling_fence.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_culling_fence_install(nuint updateQueuesMtBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_culling_fence_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_culling_fence_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_culling_fence_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_culling_fence_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_culling_fence_get_sites(
        nuint* outSite0,
        nuint* outSite1);

    // -------------------------------------------------------------------------
    // Wave 2B.3: CoverBurst De-Spiker + E-Core DOD Pairwise Pool (`perfopt_cover_pair_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_cover_hook_install(
        nuint getCoverBase,
        nuint klassBotCoverInfo,
        int* offs13);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_hook_set_headless_mode(int headless);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_hook_set_max_per_frame(int maxPerFrame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_cover_hook_get_max_per_frame();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_hook_set_budget_us(int budgetUs);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_cover_hook_get_budget_us();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_cover_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_cover_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_hook_get_stats(
        ulong* outRapidHits,
        ulong* outBurstHits,
        ulong* outExecuted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cover_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_pair_table_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_pair_build_and_publish(
        uint frame,
        int count,
        nuint* players,
        float* px,
        float* py,
        float* pz);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_pair_hook_install(
        nuint updateDistBase,
        int offP1,
        int offP2,
        int offDist,
        int offDir);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_pair_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_pair_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_pair_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_pair_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_pair_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_pair_hook_uninstall();

    // -------------------------------------------------------------------------
    // Wave 2B.2: Zero-Wait RaycastCommand.ScheduleBatch AI Vision (`perfopt_vision_batch_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vision_batch_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_vision_batch_drain_requests(
        uint expectedFrame,
        int maxOut,
        nuint* outPtrs,
        float* outOx, float* outOy, float* outOz,
        float* outTx, float* outTy, float* outTz,
        int* outMasks);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vision_batch_publish_results(
        uint verifiedFrame,
        int count,
        nuint* visionPtrs,
        float* ox, float* oy, float* oz,
        float* tx, float* ty, float* tz,
        int* masks,
        byte* isClear);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_vision_hook_install(
        nuint doCastBase,
        int offHasLos,
        int offBotLos,
        int offGrenades,
        int offSmoke);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vision_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_vision_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_vision_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vision_hook_get_stats(
        ulong* outElided,
        ulong* outSyncExec,
        ulong* outEnqueued,
        ulong* outWorkerClear,
        ulong* outWorkerBlocked,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vision_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_vision_hook_uninstall();

    // -------------------------------------------------------------------------
    // Wave 6 (P3): BotGroupHostility De-LINQ + Event/Fingerprint Dirty Gate
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_set_dirty_layout(
        int gwAlivePlayersOff,
        int listItemsOff,
        int arrayFirstOff,
        int hosOwnedGroupOff,
        int hosInnerDataOff,
        int groupMembersOff,
        int hashsetCountOff,
        int dictCountOff,
        int dictVerOff,
        int* innerCollOffs,
        int* innerCollKind,
        int innerCollCount,
        int* innerBoolOffs,
        int innerBoolCount);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_hostility_delinq_install(nuint hostilityBase, nuint expectedContainsAddr);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_hostility_event_hooks_install(
        nuint addEnemyBase,
        nuint remEnemyBase,
        nuint neutralsBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_p3_set_enabled(int delinqEnabled, int dirtyGateEnabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_set_fallback_ms(int ms);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_hostility_get_fallback_ms();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_p3_get_stats(
        ulong* outContainsFast,
        ulong* outContainsFallback,
        ulong* outDirtyWakeups,
        ulong* outAddEvents,
        ulong* outRemEvents,
        ulong* outNeutralEvents,
        int* outDelinqInstalled,
        int* outEventMask);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_hostility_p3_uninstall();

    // -------------------------------------------------------------------------
    // Wave 6 (Item D): Single Call-Site Armor-Blocked Debug.Log Bypass
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_armor_log_hook_install(nuint setPenetrationBase, nuint expectedDebugLogAddr);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_armor_log_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_armor_log_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_armor_log_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_armor_log_hook_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_armor_log_hook_uninstall();

    // -------------------------------------------------------------------------
    // Wave 7B-2: Native BotHearingPathOpt (`perfopt_bot_hearing_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bot_hearing_hook_install(
        nuint addPointBase,
        nuint checkPrevBase,
        nuint klassPlaceForCheck,
        int* offs13);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_set_raid_active(int active);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_set_sain_loaded(int loaded);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_set_budget(int maxPathsPerFrame, int frameBudgetUs);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_set_max_y_diff(float maxYDiff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_clear_caches();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_get_stats(
        ulong* outTotalCalls,
        ulong* outGroupDedupHits,
        ulong* outPathCacheHits,
        ulong* outBudgetThrottled,
        ulong* outPathsCalculated,
        nuint* outAddSite,
        nuint* outPrevSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_add_get_cave(nuint* outStubAddr, uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_prev_get_cave(nuint* outStubAddr, uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_hearing_hook_uninstall();
}
