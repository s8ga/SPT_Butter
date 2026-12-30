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
 * 16A: FirearmController.OverlapLn Native Spatial+Direction Cache
 *
 * Patches the exact 14B non-RIP prologue of `FirearmController.OverlapLn`
 * using `perfopt_stub_prologue_tail` -> `ovln_dispatch` + `orig_trampoline`.
 * ============================================================================ */

static const PerfOptPatchDesc kOvlnPatchDesc = {
    "OverlapLnNativeOpt (16A)",
    "EFT.Player+FirearmController.OverlapLn",
    "14B non-RIP prologue trampoline via perfopt_stub_prologue_tail; local clear-only <=3f / AI <=12f.",
    14u
};

#define OVLN_CACHE_SLOTS          256u
#define OVLN_CACHE_MASK           (OVLN_CACHE_SLOTS - 1u)
#define OVLN_PROBE_LEN            4u

#define OVLN_LOCAL_MAX_DIST_SQ    (0.015f * 0.015f)
#define OVLN_LOCAL_MIN_DOT        0.9996f
#define OVLN_BOT_MAX_DIST_SQ      (0.16f * 0.16f)
#define OVLN_BOT_MIN_DOT          0.985f

typedef struct PerfOptVec3 {
    float x;
    float y;
    float z;
} PerfOptVec3;

typedef struct PerfOptNullableVec3 {
    uint8_t has_value;
    uint8_t pad[3];
    float x;
    float y;
    float z;
} PerfOptNullableVec3;

typedef float (*OrigOverlapLnFn)(
    uintptr_t fc,
    const PerfOptVec3* point,
    float length,
    uint8_t* out_is_player,
    const PerfOptNullableVec3* custom_dir,
    uintptr_t method_info);

typedef PerfOptVec3* (*TransformGetUpFn)(
    PerfOptVec3* out_vec,
    uintptr_t transform,
    uintptr_t method_info);

typedef struct OvlnCacheEntry {
    uintptr_t fc;
    uint64_t stamp_us;
    float px, py, pz;
    float dx, dy, dz;
    float length;
    float result;
    uint8_t is_player;
    uint8_t valid;
    uint8_t pad[10];
} __attribute__((aligned(64))) OvlnCacheEntry;

typedef struct OvlnHookState {
    PerfOptStubHeader hdr;      /* dispatch=ovln_dispatch, orig_target=trampoline */
    uint64_t hits;
    uint64_t local_hits;
    uint64_t bot_hits;
    uint64_t misses;
    uintptr_t get_up_fn;
    int32_t installed;
    int32_t current_frame;
    int32_t local_max_age;
    int32_t bot_max_age;
    int32_t off_weapon_root;
    int32_t off_fc_player;
    uint32_t stub_bytes;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[14];
    uint8_t pad1[2];
} OvlnHookState;

static OvlnHookState g_ovln_hook = {
    .local_max_age = 3,
    .bot_max_age = 24
};

static OvlnCacheEntry g_ovln_cache[OVLN_CACHE_SLOTS];

PERFOPT_API void perfopt_ovln_cache_reset(void) {
    memset(g_ovln_cache, 0, sizeof(g_ovln_cache));
    perfopt_arms_sync_reset_local_overlap();
}

