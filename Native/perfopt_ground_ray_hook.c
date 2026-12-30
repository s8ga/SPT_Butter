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
 * 10B-2 + 16D + 20B: MovementContext.GroundCollisionRaycast Prologue Cache
 *
 * Patches the exact 10B non-RIP prologue of `EFT.MovementContext.GroundCollisionRaycast`
 * (`mov [rsp+8], rbx; push rdi; sub rsp, 0x70`) using `perfopt_stub_prologue_tail`.
 *
 * 20B upgrades:
 *   1. Direct `MovementContext*` access -> looks up `mc->_player` & `BotOccludedSlot.flags`.
 *      - LocalPlayer (`flags == 0`): keeps conservative `0.22m / 24f` flat tolerance.
 *      - Occluded AI: `0.75m XZ / 64f` on flat ground (`normal.y > 0.96, |dy| <= 0.04m`).
 *      - Visible non-combat >8m AI: `0.45m XZ / 48f` on flat ground.
 *      - Close/combat AI: `0.25m XZ / 24f` on flat ground.
 *      - Slopes (`normal.y <= 0.96`): ALWAYS conservative `0.03m 3D / 8f`.
 *   2. Checks a 64-slot direct-mapped per-`mc` fast cache before the 1024-slot
 *      2m world-cell spatial cache so nearby bots never evict one another.
 * ============================================================================ */

#define GROUND_RAY_MC_SLOTS             64u
#define GROUND_RAY_MC_MASK              (GROUND_RAY_MC_SLOTS - 1u)
#define GROUND_RAY_CACHE_SLOTS          1024u
#define GROUND_RAY_CACHE_MASK           (GROUND_RAY_CACHE_SLOTS - 1u)
#define GROUND_RAY_PROBE_LEN            8u

#define GROUND_RAY_PROLOGUE_LEN         10u
#define GROUND_RAY_STUB_MAX_BYTES       128u
#define GROUND_RAY_MASK_SCAN_END        172u
#define GROUND_RAY_MASK_DISP_MIN        0x40
#define GROUND_RAY_MASK_DISP_MAX        0x800
#define UNITY_RAYCAST_HIT_BYTES         48u /* sizeof(UnityEngine.RaycastHit) = 12 floats */

#define GROUND_RAY_DOWN_DIR_Y_MAX       (-0.99f)
#define GROUND_RAY_NORM_SQ_MIN          0.8f
#define GROUND_RAY_NORM_SQ_MAX          1.2f
#define GROUND_RAY_DIST_TOL             0.25f
#define GROUND_RAY_DIST_EPS             1e-3f

#define GROUND_CELL_XZ_INV_SIZE         0.5f
#define GROUND_CELL_PRIME_X             73856093LL
#define GROUND_CELL_PRIME_Y             19349663LL
#define GROUND_CELL_PRIME_Z             83492791LL

#define GROUND_LOCAL_DEFAULT_MAX_AGE    24
#define GROUND_LOCAL_DEFAULT_FLAT_XZ    0.22f
#define GROUND_LOCAL_DEFAULT_FLAT_DY    0.06f
#define GROUND_LOCAL_DEFAULT_SLOPE_DIST 0.015f
#define GROUND_LOCAL_VERY_FLAT_NY       0.98f
#define GROUND_LOCAL_FLAT_NY            0.95f
#define GROUND_LOCAL_SLOPE_MAX_AGE      8
#define GROUND_LOCAL_VERY_FLAT_MAX_AGE  48
#define GROUND_LOCAL_SEMI_FLAT_XZ       0.12f

#define GROUND_AI_FLAT_NY               0.96f
#define GROUND_AI_FLAT_DY               0.04f
#define GROUND_AI_OCCLUDED_FLAT_DY      0.12f
#define GROUND_AI_SLOPE_DIST            0.03f
#define GROUND_AI_SLOPE_MAX_AGE         8u
#define GROUND_AI_SLOPE_MIN_NY          0.50f
#define GROUND_AI_OCCLUDED_SLOPE_DIST   0.20f
#define GROUND_AI_OCCLUDED_SLOPE_AGE    16u
#define GROUND_AI_OCCLUDED_XZ           1.00f
#define GROUND_AI_OCCLUDED_AGE          96
#define GROUND_AI_FAR_NONCOMBAT_XZ      0.45f
#define GROUND_AI_FAR_NONCOMBAT_AGE     48
#define GROUND_AI_CLOSE_OR_COMBAT_XZ    0.25f
#define GROUND_AI_CLOSE_OR_COMBAT_AGE   24

