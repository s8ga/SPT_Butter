#define PERFOPT_BUILD_DLL
#include "perfopt_bot_late_internal.h"
#include <math.h>
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Wave 7B-2: Native BotHearingPathOpt (`perfopt_bot_hearing_hook.c`)
 *
 * Replaces Harmony `AddPointToSearchPatch` and `CheckOnDestinationsPrevPatch`
 * with zero-ReversePInvoke, lock-free main-thread 15B non-RIP prologue hooks:
 *   1. `BotsGroup.AddPointToSearch(Vector3, float, BotOwner, bool, bool)` (`0x1B3D420`)
 *      15B prologue: `48 89 5C 24 08  48 89 74 24 10  48 89 7C 24 18`
 *      Group-local 2.0m cell deduplication (0.75s TTL) with live-list Boehm-GC verification.
 *   2. `BotsGroup.CheckOnDestinationsPrev(Vector3, PlaceForCheck)` (`0x1B3FAB0`)
 *      15B prologue: `48 89 5C 24 10  48 89 6C 24 18  48 89 7C 24 20`
 *      Spatial-pair path cache (2.0m cells, 2.5s TTL) + QPC microsecond frame budgeter.
 * ============================================================================ */

#define HEARING_PROLOGUE_LEN       15u
#define HEARING_DEDUP_SLOTS        128u
#define HEARING_DEDUP_MASK         (HEARING_DEDUP_SLOTS - 1u)
#define HEARING_DEDUP_PROBE        6u
#define HEARING_DEDUP_TTL_US       750000ULL

#define HEARING_PATH_SLOTS         256u
#define HEARING_PATH_MASK          (HEARING_PATH_SLOTS - 1u)
#define HEARING_PATH_PROBE         8u
#define HEARING_PATH_TTL_US        2500000ULL

#define HEARING_CELL_INV           0.5f /* 1.0f / 2.0m */
#define HEARING_DEFAULT_MAX_Y_DIFF 3.5f

#define SPLITMIX_SEED_A 0x9E3779B97F4A7C15ULL
#define SPLITMIX_SEED_B 0x517CC1B727220A95ULL
#define SPLITMIX_MULT_1 0xBF58476D1CE4E5B9ULL
#define SPLITMIX_MULT_2 0x94D049BB133111EBULL

typedef uintptr_t (*OrigAddPointFn)(
    uintptr_t group_ptr,
    const float* suspected_point,
    float power,
    uintptr_t owner_ptr,
    uint8_t base_reachable,
    uint8_t can_use_covers,
    uintptr_t method_info);

typedef uint8_t (*OrigCheckPrevFn)(
    uintptr_t group_ptr,
    const float* pos,
    uintptr_t place2check,
    uintptr_t method_info);

typedef struct HearingDedupSlot {
    uint64_t key;
    uintptr_t group_ptr;
    uintptr_t place_ptr;
    uint64_t expire_us;
    int32_t px, py, pz;
    uint8_t flags;
    uint8_t pad[3];
} __attribute__((aligned(64))) HearingDedupSlot;

typedef struct HearingPathSlot {
    uint64_t key;
    uint64_t expire_us;
    int32_t fx, fy, fz;
    int32_t tx, ty, tz;
    int32_t conn_group_id;
    uint8_t result;
    uint8_t reachable;
    uint8_t pad[2];
} __attribute__((aligned(64))) HearingPathSlot;

