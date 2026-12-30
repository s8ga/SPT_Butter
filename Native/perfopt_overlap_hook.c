#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"
#include <math.h>
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/*
 * Native x64 overlap-cache hooks for ColliderExtrusion.RefreshNeighbours (swept-sphere)
 * and SimpleCharacterController.UpdateNeighboursColliders, dispatched via perfopt_stub_e8_tail.
 */
#define MAX_CE_CALL_SITES 4u
#define CE_MAX_HALF_LEN   0.75f /* covers CalculateThroughMotion (<=0.05m) & CameraState swept queries */
#define SCC_KEY_SALT      0x517CC1B727220A95ULL

static const PerfOptPatchDesc kCePatchDesc = {
    "CeOverlapCache (10B-1 + 19A)",
    "ColliderExtrusion.RefreshNeighbours(Vector3, Vector3)",
    "4-arg E8 tail-jump via perfopt_stub_e8_tail; swept-sphere containment with _castHalo inflation.",
    5u
};

static const PerfOptPatchDesc kSccPatchDesc = {
    "SccOverlapCache (10B-1)",
    "SimpleCharacterController.UpdateNeighboursColliders",
    "5-arg E8 tail-jump via perfopt_stub_e8_tail inside ResolvePenetration.",
    5u
};

typedef void (*OrigCeRefreshFn)(
    uintptr_t inst,
    const float* position,
    const float* motion,
    uintptr_t method_info);

typedef void (*OrigSccUpdateNeighboursFn)(
    uintptr_t scc,
    uintptr_t collider,
    uintptr_t neighbours_colliders,
    const float* desired_point,
    uintptr_t method_info);

typedef struct CeOverlapHookState {
    PerfOptStubHeader hdr;      /* main CE sites: dispatch=ce_overlap_dispatch, fast_counter=misses */
    PerfOptStubHeader cam_hdr;  /* 19A CameraState site: dispatch=ce_cam_overlap_dispatch, fast_counter=cam_misses */
    uint64_t hits;
    uint64_t cam_hits;
    int32_t installed;
    int32_t cam_installed;
    int32_t max_age_frames;
    float max_dist;
    float max_dist_sq;
    float halo_pad;
    int32_t arr_off;
    int32_t cnt_off;
    int32_t halo_off;
    int32_t arr_data_off;
    int32_t cached_ptr_off;
    uint32_t site_count;
    uint32_t stub_bytes;
    uint32_t cam_stub_off;
    void* stub_page;
    uintptr_t cam_site;
    uintptr_t call_sites[MAX_CE_CALL_SITES];
    uint8_t orig_bytes[MAX_CE_CALL_SITES][5];
    uint8_t cam_orig5[5];
} CeOverlapHookState;

typedef struct SccOverlapHookState {
    PerfOptStubHeader hdr;      /* fast_counter = misses */
    uint64_t hits;
    int32_t installed;
    int32_t max_age_frames;
    float max_dist_sq;
    float halo_pad;
    int32_t scc_halo_off;
    int32_t ca_arr_off;
    int32_t ca_cnt_off;
    int32_t arr_data_off;
    int32_t cached_ptr_off;
    uint32_t stub_bytes;
    uintptr_t resolve_base;
    uintptr_t call_site;
    void* stub_page;
    uint8_t orig_bytes[5];
} SccOverlapHookState;

static int32_t g_overlap_current_frame = 0;

static CeOverlapHookState g_ce_hook = {
    .max_age_frames = 32,
    .max_dist = 0.28f,
    .max_dist_sq = 0.28f * 0.28f,
    .halo_pad = 0.285f
};

static SccOverlapHookState g_scc_hook = {
    .max_age_frames = 20,
    .max_dist_sq = 0.18f * 0.18f,
    .halo_pad = 0.185f
};

PERFOPT_API void perfopt_overlap_set_frame(int32_t frame) {
    __atomic_store_n(&g_overlap_current_frame, frame, __ATOMIC_RELAXED);
}