static const PerfOptPatchDesc kGroundRayPatchDesc = {
    "GroundCollisionRayCache (10B-2/16D/20B)",
    "EFT.MovementContext.GroundCollisionRaycast(Ray, float, float, float, out RaycastHit)",
    "10B non-RIP prologue trampoline via perfopt_stub_prologue_tail; per-MC + cell cache + AI tier tolerances.",
    GROUND_RAY_PROLOGUE_LEN
};

typedef struct GroundRayCacheEntry {
    uint64_t cell_key;
    uint64_t stamp_us;
    float ox;
    float oy;
    float oz;
    float max_dist;
    float normal_y;
    int32_t mask;
    uint8_t valid;
    uint8_t pad[7];
    float hit_payload[12];
    uint8_t pad_end[32];
} __attribute__((aligned(64))) GroundRayCacheEntry;

typedef uint8_t (*OrigGroundCollisionFn)(
    uintptr_t mc,
    const float* ray,
    float dist,
    float extra,
    float arg5,
    float* hit_info,
    uintptr_t method_info);

typedef struct GroundRayHookState {
    PerfOptStubHeader hdr;      /* hdr.enabled mirrored, hdr.fast_counter = misses */
    uint64_t hits;
    uint64_t flat_hits;
    uint64_t ai_tier_hits;
    int32_t installed;
    int32_t tier_enabled;
    int32_t current_frame;
    int32_t max_age_frames;
    int32_t mc_player_off;
    int32_t mc_mask_off;
    float max_flat_xz_sq;
    float max_flat_dy;
    float max_slope_dist_sq;
    uint32_t stub_bytes;
    uintptr_t mc_base;
    void* stub_page;
    uint8_t orig_bytes[10];
    uint8_t pad1[6];
} GroundRayHookState;

static GroundRayHookState g_ground_hook = {
    .tier_enabled = 1,
    .max_age_frames = GROUND_LOCAL_DEFAULT_MAX_AGE,
    .max_flat_xz_sq = GROUND_LOCAL_DEFAULT_FLAT_XZ * GROUND_LOCAL_DEFAULT_FLAT_XZ,
    .max_flat_dy = GROUND_LOCAL_DEFAULT_FLAT_DY,
    .max_slope_dist_sq = GROUND_LOCAL_DEFAULT_SLOPE_DIST * GROUND_LOCAL_DEFAULT_SLOPE_DIST
};

static GroundRayCacheEntry g_ground_mc_cache[GROUND_RAY_MC_SLOTS];
static GroundRayCacheEntry g_ground_cache[GROUND_RAY_CACHE_SLOTS];

PERFOPT_API void perfopt_ground_ray_cache_reset(void) {
    memset(g_ground_mc_cache, 0, sizeof(g_ground_mc_cache));
    memset(g_ground_cache, 0, sizeof(g_ground_cache));
}

PERFOPT_API void perfopt_ground_ray_set_frame(int32_t frame) {
    __atomic_store_n(&g_ground_hook.current_frame, frame, __ATOMIC_RELAXED);
}

static inline uint64_t make_world_cell_key(float ox, float oy, float oz, int32_t mask) {
    const int64_t gx = (int64_t)(int32_t)floorf(ox * GROUND_CELL_XZ_INV_SIZE);
    const int64_t gy = (int64_t)(int32_t)floorf(oy);
    const int64_t gz = (int64_t)(int32_t)floorf(oz * GROUND_CELL_XZ_INV_SIZE);
    uint64_t h = (uint64_t)(gx * GROUND_CELL_PRIME_X)
        ^ (uint64_t)(gy * GROUND_CELL_PRIME_Y)
        ^ (uint64_t)(gz * GROUND_CELL_PRIME_Z)
        ^ ((uint64_t)(uint32_t)mask * PERFOPT_CACHE_HASH_MULT);
    return (h == 0u) ? 1u : h;
}