typedef struct BotHearingHookState {
    PerfOptStubHeader add_hdr;
    PerfOptStubHeader prev_hdr;
    uint64_t total_calls;
    uint64_t group_dedup_hits;
    uint64_t path_cache_hits;
    uint64_t budget_throttled;
    uint64_t paths_calculated;
    int32_t installed;
    int32_t enabled;
    int32_t raid_active;
    int32_t sain_loaded;
    int32_t max_paths_per_frame;
    int32_t frame_budget_us;
    int64_t qpc_budget_ticks;
    int64_t qpc_freq;
    int64_t qpc_spent_in_frame;
    uint32_t budget_frame;
    int32_t frame_path_count;
    float max_y_diff;
    int32_t off_group_places;
    int32_t off_list_items;
    int32_t off_list_size;
    int32_t off_array_first;
    int32_t off_place_base_point;
    int32_t off_place_reacheble;
    int32_t off_place_is_come;
    int32_t off_place_point;
    int32_t off_place_conn_group;
    int32_t off_cnp_gp;
    int32_t off_gp_pos;
    int32_t off_bot_memory;
    int32_t off_mem_goal_enemy;
    uintptr_t klass_place_for_check;
    uintptr_t add_base;
    uintptr_t prev_base;
    void* add_stub_page;
    void* prev_stub_page;
    uint32_t add_stub_bytes;
    uint32_t prev_stub_bytes;
    uint8_t add_orig15[HEARING_PROLOGUE_LEN];
    uint8_t prev_orig15[HEARING_PROLOGUE_LEN];
    uint8_t pad[2];
} BotHearingHookState;

static const uint8_t kAddPointPrologue15[HEARING_PROLOGUE_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,
    0x48u, 0x89u, 0x74u, 0x24u, 0x10u,
    0x48u, 0x89u, 0x7Cu, 0x24u, 0x18u
};

static const uint8_t kCheckPrevPrologue15[HEARING_PROLOGUE_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,
    0x48u, 0x89u, 0x6Cu, 0x24u, 0x18u,
    0x48u, 0x89u, 0x7Cu, 0x24u, 0x20u
};

static BotHearingHookState g_hearing = {
    .max_paths_per_frame = 12,
    .frame_budget_us = 250,
    .max_y_diff = HEARING_DEFAULT_MAX_Y_DIFF,
    .budget_frame = 0xFFFFFFFFu
};

static __attribute__((aligned(64))) HearingDedupSlot g_group_dedup[HEARING_DEDUP_SLOTS];
static __attribute__((aligned(64))) HearingPathSlot g_path_cache[HEARING_PATH_SLOTS];

static inline int32_t quant_coord(float v) {
    return (int32_t)floorf(v * HEARING_CELL_INV);
}

static inline uint64_t hash_group_point(uintptr_t grp_ptr, int32_t px, int32_t py, int32_t pz, uint8_t flags) {
    uint64_t h = SPLITMIX_SEED_A ^ (uint64_t)grp_ptr;
    h = (h * SPLITMIX_MULT_1) ^ (uint64_t)(uint32_t)px;
    h = (h * SPLITMIX_MULT_2) ^ (uint64_t)(uint32_t)py;
    h = (h * SPLITMIX_MULT_1) ^ (uint64_t)(uint32_t)pz;
    h = (h * SPLITMIX_MULT_2) ^ (uint64_t)flags;
    return h == 0ULL ? 1ULL : h;
}

static inline uint64_t hash_vec_pair(int32_t fx, int32_t fy, int32_t fz, int32_t tx, int32_t ty, int32_t tz) {
    uint64_t h = SPLITMIX_SEED_B ^ (uint64_t)(uint32_t)fx;
    h = (h * SPLITMIX_MULT_1) ^ (uint64_t)(uint32_t)fy;
    h = (h * SPLITMIX_MULT_2) ^ (uint64_t)(uint32_t)fz;
    h = (h * SPLITMIX_MULT_1) ^ (uint64_t)(uint32_t)tx;
    h = (h * SPLITMIX_MULT_2) ^ (uint64_t)(uint32_t)ty;
    h = (h * SPLITMIX_MULT_1) ^ (uint64_t)(uint32_t)tz;
    return h == 0ULL ? 1ULL : h;
}

static void hearing_clear_tables(void) {
    memset(g_group_dedup, 0, sizeof(g_group_dedup));
    memset(g_path_cache, 0, sizeof(g_path_cache));
    g_hearing.budget_frame = 0xFFFFFFFFu;
    g_hearing.frame_path_count = 0;
    g_hearing.qpc_spent_in_frame = 0;
}