static void ce_overlap_dispatch_impl(
    uintptr_t inst,
    const float* position,
    const float* motion,
    uintptr_t method_info,
    uint64_t* hits_ctr,
    uint64_t* misses_ctr)
{
    OrigCeRefreshFn orig = (OrigCeRefreshFn)g_ce_hook.hdr.orig_target;
    if (inst == 0 || position == NULL || motion == NULL) {
        ++(*misses_ctr);
        orig(inst, position, motion, method_info);
        return;
    }

    const int32_t frame = __atomic_load_n(&g_overlap_current_frame, __ATOMIC_RELAXED);
    const uintptr_t arr_ptr = *(const uintptr_t*)(inst + (uintptr_t)g_ce_hook.arr_off);
    const int32_t count = *(const int32_t*)(inst + (uintptr_t)g_ce_hook.cnt_off);

    const float mx = motion[0], my = motion[1], mz = motion[2];
    const float motion_sq = mx * mx + my * my + mz * mz;
    const float half_len = (motion_sq > 0.0f) ? (0.5f * sqrtf(motion_sq)) : 0.0f;
    const float mid_x = position[0] + 0.5f * mx;
    const float mid_y = position[1] + 0.5f * my;
    const float mid_z = position[2] + 0.5f * mz;
    const int swept_ok = isfinite(half_len) && isfinite(mid_x) && isfinite(mid_y) && isfinite(mid_z)
        && half_len <= CE_MAX_HALF_LEN;

    if (swept_ok && arr_ptr != 0 && count >= 0) {
        if (perfopt_overlap_cache_try_hit_swept(
                (uint64_t)inst,
                mid_x, mid_y, mid_z,
                half_len,
                g_ce_hook.max_dist,
                frame,
                g_ce_hook.max_age_frames,
                arr_ptr,
                count,
                g_ce_hook.arr_data_off,
                g_ce_hook.cached_ptr_off) != 0) {
            if (__builtin_expect(perfopt_shadow_should_sample(), 0)) {
                uintptr_t snap[32];
                const int32_t snap_n = (count < 32) ? count : 32;
                if (snap_n > 0) {
                    memcpy(snap, (const void*)(arr_ptr + (uintptr_t)g_ce_hook.arr_data_off), (size_t)snap_n * sizeof(uintptr_t));
                }
                orig(inst, position, motion, method_info);
                const uintptr_t live_arr = *(const uintptr_t*)(inst + (uintptr_t)g_ce_hook.arr_off);
                const int32_t live_cnt = *(const int32_t*)(inst + (uintptr_t)g_ce_hook.cnt_off);
                int mismatch = 0;
                if (live_arr != 0 && live_cnt > 0) {
                    const uintptr_t* elems = (const uintptr_t*)(live_arr + (uintptr_t)g_ce_hook.arr_data_off);
                    const int32_t chk_n = (live_cnt < 32) ? live_cnt : 32;
                    for (int32_t li = 0; li < chk_n; ++li) {
                        const uintptr_t p = elems[li];
                        if (p == 0) continue;
                        int found = 0;
                        for (int32_t si = 0; si < snap_n; ++si) {
                            if (snap[si] == p) { found = 1; break; }
                        }
                        if (!found) { mismatch = 1; break; }
                    }
                }
                perfopt_shadow_record_overlap(mismatch);
            }
            ++(*hits_ctr);
            return;
        }
    }

    ++(*misses_ctr);
    float* halo_ptr = (float*)(inst + (uintptr_t)g_ce_hook.halo_off);
    const float saved_halo = *halo_ptr;
    *halo_ptr = saved_halo + g_ce_hook.halo_pad;

    orig(inst, position, motion, method_info);

    *halo_ptr = saved_halo;

    const uintptr_t post_arr = *(const uintptr_t*)(inst + (uintptr_t)g_ce_hook.arr_off);
    const int32_t post_cnt = *(const int32_t*)(inst + (uintptr_t)g_ce_hook.cnt_off);
    if (swept_ok && post_arr != 0 && post_cnt >= 0) {
        perfopt_overlap_cache_store_swept(
            (uint64_t)inst,
            mid_x, mid_y, mid_z,
            half_len,
            frame,
            post_arr,
            post_cnt);
    }
}

