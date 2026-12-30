#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include <immintrin.h>

/* Classifies one bot into FULL / OFFFRUSTUM_MID / OFFFRUSTUM_FAR using visibility, near sphere, 6-plane frustum, combat, and far cutoff. */
static inline uint8_t classify_single(
    float x, float y, float z, float r, uint8_t flag,
    float camX, float camY, float camZ,
    const float* planeNx, const float* planeNy, const float* planeNz, const float* planeDist,
    float nearSq, float farSq)
{
    if ((flag & PERFOPT_FLAG_RENDERER_VISIBLE) != 0) {
        return PERFOPT_TIER_FULL;
    }

    const float dx = x - camX;
    const float dy = y - camY;
    const float dz = z - camZ;
    const float distSq = dx * dx + dy * dy + dz * dz;
    if (distSq <= nearSq) {
        return PERFOPT_TIER_FULL;
    }

    int inFrustum = 1;
    for (int p = 0; p < 6; ++p) {
        const float dot = planeNx[p] * x + planeNy[p] * y + planeNz[p] * z + planeDist[p];
        if (dot < -r) {
            inFrustum = 0;
            break;
        }
    }

    if (inFrustum && (flag & PERFOPT_FLAG_OCCLUDED_CONFIRMED) == 0) {
        return PERFOPT_TIER_FULL;
    }

    if (distSq <= farSq || (flag & PERFOPT_FLAG_IN_COMBAT) != 0) {
        return PERFOPT_TIER_OFFFRUSTUM_MID;
    }
    return PERFOPT_TIER_OFFFRUSTUM_FAR;
}

__declspec(noinline)
PERFOPT_API void perfopt_classify_bots_aos_naive(
    int32_t count,
    const BotInputAoS* bots,
    float camX, float camY, float camZ,
    const float* planeNx, const float* planeNy, const float* planeNz, const float* planeDist,
    float nearSq, float farSq,
    uint8_t* outTier)
{
    for (int32_t i = 0; i < count; ++i) {
        outTier[i] = classify_single(
            bots[i].x, bots[i].y, bots[i].z, bots[i].radius, bots[i].flags,
            camX, camY, camZ, planeNx, planeNy, planeNz, planeDist, nearSq, farSq);
    }
}

__declspec(noinline)
PERFOPT_API void perfopt_classify_bots_soa_autovec(
    int32_t count,
    const float* __restrict px,
    const float* __restrict py,
    const float* __restrict pz,
    const float* __restrict radius,
    const uint8_t* __restrict flags,
    float camX, float camY, float camZ,
    const float* __restrict planeNx,
    const float* __restrict planeNy,
    const float* __restrict planeNz,
    const float* __restrict planeDist,
    float nearSq, float farSq,
    uint8_t* __restrict outTier)
{
    const float* __restrict apx = (const float*)__builtin_assume_aligned(px, 32);
    const float* __restrict apy = (const float*)__builtin_assume_aligned(py, 32);
    const float* __restrict apz = (const float*)__builtin_assume_aligned(pz, 32);
    const float* __restrict ar  = (const float*)__builtin_assume_aligned(radius, 32);

    const float nx0 = planeNx[0], ny0 = planeNy[0], nz0 = planeNz[0], d0 = planeDist[0];
    const float nx1 = planeNx[1], ny1 = planeNy[1], nz1 = planeNz[1], d1 = planeDist[1];
    const float nx2 = planeNx[2], ny2 = planeNy[2], nz2 = planeNz[2], d2 = planeDist[2];
    const float nx3 = planeNx[3], ny3 = planeNy[3], nz3 = planeNz[3], d3 = planeDist[3];
    const float nx4 = planeNx[4], ny4 = planeNy[4], nz4 = planeNz[4], d4 = planeDist[4];
    const float nx5 = planeNx[5], ny5 = planeNy[5], nz5 = planeNz[5], d5 = planeDist[5];

#pragma clang loop vectorize(enable) vectorize_width(8) interleave_count(1)
    for (int32_t i = 0; i < count; ++i) {
        const float x = apx[i];
        const float y = apy[i];
        const float z = apz[i];
        const float negR = -ar[i];
        const uint8_t fl = flags[i];

        const float dx = x - camX;
        const float dy = y - camY;
        const float dz = z - camZ;
        const float distSq = dx * dx + dy * dy + dz * dz;

        const uint8_t in0 = (nx0 * x + ny0 * y + nz0 * z + d0) >= negR;
        const uint8_t in1 = (nx1 * x + ny1 * y + nz1 * z + d1) >= negR;
        const uint8_t in2 = (nx2 * x + ny2 * y + nz2 * z + d2) >= negR;
        const uint8_t in3 = (nx3 * x + ny3 * y + nz3 * z + d3) >= negR;
        const uint8_t in4 = (nx4 * x + ny4 * y + nz4 * z + d4) >= negR;
        const uint8_t in5 = (nx5 * x + ny5 * y + nz5 * z + d5) >= negR;

        const uint8_t inFrustum = (uint8_t)(in0 & in1 & in2 & in3 & in4 & in5);
        const uint8_t isVis = (uint8_t)((fl & PERFOPT_FLAG_RENDERER_VISIBLE) != 0);
        const uint8_t isNear = (uint8_t)(distSq <= nearSq);
        const uint8_t isOccluded = (uint8_t)((fl & PERFOPT_FLAG_OCCLUDED_CONFIRMED) != 0);
        const uint8_t isFull = (uint8_t)(isVis | isNear | (inFrustum & (uint8_t)(!isOccluded)));

        const uint8_t isFar = (uint8_t)((!isFull) & (distSq > farSq) & ((fl & PERFOPT_FLAG_IN_COMBAT) == 0));
        outTier[i] = (uint8_t)(isFull ? PERFOPT_TIER_FULL : (isFar ? PERFOPT_TIER_OFFFRUSTUM_FAR : PERFOPT_TIER_OFFFRUSTUM_MID));
    }
}