static int group_has_place(uintptr_t group_ptr, uintptr_t place_ptr) {
    if (group_ptr == 0u || place_ptr == 0u
        || g_hearing.off_group_places <= 0
        || g_hearing.off_list_items <= 0
        || g_hearing.off_list_size <= 0
        || g_hearing.off_array_first <= 0)
    {
        return 0;
    }
    const uintptr_t list_ptr = *(const uintptr_t*)(group_ptr + (uintptr_t)g_hearing.off_group_places);
    if (list_ptr == 0u) return 0;
    const int32_t size = *(const int32_t*)(list_ptr + (uintptr_t)g_hearing.off_list_size);
    if (size <= 0 || size > 256) return 0;
    const uintptr_t items = *(const uintptr_t*)(list_ptr + (uintptr_t)g_hearing.off_list_items);
    if (items == 0u) return 0;
    const uintptr_t* arr = (const uintptr_t*)(items + (uintptr_t)g_hearing.off_array_first);
    for (int32_t i = 0; i < size; ++i) {
        if (arr[i] == place_ptr) {
            return 1;
        }
    }
    return 0;
}

static int is_place_live_unreached(uintptr_t group_ptr, uintptr_t place_ptr) {
    if (place_ptr == 0u || g_hearing.klass_place_for_check == 0u) {
        return 0;
    }
    if (*(const uintptr_t*)place_ptr != g_hearing.klass_place_for_check) {
        return 0;
    }
    if (g_hearing.off_place_is_come > 0
        && *(const uint8_t*)(place_ptr + (uintptr_t)g_hearing.off_place_is_come) != 0u)
    {
        return 0;
    }
    return group_has_place(group_ptr, place_ptr);
}

static const float* read_place_position(uintptr_t place_ptr) {
    if (g_hearing.off_place_point >= 0 && g_hearing.off_cnp_gp > 0 && g_hearing.off_gp_pos > 0) {
        const uintptr_t cnp = *(const uintptr_t*)(place_ptr + (uintptr_t)g_hearing.off_place_point);
        if (cnp != 0u) {
            const uintptr_t gp = *(const uintptr_t*)(cnp + (uintptr_t)g_hearing.off_cnp_gp);
            if (gp != 0u) {
                return (const float*)(gp + (uintptr_t)g_hearing.off_gp_pos);
            }
        }
    }
    return (const float*)(place_ptr + (uintptr_t)g_hearing.off_place_base_point);
}

