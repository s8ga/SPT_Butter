#define PERFOPT_BUILD_DLL
#include "perfopt_bot_late_internal.h"
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Wave 2A.2: Zero-CLR Native BotsControllerOpt
 *
 * Replaces both hot Harmony ModulePatches in `BotsControllerOpt.cs`:
 * 1. `EFT.BotsController.UpdateByUnity()` (15B non-RIP prologue `0x2551AA0`):
 *    Eliminates 6 per-frame Boehm GC Action allocations AND IL_STUB_ReversePInvoke
 *    round-trips by invoking the 6 sub-controller native entrypoints directly in C
 *    in exact vanilla order (preserving `AICoreController.Update` / custom AI brain layers
 *    100%). Falls back cleanly via trampoline whenever disabled or any pointer is null.
 * 2. `BotGroupHostility.UpdateHostilityStatusForAllPlayers()` (15B non-RIP prologue
 *    `0x1BA5A40`): Staggers background hostility sweeps using a 128-slot open-addressed
 *    table with 0-frame wakeup on `GameWorld.RegisteredPlayers` `_version`/`_size` changes.
 * ============================================================================ */

#define BOTS_SUB_COUNT            6u
#define BOTS_CTRL_PROLOGUE_LEN    15u
#define BOTS_HOSTILITY_SLOTS      512u
#define BOTS_HOSTILITY_MASK       (BOTS_HOSTILITY_SLOTS - 1u)
#define BOTS_HOSTILITY_PROBE_LEN  16u
#define BOTS_SPLITMIX_GAMMA       0x9E3779B97F4A7C15ULL
#define BOTS_KNUTH_MULT32         2654435761ULL
#define BOTS_ADD_ENEMY_PRO_LEN    10u
#define BOTS_REM_ENEMY_PRO_LEN    15u
#define BOTS_NEUTRALS_PRO_LEN     12u
#define BOTS_INNER_COLL_MAX       12u
#define BOTS_INNER_BOOL_MAX       4u
#define BOTS_DEFAULT_FALLBACK_MS  333

typedef void (*SubControllerUpdateFn)(uintptr_t instance, uintptr_t method_info);

typedef struct BotsCtrlUpdateHookState {
    PerfOptStubHeader hdr;      /* dispatch=bots_ctrl_update_dispatch, orig_target=trampoline, fast_counter=disabled_vanilla */
    uint64_t direct_frames;
    uint64_t fallback_frames;
    int32_t installed;
    uint32_t stub_bytes;
    int32_t field_offs[BOTS_SUB_COUNT];
    uintptr_t fn_ptrs[BOTS_SUB_COUNT];
    uintptr_t mi_ptrs[BOTS_SUB_COUNT];
    uint8_t mi_live_deref[BOTS_SUB_COUNT];
    uint8_t pad_mi[2];
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[BOTS_CTRL_PROLOGUE_LEN];
    uint8_t pad0;
} BotsCtrlUpdateHookState;

typedef struct HostilitySlot {
    uint64_t key;
    uint64_t last_us;
    uint64_t last_dirty_stamp;
    uint64_t last_alive_dirty;
    uint32_t last_frame;
    int32_t last_world_stamp;
} HostilitySlot;

typedef struct HostilityNotifyHook {
    PerfOptStubHeader hdr;
    uint64_t events;
    int32_t installed;
    uint32_t pro_len;
    uint32_t stub_bytes;
    uint32_t pad0;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[16];
} HostilityNotifyHook;

typedef struct HostilityContainsHook {
    PerfOptStubHeader hdr;
    uint64_t fast_hits;
    uint64_t fallback_calls;
    int32_t installed;
    uint32_t stub_bytes;
    uintptr_t patch_site;
    void* stub_page;
    uint8_t orig5[5];
    uint8_t pad0[3];
} HostilityContainsHook;

typedef struct HostilityHookState {
    PerfOptStubHeader hdr;      /* dispatch=hostility_should_skip, orig_target=trampoline, fast_counter=disabled_executed */
    uint64_t skipped;
    uint64_t executed;
    uint64_t dirty_wakeups;
    uint64_t event_epoch;
    uint64_t rem_enemy_epoch;
    int32_t installed;
    int32_t stride;
    int32_t dirty_gate_enabled;
    int32_t fallback_ms;
    int32_t gw_reg_players_off;
    int32_t gw_alive_players_off;
    int32_t list_items_off;
    int32_t list_size_off;
    int32_t list_ver_off;
    int32_t array_first_off;
    int32_t cached_ptr_off;
    int32_t hos_owned_group_off;
    int32_t hos_inner_data_off;
    int32_t group_members_off;
    int32_t inner_coll_count;
    int32_t inner_bool_count;
    int32_t inner_coll_offs[BOTS_INNER_COLL_MAX];
    int32_t inner_coll_kind[BOTS_INNER_COLL_MAX]; /* 0=HashSet(_count), 1=Dict(_count+_version) */
    int32_t inner_bool_offs[BOTS_INNER_BOOL_MAX];
    int32_t hashset_count_off;
    int32_t dict_count_off;
    int32_t dict_ver_off;
    uintptr_t gw_ptr;
    uint32_t cached_stamp_frame;
    int32_t cached_world_stamp;
    int32_t cached_alive_stamp;
    int32_t prev_alive_size;
    uint32_t stub_bytes;
    uint32_t pad0;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[BOTS_CTRL_PROLOGUE_LEN];
    uint8_t pad1;
} HostilityHookState;

static const uint8_t kUpdateByUnityPrologue15[BOTS_CTRL_PROLOGUE_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u, /* mov [rsp+0x08], rbx */
    0x48u, 0x89u, 0x74u, 0x24u, 0x10u, /* mov [rsp+0x10], rsi */
    0x57u,                             /* push rdi */
    0x48u, 0x83u, 0xECu, 0x20u         /* sub rsp, 0x20 */
};

