#define PERFOPT_BUILD_DLL
#include "perfopt_patch_util.h"
#include "perfopt_internal.h"
#include <math.h>
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Wave 6 (P0): PhysicsExtensions+Simulation.Update (`UnityEngine.Physics.Simulate`)
 * Wall-Clock Hz Cap + Dormant All-Sleeping Early-Out + Fail-Safe Exemption Guard
 *
 * Hook 1: `Simulation.Update` (`0x1D02B10`) SmoothSimulate tail-jump at `+0x1D2`
 *         (`0x1D02CE2: E9 -> UnityEngine.Physics.Simulate 0x55D2B60`).
 *         Verified 14B prefix:
 *           33 D2 0F 28 C6 0F 28 74 24 30 48 83 C4 48 E9 <rel32>
 *         At entry, caller's return address is at `[rsp]`, `rsp % 16 == 8`,
 *         and `xmm0` holds the clamped smooth step_dt.
 * Hook 2: `UpdateController.SupportRigidbody` (`0x1D03570`), 10B non-RIP prologue:
 *           48 89 5C 24 08 57 48 83 EC 50
 *         Any caller return address NOT inside the resolved cosmetic caller
 *         ranges (CorpseRagdoll, LootItem, SmallPhysicsObject, PlayBreakPhysics,
 *         MgBelt, BeltDetachablePart) flags the Rigidbody as RB_FLAG_EXEMPT
 *         (100% full-rate: vehicles, airdrops, tripwires, broken doors, unknown).
 * ============================================================================ */

#define PHYS_SIM_RB_SLOTS               4096u
#define PHYS_SIM_RB_MASK                (PHYS_SIM_RB_SLOTS - 1u)
#define PHYS_SIM_RB_PROBE_LEN           16u
#define PHYS_SIM_MAX_COSMETIC_RANGES    16u
#define PHYS_SIM_MAX_VEHICLE_RANGES     8u
#define PHYS_SIM_SUPPORT_PRO_LEN        10u
#define PHYS_SIM_DEFAULT_HZ             55
#define PHYS_SIM_DEFAULT_RAGDOLL_HZ     60
#define PHYS_SIM_DEFAULT_PRIORITY_HZ    65
#define PHYS_SIM_DEFAULT_GRACE_MS       650
#define PHYS_SIM_DEFAULT_SLEEP_MS       200
#define PHYS_SIM_DEFAULT_NEAR_DIST      18.0f
#define PHYS_SIM_DEFAULT_VEH_NEAR_DIST  45.0f
#define PHYS_SIM_MAX_STEP_DT            0.033333f
#define PHYS_SIM_MAX_PRIORITY_DT        0.050000f
#define PHYS_SIM_MAX_RAGDOLL_DT         0.100000f
#define PHYS_SIM_BACKPRESSURE_DT_US     22000u

#define RB_FLAG_EXEMPT                  1u
#define RB_FLAG_VEHICLE                 2u

typedef uint8_t (*RbIsSleepingFn)(uintptr_t rb_ptr, uintptr_t mi_ptr);
typedef void (*RbGetPosInjectedFn)(uintptr_t rb_native_ptr, float* out_vec3);
typedef void (*RbGetPosManagedFn)(float* out_vec3, uintptr_t rb_ptr, uintptr_t mi_ptr);

typedef struct CodeRange {
    uintptr_t begin;
    uintptr_t end;
} CodeRange;

typedef struct RbTrackSlot {
    uintptr_t rb_ptr;
    uint64_t spawn_us;
    uint32_t flags;
    uint32_t pad0;
} RbTrackSlot;

typedef struct PhysSimHookState {
    PerfOptStubHeader sim_hdr;
    PerfOptStubHeader supp_hdr;
    uint64_t executed;
    uint64_t hz_skipped;
    uint64_t sleeping_skipped;
    uint64_t exempt_forced;
    uint64_t grenade_forced;
    uint64_t fresh_near_forced;
    uint64_t vehicle_near_forced;
    uint64_t support_events;
    uint64_t support_exempt_events;
    uint64_t support_vehicle_events;
    uint64_t last_sim_us;
    float acc_dt;
    float near_dist_sq;
    float vehicle_near_dist_sq;
    float cam_x;
    float cam_y;
    float cam_z;
    int32_t has_cam;
    int32_t target_hz;
    int32_t fresh_near_hz;
    int32_t priority_hz;
    int32_t last_exec_frame;
    int32_t sleep_skip_enabled;
    int32_t fresh_grace_ms;
    int32_t in_raid;
    int32_t installed;
    int32_t support_installed;
    int32_t cached_ptr_off;
    int32_t list_items_off;
    int32_t list_size_off;
    int32_t array_first_off;
    int32_t rb_data_stride;
    int32_t rb_data_rb_off;
    int32_t gw_grenades_off;
    int32_t hydra_list_off;
    int32_t throwable_rb_off;
    int32_t active_grenades_override;
    int32_t mock_mode;
    uintptr_t rb_list_static_slot;
    uintptr_t gw_ptr;
    uintptr_t rb_is_sleeping_fn;
    uintptr_t rb_is_sleeping_mi;
    uintptr_t rb_get_pos_fn;
    uintptr_t rb_get_pos_mi;
    int32_t cosmetic_count;
    int32_t vehicle_count;
    CodeRange cosmetic_ranges[PHYS_SIM_MAX_COSMETIC_RANGES];
    CodeRange vehicle_ranges[PHYS_SIM_MAX_VEHICLE_RANGES];
    uintptr_t sim_site;
    uintptr_t sim_target;
    void* sim_stub_page;
    uint32_t sim_stub_bytes;
    uint8_t sim_orig5[5];
    uint8_t pad2[7];
    uintptr_t supp_base;
    void* supp_stub_page;
    uint32_t supp_stub_bytes;
    uint8_t supp_orig10[PHYS_SIM_SUPPORT_PRO_LEN];
    uint8_t pad3[2];
} PhysSimHookState;

