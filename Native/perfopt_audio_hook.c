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
 * 16B: BetterSource.ManualUpdate Native Budgeter
 *
 * Patches exact 15B non-RIP prologue using `perfopt_stub_prologue_void_gate`:
 * idle skipped 100%, fades/stops 100% exec, culled 1/8, active 1/2.
 * ============================================================================ */

static const PerfOptPatchDesc kAudioPatchDesc = {
    "AudioTickNativeOpt (16B)",
    "BetterSource.ManualUpdate()",
    "15B non-RIP prologue trampoline via perfopt_stub_prologue_void_gate; full fidelity for fades/stops.",
    15u
};

typedef struct AudioHookState {
    PerfOptStubHeader hdr;      /* dispatch=audio_should_skip, orig_target=trampoline, fast_counter=executed */
    uint64_t skipped;
    uint64_t culled_skipped;
    uint64_t active_skipped;
    int32_t installed;
    uint32_t current_frame;
    int32_t active_half_rate;
    int32_t off_need_update;
    int32_t off_is_fading;
    int32_t off_stop_scheduled;
    int32_t off_is_culled;
    uint32_t stub_bytes;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[15];
    uint8_t pad1[1];
} AudioHookState;

static AudioHookState g_audio_hook = {
    .active_half_rate = 1
};

