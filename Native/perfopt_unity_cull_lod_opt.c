#define PERFOPT_BUILD_DLL
#pragma STDC FP_CONTRACT OFF
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"
#include <immintrin.h>
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Iteration 23 (`23A` + `23B` + `23C`): Stage 4 UnityPlayer.dll Culling & LOD
 *
 * Parallel JobQueue worker hooks:
 *   - 23A: `LODGroupManager::CalculateLODJob` (`+0x12E9340`, 5B prologue)
 *   - 23B: `CullScene::FilterRenderers` (`+0x13F9C10`, 5B prologue)
 *   - 23C: `CullScene::FrustumCull12Planes` (`+0x13F5170`, 6B prologue)
 *
 * Concurrency & safety invariants:
 *   - `.text` JMP is patched ONCE at load time via `perfopt_patch_bytes_atomic`
 *     with `require_atomic = 1`; runtime ON/OFF toggles only `hdr.enabled` via
 *     `__atomic_store_n(..., __ATOMIC_RELEASE)`.
 *   - Each hook holds `[prologue_tail stub]` at stub page offset 0 and
 *     `[orig_trampoline]` at offset 64, finalized once as `PAGE_EXECUTE_READ`.
 *   - Shared telemetry counters increment ONCE per job slice via
 *     `__atomic_fetch_add(..., __ATOMIC_RELAXED)`.
 * ============================================================================ */

#define CULL_LOD_STUB_CAP         64u
#define CULL_LOD_ORIG_OFF         64u
#define CULL_LOD_ORIG_CAP         64u
#define CULL_LOD_ALLOC_PAGE_BYTES 4096u

/* ---------- 23A Constants: LODGroupManager::CalculateLODJob ---------- */
#define LOD_JOB_ANCHOR_LEN        32u
#define LOD_JOB_PROLOGUE_LEN      5u
#define LOD_JOB_RANGE_STRIDE      12u
#define LOD_JOB_GROUP_STRIDE      0x68u
#define LOD_JOB_GROUPS_OFF        0xC0u
#define LOD_JOB_MASKS_OFF         0xC8u
#define LOD_JOB_FADES_OFF         0xD0u
#define LOD_JOB_CAM_X_OFF         0xD8u
#define LOD_JOB_CAM_Y_OFF         0xDCu
#define LOD_JOB_CAM_Z_OFF         0xE0u
#define LOD_JOB_DIST_SCALE_SQ_OFF 0xE4u
#define LOD_JOB_FADE_DT_OFF       0xE8u
#define LOD_JOB_MAX_LOD_OFF       0xECu
#define LOD_JOB_INIT_MASK_OFF     0xEDu

#define LOD_GRP_MIN_DIST_OFF      0x0Cu
#define LOD_GRP_MAX_DIST_OFF      0x10u
#define LOD_GRP_COUNT_OFF         0x14u
#define LOD_GRP_DISTS_OFF         0x18u
#define LOD_GRP_FADE_WIDTHS_OFF   0x38u
#define LOD_GRP_FORCE_MASK_OFF    0x60u
#define LOD_GRP_MAX_LEVELS        8u

#define LOD_FW_SPEEDTREE_BITS     0x80000000u
#define LOD_FW_ANIM_BASE_BITS     0x80000001u
#define LOD_FW_ANIM_MASK_INV      0xFFFFFFFDu
#define LOD_FW_ANIM_CROSS_BIT     0x00000002u

#define LOD_VEC_WIDTH             8u
#define LOD_PREFETCH_VECS         2u

/* ---------- 23B/23C Constants: CullScene ---------- */
#define CULL_FILTER_ANCHOR_LEN    32u
#define CULL_FILTER_PROLOGUE_LEN  5u

#define FRUSTUM_CULL_ANCHOR_LEN   46u
#define FRUSTUM_CULL_PROLOGUE_LEN 6u

#define CULL_CTX_MASK_OFF         0xC0u
#define CULL_CTX_LOD_MGRS_OFF     0x1B8u

#define CULL_ENTRY_STRIDE         24u
#define CULL_ENTRY_RENDERER_OFF   0x00u
#define CULL_ENTRY_LAYER_OFF      0x08u
#define CULL_ENTRY_MGR_IDX_OFF    0x10u
#define CULL_ENTRY_LOD_MASK_OFF   0x12u
#define CULL_ENTRY_FLAGS_OFF      0x13u
#define CULL_ENTRY_PACKED_OFF     0x14u

#define CULL_LOD_MGR_PTR_STRIDE   3u
#define CULL_PACKED_LOD_IDX_MASK  0x0FFFFFFFu
#define CULL_FILTER_KEEP_TOP3_MASK  0x15u
#define CULL_FRUSTUM_KEEP_TOP3_MASK 0x54u
#define CULL_PACKED_TOP3_SHIFT    29u
#define CULL_ENTRY_FLAG_SKIP_BITS 0x06u
#define CULL_LAYER_BIT_MASK       31u
#define CULL_BOUNDS_FLOATS        6u
#define CULL_PREFETCH_AHEAD       16u

#define FRUSTUM_SIGN_BIT_U32      0x80000000u
#define FRUSTUM_ABS_MASK_U32      0x7FFFFFFFu

static const uint8_t kLodJobAnchor32[LOD_JOB_ANCHOR_LEN] = {
    0x4Cu, 0x8Bu, 0xDCu, 0x53u, 0x56u, 0x57u, 0x48u, 0x83u,
    0xECu, 0x50u, 0x8Bu, 0xC2u, 0x48u, 0x8Bu, 0xD9u, 0x4Cu,
    0x8Du, 0x04u, 0x40u, 0x8Bu, 0xC2u, 0x4Au, 0x63u, 0x3Cu,
    0x81u, 0x48u, 0x8Bu, 0xCFu, 0x48u, 0x8Du, 0x14u, 0x40u
};

