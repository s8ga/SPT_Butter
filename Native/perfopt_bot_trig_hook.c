#define PERFOPT_BUILD_DLL
#include "perfopt_bot_late_internal.h"
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * 13B-2 + 15D + 17A + 19B: Player.UpdateTriggerColliderSearcher Native Budgeter
 *
 * Patches the exact 10B non-RIP-relative prologue of
 * `EFT.Player.UpdateTriggerColliderSearcher(float deltaTime, bool isCloseToCamera)`
 * using `perfopt_stub_prologue_void_gate`:
 *   - 13B-2: Occluded non-combat AI runs 1/16 (~6-10 Hz); visible/combat AI 1/4 (~25-30 Hz).
 *   - 15D:   Local player runs 1/2 (50-65 Hz) for multi-meter trigger zones.
 *   - 17A:   Local-player static gate (moved <=2cm, turned <=0.3deg, stance unchanged).
 *   - 19B:   Visible non-combat >8m AI 1/8 (~15 Hz) + stationary AI <=4cm within 32f.
 * ============================================================================ */

static const PerfOptPatchDesc kTrigPatchDesc = {
    "TriggerSearcherBudget (13B-2/15D/17A/19B)",
    "EFT.Player.UpdateTriggerColliderSearcher(float, bool)",
    "10B non-RIP prologue trampoline via perfopt_stub_prologue_void_gate; all gates fail open.",
    10u
};

#define TRIG_LOCAL_POS_TOL_SQ   (0.02f * 0.02f)
#define TRIG_LOCAL_ROT_TOL_DEG  0.3f
#define TRIG_LOCAL_POSE_TOL     0.05f

#define TRIG_BOT_POS_SLOTS      256u
#define TRIG_BOT_POS_MASK       (TRIG_BOT_POS_SLOTS - 1u)
#define TRIG_BOT_POS_PROBE      8u
#define TRIG_AI_POS_TOL_SQ      (0.04f * 0.04f)

typedef struct TrigLocalStatic {
    uintptr_t player_ptr;
    uint64_t last_exec_us;
    float px, py, pz;
    float yaw, pitch;
    float pose;
    uint8_t valid;
    uint8_t pad[3];
} TrigLocalStatic;

typedef struct TrigBotPosSlot {
    uintptr_t player_ptr;
    uint64_t last_exec_us;
    float px, py, pz;
    uint8_t valid;
    uint8_t pad[3];
} TrigBotPosSlot;

typedef struct TrigHookState {
    PerfOptStubHeader hdr;         /* dispatch=trig_should_skip, orig_target=trampoline, fast_counter=executed */
    uint64_t skipped;
    uint64_t local_static_skipped;
    uint64_t ai_static_skipped;
    int32_t installed;
    int32_t local_half_rate;
    int32_t local_static_max_age;
    int32_t ai_static_max_age;
    int32_t player_mc_off;
    int32_t mc_prev_pos_off;
    int32_t mc_rot_off;
    int32_t mc_pose_off;
    uint32_t stub_bytes;
    uint32_t pad0;
    uintptr_t target_base;
    void* stub_page;
    uintptr_t local_player_ptr;
    uint8_t orig_bytes[10];
    uint8_t pad1[6];
    TrigLocalStatic local;
} TrigHookState;

static TrigHookState g_trig_hook = {
    .local_half_rate = 1,
    .local_static_max_age = 0,
    .ai_static_max_age = 0
};

static TrigBotPosSlot g_trig_bot_pos[TRIG_BOT_POS_SLOTS];

void perfopt_bot_late_trig_on_clear(void) {
    g_trig_hook.local.valid = 0;
    memset(g_trig_bot_pos, 0, sizeof(g_trig_bot_pos));
}

static inline float perfopt_fabs(float v) {
    return (v < 0.0f) ? -v : v;
}