static uintptr_t add_point_dispatch(
    uintptr_t group_ptr,
    const float* suspected_point,
    float power,
    uintptr_t owner_ptr,
    uint8_t base_reachable,
    uint8_t can_use_covers,
    uintptr_t method_info)
{
    OrigAddPointFn orig = (OrigAddPointFn)g_hearing.add_hdr.orig_target;
    if (!__atomic_load_n(&g_hearing.enabled, __ATOMIC_ACQUIRE)
        || !__atomic_load_n(&g_hearing.raid_active, __ATOMIC_ACQUIRE)
        || group_ptr == 0u
        || suspected_point == NULL)
    {
        return orig(group_ptr, suspected_point, power, owner_ptr, base_reachable, can_use_covers, method_info);
    }

    if (g_hearing.sain_loaded && owner_ptr != 0u && g_hearing.off_bot_memory > 0 && g_hearing.off_mem_goal_enemy > 0) {
        const uintptr_t mem = *(const uintptr_t*)(owner_ptr + (uintptr_t)g_hearing.off_bot_memory);
        if (mem != 0u && *(const uintptr_t*)(mem + (uintptr_t)g_hearing.off_mem_goal_enemy) != 0u) {
            return orig(group_ptr, suspected_point, power, owner_ptr, base_reachable, can_use_covers, method_info);
        }
    }

    ++g_hearing.total_calls;
    const int32_t px = quant_coord(suspected_point[0]);
    const int32_t py = quant_coord(suspected_point[1]);
    const int32_t pz = quant_coord(suspected_point[2]);
    const uint8_t flags = (uint8_t)((base_reachable ? 1u : 0u) | (can_use_covers ? 2u : 0u));
    const uint64_t key = hash_group_point(group_ptr, px, py, pz, flags);
    const uint32_t start = (uint32_t)(key ^ (key >> 32)) & HEARING_DEDUP_MASK;
    const uint64_t now_us = perfopt_effective_clock_us((int32_t)perfopt_bot_late_get_frame());

    for (uint32_t i = 0u; i < HEARING_DEDUP_PROBE; ++i) {
        HearingDedupSlot* e = &g_group_dedup[(start + i) & HEARING_DEDUP_MASK];
        if (e->key == 0ULL) break;
        if (e->key == key && e->group_ptr == group_ptr && e->flags == flags
            && e->px == px && e->py == py && e->pz == pz)
        {
            if (now_us <= e->expire_us && is_place_live_unreached(group_ptr, e->place_ptr)) {
                ++g_hearing.group_dedup_hits;
                return e->place_ptr;
            }
            e->key = 0ULL;
            e->place_ptr = 0u;
            break;
        }
    }

    const uintptr_t res = orig(group_ptr, suspected_point, power, owner_ptr, base_reachable, can_use_covers, method_info);
    if (res != 0u) {
        const uint64_t expire_us = now_us + HEARING_DEDUP_TTL_US;
        int32_t dst = -1;
        int32_t empty = -1;
        int32_t oldest = (int32_t)start;
        uint64_t oldest_exp = UINT64_MAX;
        for (uint32_t i = 0u; i < HEARING_DEDUP_PROBE; ++i) {
            const uint32_t idx = (start + i) & HEARING_DEDUP_MASK;
            HearingDedupSlot* e = &g_group_dedup[idx];
            if (e->key == key && e->group_ptr == group_ptr && e->flags == flags
                && e->px == px && e->py == py && e->pz == pz)
            {
                dst = (int32_t)idx;
                break;
            }
            if (e->key == 0ULL) {
                if (empty < 0) empty = (int32_t)idx;
            } else if (e->expire_us < oldest_exp) {
                oldest_exp = e->expire_us;
                oldest = (int32_t)idx;
            }
        }
        if (dst < 0) dst = (empty >= 0) ? empty : oldest;
        HearingDedupSlot* target = &g_group_dedup[dst];
        target->key = key;
        target->group_ptr = group_ptr;
        target->place_ptr = res;
        target->expire_us = expire_us;
        target->px = px;
        target->py = py;
        target->pz = pz;
        target->flags = flags;
    }
    return res;
}