static const uint8_t kCullFilterAnchor32[CULL_FILTER_ANCHOR_LEN] = {
    0x48u, 0x89u, 0x74u, 0x24u, 0x10u, 0x57u, 0x45u, 0x33u,
    0xDBu, 0x49u, 0x8Bu, 0xF1u, 0x4Du, 0x8Bu, 0xD0u, 0x48u,
    0x8Bu, 0xF9u, 0x4Du, 0x3Bu, 0xC1u, 0x0Fu, 0x83u, 0xB4u,
    0x00u, 0x00u, 0x00u, 0x4Cu, 0x8Bu, 0x4Cu, 0x24u, 0x30u
};

static const uint8_t kFrustumCullAnchor46[FRUSTUM_CULL_ANCHOR_LEN] = {
    0x48u, 0x8Bu, 0xC4u, 0x57u, 0x41u, 0x54u, 0x41u, 0x55u,
    0x41u, 0x57u, 0x48u, 0x81u, 0xECu, 0x48u, 0x01u, 0x00u,
    0x00u, 0x4Cu, 0x8Bu, 0xBCu, 0x24u, 0xA0u, 0x01u, 0x00u,
    0x00u, 0x4Du, 0x8Bu, 0xE0u, 0x4Cu, 0x8Bu, 0x84u, 0x24u,
    0x98u, 0x01u, 0x00u, 0x00u, 0x45u, 0x33u, 0xDBu, 0x0Fu,
    0x29u, 0x78u, 0xB8u, 0x4Cu, 0x8Bu, 0xEAu
};

typedef struct UnityCullLodHookState {
    PerfOptStubHeader hdr;
    uintptr_t site;
    void* stub_page;
    uint32_t stub_bytes;
    uint32_t pro_len;
    int32_t installed;
    uint8_t orig_pro[16];
    uint64_t calls;
    uint64_t items_processed;
    uint64_t items_emitted;
} UnityCullLodHookState;

static UnityCullLodHookState g_lod_calc = { 0 };
static UnityCullLodHookState g_cull_filter = { 0 };
static UnityCullLodHookState g_frustum_cull = { 0 };

/* ---------- IEEE-754 Bit-Exact Helpers ---------- */

static inline int ss_ge(float a, float b) {
    /* Matches `comiss a, b; jae` (CF == 0; returns 0 on unordered/NaN). */
    return _mm_comige_ss(_mm_set_ss(a), _mm_set_ss(b));
}

static inline int ss_gt(float a, float b) {
    /* Matches `comiss a, b; ja` (CF == 0 && ZF == 0; returns 0 on NaN). */
    return _mm_comigt_ss(_mm_set_ss(a), _mm_set_ss(b));
}

static inline int ss_lt_or_nan(float a, float b) {
    /* Matches `comiss a, b; jb` (CF == 1; true when a < b OR unordered/NaN). */
    return _mm_comilt_ss(_mm_set_ss(a), _mm_set_ss(b));
}

static inline float ss_max_zero(float v) {
    /* Matches `xorps xmm2, xmm2; maxss xmm2, xmm1`. */
    return _mm_cvtss_f32(_mm_max_ss(_mm_set_ss(0.0f), _mm_set_ss(v)));
}

static inline float ss_sqrt_exact(float v) {
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v)));
}

static __attribute__((noinline, cold)) void unity_calculate_lod_cold_cull(
    const uint8_t* grp,
    uint32_t lod_count,
    float fade_dt,
    uint8_t* out_mask,
    float* out_fade)
{
    const uint32_t* fws = (const uint32_t*)(grp + LOD_GRP_FADE_WIDTHS_OFF);
    const int anim_cull = (lod_count != 0u && lod_count < LOD_GRP_MAX_LEVELS
        && ((fws[lod_count - 1u] & LOD_FW_ANIM_MASK_INV) == LOD_FW_ANIM_BASE_BITS));
    if (!anim_cull) {
        *out_mask = 0u;
        *out_fade = 0.0f;
        return;
    }

    const uint8_t target = (uint8_t)(1u << lod_count);
    if (ss_ge(0.0f, fade_dt)) {
        *out_mask = target;
        *out_fade = 0.0f;
        return;
    }
    const uint8_t prev = (uint8_t)(target >> 1u);
    const uint8_t both = (uint8_t)(prev | target);
    const uint8_t cur_mask = *out_mask;
    if (cur_mask == prev) {
        *out_mask = both;
        *out_fade = 1.0f;
        return;
    }
    if (cur_mask == both) {
        const float nf = *out_fade - fade_dt;
        *out_fade = nf;
        if (ss_lt_or_nan(0.0f, nf)) {
            return;
        }
    }
    *out_mask = target;
    *out_fade = 0.0f;
}

static __attribute__((noinline, cold)) void unity_calculate_lod_cold_fade(
    const uint8_t* grp,
    float dist,
    const float* dists,
    uint32_t lod,
    float thr,
    uint8_t mask,
    uint32_t fw_bits,
    float fade_dt,
    uint8_t* out_mask,
    float* out_fade)
{
    if (fw_bits == LOD_FW_SPEEDTREE_BITS) {
        float min_dist = 0.0f;
        memcpy(&min_dist, grp + LOD_GRP_MIN_DIST_OFF, sizeof(min_dist));
        const float prev_d = (lod >= 1u) ? dists[lod - 1u] : min_dist;
        *out_mask = mask;
        *out_fade = ss_max_zero(dist - prev_d) / (thr - prev_d);
        return;
    }

    if (ss_ge(0.0f, fade_dt)) {
        *out_mask = mask;
        *out_fade = 0.0f;
        return;
    }
    if ((fw_bits & LOD_FW_ANIM_CROSS_BIT) != 0u) {
        const uint8_t prev = (uint8_t)(mask >> 1u);
        const uint8_t both = (uint8_t)(prev | mask);
        const uint8_t cur_mask = *out_mask;
        if (cur_mask == prev) {
            *out_mask = both;
            *out_fade = 1.0f;
            return;
        }
        if (cur_mask == both) {
            const float nf = *out_fade - fade_dt;
            *out_fade = nf;
            if (ss_lt_or_nan(0.0f, nf)) {
                return;
            }
            *out_mask = mask;
            *out_fade = 0.0f;
            return;
        }
    }
    if (mask < 0x80u) {
        const uint8_t next = (uint8_t)(mask + mask);
        const uint8_t both = (uint8_t)(next | mask);
        const uint8_t cur_mask = *out_mask;
        if (cur_mask == next) {
            *out_mask = both;
            *out_fade = 0.0f;
            return;
        }
        if (cur_mask == both) {
            const float nf = fade_dt + *out_fade;
            *out_fade = nf;
            if (ss_lt_or_nan(nf, 1.0f)) {
                return;
            }
            *out_mask = mask;
            *out_fade = 0.0f;
            return;
        }
    }

    *out_mask = mask;
    *out_fade = 0.0f;
}