static const uint8_t kHostilityPrologue15[BOTS_CTRL_PROLOGUE_LEN] = {
    0x48u, 0x8Bu, 0xC4u,               /* mov rax, rsp */
    0x48u, 0x89u, 0x58u, 0x10u,        /* mov [rax+0x10], rbx */
    0x48u, 0x89u, 0x70u, 0x20u,        /* mov [rax+0x20], rsi */
    0x48u, 0x89u, 0x48u, 0x08u         /* mov [rax+0x08], rcx */
};

static const uint8_t kAddEnemyPrologue10[BOTS_ADD_ENEMY_PRO_LEN] = {
    0x40u, 0x55u,                      /* push rbp */
    0x41u, 0x54u,                      /* push r12 */
    0x41u, 0x57u,                      /* push r15 */
    0x48u, 0x83u, 0xECu, 0x40u         /* sub rsp, 0x40 */
};

static const uint8_t kRemEnemyPrologue15[BOTS_REM_ENEMY_PRO_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u, /* mov [rsp+0x10], rbx */
    0x48u, 0x89u, 0x6Cu, 0x24u, 0x18u, /* mov [rsp+0x18], rbp */
    0x48u, 0x89u, 0x74u, 0x24u, 0x20u  /* mov [rsp+0x20], rsi */
};

static const uint8_t kNeutralsPrologue12[BOTS_NEUTRALS_PRO_LEN] = {
    0x40u, 0x56u,                      /* push rsi */
    0x41u, 0x54u,                      /* push r12 */
    0x41u, 0x56u,                      /* push r14 */
    0x41u, 0x57u,                      /* push r15 */
    0x48u, 0x83u, 0xECu, 0x78u         /* sub rsp, 0x78 */
};

static BotsCtrlUpdateHookState g_bots_ctrl_update = { 0 };
static HostilityHookState g_hostility_hook = {
    .stride = 4,
    .dirty_gate_enabled = 1,
    .fallback_ms = BOTS_DEFAULT_FALLBACK_MS,
    .cached_stamp_frame = 0xFFFFFFFFu,
    .prev_alive_size = -1
};
static HostilityContainsHook g_hostility_contains = { 0 };
static HostilityNotifyHook g_hostility_add_enemy = { 0 };
static HostilityNotifyHook g_hostility_rem_enemy = { 0 };
static HostilityNotifyHook g_hostility_neutrals = { 0 };
static HostilitySlot g_hostility_slots[BOTS_HOSTILITY_SLOTS];