PERFOPT_API void perfopt_ovln_hook_set_frame(int32_t frame) {
    __atomic_store_n(&g_ovln_hook.current_frame, frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_ovln_hook_set_params(int32_t local_max_age, int32_t bot_max_age) {
    if (local_max_age < 0) local_max_age = 0;
    if (local_max_age > 16) local_max_age = 16;
    if (bot_max_age < 0) bot_max_age = 0;
    if (bot_max_age > 60) bot_max_age = 60;
    __atomic_store_n(&g_ovln_hook.local_max_age, local_max_age, __ATOMIC_RELAXED);
    __atomic_store_n(&g_ovln_hook.bot_max_age, bot_max_age, __ATOMIC_RELAXED);
}

static inline float dist3_sq(float ax, float ay, float az, float bx, float by, float bz) {
    const float dx = ax - bx;
    const float dy = ay - by;
    const float dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

static float ovln_dispatch(
    uintptr_t fc,
    const PerfOptVec3* point,
    float length,
    uint8_t* out_is_player,
    const PerfOptNullableVec3* custom_dir,
    uintptr_t method_info)
{
    OrigOverlapLnFn orig = (OrigOverlapLnFn)g_ovln_hook.hdr.orig_target;
    PerfOptVec3 dir = { 0.0f, 0.0f, 0.0f };
    int can_cache = (fc != 0 && point != NULL);

    if (can_cache) {
        if (custom_dir != NULL && custom_dir->has_value != 0u) {
            dir.x = custom_dir->x;
            dir.y = custom_dir->y;
            dir.z = custom_dir->z;
        } else if (g_ovln_hook.off_weapon_root > 0 && g_ovln_hook.get_up_fn != 0) {
            const uintptr_t tf = *(const uintptr_t*)(fc + (uintptr_t)g_ovln_hook.off_weapon_root);
            if (tf != 0) {
                TransformGetUpFn get_up = (TransformGetUpFn)g_ovln_hook.get_up_fn;
                get_up(&dir, tf, 0);
            } else {
                can_cache = 0;
            }
        } else {
            can_cache = 0;
        }
    }

    uint32_t start = 0;
    uint64_t now_us = 0;
    int is_ai = 0;
    int is_local_player = 0;

    if (fc != 0 && g_ovln_hook.off_fc_player > 0) {
        const uintptr_t player = *(const uintptr_t*)(fc + (uintptr_t)g_ovln_hook.off_fc_player);
        is_ai = perfopt_bot_late_is_ai_player(player);
        is_local_player = (player != 0u && !is_ai);
    }

    if (can_cache) {
        start = perfopt_hash_key_u64((uint64_t)fc, OVLN_CACHE_MASK);
        const int32_t frame = __atomic_load_n(&g_ovln_hook.current_frame, __ATOMIC_RELAXED);
        now_us = perfopt_effective_clock_us(frame);

        const int32_t max_age = is_ai
            ? __atomic_load_n(&g_ovln_hook.bot_max_age, __ATOMIC_RELAXED)
            : __atomic_load_n(&g_ovln_hook.local_max_age, __ATOMIC_RELAXED);
        const uint64_t ttl_us = (uint64_t)max_age * PERFOPT_FRAME_REF_US;
        const float max_dist_sq = is_ai ? OVLN_BOT_MAX_DIST_SQ : OVLN_LOCAL_MAX_DIST_SQ;
        const float min_dot = is_ai ? OVLN_BOT_MIN_DOT : OVLN_LOCAL_MIN_DOT;

        for (uint32_t p = 0; p < OVLN_PROBE_LEN; ++p) {
            const OvlnCacheEntry* e = &g_ovln_cache[(start + p) & OVLN_CACHE_MASK];
            if (e->valid == 0 || e->fc != fc) {
                continue;
            }
            const int local_ok = is_ai || (e->result == 0.0f);
            if (local_ok
                && now_us >= e->stamp_us
                && (now_us - e->stamp_us) <= ttl_us
                && fabsf(length - e->length) < 1e-4f
                && dist3_sq(point->x, point->y, point->z, e->px, e->py, e->pz) <= max_dist_sq)
            {
                const float dot = dir.x * e->dx + dir.y * e->dy + dir.z * e->dz;
                if (dot >= min_dot) {
                    if (out_is_player != NULL) {
                        *out_is_player = e->is_player;
                    }
                    ++g_ovln_hook.hits;
                    if (is_ai) {
                        ++g_ovln_hook.bot_hits;
                    } else {
                        ++g_ovln_hook.local_hits;
                    }
                    if (is_local_player) {
                        perfopt_arms_sync_notify_local_overlap((e->result > 0.0f || e->is_player != 0u) ? 1 : 0);
                    }
                    return e->result;
                }
            }
            break;
        }
    }

    const float res = orig(fc, point, length, out_is_player, custom_dir, method_info);
    ++g_ovln_hook.misses;
    if (is_local_player) {
        perfopt_arms_sync_notify_local_overlap((res > 0.0f || (out_is_player != NULL && *out_is_player != 0u)) ? 1 : 0);
    }

    if (can_cache) {
        OvlnCacheEntry* dst = NULL;
        OvlnCacheEntry* empty_slot = NULL;
        OvlnCacheEntry* oldest_slot = NULL;

        for (uint32_t p = 0; p < OVLN_PROBE_LEN; ++p) {
            OvlnCacheEntry* cand = &g_ovln_cache[(start + p) & OVLN_CACHE_MASK];
            if (cand->valid != 0 && cand->fc == fc) {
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
        dst->fc = fc;
        dst->stamp_us = now_us;
        dst->px = point->x; dst->py = point->y; dst->pz = point->z;
        dst->dx = dir.x;    dst->dy = dir.y;    dst->dz = dir.z;
        dst->length = length;
        dst->result = res;
        dst->is_player = (out_is_player != NULL) ? *out_is_player : 0u;
        dst->valid = 1u;
    }

    return res;
}

PERFOPT_API void perfopt_ovln_hook_uninstall(void);

PERFOPT_API int32_t perfopt_ovln_hook_install(
    uintptr_t ovln_base,
    uintptr_t get_up_fn,
    int32_t off_weapon_root,
    int32_t off_fc_player)
{
#ifndef _WIN32
    (void)ovln_base; (void)get_up_fn;
    (void)off_weapon_root; (void)off_fc_player;
    return 0;
#else
    (void)kOvlnPatchDesc;
    if (ovln_base == 0 || get_up_fn == 0 || off_weapon_root <= 0 || off_fc_player <= 0) {
        return 0;
    }
    if (g_ovln_hook.installed) {
        if (g_ovln_hook.target_base == ovln_base) {
            g_ovln_hook.get_up_fn = get_up_fn;
            g_ovln_hook.off_weapon_root = off_weapon_root;
            g_ovln_hook.off_fc_player = off_fc_player;
            return 1;
        }
        perfopt_ovln_hook_uninstall();
    }

    const uint8_t* fn = (const uint8_t*)ovln_base;
    static const uint8_t kSig[14] = {
        0x48u, 0x89u, 0x74u, 0x24u, 0x20u,
        0x55u,
        0x57u,
        0x41u, 0x56u,
        0x48u, 0x8Du, 0x6Cu, 0x24u, 0xC9u
    };
    if (memcmp(fn, kSig, sizeof(kSig)) != 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(ovln_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        0x40u,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_ovln_hook.hdr);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        14u,
        ovln_base + 14u);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_ovln_hook.hdr, 0, sizeof(g_ovln_hook.hdr));
    g_ovln_hook.hdr.enabled = 1;
    g_ovln_hook.hdr.dispatch_fn = (uintptr_t)&ovln_dispatch;
    g_ovln_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_ovln_hook.hits = 0;
    g_ovln_hook.local_hits = 0;
    g_ovln_hook.bot_hits = 0;
    g_ovln_hook.misses = 0;
    g_ovln_hook.get_up_fn = get_up_fn;
    g_ovln_hook.off_weapon_root = off_weapon_root;
    g_ovln_hook.off_fc_player = off_fc_player;
    g_ovln_hook.target_base = ovln_base;
    g_ovln_hook.stub_page = stub_page;
    g_ovln_hook.stub_bytes = tramp_off + tramp_len;
    perfopt_ovln_cache_reset();

    if (!perfopt_stub_finalize_rx(stub_page, g_ovln_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(ovln_base, stub_page, 14u, g_ovln_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_ovln_hook.stub_page = NULL;
        g_ovln_hook.stub_bytes = 0;
        g_ovln_hook.hdr.orig_target = 0;
        return 0;
    }

    g_ovln_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_ovln_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_ovln_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_ovln_hook_is_installed(void) {
    return g_ovln_hook.installed;
}

PERFOPT_API int32_t perfopt_ovln_hook_is_enabled(void) {
    return __atomic_load_n(&g_ovln_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_ovln_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_local_hits,
    uint64_t* out_bot_hits,
    uint64_t* out_misses,
    uintptr_t* out_site)
{
    if (out_hits != NULL) *out_hits = g_ovln_hook.hits;
    if (out_local_hits != NULL) *out_local_hits = g_ovln_hook.local_hits;
    if (out_bot_hits != NULL) *out_bot_hits = g_ovln_hook.bot_hits;
    if (out_misses != NULL) *out_misses = g_ovln_hook.misses;
    if (out_site != NULL) *out_site = g_ovln_hook.target_base;
}

PERFOPT_API void perfopt_ovln_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ovln_hook.installed ? (uintptr_t)g_ovln_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ovln_hook.installed ? g_ovln_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_ovln_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_ovln_hook.installed || g_ovln_hook.target_base == 0) return;
    __atomic_store_n(&g_ovln_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_ovln_hook.target_base, g_ovln_hook.orig_bytes, 14u);

    g_ovln_hook.installed = 0;
    g_ovln_hook.stub_bytes = 0;
    g_ovln_hook.hdr.orig_target = 0;
    if (g_ovln_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_ovln_hook.stub_page);
        g_ovln_hook.stub_page = NULL;
    }
    perfopt_ovln_cache_reset();
#endif
}