static uint8_t check_prev_dispatch(
    uintptr_t group_ptr,
    const float* pos,
    uintptr_t place2check,
    uintptr_t method_info)
{
    OrigCheckPrevFn orig = (OrigCheckPrevFn)g_hearing.prev_hdr.orig_target;
    if (!__atomic_load_n(&g_hearing.enabled, __ATOMIC_ACQUIRE)
        || !__atomic_load_n(&g_hearing.raid_active, __ATOMIC_ACQUIRE)
        || group_ptr == 0u
        || pos == NULL
        || place2check == 0u)
    {
        return orig(group_ptr, pos, place2check, method_info);
    }

    ++g_hearing.total_calls;
    const float* to = read_place_position(place2check);
    const int32_t fx = quant_coord(pos[0]), fy = quant_coord(pos[1]), fz = quant_coord(pos[2]);
    const int32_t tx = quant_coord(to[0]), ty = quant_coord(to[1]), tz = quant_coord(to[2]);
    const uint64_t key = hash_vec_pair(fx, fy, fz, tx, ty, tz);
    const uint32_t start = (uint32_t)(key ^ (key >> 32)) & HEARING_PATH_MASK;
    const uint64_t now_us = perfopt_effective_clock_us((int32_t)perfopt_bot_late_get_frame());

    for (uint32_t i = 0u; i < HEARING_PATH_PROBE; ++i) {
        HearingPathSlot* e = &g_path_cache[(start + i) & HEARING_PATH_MASK];
        if (e->key == 0ULL) break;
        if (e->key == key && e->fx == fx && e->fy == fy && e->fz == fz
            && e->tx == tx && e->ty == ty && e->tz == tz)
        {
            if (now_us <= e->expire_us) {
                ++g_hearing.path_cache_hits;
                const uint8_t reach = e->reachable;
                *(uint8_t*)(place2check + (uintptr_t)g_hearing.off_place_reacheble) = reach;
                if (reach != 0u) {
                    *(int32_t*)(place2check + (uintptr_t)g_hearing.off_place_conn_group) = e->conn_group_id;
                }
                return e->result;
            }
            e->key = 0ULL;
            break;
        }
    }

    const uint32_t frame = perfopt_bot_late_get_frame();
    if (frame != g_hearing.budget_frame) {
        g_hearing.budget_frame = frame;
        g_hearing.frame_path_count = 0;
        g_hearing.qpc_spent_in_frame = 0;
    }

    const int32_t max_paths = __atomic_load_n(&g_hearing.max_paths_per_frame, __ATOMIC_RELAXED);
    const int64_t budget_ticks = __atomic_load_n(&g_hearing.qpc_budget_ticks, __ATOMIC_RELAXED);
    const int over_count = g_hearing.frame_path_count >= max_paths;
    const int over_us = g_hearing.frame_path_count >= 1 && budget_ticks > 0 && g_hearing.qpc_spent_in_frame >= budget_ticks;
    if (over_count || over_us) {
        ++g_hearing.budget_throttled;
        *(uint8_t*)(place2check + (uintptr_t)g_hearing.off_place_reacheble) = 0u;
        const float base_y = *(const float*)(place2check + (uintptr_t)g_hearing.off_place_base_point + 4u);
        return (fabsf(pos[1] - base_y) <= g_hearing.max_y_diff) ? 1u : 0u;
    }

    ++g_hearing.frame_path_count;
    ++g_hearing.paths_calculated;

#ifdef _WIN32
    LARGE_INTEGER qt0, qt1;
    QueryPerformanceCounter(&qt0);
    const uint8_t res = orig(group_ptr, pos, place2check, method_info);
    QueryPerformanceCounter(&qt1);
    if (qt1.QuadPart > qt0.QuadPart) {
        g_hearing.qpc_spent_in_frame += (qt1.QuadPart - qt0.QuadPart);
    }
#else
    const uint8_t res = orig(group_ptr, pos, place2check, method_info);
#endif

    const float* to_after = read_place_position(place2check);
    const int32_t ax = quant_coord(to_after[0]), ay = quant_coord(to_after[1]), az = quant_coord(to_after[2]);
    const uint64_t store_key = (ax == tx && ay == ty && az == tz) ? key : hash_vec_pair(fx, fy, fz, ax, ay, az);
    const uint32_t store_start = (uint32_t)(store_key ^ (store_key >> 32)) & HEARING_PATH_MASK;
    const uint64_t expire_us = now_us + HEARING_PATH_TTL_US;

    int32_t dst = -1;
    int32_t empty = -1;
    int32_t oldest = (int32_t)store_start;
    uint64_t oldest_exp = UINT64_MAX;
    for (uint32_t i = 0u; i < HEARING_PATH_PROBE; ++i) {
        const uint32_t idx = (store_start + i) & HEARING_PATH_MASK;
        HearingPathSlot* e = &g_path_cache[idx];
        if (e->key == store_key && e->fx == fx && e->fy == fy && e->fz == fz
            && e->tx == ax && e->ty == ay && e->tz == az)
        {
            dst = (int32_t)idx;
            break;
        }
        if (e->key == 0ULL) {
            if (empty < 0) empty = (int32_t)idx;
        } else if (e->expire_us < oldest_exp) {
            oldest_exp = e->expire_us;
            oldest = (int32_t)idx;
        }
    }
    if (dst < 0) dst = (empty >= 0) ? empty : oldest;
    HearingPathSlot* target = &g_path_cache[dst];
    target->key = store_key;
    target->expire_us = expire_us;
    target->fx = fx; target->fy = fy; target->fz = fz;
    target->tx = ax; target->ty = ay; target->tz = az;
    target->conn_group_id = *(const int32_t*)(place2check + (uintptr_t)g_hearing.off_place_conn_group);
    target->result = res ? 1u : 0u;
    target->reachable = *(const uint8_t*)(place2check + (uintptr_t)g_hearing.off_place_reacheble) ? 1u : 0u;
    return res;
}

PERFOPT_API void perfopt_bot_hearing_hook_uninstall(void);

