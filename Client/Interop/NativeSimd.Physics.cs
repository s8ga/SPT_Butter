using System.Runtime.InteropServices;

namespace SPT_Butter.Interop;

internal static unsafe partial class NativeSimd
{
    // -------------------------------------------------------------------------
    // Spatial / Temporal Physics Query Caches (`perfopt_overlap_cache.c`, `perfopt_raycast_cache.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_cache_try_hit(
        ulong key,
        float px,
        float py,
        float pz,
        float maxDistSq,
        int frame,
        int maxAgeFrames,
        nuint arrPtr,
        int count,
        int arrDataOffset,
        int cachedPtrOffset);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_cache_store(
        ulong key,
        float px,
        float py,
        float pz,
        int frame,
        nuint arrPtr,
        int count);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_raycast_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_raycast_cache_try_hit(
        ulong key,
        float ox,
        float oy,
        float oz,
        float dx,
        float dy,
        float dz,
        float totalDist,
        int maskOrFlags,
        float maxOrigDistSq,
        float maxDirDistSq,
        int currentFrame,
        int maxAgeFrames,
        int* outResultCode,
        void* outPayload,
        int payloadBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_raycast_cache_store(
        ulong key,
        float ox,
        float oy,
        float oz,
        float dx,
        float dy,
        float dz,
        float totalDist,
        int maskOrFlags,
        int currentFrame,
        int resultCode,
        void* payload,
        int payloadBytes);

    // -------------------------------------------------------------------------
    // SimpleCharacterController.Move Tail Grounded Short-Circuit & Cache (`perfopt_scc_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_scc_ground_hook_install(
        nuint moveBaseAddr,
        uint scanStartOff,
        uint scanEndOff,
        int isGroundedOffset,
        int isAbsGroundedOffset);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_set_cache_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_scc_ground_is_cache_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_set_frame(int frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_scc_ground_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_scc_ground_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outCallSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_hook_get_cache_hits(ulong* outCacheHits);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_hook_get_neg_cache_hits(ulong* outNegHits);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_hook_reset_stats();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_scc_ground_hook_uninstall();

    // -------------------------------------------------------------------------
    // BotMover.CastFromPos Ground Raycast Cache (`perfopt_bot_ray_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bot_ray_hook_install(
        nuint castBaseAddr,
        uint scanStartOff,
        uint scanEndOff,
        nuint expectedRaycastTarget);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_hook_set_params(int maxAgeFrames, float maxXzDist);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bot_ray_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_bot_ray_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_set_frame(int frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outCallSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_hook_reset_stats();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_bot_ray_hook_uninstall();

    // -------------------------------------------------------------------------
    // ColliderExtrusion & SimpleCC Neighbour Overlap Caches (`perfopt_overlap_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_set_frame(int frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_ce_hook_install(
        nuint* callerBases,
        uint* scanStarts,
        uint* scanEnds,
        int callerCount,
        nuint expectedRefreshTarget,
        int ceArrOff,
        int ceCntOff,
        int ceHaloOff,
        int arrDataOff,
        int cachedPtrOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_ce_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_ce_hook_set_params(int maxAgeFrames, float maxMoveDist);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_ce_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_ce_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_ce_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outPrimarySite,
        uint* outSiteCount);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_ce_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_ce_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_ce_cam_hook_install(
        nuint camCalcBase,
        uint scanStartOff,
        uint scanEndOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_ce_cam_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_ce_cam_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_ce_cam_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_ce_cam_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_scc_hook_install(
        nuint resolveBaseAddr,
        uint scanStartOff,
        uint scanEndOff,
        nuint expectedUpdateTarget,
        int sccHaloOff,
        int caArrOff,
        int caCntOff,
        int arrDataOff,
        int cachedPtrOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_scc_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_scc_hook_set_params(int maxAgeFrames, float maxMoveDist);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_scc_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_overlap_scc_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_scc_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outCallSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_scc_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_overlap_scc_hook_uninstall();

    // -------------------------------------------------------------------------
    // MovementContext.GroundCollisionRaycast Prologue Cache (`perfopt_ground_ray_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_install_ground_ray_hook(
        nuint fnAddr,
        int mcPlayerOff,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ground_ray_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ground_ray_hook_set_params(int maxAgeFrames, float flatMaxXzDist);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_set_ground_ray_tier_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_get_ground_ray_tier_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_get_ground_ray_tier_hits(ulong* outAiTierHits);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ground_ray_set_frame(int frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ground_ray_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ground_ray_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ground_ray_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ground_ray_hook_get_stats(
        ulong* outHits,
        ulong* outFlatHits,
        ulong* outMisses,
        nuint* outCallSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ground_ray_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ground_ray_hook_uninstall();

    // -------------------------------------------------------------------------
    // ShootData.CheckFriendlyFire Combat Linecast Cache (`perfopt_bot_combat_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ff_hook_install(nuint checkFfBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ff_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ff_hook_set_frame(int frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ff_hook_set_max_age(int maxAgeFrames);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ff_hook_get_max_age();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ff_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ff_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ff_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ff_hook_get_stats(
        ulong* outHits,
        ulong* outMisses,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ff_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ff_hook_uninstall();

    // -------------------------------------------------------------------------
    // FirearmController.OverlapLn Barrel-Retraction Cast Cache (`perfopt_overlap_ln_hook.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ovln_cache_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ovln_hook_set_frame(int frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ovln_hook_install(
        nuint ovlnBase,
        nuint getUpFn,
        int offWeaponRoot,
        int offFcPlayer);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ovln_hook_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ovln_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ovln_hook_set_params(int localMaxAge, int botMaxAge);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ovln_hook_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_ovln_hook_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ovln_hook_get_stats(
        ulong* outHits,
        ulong* outLocalHits,
        ulong* outBotHits,
        ulong* outMisses,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_ovln_hook_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    // -------------------------------------------------------------------------
    // Wave 6 (P0): PhysicsExtensions+Simulation.Update (`Physics.Simulate`) Hook
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_reset_state();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_camera(float x, float y, float z, int hasCam);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_gameworld(nuint gwPtr);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_throwable_rb_off(int throwableRbOff);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_layout(
        nuint rbListStaticSlot,
        int cachedPtrOff,
        int listItemsOff,
        int listSizeOff,
        int arrayFirstOff,
        int rbDataStride,
        int rbDataRbOff,
        int gwGrenadesOff,
        int hydraListOff,
        nuint rbIsSleepingFn,
        nuint rbIsSleepingMi,
        nuint rbGetPosFn,
        nuint rbGetPosMi);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_cosmetic_ranges(nuint* begins, nuint* ends, int count);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_phys_sim_hook_install(
        nuint simUpdateBase,
        nuint expectedPhysicsSimulate,
        nuint supportRbBase);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_raid_active(int inRaid);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_hook_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_target_hz(int hz);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_phys_sim_get_target_hz();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_sleep_skip(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_phys_sim_get_sleep_skip();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_set_fresh_grace_ms(int ms);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_phys_sim_get_fresh_grace_ms();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_hook_get_stats(
        ulong* outExecuted,
        ulong* outHzSkipped,
        ulong* outSleepingSkipped,
        ulong* outExemptForced,
        ulong* outGrenadeForced,
        ulong* outFreshNearForced,
        ulong* outSupportEvents,
        ulong* outSupportExempt,
        nuint* outSimSite,
        nuint* outSuppSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_hook_get_cave(nuint* outStubAddr, uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_supp_get_cave(nuint* outStubAddr, uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_phys_sim_hook_uninstall();
}
