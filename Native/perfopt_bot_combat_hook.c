#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * 15B + 16D: ShootData.CheckFriendlyFire Native Linecast Cache
 *
 * Patches the exact 15B non-RIP prologue of `ShootData.CheckFriendlyFire`
 * using `perfopt_stub_prologue_tail` -> `ff_dispatch` + `orig_trampoline`.
 * ============================================================================ */

static const PerfOptPatchDesc kFfPatchDesc = {
    "BotCombatRayNativeOpt (15B/16D)",
    "ShootData.CheckFriendlyFire(Vector3, Vector3)",
    "15B non-RIP prologue trampoline via perfopt_stub_prologue_tail; 256-slot linecast cache.",
    15u
};

#define FF_CACHE_SLOTS      256u
#define FF_CACHE_MASK       (FF_CACHE_SLOTS - 1u)
#define FF_PROBE_LEN        4u
#define FF_MAX_FROM_DIST_SQ (0.30f * 0.30f)
#define FF_MAX_TO_DIST_SQ   (0.45f * 0.45f)

typedef struct PerfOptVec3 {
    float x;
    float y;
    float z;
} PerfOptVec3;

typedef uint8_t (*OrigCheckFfFn)(
    uintptr_t self,
    const PerfOptVec3* from,
    const PerfOptVec3* to,
    uintptr_t method_info);

typedef struct FfCacheEntry {
    uintptr_t self;
    uint64_t stamp_us;
    float fx, fy, fz;
    float tx, ty, tz;
    uint8_t result;
    uint8_t valid;
    uint8_t pad[22];
} __attribute__((aligned(64))) FfCacheEntry;

typedef struct FfHookState {
    PerfOptStubHeader hdr;      /* dispatch=ff_dispatch, orig_target=stub_page+0x40 */
    uint64_t hits;
    uint64_t misses;
    int32_t installed;
    int32_t current_frame;
    int32_t max_age_frames;
    uint32_t stub_bytes;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[15];
    uint8_t pad1[1];
} FfHookState;

static FfHookState g_ff_hook = {
    .max_age_frames = 6
};

static FfCacheEntry g_ff_cache[FF_CACHE_SLOTS];

PERFOPT_API void perfopt_ff_cache_reset(void) {
    memset(g_ff_cache, 0, sizeof(g_ff_cache));
}