PERFOPT_API int32_t perfopt_bot_hearing_hook_install(
    uintptr_t add_point_base,
    uintptr_t check_prev_base,
    uintptr_t klass_place_for_check,
    const int32_t* offs13)
{
#ifndef _WIN32
    (void)add_point_base; (void)check_prev_base; (void)klass_place_for_check; (void)offs13;
    return 0;
#else
    if (add_point_base == 0u || check_prev_base == 0u || klass_place_for_check == 0u || offs13 == NULL) {
        return 0;
    }
    /* offs13:
     * [0]=off_group_places, [1]=off_list_items, [2]=off_list_size, [3]=off_array_first,
     * [4]=off_place_base_point, [5]=off_place_reacheble, [6]=off_place_is_come,
     * [7]=off_place_point, [8]=off_place_conn_group, [9]=off_cnp_gp, [10]=off_gp_pos,
     * [11]=off_bot_memory, [12]=off_mem_goal_enemy */
    for (int i = 0; i < 11; ++i) {
        if (offs13[i] <= 0) return 0;
    }
    if (g_hearing.installed) {
        if (g_hearing.add_base == add_point_base && g_hearing.prev_base == check_prev_base) {
            return 1;
        }
        perfopt_bot_hearing_hook_uninstall();
    }

    const uint8_t* fn_add = (const uint8_t*)add_point_base;
    const uint8_t* fn_prev = (const uint8_t*)check_prev_base;
    if (memcmp(fn_add, kAddPointPrologue15, HEARING_PROLOGUE_LEN) != 0
        || memcmp(fn_prev, kCheckPrevPrologue15, HEARING_PROLOGUE_LEN) != 0)
    {
        return 0;
    }

    void* add_page = perfopt_alloc_near_executable_page(add_point_base + 5u);
    void* prev_page = perfopt_alloc_near_executable_page(check_prev_base + 5u);
    if (add_page == NULL || prev_page == NULL) {
        if (add_page) perfopt_free_executable_page(add_page);
        if (prev_page) perfopt_free_executable_page(prev_page);
        return 0;
    }

    memset(add_page, 0xCC, 256u);
    const uint32_t add_len = perfopt_stub_copy_and_bind(
        (uint8_t*)add_page, 0x40u,
        perfopt_stub_prologue_tail_start, perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_hearing.add_hdr);
    const uint32_t add_tr_off = (add_len + 15u) & ~15u;
    const uint32_t add_tr_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)add_page + add_tr_off, 256u - add_tr_off,
        fn_add, HEARING_PROLOGUE_LEN, add_point_base + HEARING_PROLOGUE_LEN);

    memset(prev_page, 0xCC, 256u);
    const uint32_t prev_len = perfopt_stub_copy_and_bind(
        (uint8_t*)prev_page, 0x40u,
        perfopt_stub_prologue_tail_start, perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_hearing.prev_hdr);
    const uint32_t prev_tr_off = (prev_len + 15u) & ~15u;
    const uint32_t prev_tr_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)prev_page + prev_tr_off, 256u - prev_tr_off,
        fn_prev, HEARING_PROLOGUE_LEN, check_prev_base + HEARING_PROLOGUE_LEN);

    if (add_len == 0u || add_tr_len == 0u || prev_len == 0u || prev_tr_len == 0u) {
        perfopt_free_executable_page(add_page);
        perfopt_free_executable_page(prev_page);
        return 0;
    }

    memset(&g_hearing.add_hdr, 0, sizeof(g_hearing.add_hdr));
    g_hearing.add_hdr.enabled = g_hearing.enabled ? 1 : 0;
    g_hearing.add_hdr.dispatch_fn = (uintptr_t)&add_point_dispatch;
    g_hearing.add_hdr.orig_target = (uintptr_t)((uint8_t*)add_page + add_tr_off);

    memset(&g_hearing.prev_hdr, 0, sizeof(g_hearing.prev_hdr));
    g_hearing.prev_hdr.enabled = g_hearing.enabled ? 1 : 0;
    g_hearing.prev_hdr.dispatch_fn = (uintptr_t)&check_prev_dispatch;
    g_hearing.prev_hdr.orig_target = (uintptr_t)((uint8_t*)prev_page + prev_tr_off);

    if (!perfopt_stub_finalize_rx(add_page, add_tr_off + add_tr_len)
        || !perfopt_stub_finalize_rx(prev_page, prev_tr_off + prev_tr_len))
    {
        perfopt_free_executable_page(add_page);
        perfopt_free_executable_page(prev_page);
        return 0;
    }

    if (!perfopt_patch_jmp_prologue(add_point_base, add_page, HEARING_PROLOGUE_LEN, g_hearing.add_orig15)) {
        perfopt_free_executable_page(add_page);
        perfopt_free_executable_page(prev_page);
        return 0;
    }
    if (!perfopt_patch_jmp_prologue(check_prev_base, prev_page, HEARING_PROLOGUE_LEN, g_hearing.prev_orig15)) {
        perfopt_unpatch_bytes_rw(add_point_base, g_hearing.add_orig15, HEARING_PROLOGUE_LEN);
        perfopt_free_executable_page(add_page);
        perfopt_free_executable_page(prev_page);
        return 0;
    }

    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    g_hearing.qpc_freq = fq.QuadPart > 0 ? fq.QuadPart : 10000000LL;
    g_hearing.qpc_budget_ticks = g_hearing.frame_budget_us > 0
        ? (g_hearing.qpc_freq * (int64_t)g_hearing.frame_budget_us) / 1000000LL
        : 0LL;

    g_hearing.off_group_places = offs13[0];
    g_hearing.off_list_items = offs13[1];
    g_hearing.off_list_size = offs13[2];
    g_hearing.off_array_first = offs13[3];
    g_hearing.off_place_base_point = offs13[4];
    g_hearing.off_place_reacheble = offs13[5];
    g_hearing.off_place_is_come = offs13[6];
    g_hearing.off_place_point = offs13[7];
    g_hearing.off_place_conn_group = offs13[8];
    g_hearing.off_cnp_gp = offs13[9];
    g_hearing.off_gp_pos = offs13[10];
    g_hearing.off_bot_memory = offs13[11];
    g_hearing.off_mem_goal_enemy = offs13[12];
    g_hearing.klass_place_for_check = klass_place_for_check;

    g_hearing.total_calls = 0;
    g_hearing.group_dedup_hits = 0;
    g_hearing.path_cache_hits = 0;
    g_hearing.budget_throttled = 0;
    g_hearing.paths_calculated = 0;
    hearing_clear_tables();

    g_hearing.add_base = add_point_base;
    g_hearing.prev_base = check_prev_base;
    g_hearing.add_stub_page = add_page;
    g_hearing.prev_stub_page = prev_page;
    g_hearing.add_stub_bytes = add_tr_off + add_tr_len;
    g_hearing.prev_stub_bytes = prev_tr_off + prev_tr_len;
    g_hearing.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_bot_hearing_set_enabled(int32_t enabled) {
    const int32_t en = enabled ? 1 : 0;
    const int32_t prev = __atomic_exchange_n(&g_hearing.enabled, en, __ATOMIC_ACQ_REL);
    __atomic_store_n(&g_hearing.add_hdr.enabled, en, __ATOMIC_RELEASE);
    __atomic_store_n(&g_hearing.prev_hdr.enabled, en, __ATOMIC_RELEASE);
    if (prev != en) {
        hearing_clear_tables();
    }
}

