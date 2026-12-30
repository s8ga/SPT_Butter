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

/* ============================================================================
 * 9A + 16D: BotMover.CastFromPos -> PhysicsExtensions.Raycast Native Cache
 *
 * Patches the unique E8 call to `PhysicsExtensions.Raycast` (followed by
 * `test al, al`) using `perfopt_stub_bot_ray` + `perfopt_stub_patch_this_reg`.
 * ============================================================================ */

static const PerfOptPatchDesc kBotRayPatchDesc = {
    "BotCastNativeOpt (9A/16D)",
    "EFT.BotMover.CastFromPos -> PhysicsExtensions.Raycast",
    "5-arg E8 intercept via perfopt_stub_bot_ray appending this_ptr as arg6; 512-slot ground cache.",
    5u
};

#define BOT_RAY_CACHE_SLOTS 512u
#define BOT_RAY_CACHE_MASK  (BOT_RAY_CACHE_SLOTS - 1u)
#define BOT_RAY_PROBE_LEN   4u
#define BOT_RAY_FLAT_MIN_NY 0.96f
#define BOT_RAY_SLOPE_MIN_NY 0.50f
#define BOT_RAY_SLOPE_MAX_DIST 0.22f
#define BOT_RAY_SLOPE_MAX_AGE  16u
#define BOT_RAY_FLAT_CAP_AGE   64
#define BOT_RAY_FLAT_DY        0.025f
#define BOT_RAY_DEFAULT_XZ     0.25f

typedef struct BotCastRayCacheEntry {
    uint64_t key;
    uint64_t stamp_us;
    float ox;
    float oy;
    float oz;
    float ground_y;
    float normal_x;
    float normal_y;
    float normal_z;
    float max_dist;
    uint8_t valid;
    uint8_t pad[15];
} __attribute__((aligned(64))) BotCastRayCacheEntry;

typedef uint8_t (*OrigPhysicsRaycastFn)(
    const float* ray,
    float* hit_info,
    float max_dist,
    int32_t layer_mask,
    uintptr_t method_info);

typedef struct BotCastRayHookState {
    PerfOptStubHeader hdr;      /* dispatch=bot_cast_ray_dispatch, orig_target=expected_raycast_target, fast_counter=misses */
    uint64_t hits;
    int32_t installed;
    int32_t current_frame;
    int32_t max_age_frames;
    float max_xz_sq;
    float max_dy;
    uint32_t stub_bytes;
    uintptr_t cast_base;
    uintptr_t call_site;
    void* stub_page;
    uint8_t orig_bytes[5];
    uint8_t pad1[3];
} BotCastRayHookState;

static BotCastRayHookState g_bot_ray_hook = {
    .max_age_frames = 24,
    .max_xz_sq = BOT_RAY_DEFAULT_XZ * BOT_RAY_DEFAULT_XZ,
    .max_dy = BOT_RAY_FLAT_DY
};

static BotCastRayCacheEntry g_bot_ray_cache[BOT_RAY_CACHE_SLOTS];

PERFOPT_API void perfopt_bot_ray_cache_reset(void) {
    memset(g_bot_ray_cache, 0, sizeof(g_bot_ray_cache));
}

PERFOPT_API void perfopt_bot_ray_set_frame(int32_t frame) {
    __atomic_store_n(&g_bot_ray_hook.current_frame, frame, __ATOMIC_RELAXED);
}

static inline void bot_ray_shadow_sample(
    OrigPhysicsRaycastFn orig,
    const float* ray,
    float* cached_hit,
    float max_dist,
    int32_t layer_mask,
    uintptr_t method_info)
{
    if (__builtin_expect(perfopt_shadow_should_sample(), 0)) {
        float live_hit[12];
        memset(live_hit, 0, sizeof(live_hit));
        const uint8_t live_res = orig(ray, live_hit, max_dist, layer_mask, method_info);
        const int bool_mm = (live_res == 0u) ? 1 : 0;
        float err_mm = 0.0f;
        if (!bool_mm) {
            const float ex = cached_hit[0] - live_hit[0];
            const float ey = cached_hit[1] - live_hit[1];
            const float ez = cached_hit[2] - live_hit[2];
            err_mm = sqrtf(ex * ex + ey * ey + ez * ez) * 1000.0f;
        }
        perfopt_shadow_record_ray(bool_mm, err_mm);
    }
}