static inline void compute_ai_tier_limits(
    uint8_t flags,
    float* out_flat_xz_sq,
    int32_t* out_flat_age)
{
    if ((flags & BOT_LATE_FLAG_OCCLUDED) != 0) {
        *out_flat_xz_sq = GROUND_AI_OCCLUDED_XZ * GROUND_AI_OCCLUDED_XZ;
        *out_flat_age = GROUND_AI_OCCLUDED_AGE;
    } else if ((flags & BOT_LATE_FLAG_DIST_GT_8M) != 0 && (flags & BOT_LATE_FLAG_COMBAT) == 0) {
        *out_flat_xz_sq = GROUND_AI_FAR_NONCOMBAT_XZ * GROUND_AI_FAR_NONCOMBAT_XZ;
        *out_flat_age = GROUND_AI_FAR_NONCOMBAT_AGE;
    } else {
        *out_flat_xz_sq = GROUND_AI_CLOSE_OR_COMBAT_XZ * GROUND_AI_CLOSE_OR_COMBAT_XZ;
        *out_flat_age = GROUND_AI_CLOSE_OR_COMBAT_AGE;
    }
}

static inline int try_reuse_ground_entry(
    const GroundRayCacheEntry* e,
    uint64_t expected_key,
    int32_t layer_mask,
    const float* ray,
    float max_dist,
    uint64_t now_us,
    int use_ai_tier,
    int is_occluded,
    float ai_flat_xz_sq,
    int32_t ai_flat_age,
    float* hit_info)
{
    if (e->valid == 0 || e->cell_key != expected_key || e->mask != layer_mask || now_us < e->stamp_us) {
        return 0;
    }
    const uint64_t age_us = now_us - e->stamp_us;
    if (max_dist > e->max_dist + GROUND_RAY_DIST_EPS || fabsf(max_dist - e->max_dist) > GROUND_RAY_DIST_TOL) {
        return 0;
    }

    const float ddx = ray[0] - e->ox;
    const float ddy = ray[1] - e->oy;
    const float ddz = ray[2] - e->oz;
    const float xz_sq = ddx * ddx + ddz * ddz;

    if (use_ai_tier) {
        if (e->normal_y > GROUND_AI_FLAT_NY) {
            const float allowed_dy = is_occluded ? GROUND_AI_OCCLUDED_FLAT_DY : GROUND_AI_FLAT_DY;
            if (age_us <= (uint64_t)ai_flat_age * PERFOPT_FRAME_REF_US && xz_sq <= ai_flat_xz_sq && fabsf(ddy) <= allowed_dy) {
                const float new_dist = ray[1] - e->hit_payload[1];
                if (new_dist >= 0.0f && new_dist <= max_dist) {
                    memcpy(hit_info, e->hit_payload, UNITY_RAYCAST_HIT_BYTES);
                    hit_info[0] = ray[0];
                    hit_info[2] = ray[2];
                    hit_info[7] = new_dist;
                    ++g_ground_hook.hits;
                    ++g_ground_hook.flat_hits;
                    ++g_ground_hook.ai_tier_hits;
                    return 1;
                }
            }
        } else {
            const float dist_sq = xz_sq + ddy * ddy;
            if (is_occluded && e->normal_y >= GROUND_AI_SLOPE_MIN_NY) {
                if (age_us <= (uint64_t)GROUND_AI_OCCLUDED_SLOPE_AGE * PERFOPT_FRAME_REF_US
                    && dist_sq <= (GROUND_AI_OCCLUDED_SLOPE_DIST * GROUND_AI_OCCLUDED_SLOPE_DIST))
                {
                    const float nx = e->hit_payload[3];
                    const float ny = e->hit_payload[4];
                    const float nz = e->hit_payload[5];
                    const float y_new = e->hit_payload[1] - (nx * ddx + nz * ddz) / ny;
                    const float new_dist = ray[1] - y_new;
                    if (new_dist >= 0.0f && new_dist <= max_dist) {
                        memcpy(hit_info, e->hit_payload, UNITY_RAYCAST_HIT_BYTES);
                        hit_info[0] = ray[0];
                        hit_info[1] = y_new;
                        hit_info[2] = ray[2];
                        hit_info[7] = new_dist;
                        ++g_ground_hook.hits;
                        ++g_ground_hook.ai_tier_hits;
                        return 1;
                    }
                }
            } else if (age_us <= (uint64_t)GROUND_AI_SLOPE_MAX_AGE * PERFOPT_FRAME_REF_US
                && dist_sq <= (GROUND_AI_SLOPE_DIST * GROUND_AI_SLOPE_DIST))
            {
                memcpy(hit_info, e->hit_payload, UNITY_RAYCAST_HIT_BYTES);
                ++g_ground_hook.hits;
                ++g_ground_hook.ai_tier_hits;
                return 1;
            }
        }
        return 0;
    }

    const int32_t eff_max_age = (e->normal_y >= GROUND_LOCAL_VERY_FLAT_NY)
        ? ((g_ground_hook.max_age_frames * 2 > GROUND_LOCAL_VERY_FLAT_MAX_AGE) ? GROUND_LOCAL_VERY_FLAT_MAX_AGE : (g_ground_hook.max_age_frames * 2))
        : ((e->normal_y >= GROUND_LOCAL_FLAT_NY)
            ? g_ground_hook.max_age_frames
            : ((g_ground_hook.max_age_frames > GROUND_LOCAL_SLOPE_MAX_AGE) ? GROUND_LOCAL_SLOPE_MAX_AGE : g_ground_hook.max_age_frames));
    if (age_us > (uint64_t)eff_max_age * PERFOPT_FRAME_REF_US) {
        return 0;
    }

    if (e->normal_y >= GROUND_LOCAL_FLAT_NY) {
        const float allowed_xz_sq = (e->normal_y >= GROUND_LOCAL_VERY_FLAT_NY)
            ? g_ground_hook.max_flat_xz_sq
            : ((g_ground_hook.max_flat_xz_sq > GROUND_LOCAL_SEMI_FLAT_XZ * GROUND_LOCAL_SEMI_FLAT_XZ)
                ? (GROUND_LOCAL_SEMI_FLAT_XZ * GROUND_LOCAL_SEMI_FLAT_XZ)
                : g_ground_hook.max_flat_xz_sq);
        if (xz_sq <= allowed_xz_sq && fabsf(ddy) <= g_ground_hook.max_flat_dy) {
            const float new_dist = ray[1] - e->hit_payload[1];
            if (new_dist >= 0.0f && new_dist <= max_dist) {
                memcpy(hit_info, e->hit_payload, UNITY_RAYCAST_HIT_BYTES);
                hit_info[0] = ray[0];
                hit_info[2] = ray[2];
                hit_info[7] = new_dist;
                ++g_ground_hook.hits;
                ++g_ground_hook.flat_hits;
                return 1;
            }
        }
    } else {
        const float dist_sq = xz_sq + ddy * ddy;
        if (dist_sq <= g_ground_hook.max_slope_dist_sq) {
            memcpy(hit_info, e->hit_payload, UNITY_RAYCAST_HIT_BYTES);
            ++g_ground_hook.hits;
            return 1;
        }
    }

    return 0;
}