static void ce_overlap_dispatch(
    uintptr_t inst,
    const float* position,
    const float* motion,
    uintptr_t method_info)
{
    ce_overlap_dispatch_impl(inst, position, motion, method_info, &g_ce_hook.hits, &g_ce_hook.hdr.fast_counter);
}

static void ce_cam_overlap_dispatch(
    uintptr_t inst,
    const float* position,
    const float* motion,
    uintptr_t method_info)
{
    ce_overlap_dispatch_impl(inst, position, motion, method_info, &g_ce_hook.cam_hits, &g_ce_hook.cam_hdr.fast_counter);
}

static void scc_overlap_dispatch(
    uintptr_t scc,
    uintptr_t collider,
    uintptr_t ca_ptr,
    const float* desired_pt,
    uintptr_t method_info)
{
    OrigSccUpdateNeighboursFn orig = (OrigSccUpdateNeighboursFn)g_scc_hook.hdr.orig_target;
    if (scc == 0 || ca_ptr == 0 || desired_pt == NULL) {
        ++g_scc_hook.hdr.fast_counter;
        orig(scc, collider, ca_ptr, desired_pt, method_info);
        return;
    }

    const int32_t frame = __atomic_load_n(&g_overlap_current_frame, __ATOMIC_RELAXED);
    const uint64_t key = ((uint64_t)ca_ptr) ^ SCC_KEY_SALT;
    const uintptr_t arr_ptr = *(const uintptr_t*)(ca_ptr + (uintptr_t)g_scc_hook.ca_arr_off);
    const int32_t count = *(const int32_t*)(ca_ptr + (uintptr_t)g_scc_hook.ca_cnt_off);

    if (arr_ptr != 0 && count >= 0) {
        if (perfopt_overlap_cache_try_hit(
                key,
                desired_pt[0], desired_pt[1], desired_pt[2],
                g_scc_hook.max_dist_sq,
                frame,
                g_scc_hook.max_age_frames,
                arr_ptr,
                count,
                g_scc_hook.arr_data_off,
                g_scc_hook.cached_ptr_off) != 0) {
            if (__builtin_expect(perfopt_shadow_should_sample(), 0)) {
                uintptr_t snap[32];
                const int32_t snap_n = (count < 32) ? count : 32;
                if (snap_n > 0) {
                    memcpy(snap, (const void*)(arr_ptr + (uintptr_t)g_scc_hook.arr_data_off), (size_t)snap_n * sizeof(uintptr_t));
                }
                orig(scc, collider, ca_ptr, desired_pt, method_info);
                const uintptr_t live_arr = *(const uintptr_t*)(ca_ptr + (uintptr_t)g_scc_hook.ca_arr_off);
                const int32_t live_cnt = *(const int32_t*)(ca_ptr + (uintptr_t)g_scc_hook.ca_cnt_off);
                int mismatch = 0;
                if (live_arr != 0 && live_cnt > 0) {
                    const uintptr_t* elems = (const uintptr_t*)(live_arr + (uintptr_t)g_scc_hook.arr_data_off);
                    const int32_t chk_n = (live_cnt < 32) ? live_cnt : 32;
                    for (int32_t li = 0; li < chk_n; ++li) {
                        const uintptr_t p = elems[li];
                        if (p == 0) continue;
                        int found = 0;
                        for (int32_t si = 0; si < snap_n; ++si) {
                            if (snap[si] == p) { found = 1; break; }
                        }
                        if (!found) { mismatch = 1; break; }
                    }
                }
                perfopt_shadow_record_overlap(mismatch);
            }
            ++g_scc_hook.hits;
            return;
        }
    }

    ++g_scc_hook.hdr.fast_counter;
    float* halo_ptr = (float*)(scc + (uintptr_t)g_scc_hook.scc_halo_off);
    const float saved_halo = *halo_ptr;
    *halo_ptr = saved_halo + g_scc_hook.halo_pad;

    orig(scc, collider, ca_ptr, desired_pt, method_info);

    *halo_ptr = saved_halo;

    const uintptr_t post_arr = *(const uintptr_t*)(ca_ptr + (uintptr_t)g_scc_hook.ca_arr_off);
    const int32_t post_cnt = *(const int32_t*)(ca_ptr + (uintptr_t)g_scc_hook.ca_cnt_off);
    if (post_arr != 0 && post_cnt >= 0) {
        perfopt_overlap_cache_store(
            key,
            desired_pt[0], desired_pt[1], desired_pt[2],
            frame,
            post_arr,
            post_cnt);
    }
}