static const uint8_t kSimSmoothTailPrefix14[14] = {
    0x33u, 0xD2u,                         /* xor edx, edx */
    0x0Fu, 0x28u, 0xC6u,                  /* movaps xmm0, xmm6 */
    0x0Fu, 0x28u, 0x74u, 0x24u, 0x30u,    /* movaps xmm6, [rsp+0x30] */
    0x48u, 0x83u, 0xC4u, 0x48u            /* add rsp, 0x48 */
};

static const uint8_t kSupportRbPrologue10[PHYS_SIM_SUPPORT_PRO_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,    /* mov [rsp+0x08], rbx */
    0x57u,                                /* push rdi */
    0x48u, 0x83u, 0xECu, 0x50u            /* sub rsp, 0x50 */
};

static PhysSimHookState g_phys_sim = {
    .target_hz = PHYS_SIM_DEFAULT_HZ,
    .fresh_near_hz = PHYS_SIM_DEFAULT_RAGDOLL_HZ,
    .priority_hz = PHYS_SIM_DEFAULT_PRIORITY_HZ,
    .last_exec_frame = -1000,
    .sleep_skip_enabled = 1,
    .fresh_grace_ms = PHYS_SIM_DEFAULT_GRACE_MS,
    .near_dist_sq = PHYS_SIM_DEFAULT_NEAR_DIST * PHYS_SIM_DEFAULT_NEAR_DIST,
    .vehicle_near_dist_sq = PHYS_SIM_DEFAULT_VEH_NEAR_DIST * PHYS_SIM_DEFAULT_VEH_NEAR_DIST,
    .rb_data_stride = 16,
    .rb_data_rb_off = 0,
    .cached_ptr_off = (int32_t)PERFOPT_UNITY_CACHED_PTR_OFFSET
};
static RbTrackSlot g_rb_slots[PHYS_SIM_RB_SLOTS];

static uint64_t phys_sim_now_us(void) {
    return perfopt_effective_clock_us((int32_t)perfopt_bot_late_get_frame());
}

static RbTrackSlot* rb_slot_find(uintptr_t rb_ptr) {
    if (rb_ptr == 0u) return NULL;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)rb_ptr, PHYS_SIM_RB_MASK);
    for (uint32_t p = 0; p < PHYS_SIM_RB_PROBE_LEN; ++p) {
        RbTrackSlot* s = &g_rb_slots[(start + p) & PHYS_SIM_RB_MASK];
        if (s->rb_ptr == rb_ptr) return s;
    }
    return NULL;
}

static void rb_slot_upsert(uintptr_t rb_ptr, uint64_t now_us, uint32_t flags) {
    if (rb_ptr == 0u) return;
    const uint32_t start = perfopt_hash_key_u64((uint64_t)rb_ptr, PHYS_SIM_RB_MASK);
    RbTrackSlot* empty = NULL;
    RbTrackSlot* oldest = &g_rb_slots[start];
    for (uint32_t p = 0; p < PHYS_SIM_RB_PROBE_LEN; ++p) {
        RbTrackSlot* s = &g_rb_slots[(start + p) & PHYS_SIM_RB_MASK];
        if (s->rb_ptr == rb_ptr) {
            s->spawn_us = now_us;
            s->flags = flags;
            return;
        }
        if (empty == NULL && s->rb_ptr == 0u) {
            empty = s;
        } else if (s->spawn_us < oldest->spawn_us) {
            oldest = s;
        }
    }
    RbTrackSlot* dst = (empty != NULL) ? empty : oldest;
    dst->rb_ptr = rb_ptr;
    dst->spawn_us = now_us;
    dst->flags = flags;
}

static int is_cosmetic_caller(uintptr_t ret_addr) {
    if (ret_addr == 0u || g_phys_sim.cosmetic_count <= 0) {
        return 0;
    }
    for (int32_t i = 0; i < g_phys_sim.cosmetic_count; ++i) {
        if (ret_addr >= g_phys_sim.cosmetic_ranges[i].begin
            && ret_addr < g_phys_sim.cosmetic_ranges[i].end)
        {
            return 1;
        }
    }
    return 0;
}

static int is_vehicle_caller(uintptr_t ret_addr) {
    if (ret_addr == 0u || g_phys_sim.vehicle_count <= 0) {
        return 0;
    }
    for (int32_t i = 0; i < g_phys_sim.vehicle_count; ++i) {
        if (ret_addr >= g_phys_sim.vehicle_ranges[i].begin
            && ret_addr < g_phys_sim.vehicle_ranges[i].end)
        {
            return 1;
        }
    }
    return 0;
}

static void support_rb_track_notify(uintptr_t rb_ptr, uintptr_t caller_ret_addr, uint32_t quality_bits) {
    if (rb_ptr == 0u) return;
    const uint64_t now_us = phys_sim_now_us();
    float quality_f = 0.0f;
    memcpy(&quality_f, &quality_bits, sizeof(float));
    const int is_low_quality = ((quality_bits & 0x7FFFFFFFu) == 0u) || (isfinite(quality_f) && quality_f <= 0.0f);
    uint32_t flags = 0u;
    if (is_vehicle_caller(caller_ret_addr)) {
        flags = is_low_quality ? 0u : RB_FLAG_VEHICLE;
    } else if (!is_cosmetic_caller(caller_ret_addr) && !is_low_quality) {
        flags = RB_FLAG_EXEMPT;
    }
    rb_slot_upsert(rb_ptr, now_us, flags);
    ++g_phys_sim.support_events;
    if (flags & RB_FLAG_EXEMPT) {
        ++g_phys_sim.support_exempt_events;
    } else if (flags & RB_FLAG_VEHICLE) {
        ++g_phys_sim.support_vehicle_events;
    }
}

