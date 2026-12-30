#define PERFOPT_BUILD_DLL
#include "perfopt_bot_late_internal.h"
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * 14B-1: MovementContext.DirectApplyMotion Lossless Accumulating Budgeter
 *
 * Replaces the 29B vtable-call sequence inside `EFT.Player.LateUpdate` with:
 *   `mov rdx, r9; call stub_page` -> `perfopt_stub_direct_tail` -> `motion_dispatch`.
 * Accumulates motion & dt in C for occluded >8m AI bots (patrol 25 Hz / combat 50 Hz)
 * and flushes exact cumulative displacement on wakeup or boundary.
 *
 * Double-Accumulation Audit (llvm-objdump verified):
 *   `EFT.Player.LateUpdate` clears `[mc+0x360]` (`mov byte ptr [rcx+0x360], 0` at
 *   `0x1825B879C`) BEFORE the `14B-1` hook (`0x1825B87BE`), copies `[mc+0x364..0x36C]`
 *   to stack `[rsp+0x30]`, and `DirectApplyMotion` (`0x180880380`) does not clear
 *   `[mc+0x364]`. Therefore `14B-1` must NOT clear `[mc+mc_motion_off]`.
 * ============================================================================ */

static const PerfOptPatchDesc kMotionPatchDesc = {
    "DirectApplyMotionBudget (14B-1)",
    "EFT.Player.LateUpdate() -> MovementContext.DirectApplyMotion",
    "29B vtable-call replacement via perfopt_stub_direct_tail; C lossless accumulation & flush.",
    29u
};

typedef void (*OrigDirectApplyMotionFn)(uintptr_t mc, const PerfOptVec3* motion, float deltaTime, uintptr_t method_info);

typedef struct MotionAccumSlot {
    uintptr_t mc_ptr;
    float acc_x;
    float acc_y;
    float acc_z;
    float acc_dt;
    uint32_t pending;
    uint32_t pad;
} MotionAccumSlot;

typedef struct MotionHookState {
    PerfOptStubHeader hdr;      /* hdr.enabled mirrored for clean gate, hdr.dispatch_fn=motion_dispatch */
    uint64_t skipped;
    uint64_t executed;
    uint64_t flushed;
    int32_t installed;
    int32_t skip_combat;
    int32_t pending_count;
    uint32_t vtable_slot;
    int32_t mc_player_off;
    int32_t mc_motion_off;
    int32_t mc_dt_off;
    uint32_t stub_bytes;
    uintptr_t late_update_base;
    uintptr_t patch_site;
    void* stub_page;
    uint8_t orig_bytes[29];
    uint8_t pad1[3];
} MotionHookState;

static __attribute__((aligned(64))) MotionAccumSlot g_motion_accum[BOT_LATE_SLOTS];
static MotionHookState g_motion_hook = {
    .skip_combat = 1
};

void perfopt_bot_late_motion_on_clear(void) {
    memset(g_motion_accum, 0, sizeof(g_motion_accum));
    __atomic_store_n(&g_motion_hook.pending_count, 0, __ATOMIC_RELAXED);
}

static inline MotionAccumSlot* find_motion_slot(uintptr_t mc_ptr, int create) {
    if (mc_ptr == 0) return NULL;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)mc_ptr, BOT_LATE_MASK);
    MotionAccumSlot* free_slot = NULL;
    for (uint32_t p = 0; p < BOT_LATE_PROBE_LEN; ++p) {
        MotionAccumSlot* s = &g_motion_accum[(start + p) & BOT_LATE_MASK];
        if (s->mc_ptr == mc_ptr) {
            return s;
        }
        if (s->mc_ptr == 0 || !s->pending) {
            if (free_slot == NULL) {
                free_slot = s;
            }
            if (s->mc_ptr == 0) {
                break;
            }
        }
    }
    if (create && free_slot != NULL) {
        free_slot->mc_ptr = mc_ptr;
        free_slot->acc_x = 0.0f;
        free_slot->acc_y = 0.0f;
        free_slot->acc_z = 0.0f;
        free_slot->acc_dt = 0.0f;
        free_slot->pending = 0u;
        return free_slot;
    }
    return NULL;
}