PERFOPT_API int32_t perfopt_overlap_ce_hook_install(
    const uintptr_t* caller_bases,
    const uint32_t* scan_starts,
    const uint32_t* scan_ends,
    int32_t caller_count,
    uintptr_t expected_refresh_target,
    int32_t ce_arr_off,
    int32_t ce_cnt_off,
    int32_t ce_halo_off,
    int32_t arr_data_off,
    int32_t cached_ptr_off)
{
#ifndef _WIN32
    (void)caller_bases; (void)scan_starts; (void)scan_ends; (void)caller_count;
    (void)expected_refresh_target; (void)ce_arr_off; (void)ce_cnt_off;
    (void)ce_halo_off; (void)arr_data_off; (void)cached_ptr_off;
    return 0;
#else
    (void)kCePatchDesc;
    if (caller_bases == NULL || scan_starts == NULL || scan_ends == NULL
        || caller_count <= 0 || expected_refresh_target == 0
        || ce_arr_off <= 0 || ce_cnt_off <= 0 || ce_halo_off <= 0
        || arr_data_off <= 0 || cached_ptr_off <= 0) {
        return 0;
    }

    if (g_ce_hook.installed) {
        perfopt_overlap_ce_hook_uninstall();
    }

    uintptr_t site0 = perfopt_find_unique_e8_call(caller_bases[0], scan_starts[0], scan_ends[0], expected_refresh_target);
    if (site0 == 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(site0 + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        256u,
        perfopt_stub_e8_tail_start,
        perfopt_stub_e8_tail_end,
        (uint64_t)(uintptr_t)&g_ce_hook.hdr);
    if (s == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_ce_hook.hdr, 0, sizeof(g_ce_hook.hdr));
    memset(&g_ce_hook.cam_hdr, 0, sizeof(g_ce_hook.cam_hdr));
    g_ce_hook.hdr.enabled = 1;
    g_ce_hook.hdr.dispatch_fn = (uintptr_t)&ce_overlap_dispatch;
    g_ce_hook.hdr.orig_target = expected_refresh_target;
    g_ce_hook.cam_hdr.enabled = 0;
    g_ce_hook.cam_hdr.dispatch_fn = (uintptr_t)&ce_cam_overlap_dispatch;
    g_ce_hook.cam_hdr.orig_target = expected_refresh_target;

    g_ce_hook.hits = 0;
    g_ce_hook.cam_hits = 0;
    g_ce_hook.cam_installed = 0;
    g_ce_hook.cam_site = 0;
    g_ce_hook.arr_off = ce_arr_off;
    g_ce_hook.cnt_off = ce_cnt_off;
    g_ce_hook.halo_off = ce_halo_off;
    g_ce_hook.arr_data_off = arr_data_off;
    g_ce_hook.cached_ptr_off = cached_ptr_off;
    g_ce_hook.site_count = 0;
    g_ce_hook.stub_page = stub_page;
    g_ce_hook.stub_bytes = s;
    g_ce_hook.cam_stub_off = (s + 15u) & ~15u;

    if (!perfopt_stub_finalize_rx(stub_page, s)
        || !perfopt_patch_e8_call(site0, stub_page, g_ce_hook.orig_bytes[0]))
    {
        perfopt_free_executable_page(stub_page);
        g_ce_hook.stub_page = NULL;
        g_ce_hook.stub_bytes = 0;
        return 0;
    }
    g_ce_hook.call_sites[0] = site0;
    g_ce_hook.site_count = 1u;

    const int32_t max_c = (caller_count > (int32_t)MAX_CE_CALL_SITES) ? (int32_t)MAX_CE_CALL_SITES : caller_count;
    for (int32_t i = 1; i < max_c; ++i) {
        uintptr_t cand = perfopt_find_unique_e8_call(caller_bases[i], scan_starts[i], scan_ends[i], expected_refresh_target);
        if (cand == 0) continue;
        if (perfopt_patch_e8_call(cand, stub_page, g_ce_hook.orig_bytes[g_ce_hook.site_count])) {
            g_ce_hook.call_sites[g_ce_hook.site_count] = cand;
            ++g_ce_hook.site_count;
        }
    }

    g_ce_hook.installed = 1;
    return (int32_t)g_ce_hook.site_count;
#endif
}

PERFOPT_API int32_t perfopt_overlap_ce_cam_hook_install(
    uintptr_t cam_calc_base,
    uint32_t scan_start_off,
    uint32_t scan_end_off)
{
#ifndef _WIN32
    (void)cam_calc_base; (void)scan_start_off; (void)scan_end_off;
    return 0;
#else
    if (!g_ce_hook.installed || g_ce_hook.stub_page == NULL || g_ce_hook.hdr.orig_target == 0
        || cam_calc_base == 0 || scan_end_off < scan_start_off) {
        return 0;
    }

    uintptr_t cam_site = perfopt_find_unique_e8_call(
        cam_calc_base, scan_start_off, scan_end_off, g_ce_hook.hdr.orig_target);
    if (cam_site == 0) {
        return 0;
    }
    if (g_ce_hook.cam_installed) {
        if (g_ce_hook.cam_site == cam_site) {
            return 1;
        }
        perfopt_unpatch_e8_call(g_ce_hook.cam_site, g_ce_hook.cam_orig5);
        g_ce_hook.cam_site = 0;
        g_ce_hook.cam_installed = 0;
        g_ce_hook.cam_hdr.enabled = 0;
    }

    uint8_t* cam_stub = (uint8_t*)g_ce_hook.stub_page + g_ce_hook.cam_stub_off;
    if (!perfopt_stub_make_rw(g_ce_hook.stub_page)) {
        return 0;
    }
    const uint32_t s_cam = perfopt_stub_copy_and_bind(
        cam_stub,
        4096u - g_ce_hook.cam_stub_off,
        perfopt_stub_e8_tail_start,
        perfopt_stub_e8_tail_end,
        (uint64_t)(uintptr_t)&g_ce_hook.cam_hdr);
    if (s_cam == 0 || !perfopt_stub_finalize_rx(g_ce_hook.stub_page, g_ce_hook.cam_stub_off + s_cam)) {
        return 0;
    }

    g_ce_hook.cam_hits = 0;
    g_ce_hook.cam_hdr.fast_counter = 0;
    g_ce_hook.cam_hdr.dispatch_fn = (uintptr_t)&ce_cam_overlap_dispatch;
    g_ce_hook.cam_hdr.orig_target = g_ce_hook.hdr.orig_target;
    g_ce_hook.cam_hdr.enabled = 1;

    if (!perfopt_patch_e8_call(cam_site, cam_stub, g_ce_hook.cam_orig5)) {
        return 0;
    }

    g_ce_hook.cam_site = cam_site;
    g_ce_hook.cam_installed = 1;
    g_ce_hook.stub_bytes = g_ce_hook.cam_stub_off + s_cam;
    return 1;
#endif
}

PERFOPT_API void perfopt_overlap_ce_cam_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_ce_hook.cam_hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_overlap_ce_cam_hook_is_installed(void) {
    return g_ce_hook.cam_installed;
}

PERFOPT_API int32_t perfopt_overlap_ce_cam_hook_is_enabled(void) {
    return g_ce_hook.cam_installed && __atomic_load_n(&g_ce_hook.cam_hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_overlap_ce_cam_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_site)
{
    if (out_hits != NULL) *out_hits = g_ce_hook.cam_hits;
    if (out_misses != NULL) *out_misses = g_ce_hook.cam_hdr.fast_counter;
    if (out_site != NULL) *out_site = g_ce_hook.cam_installed ? g_ce_hook.cam_site : 0u;
}

PERFOPT_API void perfopt_overlap_ce_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_ce_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_overlap_ce_hook_set_params(int32_t max_age_frames, float max_move_dist) {
    if (max_age_frames < 1) max_age_frames = 1;
    if (max_age_frames > 60) max_age_frames = 60;
    if (max_move_dist < 0.02f) max_move_dist = 0.02f;
    if (max_move_dist > 0.45f) max_move_dist = 0.45f;
    g_ce_hook.max_age_frames = max_age_frames;
    g_ce_hook.max_dist = max_move_dist;
    g_ce_hook.max_dist_sq = max_move_dist * max_move_dist;
    g_ce_hook.halo_pad = max_move_dist + 0.005f;
}

PERFOPT_API int32_t perfopt_overlap_ce_hook_is_installed(void) {
    return g_ce_hook.installed;
}

PERFOPT_API int32_t perfopt_overlap_ce_hook_is_enabled(void) {
    return __atomic_load_n(&g_ce_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_overlap_ce_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_primary_site,
    uint32_t* out_site_count)
{
    if (out_hits != NULL) *out_hits = g_ce_hook.hits;
    if (out_misses != NULL) *out_misses = g_ce_hook.hdr.fast_counter;
    if (out_primary_site != NULL) *out_primary_site = g_ce_hook.site_count > 0 ? g_ce_hook.call_sites[0] : 0u;
    if (out_site_count != NULL) *out_site_count = g_ce_hook.site_count;
}

PERFOPT_API void perfopt_overlap_ce_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ce_hook.installed ? (uintptr_t)g_ce_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ce_hook.installed ? g_ce_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_overlap_ce_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_ce_hook.installed) return;
    __atomic_store_n(&g_ce_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_ce_hook.cam_hdr.enabled, 0, __ATOMIC_RELEASE);
    if (g_ce_hook.cam_installed && g_ce_hook.cam_site != 0) {
        perfopt_unpatch_e8_call(g_ce_hook.cam_site, g_ce_hook.cam_orig5);
        g_ce_hook.cam_site = 0;
        g_ce_hook.cam_installed = 0;
    }
    for (uint32_t i = 0; i < g_ce_hook.site_count; ++i) {
        perfopt_unpatch_e8_call(g_ce_hook.call_sites[i], g_ce_hook.orig_bytes[i]);
        g_ce_hook.call_sites[i] = 0;
    }
    g_ce_hook.site_count = 0;
    g_ce_hook.installed = 0;
    g_ce_hook.stub_bytes = 0;
    if (g_ce_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_ce_hook.stub_page);
        g_ce_hook.stub_page = NULL;
    }
#endif
}