static inline uint64_t splitmix64_mix(uint64_t x) {
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static inline uint64_t mix_stamp64(uint64_t h, uint64_t v) {
    return splitmix64_mix(h ^ (v + BOTS_SPLITMIX_GAMMA));
}

void perfopt_bots_ctrl_reset_state(void) {
    memset(g_hostility_slots, 0, sizeof(g_hostility_slots));
    g_hostility_hook.cached_stamp_frame = 0xFFFFFFFFu;
    g_hostility_hook.cached_world_stamp = 0;
    g_hostility_hook.cached_alive_stamp = 0;
    g_hostility_hook.prev_alive_size = -1;
}

PERFOPT_API void perfopt_bots_ctrl_set_gameworld(uintptr_t gw_ptr) {
    const uintptr_t prev = __atomic_load_n(&g_hostility_hook.gw_ptr, __ATOMIC_RELAXED);
    if (prev != gw_ptr) {
        __atomic_store_n(&g_hostility_hook.gw_ptr, gw_ptr, __ATOMIC_RELEASE);
        g_hostility_hook.cached_stamp_frame = 0xFFFFFFFFu;
        g_hostility_hook.cached_world_stamp = 0;
        g_hostility_hook.cached_alive_stamp = 0;
        g_hostility_hook.prev_alive_size = -1;
    }
}

static int32_t bots_ctrl_update_dispatch(uintptr_t inst_ptr) {
    if (inst_ptr == 0) {
        ++g_bots_ctrl_update.fallback_frames;
        return 0;
    }

    uintptr_t subs[BOTS_SUB_COUNT];
    for (uint32_t i = 0; i < BOTS_SUB_COUNT; ++i) {
        const uintptr_t sub = *(const uintptr_t*)(inst_ptr + (uintptr_t)g_bots_ctrl_update.field_offs[i]);
        if (sub == 0) {
            ++g_bots_ctrl_update.fallback_frames;
            return 0;
        }
        subs[i] = sub;
    }

    for (uint32_t i = 0; i < BOTS_SUB_COUNT; ++i) {
        const uintptr_t mi = g_bots_ctrl_update.mi_ptrs[i];
        uintptr_t target_fn = g_bots_ctrl_update.fn_ptrs[i];
        if (g_bots_ctrl_update.mi_live_deref[i] != 0u && mi != 0u) {
            const uintptr_t live_fn = __atomic_load_n((const uintptr_t*)mi, __ATOMIC_ACQUIRE);
            if (live_fn != 0u) {
                target_fn = live_fn;
            }
        }
        SubControllerUpdateFn fn = (SubControllerUpdateFn)target_fn;
        fn(subs[i], mi);
    }

    ++g_bots_ctrl_update.direct_frames;
    return 1;
}

static int32_t get_world_players_stamp(uint32_t frame, int32_t* out_alive_stamp) {
    if (frame == g_hostility_hook.cached_stamp_frame) {
        if (out_alive_stamp != NULL) *out_alive_stamp = g_hostility_hook.cached_alive_stamp;
        return g_hostility_hook.cached_world_stamp;
    }
    g_hostility_hook.cached_stamp_frame = frame;

    const uintptr_t gw_ptr = __atomic_load_n(&g_hostility_hook.gw_ptr, __ATOMIC_ACQUIRE);
    if (gw_ptr == 0
        || g_hostility_hook.gw_reg_players_off <= 0
        || g_hostility_hook.list_size_off <= 0
        || g_hostility_hook.list_ver_off <= 0)
    {
        g_hostility_hook.cached_world_stamp = 0;
        g_hostility_hook.cached_alive_stamp = 0;
        if (out_alive_stamp != NULL) *out_alive_stamp = 0;
        return 0;
    }

    if (g_hostility_hook.cached_ptr_off > 0
        && *(const uintptr_t*)(gw_ptr + (uintptr_t)g_hostility_hook.cached_ptr_off) == 0)
    {
        g_hostility_hook.cached_world_stamp = 0;
        g_hostility_hook.cached_alive_stamp = 0;
        if (out_alive_stamp != NULL) *out_alive_stamp = 0;
        return 0;
    }

    const uintptr_t reg_ptr = *(const uintptr_t*)(gw_ptr + (uintptr_t)g_hostility_hook.gw_reg_players_off);
    if (reg_ptr == 0) {
        g_hostility_hook.cached_world_stamp = 0;
        g_hostility_hook.cached_alive_stamp = 0;
        if (out_alive_stamp != NULL) *out_alive_stamp = 0;
        return 0;
    }

    const int32_t size = *(const int32_t*)(reg_ptr + (uintptr_t)g_hostility_hook.list_size_off);
    const int32_t ver = *(const int32_t*)(reg_ptr + (uintptr_t)g_hostility_hook.list_ver_off);
    uint64_t st = mix_stamp64(0xCBF29CE484222325ULL, ((uint64_t)(uint32_t)ver << 32) | (uint32_t)size);
    int32_t alive_st = 0;
    if (g_hostility_hook.gw_alive_players_off > 0) {
        const uintptr_t alive_ptr = *(const uintptr_t*)(gw_ptr + (uintptr_t)g_hostility_hook.gw_alive_players_off);
        if (alive_ptr != 0u) {
            const int32_t asz = *(const int32_t*)(alive_ptr + (uintptr_t)g_hostility_hook.list_size_off);
            const int32_t aver = *(const int32_t*)(alive_ptr + (uintptr_t)g_hostility_hook.list_ver_off);
            const uint64_t ah = mix_stamp64(0x517CC1B727220A95ULL, ((uint64_t)(uint32_t)aver << 32) | (uint32_t)asz);
            alive_st = (int32_t)(ah ^ (ah >> 32));
            /* Keep new spawns (size growth) as 0-frame immediate wakeups; stagger pure death removals. */
            if (g_hostility_hook.prev_alive_size >= 0 && asz > g_hostility_hook.prev_alive_size) {
                st = mix_stamp64(st, ah);
            }
            g_hostility_hook.prev_alive_size = asz;
        }
    }
    const int32_t stamp = (int32_t)(st ^ (st >> 32));
    g_hostility_hook.cached_world_stamp = stamp;
    g_hostility_hook.cached_alive_stamp = alive_st;
    if (out_alive_stamp != NULL) *out_alive_stamp = alive_st;
    return stamp;
}

static uint64_t compute_hostility_dirty_stamp(uintptr_t inst_ptr, int32_t world_stamp) {
    uint64_t h = 0x9E3779B97F4A7C15ULL;
    h = mix_stamp64(h, (uint64_t)(uint32_t)world_stamp);
    h = mix_stamp64(h, __atomic_load_n(&g_hostility_hook.event_epoch, __ATOMIC_RELAXED));

    if (inst_ptr != 0u && g_hostility_hook.hos_owned_group_off > 0
        && g_hostility_hook.group_members_off > 0 && g_hostility_hook.list_size_off > 0)
    {
        const uintptr_t grp = *(const uintptr_t*)(inst_ptr + (uintptr_t)g_hostility_hook.hos_owned_group_off);
        if (grp != 0u) {
            const uintptr_t mem = *(const uintptr_t*)(grp + (uintptr_t)g_hostility_hook.group_members_off);
            if (mem != 0u) {
                const int32_t msz = *(const int32_t*)(mem + (uintptr_t)g_hostility_hook.list_size_off);
                const int32_t mver = (g_hostility_hook.list_ver_off > 0)
                    ? *(const int32_t*)(mem + (uintptr_t)g_hostility_hook.list_ver_off) : 0;
                h = mix_stamp64(h, ((uint64_t)(uint32_t)mver << 32) | (uint32_t)msz);
            }
        }
    }

    if (inst_ptr != 0u && g_hostility_hook.hos_inner_data_off > 0) {
        const uintptr_t inner = *(const uintptr_t*)(inst_ptr + (uintptr_t)g_hostility_hook.hos_inner_data_off);
        if (inner != 0u) {
            for (int32_t i = 0; i < g_hostility_hook.inner_coll_count; ++i) {
                const int32_t off = g_hostility_hook.inner_coll_offs[i];
                if (off <= 0) continue;
                const uintptr_t coll = *(const uintptr_t*)(inner + (uintptr_t)off);
                if (coll == 0u) {
                    h = mix_stamp64(h, (uint64_t)(uint32_t)(i + 1) << 56);
                    continue;
                }
                if (g_hostility_hook.inner_coll_kind[i] == 0) {
                    const int32_t cnt = (g_hostility_hook.hashset_count_off > 0)
                        ? *(const int32_t*)(coll + (uintptr_t)g_hostility_hook.hashset_count_off) : 0;
                    h = mix_stamp64(h, ((uint64_t)(uint32_t)i << 32) | (uint32_t)cnt);
                } else {
                    const int32_t cnt = (g_hostility_hook.dict_count_off > 0)
                        ? *(const int32_t*)(coll + (uintptr_t)g_hostility_hook.dict_count_off) : 0;
                    const int32_t ver = (g_hostility_hook.dict_ver_off > 0)
                        ? *(const int32_t*)(coll + (uintptr_t)g_hostility_hook.dict_ver_off) : 0;
                    h = mix_stamp64(h, ((uint64_t)(uint32_t)ver << 32) | (uint32_t)cnt);
                }
            }
            uint64_t flags = 0ULL;
            for (int32_t i = 0; i < g_hostility_hook.inner_bool_count; ++i) {
                const int32_t off = g_hostility_hook.inner_bool_offs[i];
                if (off > 0 && *(const uint8_t*)(inner + (uintptr_t)off) != 0u) {
                    flags |= (1ULL << (uint32_t)i);
                }
            }
            h = mix_stamp64(h, flags);
        }
    }
    return h;
}

typedef uint8_t (*EnumerableContainsFn)(uintptr_t list_ptr, uintptr_t item_ptr, uintptr_t method_info);

static uint8_t hostility_members_contains_fast(uintptr_t list_ptr, uintptr_t bot_ptr, uintptr_t method_info) {
    const int32_t items_off = g_hostility_hook.list_items_off;
    const int32_t size_off = g_hostility_hook.list_size_off;
    const int32_t first_off = g_hostility_hook.array_first_off;
    if (list_ptr != 0u && items_off > 0 && size_off > 0 && first_off > 0) {
        const int32_t size = *(const int32_t*)(list_ptr + (uintptr_t)size_off);
        const uintptr_t items = *(const uintptr_t*)(list_ptr + (uintptr_t)items_off);
        if (size >= 0 && size <= 4096 && items != 0u) {
            const uintptr_t* arr = (const uintptr_t*)(items + (uintptr_t)first_off);
            for (int32_t i = 0; i < size; ++i) {
                if (arr[i] == bot_ptr) {
                    ++g_hostility_contains.fast_hits;
                    return 1u;
                }
            }
            ++g_hostility_contains.fast_hits;
            return 0u;
        }
    }
    ++g_hostility_contains.fallback_calls;
    EnumerableContainsFn orig = (EnumerableContainsFn)g_hostility_contains.hdr.orig_target;
    return orig ? orig(list_ptr, bot_ptr, method_info) : 0u;
}

static int32_t hostility_event_notify_void(uintptr_t inst_ptr) {
    (void)inst_ptr;
    __atomic_fetch_add(&g_hostility_hook.event_epoch, 1ULL, __ATOMIC_RELEASE);
    ++g_hostility_add_enemy.events;
    return 0; /* Never skip original method. */
}

static int32_t hostility_event_notify_rem(uintptr_t inst_ptr) {
    (void)inst_ptr;
    __atomic_fetch_add(&g_hostility_hook.rem_enemy_epoch, 1ULL, __ATOMIC_RELEASE);
    ++g_hostility_rem_enemy.events;
    return 0;
}

static int32_t hostility_event_notify_neu(uintptr_t inst_ptr) {
    (void)inst_ptr;
    __atomic_fetch_add(&g_hostility_hook.event_epoch, 1ULL, __ATOMIC_RELEASE);
    ++g_hostility_neutrals.events;
    return 0; /* Never skip original method; void_gate restores all regs & stack args and tail-jumps to orig_trampoline. */
}

static int32_t hostility_should_skip(uintptr_t inst_ptr) {
    const int32_t stride = __atomic_load_n(&g_hostility_hook.stride, __ATOMIC_RELAXED);
    const int32_t dirty_en = __atomic_load_n(&g_hostility_hook.dirty_gate_enabled, __ATOMIC_RELAXED);
    const int32_t fallback_ms = __atomic_load_n(&g_hostility_hook.fallback_ms, __ATOMIC_RELAXED);
    if (inst_ptr == 0 || (stride <= 1 && (!dirty_en || fallback_ms <= 0))) {
        return 0;
    }

    const uint64_t key = (uint64_t)inst_ptr;
    const uint32_t frame = perfopt_bot_late_get_frame();
    const uint64_t now_us = perfopt_effective_clock_us((int32_t)frame);
    const uint64_t period_us = (dirty_en && fallback_ms > 0)
        ? ((uint64_t)(uint32_t)fallback_ms * 1000ULL)
        : ((uint64_t)(uint32_t)stride * PERFOPT_FRAME_REF_US);
    int32_t alive_stamp = 0;
    const int32_t world_stamp = get_world_players_stamp(frame, &alive_stamp);
    const uint64_t dirty_stamp = dirty_en ? compute_hostility_dirty_stamp(inst_ptr, world_stamp) : (uint64_t)(uint32_t)world_stamp;
    const uint64_t alive_dirty = ((uint64_t)(uint32_t)alive_stamp << 32) ^ __atomic_load_n(&g_hostility_hook.rem_enemy_epoch, __ATOMIC_RELAXED);
    const uint32_t start = (uint32_t)((((key ^ (key >> 17)) * BOTS_SPLITMIX_GAMMA) >> 48) & BOTS_HOSTILITY_MASK);

    int32_t found_idx = -1;
    int32_t empty_idx = -1;
    int32_t oldest_idx = (int32_t)start;
    uint64_t oldest_us = 0xFFFFFFFFFFFFFFFFULL;

    for (uint32_t p = 0; p < BOTS_HOSTILITY_PROBE_LEN; ++p) {
        const int32_t idx = (int32_t)((start + p) & BOTS_HOSTILITY_MASK);
        const uint64_t cand = g_hostility_slots[idx].key;
        if (cand == key) {
            found_idx = idx;
            break;
        }
        if (cand == 0) {
            if (empty_idx < 0) empty_idx = idx;
        } else if (g_hostility_slots[idx].last_us < oldest_us) {
            oldest_us = g_hostility_slots[idx].last_us;
            oldest_idx = idx;
        }
    }

    if (found_idx < 0) {
        const int32_t dst = (empty_idx >= 0) ? empty_idx : oldest_idx;
        const uint64_t phase_off = (perfopt_clock_is_active() != 0u) ? perfopt_ptr_phase_us(inst_ptr, (uint32_t)period_us) : 0ULL;
        g_hostility_slots[dst].key = key;
        g_hostility_slots[dst].last_frame = frame;
        g_hostility_slots[dst].last_us = (now_us > phase_off) ? (now_us - phase_off) : now_us;
        g_hostility_slots[dst].last_world_stamp = world_stamp;
        g_hostility_slots[dst].last_dirty_stamp = dirty_stamp;
        g_hostility_slots[dst].last_alive_dirty = alive_dirty;
        ++g_hostility_hook.executed;
        return 0;
    }

    HostilitySlot* slot = &g_hostility_slots[found_idx];
    const int dirty_changed = dirty_en
        ? (slot->last_dirty_stamp != dirty_stamp)
        : (slot->last_world_stamp != world_stamp);
    const int alive_rem_changed = (dirty_en && slot->last_alive_dirty != alive_dirty);
    const int use_wall = (dirty_en && fallback_ms > 0) || (perfopt_clock_is_active() != 0u);
    int should_run;
    if (dirty_changed) {
        ++g_hostility_hook.dirty_wakeups;
        should_run = 1;
    } else if (alive_rem_changed) {
        const uint32_t stg = (stride > 1) ? (uint32_t)stride : 4u;
        const uint32_t bucket = (uint32_t)((((key >> 4) * BOTS_KNUTH_MULT32) & 0x7FFFFFFFULL) % (uint64_t)stg);
        const int32_t age = (int32_t)(frame - slot->last_frame);
        if (age < 0 || age >= (int32_t)stg || (((frame + bucket) % stg) == 0u)) {
            ++g_hostility_hook.dirty_wakeups;
            should_run = 1;
        } else {
            should_run = 0;
        }
    } else if (use_wall) {
        should_run = (now_us < slot->last_us)
            || ((now_us - slot->last_us) >= period_us);
    } else {
        const int32_t age = (int32_t)(frame - slot->last_frame);
        const uint32_t bucket = (uint32_t)((((key >> 4) * BOTS_KNUTH_MULT32) & 0x7FFFFFFFULL) % (uint64_t)(uint32_t)stride);
        should_run = (age < 0)
            || (age >= stride)
            || (((frame + bucket) % (uint32_t)stride) == 0u);
    }

    if (!should_run) {
        ++g_hostility_hook.skipped;
        return 1;
    }

    slot->last_frame = frame;
    slot->last_us = now_us;
    slot->last_world_stamp = world_stamp;
    slot->last_dirty_stamp = dirty_stamp;
    slot->last_alive_dirty = alive_dirty;
    ++g_hostility_hook.executed;
    return 0;
}

#ifdef _WIN32
static int32_t install_pro_len_void_gate(
    uintptr_t target_base,
    const uint8_t* expected_pro,
    uint32_t pro_len,
    PerfOptStubHeader* hdr,
    uintptr_t dispatch_fn,
    void** out_stub_page,
    uint32_t* out_stub_bytes,
    uint8_t* out_orig)
{
    if (target_base == 0 || expected_pro == NULL || pro_len < 5u || pro_len > 16u || hdr == NULL || dispatch_fn == 0) {
        return 0;
    }
    const uint8_t* fn = (const uint8_t*)target_base;
    if (memcmp(fn, expected_pro, pro_len) != 0) {
        return 0;
    }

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
        (uint64_t)(uintptr_t)hdr,
        (uint64_t)(uintptr_t)&perfopt_void_gate_static_body);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        pro_len,
        target_base + pro_len);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(hdr, 0, sizeof(*hdr));
    hdr->enabled = 0; /* Raid-scoped: activated by SetRaidActive(true) */
    hdr->dispatch_fn = dispatch_fn;
    hdr->orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    const uint32_t total_bytes = tramp_off + tramp_len;
    if (!perfopt_stub_finalize_rx(stub_page, total_bytes)
        || !perfopt_patch_jmp_prologue(target_base, stub_page, pro_len, out_orig))
    {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    *out_stub_page = stub_page;
    *out_stub_bytes = total_bytes;
    return 1;
}

