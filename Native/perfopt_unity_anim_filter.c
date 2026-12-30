#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Wave 3 Track 3A (`UnityAnimFilterOpt`):
 *   Native UnityPlayer.dll PlayableGraph::EvaluateAndWait (+0x10CCE4F) and
 *   AnimatorManager::CollectActiveAnimators (+0x8E3628) occluded AI striding.
 *
 * Guarantees:
 *   - 100% full frame rate for LocalPlayer, all visible bots (tier == 0 OR
 *     Animator::m_Visible byte at [vis_anim_ptr + 0x1A1] != 0 -> 0-frame wake),
 *     and all non-bot scene PlayableGraphs / Animators.
 *   - Lossless deltaTime accumulation (`+0x08` GameTime / `+0x04` UnscaledGameTime)
 *     for strided occluded T1/T2 AI bots and occluded AI ArmsAnimators.
 *   - Static pre-allocated aligned scratch buffer for ScheduleParallelFor so
 *     DirectorManager's persistent array remains unmutated for post-loop flags.
 * ============================================================================ */

#define ANIM_FILTER_MAX_BOTS         512u
#define ANIM_FILTER_MAX_ENTRIES      1024u
#define ANIM_FILTER_HASH_SLOTS       2048u
#define ANIM_FILTER_HASH_MASK        (ANIM_FILTER_HASH_SLOTS - 1u)
#define ANIM_FILTER_SCRATCH_CAP      2048u
#define PLAYABLE_EVAL_ENTRY_SIZE     0x50u

#define ANIM_OFF_VISIBLE             0x1A1u
#define ANIM_OFF_PLAYABLE_HANDLE_PTR 0x638u
#define ANIM_OFF_PLAYABLE_HANDLE_VER 0x640u
#define HANDLE_ENTRY_OFF_VER         0x20u
#define HANDLE_ENTRY_OFF_GRAPH       0x28u
#define GRAPH_OFF_UPDATE_MODE        0x18u
#define ENTRY_OFF_GAMETIME_DT        0x00u
#define ENTRY_OFF_UNSCALED_DT        0x04u
#define ENTRY_OFF_DSP_DT             0x08u
#define ENTRY_OFF_GRAPH_PTR          0x48u

#define PG_ANCHOR_LEN                48u
#define PG_ANCHOR_E8_OFF             38u
#define AC_ANCHOR_LEN                32u
#define AC_ANCHOR_JE_OFF             10u
#define AC_ANCHOR_PATCH_OFF          16u
#define AC_PATCH_LEN                 12u

static const uint8_t kPgEvalAnchor48[PG_ANCHOR_LEN] = {
    0x48u, 0x8Du, 0x4Cu, 0x24u, 0x40u, /* lea rcx, [rsp+0x40] */
    0x4Du, 0x8Bu, 0xC4u,               /* mov r8, r12 */
    0x89u, 0x6Cu, 0x24u, 0x28u,        /* mov [rsp+0x28], ebp */
    0x49u, 0xC1u, 0xE0u, 0x05u,        /* shl r8, 5 */
    0x48u, 0x89u, 0x6Cu, 0x24u, 0x40u, /* mov [rsp+0x40], rbp */
    0x89u, 0x6Cu, 0x24u, 0x48u,        /* mov [rsp+0x48], ebp */
    0x48u, 0x89u, 0x6Cu, 0x24u, 0x20u, /* mov [rsp+0x20], rbp */
    0x4Du, 0x8Bu, 0x84u, 0x38u, 0x90u, 0x00u, 0x00u, 0x00u, /* mov r8, [r8+rdi+0x90] */
    0xE8u, 0x00u, 0x00u, 0x00u, 0x00u, /* call ScheduleParallelFor */
    0x48u, 0x39u, 0x6Cu, 0x24u, 0x40u  /* cmp [rsp+0x40], rbp */
};
static const uint8_t kPgEvalMask48[PG_ANCHOR_LEN] = {
    1,1,1,1,1, 1,1,1, 1,1,1,1, 1,1,1,1,
    1,1,1,1,1, 1,1,1,1, 1,1,1,1,1, 1,1,1,1,1,1,1,1,
    1,0,0,0,0, 1,1,1,1,1
};

static const uint8_t kAnimCollectAnchor32[AC_ANCHOR_LEN] = {
    0x89u, 0x44u, 0x24u, 0x30u,        /* mov [rsp+0x30], eax */
    0x48u, 0x8Bu, 0xF0u,               /* mov rsi, rax */
    0x48u, 0x85u, 0xC0u,               /* test rax, rax */
    0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u, /* je skip_target */
    0x48u, 0x8Bu, 0x13u,               /* mov rdx, [rbx] */
    0x48u, 0x8Bu, 0xCBu,               /* mov rcx, rbx */
    0xFFu, 0x92u, 0xD8u, 0x00u, 0x00u, 0x00u, /* call qword [rdx+0xD8] */
    0x84u, 0xC0u,                      /* test al, al */
    0x75u, 0x0Du                       /* jne +0x0D */
};
static const uint8_t kAnimCollectMask32[AC_ANCHOR_LEN] = {
    1,1,1,1, 1,1,1, 1,1,1,
    1,1,0,0,0,0,
    1,1,1, 1,1,1, 1,1,1,1,1,1,
    1,1, 1,1
};