static int is_rb_sleeping_safe(uintptr_t rb_ptr);

static int has_active_grenades(void) {
    if (g_phys_sim.active_grenades_override > 0) return 1;
    const uintptr_t gw = __atomic_load_n(&g_phys_sim.gw_ptr, __ATOMIC_ACQUIRE);
    if (gw == 0u || g_phys_sim.gw_grenades_off <= 0 || g_phys_sim.list_size_off <= 0) {
        return 0;
    }
    if (g_phys_sim.cached_ptr_off > 0
        && *(const uintptr_t*)(gw + (uintptr_t)g_phys_sim.cached_ptr_off) == 0u)
    {
        return 0;
    }
    const uintptr_t dic_hydra = *(const uintptr_t*)(gw + (uintptr_t)g_phys_sim.gw_grenades_off);
    if (dic_hydra == 0u) return 0;
    if (g_phys_sim.hydra_list_off > 0) {
        const uintptr_t inner_list = *(const uintptr_t*)(dic_hydra + (uintptr_t)g_phys_sim.hydra_list_off);
        if (inner_list == 0u) return 0;
        const int32_t size = *(const int32_t*)(inner_list + (uintptr_t)g_phys_sim.list_size_off);
        if (size <= 0) return 0;
        if (g_phys_sim.throwable_rb_off <= 0
            || g_phys_sim.list_items_off <= 0
            || g_phys_sim.array_first_off <= 0
            || g_phys_sim.rb_is_sleeping_fn == 0u
            || size > 64)
        {
            return 1; /* Fail safe: keep full rate if layout unavailable or list large. */
        }
        const uintptr_t items = *(const uintptr_t*)(inner_list + (uintptr_t)g_phys_sim.list_items_off);
        if (items == 0u) return 1;
        const uintptr_t* arr = (const uintptr_t*)(items + (uintptr_t)g_phys_sim.array_first_off);
        for (int32_t i = 0; i < size; ++i) {
            const uintptr_t thr = arr[i];
            if (thr == 0u) continue;
            if (g_phys_sim.cached_ptr_off > 0
                && *(const uintptr_t*)(thr + (uintptr_t)g_phys_sim.cached_ptr_off) == 0u)
            {
                continue;
            }
            const uintptr_t rb = *(const uintptr_t*)(thr + (uintptr_t)g_phys_sim.throwable_rb_off);
            if (rb == 0u || !is_rb_sleeping_safe(rb)) {
                return 1;
            }
        }
        return 0;
    }
    return 0;
}

static int is_rb_within_dist_sq(uintptr_t rb_ptr, float max_dist_sq) {
    if (!g_phys_sim.has_cam || g_phys_sim.rb_get_pos_fn == 0u || g_phys_sim.rb_get_pos_mi == 0u) {
        return 1; /* Fail safe: keep full rate when position lookup unavailable. */
    }
    float pos[3] = { 0.0f, 0.0f, 0.0f };
    typedef void (*RbGetPosRetPtrFn)(float* out_vec3, uintptr_t rb_ptr, uintptr_t mi_ptr);
    RbGetPosRetPtrFn fn = (RbGetPosRetPtrFn)g_phys_sim.rb_get_pos_fn;
    fn(pos, rb_ptr, g_phys_sim.rb_get_pos_mi);
    const float dx = pos[0] - g_phys_sim.cam_x;
    const float dy = pos[1] - g_phys_sim.cam_y;
    const float dz = pos[2] - g_phys_sim.cam_z;
    const float d2 = dx * dx + dy * dy + dz * dz;
    return (d2 <= max_dist_sq) ? 1 : 0;
}

static int is_rb_near_camera(uintptr_t rb_ptr) {
    return is_rb_within_dist_sq(rb_ptr, g_phys_sim.near_dist_sq);
}

static int is_rb_sleeping_safe(uintptr_t rb_ptr) {
    if (rb_ptr == 0u || g_phys_sim.rb_is_sleeping_fn == 0u) {
        return 0;
    }
    if (g_phys_sim.cached_ptr_off > 0
        && *(const uintptr_t*)(rb_ptr + (uintptr_t)g_phys_sim.cached_ptr_off) == 0u)
    {
        return 1; /* Destroyed native object counts as inactive. */
    }
    RbIsSleepingFn fn = (RbIsSleepingFn)g_phys_sim.rb_is_sleeping_fn;
    return fn(rb_ptr, g_phys_sim.rb_is_sleeping_mi) ? 1 : 0;
}

