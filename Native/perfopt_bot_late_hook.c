#define PERFOPT_BUILD_DLL
#include "perfopt_bot_late_internal.h"
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Central AI Late-Tick Table + WOV (11B-1/13B-1) + VisualPass (14B-2) + IK (15A)
 *
 * TriggerSearcher budgeting (13B-2/15D/17A/19B) lives in `perfopt_bot_trig_hook.c`.
 * DirectApplyMotion lossless accumulation (14B-1) lives in `perfopt_bot_motion_hook.c`.
 * All hook states begin with ABI-locked PerfOptStubHeader and query the shared BotOccludedSlot table.
 * ============================================================================ */

static const PerfOptPatchDesc kWovPatchDesc = {
    "WeaponOverlappingBudget (11B-1/13B-1)",
    "EFT.Player+FirearmController.ManualLateUpdate(float)",
    "22B vtable-call replacement via perfopt_stub_e8_tail -> wov_dispatch / wov_passthrough.",
    16u
};

static const PerfOptPatchDesc kVPassPatchDesc = {
    "VisualPassBudget (14B-2)",
    "EFT.Player.VisualPass()",
    "18B non-RIP prologue trampoline via perfopt_stub_prologue_void_gate; occluded non-combat >8m AI 1/4.",
    18u
};

static const PerfOptPatchDesc kIkBatchPatchDesc = {
    "IkBatchBudget (15A-1)",
    "EFT.Player.EnqueueLocalSceneIkPlayer(Player, float)",
    "6B prologue trampoline via perfopt_stub_prologue_void_gate; occluded skip, >30m 1/4, >12m 1/2.",
    6u
};

static const PerfOptPatchDesc kFbbikPatchDesc = {
    "FbbikBudget (15A-2)",
    "EFT.Player.FBBIKUpdate(float)",
    "13B prologue trampoline via perfopt_stub_prologue_void_gate; occluded skip, >30m 1/4, >12m 1/2.",
    13u
};

static const PerfOptPatchDesc kArmsLatePatchDesc = {
    "ArmsLateUpdateBudget (Wave2A.2)",
    "EFT.Player.ArmsLateUpdate(float)",
    "10B non-RIP prologue trampoline via perfopt_stub_prologue_void_gate; occluded AI 1/8 patrol / 1/4 combat, vis >8m patrol 1/4.",
    10u
};

typedef void (*OrigWovFn)(uintptr_t fc, uintptr_t method_info);

typedef struct VPassHookState {
    PerfOptStubHeader hdr;      /* dispatch=vpass_should_skip, orig_target=trampoline, fast_counter=executed */
    uint64_t skipped;
    int32_t installed;
    uint32_t stub_bytes;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[18];
    uint8_t pad1[6];
} VPassHookState;

typedef struct WovHookState {
    PerfOptStubHeader hdr;      /* dispatch=wov_dispatch, orig_target=wov_passthrough, fast_counter=executed */
    uint64_t skipped;
    int32_t installed;
    uint32_t vtable_slot;
    int32_t fc_player_off;
    int32_t skip_combat;
    int32_t stride_visible;
    uint32_t stub_bytes;
    uintptr_t manual_late_base;
    uintptr_t patch_site;
    void* stub_page;
    uint8_t orig_bytes[16];
} WovHookState;

typedef struct IkTierHookState {
    PerfOptStubHeader hdr;      /* dispatch=check_fn, orig_target=trampoline, fast_counter=executed */
    uint64_t skipped;
    int32_t installed;
    uint32_t stub_bytes;
    uint32_t patch_len;
    uint32_t pad0;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[16];
} IkTierHookState;

static __attribute__((aligned(64))) BotOccludedSlot g_occluded_players[BOT_LATE_SLOTS];
static uint32_t g_bot_table_gen = 1u;
static uint32_t g_current_frame = 0u;
static uint32_t g_fixed_update_epoch = 1u;
static int32_t g_bounded_combat = 1;
static uint32_t g_visible_cap_period_us = 0u; /* 0 = Fidelity default (62.5 Hz subpixel); >0 = Balanced60Hz visible cap */
static int32_t g_shootdata_shooting_off = -1;

static WovHookState g_wov_hook = {
    .skip_combat = 1,
    .stride_visible = 1
};

static IkTierHookState g_ik_batch_hook = { 0 };
static IkTierHookState g_fbbik_hook = { 0 };
static IkTierHookState g_arms_late_hook = { 0 };
static VPassHookState g_vpass_hook = { 0 };

typedef struct ArmsSyncElideState {
    PerfOptStubHeader hdr;      /* dispatch=arms_sync_should_elide, orig_target=sync_target */
    uint64_t elided;
    uint64_t executed;
    uint64_t total_calls;
    int32_t installed;
    int32_t raid_active;
    int32_t elide_ai_arms;
    int32_t local_stride;
    int32_t elide_unclipped_local;
    uint32_t local_wall_hold;
    uint32_t last_manual_sync_frame;
    uint32_t last_local_sync_frame;
    uint32_t last_local_sync_epoch;
    uint32_t stub_bytes;
    uintptr_t target_base;
    uintptr_t site0;
    uintptr_t site1;
    void* stub_page;
    uint8_t orig0[5];
    uint8_t orig1[5];
    uint8_t pad1[6];
} ArmsSyncElideState;

static ArmsSyncElideState g_arms_sync_hook = {
    .elide_ai_arms = 1,
    .local_stride = 0,
    .elide_unclipped_local = 0,
    .local_wall_hold = 0u,
    .last_local_sync_frame = 0xFFFFFFFFu,
    .last_local_sync_epoch = 0u
};

PERFOPT_API void perfopt_notify_fixed_update_step(void) {
    uint32_t next = __atomic_add_fetch(&g_fixed_update_epoch, 1u, __ATOMIC_RELEASE);
    if (next == 0u) {
        __atomic_store_n(&g_fixed_update_epoch, 1u, __ATOMIC_RELEASE);
    }
}

PERFOPT_API uint32_t perfopt_get_fixed_update_epoch(void) {
    return __atomic_load_n(&g_fixed_update_epoch, __ATOMIC_ACQUIRE);
}

