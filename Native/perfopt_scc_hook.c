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
 * 9C + 16D: SimpleCharacterController.Move Tail Grounded Raycast Short-Circuit
 *
 * Replaces the tail `call PhysicsScene.Raycast` (`or al, [reg+_isGrounded]`)
 * with `perfopt_stub_scc_ground`:
 *   1) `_isGrounded != 0`: 1ns fast return 1 (`hdr.alt_counter`).
 *   2) `cache_enabled != 0`: 256-slot XZ/Y ground cache in `scc_ground_miss_dispatch`.
 * ============================================================================ */

static const PerfOptPatchDesc kSccGroundPatchDesc = {
    "SccNativeGroundOpt (9C/16D)",
    "SimpleCharacterController.Move tail -> PhysicsScene.Raycast",
    "7-arg E8 intercept via perfopt_stub_scc_ground; 1ns _isGrounded short-circuit + 256-slot cache.",
    5u
};

#define SCC_GROUND_CACHE_SLOTS 256u
#define SCC_GROUND_CACHE_MASK  (SCC_GROUND_CACHE_SLOTS - 1u)

typedef struct SccGroundRayCacheEntry {
    uint64_t key;
    uint64_t stamp_us;
    float ox;
    float oy;
    float oz;
    float max_dist;
    uint8_t hit_val;
    uint8_t pad[7];
} __attribute__((aligned(32))) SccGroundRayCacheEntry;

typedef uint8_t (*OrigPhysicsSceneRaycastFn)(
    uintptr_t scene_ptr,
    const float* origin_xyz,
    const float* dir_xyz,
    float max_dist,
    int32_t layer_mask,
    int32_t qti,
    uintptr_t method_info);

typedef struct SccGroundHookState {
    PerfOptStubHeader hdr;      /* aux_flag=cache_enabled, dispatch=scc_ground_miss_dispatch, orig=orig_target, fast=misses, alt=hits, aux_offset=is_grounded_offset */
    uint64_t cache_hits;
    uint64_t neg_cache_hits;
    int32_t current_frame;
    int32_t installed;
    uintptr_t move_base;
    uintptr_t call_site;
    void* stub_page;
    uint32_t stub_bytes;
    int32_t max_age_frames;
    int32_t neg_max_age_frames;
    float max_xz_sq;
    float max_dy;
    float neg_max_dist_sq;
    uint8_t orig_bytes[5];
    uint8_t pad1[3];
} SccGroundHookState;

static SccGroundHookState g_scc_hook = {
    .hdr = { .enabled = 0, .aux_flag = 1 },
    .max_age_frames = 6,
    .neg_max_age_frames = 2,
    .max_xz_sq = 0.12f * 0.12f,
    .max_dy = 0.02f,
    .neg_max_dist_sq = 0.02f * 0.02f
};

static SccGroundRayCacheEntry g_scc_ground_cache[SCC_GROUND_CACHE_SLOTS];

PERFOPT_API void perfopt_scc_ground_cache_reset(void) {
    memset(g_scc_ground_cache, 0, sizeof(g_scc_ground_cache));
}