typedef void (*ScheduleParallelForFn)(
    void* fence_rcx,
    uintptr_t job_fn_rdx,
    uint8_t* entries_r8,
    uint64_t count_r9,
    uint64_t stk20,
    uint32_t stk28,
    uint32_t stk30,
    uint64_t stk38);

typedef struct AnimFilterEntry {
    uintptr_t anim_ptr;
    uintptr_t vis_anim_ptr;
    uintptr_t graph_ptr;
    uintptr_t phase_key;
    uint64_t last_eval_clock_us;
    float acc_dt;
    uint32_t last_eval_frame;
    uint8_t tier;
    uint8_t bucket;
    uint8_t is_arms;
    uint8_t pad0;
} AnimFilterEntry;

typedef struct AnimFilterHashSlot {
    uintptr_t key;
    uint16_t entry_idx; /* 1-based index into g_entries[bank] (0 = empty) */
} AnimFilterHashSlot;

typedef struct AnimPlayerSlot {
    uintptr_t player_key;
    uint16_t body_idx;
    uint16_t arms_idx;
    uint32_t pad0;
} AnimPlayerSlot;

typedef struct PgEvalHookState {
    PerfOptStubHeader hdr;
    uintptr_t site;
    void* stub_page;
    uint32_t stub_bytes;
    int32_t installed;
    uint8_t orig5[5];
    uint8_t pad0[3];
    uint64_t eval_calls;
    uint64_t passthrough_calls;
    uint64_t graphs_emitted;
    uint64_t graphs_skipped;
    uint64_t dt_flushes;
    uint64_t fence_skips;
} PgEvalHookState;

typedef struct AnimCollectHookState {
    PerfOptStubHeader hdr;
    uintptr_t site;
    uintptr_t skip_target;
    void* stub_page;
    uint32_t stub_bytes;
    int32_t installed;
    uint8_t orig12[12];
    uint8_t pad0[4];
    uint64_t anims_kept;
    uint64_t anims_skipped;
} AnimCollectHookState;

static AnimFilterEntry g_entries[2][ANIM_FILTER_MAX_ENTRIES];
static AnimFilterHashSlot g_anim_hash[2][ANIM_FILTER_HASH_SLOTS];
static AnimFilterHashSlot g_graph_hash[2][ANIM_FILTER_HASH_SLOTS];
static AnimPlayerSlot g_player_hash[2][ANIM_FILTER_HASH_SLOTS];
static uint32_t g_entry_count[2] = { 0u, 0u };
static uint32_t g_active_bank = 0u;

static uint32_t g_anim_frame = 0u;
static uint32_t g_last_filter_frame = 0u;
static int32_t g_anim_raid_active = 0;
static int32_t g_anim_filter_enabled = 1;
static int32_t g_filter_ai_arms = 1;
static uint32_t g_mid_stride_mask = 3u;
static uint32_t g_far_stride_mask = 7u;
static uint32_t g_mid_period_us = 25000u; /* 40 Hz */
static uint32_t g_far_period_us = 50000u; /* 20 Hz */
static uint32_t g_visible_cap_period_us = 0u; /* 0 = uncapped (16667 us = 60 Hz Balanced60Hz) */
static int32_t g_ignore_hw_vis = 0;