PERFOPT_API int32_t perfopt_overlap_scc_hook_install(
    uintptr_t resolve_base_addr,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    uintptr_t expected_update_target,
    int32_t scc_halo_off,
    int32_t ca_arr_off,
    int32_t ca_cnt_off,
    int32_t arr_data_off,
    int32_t cached_ptr_off)
{
#ifndef _WIN32
    (void)resolve_base_addr; (void)scan_start_off; (void)scan_end_off;
    (void)expected_update_target; (void)scc_halo_off; (void)ca_arr_off;
    (void)ca_cnt_off; (void)arr_data_off; (void)cached_ptr_off;
    return 0;
#else
    (void)kSccPatchDesc;
    if (resolve_base_addr == 0 || scan_end_off < scan_start_off || expected_update_target == 0
        || scc_halo_off <= 0 || ca_arr_off <= 0 || ca_cnt_off <= 0
        || arr_data_off <= 0 || cached_ptr_off <= 0) {
        return 0;
    }

    if (g_scc_hook.installed) {
        if (g_scc_hook.resolve_base == resolve_base_addr) {
            return 1;
        }
        perfopt_overlap_scc_hook_uninstall();
    }

    uintptr_t matched_site = perfopt_find_unique_e8_call(
        resolve_base_addr, scan_start_off, scan_end_off, expected_update_target);
    if (matched_site == 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(matched_site + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        256u,
        perfopt_stub_e8_tail_start,
        perfopt_stub_e8_tail_end,
        (uint64_t)(uintptr_t)&g_scc_hook.hdr);
    if (s == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_scc_hook.hdr, 0, sizeof(g_scc_hook.hdr));
    g_scc_hook.hdr.enabled = 1;
    g_scc_hook.hdr.dispatch_fn = (uintptr_t)&scc_overlap_dispatch;
    g_scc_hook.hdr.orig_target = expected_update_target;

    g_scc_hook.hits = 0;
    g_scc_hook.scc_halo_off = scc_halo_off;
    g_scc_hook.ca_arr_off = ca_arr_off;
    g_scc_hook.ca_cnt_off = ca_cnt_off;
    g_scc_hook.arr_data_off = arr_data_off;
    g_scc_hook.cached_ptr_off = cached_ptr_off;
    g_scc_hook.resolve_base = resolve_base_addr;
    g_scc_hook.call_site = matched_site;
    g_scc_hook.stub_page = stub_page;
    g_scc_hook.stub_bytes = s;

    if (!perfopt_stub_finalize_rx(stub_page, s)
        || !perfopt_patch_e8_call(matched_site, stub_page, g_scc_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_scc_hook.stub_page = NULL;
        g_scc_hook.stub_bytes = 0;
        return 0;
    }

    g_scc_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_overlap_scc_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_scc_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_overlap_scc_hook_set_params(int32_t max_age_frames, float max_move_dist) {
    if (max_age_frames < 1) max_age_frames = 1;
    if (max_age_frames > 60) max_age_frames = 60;
    if (max_move_dist < 0.02f) max_move_dist = 0.02f;
    if (max_move_dist > 0.25f) max_move_dist = 0.25f;
    g_scc_hook.max_age_frames = max_age_frames;
    g_scc_hook.max_dist_sq = max_move_dist * max_move_dist;
    g_scc_hook.halo_pad = max_move_dist + 0.005f;
}

PERFOPT_API int32_t perfopt_overlap_scc_hook_is_installed(void) {
    return g_scc_hook.installed;
}

PERFOPT_API int32_t perfopt_overlap_scc_hook_is_enabled(void) {
    return __atomic_load_n(&g_scc_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_overlap_scc_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site)
{
    if (out_hits != NULL) *out_hits = g_scc_hook.hits;
    if (out_misses != NULL) *out_misses = g_scc_hook.hdr.fast_counter;
    if (out_call_site != NULL) *out_call_site = g_scc_hook.call_site;
}

PERFOPT_API void perfopt_overlap_scc_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_scc_hook.installed ? (uintptr_t)g_scc_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_scc_hook.installed ? g_scc_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_overlap_scc_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_scc_hook.installed) return;
    __atomic_store_n(&g_scc_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_e8_call(g_scc_hook.call_site, g_scc_hook.orig_bytes);
    g_scc_hook.call_site = 0;
    g_scc_hook.installed = 0;
    g_scc_hook.stub_bytes = 0;
    if (g_scc_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_scc_hook.stub_page);
        g_scc_hook.stub_page = NULL;
    }
#endif
}
