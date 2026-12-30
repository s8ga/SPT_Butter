#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include <string.h>

#define RAYCAST_CACHE_MASK (PERFOPT_RAYCAST_CACHE_SLOTS - 1u)
#define RAYCAST_PROBE_LEN  8u

/* 64-byte aligned raycast cache slot (linear probe 8, aged by frame delta, max PERFOPT_RAYCAST_HIT_MAX_BYTES payload). */
typedef struct RaycastCacheSlot {
    uint64_t key;
    uint64_t stamp_us;
    float ox;
    float oy;
    float oz;
    float dx;
    float dy;
    float dz;
    float total_dist;
    int32_t mask;
    int32_t result_code;
    int32_t payload_bytes;
    uint8_t valid;
    uint8_t pad[3];
    uint8_t payload[PERFOPT_RAYCAST_HIT_MAX_BYTES];
} __attribute__((aligned(64))) RaycastCacheSlot;

static RaycastCacheSlot g_raycast_cache[PERFOPT_RAYCAST_CACHE_SLOTS];

PERFOPT_API void perfopt_raycast_cache_reset(void) {
    memset(g_raycast_cache, 0, sizeof(g_raycast_cache));
}

PERFOPT_API int32_t perfopt_raycast_cache_try_hit(
    uint64_t key,
    float ox, float oy, float oz,
    float dx, float dy, float dz,
    float total_dist,
    int32_t mask_or_flags,
    float max_orig_dist_sq,
    float max_dir_dist_sq,
    int32_t current_frame,
    int32_t max_age_frames,
    int32_t* out_result_code,
    void* out_payload,
    int32_t payload_bytes)
{
    if (key == 0 || out_result_code == NULL || max_age_frames <= 0
        || payload_bytes < 0 || payload_bytes > PERFOPT_RAYCAST_HIT_MAX_BYTES) {
        return 0;
    }

    const uint64_t now_us = perfopt_effective_clock_us(current_frame);
    const uint64_t ttl_us = (uint64_t)max_age_frames * PERFOPT_FRAME_REF_US;
    const uint32_t start = perfopt_hash_key_u64(key, RAYCAST_CACHE_MASK);
    for (uint32_t p = 0; p < RAYCAST_PROBE_LEN; ++p) {
        const RaycastCacheSlot* cand = &g_raycast_cache[(start + p) & RAYCAST_CACHE_MASK];
        if (!cand->valid || cand->key != key) {
            continue;
        }
        if (now_us < cand->stamp_us || (now_us - cand->stamp_us) > ttl_us) {
            return 0;
        }
        if (cand->mask != mask_or_flags || cand->payload_bytes != payload_bytes) {
            return 0;
        }
        const float dist_diff = total_dist - cand->total_dist;
        if (dist_diff < -1e-3f || dist_diff > 1e-3f) {
            return 0;
        }
        const float odx = ox - cand->ox;
        const float ody = oy - cand->oy;
        const float odz = oz - cand->oz;
        if ((odx * odx + ody * ody + odz * odz) > max_orig_dist_sq) {
            return 0;
        }
        const float ddx = dx - cand->dx;
        const float ddy = dy - cand->dy;
        const float ddz = dz - cand->dz;
        if ((ddx * ddx + ddy * ddy + ddz * ddz) > max_dir_dist_sq) {
            return 0;
        }

        *out_result_code = cand->result_code;
        if (out_payload != NULL && payload_bytes > 0) {
            memcpy(out_payload, cand->payload, (size_t)payload_bytes);
        }
        return 1;
    }

    return 0;
}

PERFOPT_API void perfopt_raycast_cache_store(
    uint64_t key,
    float ox, float oy, float oz,
    float dx, float dy, float dz,
    float total_dist,
    int32_t mask_or_flags,
    int32_t current_frame,
    int32_t result_code,
    const void* payload,
    int32_t payload_bytes)
{
    if (key == 0 || payload_bytes < 0) {
        return;
    }
    int32_t store_bytes = (payload == NULL) ? 0 : payload_bytes;
    if (store_bytes > PERFOPT_RAYCAST_HIT_MAX_BYTES) {
        store_bytes = PERFOPT_RAYCAST_HIT_MAX_BYTES;
    }

    const uint64_t now_us = perfopt_effective_clock_us(current_frame);
    const uint32_t start = perfopt_hash_key_u64(key, RAYCAST_CACHE_MASK);
    RaycastCacheSlot* target = NULL;
    RaycastCacheSlot* empty_slot = NULL;
    RaycastCacheSlot* oldest_slot = NULL;

    for (uint32_t p = 0; p < RAYCAST_PROBE_LEN; ++p) {
        RaycastCacheSlot* cand = &g_raycast_cache[(start + p) & RAYCAST_CACHE_MASK];
        if (cand->valid && cand->key == key) {
            target = cand;
            break;
        }
        if (!cand->valid) {
            if (empty_slot == NULL) empty_slot = cand;
        } else if (oldest_slot == NULL || cand->stamp_us < oldest_slot->stamp_us) {
            oldest_slot = cand;
        }
    }

    if (target == NULL) {
        target = (empty_slot != NULL) ? empty_slot : oldest_slot;
    }

    target->key = key;
    target->stamp_us = now_us;
    target->ox = ox;
    target->oy = oy;
    target->oz = oz;
    target->dx = dx;
    target->dy = dy;
    target->dz = dz;
    target->total_dist = total_dist;
    target->mask = mask_or_flags;
    target->result_code = result_code;
    target->payload_bytes = store_bytes;
    target->valid = 1;
    if (store_bytes > 0) {
        memcpy(target->payload, payload, (size_t)store_bytes);
    }
}