static int32_t install_15b_void_gate_prologue(
    uintptr_t target_base,
    const uint8_t* expected_pro15,
    PerfOptStubHeader* hdr,
    uintptr_t dispatch_fn,
    void** out_stub_page,
    uint32_t* out_stub_bytes,
    uint8_t* out_orig15)
{
    return install_pro_len_void_gate(
        target_base, expected_pro15, BOTS_CTRL_PROLOGUE_LEN,
        hdr, dispatch_fn, out_stub_page, out_stub_bytes, out_orig15);
}
#endif

PERFOPT_API int32_t perfopt_bots_ctrl_update_hook_install(
    uintptr_t update_by_unity_base,
    const int32_t* field_offs,
    const uintptr_t* fn_ptrs,
    const uintptr_t* mi_ptrs)
{
#ifndef _WIN32
    (void)update_by_unity_base; (void)field_offs; (void)fn_ptrs; (void)mi_ptrs;
    return 0;
#else
    if (update_by_unity_base == 0 || field_offs == NULL || fn_ptrs == NULL || mi_ptrs == NULL) {
        return 0;
    }
    for (uint32_t i = 0; i < BOTS_SUB_COUNT; ++i) {
        if (field_offs[i] <= 0 || fn_ptrs[i] == 0) {
            return 0;
        }
    }

    if (g_bots_ctrl_update.installed) {
        if (g_bots_ctrl_update.target_base == update_by_unity_base) {
            return 1;
        }
        perfopt_bots_ctrl_update_hook_uninstall();
    }

    memcpy(g_bots_ctrl_update.field_offs, field_offs, sizeof(g_bots_ctrl_update.field_offs));
    memcpy(g_bots_ctrl_update.fn_ptrs, fn_ptrs, sizeof(g_bots_ctrl_update.fn_ptrs));
    memcpy(g_bots_ctrl_update.mi_ptrs, mi_ptrs, sizeof(g_bots_ctrl_update.mi_ptrs));
    memset(g_bots_ctrl_update.mi_live_deref, 0, sizeof(g_bots_ctrl_update.mi_live_deref));
    for (uint32_t i = 0; i < BOTS_SUB_COUNT; ++i) {
        const uintptr_t mi = mi_ptrs[i];
        if (mi >= 0x10000u && (mi & (sizeof(uintptr_t) - 1u)) == 0u) {
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((LPCVOID)mi, &mbi, sizeof(mbi)) == sizeof(mbi)
                && mbi.State == MEM_COMMIT
                && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0u
                && (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY
                    | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0u)
            {
                const uintptr_t cur_fn = *(const uintptr_t*)mi;
                if (cur_fn != 0u && cur_fn == fn_ptrs[i]) {
                    g_bots_ctrl_update.mi_live_deref[i] = 1u;
                }
            }
        }
    }
    g_bots_ctrl_update.direct_frames = 0;
    g_bots_ctrl_update.fallback_frames = 0;

    if (!install_15b_void_gate_prologue(
            update_by_unity_base,
            kUpdateByUnityPrologue15,
            &g_bots_ctrl_update.hdr,
            (uintptr_t)&bots_ctrl_update_dispatch,
            &g_bots_ctrl_update.stub_page,
            &g_bots_ctrl_update.stub_bytes,
            g_bots_ctrl_update.orig_bytes))
    {
        return 0;
    }

    g_bots_ctrl_update.target_base = update_by_unity_base;
    g_bots_ctrl_update.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_bots_ctrl_update_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_bots_ctrl_update.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_bots_ctrl_update_hook_is_installed(void) {
    return g_bots_ctrl_update.installed;
}

PERFOPT_API int32_t perfopt_bots_ctrl_update_hook_is_enabled(void) {
    return __atomic_load_n(&g_bots_ctrl_update.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_bots_ctrl_update_hook_get_stats(
    uint64_t* out_direct,
    uint64_t* out_fallback,
    uintptr_t* out_site)
{
    if (out_direct != NULL) *out_direct = g_bots_ctrl_update.direct_frames;
    if (out_fallback != NULL) *out_fallback = g_bots_ctrl_update.fallback_frames;
    if (out_site != NULL) *out_site = g_bots_ctrl_update.target_base;
}

PERFOPT_API void perfopt_bots_ctrl_update_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_bots_ctrl_update.installed ? (uintptr_t)g_bots_ctrl_update.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_bots_ctrl_update.installed ? g_bots_ctrl_update.stub_bytes : 0u;
}

PERFOPT_API void perfopt_bots_ctrl_update_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_bots_ctrl_update.installed) return;
    __atomic_store_n(&g_bots_ctrl_update.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_bots_ctrl_update.target_base, g_bots_ctrl_update.orig_bytes, BOTS_CTRL_PROLOGUE_LEN);
    g_bots_ctrl_update.target_base = 0;
    g_bots_ctrl_update.installed = 0;
    g_bots_ctrl_update.stub_bytes = 0;
    if (g_bots_ctrl_update.stub_page != NULL) {
        perfopt_free_executable_page(g_bots_ctrl_update.stub_page);
        g_bots_ctrl_update.stub_page = NULL;
    }
#endif
}

