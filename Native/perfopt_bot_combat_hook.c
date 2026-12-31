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
 * 15B + 16D + 3-Gate Barrel Guard: ShootData.CheckFriendlyFire / Shoot / ManualUpdate
 *
 * Patches:
 *   1. ShootData.CheckFriendlyFire(Vector3, Vector3) 15B non-RIP prologue
 *   2. ShootData.Shoot() 10B non-RIP prologue (`perfopt_stub_prologue_tail`)
 *   3. ShootData.ManualUpdate() 13B non-RIP prologue (`perfopt_stub_prologue_void_gate_relay`)
 * ============================================================================ */

static const PerfOptPatchDesc kFfPatchDesc = {
    "BotCombatRayNativeOpt (15B/16D/3-Gate)",
    "ShootData.CheckFriendlyFire(Vector3, Vector3)",
    "15B non-RIP prologue trampoline + 10B Shoot + 13B ManualUpdate barrel guard; 256-slot linecast cache.",
    15u
};

#define FF_CACHE_SLOTS           256u
#define FF_CACHE_MASK            (FF_CACHE_SLOTS - 1u)
#define FF_PROBE_LEN             4u
#define FF_MAX_FROM_DIST_SQ      (0.25f * 0.25f)
#define FF_MAX_TO_DIST_SQ        (0.35f * 0.35f)
#define FF_SHOOT_PROLOGUE_LEN    10u
#define FF_MANUAL_PROLOGUE_LEN   13u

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

typedef uint8_t (*OrigShootFn)(uintptr_t sd, uintptr_t method_info);
typedef void (*FfEndShootFn)(uintptr_t sd, uintptr_t method_info);
typedef void (*FfSyncTransformsFn)(uintptr_t method_info);
typedef void (*FfMouseLookFn)(uintptr_t player_ptr, uint8_t force_orig_ribcage, uintptr_t method_info);
typedef PerfOptVec3* (*FfGetVec3Fn)(PerfOptVec3* out_vec3, uintptr_t inst_ptr, uintptr_t method_info);
typedef uint8_t (*FfLinecastFn)(
    const PerfOptVec3* start,
    const PerfOptVec3* end,
    int32_t layer_mask,
    int32_t query_trigger,
    uintptr_t method_info);

typedef struct FfCacheEntry {
    uintptr_t self;
    uint64_t stamp_us;
    float fx, fy, fz;
    float tx, ty, tz;
    int32_t frame;
    uint8_t result;
    uint8_t valid;
    uint8_t pad[18];
} __attribute__((aligned(64))) FfCacheEntry;

typedef struct FfHookState {
    PerfOptStubHeader hdr;      /* dispatch=ff_dispatch, orig_target=stub_page+0x40 */
    uint64_t hits;
    uint64_t misses;
    uint64_t sync_calls;
    uint64_t mouselook_refreshes;
    uint64_t muzzle_checks;
    uint64_t muzzle_blocks;
    uint64_t ally_sweep_blocks;
    uint64_t shoot_blocks;
    uint64_t midburst_aborts;
    int32_t installed;
    int32_t current_frame;
    int32_t max_age_frames;
    int32_t last_sync_frame;
    int32_t muzzle_guard_ready;
    int32_t last_ml_frame;
    int32_t last_clear_frame;
    uint32_t stub_bytes;
    uintptr_t last_ml_player;
    uintptr_t last_clear_sd;
    uintptr_t target_base;
    uintptr_t sync_fn;
    uintptr_t sync_mi;
    PerfOptFfGuardConfig cfg;
    void* stub_page;
    uint8_t orig_bytes[15];
    uint8_t pad1[1];
} FfHookState;

typedef struct FfAuxHookState {
    PerfOptStubHeader hdr;
    int32_t installed;
    uint32_t stub_bytes;
    uint32_t pro_len;
    uint32_t pad0;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[16];
} FfAuxHookState;

static FfHookState g_ff_hook = {
    .max_age_frames = 2,
    .last_sync_frame = -1,
    .last_ml_frame = -1,
    .last_clear_frame = -1
};

static FfAuxHookState g_ff_shoot_hook = { 0 };
static FfAuxHookState g_ff_manual_hook = { 0 };
static FfCacheEntry g_ff_cache[FF_CACHE_SLOTS];

static const uint8_t kShootPrologue10[FF_SHOOT_PROLOGUE_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x20u, /* mov [rsp+0x20], rbx */
    0x57u,                             /* push rdi */
    0x48u, 0x83u, 0xECu, 0x40u         /* sub rsp, 0x40 */
};

static const uint8_t kManualUpdatePrologue13[FF_MANUAL_PROLOGUE_LEN] = {
    0x40u, 0x53u,                      /* push rbx */
    0x48u, 0x83u, 0xECu, 0x30u,        /* sub rsp, 0x30 */
    0x80u, 0x79u, 0x64u, 0x00u,        /* cmp byte ptr [rcx+0x64], 0 */
    0x48u, 0x8Bu, 0xD9u                /* mov rbx, rcx */
};

PERFOPT_API void perfopt_ff_cache_reset(void) {
    memset(g_ff_cache, 0, sizeof(g_ff_cache));
    g_ff_hook.last_sync_frame = -1;
    g_ff_hook.last_ml_frame = -1;
    g_ff_hook.last_ml_player = 0u;
    g_ff_hook.last_clear_frame = -1;
    g_ff_hook.last_clear_sd = 0u;
}

PERFOPT_API void perfopt_ff_hook_set_sync_fn(uintptr_t sync_fn, uintptr_t sync_mi) {
    __atomic_store_n(&g_ff_hook.sync_mi, sync_mi, __ATOMIC_RELEASE);
    __atomic_store_n(&g_ff_hook.sync_fn, sync_fn, __ATOMIC_RELEASE);
    g_ff_hook.last_sync_frame = -1;
}