static void inspect_tracked_bodies(
    uint64_t now_us,
    int* out_any_exempt,
    int* out_any_vehicle_near,
    int* out_any_fresh_near,
    int* out_all_sleeping,
    int* out_live_count)
{
    int any_exempt = 0;
    int any_vehicle_near = 0;
    int any_fresh_near = 0;
    int all_sleeping = 1;
    int live_count = 0;

    const uintptr_t slot_ptr = __atomic_load_n(&g_phys_sim.rb_list_static_slot, __ATOMIC_ACQUIRE);
    if (slot_ptr == 0u || g_phys_sim.list_items_off <= 0 || g_phys_sim.list_size_off <= 0
        || g_phys_sim.array_first_off <= 0 || g_phys_sim.rb_data_stride <= 0)
    {
        *out_any_exempt = 1;
        *out_any_vehicle_near = 0;
        *out_any_fresh_near = 0;
        *out_all_sleeping = 0;
        *out_live_count = 0;
        return;
    }

    const uintptr_t list_ptr = *(const uintptr_t*)slot_ptr;
    if (list_ptr == 0u) {
        *out_any_exempt = 0;
        *out_any_vehicle_near = 0;
        *out_any_fresh_near = 0;
        *out_all_sleeping = 0;
        *out_live_count = 0;
        return;
    }

    const int32_t size = *(const int32_t*)(list_ptr + (uintptr_t)g_phys_sim.list_size_off);
    const uintptr_t items = *(const uintptr_t*)(list_ptr + (uintptr_t)g_phys_sim.list_items_off);
    if (size <= 0 || size > 256 || items == 0u) {
        *out_any_exempt = (size > 256) ? 1 : 0;
        *out_any_vehicle_near = 0;
        *out_any_fresh_near = 0;
        *out_all_sleeping = 0;
        *out_live_count = 0;
        return;
    }

    const uint64_t grace_us = (uint64_t)(uint32_t)(g_phys_sim.fresh_grace_ms > 0 ? g_phys_sim.fresh_grace_ms : 0) * 1000ULL;
    const uint64_t min_sleep_age_us = (uint64_t)PHYS_SIM_DEFAULT_SLEEP_MS * 1000ULL;
    const int check_sleep = __atomic_load_n(&g_phys_sim.sleep_skip_enabled, __ATOMIC_RELAXED);
    const uint8_t* elem_base = (const uint8_t*)(items + (uintptr_t)g_phys_sim.array_first_off);

    for (int32_t i = 0; i < size; ++i) {
        const uintptr_t rb_ptr = *(const uintptr_t*)(elem_base + (size_t)i * (size_t)g_phys_sim.rb_data_stride + (size_t)g_phys_sim.rb_data_rb_off);
        if (rb_ptr == 0u) continue;
        if (g_phys_sim.cached_ptr_off > 0
            && *(const uintptr_t*)(rb_ptr + (uintptr_t)g_phys_sim.cached_ptr_off) == 0u)
        {
            continue;
        }
        ++live_count;

        const RbTrackSlot* tr = rb_slot_find(rb_ptr);
        if (tr == NULL) {
            /* Never seen via SupportRigidbody (e.g. spawned before hook attach): keep safe if not sleeping. */
            if (!check_sleep || !is_rb_sleeping_safe(rb_ptr)) {
                any_exempt = 1;
                all_sleeping = 0;
                break;
            }
            continue;
        }

        if ((tr->flags & RB_FLAG_EXEMPT) != 0u) {
            if (!is_rb_sleeping_safe(rb_ptr)) {
                any_exempt = 1;
                all_sleeping = 0;
                break;
            }
            continue;
        }

        if ((tr->flags & RB_FLAG_VEHICLE) != 0u) {
            if (!is_rb_sleeping_safe(rb_ptr)) {
                all_sleeping = 0;
                if (!any_vehicle_near && is_rb_within_dist_sq(rb_ptr, g_phys_sim.vehicle_near_dist_sq)) {
                    any_vehicle_near = 1;
                }
            }
            continue;
        }

        const uint64_t age_us = (now_us >= tr->spawn_us) ? (now_us - tr->spawn_us) : 0ULL;
        if (grace_us > 0ULL && age_us < grace_us) {
            if (!check_sleep || !is_rb_sleeping_safe(rb_ptr)) {
                all_sleeping = 0;
                if (!any_fresh_near && is_rb_near_camera(rb_ptr)) {
                    any_fresh_near = 1;
                }
            }
            continue;
        }

        if (check_sleep) {
            if (age_us < min_sleep_age_us || !is_rb_sleeping_safe(rb_ptr)) {
                all_sleeping = 0;
            }
        } else {
            all_sleeping = 0;
        }
    }

    *out_any_exempt = any_exempt;
    *out_any_vehicle_near = any_vehicle_near;
    *out_any_fresh_near = any_fresh_near;
    *out_all_sleeping = (live_count > 0 && all_sleeping) ? 1 : 0;
    *out_live_count = live_count;
}

static float phys_sim_run_hz_capped(
    float step_dt,
    uint64_t now_us,
    int32_t cur_frame,
    uint32_t frame_dt_us,
    int32_t cap_hz,
    int allow_backpressure,
    float max_step_dt,
    uint64_t* forced_counter)
{
    if (cap_hz <= 0) {
        g_phys_sim.acc_dt = 0.0f;
        g_phys_sim.last_sim_us = now_us;
        g_phys_sim.last_exec_frame = cur_frame;
        if (forced_counter != NULL) ++(*forced_counter);
        ++g_phys_sim.executed;
        if (max_step_dt > 0.0f && step_dt > max_step_dt) {
            return max_step_dt;
        }
        return step_dt;
    }

    const float clamp_dt = (max_step_dt > 0.0f) ? max_step_dt : PHYS_SIM_MAX_RAGDOLL_DT;
    const uint64_t period_us = 1000000ULL / (uint64_t)(uint32_t)cap_hz;
    g_phys_sim.acc_dt += step_dt;
    if ((allow_backpressure
            && frame_dt_us >= PHYS_SIM_BACKPRESSURE_DT_US
            && cur_frame > 0
            && g_phys_sim.last_exec_frame == (cur_frame - 1))
        || (g_phys_sim.last_sim_us != 0ULL && now_us >= g_phys_sim.last_sim_us
            && (now_us - g_phys_sim.last_sim_us) < period_us))
    {
        if (g_phys_sim.acc_dt > (clamp_dt * 2.0f)) {
            g_phys_sim.acc_dt = clamp_dt * 2.0f;
        }
        ++g_phys_sim.hz_skipped;
        return 0.0f;
    }

    float sim_dt = g_phys_sim.acc_dt;
    if (sim_dt > clamp_dt) {
        const float rem = sim_dt - clamp_dt;
        g_phys_sim.acc_dt = (rem > clamp_dt) ? clamp_dt : rem;
        sim_dt = clamp_dt;
    } else {
        g_phys_sim.acc_dt = 0.0f;
    }

    g_phys_sim.last_sim_us = now_us;
    g_phys_sim.last_exec_frame = cur_frame;
    if (forced_counter != NULL) ++(*forced_counter);
    ++g_phys_sim.executed;
    return sim_dt;
}