static inline int32_t trig_read_player_pos(
    uintptr_t player_ptr,
    float* out_x,
    float* out_y,
    float* out_z,
    uintptr_t* out_mc)
{
    if (player_ptr == 0 || g_trig_hook.player_mc_off <= 0 || g_trig_hook.mc_prev_pos_off <= 0) {
        return 0;
    }
    const uintptr_t mc = *(const uintptr_t*)(player_ptr + (uintptr_t)g_trig_hook.player_mc_off);
    if (mc == 0) {
        return 0;
    }
    const float* pp = (const float*)(mc + (uintptr_t)g_trig_hook.mc_prev_pos_off);
    *out_x = pp[0];
    *out_y = pp[1];
    *out_z = pp[2];
    if (out_mc != NULL) {
        *out_mc = mc;
    }
    return 1;
}

static int32_t trig_read_local_pose(uintptr_t player_ptr, TrigLocalStatic* out) {
    if (g_trig_hook.mc_rot_off <= 0 || g_trig_hook.mc_pose_off <= 0) {
        return 0;
    }
    uintptr_t mc = 0;
    if (!trig_read_player_pos(player_ptr, &out->px, &out->py, &out->pz, &mc)) {
        return 0;
    }
    const float* rt = (const float*)(mc + (uintptr_t)g_trig_hook.mc_rot_off);
    out->player_ptr = player_ptr;
    out->yaw = rt[0];
    out->pitch = rt[1];
    out->pose = *(const float*)(mc + (uintptr_t)g_trig_hook.mc_pose_off);
    return 1;
}

static int32_t trig_local_static_should_skip(uintptr_t player_ptr, uint64_t now_us) {
    const int32_t max_age = __atomic_load_n(&g_trig_hook.local_static_max_age, __ATOMIC_RELAXED);
    if (max_age <= 0 || player_ptr == 0) return 0;
    const TrigLocalStatic* r = &g_trig_hook.local;
    if (r->valid == 0 || r->player_ptr != player_ptr) return 0;
    const uint64_t ttl_us = (uint64_t)max_age * PERFOPT_FRAME_REF_US;
    if (now_us <= r->last_exec_us || (now_us - r->last_exec_us) > ttl_us) return 0;

    TrigLocalStatic cur;
    memset(&cur, 0, sizeof(cur));
    if (!trig_read_local_pose(player_ptr, &cur)) return 0;

    const float dx = cur.px - r->px, dy = cur.py - r->py, dz = cur.pz - r->pz;
    if (dx * dx + dy * dy + dz * dz > TRIG_LOCAL_POS_TOL_SQ) return 0;

    float dyaw = perfopt_fabs(cur.yaw - r->yaw);
    if (dyaw > 180.0f) dyaw = 360.0f - dyaw;
    if (dyaw > TRIG_LOCAL_ROT_TOL_DEG || perfopt_fabs(cur.pitch - r->pitch) > TRIG_LOCAL_ROT_TOL_DEG) return 0;
    if (perfopt_fabs(cur.pose - r->pose) > TRIG_LOCAL_POSE_TOL) return 0;
    return 1;
}

static void trig_local_static_record(uintptr_t player_ptr, uint64_t now_us) {
    if (__atomic_load_n(&g_trig_hook.local_static_max_age, __ATOMIC_RELAXED) <= 0 || player_ptr == 0) return;
    TrigLocalStatic cur;
    memset(&cur, 0, sizeof(cur));
    if (!trig_read_local_pose(player_ptr, &cur)) return;
    cur.last_exec_us = now_us;
    cur.valid = 1u;
    g_trig_hook.local = cur;
}

static TrigBotPosSlot* trig_bot_pos_find(uintptr_t player_ptr, int create, uint64_t now_us) {
    const uint32_t start = perfopt_hash_key_u64((uint64_t)player_ptr, TRIG_BOT_POS_MASK);
    TrigBotPosSlot* empty_slot = NULL;
    TrigBotPosSlot* oldest_slot = NULL;
    uint64_t oldest_age = 0u;
    for (uint32_t p = 0; p < TRIG_BOT_POS_PROBE; ++p) {
        TrigBotPosSlot* cand = &g_trig_bot_pos[(start + p) & TRIG_BOT_POS_MASK];
        if (cand->valid && cand->player_ptr == player_ptr) {
            return cand;
        }
        if (!cand->valid || cand->player_ptr == 0) {
            if (empty_slot == NULL) empty_slot = cand;
        } else {
            const uint64_t age = now_us - cand->last_exec_us;
            if (oldest_slot == NULL || age > oldest_age) {
                oldest_slot = cand;
                oldest_age = age;
            }
        }
    }
    if (!create) return NULL;
    TrigBotPosSlot* dst = (empty_slot != NULL) ? empty_slot : oldest_slot;
    if (dst != NULL) {
        dst->player_ptr = player_ptr;
        dst->valid = 0u;
    }
    return dst;
}