static __attribute__((always_inline)) inline void unity_calculate_lod_fast(
    const uint8_t* grp,
    float dist,
    uint32_t max_lod,
    uint8_t init_mask,
    float fade_dt,
    uint8_t* out_mask,
    float* out_fade)
{
    const uint8_t force_mask = grp[LOD_GRP_FORCE_MASK_OFF];
    if (__builtin_expect(force_mask != 0u, 0)) {
        *out_mask = force_mask;
        *out_fade = 0.0f;
        return;
    }

    float max_dist = 0.0f;
    memcpy(&max_dist, grp + LOD_GRP_MAX_DIST_OFF, sizeof(max_dist));
    const uint32_t lod_count = *(const uint32_t*)(grp + LOD_GRP_COUNT_OFF);

    if (ss_ge(dist, max_dist) || max_lod >= lod_count) {
        const uint32_t* fws = (const uint32_t*)(grp + LOD_GRP_FADE_WIDTHS_OFF);
        if (__builtin_expect(
                lod_count != 0u && lod_count < LOD_GRP_MAX_LEVELS
                && ((fws[lod_count - 1u] & LOD_FW_ANIM_MASK_INV) == LOD_FW_ANIM_BASE_BITS),
                0))
        {
            unity_calculate_lod_cold_cull(grp, lod_count, fade_dt, out_mask, out_fade);
            return;
        }
        *out_mask = 0u;
        *out_fade = 0.0f;
        return;
    }

    const float* dists = (const float*)(grp + LOD_GRP_DISTS_OFF);
    uint32_t lod = max_lod;
    uint8_t mask = init_mask;
    float thr = 0.0f;
    int found = 0;
    while (lod < lod_count) {
        thr = dists[lod];
        if (!ss_ge(dist, thr)) {
            found = 1;
            break;
        }
        mask = (uint8_t)(mask + mask);
        ++lod;
    }
    if (!found) {
        *out_mask = 0u;
        *out_fade = 0.0f;
        return;
    }

    const uint32_t fw_bits = *(const uint32_t*)(grp + LOD_GRP_FADE_WIDTHS_OFF + (size_t)lod * 4u);
    if (__builtin_expect(fw_bits != 0u, 0)) {
        float fw = 0.0f;
        memcpy(&fw, &fw_bits, sizeof(fw));
        if (ss_gt(fw, 0.0f)) {
            const float rem_d = thr - dist;
            if (ss_gt(fw, rem_d)) {
                *out_mask = (uint8_t)((uint8_t)(mask + mask) | mask);
                *out_fade = rem_d / fw;
                return;
            }
            *out_mask = mask;
            *out_fade = 0.0f;
            return;
        }
        if (fw_bits == LOD_FW_SPEEDTREE_BITS || (fw_bits & LOD_FW_ANIM_MASK_INV) == LOD_FW_ANIM_BASE_BITS) {
            unity_calculate_lod_cold_fade(grp, dist, dists, lod, thr, mask, fw_bits, fade_dt, out_mask, out_fade);
            return;
        }
    }

    *out_mask = mask;
    *out_fade = 0.0f;
}

/* ============================================================================
 * 23A: LODGroupManager::CalculateLODJob
 * ============================================================================ */