static float phys_sim_dispatch(float step_dt) {
    if (step_dt <= 0.0f || !isfinite(step_dt)) {
        return step_dt;
    }

    const uint64_t now_us = phys_sim_now_us();
    const int32_t cur_frame = (int32_t)perfopt_bot_late_get_frame();
    const uint32_t frame_dt_us = perfopt_effective_dt_us();
    const int32_t hz = __atomic_load_n(&g_phys_sim.target_hz, __ATOMIC_RELAXED);
    const int32_t p_hz = __atomic_load_n(&g_phys_sim.priority_hz, __ATOMIC_RELAXED);
    const int check_sleep = __atomic_load_n(&g_phys_sim.sleep_skip_enabled, __ATOMIC_RELAXED);

    if (hz <= 0 && !check_sleep) {
        g_phys_sim.acc_dt = 0.0f;
        g_phys_sim.last_sim_us = now_us;
        g_phys_sim.last_exec_frame = cur_frame;
        ++g_phys_sim.executed;
        return step_dt;
    }

    if (has_active_grenades()) {
        return phys_sim_run_hz_capped(
            step_dt,
            now_us,
            cur_frame,
            frame_dt_us,
            p_hz,
            0,
            (p_hz > 0) ? PHYS_SIM_MAX_PRIORITY_DT : 0.0f,
            &g_phys_sim.grenade_forced);
    }

    int any_exempt = 0;
    int any_vehicle_near = 0;
    int any_fresh_near = 0;
    int all_sleeping = 0;
    int live_count = 0;
    inspect_tracked_bodies(now_us, &any_exempt, &any_vehicle_near, &any_fresh_near, &all_sleeping, &live_count);

    if (any_exempt) {
        return phys_sim_run_hz_capped(
            step_dt,
            now_us,
            cur_frame,
            frame_dt_us,
            p_hz,
            0,
            (p_hz > 0) ? PHYS_SIM_MAX_PRIORITY_DT : 0.0f,
            &g_phys_sim.exempt_forced);
    }

    if (any_vehicle_near) {
        return phys_sim_run_hz_capped(
            step_dt,
            now_us,
            cur_frame,
            frame_dt_us,
            p_hz,
            0,
            (p_hz > 0) ? PHYS_SIM_MAX_PRIORITY_DT : 0.0f,
            &g_phys_sim.vehicle_near_forced);
    }

    if (any_fresh_near) {
        const int32_t fn_hz = __atomic_load_n(&g_phys_sim.fresh_near_hz, __ATOMIC_RELAXED);
        return phys_sim_run_hz_capped(
            step_dt,
            now_us,
            cur_frame,
            frame_dt_us,
            fn_hz,
            1,
            PHYS_SIM_MAX_RAGDOLL_DT,
            &g_phys_sim.fresh_near_forced);
    }

    if (check_sleep && all_sleeping && live_count > 0) {
        g_phys_sim.acc_dt = 0.0f;
        ++g_phys_sim.sleeping_skipped;
        return 0.0f;
    }

    return phys_sim_run_hz_capped(
        step_dt,
        now_us,
        cur_frame,
        frame_dt_us,
        hz,
        1,
        PHYS_SIM_MAX_RAGDOLL_DT,
        NULL);
}

PERFOPT_API void perfopt_phys_sim_reset_state(void) {
    memset(g_rb_slots, 0, sizeof(g_rb_slots));
    g_phys_sim.acc_dt = 0.0f;
    g_phys_sim.last_sim_us = 0ULL;
    g_phys_sim.last_exec_frame = -1000;
    g_phys_sim.has_cam = 0;
}