uint32_t perfopt_bot_late_get_frame(void) {
    return __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_bot_late_set_frame(uint32_t frame) {
    __atomic_store_n(&g_current_frame, frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_bot_late_set_bounded_combat(int32_t enabled) {
    __atomic_store_n(&g_bounded_combat, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_bot_late_get_bounded_combat(void) {
    return __atomic_load_n(&g_bounded_combat, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_bot_late_set_visible_period_us(uint32_t period_us) {
    if (period_us > 250000u) period_us = 250000u;
    __atomic_store_n(&g_visible_cap_period_us, period_us, __ATOMIC_RELEASE);
}

PERFOPT_API uint32_t perfopt_bot_late_get_visible_period_us(void) {
    return __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_bot_late_clear_bots(void) {
    ++g_bot_table_gen;
    if (g_bot_table_gen == 0u) {
        g_bot_table_gen = 1u;
    }
    memset(g_occluded_players, 0, sizeof(g_occluded_players));
    g_arms_sync_hook.last_local_sync_frame = 0xFFFFFFFFu;
    g_arms_sync_hook.last_local_sync_epoch = 0u;
    perfopt_bot_late_motion_on_clear();
    perfopt_bot_late_trig_on_clear();
}

static inline void insert_occluded_player(
    uintptr_t player_ptr,
    uint32_t gen,
    uint8_t flags,
    uint8_t bucket,
    uintptr_t shoot_data_ptr,
    uint8_t shooting_warm)
{
    const uint32_t start = perfopt_hash_key_u64((uint64_t)player_ptr, BOT_LATE_MASK);
    BotOccludedSlot* fallback = NULL;
    for (uint32_t p = 0; p < BOT_LATE_PROBE_LEN; ++p) {
        BotOccludedSlot* e = &g_occluded_players[(start + p) & BOT_LATE_MASK];
        if (e->player_ptr == player_ptr || e->generation != gen) {
            e->player_ptr = player_ptr;
            e->shoot_data_ptr = shoot_data_ptr;
            e->generation = gen;
            e->flags = flags;
            e->bucket = bucket;
            e->shooting_warm = shooting_warm;
            return;
        }
        if (fallback == NULL) {
            fallback = e;
        }
    }
    if (fallback != NULL) {
        fallback->player_ptr = player_ptr;
        fallback->shoot_data_ptr = shoot_data_ptr;
        fallback->generation = gen;
        fallback->flags = flags;
        fallback->bucket = bucket;
        fallback->shooting_warm = shooting_warm;
    }
}

PERFOPT_API void perfopt_bot_late_set_shoot_offset(int32_t shootdata_shooting_off) {
    __atomic_store_n(&g_shootdata_shooting_off, (shootdata_shooting_off > 0) ? shootdata_shooting_off : -1, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_bot_late_sync_bots_ex(
    int32_t count,
    const uintptr_t* player_ptrs,
    const uint8_t* flags,
    const uintptr_t* shoot_data_ptrs,
    const uint8_t* shooting_warm)
{
    uint32_t gen = g_bot_table_gen + 1u;
    if (gen == 0u) {
        memset(g_occluded_players, 0, sizeof(g_occluded_players));
        gen = 1u;
    }
    g_bot_table_gen = gen;

    if (count <= 0 || player_ptrs == NULL || flags == NULL) {
        return;
    }

    for (int32_t i = 0; i < count; ++i) {
        const uintptr_t p = player_ptrs[i];
        if (p == 0) continue;
        const uint8_t fl = flags[i];
        if ((fl & (BOT_LATE_FLAG_AI | BOT_LATE_FLAG_OCCLUDED)) != 0) {
            const uintptr_t sd = (shoot_data_ptrs != NULL) ? shoot_data_ptrs[i] : 0u;
            const uint8_t warm = (shooting_warm != NULL) ? shooting_warm[i] : 0u;
            insert_occluded_player(p, gen, fl, (uint8_t)((uint32_t)i & 7u), sd, warm);
        }
    }
}

PERFOPT_API void perfopt_bot_late_sync_bots(
    int32_t count,
    const uintptr_t* player_ptrs,
    const uint8_t* flags)
{
    perfopt_bot_late_sync_bots_ex(count, player_ptrs, flags, NULL, NULL);
}

static inline int is_slot_shooting_active(const BotOccludedSlot* slot) {
    if (slot == NULL) return 0;
    if (slot->shooting_warm != 0u) return 1;
    const int32_t off = __atomic_load_n(&g_shootdata_shooting_off, __ATOMIC_RELAXED);
    if (off > 0 && slot->shoot_data_ptr != 0u) {
        return *(const uint8_t*)(slot->shoot_data_ptr + (uintptr_t)off) != 0u;
    }
    return 0;
}

static inline const BotOccludedSlot* find_occluded_player(uintptr_t player_ptr, uint32_t gen) {
    if (player_ptr == 0) return NULL;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)player_ptr, BOT_LATE_MASK);
    for (uint32_t p = 0; p < BOT_LATE_PROBE_LEN; ++p) {
        const BotOccludedSlot* e = &g_occluded_players[(start + p) & BOT_LATE_MASK];
        if (e->generation == gen && e->player_ptr == player_ptr) {
            return e;
        }
        if (e->player_ptr == 0) {
            return NULL;
        }
    }
    return NULL;
}

const BotOccludedSlot* perfopt_bot_late_find_slot(uintptr_t player_ptr) {
    return find_occluded_player(player_ptr, g_bot_table_gen);
}

int32_t perfopt_bot_late_is_ai_player(uintptr_t player_ptr) {
    const BotOccludedSlot* slot = find_occluded_player(player_ptr, g_bot_table_gen);
    return (slot != NULL && (slot->flags & BOT_LATE_FLAG_AI) != 0) ? 1 : 0;
}

uint8_t perfopt_bot_late_lookup_flags(uintptr_t player_ptr) {
    const BotOccludedSlot* slot = find_occluded_player(player_ptr, g_bot_table_gen);
    return (slot != NULL) ? slot->flags : 0u;
}

static void wov_passthrough(uintptr_t fc, uintptr_t vtable) {
    const uintptr_t slot_off = (uintptr_t)g_wov_hook.vtable_slot;
    OrigWovFn fn = *(const OrigWovFn*)(vtable + slot_off);
    const uintptr_t mi = *(const uintptr_t*)(vtable + slot_off + sizeof(uintptr_t));
    fn(fc, mi);
}

#define WOV_STRIDE_FAR_MASK       7u
#define WOV_STRIDE_CLOSE_MASK     1u

static inline int bot_late_should_run_cadence(
    uintptr_t player_ptr,
    uint8_t bucket,
    uint32_t frame,
    uint32_t mask,
    uint32_t period_us)
{
    if (perfopt_clock_is_active() != 0u) {
        const uint64_t now_us = perfopt_effective_clock_us((int32_t)frame);
        const uint32_t dt_us = perfopt_effective_dt_us();
        return perfopt_wall_hz_should_run(now_us, dt_us, player_ptr, period_us);
    }
    return ((((uint32_t)bucket + frame) & mask) == 0u) ? 1 : 0;
}

static void wov_dispatch(uintptr_t fc, uintptr_t vtable) {
    if (fc != 0 && g_wov_hook.fc_player_off > 0) {
        const uintptr_t player = *(const uintptr_t*)(fc + (uintptr_t)g_wov_hook.fc_player_off);
        const BotOccludedSlot* slot = find_occluded_player(player, g_bot_table_gen);
        if (slot != NULL) {
            const uint8_t fl = slot->flags;
            if ((fl & BOT_LATE_FLAG_OCCLUDED) != 0
                && (__atomic_load_n(&g_wov_hook.skip_combat, __ATOMIC_RELAXED) || (fl & BOT_LATE_FLAG_COMBAT) == 0))
            {
                ++g_wov_hook.skipped;
                return;
            }
            if (__atomic_load_n(&g_wov_hook.stride_visible, __ATOMIC_RELAXED) != 0) {
                const uint32_t frame = __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
                const uint32_t mask = ((fl & BOT_LATE_FLAG_DIST_GT_8M) != 0)
                    ? WOV_STRIDE_FAR_MASK
                    : WOV_STRIDE_CLOSE_MASK;
                if (!bot_late_should_run_cadence(player, slot->bucket, frame, mask, (mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US)) {
                    ++g_wov_hook.skipped;
                    return;
                }
            }
        }
    }

    ++g_wov_hook.hdr.fast_counter;
    wov_passthrough(fc, vtable);
}

static int32_t ik_enqueue_should_skip(uintptr_t player_ptr, float dist) {
    (void)dist;
    const BotOccludedSlot* slot = find_occluded_player(player_ptr, g_bot_table_gen);
    if (slot != NULL) {
        const uint8_t fl = slot->flags;
        if ((fl & BOT_LATE_FLAG_OCCLUDED) != 0) {
            ++g_ik_batch_hook.skipped;
            return 1;
        }
        if ((fl & (BOT_LATE_FLAG_SUBPIXEL_FAR_VIS | BOT_LATE_FLAG_IN_OPTIC)) == BOT_LATE_FLAG_SUBPIXEL_FAR_VIS) {
            const uint32_t vis_p = __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED);
            if (vis_p > 0u) {
                const uint32_t frame = __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
                if (perfopt_unity_anim_filter_can_freeze_visible_ik(player_ptr, frame) != 0) {
                    ++g_ik_batch_hook.skipped;
                    return 1;
                }
            }
        }
    }
    ++g_ik_batch_hook.hdr.fast_counter;
    return 0;
}

static int32_t fbbik_should_skip(uintptr_t player_ptr, float dist) {
    (void)dist;
    const BotOccludedSlot* slot = find_occluded_player(player_ptr, g_bot_table_gen);
    if (slot != NULL) {
        const uint8_t fl = slot->flags;
        if ((fl & BOT_LATE_FLAG_OCCLUDED) != 0) {
            ++g_fbbik_hook.skipped;
            return 1;
        }
        if ((fl & (BOT_LATE_FLAG_SUBPIXEL_FAR_VIS | BOT_LATE_FLAG_IN_OPTIC)) == BOT_LATE_FLAG_SUBPIXEL_FAR_VIS) {
            const uint32_t vis_p = __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED);
            if (vis_p > 0u) {
                const uint32_t frame = __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
                if (perfopt_unity_anim_filter_can_freeze_visible_ik(player_ptr, frame) != 0) {
                    ++g_fbbik_hook.skipped;
                    return 1;
                }
            }
        }
    }
    ++g_fbbik_hook.hdr.fast_counter;
    return 0;
}

static int32_t vpass_should_skip(uintptr_t player_ptr) {
    const BotOccludedSlot* slot = find_occluded_player(player_ptr, g_bot_table_gen);
    if (slot != NULL && (slot->flags & BOT_LATE_FLAG_AI) != 0) {
        if (is_slot_shooting_active(slot)) {
            ++g_vpass_hook.hdr.fast_counter;
            return 0;
        }
        const uint8_t fl = slot->flags;
        uint32_t mask = 0u;
        if ((fl & (BOT_LATE_FLAG_OCCLUDED | BOT_LATE_FLAG_DIST_GT_8M)) == (BOT_LATE_FLAG_OCCLUDED | BOT_LATE_FLAG_DIST_GT_8M)) {
            if ((fl & BOT_LATE_FLAG_COMBAT) == 0) {
                mask = 3u;
            } else if ((fl & BOT_LATE_FLAG_DIST_GE_15M) != 0
                       && __atomic_load_n(&g_bounded_combat, __ATOMIC_RELAXED) != 0)
            {
                /* Bounded combat: occluded >=15m combat AI runs at 1/4 while <15m & all visible AI stay 100% full rate. */
                mask = 3u;
            }
        }
        if (mask != 0u) {
            const uint32_t frame = __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
            if (!bot_late_should_run_cadence(player_ptr, slot->bucket, frame, mask, (mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US)) {
                ++g_vpass_hook.skipped;
                return 1;
            }
        } else {
            const uint32_t vis_p = __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED);
            if (vis_p > 0u
                && (fl & (BOT_LATE_FLAG_OCCLUDED | BOT_LATE_FLAG_SUBPIXEL_FAR_VIS | BOT_LATE_FLAG_IN_OPTIC)) == BOT_LATE_FLAG_SUBPIXEL_FAR_VIS)
            {
                const uint32_t frame = __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
                if (perfopt_unity_anim_filter_can_freeze_visible_ik(player_ptr, frame) != 0) {
                    ++g_vpass_hook.skipped;
                    return 1;
                }
            }
        }
    }
    ++g_vpass_hook.hdr.fast_counter;
    return 0;
}

static int32_t arms_late_should_skip(uintptr_t player_ptr) {
    const BotOccludedSlot* slot = find_occluded_player(player_ptr, g_bot_table_gen);
    if (slot != NULL && (slot->flags & BOT_LATE_FLAG_AI) != 0) {
        if (is_slot_shooting_active(slot)) {
            ++g_arms_late_hook.hdr.fast_counter;
            return 0;
        }
        const uint8_t fl = slot->flags;
        if ((fl & BOT_LATE_FLAG_OCCLUDED) != 0) {
            const uint32_t frame = __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
            const int32_t bounded = __atomic_load_n(&g_bounded_combat, __ATOMIC_RELAXED);
            uint32_t mask = 7u;
            if ((fl & BOT_LATE_FLAG_COMBAT) != 0) {
                mask = (bounded && (fl & BOT_LATE_FLAG_DIST_GE_30M) != 0) ? 7u : 3u;
            }
            if (!bot_late_should_run_cadence(player_ptr, slot->bucket, frame, mask, (mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US)) {
                ++g_arms_late_hook.skipped;
                return 1;
            }
        } else if ((fl & (BOT_LATE_FLAG_SUBPIXEL_FAR_VIS | BOT_LATE_FLAG_IN_OPTIC)) == BOT_LATE_FLAG_SUBPIXEL_FAR_VIS) {
            const uint32_t vis_p = __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED);
            if (vis_p > 0u) {
                const uint32_t frame = __atomic_load_n(&g_current_frame, __ATOMIC_RELAXED);
                if (perfopt_unity_anim_filter_can_freeze_visible_ik(player_ptr, frame) != 0) {
                    ++g_arms_late_hook.skipped;
                    return 1;
                }
            }
        }
    }
    ++g_arms_late_hook.hdr.fast_counter;
    return 0;
}

PERFOPT_API int32_t perfopt_wov_hook_install(
    uintptr_t manual_late_base,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    int32_t fc_player_off)
{
#ifndef _WIN32
    (void)manual_late_base; (void)scan_start_off;
    (void)scan_end_off; (void)fc_player_off;
    return 0;
#else
    (void)kWovPatchDesc;
    if (manual_late_base == 0 || scan_end_off < scan_start_off || fc_player_off <= 0) {
        return 0;
    }

    if (g_wov_hook.installed) {
        if (g_wov_hook.manual_late_base == manual_late_base) {
            return 1;
        }
        perfopt_wov_hook_uninstall();
    }

    uintptr_t matched_patch = 0;
    uint32_t matched_slot = 0;
    int match_count = 0;
    for (uint32_t off = scan_start_off; off + 22u <= scan_end_off; ++off) {
        const uint8_t* p = (const uint8_t*)(manual_late_base + (uintptr_t)off);
        if (p[0] == 0x48u && p[1] == 0x8Bu && p[2] == 0x13u
            && p[3] == 0x48u && p[4] == 0x8Bu && p[5] == 0xCBu
            && p[6] == 0x48u && p[7] == 0x8Bu && p[8] == 0x82u
            && p[13] == 0x48u && p[14] == 0x8Bu && p[15] == 0x92u
            && p[20] == 0xFFu && p[21] == 0xD0u)
        {
            uint32_t s1 = 0, s2 = 0;
            memcpy(&s1, p + 9u, sizeof(uint32_t));
            memcpy(&s2, p + 16u, sizeof(uint32_t));
            if (s1 >= 0x100u && s2 == s1 + 8u) {
                matched_patch = (uintptr_t)(p + 6u);
                matched_slot = s1;
                ++match_count;
            }
        }
    }

    if (match_count != 1 || matched_patch == 0) {
        return 0;
    }

    const uintptr_t next_ip = matched_patch + 5u;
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
        perfopt_stub_e8_tail_start,
        perfopt_stub_e8_tail_end,
        (uint64_t)(uintptr_t)&g_wov_hook.hdr);
    if (s == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_wov_hook.hdr, 0, sizeof(g_wov_hook.hdr));
    g_wov_hook.hdr.enabled = 1;
    g_wov_hook.hdr.dispatch_fn = (uintptr_t)&wov_dispatch;
    g_wov_hook.hdr.orig_target = (uintptr_t)&wov_passthrough;

    g_wov_hook.skipped = 0;
    g_wov_hook.vtable_slot = matched_slot;
    g_wov_hook.fc_player_off = fc_player_off;
    g_wov_hook.manual_late_base = manual_late_base;
    g_wov_hook.patch_site = matched_patch;
    g_wov_hook.stub_page = stub_page;
    g_wov_hook.stub_bytes = s;

    uint8_t patch[16];
    memset(patch, 0x90, sizeof(patch));
    patch[0] = 0xE8u;
    memcpy(patch + 1u, &rel32, sizeof(int32_t));
    if (!perfopt_stub_finalize_rx(stub_page, s)
        || !perfopt_patch_bytes_rw(matched_patch, patch, 16u, g_wov_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_wov_hook.stub_page = NULL;
        g_wov_hook.stub_bytes = 0;
        return 0;
    }

    g_wov_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_wov_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_wov_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_wov_hook_set_skip_combat(int32_t skip_combat) {
    __atomic_store_n(&g_wov_hook.skip_combat, skip_combat ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_wov_hook_get_skip_combat(void) {
    return __atomic_load_n(&g_wov_hook.skip_combat, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_wov_hook_set_stride_visible(int32_t stride_visible) {
    __atomic_store_n(&g_wov_hook.stride_visible, stride_visible ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_wov_hook_get_stride_visible(void) {
    return __atomic_load_n(&g_wov_hook.stride_visible, __ATOMIC_ACQUIRE);
}

PERFOPT_API int32_t perfopt_wov_hook_is_installed(void) {
    return g_wov_hook.installed;
}

PERFOPT_API int32_t perfopt_wov_hook_is_enabled(void) {
    return __atomic_load_n(&g_wov_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_wov_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site) {
    if (out_skipped != NULL) *out_skipped = g_wov_hook.skipped;
    if (out_executed != NULL) *out_executed = g_wov_hook.hdr.fast_counter;
    if (out_site != NULL) *out_site = g_wov_hook.patch_site;
}

PERFOPT_API void perfopt_wov_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_wov_hook.installed ? (uintptr_t)g_wov_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_wov_hook.installed ? g_wov_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_wov_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_wov_hook.installed) return;
    __atomic_store_n(&g_wov_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_wov_hook.patch_site, g_wov_hook.orig_bytes, 16u);
    g_wov_hook.patch_site = 0;
    g_wov_hook.installed = 0;
    g_wov_hook.stub_bytes = 0;
    if (g_wov_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_wov_hook.stub_page);
        g_wov_hook.stub_page = NULL;
    }
#endif
}

PERFOPT_API void perfopt_vpass_hook_uninstall(void);

PERFOPT_API int32_t perfopt_vpass_hook_install(uintptr_t visual_pass_base) {
#ifndef _WIN32
    (void)visual_pass_base;
    return 0;
#else
    (void)kVPassPatchDesc;
    if (visual_pass_base == 0) {
        return 0;
    }
    if (g_vpass_hook.installed) {
        if (g_vpass_hook.target_base == visual_pass_base) {
            return 1;
        }
        perfopt_vpass_hook_uninstall();
    }

    const uint8_t* fn = (const uint8_t*)visual_pass_base;
    if (!(fn[0] == 0x40u && fn[1] == 0x55u && fn[2] == 0x57u
          && fn[3] == 0x48u && fn[4] == 0x8Du && fn[5] == 0xACu && fn[6] == 0x24u
          && fn[11] == 0x48u && fn[12] == 0x81u && fn[13] == 0xECu))
    {
        return 0;
    }
    int found_mov_rdi_rcx = 0;
    for (uint32_t off = 18u; off + 3u <= 0x30u; ++off) {
        if (fn[off] == 0x48u && fn[off + 1u] == 0x8Bu && fn[off + 2u] == 0xF9u) {
            found_mov_rdi_rcx = 1;
            break;
        }
    }
    if (!found_mov_rdi_rcx) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(visual_pass_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind2(
        (uint8_t*)stub_page,
        192u,
        perfopt_stub_prologue_void_gate_relay_start,
        perfopt_stub_prologue_void_gate_relay_end,
        (uint64_t)(uintptr_t)&g_vpass_hook.hdr,
        (uint64_t)(uintptr_t)&perfopt_void_gate_static_body);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        18u,
        visual_pass_base + 18u);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_vpass_hook.hdr, 0, sizeof(g_vpass_hook.hdr));
    g_vpass_hook.hdr.enabled = 1;
    g_vpass_hook.hdr.dispatch_fn = (uintptr_t)&vpass_should_skip;
    g_vpass_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_vpass_hook.skipped = 0;
    g_vpass_hook.target_base = visual_pass_base;
    g_vpass_hook.stub_page = stub_page;
    g_vpass_hook.stub_bytes = tramp_off + tramp_len;

    if (!perfopt_stub_finalize_rx(stub_page, g_vpass_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(visual_pass_base, stub_page, 18u, g_vpass_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_vpass_hook.stub_page = NULL;
        g_vpass_hook.stub_bytes = 0;
        return 0;
    }

    g_vpass_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_vpass_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_vpass_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_vpass_hook_is_installed(void) {
    return g_vpass_hook.installed;
}

PERFOPT_API int32_t perfopt_vpass_hook_is_enabled(void) {
    return __atomic_load_n(&g_vpass_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_vpass_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site) {
    if (out_skipped != NULL) *out_skipped = g_vpass_hook.skipped;
    if (out_executed != NULL) *out_executed = g_vpass_hook.hdr.fast_counter;
    if (out_site != NULL) *out_site = g_vpass_hook.target_base;
}

PERFOPT_API void perfopt_vpass_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_vpass_hook.installed ? (uintptr_t)g_vpass_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_vpass_hook.installed ? g_vpass_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_vpass_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_vpass_hook.installed) return;
    __atomic_store_n(&g_vpass_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_vpass_hook.target_base, g_vpass_hook.orig_bytes, 18u);
    g_vpass_hook.target_base = 0;
    g_vpass_hook.installed = 0;
    g_vpass_hook.stub_bytes = 0;
    if (g_vpass_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_vpass_hook.stub_page);
        g_vpass_hook.stub_page = NULL;
    }
#endif
}

#ifdef _WIN32
static void ik_tier_uninstall(IkTierHookState* st) {
    if (!st->installed) return;
    __atomic_store_n(&st->hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(st->target_base, st->orig_bytes, st->patch_len);
    st->target_base = 0;
    st->installed = 0;
    st->stub_bytes = 0;
    st->patch_len = 0;
    if (st->stub_page != NULL) {
        perfopt_free_executable_page(st->stub_page);
        st->stub_page = NULL;
    }
}

static int32_t ik_tier_install(
    IkTierHookState* st,
    uintptr_t target_base,
    uint32_t patch_len,
    uintptr_t check_fn)
{
    if (target_base == 0 || patch_len < 5u || patch_len > 16u || check_fn == 0) {
        return 0;
    }
    if (st->installed) {
        if (st->target_base == target_base) {
            return 1;
        }
        ik_tier_uninstall(st);
    }

    const uint8_t* fn = (const uint8_t*)target_base;
    void* stub_page = perfopt_alloc_near_executable_page(target_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind2(
        (uint8_t*)stub_page,
        192u,
        perfopt_stub_prologue_void_gate_relay_start,
        perfopt_stub_prologue_void_gate_relay_end,
        (uint64_t)(uintptr_t)&st->hdr,
        (uint64_t)(uintptr_t)&perfopt_void_gate_static_body);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        patch_len,
        target_base + patch_len);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&st->hdr, 0, sizeof(st->hdr));
    st->hdr.enabled = 1;
    st->hdr.dispatch_fn = check_fn;
    st->hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    st->skipped = 0;
    st->target_base = target_base;
    st->stub_page = stub_page;
    st->stub_bytes = tramp_off + tramp_len;
    st->patch_len = patch_len;

    if (!perfopt_stub_finalize_rx(stub_page, st->stub_bytes)
        || !perfopt_patch_jmp_prologue(target_base, stub_page, patch_len, st->orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        st->stub_page = NULL;
        st->stub_bytes = 0;
        st->patch_len = 0;
        return 0;
    }

    st->installed = 1;
    return 1;
}
#endif

PERFOPT_API int32_t perfopt_ik_batch_hook_install(uintptr_t enqueue_ik_base) {
#ifndef _WIN32
    (void)enqueue_ik_base;
    return 0;
#else
    (void)kIkBatchPatchDesc;
    if (enqueue_ik_base == 0) return 0;
    const uint8_t* fn = (const uint8_t*)enqueue_ik_base;
    if (!(fn[0] == 0x40u && fn[1] == 0x53u && fn[2] == 0x48u && fn[3] == 0x83u && fn[4] == 0xECu && fn[5] == 0x30u)) {
        return 0;
    }
    int found_mov = 0;
    for (uint32_t off = 6u; off + 3u <= 0x18u; ++off) {
        if (fn[off] == 0x48u && fn[off + 1u] == 0x8Bu && fn[off + 2u] == 0xD9u) {
            found_mov = 1;
            break;
        }
    }
    if (!found_mov) return 0;
    return ik_tier_install(&g_ik_batch_hook, enqueue_ik_base, 6u, (uintptr_t)&ik_enqueue_should_skip);
#endif
}

PERFOPT_API void perfopt_ik_batch_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_ik_batch_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_ik_batch_hook_is_installed(void) {
    return g_ik_batch_hook.installed;
}

PERFOPT_API int32_t perfopt_ik_batch_hook_is_enabled(void) {
    return __atomic_load_n(&g_ik_batch_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_ik_batch_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site) {
    if (out_skipped != NULL) *out_skipped = g_ik_batch_hook.skipped;
    if (out_executed != NULL) *out_executed = g_ik_batch_hook.hdr.fast_counter;
    if (out_site != NULL) *out_site = g_ik_batch_hook.target_base;
}

PERFOPT_API void perfopt_ik_batch_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ik_batch_hook.installed ? (uintptr_t)g_ik_batch_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ik_batch_hook.installed ? g_ik_batch_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_ik_batch_hook_uninstall(void) {
#ifdef _WIN32
    ik_tier_uninstall(&g_ik_batch_hook);
#endif
}

PERFOPT_API int32_t perfopt_fbbik_hook_install(uintptr_t fbbik_update_base) {
#ifndef _WIN32
    (void)fbbik_update_base;
    return 0;
#else
    (void)kFbbikPatchDesc;
    if (fbbik_update_base == 0) return 0;
    const uint8_t* fn = (const uint8_t*)fbbik_update_base;
    if (!(fn[0] == 0x48u && fn[1] == 0x89u && fn[2] == 0x5Cu && fn[3] == 0x24u && fn[4] == 0x10u
          && fn[5] == 0x57u
          && fn[6] == 0x48u && fn[7] == 0x81u && fn[8] == 0xECu
          && fn[9] == 0xC0u && fn[10] == 0x00u && fn[11] == 0x00u && fn[12] == 0x00u))
    {
        return 0;
    }
    int found_mov = 0;
    for (uint32_t off = 13u; off + 3u <= 0x20u; ++off) {
        if (fn[off] == 0x48u && fn[off + 1u] == 0x8Bu && fn[off + 2u] == 0xD9u) {
            found_mov = 1;
            break;
        }
    }
    if (!found_mov) return 0;
    return ik_tier_install(&g_fbbik_hook, fbbik_update_base, 13u, (uintptr_t)&fbbik_should_skip);
#endif
}

PERFOPT_API void perfopt_fbbik_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_fbbik_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_fbbik_hook_is_installed(void) {
    return g_fbbik_hook.installed;
}

PERFOPT_API int32_t perfopt_fbbik_hook_is_enabled(void) {
    return __atomic_load_n(&g_fbbik_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_fbbik_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site) {
    if (out_skipped != NULL) *out_skipped = g_fbbik_hook.skipped;
    if (out_executed != NULL) *out_executed = g_fbbik_hook.hdr.fast_counter;
    if (out_site != NULL) *out_site = g_fbbik_hook.target_base;
}

PERFOPT_API void perfopt_fbbik_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_fbbik_hook.installed ? (uintptr_t)g_fbbik_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_fbbik_hook.installed ? g_fbbik_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_fbbik_hook_uninstall(void) {
#ifdef _WIN32
    ik_tier_uninstall(&g_fbbik_hook);
#endif
}

PERFOPT_API int32_t perfopt_arms_late_hook_install(uintptr_t arms_late_base) {
#ifndef _WIN32
    (void)arms_late_base;
    return 0;
#else
    (void)kArmsLatePatchDesc;
    if (arms_late_base == 0) return 0;
    const uint8_t* fn = (const uint8_t*)arms_late_base;
    /* Match exact 10B non-RIP prologue: mov [rsp+8], rbx; push rdi; sub rsp, 0x30 */
    if (!(fn[0] == 0x48u && fn[1] == 0x89u && fn[2] == 0x5Cu && fn[3] == 0x24u && fn[4] == 0x08u
          && fn[5] == 0x57u
          && fn[6] == 0x48u && fn[7] == 0x83u && fn[8] == 0xECu && fn[9] == 0x30u))
    {
        return 0;
    }
    int found_mov = 0;
    for (uint32_t off = 10u; off + 3u <= 0x28u; ++off) {
        if (fn[off] == 0x48u && fn[off + 1u] == 0x8Bu && fn[off + 2u] == 0xD9u) {
            found_mov = 1;
            break;
        }
    }
    if (!found_mov) return 0;
    return ik_tier_install(&g_arms_late_hook, arms_late_base, 10u, (uintptr_t)&arms_late_should_skip);
#endif
}

PERFOPT_API void perfopt_arms_late_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_arms_late_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_arms_late_hook_is_installed(void) {
    return g_arms_late_hook.installed;
}

PERFOPT_API int32_t perfopt_arms_late_hook_is_enabled(void) {
    return __atomic_load_n(&g_arms_late_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_arms_late_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site) {
    if (out_skipped != NULL) *out_skipped = g_arms_late_hook.skipped;
    if (out_executed != NULL) *out_executed = g_arms_late_hook.hdr.fast_counter;
    if (out_site != NULL) *out_site = g_arms_late_hook.target_base;
}

PERFOPT_API void perfopt_arms_late_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_arms_late_hook.installed ? (uintptr_t)g_arms_late_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_arms_late_hook.installed ? g_arms_late_hook.stub_bytes : 0u;
}

static int32_t arms_sync_should_elide(uintptr_t player_ptr) {
    ++g_arms_sync_hook.total_calls;
    if (!__atomic_load_n(&g_arms_sync_hook.raid_active, __ATOMIC_ACQUIRE) || player_ptr == 0u) {
        ++g_arms_sync_hook.executed;
        return 0;
    }
    const uintptr_t lp = perfopt_trig_budget_hook_get_local_player();
    if (lp != 0u && player_ptr == lp) {
        const uint32_t cur_frame = perfopt_bot_late_get_frame();
        const uint32_t cur_epoch = __atomic_load_n(&g_fixed_update_epoch, __ATOMIC_ACQUIRE);
        if (__atomic_load_n(&g_arms_sync_hook.last_manual_sync_frame, __ATOMIC_RELAXED) == cur_frame && cur_frame != 0u) {
            ++g_arms_sync_hook.elided;
            return 1;
        }
        const int32_t stride = __atomic_load_n(&g_arms_sync_hook.local_stride, __ATOMIC_ACQUIRE);
        if (stride <= 0) {
            if (cur_frame == g_arms_sync_hook.last_local_sync_frame) {
                ++g_arms_sync_hook.elided;
                return 1;
            }
            if (__atomic_load_n(&g_arms_sync_hook.elide_unclipped_local, __ATOMIC_RELAXED) != 0
                && __atomic_load_n(&g_arms_sync_hook.local_wall_hold, __ATOMIC_RELAXED) == 0u)
            {
                ++g_arms_sync_hook.elided;
                return 1;
            }
            if (cur_epoch == g_arms_sync_hook.last_local_sync_epoch
                && (uint32_t)(cur_frame - g_arms_sync_hook.last_local_sync_frame) < 16u)
            {
                ++g_arms_sync_hook.elided;
                return 1;
            }
            g_arms_sync_hook.last_local_sync_epoch = cur_epoch;
            g_arms_sync_hook.last_local_sync_frame = cur_frame;
            ++g_arms_sync_hook.executed;
            return 0;
        }
        if (stride > 1 && (cur_frame % (uint32_t)stride) != 0u) {
            ++g_arms_sync_hook.elided;
            return 1;
        }
        g_arms_sync_hook.last_local_sync_epoch = cur_epoch;
        g_arms_sync_hook.last_local_sync_frame = cur_frame;
        ++g_arms_sync_hook.executed;
        return 0;
    }
    if (__atomic_load_n(&g_arms_sync_hook.elide_ai_arms, __ATOMIC_ACQUIRE) != 0
        && (find_occluded_player(player_ptr, g_bot_table_gen) != NULL || lp != 0u))
    {
        ++g_arms_sync_hook.elided;
        return 1;
    }
    ++g_arms_sync_hook.executed;
    return 0;
}

PERFOPT_API void perfopt_arms_sync_elide_set_elide_ai(int32_t elide_ai) {
    __atomic_store_n(&g_arms_sync_hook.elide_ai_arms, elide_ai ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_arms_sync_elide_set_local_stride(int32_t stride) {
    if (stride < 0) stride = 0;
    if (stride > 8) stride = 8;
    __atomic_store_n(&g_arms_sync_hook.local_stride, stride, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_arms_sync_elide_get_local_stride(void) {
    return __atomic_load_n(&g_arms_sync_hook.local_stride, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_arms_sync_elide_notify_manual_sync(uint32_t frame) {
    __atomic_store_n(&g_arms_sync_hook.last_manual_sync_frame, frame, __ATOMIC_RELAXED);
    g_arms_sync_hook.last_local_sync_epoch = __atomic_load_n(&g_fixed_update_epoch, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_arms_sync_elide_set_elide_unclipped_local(int32_t enabled) {
    __atomic_store_n(&g_arms_sync_hook.elide_unclipped_local, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_arms_sync_notify_local_overlap(int32_t is_overlapping) {
    if (is_overlapping != 0) {
        __atomic_store_n(&g_arms_sync_hook.local_wall_hold, 8u, __ATOMIC_RELAXED);
    } else {
        uint32_t h = __atomic_load_n(&g_arms_sync_hook.local_wall_hold, __ATOMIC_RELAXED);
        if (h > 0u) {
            __atomic_store_n(&g_arms_sync_hook.local_wall_hold, h - 1u, __ATOMIC_RELAXED);
        }
    }
}

void perfopt_arms_sync_reset_local_overlap(void) {
    __atomic_store_n(&g_arms_sync_hook.local_wall_hold, 0u, __ATOMIC_RELAXED);
}

PERFOPT_API int32_t perfopt_arms_sync_elide_install(uintptr_t arms_late_addr, uint32_t scan_len, uintptr_t sync_target_addr) {
#ifndef _WIN32
    (void)arms_late_addr; (void)scan_len; (void)sync_target_addr;
    return 0;
#else
    if (arms_late_addr == 0u || scan_len < 16u || sync_target_addr == 0u) {
        return 0;
    }
    if (g_arms_sync_hook.installed) {
        if (g_arms_sync_hook.target_base == arms_late_addr) {
            return 1;
        }
        perfopt_arms_sync_elide_uninstall();
    }

    uintptr_t sites[2] = { 0u, 0u };
    uint32_t found = 0u;
    const uint8_t* fn = (const uint8_t*)arms_late_addr;
    for (uint32_t off = 0u; off + 7u <= scan_len; ++off) {
        if (fn[off] == 0x33u && fn[off + 1u] == 0xC9u && fn[off + 2u] == 0xE8u) {
            const uintptr_t call_site = arms_late_addr + (uintptr_t)off + 2u;
            int32_t rel = 0;
            memcpy(&rel, (const void*)(call_site + 1u), sizeof(int32_t));
            const uintptr_t target = (uintptr_t)((intptr_t)(call_site + 5u) + (intptr_t)rel);
            if (target == sync_target_addr) {
                if (found < 2u) {
                    sites[found] = call_site;
                }
                ++found;
            }
        }
    }
    if (found != 2u || sites[0] == 0u || sites[1] == 0u) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(sites[0] + 5u);
    if (stub_page == NULL) {
        return 0;
    }
    const intptr_t d0 = (intptr_t)(uintptr_t)stub_page - (intptr_t)(sites[0] + 5u);
    const intptr_t d1 = (intptr_t)(uintptr_t)stub_page - (intptr_t)(sites[1] + 5u);
    if (d0 < (intptr_t)INT32_MIN || d0 > (intptr_t)INT32_MAX || d1 < (intptr_t)INT32_MIN || d1 > (intptr_t)INT32_MAX) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    const uint32_t stub_len = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        128u,
        perfopt_stub_rbx_void_elide_start,
        perfopt_stub_rbx_void_elide_end,
        (uint64_t)(uintptr_t)&g_arms_sync_hook.hdr);
    perfopt_stub_register_unwind(
        stub_page,
        0u,
        PERFOPT_UNWIND_RBX_ELIDE_SUB_OFF,
        PERFOPT_UNWIND_RBX_ELIDE_END_OFF,
        PERFOPT_UNWIND_RBX_ELIDE_ALLOC);
    if (stub_len == 0u || !perfopt_stub_finalize_rx(stub_page, stub_len)) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_arms_sync_hook.hdr, 0, sizeof(g_arms_sync_hook.hdr));
    g_arms_sync_hook.hdr.enabled = 1;
    g_arms_sync_hook.hdr.dispatch_fn = (uintptr_t)&arms_sync_should_elide;
    g_arms_sync_hook.hdr.orig_target = sync_target_addr;

    g_arms_sync_hook.elided = 0;
    g_arms_sync_hook.executed = 0;
    g_arms_sync_hook.total_calls = 0;
    g_arms_sync_hook.raid_active = 0;
    g_arms_sync_hook.last_local_sync_frame = 0xFFFFFFFFu;
    g_arms_sync_hook.last_local_sync_epoch = 0u;
    g_arms_sync_hook.target_base = arms_late_addr;
    g_arms_sync_hook.site0 = sites[0];
    g_arms_sync_hook.site1 = sites[1];
    g_arms_sync_hook.stub_page = stub_page;
    g_arms_sync_hook.stub_bytes = stub_len;

    if (!perfopt_patch_e8_call(sites[0], stub_page, g_arms_sync_hook.orig0)) {
        perfopt_free_executable_page(stub_page);
        g_arms_sync_hook.stub_page = NULL;
        return 0;
    }
    if (!perfopt_patch_e8_call(sites[1], stub_page, g_arms_sync_hook.orig1)) {
        perfopt_unpatch_e8_call(sites[0], g_arms_sync_hook.orig0);
        perfopt_free_executable_page(stub_page);
        g_arms_sync_hook.stub_page = NULL;
        return 0;
    }

    g_arms_sync_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_arms_sync_elide_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_arms_sync_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_arms_sync_elide_set_raid_active(int32_t active) {
    __atomic_store_n(&g_arms_sync_hook.raid_active, active ? 1 : 0, __ATOMIC_RELEASE);
    if (!active) {
        __atomic_store_n(&g_arms_sync_hook.local_wall_hold, 0u, __ATOMIC_RELAXED);
        g_arms_sync_hook.last_local_sync_frame = 0xFFFFFFFFu;
    }
}

PERFOPT_API int32_t perfopt_arms_sync_elide_is_installed(void) {
    return g_arms_sync_hook.installed;
}

PERFOPT_API int32_t perfopt_arms_sync_elide_is_enabled(void) {
    return __atomic_load_n(&g_arms_sync_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_arms_sync_elide_get_stats(
    uint64_t* out_elided,
    uint64_t* out_executed,
    uint64_t* out_total,
    uintptr_t* out_site0,
    uintptr_t* out_site1)
{
    if (out_elided != NULL) *out_elided = g_arms_sync_hook.elided;
    if (out_executed != NULL) *out_executed = g_arms_sync_hook.executed;
    if (out_total != NULL) *out_total = g_arms_sync_hook.total_calls;
    if (out_site0 != NULL) *out_site0 = g_arms_sync_hook.site0;
    if (out_site1 != NULL) *out_site1 = g_arms_sync_hook.site1;
}

PERFOPT_API void perfopt_arms_sync_elide_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_arms_sync_hook.installed ? (uintptr_t)g_arms_sync_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_arms_sync_hook.installed ? g_arms_sync_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_arms_sync_elide_uninstall(void) {
#ifdef _WIN32
    if (!g_arms_sync_hook.installed) return;
    __atomic_store_n(&g_arms_sync_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_e8_call(g_arms_sync_hook.site1, g_arms_sync_hook.orig1);
    perfopt_unpatch_e8_call(g_arms_sync_hook.site0, g_arms_sync_hook.orig0);
    if (g_arms_sync_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_arms_sync_hook.stub_page);
        g_arms_sync_hook.stub_page = NULL;
    }
    g_arms_sync_hook.site0 = 0;
    g_arms_sync_hook.site1 = 0;
    g_arms_sync_hook.target_base = 0;
    g_arms_sync_hook.stub_bytes = 0;
    g_arms_sync_hook.installed = 0;
#endif
}

PERFOPT_API void perfopt_arms_late_hook_uninstall(void) {
#ifdef _WIN32
    ik_tier_uninstall(&g_arms_late_hook);
#endif
}

/* ============================================================================
 * Wave 7A-2: Native EarlyUpdate PlayerLoopSystem::updateFunction Sync Callback
 * Zero ScriptingInvocation / IL_STUB_ReversePInvoke / CoreCLR transitions.
 * ============================================================================ */

typedef void (*PhysSyncTransformsFn)(uintptr_t mi);
typedef int32_t (*TimeGetFrameCountFn)(uintptr_t mi);

typedef struct PhysSyncEarlyState {
    uintptr_t phys_sync_fn;
    uintptr_t time_frame_fn;
    uint64_t phase_syncs;
    uint64_t early_calls;
    uint64_t epoch_skips;
    int32_t raid_active;
    int32_t enabled;
    int32_t synced_once;
    uint32_t last_synced_epoch;
} PhysSyncEarlyState;

static PhysSyncEarlyState g_phys_sync_early = { 0 };

static void phys_sync_early_update_native(void) {
    ++g_phys_sync_early.early_calls;
    if (!__atomic_load_n(&g_phys_sync_early.raid_active, __ATOMIC_ACQUIRE)
        || !__atomic_load_n(&g_phys_sync_early.enabled, __ATOMIC_ACQUIRE))
    {
        return;
    }
    const uint32_t cur_epoch = __atomic_load_n(&g_fixed_update_epoch, __ATOMIC_ACQUIRE);
    if (g_phys_sync_early.synced_once && cur_epoch == g_phys_sync_early.last_synced_epoch) {
        ++g_phys_sync_early.epoch_skips;
        return;
    }
    const uintptr_t sync_addr = __atomic_load_n(&g_phys_sync_early.phys_sync_fn, __ATOMIC_ACQUIRE);
    if (sync_addr == 0u) {
        return;
    }
    g_phys_sync_early.synced_once = 1;
    g_phys_sync_early.last_synced_epoch = cur_epoch;
    ((PhysSyncTransformsFn)sync_addr)(0u);

    uint32_t cur_frame = 0u;
    const uintptr_t frame_addr = __atomic_load_n(&g_phys_sync_early.time_frame_fn, __ATOMIC_ACQUIRE);
    if (frame_addr != 0u) {
        const int32_t f = ((TimeGetFrameCountFn)frame_addr)(0u);
        if (f > 0) cur_frame = (uint32_t)f;
    }
    if (cur_frame == 0u) {
        cur_frame = perfopt_bot_late_get_frame() + 1u;
    }
    __atomic_store_n(&g_arms_sync_hook.last_manual_sync_frame, cur_frame, __ATOMIC_RELAXED);
    g_arms_sync_hook.last_local_sync_epoch = cur_epoch;
    ++g_phys_sync_early.phase_syncs;
}

static void (*g_phys_sync_early_fn_slot)(void) = &phys_sync_early_update_native;

PERFOPT_API void perfopt_phys_sync_early_init(uintptr_t phys_sync_fn, uintptr_t time_frame_fn) {
    __atomic_store_n(&g_phys_sync_early.phys_sync_fn, phys_sync_fn, __ATOMIC_RELEASE);
    __atomic_store_n(&g_phys_sync_early.time_frame_fn, time_frame_fn, __ATOMIC_RELEASE);
}

PERFOPT_API uintptr_t perfopt_phys_sync_early_get_fn_slot(void) {
    return (uintptr_t)&g_phys_sync_early_fn_slot;
}

PERFOPT_API void perfopt_phys_sync_early_set_state(int32_t raid_active, int32_t enabled, int32_t reset_epoch_sync) {
    __atomic_store_n(&g_phys_sync_early.raid_active, raid_active ? 1 : 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_phys_sync_early.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
    if (reset_epoch_sync) {
        g_phys_sync_early.synced_once = 0;
        g_phys_sync_early.last_synced_epoch = 0u;
    }
}

PERFOPT_API void perfopt_phys_sync_early_get_stats(
    uint64_t* out_phase_syncs,
    uint64_t* out_early_calls,
    uint64_t* out_epoch_skips)
{
    if (out_phase_syncs) *out_phase_syncs = g_phys_sync_early.phase_syncs;
    if (out_early_calls) *out_early_calls = g_phys_sync_early.early_calls;
    if (out_epoch_skips) *out_epoch_skips = g_phys_sync_early.epoch_skips;
}