PERFOPT_API void perfopt_scc_ground_set_frame(int32_t frame) {
    __atomic_store_n(&g_scc_hook.current_frame, frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_scc_ground_set_cache_enabled(int32_t enabled) {
    int32_t next = enabled ? 1 : 0;
    int32_t prev = __atomic_exchange_n(&g_scc_hook.hdr.aux_flag, next, __ATOMIC_ACQ_REL);
    if (prev != next) {
        perfopt_scc_ground_cache_reset();
    }
}

PERFOPT_API int32_t perfopt_scc_ground_is_cache_enabled(void) {
    return __atomic_load_n(&g_scc_hook.hdr.aux_flag, __ATOMIC_ACQUIRE);
}

static uint8_t scc_ground_miss_dispatch(
    uintptr_t scene_ptr,
    const float* origin_xyz,
    const float* dir_xyz,
    float max_dist,
    int32_t layer_mask,
    int32_t qti,
    uintptr_t method_info,
    uintptr_t this_ptr)
{
    uint64_t key = 0;
    uint32_t slot = 0;
    uint64_t now_us = 0;
    int can_cache = (origin_xyz != NULL && this_ptr != 0);

    if (can_cache) {
        key = (uint64_t)this_ptr ^ ((uint64_t)(uint32_t)layer_mask * PERFOPT_CACHE_HASH_MULT);
        if (key == 0) key = 1u;
        slot = perfopt_hash_key_u64(key, SCC_GROUND_CACHE_MASK);
        const int32_t frame = __atomic_load_n(&g_scc_hook.current_frame, __ATOMIC_RELAXED);
        now_us = perfopt_effective_clock_us(frame);

        const SccGroundRayCacheEntry* entry = &g_scc_ground_cache[slot];
        if (entry->key == key && entry->hit_val != 0 && now_us >= entry->stamp_us) {
            const uint64_t age_us = now_us - entry->stamp_us;
            const float dm = fabsf(max_dist - entry->max_dist);
            if (dm < 1e-4f) {
                const float ddx = origin_xyz[0] - entry->ox;
                const float ddy = fabsf(origin_xyz[1] - entry->oy);
                const float ddz = origin_xyz[2] - entry->oz;
                if (entry->hit_val == 1u) {
                    if (age_us <= (uint64_t)g_scc_hook.max_age_frames * PERFOPT_FRAME_REF_US
                        && (ddx * ddx + ddz * ddz) <= g_scc_hook.max_xz_sq
                        && ddy <= g_scc_hook.max_dy) {
                        ++g_scc_hook.cache_hits;
                        return 1u;
                    }
                } else if (entry->hit_val == 2u) {
                    if (age_us <= (uint64_t)g_scc_hook.neg_max_age_frames * PERFOPT_FRAME_REF_US
                        && (ddx * ddx + ddy * ddy + ddz * ddz) <= g_scc_hook.neg_max_dist_sq) {
                        ++g_scc_hook.neg_cache_hits;
                        return 0u;
                    }
                }
            }
        }
    }

    OrigPhysicsSceneRaycastFn orig = (OrigPhysicsSceneRaycastFn)g_scc_hook.hdr.orig_target;
    uint8_t res = orig(scene_ptr, origin_xyz, dir_xyz, max_dist, layer_mask, qti, method_info);
    ++g_scc_hook.hdr.fast_counter;

    if (can_cache) {
        SccGroundRayCacheEntry* dst = &g_scc_ground_cache[slot];
        dst->key = key;
        dst->stamp_us = now_us;
        dst->ox = origin_xyz[0];
        dst->oy = origin_xyz[1];
        dst->oz = origin_xyz[2];
        dst->max_dist = max_dist;
        dst->hit_val = (res != 0) ? 1u : 2u;
    }

    return res;
}

#ifdef _WIN32
/*
 * Decodes `[reg + disp8/disp32]` for non-volatile Win64 GPRs holding `this`
 * (`rbx=3, rbp=5, rsi=6, rdi=7, r13=13, r14=14, r15=15`).
 */
static int decode_reg_disp_op(
    const uint8_t* p,
    uint8_t expected_opcode,
    int* out_reg_id,
    int32_t* out_disp,
    uint32_t* out_len)
{
    uint32_t idx = 0;
    int rex_b = 0;
    if (p[0] == 0x41u) {
        rex_b = 1;
        idx = 1;
    }
    if (p[idx] != expected_opcode) {
        return 0;
    }
    const uint8_t modrm = p[idx + 1u];
    const uint8_t mod = (uint8_t)(modrm >> 6);
    const uint8_t reg_field = (uint8_t)((modrm >> 3) & 0x7u);
    const uint8_t rm = (uint8_t)(modrm & 0x7u);
    if (reg_field != 0u || rm == 4u) {
        return 0;
    }

    const int full_reg = (rex_b << 3) | (int)rm;
    if (full_reg != 3 && full_reg != 5 && full_reg != 6 && full_reg != 7
        && full_reg != 13 && full_reg != 14 && full_reg != 15) {
        return 0;
    }

    if (mod == 1u) {
        int8_t d8 = 0;
        memcpy(&d8, p + idx + 2u, 1u);
        *out_reg_id = full_reg;
        *out_disp = (int32_t)d8;
        *out_len = idx + 3u;
        return 1;
    }
    if (mod == 2u) {
        int32_t d32 = 0;
        memcpy(&d32, p + idx + 2u, 4u);
        *out_reg_id = full_reg;
        *out_disp = d32;
        *out_len = idx + 6u;
        return 1;
    }
    return 0;
}
#endif

PERFOPT_API int32_t perfopt_scc_ground_hook_install(
    uintptr_t move_base_addr,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    int32_t is_grounded_offset,
    int32_t is_abs_grounded_offset)
{
#ifndef _WIN32
    (void)move_base_addr;
    (void)scan_start_off;
    (void)scan_end_off;
    (void)is_grounded_offset;
    (void)is_abs_grounded_offset;
    return 0;
#else
    (void)kSccGroundPatchDesc;
    if (move_base_addr == 0 || scan_end_off < scan_start_off || is_grounded_offset <= 0 || is_abs_grounded_offset <= 0) {
        return 0;
    }

    if (g_scc_hook.installed) {
        if (g_scc_hook.move_base == move_base_addr) {
            return 1;
        }
        perfopt_scc_ground_hook_uninstall();
    }

    uintptr_t matched_site = 0;
    int matched_reg = -1;
    int match_count = 0;

    for (uint32_t off = scan_start_off; off <= scan_end_off; ++off) {
        const uint8_t* p = (const uint8_t*)(move_base_addr + (uintptr_t)off);
        if (p[0] != 0xE8u) {
            continue;
        }
        int reg_or = -1;
        int32_t disp_or = 0;
        uint32_t len_or = 0;
        if (!decode_reg_disp_op(p + 5u, 0x0Au, &reg_or, &disp_or, &len_or) || disp_or != is_grounded_offset) {
            continue;
        }
        const uint8_t* p_setne = p + 5u + len_or;
        if (p_setne[0] != 0x0Fu || p_setne[1] != 0x95u || p_setne[2] != 0xC0u) {
            continue;
        }
        int reg_mov = -1;
        int32_t disp_mov = 0;
        uint32_t len_mov = 0;
        if (!decode_reg_disp_op(p_setne + 3u, 0x88u, &reg_mov, &disp_mov, &len_mov)) {
            continue;
        }
        if (reg_mov == reg_or && disp_mov == is_abs_grounded_offset) {
            matched_site = (uintptr_t)p;
            matched_reg = reg_or;
            ++match_count;
        }
    }

    if (match_count != 1 || matched_site == 0 || matched_reg < 0) {
        return 0;
    }

    int32_t orig_rel32 = 0;
    memcpy(&orig_rel32, (const void*)(matched_site + 1u), sizeof(int32_t));
    const uintptr_t next_ip = matched_site + 5u;
    const uintptr_t orig_target = (uintptr_t)((intptr_t)next_ip + (intptr_t)orig_rel32);

    void* stub_page = perfopt_alloc_near_executable_page(next_ip);
    if (stub_page == NULL) {
        return 0;
    }

    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        256u,
        perfopt_stub_scc_ground_start,
        perfopt_stub_scc_ground_end,
        (uint64_t)(uintptr_t)&g_scc_hook.hdr);
    if (s == 0 || !perfopt_stub_patch_this_reg((uint8_t*)stub_page, s, 0u, matched_reg)) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    const int32_t saved_cache_en = g_scc_hook.hdr.aux_flag;
    memset(&g_scc_hook.hdr, 0, sizeof(g_scc_hook.hdr));
    g_scc_hook.hdr.enabled = 1;
    g_scc_hook.hdr.aux_flag = saved_cache_en;
    g_scc_hook.hdr.dispatch_fn = (uintptr_t)&scc_ground_miss_dispatch;
    g_scc_hook.hdr.orig_target = orig_target;
    g_scc_hook.hdr.aux_offset = is_grounded_offset;

    g_scc_hook.cache_hits = 0;
    g_scc_hook.neg_cache_hits = 0;
    g_scc_hook.move_base = move_base_addr;
    g_scc_hook.call_site = matched_site;
    g_scc_hook.stub_page = stub_page;
    g_scc_hook.stub_bytes = s;
    perfopt_scc_ground_cache_reset();

    perfopt_stub_register_unwind(
        stub_page,
        0u,
        PERFOPT_UNWIND_SCC_GROUND_SUB_OFF,
        PERFOPT_UNWIND_SCC_GROUND_END_OFF,
        PERFOPT_UNWIND_SCC_GROUND_ALLOC);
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

PERFOPT_API void perfopt_scc_ground_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_scc_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_scc_ground_hook_is_installed(void) {
    return g_scc_hook.installed;
}

PERFOPT_API int32_t perfopt_scc_ground_hook_is_enabled(void) {
    return __atomic_load_n(&g_scc_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_scc_ground_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site)
{
    if (out_hits != NULL) *out_hits = g_scc_hook.hdr.alt_counter;
    if (out_misses != NULL) *out_misses = g_scc_hook.hdr.fast_counter;
    if (out_call_site != NULL) *out_call_site = g_scc_hook.call_site;
}

PERFOPT_API void perfopt_scc_ground_hook_get_cache_hits(uint64_t* out_cache_hits) {
    if (out_cache_hits != NULL) *out_cache_hits = g_scc_hook.cache_hits;
}

PERFOPT_API void perfopt_scc_ground_hook_get_neg_cache_hits(uint64_t* out_neg_hits) {
    if (out_neg_hits != NULL) *out_neg_hits = g_scc_hook.neg_cache_hits;
}

PERFOPT_API void perfopt_scc_ground_hook_get_cave(
    uintptr_t* out_stub_addr,
    uint32_t* out_stub_bytes)
{
    if (out_stub_addr != NULL) *out_stub_addr = g_scc_hook.installed ? (uintptr_t)g_scc_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_scc_hook.installed ? g_scc_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_scc_ground_hook_reset_stats(void) {
    g_scc_hook.hdr.alt_counter = 0;
    g_scc_hook.hdr.fast_counter = 0;
    g_scc_hook.cache_hits = 0;
    g_scc_hook.neg_cache_hits = 0;
    perfopt_scc_ground_cache_reset();
}

PERFOPT_API void perfopt_scc_ground_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_scc_hook.installed || g_scc_hook.call_site == 0) {
        return;
    }
    __atomic_store_n(&g_scc_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_e8_call(g_scc_hook.call_site, g_scc_hook.orig_bytes);

    g_scc_hook.installed = 0;
    g_scc_hook.stub_bytes = 0;
    if (g_scc_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_scc_hook.stub_page);
        g_scc_hook.stub_page = NULL;
    }
    perfopt_scc_ground_cache_reset();
#endif
}