static void lod_calc_job_impl(const uint8_t* job_data, uint32_t job_index) {
    if (job_data == NULL) {
        return;
    }
    const uint8_t* range = job_data + (size_t)job_index * LOD_JOB_RANGE_STRIDE;
    const int32_t start = *(const int32_t*)(range + 0u);
    const int32_t count = *(const int32_t*)(range + 4u);
    if (count <= 0) {
        return;
    }

    const uint8_t* const groups_base = *(const uint8_t* const*)(job_data + LOD_JOB_GROUPS_OFF);
    uint8_t* const out_mask_base = *(uint8_t* const*)(job_data + LOD_JOB_MASKS_OFF);
    float* const out_fade_base = *(float* const*)(job_data + LOD_JOB_FADES_OFF);
    const float cam_x = *(const float*)(job_data + LOD_JOB_CAM_X_OFF);
    const float cam_y = *(const float*)(job_data + LOD_JOB_CAM_Y_OFF);
    const float cam_z = *(const float*)(job_data + LOD_JOB_CAM_Z_OFF);
    const float dist_scale_sq = *(const float*)(job_data + LOD_JOB_DIST_SCALE_SQ_OFF);
    const float fade_dt = *(const float*)(job_data + LOD_JOB_FADE_DT_OFF);
    const uint32_t max_lod = (uint32_t)job_data[LOD_JOB_MAX_LOD_OFF];
    const uint8_t init_mask = job_data[LOD_JOB_INIT_MASK_OFF];

    const uint32_t ustart = (uint32_t)start;
    const uint32_t ucount = (uint32_t)count;
    const uint8_t* g = groups_base + (size_t)ustart * LOD_JOB_GROUP_STRIDE;
    uint8_t* masks = out_mask_base + (size_t)ustart;
    float* fades = out_fade_base + (size_t)ustart;

    const __m256 cam_x_v = _mm256_set1_ps(cam_x);
    const __m256 cam_y_v = _mm256_set1_ps(cam_y);
    const __m256 cam_z_v = _mm256_set1_ps(cam_z);
    const __m256 dscale_v = _mm256_set1_ps(dist_scale_sq);

    uint32_t rem = ucount;
    const uint32_t pre_n = (rem < 16u) ? rem : 16u;
    for (uint32_t p = 0u; p < pre_n; ++p) {
        const uint8_t* grp_p = g + (size_t)p * LOD_JOB_GROUP_STRIDE;
        _mm_prefetch((const char*)(grp_p + 0x00u), _MM_HINT_T0);
        _mm_prefetch((const char*)(grp_p + 0x40u), _MM_HINT_T0);
        _mm_prefetch((const char*)(grp_p + 0x67u), _MM_HINT_T0);
    }

    while (rem >= LOD_VEC_WIDTH) {
        if (rem >= (LOD_PREFETCH_VECS + 1u) * LOD_VEC_WIDTH) {
            const uint8_t* pf = g + (size_t)LOD_PREFETCH_VECS * LOD_VEC_WIDTH * LOD_JOB_GROUP_STRIDE;
            for (uint32_t k = 0u; k < LOD_VEC_WIDTH; ++k) {
                const uint8_t* grp_pf = pf + (size_t)k * LOD_JOB_GROUP_STRIDE;
                _mm_prefetch((const char*)(grp_pf + 0x00u), _MM_HINT_T0);
                _mm_prefetch((const char*)(grp_pf + 0x40u), _MM_HINT_T0);
                _mm_prefetch((const char*)(grp_pf + 0x67u), _MM_HINT_T0);
            }
            _mm_prefetch((const char*)(masks + 32u), _MM_HINT_T0);
            _mm_prefetch((const char*)(fades + 24u), _MM_HINT_T0);
        }

        const __m256 x_v = _mm256_set_ps(
            *(const float*)(g + 7u * LOD_JOB_GROUP_STRIDE + 0u),
            *(const float*)(g + 6u * LOD_JOB_GROUP_STRIDE + 0u),
            *(const float*)(g + 5u * LOD_JOB_GROUP_STRIDE + 0u),
            *(const float*)(g + 4u * LOD_JOB_GROUP_STRIDE + 0u),
            *(const float*)(g + 3u * LOD_JOB_GROUP_STRIDE + 0u),
            *(const float*)(g + 2u * LOD_JOB_GROUP_STRIDE + 0u),
            *(const float*)(g + 1u * LOD_JOB_GROUP_STRIDE + 0u),
            *(const float*)(g + 0u * LOD_JOB_GROUP_STRIDE + 0u));
        const __m256 y_v = _mm256_set_ps(
            *(const float*)(g + 7u * LOD_JOB_GROUP_STRIDE + 4u),
            *(const float*)(g + 6u * LOD_JOB_GROUP_STRIDE + 4u),
            *(const float*)(g + 5u * LOD_JOB_GROUP_STRIDE + 4u),
            *(const float*)(g + 4u * LOD_JOB_GROUP_STRIDE + 4u),
            *(const float*)(g + 3u * LOD_JOB_GROUP_STRIDE + 4u),
            *(const float*)(g + 2u * LOD_JOB_GROUP_STRIDE + 4u),
            *(const float*)(g + 1u * LOD_JOB_GROUP_STRIDE + 4u),
            *(const float*)(g + 0u * LOD_JOB_GROUP_STRIDE + 4u));
        const __m256 z_v = _mm256_set_ps(
            *(const float*)(g + 7u * LOD_JOB_GROUP_STRIDE + 8u),
            *(const float*)(g + 6u * LOD_JOB_GROUP_STRIDE + 8u),
            *(const float*)(g + 5u * LOD_JOB_GROUP_STRIDE + 8u),
            *(const float*)(g + 4u * LOD_JOB_GROUP_STRIDE + 8u),
            *(const float*)(g + 3u * LOD_JOB_GROUP_STRIDE + 8u),
            *(const float*)(g + 2u * LOD_JOB_GROUP_STRIDE + 8u),
            *(const float*)(g + 1u * LOD_JOB_GROUP_STRIDE + 8u),
            *(const float*)(g + 0u * LOD_JOB_GROUP_STRIDE + 8u));

        const __m256 dx = _mm256_sub_ps(x_v, cam_x_v);
        const __m256 dy = _mm256_sub_ps(y_v, cam_y_v);
        const __m256 dz = _mm256_sub_ps(z_v, cam_z_v);
        /* Match scalar order: ((dy*dy + dx*dx) + dz*dz) * dist_scale_sq */
        const __m256 d2 = _mm256_mul_ps(
            _mm256_add_ps(
                _mm256_add_ps(_mm256_mul_ps(dy, dy), _mm256_mul_ps(dx, dx)),
                _mm256_mul_ps(dz, dz)),
            dscale_v);
        __m256 dist8;
        __asm__("vsqrtps %1, %0" : "=x"(dist8) : "x"(d2));

        float dist_arr[LOD_VEC_WIDTH];
        _mm256_storeu_ps(dist_arr, dist8);

        for (uint32_t k = 0; k < LOD_VEC_WIDTH; ++k) {
            unity_calculate_lod_fast(
                g + (size_t)k * LOD_JOB_GROUP_STRIDE,
                dist_arr[k],
                max_lod,
                init_mask,
                fade_dt,
                masks + k,
                fades + k);
        }

        g += (size_t)LOD_VEC_WIDTH * LOD_JOB_GROUP_STRIDE;
        masks += LOD_VEC_WIDTH;
        fades += LOD_VEC_WIDTH;
        rem -= LOD_VEC_WIDTH;
    }

    for (uint32_t k = 0; k < rem; ++k) {
        const float* pos = (const float*)g;
        const float dx = pos[0] - cam_x;
        const float dy = pos[1] - cam_y;
        const float dz = pos[2] - cam_z;
        const float d2 = ((dy * dy + dx * dx) + dz * dz) * dist_scale_sq;
        const float dist = ss_sqrt_exact(d2);
        unity_calculate_lod_fast(g, dist, max_lod, init_mask, fade_dt, masks, fades);
        g += LOD_JOB_GROUP_STRIDE;
        ++masks;
        ++fades;
    }

    __atomic_fetch_add(&g_lod_calc.calls, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_lod_calc.items_processed, (uint64_t)ucount, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_unity_lod_calc_job_avx2_direct(const uint8_t* job_data, uint32_t job_index) {
    lod_calc_job_impl(job_data, job_index);
}

/* ============================================================================
 * 23B: CullScene::FilterRenderers
 * ============================================================================ */

static void cull_filter_impl(
    const uint8_t* cull_ctx,
    const uint8_t* entries,
    uint64_t start,
    uint64_t end,
    UnityCullOutList* out_list)
{
    if (out_list == NULL) {
        return;
    }
    if (start >= end) {
        out_list->count = 0u;
        return;
    }

    const uint32_t culling_mask = *(const uint32_t*)(cull_ctx + CULL_CTX_MASK_OFF);
    const uint8_t* const* const lod_mgrs = *(const uint8_t* const* const*)(cull_ctx + CULL_CTX_LOD_MGRS_OFF);
    uint32_t* const out_buf = out_list->data;
    uint32_t out_cnt = 0u;

    const uint8_t* e = entries + (size_t)start * CULL_ENTRY_STRIDE;
    const uint64_t total = end - start;
    for (uint64_t idx = 0; idx < total; ++idx, e += CULL_ENTRY_STRIDE) {
        if ((idx & 1u) == 0u && idx + 24u < total) {
            _mm_prefetch((const char*)(e + (size_t)24u * CULL_ENTRY_STRIDE), _MM_HINT_T0);
        }
        if (idx + CULL_PREFETCH_AHEAD < total) {
            const uint8_t* e_pf = e + (size_t)CULL_PREFETCH_AHEAD * CULL_ENTRY_STRIDE;
            const uint32_t packed_pf = *(const uint32_t*)(e_pf + CULL_ENTRY_PACKED_OFF);
            const uint32_t lod_pf = packed_pf & CULL_PACKED_LOD_IDX_MASK;
            if (lod_pf != 0u
                && ((CULL_FILTER_KEEP_TOP3_MASK >> (packed_pf >> CULL_PACKED_TOP3_SHIFT)) & 1u) != 0u
                && (e_pf[CULL_ENTRY_FLAGS_OFF] & CULL_ENTRY_FLAG_SKIP_BITS) == 0u
                && ((culling_mask >> (*(const uint32_t*)(e_pf + CULL_ENTRY_LAYER_OFF) & CULL_LAYER_BIT_MASK)) & 1u) != 0u
                && *(const uintptr_t*)(e_pf + CULL_ENTRY_RENDERER_OFF) != 0u)
            {
                const uint16_t mgr_pf = *(const uint16_t*)(e_pf + CULL_ENTRY_MGR_IDX_OFF);
                const uint8_t* masks_pf = lod_mgrs[(size_t)mgr_pf * CULL_LOD_MGR_PTR_STRIDE];
                _mm_prefetch((const char*)(masks_pf + lod_pf), _MM_HINT_T0);
            }
        }

        const uint32_t packed = *(const uint32_t*)(e + CULL_ENTRY_PACKED_OFF);
        if (((CULL_FILTER_KEEP_TOP3_MASK >> (packed >> CULL_PACKED_TOP3_SHIFT)) & 1u) == 0u
            || (e[CULL_ENTRY_FLAGS_OFF] & CULL_ENTRY_FLAG_SKIP_BITS) != 0u)
        {
            continue;
        }
        const uint32_t layer = *(const uint32_t*)(e + CULL_ENTRY_LAYER_OFF);
        if (((culling_mask >> (layer & CULL_LAYER_BIT_MASK)) & 1u) == 0u) {
            continue;
        }
        if (*(const uintptr_t*)(e + CULL_ENTRY_RENDERER_OFF) == 0u) {
            continue;
        }
        const uint32_t lod_idx = packed & CULL_PACKED_LOD_IDX_MASK;
        if (lod_idx != 0u) {
            const uint16_t mgr_idx = *(const uint16_t*)(e + CULL_ENTRY_MGR_IDX_OFF);
            const uint8_t* masks = lod_mgrs[(size_t)mgr_idx * CULL_LOD_MGR_PTR_STRIDE];
            if ((masks[lod_idx] & e[CULL_ENTRY_LOD_MASK_OFF]) == 0u) {
                continue;
            }
        }
        out_buf[out_cnt++] = (uint32_t)(start + idx);
    }

    out_list->count = out_cnt;
    __atomic_fetch_add(&g_cull_filter.calls, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_cull_filter.items_processed, total, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_cull_filter.items_emitted, (uint64_t)out_cnt, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_unity_cull_filter_avx2_direct(
    const uint8_t* cull_ctx,
    const uint8_t* entries,
    uint64_t start,
    uint64_t end,
    UnityCullOutList* out_list)
{
    cull_filter_impl(cull_ctx, entries, start, end, out_list);
}

/* ============================================================================
 * 23C: CullScene::FrustumCull12Planes
 * ============================================================================ */

static void frustum_cull_impl(
    UnityCullOutList* out_list,
    const uint8_t* cull_ctx,
    const uint8_t* const* lod_mgrs,
    const uint8_t* meta_entries,
    const uint8_t* bounds_entries,
    uint64_t start,
    uint64_t end,
    const float* planes12)
{
    if (out_list == NULL) {
        return;
    }
    if (start >= end) {
        out_list->count = 0u;
        return;
    }

    /* Hoist 12 SoA planes (sign-flipped & pre-abs'd) outside the renderer loop. */
    const __m256 sign8 = _mm256_castsi256_ps(_mm256_set1_epi32((int)FRUSTUM_SIGN_BIT_U32));
    const __m256 abs8  = _mm256_castsi256_ps(_mm256_set1_epi32((int)FRUSTUM_ABS_MASK_U32));
    const __m128 sign4 = _mm256_castps256_ps128(sign8);
    const __m128 abs4  = _mm256_castps256_ps128(abs8);

    const __m256 px01 = _mm256_set_m128(_mm_loadu_ps(planes12 + 16u), _mm_loadu_ps(planes12 + 0u));
    const __m256 py01 = _mm256_set_m128(_mm_loadu_ps(planes12 + 20u), _mm_loadu_ps(planes12 + 4u));
    const __m256 pz01 = _mm256_set_m128(_mm_loadu_ps(planes12 + 24u), _mm_loadu_ps(planes12 + 8u));
    const __m256 pd01 = _mm256_set_m128(_mm_loadu_ps(planes12 + 28u), _mm_loadu_ps(planes12 + 12u));

    const __m256 npx01 = _mm256_xor_ps(sign8, px01);
    const __m256 npy01 = _mm256_xor_ps(sign8, py01);
    const __m256 npz01 = _mm256_xor_ps(sign8, pz01);
    const __m256 npd01 = _mm256_xor_ps(sign8, pd01);
    const __m256 apx01 = _mm256_and_ps(abs8, npx01);
    const __m256 apy01 = _mm256_and_ps(abs8, npy01);
    const __m256 apz01 = _mm256_and_ps(abs8, npz01);

    const __m128 npx2 = _mm_xor_ps(sign4, _mm_loadu_ps(planes12 + 32u));
    const __m128 npy2 = _mm_xor_ps(sign4, _mm_loadu_ps(planes12 + 36u));
    const __m128 npz2 = _mm_xor_ps(sign4, _mm_loadu_ps(planes12 + 40u));
    const __m128 npd2 = _mm_xor_ps(sign4, _mm_loadu_ps(planes12 + 44u));
    const __m128 apx2 = _mm_and_ps(abs4, npx2);
    const __m128 apy2 = _mm_and_ps(abs4, npy2);
    const __m128 apz2 = _mm_and_ps(abs4, npz2);

    const uint32_t culling_mask = *(const uint32_t*)(cull_ctx + CULL_CTX_MASK_OFF);
    uint32_t* const out_buf = out_list->data;
    uint32_t out_cnt = 0u;

    const uint8_t* m = meta_entries + (size_t)start * CULL_ENTRY_STRIDE;
    const float* b = (const float*)(bounds_entries + (size_t)start * CULL_ENTRY_STRIDE);
    const uint64_t total = end - start;

    for (uint64_t idx = 0; idx < total; ++idx, m += CULL_ENTRY_STRIDE, b += CULL_BOUNDS_FLOATS) {
        if ((idx & 1u) == 0u && idx + 24u < total) {
            _mm_prefetch((const char*)(m + (size_t)24u * CULL_ENTRY_STRIDE), _MM_HINT_T0);
        }
        if (idx + CULL_PREFETCH_AHEAD < total) {
            const uint8_t* m_pf16 = m + (size_t)CULL_PREFETCH_AHEAD * CULL_ENTRY_STRIDE;
            const uint32_t packed16 = *(const uint32_t*)(m_pf16 + CULL_ENTRY_PACKED_OFF);
            if (((CULL_FRUSTUM_KEEP_TOP3_MASK >> (packed16 >> CULL_PACKED_TOP3_SHIFT)) & 1u) != 0u
                && (m_pf16[CULL_ENTRY_FLAGS_OFF] & CULL_ENTRY_FLAG_SKIP_BITS) == 0u)
            {
                _mm_prefetch((const char*)(b + (size_t)CULL_PREFETCH_AHEAD * CULL_BOUNDS_FLOATS), _MM_HINT_T0);
                const uint32_t lod_pf = packed16 & CULL_PACKED_LOD_IDX_MASK;
                if (lod_pf != 0u
                    && ((culling_mask >> (*(const uint32_t*)(m_pf16 + CULL_ENTRY_LAYER_OFF) & CULL_LAYER_BIT_MASK)) & 1u) != 0u
                    && *(const uintptr_t*)(m_pf16 + CULL_ENTRY_RENDERER_OFF) != 0u)
                {
                    const uint16_t mgr_pf = *(const uint16_t*)(m_pf16 + CULL_ENTRY_MGR_IDX_OFF);
                    const uint8_t* masks_pf = lod_mgrs[(size_t)mgr_pf * CULL_LOD_MGR_PTR_STRIDE];
                    _mm_prefetch((const char*)(masks_pf + lod_pf), _MM_HINT_T0);
                }
            }
        }

        const uint32_t packed = *(const uint32_t*)(m + CULL_ENTRY_PACKED_OFF);
        if (((CULL_FRUSTUM_KEEP_TOP3_MASK >> (packed >> CULL_PACKED_TOP3_SHIFT)) & 1u) == 0u
            || (m[CULL_ENTRY_FLAGS_OFF] & CULL_ENTRY_FLAG_SKIP_BITS) != 0u)
        {
            continue;
        }
        const uint32_t layer = *(const uint32_t*)(m + CULL_ENTRY_LAYER_OFF);
        if (((culling_mask >> (layer & CULL_LAYER_BIT_MASK)) & 1u) == 0u) {
            continue;
        }
        if (*(const uintptr_t*)(m + CULL_ENTRY_RENDERER_OFF) == 0u) {
            continue;
        }
        const uint32_t lod_idx = packed & CULL_PACKED_LOD_IDX_MASK;
        if (lod_idx != 0u) {
            const uint16_t mgr_idx = *(const uint16_t*)(m + CULL_ENTRY_MGR_IDX_OFF);
            const uint8_t* masks = lod_mgrs[(size_t)mgr_idx * CULL_LOD_MGR_PTR_STRIDE];
            if ((masks[lod_idx] & m[CULL_ENTRY_LOD_MASK_OFF]) == 0u) {
                continue;
            }
        }

        /* Planes 0..7 in 256-bit AVX2 (matches exact SSE2 associativity). */
        const __m256 cx8 = _mm256_broadcast_ss(&b[0]);
        const __m256 cy8 = _mm256_broadcast_ss(&b[1]);
        const __m256 cz8 = _mm256_broadcast_ss(&b[2]);
        const __m256 ex8 = _mm256_broadcast_ss(&b[3]);
        const __m256 ey8 = _mm256_broadcast_ss(&b[4]);
        const __m256 ez8 = _mm256_broadcast_ss(&b[5]);

        const __m256 rhs01 = _mm256_add_ps(
            _mm256_add_ps(
                _mm256_add_ps(_mm256_mul_ps(cx8, npx01), _mm256_mul_ps(cy8, npy01)),
                _mm256_mul_ps(cz8, npz01)),
            npd01);
        const __m256 lhs01 = _mm256_add_ps(
            _mm256_add_ps(_mm256_mul_ps(ex8, apx01), _mm256_mul_ps(ey8, apy01)),
            _mm256_mul_ps(ez8, apz01));
        if (_mm256_movemask_ps(_mm256_cmp_ps(lhs01, rhs01, _CMP_LT_OS)) != 0) {
            continue;
        }

        /* Planes 8..11 in 128-bit XMM. */
        const __m128 cx4 = _mm256_castps256_ps128(cx8);
        const __m128 cy4 = _mm256_castps256_ps128(cy8);
        const __m128 cz4 = _mm256_castps256_ps128(cz8);
        const __m128 ex4 = _mm256_castps256_ps128(ex8);
        const __m128 ey4 = _mm256_castps256_ps128(ey8);
        const __m128 ez4 = _mm256_castps256_ps128(ez8);

        const __m128 rhs2 = _mm_add_ps(
            _mm_add_ps(
                _mm_add_ps(_mm_mul_ps(cx4, npx2), _mm_mul_ps(cy4, npy2)),
                _mm_mul_ps(cz4, npz2)),
            npd2);
        const __m128 lhs2 = _mm_add_ps(
            _mm_add_ps(_mm_mul_ps(ex4, apx2), _mm_mul_ps(ey4, apy2)),
            _mm_mul_ps(ez4, apz2));
        if (_mm_movemask_ps(_mm_cmplt_ps(lhs2, rhs2)) != 0) {
            continue;
        }

        out_buf[out_cnt++] = (uint32_t)(start + idx);
    }

    out_list->count = out_cnt;
    __atomic_fetch_add(&g_frustum_cull.calls, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_frustum_cull.items_processed, total, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_frustum_cull.items_emitted, (uint64_t)out_cnt, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_unity_frustum_cull_avx2_direct(
    UnityCullOutList* out_list,
    const uint8_t* cull_ctx,
    const uint8_t* const* lod_mgrs,
    const uint8_t* meta_entries,
    const uint8_t* bounds_entries,
    uint64_t start,
    uint64_t end,
    const float* planes12)
{
    frustum_cull_impl(out_list, cull_ctx, lod_mgrs, meta_entries, bounds_entries, start, end, planes12);
}

/* ============================================================================
 * Shared Install / Data-Gated Toggle / Uninstall Helpers
 * ============================================================================ */

#ifdef _WIN32
static int32_t install_prologue_hook_common(
    UnityCullLodHookState* st,
    uintptr_t scan_base,
    uint32_t scan_size,
    const uint8_t* anchor,
    uint32_t anchor_len,
    uint32_t pro_len,
    uintptr_t dispatch_fn)
{
    if (st == NULL || scan_base == 0 || scan_size < anchor_len || pro_len < 5u || pro_len > sizeof(st->orig_pro)) {
        return 0;
    }
    const uintptr_t site = perfopt_find_unique_bytes((const uint8_t*)scan_base, scan_size, anchor, anchor_len);
    if (site == 0) {
        return 0;
    }

    if (st->installed) {
        if (st->site == site) {
            return 1;
        }
        return 0;
    }

    void* page = perfopt_alloc_near_executable_page(site + 5u);
    if (page == NULL) {
        return 0;
    }

    uint8_t* base = (uint8_t*)page;
    const uint32_t stub_len = perfopt_stub_copy_and_bind(
        base,
        CULL_LOD_STUB_CAP,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&st->hdr);
    if (stub_len == 0u) {
        perfopt_free_executable_page(page);
        return 0;
    }

    const uint32_t orig_len = perfopt_stub_emit_orig_trampoline(
        base + CULL_LOD_ORIG_OFF,
        CULL_LOD_ORIG_CAP,
        (const uint8_t*)site,
        pro_len,
        site + pro_len);
    if (orig_len == 0u || !perfopt_stub_finalize_rx(page, CULL_LOD_ORIG_OFF + orig_len)) {
        perfopt_free_executable_page(page);
        return 0;
    }

    const intptr_t rel_check = (intptr_t)(uintptr_t)page - (intptr_t)(site + 5u);
    if (rel_check < (intptr_t)INT32_MIN || rel_check > (intptr_t)INT32_MAX) {
        perfopt_free_executable_page(page);
        return 0;
    }

    memset(&st->hdr, 0, sizeof(st->hdr));
    st->hdr.enabled = 0;
    st->hdr.dispatch_fn = dispatch_fn;
    st->hdr.orig_target = (uintptr_t)(base + CULL_LOD_ORIG_OFF);

    memcpy(st->orig_pro, (const void*)site, pro_len);

    uint8_t jmp_bytes[16];
    memset(jmp_bytes, PERFOPT_X64_NOP1, pro_len);
    jmp_bytes[0] = 0xE9u;
    const int32_t rel32 = (int32_t)rel_check;
    memcpy(jmp_bytes + 1u, &rel32, sizeof(rel32));

    if (!perfopt_patch_bytes_atomic(site, jmp_bytes, pro_len, 1)) {
        perfopt_free_executable_page(page);
        return 0;
    }

    st->site = site;
    st->stub_page = page;
    st->stub_bytes = CULL_LOD_ORIG_OFF + orig_len;
    st->pro_len = pro_len;
    st->calls = 0;
    st->items_processed = 0;
    st->items_emitted = 0;
    st->installed = 1;
    return 1;
}

static void uninstall_prologue_hook_common(UnityCullLodHookState* st) {
    if (st == NULL || !st->installed) {
        return;
    }
    __atomic_store_n(&st->hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_patch_bytes_atomic(st->site, st->orig_pro, st->pro_len, 1);
    if (st->stub_page != NULL) {
        perfopt_free_executable_page(st->stub_page);
        st->stub_page = NULL;
    }
    st->site = 0;
    st->stub_bytes = 0;
    st->pro_len = 0;
    st->installed = 0;
}
#endif

static void set_enabled_common(UnityCullLodHookState* st, int32_t enabled) {
    if (st == NULL || !st->installed) return;
    __atomic_store_n(&st->hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

static int32_t is_patched_common(const UnityCullLodHookState* st) {
    return (st != NULL && st->installed && __atomic_load_n(&st->hdr.enabled, __ATOMIC_RELAXED) != 0) ? 1 : 0;
}

static void get_stats_common(
    const UnityCullLodHookState* st,
    uint64_t* calls,
    uint64_t* items,
    uint64_t* emitted,
    uintptr_t* site)
{
    if (calls != NULL) *calls = st != NULL ? __atomic_load_n(&st->calls, __ATOMIC_RELAXED) : 0u;
    if (items != NULL) *items = st != NULL ? __atomic_load_n(&st->items_processed, __ATOMIC_RELAXED) : 0u;
    if (emitted != NULL) *emitted = st != NULL ? __atomic_load_n(&st->items_emitted, __ATOMIC_RELAXED) : 0u;
    if (site != NULL) *site = (st != NULL && st->installed) ? st->site : 0u;
}

static void get_cave_common(const UnityCullLodHookState* st, uintptr_t* stub_addr, uint32_t* stub_bytes) {
    if (stub_addr != NULL) *stub_addr = (st != NULL && st->installed) ? (uintptr_t)st->stub_page : 0u;
    if (stub_bytes != NULL) *stub_bytes = (st != NULL && st->installed) ? st->stub_bytes : 0u;
}

/* ---------- Exported 23A API ---------- */
PERFOPT_API int32_t perfopt_unity_lod_calc_job_install(uintptr_t scan_base, uint32_t scan_size) {
#ifdef _WIN32
    return install_prologue_hook_common(
        &g_lod_calc, scan_base, scan_size, kLodJobAnchor32, LOD_JOB_ANCHOR_LEN,
        LOD_JOB_PROLOGUE_LEN, (uintptr_t)&lod_calc_job_impl);
#else
    (void)scan_base; (void)scan_size; return 0;
#endif
}
PERFOPT_API void perfopt_unity_lod_calc_job_set_enabled(int32_t enabled) { set_enabled_common(&g_lod_calc, enabled); }
PERFOPT_API int32_t perfopt_unity_lod_calc_job_is_installed(void) { return g_lod_calc.installed; }
PERFOPT_API int32_t perfopt_unity_lod_calc_job_is_patched(void) { return is_patched_common(&g_lod_calc); }
PERFOPT_API void perfopt_unity_lod_calc_job_get_stats(uint64_t* c, uint64_t* it, uint64_t* em, uintptr_t* s) { get_stats_common(&g_lod_calc, c, it, em, s); }
PERFOPT_API void perfopt_unity_lod_calc_job_get_cave(uintptr_t* a, uint32_t* b) { get_cave_common(&g_lod_calc, a, b); }
PERFOPT_API void perfopt_unity_lod_calc_job_uninstall(void) {
#ifdef _WIN32
    uninstall_prologue_hook_common(&g_lod_calc);
#endif
}

/* ---------- Exported 23B API ---------- */
PERFOPT_API int32_t perfopt_unity_cull_filter_install(uintptr_t scan_base, uint32_t scan_size) {
#ifdef _WIN32
    return install_prologue_hook_common(
        &g_cull_filter, scan_base, scan_size, kCullFilterAnchor32, CULL_FILTER_ANCHOR_LEN,
        CULL_FILTER_PROLOGUE_LEN, (uintptr_t)&cull_filter_impl);
#else
    (void)scan_base; (void)scan_size; return 0;
#endif
}
PERFOPT_API void perfopt_unity_cull_filter_set_enabled(int32_t enabled) { set_enabled_common(&g_cull_filter, enabled); }
PERFOPT_API int32_t perfopt_unity_cull_filter_is_installed(void) { return g_cull_filter.installed; }
PERFOPT_API int32_t perfopt_unity_cull_filter_is_patched(void) { return is_patched_common(&g_cull_filter); }
PERFOPT_API void perfopt_unity_cull_filter_get_stats(uint64_t* c, uint64_t* it, uint64_t* em, uintptr_t* s) { get_stats_common(&g_cull_filter, c, it, em, s); }
PERFOPT_API void perfopt_unity_cull_filter_get_cave(uintptr_t* a, uint32_t* b) { get_cave_common(&g_cull_filter, a, b); }
PERFOPT_API void perfopt_unity_cull_filter_uninstall(void) {
#ifdef _WIN32
    uninstall_prologue_hook_common(&g_cull_filter);
#endif
}

/* ---------- Exported 23C API ---------- */
PERFOPT_API int32_t perfopt_unity_frustum_cull_install(uintptr_t scan_base, uint32_t scan_size) {
#ifdef _WIN32
    return install_prologue_hook_common(
        &g_frustum_cull, scan_base, scan_size, kFrustumCullAnchor46, FRUSTUM_CULL_ANCHOR_LEN,
        FRUSTUM_CULL_PROLOGUE_LEN, (uintptr_t)&frustum_cull_impl);
#else
    (void)scan_base; (void)scan_size; return 0;
#endif
}
PERFOPT_API void perfopt_unity_frustum_cull_set_enabled(int32_t enabled) { set_enabled_common(&g_frustum_cull, enabled); }
PERFOPT_API int32_t perfopt_unity_frustum_cull_is_installed(void) { return g_frustum_cull.installed; }
PERFOPT_API int32_t perfopt_unity_frustum_cull_is_patched(void) { return is_patched_common(&g_frustum_cull); }
PERFOPT_API void perfopt_unity_frustum_cull_get_stats(uint64_t* c, uint64_t* it, uint64_t* em, uintptr_t* s) { get_stats_common(&g_frustum_cull, c, it, em, s); }
PERFOPT_API void perfopt_unity_frustum_cull_get_cave(uintptr_t* a, uint32_t* b) { get_cave_common(&g_frustum_cull, a, b); }
PERFOPT_API void perfopt_unity_frustum_cull_uninstall(void) {
#ifdef _WIN32
    uninstall_prologue_hook_common(&g_frustum_cull);
#endif
}