static uint8_t bot_cast_ray_dispatch(
    const float* ray,
    float* hit_info,
    float max_dist,
    int32_t layer_mask,
    uintptr_t method_info,
    uintptr_t this_ptr)
{
    OrigPhysicsRaycastFn orig = (OrigPhysicsRaycastFn)g_bot_ray_hook.hdr.orig_target;
    uint64_t key = 0;
    uint32_t slot = 0;
    uint64_t now_us = 0;
    const int can_cache = (ray != NULL && hit_info != NULL && this_ptr != 0 && ray[4] < -0.99f);

    if (can_cache) {
        key = (uint64_t)this_ptr ^ ((uint64_t)(uint32_t)layer_mask * PERFOPT_CACHE_HASH_MULT);
        if (key == 0) key = 1u;
        slot = perfopt_hash_key_u64(key, BOT_RAY_CACHE_MASK);
        const int32_t frame = __atomic_load_n(&g_bot_ray_hook.current_frame, __ATOMIC_RELAXED);
        now_us = perfopt_effective_clock_us(frame);

        for (uint32_t p = 0; p < BOT_RAY_PROBE_LEN; ++p) {
            const BotCastRayCacheEntry* entry = &g_bot_ray_cache[(slot + p) & BOT_RAY_CACHE_MASK];
            if (entry->valid == 0 || entry->key != key || now_us < entry->stamp_us) {
                continue;
            }
            if (fabsf(max_dist - entry->max_dist) >= 1e-4f) {
                break;
            }
            const uint64_t age_us = now_us - entry->stamp_us;
            const float ddx = ray[0] - entry->ox;
            const float ddy = ray[1] - entry->oy;
            const float ddz = ray[2] - entry->oz;
            const float xz_sq = ddx * ddx + ddz * ddz;

            if (entry->normal_y >= BOT_RAY_FLAT_MIN_NY) {
                const int32_t double_age = g_bot_ray_hook.max_age_frames * 2;
                const int32_t eff_max_age = (double_age > BOT_RAY_FLAT_CAP_AGE) ? BOT_RAY_FLAT_CAP_AGE : double_age;
                if (age_us <= (uint64_t)eff_max_age * PERFOPT_FRAME_REF_US && xz_sq <= g_bot_ray_hook.max_xz_sq && fabsf(ddy) <= BOT_RAY_FLAT_DY) {
                    const float new_dist = ray[1] - entry->ground_y;
                    if (new_dist >= 0.0f && new_dist <= max_dist) {
                        memset(hit_info, 0, 48u);
                        hit_info[0] = ray[0];
                        hit_info[1] = entry->ground_y;
                        hit_info[2] = ray[2];
                        hit_info[3] = entry->normal_x;
                        hit_info[4] = entry->normal_y;
                        hit_info[5] = entry->normal_z;
                        hit_info[7] = new_dist;
                        ++g_bot_ray_hook.hits;
                        bot_ray_shadow_sample(orig, ray, hit_info, max_dist, layer_mask, method_info);
                        return 1u;
                    }
                }
            } else if (entry->normal_y >= BOT_RAY_SLOPE_MIN_NY) {
                const float dist_sq = xz_sq + ddy * ddy;
                if (age_us <= (uint64_t)BOT_RAY_SLOPE_MAX_AGE * PERFOPT_FRAME_REF_US
                    && dist_sq <= (BOT_RAY_SLOPE_MAX_DIST * BOT_RAY_SLOPE_MAX_DIST))
                {
                    const float y_new = entry->ground_y - (entry->normal_x * ddx + entry->normal_z * ddz) / entry->normal_y;
                    const float new_dist = ray[1] - y_new;
                    if (new_dist >= 0.0f && new_dist <= max_dist) {
                        memset(hit_info, 0, 48u);
                        hit_info[0] = ray[0];
                        hit_info[1] = y_new;
                        hit_info[2] = ray[2];
                        hit_info[3] = entry->normal_x;
                        hit_info[4] = entry->normal_y;
                        hit_info[5] = entry->normal_z;
                        hit_info[7] = new_dist;
                        ++g_bot_ray_hook.hits;
                        bot_ray_shadow_sample(orig, ray, hit_info, max_dist, layer_mask, method_info);
                        return 1u;
                    }
                }
            }
            break;
        }
    }

    uint8_t res = orig(ray, hit_info, max_dist, layer_mask, method_info);
    ++g_bot_ray_hook.hdr.fast_counter;

    if (can_cache) {
        BotCastRayCacheEntry* dst = NULL;
        BotCastRayCacheEntry* empty_slot = NULL;
        BotCastRayCacheEntry* oldest_slot = NULL;

        for (uint32_t p = 0; p < BOT_RAY_PROBE_LEN; ++p) {
            BotCastRayCacheEntry* cand = &g_bot_ray_cache[(slot + p) & BOT_RAY_CACHE_MASK];
            if (cand->valid != 0 && cand->key == key) {
                dst = cand;
                break;
            }
            if (cand->valid == 0) {
                if (empty_slot == NULL) empty_slot = cand;
            } else if (oldest_slot == NULL || cand->stamp_us < oldest_slot->stamp_us) {
                oldest_slot = cand;
            }
        }
        if (dst == NULL) {
            dst = (empty_slot != NULL) ? empty_slot : oldest_slot;
        }
        if (res != 0) {
            dst->key = key;
            dst->stamp_us = now_us;
            dst->ox = ray[0];
            dst->oy = ray[1];
            dst->oz = ray[2];
            dst->ground_y = hit_info[1];
            dst->normal_x = hit_info[3];
            dst->normal_y = hit_info[4];
            dst->normal_z = hit_info[5];
            dst->max_dist = max_dist;
            dst->valid = 1u;
        } else {
            dst->key = 0;
            dst->valid = 0u;
        }
    }

    return res;
}

