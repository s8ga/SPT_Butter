using System.Runtime.InteropServices;

namespace SPT_Butter.Interop;

internal static unsafe partial class NativeSimd
{
    // -------------------------------------------------------------------------
    // UnityPlayer.dll Engine Patches (`perfopt_unity_engine_patch.c`)
    // Covers `.text` lookup, LightManager O(1) active count, JobQueue::Steal
    // Load-Load TSO fences, TransformChangeDispatch store elision, RendererScene
    // AVX2 dirty scan, and LightCulling / GetLightmappingMode fast-paths.
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_get_text_section(
        nuint* outBase,
        uint* outSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_count_install(
        nuint scanBase,
        uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_light_count_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_count_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_count_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_light_count_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_light_count_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_job_fence_install(
        nuint scanBase,
        uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_job_fence_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_job_fence_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_job_fence_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_job_fence_get_sites(
        nuint* outSite0,
        nuint* outSite1,
        nuint* outSite2);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_job_fence_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_transform_dispatch_install(
        nuint scanBase,
        uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_transform_dispatch_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_transform_dispatch_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_transform_dispatch_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_transform_dispatch_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_transform_dispatch_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_renderer_dirty_scan_install(
        nuint scanBase,
        uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_renderer_dirty_scan_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_renderer_dirty_scan_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_renderer_dirty_scan_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_renderer_dirty_scan_get_stats(
        ulong* outCalls,
        ulong* outScanned,
        ulong* outDirty,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_renderer_dirty_scan_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_renderer_dirty_scan_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_bake_mode_install(
        nuint scanBase,
        uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_light_bake_mode_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_bake_mode_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_bake_mode_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_light_bake_mode_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_light_bake_mode_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_cull_install(
        nuint scanBase,
        uint scanSize,
        nuint bakeModeSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_light_cull_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_cull_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_light_cull_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_light_cull_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_light_cull_uninstall();

    // -------------------------------------------------------------------------
    // UnityPlayer.dll Culling & LOD JobQueue Accelerators (`perfopt_unity_cull_lod_opt.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_lod_calc_job_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_lod_calc_job_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_lod_calc_job_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_lod_calc_job_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_lod_calc_job_get_stats(
        ulong* outCalls,
        ulong* outItems,
        ulong* outEmitted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_lod_calc_job_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_lod_calc_job_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_cull_filter_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_cull_filter_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_cull_filter_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_cull_filter_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_cull_filter_get_stats(
        ulong* outCalls,
        ulong* outItems,
        ulong* outEmitted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_cull_filter_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_cull_filter_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_frustum_cull_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_frustum_cull_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_frustum_cull_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_frustum_cull_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_frustum_cull_get_stats(
        ulong* outCalls,
        ulong* outItems,
        ulong* outEmitted,
        nuint* outSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_frustum_cull_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_frustum_cull_uninstall();

    // -------------------------------------------------------------------------
    // UnityPlayer.dll Zero-Trampoline Leaf Rewrites & Worker Spin (`perfopt_unity_hotpath_opt.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_visnodes_dedup_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_visnodes_dedup_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_visnodes_dedup_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_visnodes_dedup_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_visnodes_dedup_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_visnodes_dedup_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_visnodes_prefetch_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_visnodes_prefetch_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_visnodes_prefetch_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_visnodes_prefetch_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_visnodes_prefetch_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_visnodes_prefetch_get_cave(
        nuint* outStubAddr,
        uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_visnodes_prefetch_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_entity_id_check_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_entity_id_check_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_entity_id_check_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_entity_id_check_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_entity_id_check_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_entity_id_check_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_transform_dirty_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_transform_dirty_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_transform_dirty_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_transform_dirty_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_transform_dirty_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_transform_dirty_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_playable_create_fd_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_playable_create_fd_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_playable_create_fd_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_playable_create_fd_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_playable_create_fd_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_playable_create_fd_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_job_spin_install(nuint scanBase, uint scanSize, uint spinCount);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_job_spin_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_job_spin_set_count(uint spinCount);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_job_spin_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_job_spin_is_patched();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern uint perfopt_unity_job_spin_get_count();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern nuint perfopt_unity_job_spin_get_site();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_job_spin_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_auto_calibrate_topology(
        uint maxL3Mb,
        int activeWorkers,
        int logicalCores,
        int* outEnablePrefetch,
        int* outJobSpinCount);

    // -------------------------------------------------------------------------
    // Wave 3A: PlayableGraph & Animator Queue Filter (`perfopt_unity_anim_filter.c`)
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_anim_filter_install(nuint scanBase, uint scanSize);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_uninstall();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_enabled(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_raid_active(int active);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_frame(uint frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_clear_bots();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_sync_bots(
        int count,
        nuint* bodyAnims,
        nuint* armsAnims,
        nuint* bodyGraphsOpt,
        nuint* armsGraphsOpt,
        byte* tiers,
        byte* buckets);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_sync_bots_ex(
        int count,
        nuint* bodyAnims,
        nuint* armsAnims,
        nuint* bodyGraphsOpt,
        nuint* armsGraphsOpt,
        nuint* phaseKeysOpt,
        byte* tiers,
        byte* buckets);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_filter_ai_arms(int enabled);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_anim_filter_get_filter_ai_arms();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_stride_masks(uint midMask, uint farMask);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_periods_us(uint midPeriodUs, uint farPeriodUs);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_visible_period_us(uint visiblePeriodUs);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern uint perfopt_unity_anim_filter_get_visible_period_us();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_set_ignore_hw_visible(int ignore);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_anim_filter_get_ignore_hw_visible();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_anim_filter_is_installed();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_unity_anim_filter_is_enabled();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_get_stats(
        ulong* outPgEmitted,
        ulong* outPgSkipped,
        ulong* outPgFlushes,
        ulong* outPgFenceSkips,
        ulong* outAnimKept,
        ulong* outAnimSkipped,
        nuint* outPgSite,
        nuint* outAcSite);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_get_pg_cave(nuint* outStubAddr, uint* outStubBytes);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_unity_anim_filter_get_ac_cave(nuint* outStubAddr, uint* outStubBytes);
}