PERFOPT_API void perfopt_ff_hook_set_guard_config(const PerfOptFfGuardConfig* cfg) {
    __atomic_store_n(&g_ff_hook.muzzle_guard_ready, 0, __ATOMIC_RELEASE);
    memset(&g_ff_hook.cfg, 0, sizeof(g_ff_hook.cfg));
    if (cfg == NULL
        || cfg->sd_player_off <= 0
        || cfg->player_hands_off <= 0
        || cfg->fc_weapon_root_off <= 0
        || (cfg->firearm_ctrl_klass == 0u && cfg->ai_firearm_ctrl_klass == 0u)
        || cfg->mouselook_fn == 0u
        || cfg->tf_get_pos_fn == 0u)
    {
        return;
    }
    g_ff_hook.cfg = *cfg;
    __atomic_store_n(&g_ff_hook.muzzle_guard_ready, 1, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_ff_hook_set_wall_mask(int32_t wall_los_mask) {
    __atomic_store_n(&g_ff_hook.cfg.wall_los_mask, wall_los_mask, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_ff_hook_set_muzzle_guard(
    int32_t sd_player_off,
    int32_t player_hands_off,
    int32_t fc_weapon_root_off,
    int32_t cached_ptr_off,
    uintptr_t firearm_ctrl_klass,
    uintptr_t ai_firearm_ctrl_klass,
    uintptr_t mouselook_fn,
    uintptr_t mouselook_mi,
    uintptr_t tf_get_pos_fn,
    uintptr_t tf_get_pos_mi,
    uintptr_t fc_get_wdir_fn,
    uintptr_t fc_get_wdir_mi,
    uintptr_t ai_get_wdir_fn,
    uintptr_t ai_get_wdir_mi)
{
    if (sd_player_off <= 0 || player_hands_off <= 0 || fc_weapon_root_off <= 0
        || (firearm_ctrl_klass == 0u && ai_firearm_ctrl_klass == 0u)
        || mouselook_fn == 0u || tf_get_pos_fn == 0u)
    {
        perfopt_ff_hook_set_guard_config(NULL);
        return;
    }
    PerfOptFfGuardConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.sd_player_off = sd_player_off;
    cfg.player_hands_off = player_hands_off;
    cfg.fc_weapon_root_off = fc_weapon_root_off;
    cfg.cached_ptr_off = cached_ptr_off;
    cfg.firearm_ctrl_klass = firearm_ctrl_klass;
    cfg.ai_firearm_ctrl_klass = ai_firearm_ctrl_klass;
    cfg.mouselook_fn = mouselook_fn;
    cfg.mouselook_mi = mouselook_mi;
    cfg.tf_get_pos_fn = tf_get_pos_fn;
    cfg.tf_get_pos_mi = tf_get_pos_mi;
    cfg.fc_get_wdir_fn = fc_get_wdir_fn;
    cfg.fc_get_wdir_mi = fc_get_wdir_mi;
    cfg.ai_get_wdir_fn = ai_get_wdir_fn;
    cfg.ai_get_wdir_mi = ai_get_wdir_mi;
    perfopt_ff_hook_set_guard_config(&cfg);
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

static inline int ff_is_unity_alive(uintptr_t obj_ptr, int32_t cached_ptr_off) {
    if (obj_ptr == 0u) return 0;
    if (cached_ptr_off > 0 && *(const uintptr_t*)(obj_ptr + (uintptr_t)cached_ptr_off) == 0u) {
        return 0;
    }
    return 1;
}

static void ff_ensure_synced(int32_t frame) {
    const uintptr_t sync_fn = __atomic_load_n(&g_ff_hook.sync_fn, __ATOMIC_ACQUIRE);
    if (sync_fn != 0u && g_ff_hook.last_sync_frame != frame) {
        g_ff_hook.last_sync_frame = frame;
        ++g_ff_hook.sync_calls;
        ((FfSyncTransformsFn)sync_fn)(__atomic_load_n(&g_ff_hook.sync_mi, __ATOMIC_RELAXED));
    }
}

static int ff_read_bifacial_pos(PerfOptVec3* out, uintptr_t bf_ptr) {
    if (out == NULL || bf_ptr == 0u || g_ff_hook.cfg.bf_get_pos_fn == 0u) return 0;
    ((FfGetVec3Fn)g_ff_hook.cfg.bf_get_pos_fn)(out, bf_ptr, g_ff_hook.cfg.bf_get_pos_mi);
    return isfinite(out->x) && isfinite(out->y) && isfinite(out->z);
}

static int ff_read_tf_pos(PerfOptVec3* out, uintptr_t tf_ptr) {
    if (out == NULL || g_ff_hook.cfg.tf_get_pos_fn == 0u
        || !ff_is_unity_alive(tf_ptr, g_ff_hook.cfg.cached_ptr_off))
    {
        return 0;
    }
    ((FfGetVec3Fn)g_ff_hook.cfg.tf_get_pos_fn)(out, tf_ptr, g_ff_hook.cfg.tf_get_pos_mi);
    return isfinite(out->x) && isfinite(out->y) && isfinite(out->z);
}

static int ff_resolve_player_and_fc(
    uintptr_t sd,
    uintptr_t* out_player,
    uintptr_t* out_fc,
    int* out_is_ai_fc)
{
    const PerfOptFfGuardConfig* c = &g_ff_hook.cfg;
    if (sd == 0u || c->sd_player_off <= 0 || c->player_hands_off <= 0) return 0;

    const uintptr_t player_ptr = *(const uintptr_t*)(sd + (uintptr_t)c->sd_player_off);
    if (!ff_is_unity_alive(player_ptr, c->cached_ptr_off)) return 0;

    const uintptr_t fc_ptr = *(const uintptr_t*)(player_ptr + (uintptr_t)c->player_hands_off);
    if (fc_ptr == 0u) return 0;

    const uintptr_t fc_klass = *(const uintptr_t*)fc_ptr;
    const int is_ai_fc = (c->ai_firearm_ctrl_klass != 0u && fc_klass == c->ai_firearm_ctrl_klass);
    const int is_base_fc = (c->firearm_ctrl_klass != 0u && fc_klass == c->firearm_ctrl_klass);
    if (!is_ai_fc && !is_base_fc) return 0;

    *out_player = player_ptr;
    *out_fc = fc_ptr;
    *out_is_ai_fc = is_ai_fc;
    return 1;
}

static int ff_read_player_side(uintptr_t player_ptr) {
    const PerfOptFfGuardConfig* c = &g_ff_hook.cfg;
    if (player_ptr == 0u || c->player_profile_off <= 0 || c->profile_info_off <= 0 || c->info_side_off <= 0) {
        return -1;
    }
    const uintptr_t prof = *(const uintptr_t*)(player_ptr + (uintptr_t)c->player_profile_off);
    if (prof == 0u) return -1;
    const uintptr_t info = *(const uintptr_t*)(prof + (uintptr_t)c->profile_info_off);
    if (info == 0u) return -1;
    return *(const int32_t*)(info + (uintptr_t)c->info_side_off);
}

static uintptr_t ff_read_player_group(uintptr_t player_ptr) {
    const PerfOptFfGuardConfig* c = &g_ff_hook.cfg;
    if (player_ptr == 0u || c->player_aidata_off <= 0 || c->aidata_bot_owner_off <= 0 || c->bot_group_off <= 0) {
        return 0u;
    }
    const uintptr_t ai = *(const uintptr_t*)(player_ptr + (uintptr_t)c->player_aidata_off);
    if (ai == 0u) return 0u;
    const uintptr_t owner = *(const uintptr_t*)(ai + (uintptr_t)c->aidata_bot_owner_off);
    if (!ff_is_unity_alive(owner, c->cached_ptr_off)) return 0u;
    return *(const uintptr_t*)(owner + (uintptr_t)c->bot_group_off);
}

static int ff_has_ally_in_ray(
    uintptr_t sd,
    uintptr_t self_player,
    const PerfOptVec3* ray_orig,
    const PerfOptVec3* dir_unit,
    float target_dist,
    int32_t frame)
{
    const PerfOptFfGuardConfig* c = &g_ff_hook.cfg;
    if (sd == 0u || self_player == 0u || ray_orig == NULL || dir_unit == NULL) return 0;
    if (c->sd_gameworld_off <= 0 || c->gw_alive_list_off <= 0
        || c->list_items_off <= 0 || c->list_size_off <= 0
        || c->array_first_off <= 0 || c->player_bones_off <= 0
        || c->pb_body_tf_off <= 0 || c->bf_get_pos_fn == 0u)
    {
        return 0;
    }

    const uintptr_t gw = *(const uintptr_t*)(sd + (uintptr_t)c->sd_gameworld_off);
    if (!ff_is_unity_alive(gw, c->cached_ptr_off)) return 0;

    const uintptr_t alive_list = *(const uintptr_t*)(gw + (uintptr_t)c->gw_alive_list_off);
    if (alive_list == 0u) return 0;

    const int32_t size = *(const int32_t*)(alive_list + (uintptr_t)c->list_size_off);
    const uintptr_t items = *(const uintptr_t*)(alive_list + (uintptr_t)c->list_items_off);
    if (size <= 1 || size > 1024 || items == 0u) return 0;

    const uintptr_t owner = (c->sd_owner_off > 0) ? *(const uintptr_t*)(sd + (uintptr_t)c->sd_owner_off) : 0u;
    const uintptr_t self_group = (owner != 0u && c->bot_group_off > 0)
        ? *(const uintptr_t*)(owner + (uintptr_t)c->bot_group_off)
        : ff_read_player_group(self_player);
    const int self_side = ff_read_player_side(self_player);

    uintptr_t goal_enemy_person = 0u;
    int32_t goal_enemy_id = -1;
    if (owner != 0u && c->bot_memory_off > 0 && c->mem_goal_enemy_off > 0 && c->enemy_person_off > 0) {
        const uintptr_t mem = *(const uintptr_t*)(owner + (uintptr_t)c->bot_memory_off);
        if (mem != 0u) {
            const uintptr_t ge = *(const uintptr_t*)(mem + (uintptr_t)c->mem_goal_enemy_off);
            if (ge != 0u) {
                const uintptr_t person = *(const uintptr_t*)(ge + (uintptr_t)c->enemy_person_off);
                if (person != 0u) {
                    goal_enemy_person = person;
                    if (c->player_id_off > 0 && *(const uintptr_t*)person == *(const uintptr_t*)self_player) {
                        goal_enemy_id = *(const int32_t*)(person + (uintptr_t)c->player_id_off);
                    }
                }
            }
        }
    }

    const float t0 = 0.16f;
    float t1 = target_dist - 0.25f;
    if (t1 < 0.35f) {
        t1 = (target_dist > 0.18f) ? target_dist : 0.35f;
    }
    if (t1 <= t0) return 0;

    const float seg_len = t1 - t0;
    const float ox = ray_orig->x + dir_unit->x * t0;
    const float oy = ray_orig->y + dir_unit->y * t0;
    const float oz = ray_orig->z + dir_unit->z * t0;
    const float dx = dir_unit->x * seg_len;
    const float dy = dir_unit->y * seg_len;
    const float dz = dir_unit->z * seg_len;
    const float a_seg = seg_len * seg_len;
    const float radius_sq = 0.50f * 0.50f;
    const uintptr_t* players = (const uintptr_t*)(items + (uintptr_t)c->array_first_off);
    const int32_t wall_mask = __atomic_load_n(&g_ff_hook.cfg.wall_los_mask, __ATOMIC_RELAXED);

    for (int32_t i = 0; i < size; ++i) {
        const uintptr_t p = players[i];
        if (p == 0u || p == self_player || p == goal_enemy_person) continue;
        if (!ff_is_unity_alive(p, c->cached_ptr_off)) continue;
        if (c->player_is_dead_off > 0 && *(const uint8_t*)(p + (uintptr_t)c->player_is_dead_off) != 0u) continue;
        if (goal_enemy_id >= 0 && c->player_id_off > 0 && *(const int32_t*)(p + (uintptr_t)c->player_id_off) == goal_enemy_id) {
            continue;
        }

        const uintptr_t p_group = ff_read_player_group(p);
        const int same_group = (self_group != 0u && p_group == self_group);
        const int p_side = same_group ? -1 : ff_read_player_side(p);
        const int same_side = (!same_group && self_side >= 0 && p_side == self_side);
        if (!same_group && !same_side) continue;

        const uintptr_t pb = *(const uintptr_t*)(p + (uintptr_t)c->player_bones_off);
        if (!ff_is_unity_alive(pb, c->cached_ptr_off)) continue;
        const uintptr_t body_bf = *(const uintptr_t*)(pb + (uintptr_t)c->pb_body_tf_off);
        PerfOptVec3 foot = { 0.0f, 0.0f, 0.0f };
        if (!ff_read_bifacial_pos(&foot, body_bf)) continue;

        const float ax = foot.x;
        const float ay = foot.y + 0.25f;
        const float az = foot.z;
        float bx = foot.x;
        float by = foot.y + 1.68f;
        float bz = foot.z;
        if (c->pb_head_tf_off > 0) {
            const uintptr_t head_bf = *(const uintptr_t*)(pb + (uintptr_t)c->pb_head_tf_off);
            PerfOptVec3 head = { 0.0f, 0.0f, 0.0f };
            if (ff_read_bifacial_pos(&head, head_bf)) {
                bx = head.x;
                by = head.y + 0.16f;
                bz = head.z;
            }
        }

        const float ux = bx - ax;
        const float uy = by - ay;
        const float uz = bz - az;
        const float c_seg = ux * ux + uy * uy + uz * uz;
        const float mid_x = 0.5f * (ax + bx);
        const float mid_y = 0.5f * (ay + by);
        const float mid_z = 0.5f * (az + bz);
        const float mid_proj = (mid_x - ray_orig->x) * dir_unit->x
            + (mid_y - ray_orig->y) * dir_unit->y
            + (mid_z - ray_orig->z) * dir_unit->z;
        if (mid_proj < -0.50f || mid_proj > (t1 + 0.85f)) continue;

        /* Closest point pair between ray segment P(s) = O + s*D and actual 3D body->head capsule Q(t) = A + t*U. */
        const float rx0 = ox - ax;
        const float ry0 = oy - ay;
        const float rz0 = oz - az;
        const float b_dot = dx * ux + dy * uy + dz * uz;
        const float c_dot = dx * rx0 + dy * ry0 + dz * rz0;
        const float f_dot = ux * rx0 + uy * ry0 + uz * rz0;

        float s_param = 0.0f;
        float t_param = 0.0f;
        if (c_seg <= 1e-6f) {
            t_param = 0.0f;
            s_param = (a_seg > 1e-6f) ? (-c_dot / a_seg) : 0.0f;
            if (s_param < 0.0f) s_param = 0.0f;
            else if (s_param > 1.0f) s_param = 1.0f;
        } else {
            const float denom = a_seg * c_seg - b_dot * b_dot;
            if (denom > 1e-6f) {
                s_param = (b_dot * f_dot - c_seg * c_dot) / denom;
                if (s_param < 0.0f) s_param = 0.0f;
                else if (s_param > 1.0f) s_param = 1.0f;
            }
            t_param = (b_dot * s_param + f_dot) / c_seg;
            if (t_param < 0.0f) {
                t_param = 0.0f;
                s_param = (a_seg > 1e-6f) ? (-c_dot / a_seg) : 0.0f;
                if (s_param < 0.0f) s_param = 0.0f;
                else if (s_param > 1.0f) s_param = 1.0f;
            } else if (t_param > 1.0f) {
                t_param = 1.0f;
                s_param = (a_seg > 1e-6f) ? ((b_dot - c_dot) / a_seg) : 0.0f;
                if (s_param < 0.0f) s_param = 0.0f;
                else if (s_param > 1.0f) s_param = 1.0f;
            }
        }

        const float cx = ox + dx * s_param;
        const float cy = oy + dy * s_param;
        const float cz = oz + dz * s_param;
        const float qx = ax + ux * t_param;
        const float qy = ay + uy * t_param;
        const float qz = az + uz * t_param;
        if (dist3_sq(cx, cy, cz, qx, qy, qz) > radius_sq) continue;

        const float fwd_proj = (qx - ray_orig->x) * dir_unit->x
            + (qy - ray_orig->y) * dir_unit->y
            + (qz - ray_orig->z) * dir_unit->z;
        if (fwd_proj < 0.18f) continue;

        if (c->linecast_fn != 0u && wall_mask != 0 && fwd_proj > 0.35f) {
            ff_ensure_synced(frame);
            const PerfOptVec3 ally_pt = { qx, qy, qz };
            if (((FfLinecastFn)c->linecast_fn)(ray_orig, &ally_pt, wall_mask, 1, c->linecast_mi) != 0u) {
                continue;
            }
        }
        return 1;
    }
    return 0;
}

static float ff_resolve_goal_enemy_dist(uintptr_t sd, uintptr_t self_player, const PerfOptVec3* ray_orig) {
    const PerfOptFfGuardConfig* c = &g_ff_hook.cfg;
    if (sd == 0u || self_player == 0u || ray_orig == NULL
        || c->sd_owner_off <= 0 || c->bot_memory_off <= 0
        || c->mem_goal_enemy_off <= 0 || c->enemy_person_off <= 0
        || c->player_bones_off <= 0 || c->pb_body_tf_off <= 0 || c->bf_get_pos_fn == 0u)
    {
        return 25.0f;
    }
    const uintptr_t owner = *(const uintptr_t*)(sd + (uintptr_t)c->sd_owner_off);
    if (owner == 0u) return 25.0f;
    const uintptr_t mem = *(const uintptr_t*)(owner + (uintptr_t)c->bot_memory_off);
    if (mem == 0u) return 25.0f;
    const uintptr_t ge = *(const uintptr_t*)(mem + (uintptr_t)c->mem_goal_enemy_off);
    if (ge == 0u) return 25.0f;
    const uintptr_t person = *(const uintptr_t*)(ge + (uintptr_t)c->enemy_person_off);
    if (person == 0u || *(const uintptr_t*)person != *(const uintptr_t*)self_player) return 25.0f;
    if (!ff_is_unity_alive(person, c->cached_ptr_off)) return 25.0f;

    const uintptr_t pb = *(const uintptr_t*)(person + (uintptr_t)c->player_bones_off);
    if (!ff_is_unity_alive(pb, c->cached_ptr_off)) return 25.0f;
    PerfOptVec3 foot = { 0.0f, 0.0f, 0.0f };
    if (!ff_read_bifacial_pos(&foot, *(const uintptr_t*)(pb + (uintptr_t)c->pb_body_tf_off))) return 25.0f;

    const float dsq = dist3_sq(ray_orig->x, ray_orig->y, ray_orig->z, foot.x, foot.y + 1.0f, foot.z);
    if (!(dsq > 0.04f && isfinite(dsq))) return 25.0f;
    const float d = sqrtf(dsq);
    return (d > 60.0f) ? 60.0f : d;
}

static int ff_check_live_barrel(
    uintptr_t sd,
    uintptr_t player_ptr,
    uintptr_t fc_ptr,
    int is_ai_fc,
    int32_t frame,
    float explicit_target_dist,
    const PerfOptVec3* known_pb_wr,
    PerfOptVec3* out_pb_wr)
{
    const PerfOptFfGuardConfig* c = &g_ff_hook.cfg;
    if (g_ff_hook.last_ml_player != player_ptr || g_ff_hook.last_ml_frame != frame) {
        ((FfMouseLookFn)c->mouselook_fn)(player_ptr, 0u, c->mouselook_mi);
        ++g_ff_hook.mouselook_refreshes;
        g_ff_hook.last_ml_player = player_ptr;
        g_ff_hook.last_ml_frame = frame;
    }

    PerfOptVec3 pb_wr = { 0.0f, 0.0f, 0.0f };
    int has_pb_wr = 0;
    if (known_pb_wr != NULL) {
        pb_wr = *known_pb_wr;
        has_pb_wr = 1;
    } else if (c->player_bones_off > 0 && c->pb_weapon_root_off > 0) {
        const uintptr_t pb = *(const uintptr_t*)(player_ptr + (uintptr_t)c->player_bones_off);
        if (ff_is_unity_alive(pb, c->cached_ptr_off)) {
            has_pb_wr = ff_read_bifacial_pos(&pb_wr, *(const uintptr_t*)(pb + (uintptr_t)c->pb_weapon_root_off));
        }
    }

    const uintptr_t wr_tf = *(const uintptr_t*)(fc_ptr + (uintptr_t)c->fc_weapon_root_off);
    PerfOptVec3 fc_wr = { 0.0f, 0.0f, 0.0f };
    const int has_fc_wr = ff_read_tf_pos(&fc_wr, wr_tf);
    if (!has_pb_wr && has_fc_wr) {
        pb_wr = fc_wr;
        has_pb_wr = 1;
    }
    if (out_pb_wr != NULL && has_pb_wr) {
        *out_pb_wr = pb_wr;
    }

    PerfOptVec3 muzzle_pos = pb_wr;
    int has_muzzle = 0;
    if (c->fc_fireport_off > 0 && c->bf_get_pos_fn != 0u) {
        const uintptr_t fp = *(const uintptr_t*)(fc_ptr + (uintptr_t)c->fc_fireport_off);
        has_muzzle = ff_read_bifacial_pos(&muzzle_pos, fp);
    }
    if (!has_muzzle && has_fc_wr) {
        muzzle_pos = fc_wr;
        has_muzzle = 1;
    }
    if (!has_pb_wr && !has_muzzle) return 0;

    const uintptr_t wdir_fn = (is_ai_fc && c->ai_get_wdir_fn != 0u) ? c->ai_get_wdir_fn : c->fc_get_wdir_fn;
    const uintptr_t wdir_mi = (is_ai_fc && c->ai_get_wdir_fn != 0u) ? c->ai_get_wdir_mi : c->fc_get_wdir_mi;
    if (wdir_fn == 0u) return 0;

    PerfOptVec3 wdir = { 0.0f, 0.0f, 0.0f };
    ((FfGetVec3Fn)wdir_fn)(&wdir, fc_ptr, wdir_mi);
    const float w_lsq = wdir.x * wdir.x + wdir.y * wdir.y + wdir.z * wdir.z;
    if (!(w_lsq > 0.25f && isfinite(w_lsq))) return 0;

    const float inv_w = 1.0f / sqrtf(w_lsq);
    const PerfOptVec3 wdir_unit = { wdir.x * inv_w, wdir.y * inv_w, wdir.z * inv_w };

    float fwd_shift = (muzzle_pos.x - pb_wr.x) * wdir_unit.x
        + (muzzle_pos.y - pb_wr.y) * wdir_unit.y
        + (muzzle_pos.z - pb_wr.z) * wdir_unit.z;
    if (fwd_shift < 0.0f) fwd_shift = 0.0f;
    else if (fwd_shift > 1.25f) fwd_shift = 1.25f;

    const PerfOptVec3 barrel_start = {
        muzzle_pos.x - wdir_unit.x * fwd_shift,
        muzzle_pos.y - wdir_unit.y * fwd_shift,
        muzzle_pos.z - wdir_unit.z * fwd_shift
    };

    const float check_dist = (explicit_target_dist > 0.0f)
        ? explicit_target_dist
        : ff_resolve_goal_enemy_dist(sd, player_ptr, &barrel_start);

    ++g_ff_hook.muzzle_checks;
    if (ff_has_ally_in_ray(sd, player_ptr, &barrel_start, &wdir_unit, check_dist, frame)) {
        ++g_ff_hook.muzzle_blocks;
        return 1;
    }

    if (explicit_target_dist > 0.5f && g_ff_hook.hdr.orig_target != 0u) {
        const PerfOptVec3 muzzle_to = {
            barrel_start.x + wdir_unit.x * check_dist,
            barrel_start.y + wdir_unit.y * check_dist,
            barrel_start.z + wdir_unit.z * check_dist
        };
        ff_ensure_synced(frame);
        if (((OrigCheckFfFn)g_ff_hook.hdr.orig_target)(sd, &barrel_start, &muzzle_to, 0u) != 0u) {
            ++g_ff_hook.muzzle_blocks;
            return 1;
        }
    }
    return 0;
}

static uint8_t ff_dispatch(
    uintptr_t self,
    const PerfOptVec3* from,
    const PerfOptVec3* to,
    uintptr_t method_info)
{
    OrigCheckFfFn orig = (OrigCheckFfFn)g_ff_hook.hdr.orig_target;
    const int can_cache = (self != 0 && from != NULL && to != NULL);
    const int32_t frame = __atomic_load_n(&g_ff_hook.current_frame, __ATOMIC_RELAXED);
    uint32_t start = 0;
    uint64_t now_us = 0;

    PerfOptVec3 eff_from = { 0.0f, 0.0f, 0.0f };
    if (from != NULL) {
        eff_from = *from;
    }
    const PerfOptVec3* query_from = (from != NULL) ? &eff_from : NULL;

    uintptr_t player_ptr = 0u;
    uintptr_t fc_ptr = 0u;
    int is_ai_fc = 0;
    int is_live_shoot_call = 0;
    PerfOptVec3 ref_wr_pos = { 0.0f, 0.0f, 0.0f };
    int has_ref_wr = 0;

    if (can_cache && __atomic_load_n(&g_ff_hook.muzzle_guard_ready, __ATOMIC_ACQUIRE) != 0) {
        if (ff_resolve_player_and_fc(self, &player_ptr, &fc_ptr, &is_ai_fc)) {
            const PerfOptFfGuardConfig* c = &g_ff_hook.cfg;
            if (c->player_bones_off > 0 && c->pb_weapon_root_off > 0 && c->bf_get_pos_fn != 0u) {
                const uintptr_t pb = *(const uintptr_t*)(player_ptr + (uintptr_t)c->player_bones_off);
                if (ff_is_unity_alive(pb, c->cached_ptr_off)) {
                    has_ref_wr = ff_read_bifacial_pos(&ref_wr_pos, *(const uintptr_t*)(pb + (uintptr_t)c->pb_weapon_root_off));
                }
            }
            if (!has_ref_wr) {
                const uintptr_t wr_tf = *(const uintptr_t*)(fc_ptr + (uintptr_t)c->fc_weapon_root_off);
                has_ref_wr = ff_read_tf_pos(&ref_wr_pos, wr_tf);
            }
            if (has_ref_wr && dist3_sq(from->x, from->y, from->z, ref_wr_pos.x, ref_wr_pos.y, ref_wr_pos.z) <= (0.35f * 0.35f)) {
                is_live_shoot_call = 1;
            }
        }
    }

    if (can_cache) {
        start = perfopt_hash_key_u64((uint64_t)self, FF_CACHE_MASK);
        now_us = perfopt_effective_clock_us(frame);
        const uint64_t ttl_us = (uint64_t)__atomic_load_n(&g_ff_hook.max_age_frames, __ATOMIC_RELAXED) * PERFOPT_FRAME_REF_US;

        for (uint32_t p = 0; p < FF_PROBE_LEN; ++p) {
            const FfCacheEntry* e = &g_ff_cache[(start + p) & FF_CACHE_MASK];
            if (e->valid == 0 || e->self != self) {
                continue;
            }
            /* Never reuse "clear to shoot" (result == 0) across frames; moving teammates can enter the line of fire. */
            if (e->result == 0u && (e->frame != frame || now_us != e->stamp_us)) {
                break;
            }
            if (now_us >= e->stamp_us && (now_us - e->stamp_us) <= ttl_us
                && dist3_sq(query_from->x, query_from->y, query_from->z, e->fx, e->fy, e->fz) <= FF_MAX_FROM_DIST_SQ
                && dist3_sq(to->x, to->y, to->z, e->tx, e->ty, e->tz) <= FF_MAX_TO_DIST_SQ)
            {
                ++g_ff_hook.hits;
                return e->result;
            }
            break;
        }
    }

    uint8_t res = 0u;
    float aim_len = 0.0f;
    if (can_cache && is_live_shoot_call) {
        const float aim_dx = to->x - eff_from.x;
        const float aim_dy = to->y - eff_from.y;
        const float aim_dz = to->z - eff_from.z;
        const float aim_lsq = aim_dx * aim_dx + aim_dy * aim_dy + aim_dz * aim_dz;
        if (aim_lsq > 1e-4f && isfinite(aim_lsq)) {
            aim_len = sqrtf(aim_lsq);
        }

        if (ff_check_live_barrel(self, player_ptr, fc_ptr, is_ai_fc, frame, aim_len, &ref_wr_pos, &eff_from)) {
            res = 1u;
        } else if (aim_len > 0.20f) {
            const float inv_a = 1.0f / aim_len;
            const PerfOptVec3 aim_dir = {
                (to->x - eff_from.x) * inv_a,
                (to->y - eff_from.y) * inv_a,
                (to->z - eff_from.z) * inv_a
            };
            const float eff_dist = sqrtf(dist3_sq(eff_from.x, eff_from.y, eff_from.z, to->x, to->y, to->z));
            if (ff_has_ally_in_ray(self, player_ptr, &eff_from, &aim_dir, eff_dist, frame)) {
                ++g_ff_hook.ally_sweep_blocks;
                res = 1u;
            }
        }
    }

    if (res == 0u) {
        ff_ensure_synced(frame);
        res = orig(self, query_from, to, method_info);
        ++g_ff_hook.misses;
    }

    if (res == 0u && is_live_shoot_call) {
        g_ff_hook.last_clear_sd = self;
        g_ff_hook.last_clear_frame = frame;
    }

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
        dst->fx = eff_from.x; dst->fy = eff_from.y; dst->fz = eff_from.z;
        dst->tx = to->x;       dst->ty = to->y;       dst->tz = to->z;
        dst->frame = frame;
        dst->result = res;
        dst->valid = 1u;
    }

    return res;
}

static uint8_t shoot_dispatch(uintptr_t sd, uintptr_t method_info) {
    OrigShootFn orig = (OrigShootFn)g_ff_shoot_hook.hdr.orig_target;
    if (sd != 0u && __atomic_load_n(&g_ff_hook.muzzle_guard_ready, __ATOMIC_ACQUIRE) != 0) {
        const int32_t frame = __atomic_load_n(&g_ff_hook.current_frame, __ATOMIC_RELAXED);
        if (!(g_ff_hook.last_clear_sd == sd && g_ff_hook.last_clear_frame == frame)) {
            uintptr_t player_ptr = 0u;
            uintptr_t fc_ptr = 0u;
            int is_ai_fc = 0;
            if (ff_resolve_player_and_fc(sd, &player_ptr, &fc_ptr, &is_ai_fc)
                && ff_check_live_barrel(sd, player_ptr, fc_ptr, is_ai_fc, frame, -1.0f, NULL, NULL))
            {
                ++g_ff_hook.shoot_blocks;
                return 0u;
            }
        }
    }
    return orig(sd, method_info);
}

static int32_t manual_upd_should_skip(uintptr_t sd) {
    if (sd == 0u || __atomic_load_n(&g_ff_hook.muzzle_guard_ready, __ATOMIC_ACQUIRE) == 0) {
        return 0;
    }
    const int32_t shooting_off = g_ff_hook.cfg.sd_shooting_off;
    if (shooting_off <= 0 || *(const uint8_t*)(sd + (uintptr_t)shooting_off) == 0u) {
        return 0;
    }
    const int32_t frame = __atomic_load_n(&g_ff_hook.current_frame, __ATOMIC_RELAXED);
    if (g_ff_hook.last_clear_sd == sd && g_ff_hook.last_clear_frame == frame) {
        return 0;
    }

    uintptr_t player_ptr = 0u;
    uintptr_t fc_ptr = 0u;
    int is_ai_fc = 0;
    if (ff_resolve_player_and_fc(sd, &player_ptr, &fc_ptr, &is_ai_fc)
        && ff_check_live_barrel(sd, player_ptr, fc_ptr, is_ai_fc, frame, -1.0f, NULL, NULL))
    {
        ++g_ff_hook.midburst_aborts;
        if (g_ff_hook.cfg.sd_end_shoot_fn != 0u) {
            ((FfEndShootFn)g_ff_hook.cfg.sd_end_shoot_fn)(sd, g_ff_hook.cfg.sd_end_shoot_mi);
        }
        return 1;
    }
    return 0;
}

#ifdef _WIN32
static void ff_aux_uninstall_one(FfAuxHookState* st) {
    if (!st->installed || st->target_base == 0u) return;
    __atomic_store_n(&st->hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(st->target_base, st->orig_bytes, st->pro_len);
    st->installed = 0;
    st->stub_bytes = 0u;
    st->pro_len = 0u;
    st->target_base = 0u;
    st->hdr.orig_target = 0u;
    if (st->stub_page != NULL) {
        perfopt_free_executable_page(st->stub_page);
        st->stub_page = NULL;
    }
}

static int32_t ff_aux_install_one(
    FfAuxHookState* st,
    uintptr_t target_base,
    const uint8_t* expected_pro,
    uint32_t pro_len,
    uintptr_t dispatch_fn,
    int is_void_gate)
{
    if (target_base == 0u || expected_pro == NULL || pro_len < 5u || pro_len > 16u || dispatch_fn == 0u) {
        return 0;
    }
    if (st->installed) {
        if (st->target_base == target_base) {
            return 1;
        }
        ff_aux_uninstall_one(st);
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
    const uint32_t s = is_void_gate
        ? perfopt_stub_copy_and_bind2(
            (uint8_t*)stub_page,
            192u,
            perfopt_stub_prologue_void_gate_relay_start,
            perfopt_stub_prologue_void_gate_relay_end,
            (uint64_t)(uintptr_t)&st->hdr,
            (uint64_t)(uintptr_t)&perfopt_void_gate_static_body)
        : perfopt_stub_copy_and_bind(
            (uint8_t*)stub_page,
            0x40u,
            perfopt_stub_prologue_tail_start,
            perfopt_stub_prologue_tail_end,
            (uint64_t)(uintptr_t)&st->hdr);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        pro_len,
        target_base + pro_len);
    if (s == 0u || tramp_len == 0u) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&st->hdr, 0, sizeof(st->hdr));
    st->hdr.enabled = g_ff_hook.hdr.enabled;
    st->hdr.dispatch_fn = dispatch_fn;
    st->hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);
    st->target_base = target_base;
    st->pro_len = pro_len;
    st->stub_page = stub_page;
    st->stub_bytes = tramp_off + tramp_len;

    if (!perfopt_stub_finalize_rx(stub_page, st->stub_bytes)
        || !perfopt_patch_jmp_prologue(target_base, stub_page, pro_len, st->orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        st->stub_page = NULL;
        st->stub_bytes = 0u;
        st->pro_len = 0u;
        st->hdr.orig_target = 0u;
        return 0;
    }

    st->installed = 1;
    return 1;
}
#endif

PERFOPT_API int32_t perfopt_ff_aux_hooks_install(uintptr_t shoot_base, uintptr_t manual_upd_base) {
#ifndef _WIN32
    (void)shoot_base;
    (void)manual_upd_base;
    return 0;
#else
    if (shoot_base == 0u && manual_upd_base == 0u) {
        return 0;
    }

    int32_t s_ok = 1;
    if (shoot_base != 0u) {
        s_ok = ff_aux_install_one(
            &g_ff_shoot_hook,
            shoot_base,
            kShootPrologue10,
            FF_SHOOT_PROLOGUE_LEN,
            (uintptr_t)&shoot_dispatch,
            0);
    } else if (g_ff_shoot_hook.installed) {
        ff_aux_uninstall_one(&g_ff_shoot_hook);
    }

    int32_t m_ok = 1;
    if (manual_upd_base != 0u) {
        m_ok = ff_aux_install_one(
            &g_ff_manual_hook,
            manual_upd_base,
            kManualUpdatePrologue13,
            FF_MANUAL_PROLOGUE_LEN,
            (uintptr_t)&manual_upd_should_skip,
            1);
    } else if (g_ff_manual_hook.installed) {
        ff_aux_uninstall_one(&g_ff_manual_hook);
    }

    if (!s_ok || !m_ok) {
        ff_aux_uninstall_one(&g_ff_manual_hook);
        ff_aux_uninstall_one(&g_ff_shoot_hook);
        return 0;
    }
    return 1;
#endif
}

PERFOPT_API void perfopt_ff_aux_hooks_uninstall(void) {
#ifdef _WIN32
    ff_aux_uninstall_one(&g_ff_manual_hook);
    ff_aux_uninstall_one(&g_ff_shoot_hook);
#endif
}

PERFOPT_API void perfopt_ff_shoot_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ff_shoot_hook.installed ? (uintptr_t)g_ff_shoot_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ff_shoot_hook.installed ? g_ff_shoot_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_ff_manual_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ff_manual_hook.installed ? (uintptr_t)g_ff_manual_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ff_manual_hook.installed ? g_ff_manual_hook.stub_bytes : 0u;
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
    g_ff_hook.sync_calls = 0;
    g_ff_hook.mouselook_refreshes = 0;
    g_ff_hook.muzzle_checks = 0;
    g_ff_hook.muzzle_blocks = 0;
    g_ff_hook.ally_sweep_blocks = 0;
    g_ff_hook.shoot_blocks = 0;
    g_ff_hook.midburst_aborts = 0;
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
    const int32_t en = enabled ? 1 : 0;
    __atomic_store_n(&g_ff_hook.hdr.enabled, en, __ATOMIC_RELEASE);
    if (g_ff_shoot_hook.installed) __atomic_store_n(&g_ff_shoot_hook.hdr.enabled, en, __ATOMIC_RELEASE);
    if (g_ff_manual_hook.installed) __atomic_store_n(&g_ff_manual_hook.hdr.enabled, en, __ATOMIC_RELEASE);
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

PERFOPT_API void perfopt_ff_hook_get_muzzle_stats(
    uint64_t* out_refreshes,
    uint64_t* out_muzzle_checks,
    uint64_t* out_muzzle_blocks)
{
    if (out_refreshes != NULL) *out_refreshes = g_ff_hook.mouselook_refreshes;
    if (out_muzzle_checks != NULL) *out_muzzle_checks = g_ff_hook.muzzle_checks;
    if (out_muzzle_blocks != NULL) *out_muzzle_blocks = g_ff_hook.muzzle_blocks;
}

PERFOPT_API void perfopt_ff_hook_get_guard_stats(
    uint64_t* out_refreshes,
    uint64_t* out_muzzle_checks,
    uint64_t* out_muzzle_blocks,
    uint64_t* out_ally_sweep_blocks,
    uint64_t* out_shoot_blocks,
    uint64_t* out_midburst_aborts)
{
    if (out_refreshes != NULL) *out_refreshes = g_ff_hook.mouselook_refreshes;
    if (out_muzzle_checks != NULL) *out_muzzle_checks = g_ff_hook.muzzle_checks;
    if (out_muzzle_blocks != NULL) *out_muzzle_blocks = g_ff_hook.muzzle_blocks;
    if (out_ally_sweep_blocks != NULL) *out_ally_sweep_blocks = g_ff_hook.ally_sweep_blocks;
    if (out_shoot_blocks != NULL) *out_shoot_blocks = g_ff_hook.shoot_blocks;
    if (out_midburst_aborts != NULL) *out_midburst_aborts = g_ff_hook.midburst_aborts;
}

PERFOPT_API void perfopt_ff_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_ff_hook.installed ? (uintptr_t)g_ff_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_ff_hook.installed ? g_ff_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_ff_hook_uninstall(void) {
#ifdef _WIN32
    perfopt_ff_aux_hooks_uninstall();
    if (!g_ff_hook.installed || g_ff_hook.target_base == 0) return;
    __atomic_store_n(&g_ff_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_ff_hook.muzzle_guard_ready, 0, __ATOMIC_RELEASE);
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