PERFOPT_API void perfopt_phys_sim_set_camera(float x, float y, float z, int32_t has_cam) {
    g_phys_sim.cam_x = x;
    g_phys_sim.cam_y = y;
    g_phys_sim.cam_z = z;
    __atomic_store_n(&g_phys_sim.has_cam, has_cam ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_phys_sim_set_gameworld(uintptr_t gw_ptr) {
    __atomic_store_n(&g_phys_sim.gw_ptr, gw_ptr, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_phys_sim_set_throwable_rb_off(int32_t throwable_rb_off) {
    g_phys_sim.throwable_rb_off = throwable_rb_off;
}

PERFOPT_API void perfopt_phys_sim_set_layout(
    uintptr_t rb_list_static_slot,
    int32_t cached_ptr_off,
    int32_t list_items_off,
    int32_t list_size_off,
    int32_t array_first_off,
    int32_t rb_data_stride,
    int32_t rb_data_rb_off,
    int32_t gw_grenades_off,
    int32_t hydra_list_off,
    uintptr_t rb_is_sleeping_fn,
    uintptr_t rb_is_sleeping_mi,
    uintptr_t rb_get_pos_fn,
    uintptr_t rb_get_pos_mi)
{
    __atomic_store_n(&g_phys_sim.rb_list_static_slot, rb_list_static_slot, __ATOMIC_RELEASE);
    g_phys_sim.cached_ptr_off = cached_ptr_off;
    g_phys_sim.list_items_off = list_items_off;
    g_phys_sim.list_size_off = list_size_off;
    g_phys_sim.array_first_off = array_first_off;
    g_phys_sim.rb_data_stride = rb_data_stride;
    g_phys_sim.rb_data_rb_off = rb_data_rb_off;
    g_phys_sim.gw_grenades_off = gw_grenades_off;
    g_phys_sim.hydra_list_off = hydra_list_off;
    g_phys_sim.rb_is_sleeping_fn = rb_is_sleeping_fn;
    g_phys_sim.rb_is_sleeping_mi = rb_is_sleeping_mi;
    g_phys_sim.rb_get_pos_fn = rb_get_pos_fn;
    g_phys_sim.rb_get_pos_mi = rb_get_pos_mi;
}

PERFOPT_API void perfopt_phys_sim_set_cosmetic_ranges(const uintptr_t* begins, const uintptr_t* ends, int32_t count) {
    if (count < 0) count = 0;
    if (count > (int32_t)PHYS_SIM_MAX_COSMETIC_RANGES) count = (int32_t)PHYS_SIM_MAX_COSMETIC_RANGES;
    int32_t out = 0;
    if (begins != NULL && ends != NULL) {
        for (int32_t i = 0; i < count; ++i) {
            if (begins[i] != 0u && ends[i] > begins[i]) {
                g_phys_sim.cosmetic_ranges[out].begin = begins[i];
                g_phys_sim.cosmetic_ranges[out].end = ends[i];
                ++out;
            }
        }
    }
    g_phys_sim.cosmetic_count = out;
}

PERFOPT_API void perfopt_phys_sim_set_vehicle_ranges(const uintptr_t* begins, const uintptr_t* ends, int32_t count) {
    if (count < 0) count = 0;
    if (count > (int32_t)PHYS_SIM_MAX_VEHICLE_RANGES) count = (int32_t)PHYS_SIM_MAX_VEHICLE_RANGES;
    int32_t out = 0;
    if (begins != NULL && ends != NULL) {
        for (int32_t i = 0; i < count; ++i) {
            if (begins[i] != 0u && ends[i] > begins[i]) {
                g_phys_sim.vehicle_ranges[out].begin = begins[i];
                g_phys_sim.vehicle_ranges[out].end = ends[i];
                ++out;
            }
        }
    }
    g_phys_sim.vehicle_count = out;
}

PERFOPT_API void perfopt_phys_sim_hook_uninstall(void);

PERFOPT_API int32_t perfopt_phys_sim_hook_install(
    uintptr_t sim_update_base,
    uintptr_t expected_physics_simulate,
    uintptr_t support_rb_base)
{
#ifndef _WIN32
    (void)sim_update_base; (void)expected_physics_simulate; (void)support_rb_base;
    return 0;
#else
    if (sim_update_base == 0u || expected_physics_simulate == 0u || support_rb_base == 0u) {
        return 0;
    }
    if (g_phys_sim.installed) {
        if (g_phys_sim.sim_site != 0u && g_phys_sim.supp_base == support_rb_base) {
            return 1;
        }
        perfopt_phys_sim_hook_uninstall();
    }

    const uint8_t* fn = (const uint8_t*)sim_update_base;
    uintptr_t sim_jmp_site = 0u;
    int matches = 0;
    for (uint32_t off = 0x180u; off <= 0x260u; ++off) {
        if (memcmp(fn + off, kSimSmoothTailPrefix14, 14u) == 0 && fn[off + 14u] == 0xE9u) {
            int32_t rel = 0;
            memcpy(&rel, fn + off + 15u, sizeof(int32_t));
            const uintptr_t site = sim_update_base + (uintptr_t)off + 14u;
            const uintptr_t target = (uintptr_t)((intptr_t)(site + 5u) + (intptr_t)rel);
            if (target == expected_physics_simulate) {
                sim_jmp_site = site;
                ++matches;
            }
        }
    }
    if (matches != 1 || sim_jmp_site == 0u) {
        return 0;
    }

    const uint8_t* supp_fn = (const uint8_t*)support_rb_base;
    if (memcmp(supp_fn, kSupportRbPrologue10, PHYS_SIM_SUPPORT_PRO_LEN) != 0) {
        return 0;
    }

    void* sim_page = perfopt_alloc_near_executable_page(sim_jmp_site + 5u);
    void* supp_page = perfopt_alloc_near_executable_page(support_rb_base + 5u);
    if (sim_page == NULL || supp_page == NULL) {
        if (sim_page) perfopt_free_executable_page(sim_page);
        if (supp_page) perfopt_free_executable_page(supp_page);
        return 0;
    }

    memset(sim_page, 0xCC, 256u);
    const uint32_t sim_len = perfopt_stub_copy_and_bind(
        (uint8_t*)sim_page,
        192u,
        perfopt_stub_phys_sim_gate_start,
        perfopt_stub_phys_sim_gate_end,
        (uint64_t)(uintptr_t)&g_phys_sim.sim_hdr);

    memset(supp_page, 0xCC, 256u);
    const uint32_t supp_len = perfopt_stub_copy_and_bind(
        (uint8_t*)supp_page,
        192u,
        perfopt_stub_support_rb_track_start,
        perfopt_stub_support_rb_track_end,
        (uint64_t)(uintptr_t)&g_phys_sim.supp_hdr);
    const uint32_t tramp_off = (supp_len + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)supp_page + tramp_off,
        256u - tramp_off,
        supp_fn,
        PHYS_SIM_SUPPORT_PRO_LEN,
        support_rb_base + PHYS_SIM_SUPPORT_PRO_LEN);

    if (sim_len == 0u || supp_len == 0u || tramp_len == 0u) {
        perfopt_free_executable_page(sim_page);
        perfopt_free_executable_page(supp_page);
        return 0;
    }

    memset(&g_phys_sim.sim_hdr, 0, sizeof(g_phys_sim.sim_hdr));
    g_phys_sim.sim_hdr.enabled = 0;
    g_phys_sim.sim_hdr.dispatch_fn = (uintptr_t)&phys_sim_dispatch;
    g_phys_sim.sim_hdr.orig_target = expected_physics_simulate;

    memset(&g_phys_sim.supp_hdr, 0, sizeof(g_phys_sim.supp_hdr));
    g_phys_sim.supp_hdr.enabled = 1; /* Keep passive 20ns tagger active across raid-loading loot spawn. */
    g_phys_sim.supp_hdr.dispatch_fn = (uintptr_t)&support_rb_track_notify;
    g_phys_sim.supp_hdr.orig_target = (uintptr_t)((uint8_t*)supp_page + tramp_off);

    perfopt_stub_register_unwind(
        sim_page,
        0u,
        PERFOPT_UNWIND_PHYS_SIM_SUB_OFF,
        PERFOPT_UNWIND_PHYS_SIM_END_OFF,
        PERFOPT_UNWIND_PHYS_SIM_ALLOC);
    perfopt_stub_register_unwind(
        supp_page,
        0u,
        PERFOPT_UNWIND_SUPP_RB_SUB_OFF,
        PERFOPT_UNWIND_SUPP_RB_END_OFF,
        PERFOPT_UNWIND_SUPP_RB_ALLOC);

    if (!perfopt_stub_finalize_rx(sim_page, sim_len)
        || !perfopt_stub_finalize_rx(supp_page, tramp_off + tramp_len))
    {
        perfopt_free_executable_page(sim_page);
        perfopt_free_executable_page(supp_page);
        return 0;
    }

    const intptr_t sim_rel = (intptr_t)(uintptr_t)sim_page - (intptr_t)(sim_jmp_site + 5u);
    if (sim_rel < (intptr_t)INT32_MIN || sim_rel > (intptr_t)INT32_MAX) {
        perfopt_free_executable_page(sim_page);
        perfopt_free_executable_page(supp_page);
        return 0;
    }
    uint8_t jmp5[5];
    jmp5[0] = 0xE9u;
    const int32_t rel32 = (int32_t)sim_rel;
    memcpy(jmp5 + 1u, &rel32, sizeof(int32_t));

    if (!perfopt_patch_bytes_rw(sim_jmp_site, jmp5, 5u, g_phys_sim.sim_orig5)) {
        perfopt_free_executable_page(sim_page);
        perfopt_free_executable_page(supp_page);
        return 0;
    }
    if (!perfopt_patch_jmp_prologue(support_rb_base, supp_page, PHYS_SIM_SUPPORT_PRO_LEN, g_phys_sim.supp_orig10)) {
        perfopt_unpatch_bytes_rw(sim_jmp_site, g_phys_sim.sim_orig5, 5u);
        perfopt_free_executable_page(sim_page);
        perfopt_free_executable_page(supp_page);
        return 0;
    }

    perfopt_phys_sim_reset_state();
    g_phys_sim.executed = 0;
    g_phys_sim.hz_skipped = 0;
    g_phys_sim.sleeping_skipped = 0;
    g_phys_sim.exempt_forced = 0;
    g_phys_sim.grenade_forced = 0;
    g_phys_sim.fresh_near_forced = 0;
    g_phys_sim.vehicle_near_forced = 0;
    g_phys_sim.support_events = 0;
    g_phys_sim.support_exempt_events = 0;
    g_phys_sim.support_vehicle_events = 0;
    g_phys_sim.sim_site = sim_jmp_site;
    g_phys_sim.sim_target = expected_physics_simulate;
    g_phys_sim.sim_stub_page = sim_page;
    g_phys_sim.sim_stub_bytes = sim_len;
    g_phys_sim.supp_base = support_rb_base;
    g_phys_sim.supp_stub_page = supp_page;
    g_phys_sim.supp_stub_bytes = tramp_off + tramp_len;
    g_phys_sim.support_installed = 1;
    g_phys_sim.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_phys_sim_set_raid_active(int32_t in_raid) {
    const int32_t r = in_raid ? 1 : 0;
    const int32_t prev = __atomic_exchange_n(&g_phys_sim.in_raid, r, __ATOMIC_ACQ_REL);
    if (g_phys_sim.support_installed) {
        __atomic_store_n(&g_phys_sim.supp_hdr.enabled, 1, __ATOMIC_RELEASE);
    }
    if (prev && !r) {
        __atomic_store_n(&g_phys_sim.sim_hdr.enabled, 0, __ATOMIC_RELEASE);
        perfopt_phys_sim_reset_state();
    }
}

PERFOPT_API void perfopt_phys_sim_hook_set_enabled(int32_t enabled) {
    const int32_t en = enabled ? 1 : 0;
    if (!en) {
        g_phys_sim.acc_dt = 0.0f;
        g_phys_sim.last_sim_us = 0ULL;
        g_phys_sim.last_exec_frame = -1000;
    }
    __atomic_store_n(&g_phys_sim.sim_hdr.enabled, en, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_phys_sim_set_target_hz(int32_t hz) {
    if (hz < 0) hz = 0;
    if (hz > 240) hz = 240;
    __atomic_store_n(&g_phys_sim.target_hz, hz, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_phys_sim_get_target_hz(void) {
    return __atomic_load_n(&g_phys_sim.target_hz, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_phys_sim_set_fresh_near_hz(int32_t hz) {
    if (hz < 0) hz = 0;
    if (hz > 240) hz = 240;
    __atomic_store_n(&g_phys_sim.fresh_near_hz, hz, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_phys_sim_get_fresh_near_hz(void) {
    return __atomic_load_n(&g_phys_sim.fresh_near_hz, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_phys_sim_set_priority_hz(int32_t hz) {
    if (hz < 0) hz = 0;
    if (hz > 240) hz = 240;
    __atomic_store_n(&g_phys_sim.priority_hz, hz, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_phys_sim_get_priority_hz(void) {
    return __atomic_load_n(&g_phys_sim.priority_hz, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_phys_sim_get_priority_stats(
    uint64_t* out_vehicle_near_forced,
    uint64_t* out_support_vehicle_events)
{
    if (out_vehicle_near_forced) *out_vehicle_near_forced = g_phys_sim.vehicle_near_forced;
    if (out_support_vehicle_events) *out_support_vehicle_events = g_phys_sim.support_vehicle_events;
}

PERFOPT_API void perfopt_phys_sim_set_sleep_skip(int32_t enabled) {
    __atomic_store_n(&g_phys_sim.sleep_skip_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_phys_sim_get_sleep_skip(void) {
    return __atomic_load_n(&g_phys_sim.sleep_skip_enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_phys_sim_set_fresh_grace_ms(int32_t ms) {
    if (ms < 0) ms = 0;
    if (ms > 5000) ms = 5000;
    __atomic_store_n(&g_phys_sim.fresh_grace_ms, ms, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_phys_sim_get_fresh_grace_ms(void) {
    return __atomic_load_n(&g_phys_sim.fresh_grace_ms, __ATOMIC_ACQUIRE);
}

PERFOPT_API void perfopt_phys_sim_hook_get_stats(
    uint64_t* out_executed,
    uint64_t* out_hz_skipped,
    uint64_t* out_sleeping_skipped,
    uint64_t* out_exempt_forced,
    uint64_t* out_grenade_forced,
    uint64_t* out_fresh_near_forced,
    uint64_t* out_support_events,
    uint64_t* out_support_exempt,
    uintptr_t* out_sim_site,
    uintptr_t* out_supp_site)
{
    if (out_executed) *out_executed = g_phys_sim.executed;
    if (out_hz_skipped) *out_hz_skipped = g_phys_sim.hz_skipped;
    if (out_sleeping_skipped) *out_sleeping_skipped = g_phys_sim.sleeping_skipped;
    if (out_exempt_forced) *out_exempt_forced = g_phys_sim.exempt_forced;
    if (out_grenade_forced) *out_grenade_forced = g_phys_sim.grenade_forced;
    if (out_fresh_near_forced) *out_fresh_near_forced = g_phys_sim.fresh_near_forced;
    if (out_support_events) *out_support_events = g_phys_sim.support_events;
    if (out_support_exempt) *out_support_exempt = g_phys_sim.support_exempt_events;
    if (out_sim_site) *out_sim_site = g_phys_sim.sim_site;
    if (out_supp_site) *out_supp_site = g_phys_sim.supp_base;
}

PERFOPT_API void perfopt_phys_sim_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr) *out_stub_addr = g_phys_sim.installed ? (uintptr_t)g_phys_sim.sim_stub_page : 0u;
    if (out_stub_bytes) *out_stub_bytes = g_phys_sim.installed ? g_phys_sim.sim_stub_bytes : 0u;
}

PERFOPT_API void perfopt_phys_sim_supp_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr) *out_stub_addr = g_phys_sim.support_installed ? (uintptr_t)g_phys_sim.supp_stub_page : 0u;
    if (out_stub_bytes) *out_stub_bytes = g_phys_sim.support_installed ? g_phys_sim.supp_stub_bytes : 0u;
}

PERFOPT_API void perfopt_phys_sim_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_phys_sim.installed && !g_phys_sim.support_installed) return;
    __atomic_store_n(&g_phys_sim.supp_hdr.enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_phys_sim.sim_hdr.enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_phys_sim.in_raid, 0, __ATOMIC_RELEASE);
    perfopt_phys_sim_reset_state();
    if (g_phys_sim.support_installed && g_phys_sim.supp_base != 0u) {
        perfopt_unpatch_bytes_rw(g_phys_sim.supp_base, g_phys_sim.supp_orig10, PHYS_SIM_SUPPORT_PRO_LEN);
    }
    if (g_phys_sim.installed && g_phys_sim.sim_site != 0u) {
        perfopt_unpatch_bytes_rw(g_phys_sim.sim_site, g_phys_sim.sim_orig5, 5u);
    }
    if (g_phys_sim.supp_stub_page != NULL) {
        perfopt_free_executable_page(g_phys_sim.supp_stub_page);
        g_phys_sim.supp_stub_page = NULL;
    }
    if (g_phys_sim.sim_stub_page != NULL) {
        perfopt_free_executable_page(g_phys_sim.sim_stub_page);
        g_phys_sim.sim_stub_page = NULL;
    }
    g_phys_sim.support_installed = 0;
    g_phys_sim.installed = 0;
    g_phys_sim.sim_site = 0u;
    g_phys_sim.supp_base = 0u;
    g_phys_sim.sim_stub_bytes = 0u;
    g_phys_sim.supp_stub_bytes = 0u;
#endif
}

/* Unit-test direct entry helpers (no IL2CPP patching required). */
PERFOPT_API float perfopt_phys_sim_test_step(float step_dt) {
    return phys_sim_dispatch(step_dt);
}

PERFOPT_API void perfopt_phys_sim_test_support_notify_ex(uintptr_t rb_ptr, uintptr_t caller_ret_addr, uint32_t quality_bits) {
    support_rb_track_notify(rb_ptr, caller_ret_addr, quality_bits);
}

PERFOPT_API void perfopt_phys_sim_test_support_notify(uintptr_t rb_ptr, uintptr_t caller_ret_addr) {
    support_rb_track_notify(rb_ptr, caller_ret_addr, 0x3F800000u);
}

PERFOPT_API void perfopt_phys_sim_test_set_grenades(int32_t active) {
    g_phys_sim.active_grenades_override = active ? 1 : 0;
}