static void motion_dispatch(uintptr_t mc, uintptr_t vtable) {
    PerfOptVec3 total = { 0.0f, 0.0f, 0.0f };
    float dt = 0.0f;
    if (mc != 0) {
        const PerfOptVec3* sched_mot = (const PerfOptVec3*)(mc + (uintptr_t)g_motion_hook.mc_motion_off);
        total = *sched_mot;
        dt = *(const float*)(mc + (uintptr_t)g_motion_hook.mc_dt_off);
    }
    float total_dt = dt;

    const int is_enabled = (__atomic_load_n(&g_motion_hook.hdr.enabled, __ATOMIC_ACQUIRE) != 0);
    const int any_pending = (__atomic_load_n(&g_motion_hook.pending_count, __ATOMIC_RELAXED) > 0);
    MotionAccumSlot* acc_slot = (is_enabled || any_pending) ? find_motion_slot(mc, 0) : NULL;
    const uint32_t had_pending = (acc_slot != NULL && acc_slot->pending != 0u) ? 1u : 0u;
    if (had_pending) {
        total.x += acc_slot->acc_x;
        total.y += acc_slot->acc_y;
        total.z += acc_slot->acc_z;
        total_dt += acc_slot->acc_dt;
    }

    int can_skip = 0;
    if (mc != 0 && is_enabled
        && dt > 0.0f && dt < 0.055f && total_dt > 0.0f && total_dt < 0.055f)
    {
        const float dist_sq = total.x * total.x + total.y * total.y + total.z * total.z;
        if (dist_sq < 0.36f) {
            const uintptr_t player = *(const uintptr_t*)(mc + (uintptr_t)g_motion_hook.mc_player_off);
            const BotOccludedSlot* bslot = perfopt_bot_late_find_slot(player);
            if (bslot != NULL && (bslot->flags & BOT_LATE_FLAG_AI) != 0) {
                const uint8_t fl = bslot->flags;
                const int is_cbt = (fl & BOT_LATE_FLAG_COMBAT) != 0;
                const int32_t bounded = perfopt_bot_late_get_bounded_combat();
                uint32_t stride_mask = 0u;
                if ((fl & (BOT_LATE_FLAG_OCCLUDED | BOT_LATE_FLAG_DIST_GT_8M)) == (BOT_LATE_FLAG_OCCLUDED | BOT_LATE_FLAG_DIST_GT_8M)) {
                    if (!is_cbt) {
                        stride_mask = 3u;
                    } else if (__atomic_load_n(&g_motion_hook.skip_combat, __ATOMIC_RELAXED) != 0) {
                        stride_mask = (bounded && (fl & BOT_LATE_FLAG_DIST_GE_15M) != 0) ? 3u : 1u;
                    }
                }
                if (stride_mask != 0u) {
                    const uint32_t frame = perfopt_bot_late_get_frame();
                    if (perfopt_clock_is_active() != 0u) {
                        const uint64_t now_us = perfopt_effective_clock_us((int32_t)frame);
                        const uint32_t dt_us = perfopt_effective_dt_us();
                        const uint32_t period_us = (stride_mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US;
                        if (!perfopt_wall_hz_should_run(now_us, dt_us, player, period_us)) {
                            can_skip = 1;
                        }
                    } else if ((((uint32_t)bslot->bucket + frame) & stride_mask) != 0u) {
                        can_skip = 1;
                    }
                }
            }
        }
    }

    if (can_skip) {
        MotionAccumSlot* dst = (acc_slot != NULL) ? acc_slot : find_motion_slot(mc, 1);
        if (dst != NULL) {
            if (!had_pending) {
                __atomic_add_fetch(&g_motion_hook.pending_count, 1, __ATOMIC_RELAXED);
            }
            dst->acc_x = total.x;
            dst->acc_y = total.y;
            dst->acc_z = total.z;
            dst->acc_dt = total_dt;
            dst->pending = 1u;
            ++g_motion_hook.skipped;
            return;
        }
    }

    if (had_pending) {
        acc_slot->pending = 0u;
        acc_slot->acc_x = 0.0f;
        acc_slot->acc_y = 0.0f;
        acc_slot->acc_z = 0.0f;
        acc_slot->acc_dt = 0.0f;
        __atomic_sub_fetch(&g_motion_hook.pending_count, 1, __ATOMIC_RELAXED);
        ++g_motion_hook.flushed;
    }

    ++g_motion_hook.executed;
    const uintptr_t slot_off = (uintptr_t)g_motion_hook.vtable_slot;
    OrigDirectApplyMotionFn fn = *(const OrigDirectApplyMotionFn*)(vtable + slot_off);
    const uintptr_t mi = *(const uintptr_t*)(vtable + slot_off + sizeof(uintptr_t));
    fn(mc, &total, total_dt, mi);
}

PERFOPT_API int32_t perfopt_motion_hook_install(
    uintptr_t player_late_base,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    int32_t mc_player_off,
    int32_t mc_motion_off,
    int32_t mc_dt_off)
{
#ifndef _WIN32
    (void)player_late_base; (void)scan_start_off; (void)scan_end_off;
    (void)mc_player_off; (void)mc_motion_off; (void)mc_dt_off;
    return 0;
#else
    (void)kMotionPatchDesc;
    if (player_late_base == 0 || scan_end_off < scan_start_off
        || mc_player_off <= 0 || mc_motion_off <= 0 || mc_dt_off <= 0)
    {
        return 0;
    }

    if (g_motion_hook.installed) {
        if (g_motion_hook.late_update_base == player_late_base) {
            return 1;
        }
        perfopt_motion_hook_uninstall();
    }

    uintptr_t matched_patch = 0;
    uint32_t matched_slot = 0;
    int match_count = 0;
    for (uint32_t off = scan_start_off; off + 29u <= scan_end_off; ++off) {
        const uint8_t* p = (const uint8_t*)(player_late_base + (uintptr_t)off);
        if (p[0] == 0x49u && p[1] == 0x8Bu && p[2] == 0x81u
            && p[7] == 0x4Du && p[8] == 0x8Bu && p[9] == 0x89u
            && p[14] == 0xF3u && p[15] == 0x0Fu && p[16] == 0x10u && p[17] == 0x91u
            && p[22] == 0x48u && p[23] == 0x8Du && p[24] == 0x54u && p[25] == 0x24u
            && p[27] == 0xFFu && p[28] == 0xD0u)
        {
            uint32_t s1 = 0, s2 = 0, dt_off = 0;
            memcpy(&s1, p + 3u, sizeof(uint32_t));
            memcpy(&s2, p + 10u, sizeof(uint32_t));
            memcpy(&dt_off, p + 18u, sizeof(uint32_t));
            if (s1 >= 0x100u && s2 == s1 + 8u && dt_off == (uint32_t)mc_dt_off) {
                matched_patch = (uintptr_t)p;
                matched_slot = s1;
                ++match_count;
            }
        }
    }

    if (match_count != 1 || matched_patch == 0) {
        return 0;
    }

    const uintptr_t next_ip = matched_patch + 8u;
    void* stub_page = perfopt_alloc_near_executable_page(next_ip);
    if (stub_page == NULL) {
        return 0;
    }

    const intptr_t new_rel = (intptr_t)(uintptr_t)stub_page - (intptr_t)next_ip;
    if (new_rel < (intptr_t)INT32_MIN || new_rel > (intptr_t)INT32_MAX) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }
    const int32_t rel32 = (int32_t)new_rel;

    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        128u,
        perfopt_stub_direct_tail_start,
        perfopt_stub_direct_tail_end,
        (uint64_t)(uintptr_t)&g_motion_hook.hdr);
    if (s == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_motion_hook.hdr, 0, sizeof(g_motion_hook.hdr));
    g_motion_hook.hdr.enabled = 1;
    g_motion_hook.hdr.dispatch_fn = (uintptr_t)&motion_dispatch;

    g_motion_hook.skipped = 0;
    g_motion_hook.executed = 0;
    g_motion_hook.flushed = 0;
    g_motion_hook.pending_count = 0;
    g_motion_hook.vtable_slot = matched_slot;
    g_motion_hook.mc_player_off = mc_player_off;
    g_motion_hook.mc_motion_off = mc_motion_off;
    g_motion_hook.mc_dt_off = mc_dt_off;
    g_motion_hook.late_update_base = player_late_base;
    g_motion_hook.patch_site = matched_patch;
    g_motion_hook.stub_page = stub_page;
    g_motion_hook.stub_bytes = s;

    uint8_t patch[29];
    memset(patch, 0x90, sizeof(patch));
    patch[0] = 0x4Cu; patch[1] = 0x89u; patch[2] = 0xCAu; /* mov rdx, r9 */
    patch[3] = 0xE8u;
    memcpy(patch + 4u, &rel32, sizeof(int32_t));

    if (!perfopt_stub_finalize_rx(stub_page, s)
        || !perfopt_patch_bytes_rw(matched_patch, patch, 29u, g_motion_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_motion_hook.stub_page = NULL;
        g_motion_hook.stub_bytes = 0;
        return 0;
    }

    g_motion_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_motion_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_motion_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_motion_hook_is_installed(void) {
    return g_motion_hook.installed;
}

PERFOPT_API int32_t perfopt_motion_hook_is_enabled(void) {
    return __atomic_load_n(&g_motion_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_motion_hook_set_skip_combat(int32_t skip_combat) {
    __atomic_store_n(&g_motion_hook.skip_combat, skip_combat ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_motion_hook_get_skip_combat(void) {
    return __atomic_load_n(&g_motion_hook.skip_combat, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_motion_hook_get_stats(
    uint64_t* out_skipped,
    uint64_t* out_executed,
    uint64_t* out_flushed,
    uintptr_t* out_site)
{
    if (out_skipped != NULL) *out_skipped = g_motion_hook.skipped;
    if (out_executed != NULL) *out_executed = g_motion_hook.executed;
    if (out_flushed != NULL) *out_flushed = g_motion_hook.flushed;
    if (out_site != NULL) *out_site = g_motion_hook.patch_site;
}

PERFOPT_API void perfopt_motion_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_motion_hook.installed ? (uintptr_t)g_motion_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_motion_hook.installed ? g_motion_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_motion_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_motion_hook.installed) return;
    __atomic_store_n(&g_motion_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_motion_hook.patch_site, g_motion_hook.orig_bytes, 29u);
    g_motion_hook.patch_site = 0;
    g_motion_hook.late_update_base = 0;
    g_motion_hook.installed = 0;
    g_motion_hook.stub_bytes = 0;
    perfopt_bot_late_motion_on_clear();
    if (g_motion_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_motion_hook.stub_page);
        g_motion_hook.stub_page = NULL;
    }
#endif
}

/* ============================================================================
 * 20A: EFT.MovementContext.LimitMotionXZ(ref Vector3, float, float) Strider
 *
 * 11B non-RIP prologue hook via `perfopt_stub_prologue_tail`. Always preserves
 * exact `mc->Velocity` (`motion / dt`) and runs 100% for LocalPlayer, prone AI,
 * close (<=8m) AI, and moving visible combat AI; strides occluded (1/4, 1/8
 * static) and >8m non-combat (1/2, 1/4 static) AI to skip ColliderExtrusion
 * penetration passes.
 * ============================================================================ */

#define LM_PROLOGUE_LEN         11u
#define LM_BODY_SCAN_END        400u
#define LM_STUB_MAX_BYTES       128u
#define LM_DISP8_MAX            0x7F
#define LM_PRONE_COLLIDER_ENUM  1u
#define LM_MIN_DT               1e-6f
#define LM_STATIC_MOTION_SQ     1e-6f
#define LM_STRIDE_MASK_HALF     1u
#define LM_STRIDE_MASK_QUARTER  3u
#define LM_STRIDE_MASK_EIGHTH   7u
#define LM_STRIDE_MASK_SIXTEENTH 15u

static const PerfOptPatchDesc kLimitMotionPatchDesc = {
    "LimitMotionXzBudget (20A)",
    "EFT.MovementContext.LimitMotionXZ(ref Vector3, float, float)",
    "11B non-RIP prologue trampoline via perfopt_stub_prologue_tail; preserves Velocity & prone/close AI.",
    LM_PROLOGUE_LEN
};

typedef void (*OrigLimitMotionXzFn)(
    uintptr_t mc,
    PerfOptVec3* motion,
    float deltaTime,
    float threshold,
    uintptr_t method_info);

typedef struct LimitMotionHookState {
    PerfOptStubHeader hdr;      /* hdr.enabled mirrored, hdr.dispatch_fn=limit_motion_dispatch, hdr.orig_target=trampoline */
    uint64_t skipped;
    uint64_t executed;
    int32_t installed;
    int32_t mc_player_off;
    int32_t mc_vel_off;
    int32_t player_ovmgr_off;
    int32_t ovmgr_prone_off;
    uint32_t stub_bytes;
    uintptr_t fn_base;
    void* stub_page;
    uint8_t orig_bytes[11];
    uint8_t pad1[5];
} LimitMotionHookState;

static LimitMotionHookState g_lm_hook = { 0 };

static void limit_motion_xz_dispatch(
    uintptr_t mc,
    PerfOptVec3* motion,
    float deltaTime,
    float threshold,
    uintptr_t method_info)
{
    OrigLimitMotionXzFn orig = (OrigLimitMotionXzFn)g_lm_hook.hdr.orig_target;
    if (mc == 0 || motion == NULL || deltaTime <= LM_MIN_DT
        || __atomic_load_n(&g_lm_hook.hdr.enabled, __ATOMIC_ACQUIRE) == 0)
    {
        ++g_lm_hook.executed;
        orig(mc, motion, deltaTime, threshold, method_info);
        return;
    }

    const uintptr_t player = *(const uintptr_t*)(mc + (uintptr_t)g_lm_hook.mc_player_off);
    const BotOccludedSlot* bslot = perfopt_bot_late_find_slot(player);
    if (bslot == NULL || (bslot->flags & BOT_LATE_FLAG_AI) == 0) {
        /* LocalPlayer or non-tracked entity: 100% full execution */
        ++g_lm_hook.executed;
        orig(mc, motion, deltaTime, threshold, method_info);
        return;
    }

    const uintptr_t ovmgr = *(const uintptr_t*)(player + (uintptr_t)g_lm_hook.player_ovmgr_off);
    if (ovmgr == 0
        || *(const uintptr_t*)(ovmgr + PERFOPT_UNITY_CACHED_PTR_OFFSET) == 0
        || *(const uint32_t*)(ovmgr + (uintptr_t)g_lm_hook.ovmgr_prone_off) == LM_PRONE_COLLIDER_ENUM)
    {
        /* Uninitialized/null or Prone AI: fail-open 100% execution */
        ++g_lm_hook.executed;
        orig(mc, motion, deltaTime, threshold, method_info);
        return;
    }

    const uint8_t fl = bslot->flags;
    const float m_sq = motion->x * motion->x + motion->y * motion->y + motion->z * motion->z;
    const int is_static = (m_sq < LM_STATIC_MOTION_SQ);
    const int32_t bounded = perfopt_bot_late_get_bounded_combat();
    uint32_t stride_mask = 0u;
    if ((fl & BOT_LATE_FLAG_OCCLUDED) != 0) {
        stride_mask = is_static ? LM_STRIDE_MASK_SIXTEENTH : LM_STRIDE_MASK_EIGHTH;
    } else if ((fl & BOT_LATE_FLAG_DIST_GT_8M) != 0) {
        if ((fl & BOT_LATE_FLAG_COMBAT) == 0) {
            stride_mask = is_static ? LM_STRIDE_MASK_EIGHTH : LM_STRIDE_MASK_QUARTER;
        } else if (bounded && (fl & BOT_LATE_FLAG_DIST_GE_30M) != 0) {
            stride_mask = is_static ? LM_STRIDE_MASK_EIGHTH : LM_STRIDE_MASK_QUARTER;
        } else if (bounded && (fl & BOT_LATE_FLAG_DIST_GE_15M) != 0) {
            stride_mask = is_static ? LM_STRIDE_MASK_QUARTER : LM_STRIDE_MASK_HALF;
        } else if (is_static) {
            stride_mask = LM_STRIDE_MASK_QUARTER;
        }
    } else if (is_static && (fl & BOT_LATE_FLAG_COMBAT) == 0) {
        stride_mask = LM_STRIDE_MASK_HALF;
    }

    if (stride_mask != 0u) {
        const uint32_t frame = perfopt_bot_late_get_frame();
        int should_skip = 0;
        if (perfopt_clock_is_active() != 0u) {
            const uint64_t now_us = perfopt_effective_clock_us((int32_t)frame);
            const uint32_t dt_us = perfopt_effective_dt_us();
            const uint32_t period_us = (stride_mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US;
            should_skip = !perfopt_wall_hz_should_run(now_us, dt_us, player, period_us);
        } else {
            should_skip = ((((uint32_t)bslot->bucket + frame) & stride_mask) != 0u) ? 1 : 0;
        }
        if (should_skip) {
            float* vel = (float*)(mc + (uintptr_t)g_lm_hook.mc_vel_off);
            vel[0] = motion->x / deltaTime;
            vel[1] = motion->y / deltaTime;
            vel[2] = motion->z / deltaTime;
            ++g_lm_hook.skipped;
            return;
        }
    }

    ++g_lm_hook.executed;
    orig(mc, motion, deltaTime, threshold, method_info);
}

PERFOPT_API int32_t perfopt_install_limit_motion_hook(
    uintptr_t fn_addr,
    int32_t mc_player_off,
    int32_t mc_vel_off,
    int32_t player_ovmgr_off,
    int32_t ovmgr_prone_off,
    uintptr_t* out_site)
{
    if (out_site != NULL) *out_site = 0;
#ifndef _WIN32
    (void)fn_addr; (void)mc_player_off; (void)mc_vel_off;
    (void)player_ovmgr_off; (void)ovmgr_prone_off;
    return 0;
#else
    (void)kLimitMotionPatchDesc;
    if (fn_addr == 0 || mc_player_off <= 0 || mc_player_off > LM_DISP8_MAX
        || mc_vel_off <= 0 || player_ovmgr_off <= 0
        || ovmgr_prone_off <= 0 || ovmgr_prone_off > LM_DISP8_MAX)
    {
        return 0;
    }

    if (g_lm_hook.installed) {
        if (g_lm_hook.fn_base == fn_addr) {
            if (out_site != NULL) *out_site = fn_addr;
            return 1;
        }
        perfopt_uninstall_limit_motion_hook();
    }

    static const uint8_t kLmPrologue[LM_PROLOGUE_LEN] = {
        0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,  /* mov [rsp+0x10], rbx */
        0x48u, 0x89u, 0x74u, 0x24u, 0x18u,  /* mov [rsp+0x18], rsi */
        0x57u                               /* push rdi */
    };
    const uint8_t* fn_bytes = (const uint8_t*)fn_addr;
    if (memcmp(fn_bytes, kLmPrologue, LM_PROLOGUE_LEN) != 0) {
        return 0;
    }

    /* Fail-closed verification that the exact hardcoded/passed offsets exist in LimitMotionXZ body */
    const uint8_t pat_player[4] = { 0x48u, 0x8Bu, 0x5Fu, (uint8_t)mc_player_off };
    uint8_t pat_vel[8] = { 0xF2u, 0x0Fu, 0x11u, 0x9Fu, 0, 0, 0, 0 };
    memcpy(pat_vel + 4u, &mc_vel_off, 4u);
    uint8_t pat_ovmgr[7] = { 0x48u, 0x8Bu, 0x9Bu, 0, 0, 0, 0 };
    memcpy(pat_ovmgr + 3u, &player_ovmgr_off, 4u);
    const uint8_t pat_prone[4] = { 0x83u, 0x7Bu, (uint8_t)ovmgr_prone_off, (uint8_t)LM_PRONE_COLLIDER_ENUM };

    int has_player = 0, has_vel = 0, has_ovmgr = 0, has_prone = 0;
    for (uint32_t i = LM_PROLOGUE_LEN; i + 8u <= LM_BODY_SCAN_END; ++i) {
        if (memcmp(fn_bytes + i, pat_player, 4u) == 0) has_player = 1;
        if (memcmp(fn_bytes + i, pat_vel, 8u) == 0) has_vel = 1;
        if (memcmp(fn_bytes + i, pat_ovmgr, 7u) == 0) has_ovmgr = 1;
        if (memcmp(fn_bytes + i, pat_prone, 4u) == 0) has_prone = 1;
    }
    if (!has_player || !has_vel || !has_ovmgr || !has_prone) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(fn_addr + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        LM_STUB_MAX_BYTES,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_lm_hook.hdr);
    if (s == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t t = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        LM_STUB_MAX_BYTES,
        fn_bytes,
        LM_PROLOGUE_LEN,
        fn_addr + LM_PROLOGUE_LEN);
    if (t == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_lm_hook.hdr, 0, sizeof(g_lm_hook.hdr));
    g_lm_hook.hdr.enabled = 1;
    g_lm_hook.hdr.dispatch_fn = (uintptr_t)&limit_motion_xz_dispatch;
    g_lm_hook.hdr.orig_target = (uintptr_t)stub_page + tramp_off;

    g_lm_hook.skipped = 0;
    g_lm_hook.executed = 0;
    g_lm_hook.mc_player_off = mc_player_off;
    g_lm_hook.mc_vel_off = mc_vel_off;
    g_lm_hook.player_ovmgr_off = player_ovmgr_off;
    g_lm_hook.ovmgr_prone_off = ovmgr_prone_off;
    g_lm_hook.fn_base = fn_addr;
    g_lm_hook.stub_page = stub_page;
    g_lm_hook.stub_bytes = tramp_off + t;

    if (!perfopt_stub_finalize_rx(stub_page, g_lm_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(fn_addr, stub_page, LM_PROLOGUE_LEN, g_lm_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_lm_hook.stub_page = NULL;
        g_lm_hook.stub_bytes = 0;
        return 0;
    }

    g_lm_hook.installed = 1;
    if (out_site != NULL) *out_site = fn_addr;
    return 1;
#endif
}

PERFOPT_API void perfopt_set_limit_motion_enabled(int32_t enabled) {
    __atomic_store_n(&g_lm_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_limit_motion_is_installed(void) {
    return g_lm_hook.installed;
}

PERFOPT_API int32_t perfopt_limit_motion_is_enabled(void) {
    return __atomic_load_n(&g_lm_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_get_limit_motion_stats(uint64_t* out_skipped, uint64_t* out_executed) {
    if (out_skipped != NULL) *out_skipped = g_lm_hook.skipped;
    if (out_executed != NULL) *out_executed = g_lm_hook.executed;
}

PERFOPT_API void perfopt_limit_motion_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_lm_hook.installed ? (uintptr_t)g_lm_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_lm_hook.installed ? g_lm_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_uninstall_limit_motion_hook(void) {
#ifdef _WIN32
    if (!g_lm_hook.installed) return;
    __atomic_store_n(&g_lm_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_lm_hook.fn_base, g_lm_hook.orig_bytes, LM_PROLOGUE_LEN);
    g_lm_hook.fn_base = 0;
    g_lm_hook.installed = 0;
    g_lm_hook.stub_bytes = 0;
    if (g_lm_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_lm_hook.stub_page);
        g_lm_hook.stub_page = NULL;
    }
#endif
}