/* Hand-vectorized AVX2+FMA3 8-wide SoA classifier matching classify_single semantics. */
__declspec(noinline)
PERFOPT_API void perfopt_classify_bots_avx2(
    int32_t count,
    const float* __restrict px,
    const float* __restrict py,
    const float* __restrict pz,
    const float* __restrict radius,
    const uint8_t* __restrict flags,
    float camX, float camY, float camZ,
    const float* __restrict planeNx,
    const float* __restrict planeNy,
    const float* __restrict planeNz,
    const float* __restrict planeDist,
    float nearSq, float farSq,
    uint8_t* __restrict outTier)
{
    if (count <= 0) return;

    const __m256 vCamX = _mm256_set1_ps(camX);
    const __m256 vCamY = _mm256_set1_ps(camY);
    const __m256 vCamZ = _mm256_set1_ps(camZ);
    const __m256 vNearSq = _mm256_set1_ps(nearSq);
    const __m256 vFarSq  = _mm256_set1_ps(farSq);
    const __m256 vSignBit = _mm256_set1_ps(-0.0f);

    const __m256 pNx0 = _mm256_set1_ps(planeNx[0]), pNy0 = _mm256_set1_ps(planeNy[0]), pNz0 = _mm256_set1_ps(planeNz[0]), pD0 = _mm256_set1_ps(planeDist[0]);
    const __m256 pNx1 = _mm256_set1_ps(planeNx[1]), pNy1 = _mm256_set1_ps(planeNy[1]), pNz1 = _mm256_set1_ps(planeNz[1]), pD1 = _mm256_set1_ps(planeDist[1]);
    const __m256 pNx2 = _mm256_set1_ps(planeNx[2]), pNy2 = _mm256_set1_ps(planeNy[2]), pNz2 = _mm256_set1_ps(planeNz[2]), pD2 = _mm256_set1_ps(planeDist[2]);
    const __m256 pNx3 = _mm256_set1_ps(planeNx[3]), pNy3 = _mm256_set1_ps(planeNy[3]), pNz3 = _mm256_set1_ps(planeNz[3]), pD3 = _mm256_set1_ps(planeDist[3]);
    const __m256 pNx4 = _mm256_set1_ps(planeNx[4]), pNy4 = _mm256_set1_ps(planeNy[4]), pNz4 = _mm256_set1_ps(planeNz[4]), pD4 = _mm256_set1_ps(planeDist[4]);
    const __m256 pNx5 = _mm256_set1_ps(planeNx[5]), pNy5 = _mm256_set1_ps(planeNy[5]), pNz5 = _mm256_set1_ps(planeNz[5]), pD5 = _mm256_set1_ps(planeDist[5]);

    const __m256i vMaskVis      = _mm256_set1_epi32(PERFOPT_FLAG_RENDERER_VISIBLE);
    const __m256i vMaskCombat   = _mm256_set1_epi32(PERFOPT_FLAG_IN_COMBAT);
    const __m256i vMaskOccluded = _mm256_set1_epi32(PERFOPT_FLAG_OCCLUDED_CONFIRMED);
    const __m256i vZero         = _mm256_setzero_si256();
    const __m256i vOne        = _mm256_set1_epi32(PERFOPT_TIER_OFFFRUSTUM_MID);
    const __m256i vTwo        = _mm256_set1_epi32(PERFOPT_TIER_OFFFRUSTUM_FAR);

    int32_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m256 vx = _mm256_loadu_ps(px + i);
        const __m256 vy = _mm256_loadu_ps(py + i);
        const __m256 vz = _mm256_loadu_ps(pz + i);
        const __m256 vr = _mm256_loadu_ps(radius + i);
        const __m256 vNegR = _mm256_xor_ps(vr, vSignBit);

        const __m256 dx = _mm256_sub_ps(vx, vCamX);
        const __m256 dy = _mm256_sub_ps(vy, vCamY);
        const __m256 dz = _mm256_sub_ps(vz, vCamZ);
        __m256 distSq = _mm256_mul_ps(dx, dx);
        distSq = _mm256_fmadd_ps(dy, dy, distSq);
        distSq = _mm256_fmadd_ps(dz, dz, distSq);

        __m256 s0 = _mm256_fmadd_ps(pNx0, vx, pD0);
        s0 = _mm256_fmadd_ps(pNy0, vy, s0);
        s0 = _mm256_fmadd_ps(pNz0, vz, s0);
        __m256 inFrustum = _mm256_cmp_ps(s0, vNegR, _CMP_GE_OQ);

        __m256 s1 = _mm256_fmadd_ps(pNx1, vx, pD1);
        s1 = _mm256_fmadd_ps(pNy1, vy, s1);
        s1 = _mm256_fmadd_ps(pNz1, vz, s1);
        inFrustum = _mm256_and_ps(inFrustum, _mm256_cmp_ps(s1, vNegR, _CMP_GE_OQ));

        __m256 s2 = _mm256_fmadd_ps(pNx2, vx, pD2);
        s2 = _mm256_fmadd_ps(pNy2, vy, s2);
        s2 = _mm256_fmadd_ps(pNz2, vz, s2);
        inFrustum = _mm256_and_ps(inFrustum, _mm256_cmp_ps(s2, vNegR, _CMP_GE_OQ));

        __m256 s3 = _mm256_fmadd_ps(pNx3, vx, pD3);
        s3 = _mm256_fmadd_ps(pNy3, vy, s3);
        s3 = _mm256_fmadd_ps(pNz3, vz, s3);
        inFrustum = _mm256_and_ps(inFrustum, _mm256_cmp_ps(s3, vNegR, _CMP_GE_OQ));

        __m256 s4 = _mm256_fmadd_ps(pNx4, vx, pD4);
        s4 = _mm256_fmadd_ps(pNy4, vy, s4);
        s4 = _mm256_fmadd_ps(pNz4, vz, s4);
        inFrustum = _mm256_and_ps(inFrustum, _mm256_cmp_ps(s4, vNegR, _CMP_GE_OQ));

        __m256 s5 = _mm256_fmadd_ps(pNx5, vx, pD5);
        s5 = _mm256_fmadd_ps(pNy5, vy, s5);
        s5 = _mm256_fmadd_ps(pNz5, vz, s5);
        inFrustum = _mm256_and_ps(inFrustum, _mm256_cmp_ps(s5, vNegR, _CMP_GE_OQ));

        const __m256 isNear = _mm256_cmp_ps(distSq, vNearSq, _CMP_LE_OQ);
        const __m256 isGtFar = _mm256_cmp_ps(distSq, vFarSq, _CMP_GT_OQ);

        const __m128i vFlags8 = _mm_loadl_epi64((const __m128i*)(flags + i));
        const __m256i vFlags32 = _mm256_cvtepu8_epi32(vFlags8);

        const __m256i vVisMask = _mm256_cmpgt_epi32(_mm256_and_si256(vFlags32, vMaskVis), vZero);
        const __m256i vCombatMask = _mm256_cmpgt_epi32(_mm256_and_si256(vFlags32, vMaskCombat), vZero);
        const __m256i vOccMask = _mm256_cmpgt_epi32(_mm256_and_si256(vFlags32, vMaskOccluded), vZero);
        const __m256i vFrustumUnoccluded = _mm256_andnot_si256(vOccMask, _mm256_castps_si256(inFrustum));

        const __m256i vIsFull = _mm256_or_si256(
            _mm256_or_si256(vFrustumUnoccluded, _mm256_castps_si256(isNear)),
            vVisMask);

        const __m256i vIsFar = _mm256_andnot_si256(
            _mm256_or_si256(vIsFull, vCombatMask),
            _mm256_castps_si256(isGtFar));

        const __m256i tierMidOrFar = _mm256_blendv_epi8(vOne, vTwo, vIsFar);
        const __m256i vTier32 = _mm256_andnot_si256(vIsFull, tierMidOrFar);

        const __m256i loHiPerm = _mm256_packus_epi32(vTier32, vTier32);
        const __m128i lo = _mm256_castsi256_si128(loHiPerm);
        const __m128i hi = _mm256_extracti128_si256(loHiPerm, 1);
        const __m128i interleaved = _mm_unpacklo_epi64(lo, hi);
        const __m128i packed8 = _mm_packus_epi16(interleaved, interleaved);
        _mm_storel_epi64((__m128i*)(outTier + i), packed8);
    }

    for (; i < count; ++i) {
        outTier[i] = classify_single(
            px[i], py[i], pz[i], radius[i], flags[i],
            camX, camY, camZ, planeNx, planeNy, planeNz, planeDist, nearSq, farSq);
    }
}