PERFOPT_API void perfopt_bot_hearing_set_raid_active(int32_t active) {
    const int32_t r = active ? 1 : 0;
    __atomic_store_n(&g_hearing.raid_active, r, __ATOMIC_RELEASE);
    hearing_clear_tables();
}

PERFOPT_API void perfopt_bot_hearing_set_sain_loaded(int32_t loaded) {
    __atomic_store_n(&g_hearing.sain_loaded, loaded ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_bot_hearing_set_budget(int32_t max_paths_per_frame, int32_t frame_budget_us) {
    if (max_paths_per_frame < 0) max_paths_per_frame = 0;
    if (max_paths_per_frame > 16) max_paths_per_frame = 16;
    if (frame_budget_us < 0) frame_budget_us = 0;
    if (frame_budget_us > 10000) frame_budget_us = 10000;
    __atomic_store_n(&g_hearing.max_paths_per_frame, max_paths_per_frame, __ATOMIC_RELEASE);
    __atomic_store_n(&g_hearing.frame_budget_us, frame_budget_us, __ATOMIC_RELEASE);
    if (g_hearing.qpc_freq > 0) {
        const int64_t ticks = frame_budget_us > 0
            ? (g_hearing.qpc_freq * (int64_t)frame_budget_us) / 1000000LL
            : 0LL;
        __atomic_store_n(&g_hearing.qpc_budget_ticks, ticks, __ATOMIC_RELEASE);
    }
}

PERFOPT_API void perfopt_bot_hearing_set_max_y_diff(float max_y_diff) {
    if (isfinite(max_y_diff) && max_y_diff > 0.01f && max_y_diff < 100.0f) {
        g_hearing.max_y_diff = max_y_diff;
    } else {
        g_hearing.max_y_diff = HEARING_DEFAULT_MAX_Y_DIFF;
    }
}

PERFOPT_API void perfopt_bot_hearing_clear_caches(void) {
    hearing_clear_tables();
}

PERFOPT_API void perfopt_bot_hearing_get_stats(
    uint64_t* out_total_calls,
    uint64_t* out_group_dedup_hits,
    uint64_t* out_path_cache_hits,
    uint64_t* out_budget_throttled,
    uint64_t* out_paths_calculated,
    uintptr_t* out_add_site,
    uintptr_t* out_prev_site)
{
    if (out_total_calls) *out_total_calls = g_hearing.total_calls;
    if (out_group_dedup_hits) *out_group_dedup_hits = g_hearing.group_dedup_hits;
    if (out_path_cache_hits) *out_path_cache_hits = g_hearing.path_cache_hits;
    if (out_budget_throttled) *out_budget_throttled = g_hearing.budget_throttled;
    if (out_paths_calculated) *out_paths_calculated = g_hearing.paths_calculated;
    if (out_add_site) *out_add_site = g_hearing.add_base;
    if (out_prev_site) *out_prev_site = g_hearing.prev_base;
}

PERFOPT_API void perfopt_bot_hearing_add_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr) *out_stub_addr = g_hearing.installed ? (uintptr_t)g_hearing.add_stub_page : 0u;
    if (out_stub_bytes) *out_stub_bytes = g_hearing.installed ? g_hearing.add_stub_bytes : 0u;
}