PERFOPT_API int32_t perfopt_bot_ray_hook_install(
    uintptr_t cast_base_addr,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    uintptr_t expected_raycast_target)
{
#ifndef _WIN32
    (void)cast_base_addr;
    (void)scan_start_off;
    (void)scan_end_off;
    (void)expected_raycast_target;
    return 0;
#else
    (void)kBotRayPatchDesc;
    if (cast_base_addr == 0 || scan_end_off < scan_start_off || expected_raycast_target == 0) {
        return 0;
    }

    if (g_bot_ray_hook.installed) {
        if (g_bot_ray_hook.cast_base == cast_base_addr) {
            return 1;
        }
        perfopt_bot_ray_hook_uninstall();
    }

    const int this_reg = perfopt_detect_this_reg_from_prologue((const uint8_t*)cast_base_addr, 0x48u);
    if (this_reg < 0) {
        return 0;
    }

    uintptr_t matched_site = 0;
    int match_count = 0;
    for (uint32_t off = scan_start_off; off <= scan_end_off; ++off) {
        const uint8_t* p = (const uint8_t*)(cast_base_addr + (uintptr_t)off);
        if (p[0] != 0xE8u) {
            continue;
        }
        int32_t rel = 0;
        memcpy(&rel, p + 1u, sizeof(int32_t));
        const uintptr_t next_cand = (uintptr_t)(p + 5u);
        const uintptr_t target = (uintptr_t)((intptr_t)next_cand + (intptr_t)rel);
        if (target == expected_raycast_target && p[5] == 0x84u && p[6] == 0xC0u) {
            matched_site = (uintptr_t)p;
            ++match_count;
        }
    }

    if (match_count != 1 || matched_site == 0) {
        return 0;
    }

    const uintptr_t next_ip = matched_site + 5u;
    void* stub_page = perfopt_alloc_near_executable_page(next_ip);
    if (stub_page == NULL) {
        return 0;
    }

    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        256u,
        perfopt_stub_bot_ray_start,
        perfopt_stub_bot_ray_end,
        (uint64_t)(uintptr_t)&g_bot_ray_hook.hdr);
    if (s == 0 || !perfopt_stub_patch_this_reg((uint8_t*)stub_page, s, 0u, this_reg)) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_bot_ray_hook.hdr, 0, sizeof(g_bot_ray_hook.hdr));
    g_bot_ray_hook.hdr.enabled = 1;
    g_bot_ray_hook.hdr.dispatch_fn = (uintptr_t)&bot_cast_ray_dispatch;
    g_bot_ray_hook.hdr.orig_target = expected_raycast_target;

    g_bot_ray_hook.hits = 0;
    g_bot_ray_hook.cast_base = cast_base_addr;
    g_bot_ray_hook.call_site = matched_site;
    g_bot_ray_hook.stub_page = stub_page;
    g_bot_ray_hook.stub_bytes = s;
    perfopt_bot_ray_cache_reset();

    perfopt_stub_register_unwind(
        stub_page,
        0u,
        PERFOPT_UNWIND_BOT_RAY_SUB_OFF,
        PERFOPT_UNWIND_BOT_RAY_END_OFF,
        PERFOPT_UNWIND_BOT_RAY_ALLOC);
    if (!perfopt_stub_finalize_rx(stub_page, s)
        || !perfopt_patch_e8_call(matched_site, stub_page, g_bot_ray_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_bot_ray_hook.stub_page = NULL;
        g_bot_ray_hook.stub_bytes = 0;
        return 0;
    }

    g_bot_ray_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_bot_ray_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_bot_ray_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_bot_ray_hook_set_params(int32_t max_age_frames, float max_xz_dist) {
    if (max_age_frames < 1) max_age_frames = 1;
    if (max_age_frames > 60) max_age_frames = 60;
    if (max_xz_dist < 0.05f) max_xz_dist = 0.05f;
    if (max_xz_dist > 0.80f) max_xz_dist = 0.80f;
    g_bot_ray_hook.max_age_frames = max_age_frames;
    g_bot_ray_hook.max_xz_sq = max_xz_dist * max_xz_dist;
}

PERFOPT_API int32_t perfopt_bot_ray_hook_is_installed(void) {
    return g_bot_ray_hook.installed;
}

PERFOPT_API int32_t perfopt_bot_ray_hook_is_enabled(void) {
    return __atomic_load_n(&g_bot_ray_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_bot_ray_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site)
{
    if (out_hits != NULL) *out_hits = g_bot_ray_hook.hits;
    if (out_misses != NULL) *out_misses = g_bot_ray_hook.hdr.fast_counter;
    if (out_call_site != NULL) *out_call_site = g_bot_ray_hook.call_site;
}

PERFOPT_API void perfopt_bot_ray_hook_get_cave(
    uintptr_t* out_stub_addr,
    uint32_t* out_stub_bytes)
{
    if (out_stub_addr != NULL) *out_stub_addr = g_bot_ray_hook.installed ? (uintptr_t)g_bot_ray_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_bot_ray_hook.installed ? g_bot_ray_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_bot_ray_hook_reset_stats(void) {
    g_bot_ray_hook.hits = 0;
    g_bot_ray_hook.hdr.fast_counter = 0;
    perfopt_bot_ray_cache_reset();
}

PERFOPT_API void perfopt_bot_ray_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_bot_ray_hook.installed || g_bot_ray_hook.call_site == 0) {
        return;
    }
    __atomic_store_n(&g_bot_ray_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_e8_call(g_bot_ray_hook.call_site, g_bot_ray_hook.orig_bytes);

    g_bot_ray_hook.installed = 0;
    g_bot_ray_hook.stub_bytes = 0;
    if (g_bot_ray_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_bot_ray_hook.stub_page);
        g_bot_ray_hook.stub_page = NULL;
    }
    perfopt_bot_ray_cache_reset();
#endif
}