static inline uint8_t classify_single_dual(
    float x, float y, float z, float r, uint8_t flag,
    float camX, float camY, float camZ,
    const float* planeNx, const float* planeNy, const float* planeNz, const float* planeDist,
    int32_t hasOptic,
    const float* opticNx, const float* opticNy, const float* opticNz, const float* opticDist,
    float nearSq, float farSq,
    uint8_t* outVisMask)
{
    int inMain = 1;
    for (int p = 0; p < 6; ++p) {
        if ((planeNx[p] * x + planeNy[p] * y + planeNz[p] * z + planeDist[p]) < -r) {
            inMain = 0;
            break;
        }
    }

    int inOptic = 0;
    if (hasOptic != 0 && opticNx != NULL) {
        inOptic = 1;
        for (int p = 0; p < 6; ++p) {
            if ((opticNx[p] * x + opticNy[p] * y + opticNz[p] * z + opticDist[p]) < -r) {
                inOptic = 0;
                break;
            }
        }
    }

    if (outVisMask != NULL) {
        *outVisMask = (uint8_t)((inMain ? PERFOPT_VIS_IN_MAIN : 0u) | (inOptic ? PERFOPT_VIS_IN_OPTIC : 0u));
    }

    if ((flag & PERFOPT_FLAG_RENDERER_VISIBLE) != 0) {
        return PERFOPT_TIER_FULL;
    }

    const float dx = x - camX;
    const float dy = y - camY;
    const float dz = z - camZ;
    const float distSq = dx * dx + dy * dy + dz * dz;
    if (distSq <= nearSq) {
        return PERFOPT_TIER_FULL;
    }

    if ((inMain || inOptic) && (flag & PERFOPT_FLAG_OCCLUDED_CONFIRMED) == 0) {
        return PERFOPT_TIER_FULL;
    }

    if (distSq <= farSq || (flag & PERFOPT_FLAG_IN_COMBAT) != 0) {
        return PERFOPT_TIER_OFFFRUSTUM_MID;
    }
    return PERFOPT_TIER_OFFFRUSTUM_FAR;
}