PERFOPT_API void perfopt_audio_hook_set_frame(uint32_t frame) {
    __atomic_store_n(&g_audio_hook.current_frame, frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_audio_hook_set_active_half_rate(int32_t enabled) {
    __atomic_store_n(&g_audio_hook.active_half_rate, enabled ? 1 : 0, __ATOMIC_RELAXED);
}

PERFOPT_API int32_t perfopt_audio_hook_get_active_half_rate(void) {
    return __atomic_load_n(&g_audio_hook.active_half_rate, __ATOMIC_ACQUIRE);
}

static int32_t audio_should_skip(uintptr_t src) {
    if (src == 0
        || g_audio_hook.off_need_update <= 0
        || g_audio_hook.off_is_fading <= 0
        || g_audio_hook.off_stop_scheduled <= 0
        || g_audio_hook.off_is_culled <= 0)
    {
        ++g_audio_hook.hdr.fast_counter;
        return 0;
    }

    if (*(const uint8_t*)(src + (uintptr_t)g_audio_hook.off_need_update) == 0u) {
        ++g_audio_hook.skipped;
        return 1;
    }

    if (*(const uint8_t*)(src + (uintptr_t)g_audio_hook.off_is_fading) != 0u
        || *(const uint8_t*)(src + (uintptr_t)g_audio_hook.off_stop_scheduled) != 0u)
    {
        ++g_audio_hook.hdr.fast_counter;
        return 0;
    }

    const uint32_t frame = __atomic_load_n(&g_audio_hook.current_frame, __ATOMIC_RELAXED);
    const int use_wall = (perfopt_clock_is_active() != 0u);

    if (*(const uint8_t*)(src + (uintptr_t)g_audio_hook.off_is_culled) != 0u) {
        const int run = use_wall
            ? perfopt_wall_hz_should_run(perfopt_effective_clock_us((int32_t)frame), perfopt_effective_dt_us(), src, 50000u)
            : ((((perfopt_hash_key_u64((uint64_t)src, 255u) + frame) & 7u) == 0u) ? 1 : 0);
        if (!run) {
            ++g_audio_hook.skipped;
            ++g_audio_hook.culled_skipped;
            return 1;
        }
    } else if (__atomic_load_n(&g_audio_hook.active_half_rate, __ATOMIC_RELAXED) != 0) {
        const int run = use_wall
            ? perfopt_wall_hz_should_run(perfopt_effective_clock_us((int32_t)frame), perfopt_effective_dt_us(), src, 12500u)
            : ((((perfopt_hash_key_u64((uint64_t)src, 255u) + frame) & 1u) == 0u) ? 1 : 0);
        if (!run) {
            ++g_audio_hook.skipped;
            ++g_audio_hook.active_skipped;
            return 1;
        }
    }

    ++g_audio_hook.hdr.fast_counter;
    return 0;
}

PERFOPT_API void perfopt_audio_hook_uninstall(void);

PERFOPT_API int32_t perfopt_audio_hook_install(
    uintptr_t manual_update_base,
    int32_t off_need_update,
    int32_t off_is_fading,
    int32_t off_stop_scheduled,
    int32_t off_is_culled)
{
#ifndef _WIN32
    (void)manual_update_base; (void)off_need_update;
    (void)off_is_fading; (void)off_stop_scheduled; (void)off_is_culled;
    return 0;
#else
    (void)kAudioPatchDesc;
    if (manual_update_base == 0
        || off_need_update <= 0
        || off_is_fading <= 0
        || off_stop_scheduled <= 0
        || off_is_culled <= 0)
    {
        return 0;
    }
    if (g_audio_hook.installed) {
        if (g_audio_hook.target_base == manual_update_base) {
            g_audio_hook.off_need_update = off_need_update;
            g_audio_hook.off_is_fading = off_is_fading;
            g_audio_hook.off_stop_scheduled = off_stop_scheduled;
            g_audio_hook.off_is_culled = off_is_culled;
            return 1;
        }
        perfopt_audio_hook_uninstall();
    }

    const uint8_t* fn = (const uint8_t*)manual_update_base;
    static const uint8_t kSig[15] = {
        0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,
        0x48u, 0x89u, 0x4Cu, 0x24u, 0x08u,
        0x57u,
        0x48u, 0x83u, 0xECu, 0x70u
    };
    if (memcmp(fn, kSig, sizeof(kSig)) != 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(manual_update_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind2(
        (uint8_t*)stub_page,
        192u,
        perfopt_stub_prologue_void_gate_relay_start,
        perfopt_stub_prologue_void_gate_relay_end,
        (uint64_t)(uintptr_t)&g_audio_hook.hdr,
        (uint64_t)(uintptr_t)&perfopt_void_gate_static_body);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        15u,
        manual_update_base + 15u);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_audio_hook.hdr, 0, sizeof(g_audio_hook.hdr));
    g_audio_hook.hdr.enabled = 1;
    g_audio_hook.hdr.dispatch_fn = (uintptr_t)&audio_should_skip;
    g_audio_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_audio_hook.skipped = 0;
    g_audio_hook.culled_skipped = 0;
    g_audio_hook.active_skipped = 0;
    g_audio_hook.off_need_update = off_need_update;
    g_audio_hook.off_is_fading = off_is_fading;
    g_audio_hook.off_stop_scheduled = off_stop_scheduled;
    g_audio_hook.off_is_culled = off_is_culled;
    g_audio_hook.target_base = manual_update_base;
    g_audio_hook.stub_page = stub_page;
    g_audio_hook.stub_bytes = tramp_off + tramp_len;

    if (!perfopt_stub_finalize_rx(stub_page, g_audio_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(manual_update_base, stub_page, 15u, g_audio_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_audio_hook.stub_page = NULL;
        g_audio_hook.stub_bytes = 0;
        return 0;
    }

    g_audio_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_audio_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_audio_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_audio_hook_is_installed(void) {
    return g_audio_hook.installed;
}

PERFOPT_API int32_t perfopt_audio_hook_is_enabled(void) {
    return __atomic_load_n(&g_audio_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_audio_hook_get_stats(
    uint64_t* out_skipped,
    uint64_t* out_culled_skipped,
    uint64_t* out_active_skipped,
    uint64_t* out_executed,
    uintptr_t* out_site)
{
    if (out_skipped != NULL) *out_skipped = g_audio_hook.skipped;
    if (out_culled_skipped != NULL) *out_culled_skipped = g_audio_hook.culled_skipped;
    if (out_active_skipped != NULL) *out_active_skipped = g_audio_hook.active_skipped;
    if (out_executed != NULL) *out_executed = g_audio_hook.hdr.fast_counter;
    if (out_site != NULL) *out_site = g_audio_hook.target_base;
}

PERFOPT_API void perfopt_audio_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_audio_hook.installed ? (uintptr_t)g_audio_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_audio_hook.installed ? g_audio_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_audio_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_audio_hook.installed || g_audio_hook.target_base == 0) return;
    __atomic_store_n(&g_audio_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_audio_hook.target_base, g_audio_hook.orig_bytes, 15u);

    g_audio_hook.installed = 0;
    g_audio_hook.stub_bytes = 0;
    if (g_audio_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_audio_hook.stub_page);
        g_audio_hook.stub_page = NULL;
    }
#endif
}

/* ============================================================================
 * Wave 3B.3: AudioSourceCullingHandler.GetPosition Native Cache (0x22328D0)
 *
 * Patches exact 10B non-RIP prologue using `perfopt_stub_prologue_tail`:
 * `float* GetPosition(float* out_vec3, void* handler, void* audio_src, void* mi)`
 * Caching `{x, y, z}` keyed by `(audio_src, *(audio_src + cached_ptr_off))`
 * for up to `max_age` frames eliminates mid-frame `Transform::SyncPositionJobWait`
 * stalls (`0x1171C30`) during audio source culling sweeps.
 * ============================================================================ */

#define AUDIO_POS_SLOTS    1024u
#define AUDIO_POS_WAYS     4u
#define AUDIO_POS_SETS     (AUDIO_POS_SLOTS / AUDIO_POS_WAYS)
#define AUDIO_POS_SET_MASK (AUDIO_POS_SETS - 1u)

typedef float* (*OrigAudioGetPosFn)(float* out_vec3, uintptr_t handler, uintptr_t audio_src, uintptr_t mi);

typedef struct AudioPosSlot {
    uintptr_t audio_src;
    uintptr_t native_ptr;
    uint64_t stamp_us;
    float x;
    float y;
    float z;
    uint32_t pad;
} AudioPosSlot;

typedef struct AudioPosHookState {
    PerfOptStubHeader hdr;      /* dispatch=audio_pos_dispatch, orig_target=trampoline */
    uint64_t hits;
    uint64_t misses;
    int32_t installed;
    int32_t cached_ptr_off;
    uint32_t current_frame;
    uint32_t max_age_frames;
    uint32_t stub_bytes;
    uint32_t pad0;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[10];
    uint8_t pad1[6];
} AudioPosHookState;

static AudioPosSlot g_audio_pos_cache[AUDIO_POS_SLOTS];
static AudioPosHookState g_audio_pos_hook = {
    .max_age_frames = 16u
};

PERFOPT_API void perfopt_audio_pos_hook_set_frame(uint32_t frame) {
    __atomic_store_n(&g_audio_pos_hook.current_frame, frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_audio_pos_cache_reset(void) {
    memset(g_audio_pos_cache, 0, sizeof(g_audio_pos_cache));
}

PERFOPT_API void perfopt_audio_pos_hook_set_max_age(int32_t max_age_frames) {
    uint32_t v = (max_age_frames <= 0) ? 1u : (uint32_t)max_age_frames;
    if (v > 64u) v = 64u;
    __atomic_store_n(&g_audio_pos_hook.max_age_frames, v, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_audio_pos_hook_get_max_age(void) {
    return (int32_t)__atomic_load_n(&g_audio_pos_hook.max_age_frames, __ATOMIC_ACQUIRE);
}

static float* audio_pos_dispatch(float* out_vec3, uintptr_t handler, uintptr_t audio_src, uintptr_t mi) {
    OrigAudioGetPosFn orig_fn = (OrigAudioGetPosFn)(uintptr_t)g_audio_pos_hook.hdr.orig_target;
    if (out_vec3 == NULL || audio_src == 0u || g_audio_pos_hook.cached_ptr_off <= 0) {
        ++g_audio_pos_hook.misses;
        return orig_fn(out_vec3, handler, audio_src, mi);
    }

    const uintptr_t native_ptr = *(const uintptr_t*)(audio_src + (uintptr_t)g_audio_pos_hook.cached_ptr_off);
    if (native_ptr == 0u) {
        ++g_audio_pos_hook.misses;
        return orig_fn(out_vec3, handler, audio_src, mi);
    }

    const uint32_t set_idx = perfopt_hash_key_u64((uint64_t)audio_src, AUDIO_POS_SET_MASK);
    const uint32_t base = set_idx << 2;
    const uint32_t cur_frame = __atomic_load_n(&g_audio_pos_hook.current_frame, __ATOMIC_RELAXED);
    const uint32_t max_age = __atomic_load_n(&g_audio_pos_hook.max_age_frames, __ATOMIC_RELAXED);
    const uint64_t now_us = perfopt_effective_clock_us((int32_t)cur_frame);
    const uint64_t ttl_us = (uint64_t)max_age * PERFOPT_FRAME_REF_US;

    AudioPosSlot* dst = NULL;
    uint32_t chosen_w = 0u;
    for (uint32_t w = 0u; w < AUDIO_POS_WAYS; ++w) {
        AudioPosSlot* cand = &g_audio_pos_cache[base + w];
        if (cand->audio_src == audio_src) {
            if (cand->native_ptr == native_ptr
                && now_us >= cand->stamp_us
                && (now_us - cand->stamp_us) <= ttl_us)
            {
                out_vec3[0] = cand->x;
                out_vec3[1] = cand->y;
                out_vec3[2] = cand->z;
                ++g_audio_pos_hook.hits;
                return out_vec3;
            }
            dst = cand;
            chosen_w = w;
            break;
        }
    }

    ++g_audio_pos_hook.misses;
    float* ret = orig_fn(out_vec3, handler, audio_src, mi);

    if (dst == NULL) {
        AudioPosSlot* empty_or_exp = NULL;
        uint32_t empty_w = 0u;
        AudioPosSlot* oldest = &g_audio_pos_cache[base];
        uint32_t oldest_w = 0u;
        for (uint32_t w = 0u; w < AUDIO_POS_WAYS; ++w) {
            AudioPosSlot* cand = &g_audio_pos_cache[base + w];
            if (cand->audio_src == 0u || now_us < cand->stamp_us || (now_us - cand->stamp_us) > ttl_us) {
                empty_or_exp = cand;
                empty_w = w;
                break;
            }
            if (cand->stamp_us < oldest->stamp_us) {
                oldest = cand;
                oldest_w = w;
            }
        }
        if (empty_or_exp != NULL) {
            dst = empty_or_exp;
            chosen_w = empty_w;
        } else {
            dst = oldest;
            chosen_w = oldest_w;
        }
    }

    dst->audio_src = audio_src;
    dst->native_ptr = native_ptr;
    /* Spread cold refreshes across sources in wall-clock mode to avoid synchronized Transform sync spikes. */
    const uint32_t stagger_slot = (set_idx + chosen_w) & 7u;
    const uint64_t stagger_us = (perfopt_clock_is_active() != 0u) ? ((uint64_t)stagger_slot * 2500ULL) : ((uint64_t)(stagger_slot & 3u) * PERFOPT_FRAME_REF_US);
    dst->stamp_us = (now_us > stagger_us) ? (now_us - stagger_us) : now_us;
    dst->x = out_vec3[0];
    dst->y = out_vec3[1];
    dst->z = out_vec3[2];
    return ret;
}

PERFOPT_API void perfopt_audio_pos_hook_uninstall(void);

PERFOPT_API int32_t perfopt_audio_pos_hook_install(uintptr_t get_pos_base, int32_t cached_ptr_off) {
#ifndef _WIN32
    (void)get_pos_base; (void)cached_ptr_off;
    return 0;
#else
    if (get_pos_base == 0u || cached_ptr_off <= 0) return 0;
    if (g_audio_pos_hook.installed) {
        if (g_audio_pos_hook.target_base == get_pos_base) {
            g_audio_pos_hook.cached_ptr_off = cached_ptr_off;
            return 1;
        }
        perfopt_audio_pos_hook_uninstall();
    }

    const uint8_t* fn = (const uint8_t*)get_pos_base;
    static const uint8_t kSig16[16] = {
        0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u, /* mov [rsp+0x10], rbx */
        0x56u,                             /* push rsi */
        0x48u, 0x83u, 0xECu, 0x30u,        /* sub rsp, 0x30 */
        0x48u, 0x8Bu, 0xF1u,               /* mov rsi, rcx */
        0x4Du, 0x85u, 0xC0u                /* test r8, r8 */
    };
    if (memcmp(fn, kSig16, sizeof(kSig16)) != 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(get_pos_base + 5u);
    if (stub_page == NULL) return 0;

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        192u,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_audio_pos_hook.hdr);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        10u,
        get_pos_base + 10u);
    if (s == 0u || tramp_len == 0u) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_audio_pos_hook.hdr, 0, sizeof(g_audio_pos_hook.hdr));
    g_audio_pos_hook.hdr.enabled = 1;
    g_audio_pos_hook.hdr.dispatch_fn = (uintptr_t)&audio_pos_dispatch;
    g_audio_pos_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_audio_pos_hook.hits = 0u;
    g_audio_pos_hook.misses = 0u;
    g_audio_pos_hook.cached_ptr_off = cached_ptr_off;
    g_audio_pos_hook.target_base = get_pos_base;
    g_audio_pos_hook.stub_page = stub_page;
    g_audio_pos_hook.stub_bytes = tramp_off + tramp_len;
    perfopt_audio_pos_cache_reset();

    if (!perfopt_stub_finalize_rx(stub_page, g_audio_pos_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(get_pos_base, stub_page, 10u, g_audio_pos_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_audio_pos_hook.stub_page = NULL;
        g_audio_pos_hook.stub_bytes = 0u;
        return 0;
    }

    g_audio_pos_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_audio_pos_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_audio_pos_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_audio_pos_hook_is_installed(void) {
    return g_audio_pos_hook.installed;
}

PERFOPT_API int32_t perfopt_audio_pos_hook_is_enabled(void) {
    return __atomic_load_n(&g_audio_pos_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_audio_pos_hook_get_stats(uint64_t* out_hits, uint64_t* out_misses, uintptr_t* out_site) {
    if (out_hits != NULL) *out_hits = g_audio_pos_hook.hits;
    if (out_misses != NULL) *out_misses = g_audio_pos_hook.misses;
    if (out_site != NULL) *out_site = g_audio_pos_hook.target_base;
}

PERFOPT_API void perfopt_audio_pos_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_audio_pos_hook.installed ? (uintptr_t)g_audio_pos_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_audio_pos_hook.installed ? g_audio_pos_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_audio_pos_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_audio_pos_hook.installed || g_audio_pos_hook.target_base == 0u) return;
    __atomic_store_n(&g_audio_pos_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_audio_pos_hook.target_base, g_audio_pos_hook.orig_bytes, 10u);
    g_audio_pos_hook.installed = 0;
    g_audio_pos_hook.stub_bytes = 0u;
    g_audio_pos_hook.target_base = 0u;
    if (g_audio_pos_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_audio_pos_hook.stub_page);
        g_audio_pos_hook.stub_page = NULL;
    }
#endif
}