PERFOPT_API void perfopt_unity_anim_filter_set_ignore_hw_visible(int32_t ignore) {
    __atomic_store_n(&g_ignore_hw_vis, ignore ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_unity_anim_filter_get_ignore_hw_visible(void) {
    return __atomic_load_n(&g_ignore_hw_vis, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_unity_anim_filter_set_periods_us(uint32_t mid_period_us, uint32_t far_period_us) {
    if (mid_period_us > 250000u) mid_period_us = 250000u;
    if (far_period_us > 250000u) far_period_us = 250000u;
    __atomic_store_n(&g_mid_period_us, mid_period_us, __ATOMIC_RELEASE);
    __atomic_store_n(&g_far_period_us, far_period_us, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_unity_anim_filter_set_visible_period_us(uint32_t visible_period_us) {
    if (visible_period_us > 250000u) visible_period_us = 250000u;
    __atomic_store_n(&g_visible_cap_period_us, visible_period_us, __ATOMIC_RELEASE);
}

PERFOPT_API uint32_t perfopt_unity_anim_filter_get_visible_period_us(void) {
    return __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_ACQUIRE);
}

static __attribute__((aligned(64))) uint8_t g_filtered_entries[ANIM_FILTER_SCRATCH_CAP * PLAYABLE_EVAL_ENTRY_SIZE];

static PgEvalHookState g_pg_eval = { 0 };
static AnimCollectHookState g_anim_collect = { 0 };

static inline uintptr_t resolve_animator_playable_graph(uintptr_t anim_ptr) {
    if (anim_ptr < 0x10000u) return 0u;
    const uintptr_t h = *(const uintptr_t*)(anim_ptr + ANIM_OFF_PLAYABLE_HANDLE_PTR);
    if (h < 0x10000u) return 0u;
    const uint32_t ver = *(const uint32_t*)(anim_ptr + ANIM_OFF_PLAYABLE_HANDLE_VER) & 0xFFFFFFFEu;
    if (*(const uint32_t*)(h + HANDLE_ENTRY_OFF_VER) != ver) return 0u;
    return *(const uintptr_t*)(h + HANDLE_ENTRY_OFF_GRAPH);
}

static inline AnimFilterEntry* lookup_slot(uint32_t bank, const AnimFilterHashSlot* tbl, uintptr_t key) {
    if (key == 0u) return NULL;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)key, ANIM_FILTER_HASH_MASK);
    for (uint32_t p = 0u; p < ANIM_FILTER_HASH_SLOTS; ++p) {
        const AnimFilterHashSlot* s = &tbl[(start + p) & ANIM_FILTER_HASH_MASK];
        if (s->entry_idx == 0u) return NULL;
        if (s->key == key) return &g_entries[bank][s->entry_idx - 1u];
    }
    return NULL;
}

static void insert_slot(AnimFilterHashSlot* tbl, uintptr_t key, uint16_t one_based_idx) {
    if (key == 0u || one_based_idx == 0u) return;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)key, ANIM_FILTER_HASH_MASK);
    for (uint32_t p = 0u; p < ANIM_FILTER_HASH_SLOTS; ++p) {
        AnimFilterHashSlot* s = &tbl[(start + p) & ANIM_FILTER_HASH_MASK];
        if (s->entry_idx == 0u) {
            s->key = key;
            s->entry_idx = one_based_idx;
            return;
        }
        if (s->key == key) {
            return;
        }
    }
}

static inline const AnimPlayerSlot* lookup_player_slot(const AnimPlayerSlot* tbl, uintptr_t player_key) {
    if (player_key == 0u) return NULL;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)player_key, ANIM_FILTER_HASH_MASK);
    for (uint32_t p = 0u; p < ANIM_FILTER_HASH_SLOTS; ++p) {
        const AnimPlayerSlot* s = &tbl[(start + p) & ANIM_FILTER_HASH_MASK];
        if (s->player_key == 0u) return NULL;
        if (s->player_key == player_key) return s;
    }
    return NULL;
}

static void upsert_player_slot(AnimPlayerSlot* tbl, uintptr_t player_key, uint16_t one_based_idx, uint8_t is_arms) {
    if (player_key == 0u || one_based_idx == 0u) return;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)player_key, ANIM_FILTER_HASH_MASK);
    for (uint32_t p = 0u; p < ANIM_FILTER_HASH_SLOTS; ++p) {
        AnimPlayerSlot* s = &tbl[(start + p) & ANIM_FILTER_HASH_MASK];
        if (s->player_key == 0u || s->player_key == player_key) {
            s->player_key = player_key;
            if (is_arms != 0u) {
                s->arms_idx = one_based_idx;
            } else {
                s->body_idx = one_based_idx;
            }
            return;
        }
    }
}

static void add_anim_entry(
    uint32_t next_bank,
    uint32_t prev_bank,
    uintptr_t anim_ptr,
    uintptr_t vis_anim_ptr,
    uintptr_t graph_ptr,
    uintptr_t phase_key,
    uint8_t tier,
    uint8_t bucket,
    uint8_t is_arms)
{
    if (anim_ptr == 0u || g_entry_count[next_bank] >= ANIM_FILTER_MAX_ENTRIES) return;
    if (lookup_slot(next_bank, g_anim_hash[next_bank], anim_ptr) != NULL) return;

    const uint32_t idx = g_entry_count[next_bank]++;
    AnimFilterEntry* dst = &g_entries[next_bank][idx];
    dst->anim_ptr = anim_ptr;
    dst->vis_anim_ptr = vis_anim_ptr ? vis_anim_ptr : anim_ptr;
    dst->graph_ptr = (graph_ptr != 0u) ? graph_ptr : resolve_animator_playable_graph(anim_ptr);
    dst->phase_key = phase_key ? phase_key : dst->vis_anim_ptr;
    dst->tier = tier;
    dst->bucket = (uint8_t)(bucket & 7u);
    dst->is_arms = is_arms ? 1u : 0u;
    dst->pad0 = 0u;

    const AnimFilterEntry* prev = lookup_slot(prev_bank, g_anim_hash[prev_bank], anim_ptr);
    if (prev != NULL) {
        dst->acc_dt = prev->acc_dt;
        dst->last_eval_frame = prev->last_eval_frame;
        dst->last_eval_clock_us = prev->last_eval_clock_us;
    } else {
        dst->acc_dt = 0.0f;
        dst->last_eval_frame = 0u;
        dst->last_eval_clock_us = 0ULL;
    }

    const uint16_t one_idx = (uint16_t)(idx + 1u);
    insert_slot(g_anim_hash[next_bank], anim_ptr, one_idx);
    if (dst->graph_ptr != 0u) {
        insert_slot(g_graph_hash[next_bank], dst->graph_ptr, one_idx);
    }
    if (dst->phase_key != 0u) {
        upsert_player_slot(g_player_hash[next_bank], dst->phase_key, one_idx, dst->is_arms);
    }
}

