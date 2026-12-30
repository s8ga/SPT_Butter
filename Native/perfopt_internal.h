#pragma once
#include <stdint.h>

/* Fibonacci/golden-ratio 64-bit multiplicative hash multiplier used by native cache tables. */
#define PERFOPT_CACHE_HASH_MULT 0x9E3779B97F4A7C15ULL
/* Canonical UnityEngine.Object.m_CachedPtr offset on IL2CPP x64 (verified dynamically by Il2CppLookup). */
#define PERFOPT_UNITY_CACHED_PTR_OFFSET 0x10u

/* Per-bot classification flags published by the central AI late-tick slot table. */
#define BOT_LATE_FLAG_OCCLUDED         (1u << 0)
#define BOT_LATE_FLAG_COMBAT           (1u << 1)
#define BOT_LATE_FLAG_DIST_GT_8M       (1u << 2)
#define BOT_LATE_FLAG_AI               (1u << 3)
#define BOT_LATE_FLAG_DIST_GE_15M      (1u << 4)
#define BOT_LATE_FLAG_DIST_GE_30M      (1u << 5)
#define BOT_LATE_FLAG_IN_OPTIC         (1u << 6)
#define BOT_LATE_FLAG_SUBPIXEL_FAR_VIS (1u << 7)

/* Reference frame duration (160 FPS = 6250 us) mapping legacy frame counts to wall-clock microseconds. */
#define PERFOPT_FRAME_REF_US           6250ULL
#define PERFOPT_CLOCK_ORIGIN_US        6250000ULL

uint32_t perfopt_clock_is_active(void);
uint64_t perfopt_effective_clock_us(int32_t local_frame);
uint32_t perfopt_effective_dt_us(void);

extern uint32_t g_perfopt_shadow_thresh;
int perfopt_shadow_should_sample_slow(void);
void perfopt_shadow_record_ray(int bool_mismatch, float err_mm);
void perfopt_shadow_record_overlap(int mismatch);

static inline int perfopt_shadow_should_sample(void) {
    if (__builtin_expect(__atomic_load_n(&g_perfopt_shadow_thresh, __ATOMIC_RELAXED) == 0u, 1)) {
        return 0;
    }
    return perfopt_shadow_should_sample_slow();
}

static inline uint32_t perfopt_ptr_phase_us(uintptr_t key, uint32_t period_us) {
    if (key == 0u || period_us <= 1u) {
        return 0u;
    }
    const uint64_t h = ((uint64_t)key ^ ((uint64_t)key >> 17)) * PERFOPT_CACHE_HASH_MULT;
    return (uint32_t)((h >> 32) % (uint64_t)period_us);
}

/* Algebraically exact frame-rate-independent periodic gate with pointer-hash phase staggering. */
static inline int perfopt_wall_hz_should_run(
    uint64_t now_us,
    uint32_t dt_us,
    uintptr_t phase_key,
    uint32_t period_us)
{
    if (period_us == 0u || dt_us >= period_us) {
        return 1;
    }
    const uint32_t phi = perfopt_ptr_phase_us(phase_key, period_us);
    return (((now_us + (uint64_t)phi) % (uint64_t)period_us) < (uint64_t)dt_us) ? 1 : 0;
}

static inline uint32_t perfopt_hash_key_u64(uint64_t key, uint32_t mask) {
    return (uint32_t)(((key ^ (key >> 17)) * PERFOPT_CACHE_HASH_MULT) >> 48) & mask;
}

#ifdef _WIN32
void* perfopt_alloc_near_executable_page(uintptr_t anchor);
int perfopt_detect_this_reg_from_prologue(const uint8_t* fn_base, uint32_t max_scan);
#endif

int32_t perfopt_bot_late_is_ai_player(uintptr_t player_ptr);
uint8_t perfopt_bot_late_lookup_flags(uintptr_t player_ptr);
uint32_t perfopt_bot_late_get_frame(void);
int32_t perfopt_bot_late_get_bounded_combat(void);
void perfopt_arms_sync_reset_local_overlap(void);
int32_t perfopt_unity_anim_filter_is_active_on_frame(uint32_t frame);
int32_t perfopt_unity_anim_filter_can_freeze_visible_ik(uintptr_t player_ptr, uint32_t frame);

/* Iteration 24 (24C/24D/24E) read-only .S in-place patch templates */
extern const uint8_t perfopt_patch_unity_entity_id_check_start[];
extern const uint8_t perfopt_patch_unity_entity_id_check_end[];

extern const uint8_t perfopt_patch_unity_transform_dirty_start[];
extern const uint8_t perfopt_patch_unity_transform_dirty_shift_rip[];
extern const uint8_t perfopt_patch_unity_transform_dirty_call1[];
extern const uint8_t perfopt_patch_unity_transform_dirty_call2[];
extern const uint8_t perfopt_patch_unity_transform_dirty_end[];

extern const uint8_t perfopt_patch_unity_playable_create_fd_start[];
extern const uint8_t perfopt_patch_unity_playable_create_fd_end[];