PERFOPT_API void perfopt_ff_hook_set_frame(int32_t frame) {
    __atomic_store_n(&g_ff_hook.current_frame, frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_ff_hook_set_max_age(int32_t max_age_frames) {
    if (max_age_frames < 0) max_age_frames = 0;
    if (max_age_frames > 16) max_age_frames = 16;
    __atomic_store_n(&g_ff_hook.max_age_frames, max_age_frames, __ATOMIC_RELAXED);
}

PERFOPT_API int32_t perfopt_ff_hook_get_max_age(void) {
    return __atomic_load_n(&g_ff_hook.max_age_frames, __ATOMIC_RELAXED);
}

static inline float dist3_sq(float ax, float ay, float az, float bx, float by, float bz) {
    const float dx = ax - bx;
    const float dy = ay - by;
    const float dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

static uint8_t ff_dispatch(
    uintptr_t self,
    const PerfOptVec3* from,
    const PerfOptVec3* to,
    uintptr_t method_info)
{
    OrigCheckFfFn orig = (OrigCheckFfFn)g_ff_hook.hdr.orig_target;
    const int can_cache = (self != 0 && from != NULL && to != NULL);
    uint32_t start = 0;
    uint64_t now_us = 0;

    if (can_cache) {
        start = perfopt_hash_key_u64((uint64_t)self, FF_CACHE_MASK);
        const int32_t frame = __atomic_load_n(&g_ff_hook.current_frame, __ATOMIC_RELAXED);
        now_us = perfopt_effective_clock_us(frame);
        const uint64_t ttl_us = (uint64_t)__atomic_load_n(&g_ff_hook.max_age_frames, __ATOMIC_RELAXED) * PERFOPT_FRAME_REF_US;

        for (uint32_t p = 0; p < FF_PROBE_LEN; ++p) {
            const FfCacheEntry* e = &g_ff_cache[(start + p) & FF_CACHE_MASK];
            if (e->valid == 0 || e->self != self) {
                continue;
            }
            if (now_us >= e->stamp_us && (now_us - e->stamp_us) <= ttl_us
                && dist3_sq(from->x, from->y, from->z, e->fx, e->fy, e->fz) <= FF_MAX_FROM_DIST_SQ
                && dist3_sq(to->x, to->y, to->z, e->tx, e->ty, e->tz) <= FF_MAX_TO_DIST_SQ)
            {
                ++g_ff_hook.hits;
                return e->result;
            }
            break;
        }
    }

    const uint8_t res = orig(self, from, to, method_info);
    ++g_ff_hook.misses;

    if (can_cache) {
        FfCacheEntry* dst = NULL;
        FfCacheEntry* empty_slot = NULL;
        FfCacheEntry* oldest_slot = NULL;

        for (uint32_t p = 0; p < FF_PROBE_LEN; ++p) {
            FfCacheEntry* cand = &g_ff_cache[(start + p) & FF_CACHE_MASK];
            if (cand->valid != 0 && cand->self == self) {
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
        dst->self = self;
        dst->stamp_us = now_us;
        dst->fx = from->x; dst->fy = from->y; dst->fz = from->z;
        dst->tx = to->x;   dst->ty = to->y;   dst->tz = to->z;
        dst->result = res;
        dst->valid = 1u;
    }

    return res;
}

PERFOPT_API void perfopt_ff_hook_uninstall(void);

PERFOPT_API int32_t perfopt_ff_hook_install(uintptr_t check_ff_base) {
#ifndef _WIN32
    (void)check_ff_base;
    return 0;
#else
    (void)kFfPatchDesc;
    if (check_ff_base == 0) return 0;
    if (g_ff_hook.installed) {
        if (g_ff_hook.target_base == check_ff_base) {
            return 1;
        }
        perfopt_ff_hook_uninstall();
    }

    const uint8_t* fn = (const uint8_t*)check_ff_base;
    static const uint8_t kSig[15] = {
        0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,
        0x48u, 0x89u, 0x74u, 0x24u, 0x10u,
        0x57u,
        0x48u, 0x83u, 0xECu, 0x40u
    };
    if (memcmp(fn, kSig, sizeof(kSig)) != 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(check_ff_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        0x40u,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_ff_hook.hdr);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        15u,
        check_ff_base + 15u);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_ff_hook.hdr, 0, sizeof(g_ff_hook.hdr));
    g_ff_hook.hdr.enabled = 1;
    g_ff_hook.hdr.dispatch_fn = (uintptr_t)&ff_dispatch;
    g_ff_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_ff_hook.hits = 0;
    g_ff_hook.misses = 0;
    g_ff_hook.target_base = check_ff_base;
    g_ff_hook.stub_page = stub_page;
    g_ff_hook.stub_bytes = tramp_off + tramp_len;
    perfopt_ff_cache_reset();

    if (!perfopt_stub_finalize_rx(stub_page, g_ff_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(check_ff_base, stub_page, 15u, g_ff_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_ff_hook.stub_page = NULL;
        g_ff_hook.stub_bytes = 0;
        g_ff_hook.hdr.orig_target = 0;
        return 0;
    }

    g_ff_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_ff_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_ff_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_ff_hook_is_installed(void) {
    return g_ff_hook.installed;
}

PERFOPT_API int32_t perfopt_ff_hook_is_enabled(void) {
    return __atomic_load_n(&g_ff_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_ff_hook_get_stats(uint64_t* out_hits, uint64_t* out_misses, uintptr_t* out_site) {
    if (out_hits != NULL) *out_hits = g_ff_hook.hits;
    if (out_misses != NULL) *out_misses = g_ff_hook.misses;
    if (out_site != NULL) *out_site = g_ff_hook.target_base;
}

PERFOPT_API void perfopt_ff_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ff_hook.installed ? (uintptr_t)g_ff_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ff_hook.installed ? g_ff_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_ff_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_ff_hook.installed || g_ff_hook.target_base == 0) return;
    __atomic_store_n(&g_ff_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_ff_hook.target_base, g_ff_hook.orig_bytes, 15u);

    g_ff_hook.installed = 0;
    g_ff_hook.stub_bytes = 0;
    g_ff_hook.hdr.orig_target = 0;
    if (g_ff_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_ff_hook.stub_page);
        g_ff_hook.stub_page = NULL;
    }
    perfopt_ff_cache_reset();
#endif
}