PERFOPT_API void perfopt_unity_anim_filter_set_frame(uint32_t frame) {
    __atomic_store_n(&g_anim_frame, frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_unity_anim_filter_clear_bots(void) {
    const uint32_t cur = __atomic_load_n(&g_active_bank, __ATOMIC_ACQUIRE);
    const uint32_t next = cur ^ 1u;
    g_entry_count[next] = 0u;
    memset(g_entries[next], 0, sizeof(g_entries[next]));
    memset(g_anim_hash[next], 0, sizeof(g_anim_hash[next]));
    memset(g_graph_hash[next], 0, sizeof(g_graph_hash[next]));
    memset(g_player_hash[next], 0, sizeof(g_player_hash[next]));
    __atomic_store_n(&g_last_filter_frame, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_active_bank, next, __ATOMIC_RELEASE);
    g_entry_count[cur] = 0u;
    memset(g_entries[cur], 0, sizeof(g_entries[cur]));
    memset(g_anim_hash[cur], 0, sizeof(g_anim_hash[cur]));
    memset(g_graph_hash[cur], 0, sizeof(g_graph_hash[cur]));
    memset(g_player_hash[cur], 0, sizeof(g_player_hash[cur]));
}

PERFOPT_API void perfopt_unity_anim_filter_sync_bots_ex(
    int32_t count,
    const uintptr_t* body_anims,
    const uintptr_t* arms_anims,
    const uintptr_t* body_graphs_opt,
    const uintptr_t* arms_graphs_opt,
    const uintptr_t* phase_keys_opt,
    const uint8_t* tiers,
    const uint8_t* buckets)
{
    const uint32_t prev = __atomic_load_n(&g_active_bank, __ATOMIC_ACQUIRE);
    const uint32_t next = prev ^ 1u;
    g_entry_count[next] = 0u;
    memset(g_anim_hash[next], 0, sizeof(g_anim_hash[next]));
    memset(g_graph_hash[next], 0, sizeof(g_graph_hash[next]));
    memset(g_player_hash[next], 0, sizeof(g_player_hash[next]));

    if (count > 0 && body_anims != NULL && tiers != NULL && buckets != NULL) {
        const uint32_t limit = ((uint32_t)count > ANIM_FILTER_MAX_BOTS) ? ANIM_FILTER_MAX_BOTS : (uint32_t)count;
        for (uint32_t i = 0u; i < limit; ++i) {
            const uintptr_t b_anim = body_anims[i];
            const uintptr_t a_anim = (arms_anims != NULL) ? arms_anims[i] : 0u;
            const uintptr_t b_graph = (body_graphs_opt != NULL) ? body_graphs_opt[i] : 0u;
            const uintptr_t a_graph = (arms_graphs_opt != NULL) ? arms_graphs_opt[i] : 0u;
            const uint8_t t = tiers[i];
            const uint8_t b = buckets[i];
            const uintptr_t fallback_pkey = (b_anim != 0u) ? b_anim : a_anim;
            const uintptr_t pkey = (phase_keys_opt != NULL && phase_keys_opt[i] != 0u) ? phase_keys_opt[i] : fallback_pkey;
            if (b_anim != 0u) {
                add_anim_entry(next, prev, b_anim, b_anim, b_graph, pkey, t, b, 0u);
            }
            if (a_anim != 0u) {
                add_anim_entry(next, prev, a_anim, fallback_pkey, a_graph, pkey, t, b, 1u);
            }
        }
    }

    __atomic_store_n(&g_active_bank, next, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_unity_anim_filter_sync_bots(
    int32_t count,
    const uintptr_t* body_anims,
    const uintptr_t* arms_anims,
    const uintptr_t* body_graphs_opt,
    const uintptr_t* arms_graphs_opt,
    const uint8_t* tiers,
    const uint8_t* buckets)
{
    perfopt_unity_anim_filter_sync_bots_ex(
        count, body_anims, arms_anims, body_graphs_opt, arms_graphs_opt, NULL, tiers, buckets);
}

static inline int entry_is_hw_visible(const AnimFilterEntry* e) {
    if (__atomic_load_n(&g_ignore_hw_vis, __ATOMIC_RELAXED) != 0) return 0;
    if (e->vis_anim_ptr < 0x10000u) return 0;
    return (*(const uint8_t*)(e->vis_anim_ptr + ANIM_OFF_VISIBLE) != 0u) ? 1 : 0;
}

static inline size_t entry_dt_offset_for_mode(int32_t upd_mode) {
    if (upd_mode == 1) return ENTRY_OFF_GAMETIME_DT;
    if (upd_mode == 2) return ENTRY_OFF_UNSCALED_DT;
    return ENTRY_OFF_DSP_DT;
}

static inline uint32_t entry_stride_mask(const AnimFilterEntry* e) {
    if (e->tier == PERFOPT_TIER_VISIBLE_CAPPED) {
        return 1u;
    }
    if (e->is_arms != 0u && __atomic_load_n(&g_filter_ai_arms, __ATOMIC_RELAXED) != 0) {
        return __atomic_load_n(&g_far_stride_mask, __ATOMIC_RELAXED);
    }
    if (e->tier <= 1u) {
        return __atomic_load_n(&g_mid_stride_mask, __ATOMIC_RELAXED);
    }
    return __atomic_load_n(&g_far_stride_mask, __ATOMIC_RELAXED);
}

static inline uint32_t entry_period_us(const AnimFilterEntry* e) {
    if (e->tier == PERFOPT_TIER_VISIBLE_CAPPED) {
        return __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED);
    }
    if (e->is_arms != 0u && __atomic_load_n(&g_filter_ai_arms, __ATOMIC_RELAXED) != 0) {
        return __atomic_load_n(&g_far_period_us, __ATOMIC_RELAXED);
    }
    if (e->tier <= 1u) {
        return __atomic_load_n(&g_mid_period_us, __ATOMIC_RELAXED);
    }
    return __atomic_load_n(&g_far_period_us, __ATOMIC_RELAXED);
}

static void playable_eval_filter_dispatch(
    void* fence_rcx,
    uintptr_t job_fn_rdx,
    uint8_t* entries_r8,
    uint64_t count_r9,
    uint64_t stk20,
    uint32_t stk28,
    uint32_t stk30,
    uint64_t stk38)
{
    ScheduleParallelForFn orig_fn = (ScheduleParallelForFn)(uintptr_t)g_pg_eval.hdr.orig_target;
    const uint32_t bank = __atomic_load_n(&g_active_bank, __ATOMIC_ACQUIRE);
    const uint32_t tracked = g_entry_count[bank];

    if (!__atomic_load_n(&g_anim_raid_active, __ATOMIC_ACQUIRE)
        || tracked == 0u
        || entries_r8 == NULL
        || count_r9 == 0u
        || count_r9 > ANIM_FILTER_SCRATCH_CAP)
    {
        ++g_pg_eval.passthrough_calls;
        orig_fn(fence_rcx, job_fn_rdx, entries_r8, count_r9, stk20, stk28, stk30, stk38);
        return;
    }

    ++g_pg_eval.eval_calls;
    const uint32_t cur_frame = __atomic_load_n(&g_anim_frame, __ATOMIC_RELAXED);
    __atomic_store_n(&g_last_filter_frame, cur_frame, __ATOMIC_RELAXED);
    const int use_wall = (perfopt_clock_is_active() != 0u);
    const uint64_t now_us = use_wall ? perfopt_effective_clock_us((int32_t)cur_frame) : 0ULL;
    const uint32_t dt_us = use_wall ? perfopt_effective_dt_us() : 0u;
    const uint32_t vis_period = __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED);
    uint64_t out_count = 0u;
    uint64_t skipped = 0u;
    uint64_t flushes = 0u;

    for (uint64_t i = 0u; i < count_r9; ++i) {
        const uint8_t* src = entries_r8 + (size_t)i * PLAYABLE_EVAL_ENTRY_SIZE;
        const uintptr_t graph_ptr = *(const uintptr_t*)(src + ENTRY_OFF_GRAPH_PTR);
        AnimFilterEntry* e = lookup_slot(bank, g_graph_hash[bank], graph_ptr);

        int keep = 1;
        const int32_t upd_mode = (e != NULL) ? *(const int32_t*)(graph_ptr + GRAPH_OFF_UPDATE_MODE) : 0;
        const size_t dt_off = entry_dt_offset_for_mode(upd_mode);
        if (e != NULL && e->tier != PERFOPT_TIER_FULL && upd_mode >= 0 && upd_mode <= 2) {
            if (e->tier == PERFOPT_TIER_VISIBLE_CAPPED) {
                if (vis_period > 0u) {
                    if (use_wall) {
                        keep = perfopt_wall_hz_should_run(now_us, dt_us, e->phase_key, vis_period);
                    } else {
                        keep = (((cur_frame + (uint32_t)e->bucket) & 1u) == 0u) ? 1 : 0;
                    }
                }
            } else if (!entry_is_hw_visible(e)) {
                if (use_wall) {
                    keep = perfopt_wall_hz_should_run(now_us, dt_us, e->phase_key, entry_period_us(e));
                } else {
                    const uint32_t mask = entry_stride_mask(e);
                    keep = (((cur_frame + (uint32_t)e->bucket) & mask) == 0u) ? 1 : 0;
                }
            }
        }

        if (keep) {
            uint8_t* dst = g_filtered_entries + (size_t)out_count * PLAYABLE_EVAL_ENTRY_SIZE;
            memcpy(dst, src, PLAYABLE_EVAL_ENTRY_SIZE);
            if (e != NULL) {
                if (e->acc_dt > 0.0f) {
                    *(float*)(dst + dt_off) += e->acc_dt;
                    e->acc_dt = 0.0f;
                    ++flushes;
                }
                e->last_eval_frame = cur_frame;
                if (use_wall) e->last_eval_clock_us = now_us;
            }
            ++out_count;
        } else {
            const float dt = *(const float*)(src + dt_off);
            if (dt > 0.0f && dt < 0.25f) {
                float acc = e->acc_dt + dt;
                if (acc > 0.25f) acc = 0.25f;
                e->acc_dt = acc;
            }
            ++skipped;
        }
    }

    g_pg_eval.graphs_emitted += out_count;
    g_pg_eval.graphs_skipped += skipped;
    g_pg_eval.dt_flushes += flushes;

    if (out_count == 0u) {
        ++g_pg_eval.fence_skips;
        return;
    }

    orig_fn(fence_rcx, job_fn_rdx, g_filtered_entries, out_count, stk20, stk28, stk30, stk38);
}

static int32_t anim_collect_should_skip(uintptr_t anim_rbx) {
    if (!__atomic_load_n(&g_anim_raid_active, __ATOMIC_ACQUIRE) || anim_rbx == 0u) {
        ++g_anim_collect.anims_kept;
        return 0;
    }
    const uint32_t bank = __atomic_load_n(&g_active_bank, __ATOMIC_ACQUIRE);
    if (g_entry_count[bank] == 0u) {
        ++g_anim_collect.anims_kept;
        return 0;
    }

    const uint32_t cur_frame = __atomic_load_n(&g_anim_frame, __ATOMIC_RELAXED);
    __atomic_store_n(&g_last_filter_frame, cur_frame, __ATOMIC_RELAXED);

    AnimFilterEntry* e = lookup_slot(bank, g_anim_hash[bank], anim_rbx);
    const uint32_t vis_period = __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED);
    if (e == NULL || e->tier == PERFOPT_TIER_FULL) {
        if (e != NULL) e->last_eval_frame = cur_frame;
        ++g_anim_collect.anims_kept;
        return 0;
    }
    if (e->tier == PERFOPT_TIER_VISIBLE_CAPPED) {
        if (vis_period == 0u) {
            e->last_eval_frame = cur_frame;
            ++g_anim_collect.anims_kept;
            return 0;
        }
    } else if (entry_is_hw_visible(e)) {
        e->last_eval_frame = cur_frame;
        ++g_anim_collect.anims_kept;
        return 0;
    }

    int keep;
    if (perfopt_clock_is_active() != 0u) {
        const uint64_t now_us = perfopt_effective_clock_us((int32_t)cur_frame);
        const uint32_t dt_us = perfopt_effective_dt_us();
        keep = (e->last_eval_clock_us == now_us
                || perfopt_wall_hz_should_run(now_us, dt_us, e->phase_key, entry_period_us(e))) ? 1 : 0;
    } else {
        const uint32_t mask = entry_stride_mask(e);
        keep = (e->last_eval_frame == cur_frame
                || (((cur_frame + (uint32_t)e->bucket) & mask) == 0u)) ? 1 : 0;
    }

    if (keep) {
        e->last_eval_frame = cur_frame;
        ++g_anim_collect.anims_kept;
        return 0;
    }
    ++g_anim_collect.anims_skipped;
    return 1;
}

int32_t perfopt_unity_anim_filter_is_active_on_frame(uint32_t frame) {
    if (__atomic_load_n(&g_anim_raid_active, __ATOMIC_ACQUIRE) == 0
        || __atomic_load_n(&g_anim_filter_enabled, __ATOMIC_ACQUIRE) == 0
        || (!g_pg_eval.installed && !g_anim_collect.installed))
    {
        return 0;
    }
    return (__atomic_load_n(&g_last_filter_frame, __ATOMIC_RELAXED) == frame) ? 1 : 0;
}

int32_t perfopt_unity_anim_filter_can_freeze_visible_ik(uintptr_t player_ptr, uint32_t frame) {
    if (player_ptr == 0u
        || !g_pg_eval.installed
        || !g_anim_collect.installed
        || __atomic_load_n(&g_visible_cap_period_us, __ATOMIC_RELAXED) == 0u
        || perfopt_unity_anim_filter_is_active_on_frame(frame) == 0)
    {
        return 0;
    }

    const uint32_t bank = __atomic_load_n(&g_active_bank, __ATOMIC_ACQUIRE);
    const AnimPlayerSlot* ps = lookup_player_slot(g_player_hash[bank], player_ptr);
    if (ps == NULL || ps->body_idx == 0u) {
        return 0;
    }

    const AnimFilterEntry* body = &g_entries[bank][ps->body_idx - 1u];
    if (body->tier != PERFOPT_TIER_VISIBLE_CAPPED || body->last_eval_frame == frame) {
        return 0;
    }

    if (ps->arms_idx != 0u) {
        const AnimFilterEntry* arms = &g_entries[bank][ps->arms_idx - 1u];
        if (arms->last_eval_frame == frame) {
            return 0;
        }
    }

    return 1;
}

#ifdef _WIN32
static uintptr_t find_unique_masked_anim(
    const uint8_t* base,
    uint32_t size,
    const uint8_t* pat,
    const uint8_t* mask,
    uint32_t pat_len)
{
    if (base == NULL || pat == NULL || mask == NULL || size < pat_len) return 0u;
    uintptr_t found = 0u;
    const uint32_t limit = size - pat_len;
    const uint8_t p0 = pat[0];
    for (uint32_t i = 0u; i <= limit; ++i) {
        if (base[i] != p0) continue;
        int match = 1;
        for (uint32_t k = 1u; k < pat_len; ++k) {
            if (mask[k] != 0u && base[i + k] != pat[k]) {
                match = 0;
                break;
            }
        }
        if (!match) continue;
        if (found != 0u) return 0u;
        found = (uintptr_t)(base + i);
    }
    return found;
}
#endif

static void update_runtime_gates(void) {
    const int32_t active = (__atomic_load_n(&g_anim_filter_enabled, __ATOMIC_ACQUIRE) != 0
                            && __atomic_load_n(&g_anim_raid_active, __ATOMIC_ACQUIRE) != 0) ? 1 : 0;
    if (g_pg_eval.installed) {
        __atomic_store_n(&g_pg_eval.hdr.enabled, active, __ATOMIC_RELEASE);
    }
    if (g_anim_collect.installed) {
        __atomic_store_n(&g_anim_collect.hdr.enabled, active, __ATOMIC_RELEASE);
    }
}

PERFOPT_API void perfopt_unity_anim_filter_uninstall(void) {
#ifdef _WIN32
    __atomic_store_n(&g_anim_raid_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_ignore_hw_vis, 0, __ATOMIC_RELEASE);
    update_runtime_gates();
    if (g_anim_collect.installed) {
        perfopt_unpatch_bytes_rw(g_anim_collect.site, g_anim_collect.orig12, AC_PATCH_LEN);
        if (g_anim_collect.stub_page != NULL) {
            perfopt_free_executable_page(g_anim_collect.stub_page);
            g_anim_collect.stub_page = NULL;
        }
        g_anim_collect.site = 0u;
        g_anim_collect.skip_target = 0u;
        g_anim_collect.stub_bytes = 0u;
        g_anim_collect.installed = 0;
    }
    if (g_pg_eval.installed) {
        perfopt_unpatch_e8_call(g_pg_eval.site, g_pg_eval.orig5);
        if (g_pg_eval.stub_page != NULL) {
            perfopt_free_executable_page(g_pg_eval.stub_page);
            g_pg_eval.stub_page = NULL;
        }
        g_pg_eval.site = 0u;
        g_pg_eval.stub_bytes = 0u;
        g_pg_eval.installed = 0;
    }
    perfopt_unity_anim_filter_clear_bots();
#endif
}

PERFOPT_API int32_t perfopt_unity_anim_filter_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    if (scan_base == 0u || scan_size < 64u) return 0;

    const uintptr_t pg_anchor = find_unique_masked_anim(
        (const uint8_t*)scan_base, scan_size, kPgEvalAnchor48, kPgEvalMask48, PG_ANCHOR_LEN);
    const uintptr_t ac_anchor = find_unique_masked_anim(
        (const uint8_t*)scan_base, scan_size, kAnimCollectAnchor32, kAnimCollectMask32, AC_ANCHOR_LEN);
    if (pg_anchor == 0u || ac_anchor == 0u) {
        return 0;
    }

    const uintptr_t pg_site = pg_anchor + PG_ANCHOR_E8_OFF;
    int32_t pg_rel = 0;
    memcpy(&pg_rel, (const void*)(pg_site + 1u), sizeof(int32_t));
    const uintptr_t pg_orig_target = (uintptr_t)((intptr_t)(pg_site + 5u) + (intptr_t)pg_rel);

    const uintptr_t je_site = ac_anchor + AC_ANCHOR_JE_OFF;
    int32_t je_rel = 0;
    memcpy(&je_rel, (const void*)(je_site + 2u), sizeof(int32_t));
    const uintptr_t ac_skip_target = (uintptr_t)((intptr_t)(je_site + 6u) + (intptr_t)je_rel);
    const uintptr_t ac_site = ac_anchor + AC_ANCHOR_PATCH_OFF;
    const uintptr_t ac_resume_target = ac_site + AC_PATCH_LEN;

    if (g_pg_eval.installed && g_anim_collect.installed) {
        if (g_pg_eval.site == pg_site && g_anim_collect.site == ac_site) {
            return 1;
        }
        perfopt_unity_anim_filter_uninstall();
    } else if (g_pg_eval.installed || g_anim_collect.installed) {
        perfopt_unity_anim_filter_uninstall();
    }

    void* pg_page = perfopt_alloc_near_executable_page(pg_site + 5u);
    void* ac_page = perfopt_alloc_near_executable_page(ac_site + 5u);
    if (pg_page == NULL || ac_page == NULL) {
        if (pg_page != NULL) perfopt_free_executable_page(pg_page);
        if (ac_page != NULL) perfopt_free_executable_page(ac_page);
        return 0;
    }

    memset(&g_pg_eval, 0, sizeof(g_pg_eval));
    g_pg_eval.hdr.enabled = 0;
    g_pg_eval.hdr.dispatch_fn = (uintptr_t)&playable_eval_filter_dispatch;
    g_pg_eval.hdr.orig_target = pg_orig_target;
    const uint32_t pg_len = perfopt_stub_copy_and_bind(
        (uint8_t*)pg_page,
        256u,
        perfopt_stub_e8_tail_start,
        perfopt_stub_e8_tail_end,
        (uint64_t)(uintptr_t)&g_pg_eval.hdr);

    memset(&g_anim_collect, 0, sizeof(g_anim_collect));
    g_anim_collect.hdr.enabled = 0;
    g_anim_collect.hdr.dispatch_fn = (uintptr_t)&anim_collect_should_skip;
    g_anim_collect.hdr.orig_target = ac_resume_target;
    g_anim_collect.hdr.alt_counter = (uint64_t)ac_skip_target;
/* Wave 3A: ac_page is a mid-function E9 jump into UnityPlayer.dll!CollectActiveAnimators.
 * Standalone .pdata MUST NOT be registered on ac_page because rsp lies inside
 * UnityPlayer.dll's already-allocated frame (no return address at [rsp]). */
    const uint32_t ac_len = perfopt_stub_copy_and_bind(
        (uint8_t*)ac_page,
        256u,
        perfopt_stub_unity_anim_collect_gate_start,
        perfopt_stub_unity_anim_collect_gate_end,
        (uint64_t)(uintptr_t)&g_anim_collect.hdr);

    if (pg_len == 0u || ac_len == 0u
        || !perfopt_stub_finalize_rx(pg_page, pg_len)
        || !perfopt_stub_finalize_rx(ac_page, ac_len))
    {
        perfopt_free_executable_page(pg_page);
        perfopt_free_executable_page(ac_page);
        return 0;
    }

    if (!perfopt_patch_e8_call(pg_site, pg_page, g_pg_eval.orig5)) {
        perfopt_free_executable_page(pg_page);
        perfopt_free_executable_page(ac_page);
        return 0;
    }
    if (!perfopt_patch_jmp_prologue(ac_site, ac_page, AC_PATCH_LEN, g_anim_collect.orig12)) {
        perfopt_unpatch_e8_call(pg_site, g_pg_eval.orig5);
        perfopt_free_executable_page(pg_page);
        perfopt_free_executable_page(ac_page);
        return 0;
    }

    g_pg_eval.site = pg_site;
    g_pg_eval.stub_page = pg_page;
    g_pg_eval.stub_bytes = pg_len;
    g_pg_eval.installed = 1;

    g_anim_collect.site = ac_site;
    g_anim_collect.skip_target = ac_skip_target;
    g_anim_collect.stub_page = ac_page;
    g_anim_collect.stub_bytes = ac_len;
    g_anim_collect.installed = 1;

    update_runtime_gates();
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_anim_filter_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_anim_filter_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
    update_runtime_gates();
}