/* Dual-frustum AVX2+FMA3 classifier v2: evaluates MainCamera & active PiP OpticCamera bitflags cleanly. */
__declspec(noinline)
PERFOPT_API void perfopt_classify_bots_dual_v2_avx2(
    int32_t count,
    const float* __restrict px,
    const float* __restrict py,
    const float* __restrict pz,
    const float* __restrict radius,
    const uint8_t* __restrict flags,
    float camX, float camY, float camZ,
    const float* __restrict planeNx,
    const float* __restrict planeNy,
    const float* __restrict planeNz,
    const float* __restrict planeDist,
    int32_t hasOptic,
    const float* __restrict opticNx,
    const float* __restrict opticNy,
    const float* __restrict opticNz,
    const float* __restrict opticDist,
    float nearSq, float farSq,
    uint8_t* __restrict outTier,
    uint8_t* __restrict outVisMask)
{
    if (count <= 0) return;
    const int32_t evalOptic = (hasOptic != 0 && opticNx != NULL && opticNy != NULL && opticNz != NULL && opticDist != NULL) ? 1 : 0;
    if (!evalOptic && outVisMask == NULL) {
        perfopt_classify_bots_avx2(
            count, px, py, pz, radius, flags,
            camX, camY, camZ, planeNx, planeNy, planeNz, planeDist,
            nearSq, farSq, outTier);
        return;
    }

    const __m256 vCamX = _mm256_set1_ps(camX);
    const __m256 vCamY = _mm256_set1_ps(camY);
    const __m256 vCamZ = _mm256_set1_ps(camZ);
    const __m256 vNearSq = _mm256_set1_ps(nearSq);
    const __m256 vFarSq  = _mm256_set1_ps(farSq);
    const __m256 vSignBit = _mm256_set1_ps(-0.0f);

    const __m256 pNx0 = _mm256_set1_ps(planeNx[0]), pNy0 = _mm256_set1_ps(planeNy[0]), pNz0 = _mm256_set1_ps(planeNz[0]), pD0 = _mm256_set1_ps(planeDist[0]);
    const __m256 pNx1 = _mm256_set1_ps(planeNx[1]), pNy1 = _mm256_set1_ps(planeNy[1]), pNz1 = _mm256_set1_ps(planeNz[1]), pD1 = _mm256_set1_ps(planeDist[1]);
    const __m256 pNx2 = _mm256_set1_ps(planeNx[2]), pNy2 = _mm256_set1_ps(planeNy[2]), pNz2 = _mm256_set1_ps(planeNz[2]), pD2 = _mm256_set1_ps(planeDist[2]);
    const __m256 pNx3 = _mm256_set1_ps(planeNx[3]), pNy3 = _mm256_set1_ps(planeNy[3]), pNz3 = _mm256_set1_ps(planeNz[3]), pD3 = _mm256_set1_ps(planeDist[3]);
    const __m256 pNx4 = _mm256_set1_ps(planeNx[4]), pNy4 = _mm256_set1_ps(planeNy[4]), pNz4 = _mm256_set1_ps(planeNz[4]), pD4 = _mm256_set1_ps(planeDist[4]);
    const __m256 pNx5 = _mm256_set1_ps(planeNx[5]), pNy5 = _mm256_set1_ps(planeNy[5]), pNz5 = _mm256_set1_ps(planeNz[5]), pD5 = _mm256_set1_ps(planeDist[5]);

    const __m256 oNx0 = evalOptic ? _mm256_set1_ps(opticNx[0]) : _mm256_setzero_ps();
    const __m256 oNy0 = evalOptic ? _mm256_set1_ps(opticNy[0]) : _mm256_setzero_ps();
    const __m256 oNz0 = evalOptic ? _mm256_set1_ps(opticNz[0]) : _mm256_setzero_ps();
    const __m256 oD0  = evalOptic ? _mm256_set1_ps(opticDist[0]) : _mm256_setzero_ps();
    const __m256 oNx1 = evalOptic ? _mm256_set1_ps(opticNx[1]) : _mm256_setzero_ps();
    const __m256 oNy1 = evalOptic ? _mm256_set1_ps(opticNy[1]) : _mm256_setzero_ps();
    const __m256 oNz1 = evalOptic ? _mm256_set1_ps(opticNz[1]) : _mm256_setzero_ps();
    const __m256 oD1  = evalOptic ? _mm256_set1_ps(opticDist[1]) : _mm256_setzero_ps();
    const __m256 oNx2 = evalOptic ? _mm256_set1_ps(opticNx[2]) : _mm256_setzero_ps();
    const __m256 oNy2 = evalOptic ? _mm256_set1_ps(opticNy[2]) : _mm256_setzero_ps();
    const __m256 oNz2 = evalOptic ? _mm256_set1_ps(opticNz[2]) : _mm256_setzero_ps();
    const __m256 oD2  = evalOptic ? _mm256_set1_ps(opticDist[2]) : _mm256_setzero_ps();
    const __m256 oNx3 = evalOptic ? _mm256_set1_ps(opticNx[3]) : _mm256_setzero_ps();
    const __m256 oNy3 = evalOptic ? _mm256_set1_ps(opticNy[3]) : _mm256_setzero_ps();
    const __m256 oNz3 = evalOptic ? _mm256_set1_ps(opticNz[3]) : _mm256_setzero_ps();
    const __m256 oD3  = evalOptic ? _mm256_set1_ps(opticDist[3]) : _mm256_setzero_ps();
    const __m256 oNx4 = evalOptic ? _mm256_set1_ps(opticNx[4]) : _mm256_setzero_ps();
    const __m256 oNy4 = evalOptic ? _mm256_set1_ps(opticNy[4]) : _mm256_setzero_ps();
    const __m256 oNz4 = evalOptic ? _mm256_set1_ps(opticNz[4]) : _mm256_setzero_ps();
    const __m256 oD4  = evalOptic ? _mm256_set1_ps(opticDist[4]) : _mm256_setzero_ps();
    const __m256 oNx5 = evalOptic ? _mm256_set1_ps(opticNx[5]) : _mm256_setzero_ps();
    const __m256 oNy5 = evalOptic ? _mm256_set1_ps(opticNy[5]) : _mm256_setzero_ps();
    const __m256 oNz5 = evalOptic ? _mm256_set1_ps(opticNz[5]) : _mm256_setzero_ps();
    const __m256 oD5  = evalOptic ? _mm256_set1_ps(opticDist[5]) : _mm256_setzero_ps();

    const __m256i vMaskVis      = _mm256_set1_epi32(PERFOPT_FLAG_RENDERER_VISIBLE);
    const __m256i vMaskCombat   = _mm256_set1_epi32(PERFOPT_FLAG_IN_COMBAT);
    const __m256i vMaskOccluded = _mm256_set1_epi32(PERFOPT_FLAG_OCCLUDED_CONFIRMED);
    const __m256i vZero         = _mm256_setzero_si256();
    const __m256i vOne          = _mm256_set1_epi32(PERFOPT_TIER_OFFFRUSTUM_MID);
    const __m256i vTwo          = _mm256_set1_epi32(PERFOPT_TIER_OFFFRUSTUM_FAR);
    const __m256i vBitMain      = _mm256_set1_epi32(PERFOPT_VIS_IN_MAIN);
    const __m256i vBitOptic     = _mm256_set1_epi32(PERFOPT_VIS_IN_OPTIC);

    int32_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m256 vx = _mm256_loadu_ps(px + i);
        const __m256 vy = _mm256_loadu_ps(py + i);
        const __m256 vz = _mm256_loadu_ps(pz + i);
        const __m256 vr = _mm256_loadu_ps(radius + i);
        const __m256 vNegR = _mm256_xor_ps(vr, vSignBit);

        const __m256 dx = _mm256_sub_ps(vx, vCamX);
        const __m256 dy = _mm256_sub_ps(vy, vCamY);
        const __m256 dz = _mm256_sub_ps(vz, vCamZ);
        __m256 distSq = _mm256_mul_ps(dx, dx);
        distSq = _mm256_fmadd_ps(dy, dy, distSq);
        distSq = _mm256_fmadd_ps(dz, dz, distSq);

        __m256 s0 = _mm256_fmadd_ps(pNx0, vx, pD0); s0 = _mm256_fmadd_ps(pNy0, vy, s0); s0 = _mm256_fmadd_ps(pNz0, vz, s0);
        __m256 inMain = _mm256_cmp_ps(s0, vNegR, _CMP_GE_OQ);
        __m256 s1 = _mm256_fmadd_ps(pNx1, vx, pD1); s1 = _mm256_fmadd_ps(pNy1, vy, s1); s1 = _mm256_fmadd_ps(pNz1, vz, s1);
        inMain = _mm256_and_ps(inMain, _mm256_cmp_ps(s1, vNegR, _CMP_GE_OQ));
        __m256 s2 = _mm256_fmadd_ps(pNx2, vx, pD2); s2 = _mm256_fmadd_ps(pNy2, vy, s2); s2 = _mm256_fmadd_ps(pNz2, vz, s2);
        inMain = _mm256_and_ps(inMain, _mm256_cmp_ps(s2, vNegR, _CMP_GE_OQ));
        __m256 s3 = _mm256_fmadd_ps(pNx3, vx, pD3); s3 = _mm256_fmadd_ps(pNy3, vy, s3); s3 = _mm256_fmadd_ps(pNz3, vz, s3);
        inMain = _mm256_and_ps(inMain, _mm256_cmp_ps(s3, vNegR, _CMP_GE_OQ));
        __m256 s4 = _mm256_fmadd_ps(pNx4, vx, pD4); s4 = _mm256_fmadd_ps(pNy4, vy, s4); s4 = _mm256_fmadd_ps(pNz4, vz, s4);
        inMain = _mm256_and_ps(inMain, _mm256_cmp_ps(s4, vNegR, _CMP_GE_OQ));
        __m256 s5 = _mm256_fmadd_ps(pNx5, vx, pD5); s5 = _mm256_fmadd_ps(pNy5, vy, s5); s5 = _mm256_fmadd_ps(pNz5, vz, s5);
        inMain = _mm256_and_ps(inMain, _mm256_cmp_ps(s5, vNegR, _CMP_GE_OQ));

        __m256 inOptic = _mm256_setzero_ps();
        if (evalOptic) {
            __m256 q0 = _mm256_fmadd_ps(oNx0, vx, oD0); q0 = _mm256_fmadd_ps(oNy0, vy, q0); q0 = _mm256_fmadd_ps(oNz0, vz, q0);
            inOptic = _mm256_cmp_ps(q0, vNegR, _CMP_GE_OQ);
            __m256 q1 = _mm256_fmadd_ps(oNx1, vx, oD1); q1 = _mm256_fmadd_ps(oNy1, vy, q1); q1 = _mm256_fmadd_ps(oNz1, vz, q1);
            inOptic = _mm256_and_ps(inOptic, _mm256_cmp_ps(q1, vNegR, _CMP_GE_OQ));
            __m256 q2 = _mm256_fmadd_ps(oNx2, vx, oD2); q2 = _mm256_fmadd_ps(oNy2, vy, q2); q2 = _mm256_fmadd_ps(oNz2, vz, q2);
            inOptic = _mm256_and_ps(inOptic, _mm256_cmp_ps(q2, vNegR, _CMP_GE_OQ));
            __m256 q3 = _mm256_fmadd_ps(oNx3, vx, oD3); q3 = _mm256_fmadd_ps(oNy3, vy, q3); q3 = _mm256_fmadd_ps(oNz3, vz, q3);
            inOptic = _mm256_and_ps(inOptic, _mm256_cmp_ps(q3, vNegR, _CMP_GE_OQ));
            __m256 q4 = _mm256_fmadd_ps(oNx4, vx, oD4); q4 = _mm256_fmadd_ps(oNy4, vy, q4); q4 = _mm256_fmadd_ps(oNz4, vz, q4);
            inOptic = _mm256_and_ps(inOptic, _mm256_cmp_ps(q4, vNegR, _CMP_GE_OQ));
            __m256 q5 = _mm256_fmadd_ps(oNx5, vx, oD5); q5 = _mm256_fmadd_ps(oNy5, vy, q5); q5 = _mm256_fmadd_ps(oNz5, vz, q5);
            inOptic = _mm256_and_ps(inOptic, _mm256_cmp_ps(q5, vNegR, _CMP_GE_OQ));
        }

        if (outVisMask != NULL) {
            const __m256i vVis32 = _mm256_or_si256(
                _mm256_and_si256(_mm256_castps_si256(inMain), vBitMain),
                _mm256_and_si256(_mm256_castps_si256(inOptic), vBitOptic));
            const __m256i vLoHi = _mm256_packus_epi32(vVis32, vVis32);
            const __m128i vLo = _mm256_castsi256_si128(vLoHi);
            const __m128i vHi = _mm256_extracti128_si256(vLoHi, 1);
            const __m128i vInt = _mm_unpacklo_epi64(vLo, vHi);
            const __m128i vPk = _mm_packus_epi16(vInt, vInt);
            _mm_storel_epi64((__m128i*)(outVisMask + i), vPk);
        }

        const __m256 inFrustum = _mm256_or_ps(inMain, inOptic);
        const __m256 isNear = _mm256_cmp_ps(distSq, vNearSq, _CMP_LE_OQ);
        const __m256 isGtFar = _mm256_cmp_ps(distSq, vFarSq, _CMP_GT_OQ);

        const __m128i vFlags8 = _mm_loadl_epi64((const __m128i*)(flags + i));
        const __m256i vFlags32 = _mm256_cvtepu8_epi32(vFlags8);

        const __m256i vVisMask = _mm256_cmpgt_epi32(_mm256_and_si256(vFlags32, vMaskVis), vZero);
        const __m256i vCombatMask = _mm256_cmpgt_epi32(_mm256_and_si256(vFlags32, vMaskCombat), vZero);
        const __m256i vOccMask = _mm256_cmpgt_epi32(_mm256_and_si256(vFlags32, vMaskOccluded), vZero);
        const __m256i vFrustumUnoccluded = _mm256_andnot_si256(vOccMask, _mm256_castps_si256(inFrustum));

        const __m256i vIsFull = _mm256_or_si256(
            _mm256_or_si256(vFrustumUnoccluded, _mm256_castps_si256(isNear)),
            vVisMask);

        const __m256i vIsFar = _mm256_andnot_si256(
            _mm256_or_si256(vIsFull, vCombatMask),
            _mm256_castps_si256(isGtFar));

        const __m256i tierMidOrFar = _mm256_blendv_epi8(vOne, vTwo, vIsFar);
        const __m256i vTier32 = _mm256_andnot_si256(vIsFull, tierMidOrFar);

        const __m256i loHiPerm = _mm256_packus_epi32(vTier32, vTier32);
        const __m128i lo = _mm256_castsi256_si128(loHiPerm);
        const __m128i hi = _mm256_extracti128_si256(loHiPerm, 1);
        const __m128i interleaved = _mm_unpacklo_epi64(lo, hi);
        const __m128i packed8 = _mm_packus_epi16(interleaved, interleaved);
        _mm_storel_epi64((__m128i*)(outTier + i), packed8);
    }

    for (; i < count; ++i) {
        uint8_t vm = 0u;
        outTier[i] = classify_single_dual(
            px[i], py[i], pz[i], radius[i], flags[i],
            camX, camY, camZ, planeNx, planeNy, planeNz, planeDist,
            evalOptic, opticNx, opticNy, opticNz, opticDist,
            nearSq, farSq,
            (outVisMask != NULL) ? &vm : NULL);
        if (outVisMask != NULL) {
            outVisMask[i] = vm;
        }
    }
}

PERFOPT_API void perfopt_classify_bots_dual_avx2(
    int32_t count,
    const float* __restrict px,
    const float* __restrict py,
    const float* __restrict pz,
    const float* __restrict radius,
    const uint8_t* __restrict flags,
    float camX, float camY, float camZ,
    const float* __restrict planeNx,
    const float* __restrict planeNy,
    const float* __restrict planeNz,
    const float* __restrict planeDist,
    int32_t hasOptic,
    const float* __restrict opticNx,
    const float* __restrict opticNy,
    const float* __restrict opticNz,
    const float* __restrict opticDist,
    float nearSq, float farSq,
    uint8_t* __restrict outTier)
{
    perfopt_classify_bots_dual_v2_avx2(
        count, px, py, pz, radius, flags,
        camX, camY, camZ, planeNx, planeNy, planeNz, planeDist,
        hasOptic, opticNx, opticNy, opticNz, opticDist,
        nearSq, farSq, outTier, NULL);
}