PERFOPT_API int32_t perfopt_hostility_hook_install(
    uintptr_t hostility_base,
    int32_t gw_reg_players_off,
    int32_t list_size_off,
    int32_t list_ver_off,
    int32_t cached_ptr_off)
{
#ifndef _WIN32
    (void)hostility_base; (void)gw_reg_players_off; (void)list_size_off; (void)list_ver_off; (void)cached_ptr_off;
    return 0;
#else
    if (hostility_base == 0 || gw_reg_players_off <= 0 || list_size_off <= 0 || list_ver_off <= 0) {
        return 0;
    }

    if (g_hostility_hook.installed) {
        if (g_hostility_hook.target_base == hostility_base) {
            return 1;
        }
        perfopt_hostility_hook_uninstall();
    }

    perfopt_bots_ctrl_reset_state();
    g_hostility_hook.skipped = 0;
    g_hostility_hook.executed = 0;
    g_hostility_hook.gw_reg_players_off = gw_reg_players_off;
    g_hostility_hook.list_size_off = list_size_off;
    g_hostility_hook.list_ver_off = list_ver_off;
    g_hostility_hook.cached_ptr_off = cached_ptr_off;

    if (!install_15b_void_gate_prologue(
            hostility_base,
            kHostilityPrologue15,
            &g_hostility_hook.hdr,
            (uintptr_t)&hostility_should_skip,
            &g_hostility_hook.stub_page,
            &g_hostility_hook.stub_bytes,
            g_hostility_hook.orig_bytes))
    {
        return 0;
    }

    g_hostility_hook.target_base = hostility_base;
    g_hostility_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_hostility_hook_set_enabled(int32_t enabled) {
    const int32_t en = enabled ? 1 : 0;
    if (!en) perfopt_bots_ctrl_reset_state();
    __atomic_store_n(&g_hostility_hook.hdr.enabled, en, __ATOMIC_RELEASE);
    const int32_t ev_en = (en && __atomic_load_n(&g_hostility_hook.dirty_gate_enabled, __ATOMIC_RELAXED)) ? 1 : 0;
    if (g_hostility_add_enemy.installed) __atomic_store_n(&g_hostility_add_enemy.hdr.enabled, ev_en, __ATOMIC_RELEASE);
    if (g_hostility_rem_enemy.installed) __atomic_store_n(&g_hostility_rem_enemy.hdr.enabled, ev_en, __ATOMIC_RELEASE);
    if (g_hostility_neutrals.installed) __atomic_store_n(&g_hostility_neutrals.hdr.enabled, ev_en, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_hostility_hook_set_stride(int32_t stride) {
    if (stride < 1) stride = 1;
    if (stride > 16) stride = 16;
    __atomic_store_n(&g_hostility_hook.stride, stride, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_hostility_hook_get_stride(void) {
    return __atomic_load_n(&g_hostility_hook.stride, __ATOMIC_ACQUIRE);
}

PERFOPT_API int32_t perfopt_hostility_hook_is_installed(void) {
    return g_hostility_hook.installed;
}

PERFOPT_API int32_t perfopt_hostility_hook_is_enabled(void) {
    return __atomic_load_n(&g_hostility_hook.hdr.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_hostility_hook_get_stats(
    uint64_t* out_skipped,
    uint64_t* out_executed,
    uintptr_t* out_site)
{
    if (out_skipped != NULL) *out_skipped = g_hostility_hook.skipped;
    if (out_executed != NULL) *out_executed = g_hostility_hook.executed;
    if (out_site != NULL) *out_site = g_hostility_hook.target_base;
}

PERFOPT_API void perfopt_hostility_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_hostility_hook.installed ? (uintptr_t)g_hostility_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_hostility_hook.installed ? g_hostility_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_hostility_hook_reset_cache(void) {
    perfopt_bots_ctrl_reset_state();
}

PERFOPT_API void perfopt_hostility_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_hostility_hook.installed) return;
    __atomic_store_n(&g_hostility_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_bots_ctrl_reset_state();
    __atomic_store_n(&g_hostility_hook.gw_ptr, 0u, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_hostility_hook.target_base, g_hostility_hook.orig_bytes, BOTS_CTRL_PROLOGUE_LEN);
    g_hostility_hook.target_base = 0;
    g_hostility_hook.installed = 0;
    g_hostility_hook.stub_bytes = 0;
    if (g_hostility_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_hostility_hook.stub_page);
        g_hostility_hook.stub_page = NULL;
    }
#endif
}

/* ============================================================================
 * Wave 6 (P3): Zero-CLR De-LINQ (`Enumerable.Contains<BotOwner>`) & Event/
 * Fingerprint Dirty-Gate APIs
 * ============================================================================ */

PERFOPT_API void perfopt_hostility_set_dirty_layout(
    int32_t gw_alive_players_off,
    int32_t list_items_off,
    int32_t array_first_off,
    int32_t hos_owned_group_off,
    int32_t hos_inner_data_off,
    int32_t group_members_off,
    int32_t hashset_count_off,
    int32_t dict_count_off,
    int32_t dict_ver_off,
    const int32_t* inner_coll_offs,
    const int32_t* inner_coll_kind,
    int32_t inner_coll_count,
    const int32_t* inner_bool_offs,
    int32_t inner_bool_count)
{
    g_hostility_hook.gw_alive_players_off = gw_alive_players_off;
    g_hostility_hook.list_items_off = list_items_off;
    g_hostility_hook.array_first_off = array_first_off;
    g_hostility_hook.hos_owned_group_off = hos_owned_group_off;
    g_hostility_hook.hos_inner_data_off = hos_inner_data_off;
    g_hostility_hook.group_members_off = group_members_off;
    g_hostility_hook.hashset_count_off = hashset_count_off;
    g_hostility_hook.dict_count_off = dict_count_off;
    g_hostility_hook.dict_ver_off = dict_ver_off;

    if (inner_coll_count < 0) inner_coll_count = 0;
    if (inner_coll_count > (int32_t)BOTS_INNER_COLL_MAX) inner_coll_count = (int32_t)BOTS_INNER_COLL_MAX;
    if (inner_coll_offs && inner_coll_kind && inner_coll_count > 0) {
        memcpy(g_hostility_hook.inner_coll_offs, inner_coll_offs, (size_t)inner_coll_count * sizeof(int32_t));
        memcpy(g_hostility_hook.inner_coll_kind, inner_coll_kind, (size_t)inner_coll_count * sizeof(int32_t));
    }
    g_hostility_hook.inner_coll_count = inner_coll_count;

    if (inner_bool_count < 0) inner_bool_count = 0;
    if (inner_bool_count > (int32_t)BOTS_INNER_BOOL_MAX) inner_bool_count = (int32_t)BOTS_INNER_BOOL_MAX;
    if (inner_bool_offs && inner_bool_count > 0) {
        memcpy(g_hostility_hook.inner_bool_offs, inner_bool_offs, (size_t)inner_bool_count * sizeof(int32_t));
    }
    g_hostility_hook.inner_bool_count = inner_bool_count;
}

PERFOPT_API int32_t perfopt_hostility_delinq_install(
    uintptr_t hostility_base,
    uintptr_t expected_contains_addr)
{
#ifndef _WIN32
    (void)hostility_base; (void)expected_contains_addr;
    return 0;
#else
    if (hostility_base == 0u || expected_contains_addr == 0u) {
        return 0;
    }
    if (g_hostility_contains.installed) {
        return 1;
    }
    const uintptr_t site = perfopt_find_unique_e8_call(hostility_base, 0x480u, 0x6C0u, expected_contains_addr);
    if (site == 0u) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(site + 5u);
    if (stub_page == NULL) {
        return 0;
    }
    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        128u,
        perfopt_stub_e8_tail_start,
        perfopt_stub_e8_tail_end,
        (uint64_t)(uintptr_t)&g_hostility_contains.hdr);
    if (s == 0u) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_hostility_contains.hdr, 0, sizeof(g_hostility_contains.hdr));
    g_hostility_contains.hdr.enabled = 0;
    g_hostility_contains.hdr.dispatch_fn = (uintptr_t)&hostility_members_contains_fast;
    g_hostility_contains.hdr.orig_target = expected_contains_addr;
    g_hostility_contains.fast_hits = 0;
    g_hostility_contains.fallback_calls = 0;

    if (!perfopt_stub_finalize_rx(stub_page, s)
        || !perfopt_patch_e8_call(site, stub_page, g_hostility_contains.orig5))
    {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    g_hostility_contains.patch_site = site;
    g_hostility_contains.stub_page = stub_page;
    g_hostility_contains.stub_bytes = s;
    g_hostility_contains.installed = 1;
    return 1;
#endif
}

PERFOPT_API int32_t perfopt_hostility_event_hooks_install(
    uintptr_t add_enemy_base,
    uintptr_t rem_enemy_base,
    uintptr_t neutrals_base)
{
#ifndef _WIN32
    (void)add_enemy_base; (void)rem_enemy_base; (void)neutrals_base;
    return 0;
#else
    int32_t mask = 0;
    if (!g_hostility_add_enemy.installed && add_enemy_base != 0u) {
        g_hostility_add_enemy.events = 0;
        g_hostility_add_enemy.pro_len = BOTS_ADD_ENEMY_PRO_LEN;
        if (install_pro_len_void_gate(
                add_enemy_base, kAddEnemyPrologue10, BOTS_ADD_ENEMY_PRO_LEN,
                &g_hostility_add_enemy.hdr, (uintptr_t)&hostility_event_notify_void,
                &g_hostility_add_enemy.stub_page, &g_hostility_add_enemy.stub_bytes,
                g_hostility_add_enemy.orig_bytes))
        {
            g_hostility_add_enemy.target_base = add_enemy_base;
            g_hostility_add_enemy.installed = 1;
        }
    }
    if (g_hostility_add_enemy.installed) mask |= 1;

    if (!g_hostility_rem_enemy.installed && rem_enemy_base != 0u) {
        g_hostility_rem_enemy.events = 0;
        g_hostility_rem_enemy.pro_len = BOTS_REM_ENEMY_PRO_LEN;
        if (install_pro_len_void_gate(
                rem_enemy_base, kRemEnemyPrologue15, BOTS_REM_ENEMY_PRO_LEN,
                &g_hostility_rem_enemy.hdr, (uintptr_t)&hostility_event_notify_rem,
                &g_hostility_rem_enemy.stub_page, &g_hostility_rem_enemy.stub_bytes,
                g_hostility_rem_enemy.orig_bytes))
        {
            g_hostility_rem_enemy.target_base = rem_enemy_base;
            g_hostility_rem_enemy.installed = 1;
        }
    }
    if (g_hostility_rem_enemy.installed) mask |= 2;

    if (!g_hostility_neutrals.installed && neutrals_base != 0u) {
        g_hostility_neutrals.events = 0;
        g_hostility_neutrals.pro_len = BOTS_NEUTRALS_PRO_LEN;
        if (install_pro_len_void_gate(
                neutrals_base, kNeutralsPrologue12, BOTS_NEUTRALS_PRO_LEN,
                &g_hostility_neutrals.hdr, (uintptr_t)&hostility_event_notify_neu,
                &g_hostility_neutrals.stub_page, &g_hostility_neutrals.stub_bytes,
                g_hostility_neutrals.orig_bytes))
        {
            g_hostility_neutrals.target_base = neutrals_base;
            g_hostility_neutrals.installed = 1;
        }
    }
    if (g_hostility_neutrals.installed) mask |= 4;
    return mask;
#endif
}

PERFOPT_API void perfopt_hostility_p3_set_enabled(int32_t delinq_enabled, int32_t dirty_gate_enabled) {
    const int32_t d = delinq_enabled ? 1 : 0;
    const int32_t g = dirty_gate_enabled ? 1 : 0;
    if (g_hostility_contains.installed) {
        __atomic_store_n(&g_hostility_contains.hdr.enabled, d, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_hostility_hook.dirty_gate_enabled, g, __ATOMIC_RELEASE);
    const int32_t ev_en = (g && g_hostility_hook.hdr.enabled) ? 1 : 0;
    if (g_hostility_add_enemy.installed) __atomic_store_n(&g_hostility_add_enemy.hdr.enabled, ev_en, __ATOMIC_RELEASE);
    if (g_hostility_rem_enemy.installed) __atomic_store_n(&g_hostility_rem_enemy.hdr.enabled, ev_en, __ATOMIC_RELEASE);
    if (g_hostility_neutrals.installed) __atomic_store_n(&g_hostility_neutrals.hdr.enabled, ev_en, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_hostility_set_fallback_ms(int32_t ms) {
    if (ms < 0) ms = 0;
    if (ms > 2000) ms = 2000;
    __atomic_store_n(&g_hostility_hook.fallback_ms, ms, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_hostility_get_fallback_ms(void) {
    return __atomic_load_n(&g_hostility_hook.fallback_ms, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_hostility_p3_get_stats(
    uint64_t* out_contains_fast,
    uint64_t* out_contains_fallback,
    uint64_t* out_dirty_wakeups,
    uint64_t* out_add_events,
    uint64_t* out_rem_events,
    uint64_t* out_neutral_events,
    int32_t* out_delinq_installed,
    int32_t* out_event_mask)
{
    if (out_contains_fast) *out_contains_fast = g_hostility_contains.fast_hits;
    if (out_contains_fallback) *out_contains_fallback = g_hostility_contains.fallback_calls;
    if (out_dirty_wakeups) *out_dirty_wakeups = g_hostility_hook.dirty_wakeups;
    if (out_add_events) *out_add_events = g_hostility_add_enemy.events;
    if (out_rem_events) *out_rem_events = g_hostility_rem_enemy.events;
    if (out_neutral_events) *out_neutral_events = g_hostility_neutrals.events;
    if (out_delinq_installed) *out_delinq_installed = g_hostility_contains.installed;
    if (out_event_mask) {
        *out_event_mask = (g_hostility_add_enemy.installed ? 1 : 0)
            | (g_hostility_rem_enemy.installed ? 2 : 0)
            | (g_hostility_neutrals.installed ? 4 : 0);
    }
}

PERFOPT_API void perfopt_hostility_p3_uninstall(void) {
#ifdef _WIN32
    if (g_hostility_contains.installed) {
        __atomic_store_n(&g_hostility_contains.hdr.enabled, 0, __ATOMIC_RELEASE);
        perfopt_unpatch_e8_call(g_hostility_contains.patch_site, g_hostility_contains.orig5);
        if (g_hostility_contains.stub_page) {
            perfopt_free_executable_page(g_hostility_contains.stub_page);
            g_hostility_contains.stub_page = NULL;
        }
        g_hostility_contains.installed = 0;
        g_hostility_contains.patch_site = 0u;
    }
    HostilityNotifyHook* hooks[3] = { &g_hostility_add_enemy, &g_hostility_rem_enemy, &g_hostility_neutrals };
    for (int i = 0; i < 3; ++i) {
        if (!hooks[i]->installed) continue;
        __atomic_store_n(&hooks[i]->hdr.enabled, 0, __ATOMIC_RELEASE);
        perfopt_unpatch_bytes_rw(hooks[i]->target_base, hooks[i]->orig_bytes, hooks[i]->pro_len);
        if (hooks[i]->stub_page) {
            perfopt_free_executable_page(hooks[i]->stub_page);
            hooks[i]->stub_page = NULL;
        }
        hooks[i]->installed = 0;
        hooks[i]->target_base = 0u;
    }
#endif
}

PERFOPT_API int32_t perfopt_hostility_test_should_skip(uintptr_t inst_ptr) {
    return hostility_should_skip(inst_ptr);
}

PERFOPT_API uint8_t perfopt_hostility_test_contains(uintptr_t list_ptr, uintptr_t bot_ptr) {
    return hostility_members_contains_fast(list_ptr, bot_ptr, 0u);
}

PERFOPT_API void perfopt_hostility_test_bump_event(void) {
    (void)hostility_event_notify_void(0u);
}