static int32_t trig_ai_static_hit(
    uintptr_t player_ptr,
    uint64_t now_us,
    int32_t max_age,
    float px,
    float py,
    float pz)
{
    TrigBotPosSlot* s = trig_bot_pos_find(player_ptr, 0, now_us);
    if (s == NULL || !s->valid) return 0;
    const uint64_t ttl_us = (uint64_t)max_age * PERFOPT_FRAME_REF_US;
    if (now_us <= s->last_exec_us || (now_us - s->last_exec_us) > ttl_us) return 0;
    const float dx = px - s->px;
    const float dy = py - s->py;
    const float dz = pz - s->pz;
    return (dx * dx + dy * dy + dz * dz <= TRIG_AI_POS_TOL_SQ) ? 1 : 0;
}

static void trig_ai_static_record(uintptr_t player_ptr, uint64_t now_us, float px, float py, float pz) {
    TrigBotPosSlot* s = trig_bot_pos_find(player_ptr, 1, now_us);
    if (s == NULL) return;
    s->player_ptr = player_ptr;
    s->px = px;
    s->py = py;
    s->pz = pz;
    s->last_exec_us = now_us;
    s->valid = 1u;
}

static int32_t trig_should_skip(uintptr_t player_ptr) {
    const uint32_t frame = perfopt_bot_late_get_frame();
    const uint64_t now_us = perfopt_effective_clock_us((int32_t)frame);
    const uint32_t dt_us = perfopt_effective_dt_us();
    const int use_wall = (perfopt_clock_is_active() != 0u);
    const BotOccludedSlot* slot = perfopt_bot_late_find_slot(player_ptr);
    if (slot != NULL && (slot->flags & (BOT_LATE_FLAG_AI | BOT_LATE_FLAG_OCCLUDED)) != 0) {
        const uint8_t fl = slot->flags;
        const int32_t ai_max_age = __atomic_load_n(&g_trig_hook.ai_static_max_age, __ATOMIC_RELAXED);
        uint32_t stride_mask = 3u;
        if ((fl & BOT_LATE_FLAG_OCCLUDED) != 0 && (fl & BOT_LATE_FLAG_COMBAT) == 0) {
            stride_mask = 15u;
        } else if ((fl & BOT_LATE_FLAG_COMBAT) != 0 && perfopt_bot_late_get_bounded_combat() != 0) {
            if ((((fl & BOT_LATE_FLAG_OCCLUDED) != 0 && (fl & BOT_LATE_FLAG_DIST_GE_15M) != 0))
                || ((fl & BOT_LATE_FLAG_DIST_GE_30M) != 0))
            {
                stride_mask = 7u;
            }
        } else if (ai_max_age > 0 && (fl & BOT_LATE_FLAG_DIST_GT_8M) != 0 && (fl & BOT_LATE_FLAG_COMBAT) == 0) {
            stride_mask = 7u;
        }
        const int run_cadence = use_wall
            ? perfopt_wall_hz_should_run(now_us, dt_us, player_ptr, (stride_mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US)
            : (((((uint32_t)slot->bucket + frame) & stride_mask) == 0u) ? 1 : 0);
        if (!run_cadence) {
            ++g_trig_hook.skipped;
            return 1;
        }
        if (ai_max_age > 0) {
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            if (trig_read_player_pos(player_ptr, &px, &py, &pz, NULL)) {
                if (trig_ai_static_hit(player_ptr, now_us, ai_max_age, px, py, pz)) {
                    ++g_trig_hook.ai_static_skipped;
                    ++g_trig_hook.skipped;
                    return 1;
                }
                trig_ai_static_record(player_ptr, now_us, px, py, pz);
            }
        }
        ++g_trig_hook.hdr.fast_counter;
        return 0;
    } else {
        const uintptr_t local_ptr = __atomic_load_n(&g_trig_hook.local_player_ptr, __ATOMIC_RELAXED);
        if (local_ptr != 0u && player_ptr != local_ptr) {
            /* Non-local, non-bot player (e.g. Fika ObservedPlayer): execute cleanly without clobbering g_trig_hook.local. */
            ++g_trig_hook.hdr.fast_counter;
            return 0;
        }
        if (trig_local_static_should_skip(player_ptr, now_us)) {
            ++g_trig_hook.local_static_skipped;
            ++g_trig_hook.skipped;
            return 1;
        } else if (__atomic_load_n(&g_trig_hook.local_half_rate, __ATOMIC_RELAXED) != 0) {
            const int run_local = use_wall
                ? perfopt_wall_hz_should_run(now_us, dt_us, player_ptr, 2u * (uint32_t)PERFOPT_FRAME_REF_US)
                : (((frame & 1u) == 0u) ? 1 : 0);
            if (!run_local) {
                ++g_trig_hook.skipped;
                return 1;
            }
        }
    }
    ++g_trig_hook.hdr.fast_counter;
    trig_local_static_record(player_ptr, now_us);
    return 0;
}

PERFOPT_API int32_t perfopt_trig_budget_hook_install(uintptr_t update_trig_base) {
#ifndef _WIN32
    (void)update_trig_base;
    return 0;
#else
    (void)kTrigPatchDesc;
    if (update_trig_base == 0) {
        return 0;
    }
    if (g_trig_hook.installed) {
        if (g_trig_hook.target_base == update_trig_base) {
            return 1;
        }
        perfopt_trig_budget_hook_uninstall();
    }

    const uint8_t* fn = (const uint8_t*)update_trig_base;
    if (!(fn[0] == 0x48u && fn[1] == 0x89u && fn[2] == 0x5Cu && fn[3] == 0x24u && fn[4] == 0x08u
          && fn[5] == 0x57u
          && fn[6] == 0x48u && fn[7] == 0x83u && fn[8] == 0xECu))
    {
        return 0;
    }
    int found_mov_rbx_rcx = 0;
    for (uint32_t off = 10u; off + 3u <= 0x30u; ++off) {
        if (fn[off] == 0x48u && fn[off + 1u] == 0x8Bu && fn[off + 2u] == 0xD9u) {
            found_mov_rbx_rcx = 1;
            break;
        }
    }
    if (!found_mov_rbx_rcx) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(update_trig_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind2(
        (uint8_t*)stub_page,
        192u,
        perfopt_stub_prologue_void_gate_relay_start,
        perfopt_stub_prologue_void_gate_relay_end,
        (uint64_t)(uintptr_t)&g_trig_hook.hdr,
        (uint64_t)(uintptr_t)&perfopt_void_gate_static_body);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        10u,
        update_trig_base + 10u);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_trig_hook.hdr, 0, sizeof(g_trig_hook.hdr));
    g_trig_hook.hdr.enabled = 1;
    g_trig_hook.hdr.dispatch_fn = (uintptr_t)&trig_should_skip;
    g_trig_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_trig_hook.skipped = 0;
    g_trig_hook.local_static_skipped = 0;
    g_trig_hook.ai_static_skipped = 0;
    perfopt_bot_late_trig_on_clear();
    g_trig_hook.target_base = update_trig_base;
    g_trig_hook.stub_page = stub_page;
    g_trig_hook.stub_bytes = tramp_off + tramp_len;

    if (!perfopt_stub_finalize_rx(stub_page, g_trig_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(update_trig_base, stub_page, 10u, g_trig_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_trig_hook.stub_page = NULL;
        g_trig_hook.stub_bytes = 0;
        return 0;
    }

    g_trig_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_trig_budget_hook_set_enabled(int32_t enabled) {
    if (!enabled) perfopt_bot_late_trig_on_clear();
    __atomic_store_n(&g_trig_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_trig_budget_hook_set_local_half_rate(int32_t enabled) {
    __atomic_store_n(&g_trig_hook.local_half_rate, enabled ? 1 : 0, __ATOMIC_RELAXED);
}

PERFOPT_API int32_t perfopt_trig_budget_hook_get_local_half_rate(void) {
    return __atomic_load_n(&g_trig_hook.local_half_rate, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_trig_budget_hook_set_local_static(
    int32_t max_age_frames,
    int32_t player_mc_off,
    int32_t mc_prev_pos_off,
    int32_t mc_rot_off,
    int32_t mc_pose_off)
{
    if (max_age_frames < 0) max_age_frames = 0;
    if (max_age_frames > 64) max_age_frames = 64;
    g_trig_hook.player_mc_off = player_mc_off;
    g_trig_hook.mc_prev_pos_off = mc_prev_pos_off;
    g_trig_hook.mc_rot_off = mc_rot_off;
    g_trig_hook.mc_pose_off = mc_pose_off;
    g_trig_hook.local.valid = 0;
    __atomic_store_n(&g_trig_hook.local_static_max_age, max_age_frames, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_trig_budget_hook_get_local_static_max_age(void) {
    return __atomic_load_n(&g_trig_hook.local_static_max_age, __ATOMIC_ACQUIRE);
}

PERFOPT_API int32_t perfopt_trig_budget_hook_local_static_ready(void) {
    return (g_trig_hook.player_mc_off > 0 && g_trig_hook.mc_prev_pos_off > 0
            && g_trig_hook.mc_rot_off > 0 && g_trig_hook.mc_pose_off > 0) ? 1 : 0;
}

PERFOPT_API void perfopt_trig_budget_hook_get_local_static_stats(uint64_t* out_static_skipped) {
    if (out_static_skipped != NULL) *out_static_skipped = g_trig_hook.local_static_skipped;
}

PERFOPT_API void perfopt_trig_budget_hook_set_ai_static_max_age(int32_t max_age_frames) {
    if (max_age_frames < 0) max_age_frames = 0;
    if (max_age_frames > 120) max_age_frames = 120;
    if (max_age_frames == 0) {
        memset(g_trig_bot_pos, 0, sizeof(g_trig_bot_pos));
    }
    __atomic_store_n(&g_trig_hook.ai_static_max_age, max_age_frames, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_trig_budget_hook_get_ai_static_max_age(void) {
    return __atomic_load_n(&g_trig_hook.ai_static_max_age, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_trig_budget_hook_get_ai_static_stats(uint64_t* out_ai_static_skipped) {
    if (out_ai_static_skipped != NULL) *out_ai_static_skipped = g_trig_hook.ai_static_skipped;
}

PERFOPT_API void perfopt_trig_budget_hook_set_local_player(uintptr_t player_ptr) {
    if (g_trig_hook.local.player_ptr != player_ptr) {
        g_trig_hook.local.valid = 0;
    }
    __atomic_store_n(&g_trig_hook.local_player_ptr, player_ptr, __ATOMIC_RELEASE);
}

PERFOPT_API uintptr_t perfopt_trig_budget_hook_get_local_player(void) {
    return __atomic_load_n(&g_trig_hook.local_player_ptr, __ATOMIC_ACQUIRE);
}

PERFOPT_API int32_t perfopt_trig_budget_hook_is_installed(void) {
    return g_trig_hook.installed;
}

PERFOPT_API int32_t perfopt_trig_budget_hook_is_enabled(void) {
    return __atomic_load_n(&g_trig_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_trig_budget_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site) {
    if (out_skipped != NULL) *out_skipped = g_trig_hook.skipped;
    if (out_executed != NULL) *out_executed = g_trig_hook.hdr.fast_counter;
    if (out_site != NULL) *out_site = g_trig_hook.target_base;
}

PERFOPT_API void perfopt_trig_budget_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_trig_hook.installed ? (uintptr_t)g_trig_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_trig_hook.installed ? g_trig_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_trig_budget_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_trig_hook.installed) return;
    __atomic_store_n(&g_trig_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_bot_late_trig_on_clear();
    perfopt_unpatch_bytes_rw(g_trig_hook.target_base, g_trig_hook.orig_bytes, 10u);
    g_trig_hook.target_base = 0;
    g_trig_hook.installed = 0;
    g_trig_hook.stub_bytes = 0;
    if (g_trig_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_trig_hook.stub_page);
        g_trig_hook.stub_page = NULL;
    }
#endif
}