PERFOPT_API void perfopt_bot_hearing_prev_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr) *out_stub_addr = g_hearing.installed ? (uintptr_t)g_hearing.prev_stub_page : 0u;
    if (out_stub_bytes) *out_stub_bytes = g_hearing.installed ? g_hearing.prev_stub_bytes : 0u;
}

PERFOPT_API void perfopt_bot_hearing_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_hearing.installed) return;
    __atomic_store_n(&g_hearing.add_hdr.enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_hearing.prev_hdr.enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_hearing.enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_hearing.raid_active, 0, __ATOMIC_RELEASE);
    hearing_clear_tables();
    if (g_hearing.prev_base != 0u) {
        perfopt_unpatch_bytes_rw(g_hearing.prev_base, g_hearing.prev_orig15, HEARING_PROLOGUE_LEN);
    }
    if (g_hearing.add_base != 0u) {
        perfopt_unpatch_bytes_rw(g_hearing.add_base, g_hearing.add_orig15, HEARING_PROLOGUE_LEN);
    }
    if (g_hearing.prev_stub_page != NULL) {
        perfopt_free_executable_page(g_hearing.prev_stub_page);
        g_hearing.prev_stub_page = NULL;
    }
    if (g_hearing.add_stub_page != NULL) {
        perfopt_free_executable_page(g_hearing.add_stub_page);
        g_hearing.add_stub_page = NULL;
    }
    g_hearing.add_base = 0u;
    g_hearing.prev_base = 0u;
    g_hearing.add_stub_bytes = 0u;
    g_hearing.prev_stub_bytes = 0u;
    g_hearing.installed = 0;
#endif
}