static inline void ground_shadow_sample(
    OrigGroundCollisionFn orig,
    uintptr_t mc,
    const float* ray,
    float dist,
    float extra,
    float arg5,
    float* cached_hit,
    uintptr_t method_info)
{
    if (__builtin_expect(perfopt_shadow_should_sample(), 0)) {
        float live_hit[12];
        memset(live_hit, 0, sizeof(live_hit));
        const uint8_t live_res = orig(mc, ray, dist, extra, arg5, live_hit, method_info);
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

static uint8_t ground_ray_dispatch(
    uintptr_t mc,
    const float* ray,
    float dist,
    float extra,
    float arg5,
    float* hit_info,
    uintptr_t method_info)
{
    OrigGroundCollisionFn orig = (OrigGroundCollisionFn)g_ground_hook.hdr.orig_target;
    const float max_dist = dist + extra;
    const int can_cache = (mc != 0 && ray != NULL && hit_info != NULL
        && ray[4] < GROUND_RAY_DOWN_DIR_Y_MAX && max_dist > 0.0f && g_ground_hook.mc_mask_off > 0);

    int32_t layer_mask = 0;
    uint64_t key = 0;
    uint32_t start = 0;
    uint32_t mc_idx = 0;
    uint64_t now_us = 0;
    int use_ai_tier = 0;
    int is_occluded = 0;
    float ai_flat_xz_sq = GROUND_AI_CLOSE_OR_COMBAT_XZ * GROUND_AI_CLOSE_OR_COMBAT_XZ;
    int32_t ai_flat_age = GROUND_AI_CLOSE_OR_COMBAT_AGE;

    if (can_cache) {
        layer_mask = *(const int32_t*)(mc + (uintptr_t)g_ground_hook.mc_mask_off);
        const int32_t frame = __atomic_load_n(&g_ground_hook.current_frame, __ATOMIC_RELAXED);
        now_us = perfopt_effective_clock_us(frame);

        if (__atomic_load_n(&g_ground_hook.tier_enabled, __ATOMIC_RELAXED) != 0
            && g_ground_hook.mc_player_off > 0)
        {
            const uintptr_t player = *(const uintptr_t*)(mc + (uintptr_t)g_ground_hook.mc_player_off);
            const uint8_t flags = (player != 0) ? perfopt_bot_late_lookup_flags(player) : 0u;
            if ((flags & BOT_LATE_FLAG_AI) != 0) {
                use_ai_tier = 1;
                is_occluded = ((flags & BOT_LATE_FLAG_OCCLUDED) != 0) ? 1 : 0;
                compute_ai_tier_limits(flags, &ai_flat_xz_sq, &ai_flat_age);
            }
        }

        /* 1) Check 64-slot direct-mapped per-MovementContext cache first */
        mc_idx = perfopt_hash_key_u64((uint64_t)mc, GROUND_RAY_MC_MASK);
        if (try_reuse_ground_entry(
                &g_ground_mc_cache[mc_idx], (uint64_t)mc, layer_mask,
                ray, max_dist, now_us, use_ai_tier, is_occluded, ai_flat_xz_sq, ai_flat_age, hit_info))
        {
            ground_shadow_sample(orig, mc, ray, dist, extra, arg5, hit_info, method_info);
            return 1u;
        }

        /* 2) Fall back to 1024-slot 2m spatial grid cache */
        key = make_world_cell_key(ray[0], ray[1], ray[2], layer_mask);
        start = perfopt_hash_key_u64(key, GROUND_RAY_CACHE_MASK);
        for (uint32_t p = 0; p < GROUND_RAY_PROBE_LEN; ++p) {
            if (try_reuse_ground_entry(
                    &g_ground_cache[(start + p) & GROUND_RAY_CACHE_MASK], key, layer_mask,
                    ray, max_dist, now_us, use_ai_tier, is_occluded, ai_flat_xz_sq, ai_flat_age, hit_info))
            {
                ground_shadow_sample(orig, mc, ray, dist, extra, arg5, hit_info, method_info);
                return 1u;
            }
        }
    }

    const uint8_t res = orig(mc, ray, dist, extra, arg5, hit_info, method_info);
    ++g_ground_hook.hdr.fast_counter;

    if (can_cache && res != 0) {
        const float norm_sq = hit_info[3] * hit_info[3] + hit_info[4] * hit_info[4] + hit_info[5] * hit_info[5];
        if (norm_sq >= GROUND_RAY_NORM_SQ_MIN && norm_sq <= GROUND_RAY_NORM_SQ_MAX) {
            GroundRayCacheEntry* mc_slot = &g_ground_mc_cache[mc_idx];
            mc_slot->cell_key = (uint64_t)mc;
            mc_slot->stamp_us = now_us;
            mc_slot->ox = ray[0];
            mc_slot->oy = ray[1];
            mc_slot->oz = ray[2];
            mc_slot->max_dist = max_dist;
            mc_slot->normal_y = hit_info[4];
            mc_slot->mask = layer_mask;
            mc_slot->valid = 1u;
            memcpy(mc_slot->hit_payload, hit_info, UNITY_RAYCAST_HIT_BYTES);

            GroundRayCacheEntry* target = NULL;
            GroundRayCacheEntry* empty_slot = NULL;
            GroundRayCacheEntry* oldest_slot = NULL;
            const float replace_sq = use_ai_tier ? ai_flat_xz_sq : g_ground_hook.max_flat_xz_sq;

            for (uint32_t p = 0; p < GROUND_RAY_PROBE_LEN; ++p) {
                GroundRayCacheEntry* cand = &g_ground_cache[(start + p) & GROUND_RAY_CACHE_MASK];
                if (cand->valid == 0) {
                    if (empty_slot == NULL) empty_slot = cand;
                    continue;
                }
                if (cand->cell_key == key && cand->mask == layer_mask) {
                    const float ddx = ray[0] - cand->ox;
                    const float ddy = ray[1] - cand->oy;
                    const float ddz = ray[2] - cand->oz;
                    if ((ddx * ddx + ddy * ddy + ddz * ddz) <= replace_sq) {
                        target = cand;
                        break;
                    }
                }
                if (oldest_slot == NULL || cand->stamp_us < oldest_slot->stamp_us) {
                    oldest_slot = cand;
                }
            }

            if (target == NULL) {
                target = (empty_slot != NULL) ? empty_slot : oldest_slot;
            }
            target->cell_key = key;
            target->stamp_us = now_us;
            target->ox = ray[0];
            target->oy = ray[1];
            target->oz = ray[2];
            target->max_dist = max_dist;
            target->normal_y = hit_info[4];
            target->mask = layer_mask;
            target->valid = 1u;
            memcpy(target->hit_payload, hit_info, UNITY_RAYCAST_HIT_BYTES);
        }
    }

    return res;
}

PERFOPT_API int32_t perfopt_install_ground_ray_hook(
    uintptr_t fn_addr,
    int32_t mc_player_off,
    uintptr_t* out_site)
{
    if (out_site != NULL) *out_site = 0;
#ifndef _WIN32
    (void)fn_addr; (void)mc_player_off;
    return 0;
#else
    (void)kGroundRayPatchDesc;
    if (fn_addr == 0 || mc_player_off <= 0) {
        return 0;
    }

    if (g_ground_hook.installed) {
        if (g_ground_hook.mc_base == fn_addr) {
            if (out_site != NULL) *out_site = fn_addr;
            return 1;
        }
        perfopt_ground_ray_hook_uninstall();
    }

    static const uint8_t kGrPrologue[GROUND_RAY_PROLOGUE_LEN] = {
        0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,  /* mov [rsp+8], rbx */
        0x57u,                              /* push rdi */
        0x48u, 0x83u, 0xECu, 0x70u          /* sub rsp, 0x70 */
    };
    const uint8_t* fn_bytes = (const uint8_t*)fn_addr;
    if (memcmp(fn_bytes, kGrPrologue, GROUND_RAY_PROLOGUE_LEN) != 0) {
        return 0;
    }

    /* Decode `mov ebx, dword [rbx + disp32]` (8B 9B <disp32>) uniquely within GroundCollisionRaycast */
    int32_t decoded_mask_off = 0;
    int mask_hits = 0;
    for (uint32_t i = GROUND_RAY_PROLOGUE_LEN; i + 6u <= GROUND_RAY_MASK_SCAN_END; ++i) {
        if (fn_bytes[i] == 0x8Bu && fn_bytes[i + 1u] == 0x9Bu) {
            int32_t disp = 0;
            memcpy(&disp, fn_bytes + i + 2u, 4u);
            if (disp >= GROUND_RAY_MASK_DISP_MIN && disp <= GROUND_RAY_MASK_DISP_MAX) {
                decoded_mask_off = disp;
                ++mask_hits;
            }
        }
    }
    if (mask_hits != 1 || decoded_mask_off <= 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(fn_addr + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        GROUND_RAY_STUB_MAX_BYTES,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_ground_hook.hdr);
    if (s == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t t = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        GROUND_RAY_STUB_MAX_BYTES,
        fn_bytes,
        GROUND_RAY_PROLOGUE_LEN,
        fn_addr + GROUND_RAY_PROLOGUE_LEN);
    if (t == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_ground_hook.hdr, 0, sizeof(g_ground_hook.hdr));
    g_ground_hook.hdr.enabled = 1;
    g_ground_hook.hdr.dispatch_fn = (uintptr_t)&ground_ray_dispatch;
    g_ground_hook.hdr.orig_target = (uintptr_t)stub_page + tramp_off;

    g_ground_hook.hits = 0;
    g_ground_hook.flat_hits = 0;
    g_ground_hook.ai_tier_hits = 0;
    g_ground_hook.mc_player_off = mc_player_off;
    g_ground_hook.mc_mask_off = decoded_mask_off;
    g_ground_hook.mc_base = fn_addr;
    g_ground_hook.stub_page = stub_page;
    g_ground_hook.stub_bytes = tramp_off + t;
    perfopt_ground_ray_cache_reset();

    if (!perfopt_stub_finalize_rx(stub_page, g_ground_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(fn_addr, stub_page, GROUND_RAY_PROLOGUE_LEN, g_ground_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_ground_hook.stub_page = NULL;
        g_ground_hook.stub_bytes = 0;
        return 0;
    }

    g_ground_hook.installed = 1;
    if (out_site != NULL) *out_site = fn_addr;
    return 1;
#endif
}

PERFOPT_API void perfopt_ground_ray_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_ground_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_ground_ray_hook_set_params(int32_t max_age_frames, float flat_max_xz_dist) {
    if (max_age_frames < 1) max_age_frames = 1;
    if (max_age_frames > 60) max_age_frames = 60;
    if (flat_max_xz_dist < 0.015f) flat_max_xz_dist = 0.015f;
    if (flat_max_xz_dist > 0.25f) flat_max_xz_dist = 0.25f;
    g_ground_hook.max_age_frames = max_age_frames;
    g_ground_hook.max_flat_xz_sq = flat_max_xz_dist * flat_max_xz_dist;
}

PERFOPT_API void perfopt_set_ground_ray_tier_enabled(int32_t enabled) {
    __atomic_store_n(&g_ground_hook.tier_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_get_ground_ray_tier_enabled(void) {
    return __atomic_load_n(&g_ground_hook.tier_enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_get_ground_ray_tier_hits(uint64_t* out_ai_tier_hits) {
    if (out_ai_tier_hits != NULL) *out_ai_tier_hits = g_ground_hook.ai_tier_hits;
}

PERFOPT_API int32_t perfopt_ground_ray_hook_is_installed(void) {
    return g_ground_hook.installed;
}

PERFOPT_API int32_t perfopt_ground_ray_hook_is_enabled(void) {
    return __atomic_load_n(&g_ground_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_ground_ray_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_flat_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site)
{
    if (out_hits != NULL) *out_hits = g_ground_hook.hits;
    if (out_flat_hits != NULL) *out_flat_hits = g_ground_hook.flat_hits;
    if (out_misses != NULL) *out_misses = g_ground_hook.hdr.fast_counter;
    if (out_call_site != NULL) *out_call_site = g_ground_hook.mc_base;
}

PERFOPT_API void perfopt_ground_ray_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ground_hook.installed ? (uintptr_t)g_ground_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ground_hook.installed ? g_ground_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_ground_ray_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_ground_hook.installed || g_ground_hook.mc_base == 0) {
        return;
    }
    __atomic_store_n(&g_ground_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_ground_hook.mc_base, g_ground_hook.orig_bytes, GROUND_RAY_PROLOGUE_LEN);
    g_ground_hook.mc_base = 0;
    g_ground_hook.installed = 0;
    g_ground_hook.stub_bytes = 0;
    if (g_ground_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_ground_hook.stub_page);
        g_ground_hook.stub_page = NULL;
    }
    perfopt_ground_ray_cache_reset();
#endif
}