PERFOPT_API void perfopt_unity_anim_filter_set_raid_active(int32_t active) {
    __atomic_store_n(&g_anim_raid_active, active ? 1 : 0, __ATOMIC_RELEASE);
    update_runtime_gates();
    if (!active) {
        perfopt_unity_anim_filter_clear_bots();
    }
}

PERFOPT_API void perfopt_unity_anim_filter_set_filter_ai_arms(int32_t enabled) {
    __atomic_store_n(&g_filter_ai_arms, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_unity_anim_filter_get_filter_ai_arms(void) {
    return __atomic_load_n(&g_filter_ai_arms, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_unity_anim_filter_set_stride_masks(uint32_t mid_mask, uint32_t far_mask) {
    if (mid_mask > 15u) mid_mask = 15u;
    if (far_mask > 31u) far_mask = 31u;
    __atomic_store_n(&g_mid_stride_mask, mid_mask, __ATOMIC_RELEASE);
    __atomic_store_n(&g_far_stride_mask, far_mask, __ATOMIC_RELEASE);
    const uint32_t mid_us = (mid_mask == 0u) ? 0u : ((mid_mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US);
    const uint32_t far_us = (far_mask == 0u) ? 0u : ((far_mask + 1u) * (uint32_t)PERFOPT_FRAME_REF_US);
    perfopt_unity_anim_filter_set_periods_us(mid_us, far_us);
}

PERFOPT_API int32_t perfopt_unity_anim_filter_is_installed(void) {
    return (g_pg_eval.installed && g_anim_collect.installed) ? 1 : 0;
}

PERFOPT_API int32_t perfopt_unity_anim_filter_is_enabled(void) {
    return __atomic_load_n(&g_anim_filter_enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_unity_anim_filter_get_stats(
    uint64_t* out_pg_emitted,
    uint64_t* out_pg_skipped,
    uint64_t* out_pg_flushes,
    uint64_t* out_pg_fence_skips,
    uint64_t* out_anim_kept,
    uint64_t* out_anim_skipped,
    uintptr_t* out_pg_site,
    uintptr_t* out_ac_site)
{
    if (out_pg_emitted != NULL) *out_pg_emitted = g_pg_eval.graphs_emitted;
    if (out_pg_skipped != NULL) *out_pg_skipped = g_pg_eval.graphs_skipped;
    if (out_pg_flushes != NULL) *out_pg_flushes = g_pg_eval.dt_flushes;
    if (out_pg_fence_skips != NULL) *out_pg_fence_skips = g_pg_eval.fence_skips;
    if (out_anim_kept != NULL) *out_anim_kept = g_anim_collect.anims_kept;
    if (out_anim_skipped != NULL) *out_anim_skipped = g_anim_collect.anims_skipped;
    if (out_pg_site != NULL) *out_pg_site = g_pg_eval.site;
    if (out_ac_site != NULL) *out_ac_site = g_anim_collect.site;
}

PERFOPT_API void perfopt_unity_anim_filter_get_pg_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_pg_eval.installed ? (uintptr_t)g_pg_eval.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_pg_eval.installed ? g_pg_eval.stub_bytes : 0u;
}

PERFOPT_API void perfopt_unity_anim_filter_get_ac_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_anim_collect.installed ? (uintptr_t)g_anim_collect.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_anim_collect.installed ? g_anim_collect.stub_bytes : 0u;
}
