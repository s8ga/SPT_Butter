#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include <string.h>

#define OVERLAP_CACHE_SIZE 512u
#define OVERLAP_CACHE_MASK (OVERLAP_CACHE_SIZE - 1u)
#define OVERLAP_PROBE_LEN  8u

/* 64-byte aligned cache slot (512 entries, linear probe 8, aged by microsecond TTL). */
typedef struct OverlapCacheSlot {
    uint64_t key;
    uintptr_t arr_ptr;
    uint64_t stamp_us;
    float x;
    float y;
    float z;
    float half_len;     /* 0.5 * |motion| for swept-sphere calls (0 for point calls) */
    int32_t count;
} __attribute__((aligned(32))) OverlapCacheSlot;

_Static_assert(sizeof(OverlapCacheSlot) == 64u, "OverlapCacheSlot size check");

static OverlapCacheSlot g_overlap_cache[OVERLAP_CACHE_SIZE];

PERFOPT_API void perfopt_overlap_cache_reset(void) {
    memset(g_overlap_cache, 0, sizeof(g_overlap_cache));
}

static OverlapCacheSlot* overlap_cache_find_valid_slot(
    uint64_t key,
    int32_t frame,
    int32_t max_age_frames,
    uintptr_t arr_ptr,
    int32_t count)
{
    if (key == 0 || arr_ptr == 0 || count < 0 || max_age_frames <= 0) {
        return NULL;
    }

    const uint32_t start = perfopt_hash_key_u64(key, OVERLAP_CACHE_MASK);
    OverlapCacheSlot* slot = NULL;
    for (uint32_t p = 0; p < OVERLAP_PROBE_LEN; ++p) {
        OverlapCacheSlot* cand = &g_overlap_cache[(start + p) & OVERLAP_CACHE_MASK];
        if (cand->key == key) {
            slot = cand;
            break;
        }
    }
    if (slot == NULL || slot->arr_ptr != arr_ptr || slot->count != count) {
        return NULL;
    }

    const uint64_t now_us = perfopt_effective_clock_us(frame);
    const uint64_t ttl_us = (uint64_t)max_age_frames * PERFOPT_FRAME_REF_US;
    if (now_us < slot->stamp_us || (now_us - slot->stamp_us) >= ttl_us) {
        return NULL;
    }
    return slot;
}

/* Rejects cached collider arrays if any element pointer or its Unity m_CachedPtr is zero (destroyed). */
static int32_t overlap_cache_validate_colliders(
    OverlapCacheSlot* slot,
    uintptr_t arr_ptr,
    int32_t count,
    int32_t arr_data_offset,
    int32_t cached_ptr_offset)
{
    if (count > 0) {
        const uintptr_t* elems = (const uintptr_t*)(arr_ptr + (uintptr_t)arr_data_offset);
        for (int32_t i = 0; i < count; ++i) {
            const uintptr_t elem = elems[i];
            if (elem == 0 || *(const uintptr_t*)(elem + (uintptr_t)cached_ptr_offset) == 0) {
                slot->key = 0;
                return 0;
            }
        }
    }
    return 1;
}

PERFOPT_API int32_t perfopt_overlap_cache_try_hit(
    uint64_t key,
    float px,
    float py,
    float pz,
    float max_dist_sq,
    int32_t frame,
    int32_t max_age_frames,
    uintptr_t arr_ptr,
    int32_t count,
    int32_t arr_data_offset,
    int32_t cached_ptr_offset)
{
    OverlapCacheSlot* slot = overlap_cache_find_valid_slot(key, frame, max_age_frames, arr_ptr, count);
    if (slot == NULL) {
        return 0;
    }

    const float dx = px - slot->x;
    const float dy = py - slot->y;
    const float dz = pz - slot->z;
    if ((dx * dx + dy * dy + dz * dz) > max_dist_sq) {
        return 0;
    }

    return overlap_cache_validate_colliders(slot, arr_ptr, count, arr_data_offset, cached_ptr_offset);
}

PERFOPT_API int32_t perfopt_overlap_cache_try_hit_swept(
    uint64_t key,
    float mid_x,
    float mid_y,
    float mid_z,
    float half_len,
    float max_dist,
    int32_t frame,
    int32_t max_age_frames,
    uintptr_t arr_ptr,
    int32_t count,
    int32_t arr_data_offset,
    int32_t cached_ptr_offset)
{
    if (half_len < 0.0f || max_dist < 0.0f) {
        return 0;
    }
    OverlapCacheSlot* slot = overlap_cache_find_valid_slot(key, frame, max_age_frames, arr_ptr, count);
    if (slot == NULL) {
        return 0;
    }

    /* Triangle-inequality containment: sphere(M1, r + h1) subset sphere(M0, r + h0 + max_dist) */
    const float extra_r = (half_len > slot->half_len) ? (half_len - slot->half_len) : 0.0f;
    const float slack = max_dist - extra_r;
    if (slack < 0.0f) {
        return 0;
    }

    const float dx = mid_x - slot->x;
    const float dy = mid_y - slot->y;
    const float dz = mid_z - slot->z;
    if ((dx * dx + dy * dy + dz * dz) > (slack * slack)) {
        return 0;
    }

    return overlap_cache_validate_colliders(slot, arr_ptr, count, arr_data_offset, cached_ptr_offset);
}

PERFOPT_API void perfopt_overlap_cache_store_swept(
    uint64_t key,
    float mid_x,
    float mid_y,
    float mid_z,
    float half_len,
    int32_t frame,
    uintptr_t arr_ptr,
    int32_t count)
{
    if (key == 0 || arr_ptr == 0 || count < 0 || half_len < 0.0f) {
        return;
    }

    const uint64_t now_us = perfopt_effective_clock_us(frame);
    const uint32_t start = perfopt_hash_key_u64(key, OVERLAP_CACHE_MASK);
    OverlapCacheSlot* target = NULL;
    OverlapCacheSlot* empty_slot = NULL;
    OverlapCacheSlot* oldest_slot = NULL;

    for (uint32_t p = 0; p < OVERLAP_PROBE_LEN; ++p) {
        OverlapCacheSlot* cand = &g_overlap_cache[(start + p) & OVERLAP_CACHE_MASK];
        if (cand->key == key) {
            target = cand;
            break;
        }
        if (cand->key == 0) {
            if (empty_slot == NULL) empty_slot = cand;
        } else if (oldest_slot == NULL || cand->stamp_us < oldest_slot->stamp_us) {
            oldest_slot = cand;
        }
    }

    if (target == NULL) {
        target = (empty_slot != NULL) ? empty_slot : oldest_slot;
    }

    target->key = key;
    target->arr_ptr = arr_ptr;
    target->stamp_us = now_us;
    target->x = mid_x;
    target->y = mid_y;
    target->z = mid_z;
    target->half_len = half_len;
    target->count = count;
}

PERFOPT_API void perfopt_overlap_cache_store(
    uint64_t key,
    float px,
    float py,
    float pz,
    int32_t frame,
    uintptr_t arr_ptr,
    int32_t count)
{
    perfopt_overlap_cache_store_swept(key, px, py, pz, 0.0f, frame, arr_ptr, count);
}
