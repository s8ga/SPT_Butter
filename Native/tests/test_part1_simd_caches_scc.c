#include "tests/bench_common.h"

/* ============================================================================
 * Part 1: AVX2 Bot SIMD parity & microbenchmark + OverlapCache + RaycastCache + SCC/BotRay/Overlap/GroundRay hooks
 * ============================================================================ */

int perfopt_run_part1_simd_caches_scc(void) {
    const float pNx[6] = { 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    const float pNy[6] = { 0.0f, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f };
    const float pNz[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, -1.0f };
    const float pD[6]  = { 30.0f, 30.0f, 20.0f, 20.0f, 50.0f, 0.5f };

    const float camX = 1.5f, camY = 1.7f, camZ = -10.0f;
    const float nearSq = 12.0f * 12.0f;
    const float farSq  = 28.0f * 28.0f;

    float* px = (float*)_aligned_malloc(260 * sizeof(float), 32);
    float* py = (float*)_aligned_malloc(260 * sizeof(float), 32);
    float* pz = (float*)_aligned_malloc(260 * sizeof(float), 32);
    float* pr = (float*)_aligned_malloc(260 * sizeof(float), 32);
    uint8_t* flags = (uint8_t*)_aligned_malloc(260, 32);
    BotInputAoS* aos = (BotInputAoS*)_aligned_malloc(260 * sizeof(BotInputAoS), 32);
    uint8_t* tAos = (uint8_t*)_aligned_malloc(260, 32);
    uint8_t* tAuto = (uint8_t*)_aligned_malloc(260, 32);
    uint8_t* tAvx = (uint8_t*)_aligned_malloc(260, 32);

    uint32_t seed = 0x12345678u;
    int mismatches = 0;

    for (int n = 0; n <= 257; ++n) {
        for (int i = 0; i < n; ++i) {
            px[i] = randf(&seed, -60.0f, 60.0f);
            py[i] = randf(&seed, -25.0f, 25.0f);
            pz[i] = randf(&seed, -20.0f, 90.0f);
            pr[i] = 2.2f;
            flags[i] = (uint8_t)(xorshift32(&seed) & 0x7u);
            aos[i].x = px[i]; aos[i].y = py[i]; aos[i].z = pz[i]; aos[i].radius = pr[i]; aos[i].flags = flags[i];
        }
        memset(tAos, 0xCC, 260);
        memset(tAuto, 0xDD, 260);
        memset(tAvx, 0xEE, 260);

        perfopt_classify_bots_aos_naive(n, aos, camX, camY, camZ, pNx, pNy, pNz, pD, nearSq, farSq, tAos);
        perfopt_classify_bots_soa_autovec(n, px, py, pz, pr, flags, camX, camY, camZ, pNx, pNy, pNz, pD, nearSq, farSq, tAuto);
        perfopt_classify_bots_avx2(n, px, py, pz, pr, flags, camX, camY, camZ, pNx, pNy, pNz, pD, nearSq, farSq, tAvx);

        for (int i = 0; i < n; ++i) {
            if (tAos[i] != tAuto[i] || tAos[i] != tAvx[i]) {
                ++mismatches;
                if (mismatches <= 10) {
                    printf("MISMATCH n=%d i=%d aos=%u autovec=%u avx2=%u\n", n, i, tAos[i], tAuto[i], tAvx[i]);
                }
            }
        }
    }

    // Microbenchmark N=64 over 500,000 iterations
    const int N = 64, ITERS = 500000;
    LARGE_INTEGER freq, t0, t1, t2, t3;
    QueryPerformanceFrequency(&freq);

    QueryPerformanceCounter(&t0);
    for (int it = 0; it < ITERS; ++it) {
        perfopt_classify_bots_aos_naive(N, aos, camX, camY, camZ, pNx, pNy, pNz, pD, nearSq, farSq, tAos);
    }
    QueryPerformanceCounter(&t1);
    for (int it = 0; it < ITERS; ++it) {
        perfopt_classify_bots_soa_autovec(N, px, py, pz, pr, flags, camX, camY, camZ, pNx, pNy, pNz, pD, nearSq, farSq, tAuto);
    }
    QueryPerformanceCounter(&t2);
    for (int it = 0; it < ITERS; ++it) {
        perfopt_classify_bots_avx2(N, px, py, pz, pr, flags, camX, camY, camZ, pNx, pNy, pNz, pD, nearSq, farSq, tAvx);
    }
    QueryPerformanceCounter(&t3);

    double nsAos  = ((double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)freq.QuadPart) / ITERS;
    double nsAuto = ((double)(t2.QuadPart - t1.QuadPart) * 1e9 / (double)freq.QuadPart) / ITERS;
    double nsAvx  = ((double)(t3.QuadPart - t2.QuadPart) * 1e9 / (double)freq.QuadPart) / ITERS;

    printf("VERIFY_MISMATCHES=%d\n", mismatches);
    printf("BENCH_N64_NS_PER_CALL: aos=%.2f autovec=%.2f avx2=%.2f (speedup=%.2fx)\n",
           nsAos, nsAuto, nsAvx, nsAos / (nsAvx > 0.01 ? nsAvx : 0.01));

    /* Dual-frustum AVX2 verification (MainCamera union active PiP OpticCamera) */
    {
        /* Optic looking strictly at x in [38, 42], y in [-2, 2], z in [20, 120] while MainCamera only covers |x|<=30 */
        const float oNx[6] = { 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        const float oNy[6] = { 0.0f, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f };
        const float oNz[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, -1.0f };
        const float oD[6]  = { -38.0f, 42.0f, 2.0f, 2.0f, -20.0f, 120.0f };
        int dual_mm = 0;

        for (int n = 1; n <= 65; n += 16) {
            for (int i = 0; i < n; ++i) {
                px[i] = randf(&seed, -60.0f, 60.0f);
                py[i] = randf(&seed, -25.0f, 25.0f);
                pz[i] = randf(&seed, -20.0f, 130.0f);
                pr[i] = 2.2f;
                flags[i] = (uint8_t)(xorshift32(&seed) & 0x7u);
            }
            /* Place bot[0] >50m outside MainCamera frustum (x=40, y=0, z=60) but inside OpticCamera! */
            px[0] = 40.0f; py[0] = 0.0f; pz[0] = 60.0f; pr[0] = 2.2f; flags[0] = 0u;
            perfopt_classify_bots_avx2(n, px, py, pz, pr, flags, camX, camY, camZ, pNx, pNy, pNz, pD, nearSq, farSq, tAos);
            perfopt_classify_bots_dual_avx2(n, px, py, pz, pr, flags, camX, camY, camZ, pNx, pNy, pNz, pD, 1, oNx, oNy, oNz, oD, nearSq, farSq, tAvx);
            if (tAos[0] == PERFOPT_TIER_FULL || tAvx[0] != PERFOPT_TIER_FULL) {
                printf("DUAL_FRUSTUM_FAIL: optic bot should promote to TierFull (single=%u dual=%u)\n", tAos[0], tAvx[0]);
                dual_mm++;
            }
            /* Occluded confirmed inside OpticCamera still demotes */
            flags[0] = PERFOPT_FLAG_OCCLUDED_CONFIRMED;
            perfopt_classify_bots_dual_avx2(n, px, py, pz, pr, flags, camX, camY, camZ, pNx, pNy, pNz, pD, 1, oNx, oNy, oNz, oD, nearSq, farSq, tAuto);
            if (tAuto[0] == PERFOPT_TIER_FULL) {
                printf("DUAL_FRUSTUM_FAIL: occluded optic bot should demote (got=%u)\n", tAuto[0]);
                dual_mm++;
            }
        }
        printf("DUAL_FRUSTUM_MISMATCHES=%d\n", dual_mm);
        mismatches += dual_mm;
    }

    // Overlap cache unit tests (including native m_CachedPtr liveness invalidation)
    int cache_fails = 0;
    {
        typedef struct FakeCollider {
            uint64_t pad0;
            uint64_t pad1;
            uintptr_t cached_ptr;
        } FakeCollider;
        typedef struct FakeIl2CppArray {
            uint64_t hdr0;
            uint64_t hdr1;
            uint64_t hdr2;
            uint64_t hdr3;
            uintptr_t items[4];
        } FakeIl2CppArray;

        FakeCollider col0 = { 0, 0, (uintptr_t)0x11112222ULL };
        FakeCollider col1 = { 0, 0, (uintptr_t)0x33334444ULL };
        FakeIl2CppArray arr = { 0, 0, 0, 4, { (uintptr_t)&col0, (uintptr_t)&col1, 0, 0 } };
        const int32_t arrDataOff = 0x20;
        const int32_t cachedPtrOff = 0x10;
        const uint64_t k = 0xABCD123456780001ULL;
        const float maxDistSq = 0.12f * 0.12f;

        perfopt_overlap_cache_reset();
        perfopt_overlap_cache_store(k, 10.0f, 2.0f, 30.0f, 100, (uintptr_t)&arr, 2);

        if (perfopt_overlap_cache_try_hit(k, 10.05f, 2.00f, 30.05f, maxDistSq, 103, 6, (uintptr_t)&arr, 2, arrDataOff, cachedPtrOff) != 1) {
            printf("OVERLAP_TEST_FAIL: expected HIT within bounds\n");
            cache_fails++;
        }
        if (perfopt_overlap_cache_try_hit(k, 10.20f, 2.00f, 30.00f, maxDistSq, 103, 6, (uintptr_t)&arr, 2, arrDataOff, cachedPtrOff) != 0) {
            printf("OVERLAP_TEST_FAIL: expected MISS on distance exceeded\n");
            cache_fails++;
        }
        if (perfopt_overlap_cache_try_hit(k, 10.00f, 2.00f, 30.00f, maxDistSq, 106, 6, (uintptr_t)&arr, 2, arrDataOff, cachedPtrOff) != 0) {
            printf("OVERLAP_TEST_FAIL: expected MISS on age >= max_age_frames\n");
            cache_fails++;
        }
        // Destroy col1 -> m_CachedPtr becomes 0 -> must MISS and invalidate slot
        col1.cached_ptr = 0;
        if (perfopt_overlap_cache_try_hit(k, 10.00f, 2.00f, 30.00f, maxDistSq, 102, 6, (uintptr_t)&arr, 2, arrDataOff, cachedPtrOff) != 0) {
            printf("OVERLAP_TEST_FAIL: expected MISS when cached collider destroyed\n");
            cache_fails++;
        }
        // Restore col1 pointer: slot must remain invalidated until re-stored
        col1.cached_ptr = (uintptr_t)0x33334444ULL;
        if (perfopt_overlap_cache_try_hit(k, 10.00f, 2.00f, 30.00f, maxDistSq, 102, 6, (uintptr_t)&arr, 2, arrDataOff, cachedPtrOff) != 0) {
            printf("OVERLAP_TEST_FAIL: expected slot to stay invalidated\n");
            cache_fails++;
        }
        perfopt_overlap_cache_store(k, 10.0f, 2.0f, 30.0f, 200, (uintptr_t)&arr, 2);
        perfopt_overlap_cache_reset();
        if (perfopt_overlap_cache_try_hit(k, 10.0f, 2.0f, 30.0f, maxDistSq, 201, 6, (uintptr_t)&arr, 2, arrDataOff, cachedPtrOff) != 0) {
            printf("OVERLAP_TEST_FAIL: expected MISS after reset\n");
            cache_fails++;
        }
        printf("OVERLAP_CACHE_TEST_FAILS=%d\n", cache_fails);
    }

    int ray_fails = 0;
    {
        uint8_t hitIn[44];
        uint8_t hitOut[44];
        for (int i = 0; i < 44; ++i) hitIn[i] = (uint8_t)(i * 3 + 7);
        memset(hitOut, 0, sizeof(hitOut));

        const uint64_t kGround = 0x1000200030004001ULL;
        const uint64_t kBotCast = 0x9000A000B000C002ULL;
        int32_t resCode = -1;

        perfopt_raycast_cache_reset();
        perfopt_raycast_cache_store(kGround, 10.0f, 2.0f, 30.0f, 0.0f, -1.0f, 0.0f, 0.70f, 0x1234, 500, 1, hitIn, 44);
        perfopt_raycast_cache_store(kBotCast, -5.0f, 1.1f, 8.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1, 500, 0, NULL, 0);

        if (perfopt_raycast_cache_try_hit(kGround, 10.01f, 2.00f, 30.00f, 0.0f, -1.0f, 0.0f, 0.70f, 0x1234,
                0.015f * 0.015f, 1e-4f, 508, 8, &resCode, hitOut, 44) != 1 || resCode != 1 || memcmp(hitIn, hitOut, 44) != 0) {
            printf("RAYCAST_TEST_FAIL: expected HIT + 44B payload match\n");
            ray_fails++;
        }
        if (perfopt_raycast_cache_try_hit(kGround, 10.03f, 2.00f, 30.00f, 0.0f, -1.0f, 0.0f, 0.70f, 0x1234,
                0.015f * 0.015f, 1e-4f, 501, 8, &resCode, hitOut, 44) != 0) {
            printf("RAYCAST_TEST_FAIL: expected MISS on origin dist\n");
            ray_fails++;
        }
        if (perfopt_raycast_cache_try_hit(kGround, 10.00f, 2.00f, 30.00f, 0.05f, -1.0f, 0.0f, 0.70f, 0x1234,
                0.015f * 0.015f, 1e-4f, 501, 8, &resCode, hitOut, 44) != 0) {
            printf("RAYCAST_TEST_FAIL: expected MISS on dir dist\n");
            ray_fails++;
        }
        if (perfopt_raycast_cache_try_hit(kGround, 10.00f, 2.00f, 30.00f, 0.0f, -1.0f, 0.0f, 0.75f, 0x1234,
                0.015f * 0.015f, 1e-4f, 501, 8, &resCode, hitOut, 44) != 0) {
            printf("RAYCAST_TEST_FAIL: expected MISS on total_dist delta\n");
            ray_fails++;
        }
        if (perfopt_raycast_cache_try_hit(kGround, 10.00f, 2.00f, 30.00f, 0.0f, -1.0f, 0.0f, 0.70f, 0x9999,
                0.015f * 0.015f, 1e-4f, 501, 8, &resCode, hitOut, 44) != 0) {
            printf("RAYCAST_TEST_FAIL: expected MISS on mask mismatch\n");
            ray_fails++;
        }
        if (perfopt_raycast_cache_try_hit(kGround, 10.00f, 2.00f, 30.00f, 0.0f, -1.0f, 0.0f, 0.70f, 0x1234,
                0.015f * 0.015f, 1e-4f, 509, 8, &resCode, hitOut, 44) != 0) {
            printf("RAYCAST_TEST_FAIL: expected MISS on max_age_frames\n");
            ray_fails++;
        }
        resCode = -1;
        if (perfopt_raycast_cache_try_hit(kBotCast, -5.002f, 1.1f, 8.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1,
                0.004f * 0.004f, 1.0f, 504, 8, &resCode, NULL, 0) != 1 || resCode != 0) {
            printf("RAYCAST_TEST_FAIL: expected 0-byte BotCast HIT\n");
            ray_fails++;
        }
        perfopt_raycast_cache_reset();
        if (perfopt_raycast_cache_try_hit(kGround, 10.00f, 2.00f, 30.00f, 0.0f, -1.0f, 0.0f, 0.70f, 0x1234,
                0.015f * 0.015f, 1e-4f, 501, 8, &resCode, hitOut, 44) != 0) {
            printf("RAYCAST_TEST_FAIL: expected MISS after reset\n");
            ray_fails++;
        }
        printf("RAYCAST_CACHE_TEST_FAILS=%d\n", ray_fails);
    }

    int hook_fails = 0;
    {
        /*
         * Build an executable mock SimpleCharacterController.Move page near mock_physics_raycast
         * that sets up all 7 Win64 args (rcx, rdx, r8, xmm3, [rsp+0x20..0x30]) + rbx = scc_obj,
         * executes the exact 20-byte tail sequence:
         *   call mock_physics_raycast
         *   or   al, byte ptr [rbx + 0xD8]
         *   setne al
         *   mov  byte ptr [rbx + 0xD9], al
         * and returns 0.
         */
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
        const uintptr_t target_fn = (uintptr_t)&mock_physics_raycast;
        const uintptr_t base_try = (target_fn & ~(gran - 1u));
        uint8_t* mock_page = NULL;
        for (uintptr_t d = gran; d <= 0x40000000ULL; d += gran) {
            mock_page = (uint8_t*)VirtualAlloc((LPVOID)(base_try - d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (mock_page != NULL) break;
            mock_page = (uint8_t*)VirtualAlloc((LPVOID)(base_try + d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (mock_page != NULL) break;
        }
        if (mock_page == NULL) {
            printf("SCC_HOOK_TEST_FAIL: could not alloc near mock page\n");
            hook_fails++;
        } else {
            memset(mock_page, 0xCC, 4096u);
            /* Wrapper signature: int mock_move(uint8_t* scc_obj_in_rcx) */
            uint8_t* p = mock_page;
            /* push rbx; sub rsp, 0x40; mov rbx, rcx */
            *p++ = 0x53u;
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xECu; *p++ = 0x40u;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0xD9u;
            /* movabs rcx, 0x1111222233334444 */
            *p++ = 0x48u; *p++ = 0xB9u; uint64_t v_rcx = 0x1111222233334444ULL; memcpy(p, &v_rcx, 8); p += 8;
            /* movabs rdx, g_mock_origin */
            *p++ = 0x48u; *p++ = 0xBAu; uint64_t v_rdx = (uint64_t)(uintptr_t)g_mock_origin; memcpy(p, &v_rdx, 8); p += 8;
            /* movabs r8, 0x9999AAAABBBBCCCC */
            *p++ = 0x49u; *p++ = 0xB8u; uint64_t v_r8  = 0x9999AAAABBBBCCCCULL; memcpy(p, &v_r8, 8);  p += 8;
            /* mov eax, 0x3E4CCCCD (0.20f); movd xmm3, eax */
            *p++ = 0xB8u; uint32_t v_f32 = 0x3E4CCCCDu; memcpy(p, &v_f32, 4); p += 4;
            *p++ = 0x66u; *p++ = 0x0Fu; *p++ = 0x6Eu; *p++ = 0xD8u;
            /* mov dword ptr [rsp + 0x20], 0x13572468 */
            *p++ = 0xC7u; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x20u; int32_t v_mask = 0x13572468; memcpy(p, &v_mask, 4); p += 4;
            /* mov dword ptr [rsp + 0x28], 1 */
            *p++ = 0xC7u; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x28u; int32_t v_qti = 1; memcpy(p, &v_qti, 4); p += 4;
            /* movabs rax, 0xDDDDEEEEFFFF0001; mov [rsp + 0x30], rax */
            *p++ = 0x48u; *p++ = 0xB8u; uint64_t v_mi = 0xDDDDEEEEFFFF0001ULL; memcpy(p, &v_mi, 8); p += 8;
            *p++ = 0x48u; *p++ = 0x89u; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x30u;

            uint8_t* call_site = p;
            const uint32_t call_off = (uint32_t)(call_site - mock_page);
            int32_t rel = (int32_t)((intptr_t)target_fn - (intptr_t)(call_site + 5));
            *p++ = 0xE8u; memcpy(p, &rel, 4); p += 4;
            /* or al, byte ptr [rbx + 0xD8] */
            *p++ = 0x0Au; *p++ = 0x83u; int32_t off_g = 0xD8; memcpy(p, &off_g, 4); p += 4;
            /* setne al */
            *p++ = 0x0Fu; *p++ = 0x95u; *p++ = 0xC0u;
            /* mov byte ptr [rbx + 0xD9], al */
            *p++ = 0x88u; *p++ = 0x83u; int32_t off_a = 0xD9; memcpy(p, &off_a, 4); p += 4;
            /* xor eax, eax; add rsp, 0x40; pop rbx; ret */
            *p++ = 0x33u; *p++ = 0xC0u;
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xC4u; *p++ = 0x40u;
            *p++ = 0x5Bu;
            *p++ = 0xC3u;

            uint8_t orig_5[5];
            memcpy(orig_5, call_site, 5);
            FlushInstructionCache(GetCurrentProcess(), mock_page, (SIZE_T)(p - mock_page));

            typedef int (*MockMoveFn)(uint8_t*);
            MockMoveFn fn = (MockMoveFn)(uintptr_t)mock_page;
            uint8_t fake_scc[256];
            memset(fake_scc, 0, sizeof(fake_scc));

            if (perfopt_scc_ground_hook_install((uintptr_t)mock_page, call_off - 4u, call_off + 8u, 0xD8, 0xD9) != 1) {
                printf("SCC_HOOK_TEST_FAIL: install failed\n");
                hook_fails++;
            } else {
                perfopt_scc_ground_set_cache_enabled(1);
                perfopt_scc_ground_set_frame(100);
                g_mock_origin[0] = 10.0f; g_mock_origin[1] = 2.0f; g_mock_origin[2] = 30.0f;

                /* Case 1: _isGrounded=1, enabled=1 -> must short-circuit without calling mock_physics_raycast */
                g_mock_raycast_calls = 0;
                g_mock_arg_errors = 0;
                g_mock_raycast_ret = 0;
                fake_scc[0xD8] = 1;
                fake_scc[0xD9] = 0;
                fn(fake_scc);
                uint64_t hits = 0, misses = 0, cache_hits = 0; uintptr_t site_out = 0;
                perfopt_scc_ground_hook_get_stats(&hits, &misses, &site_out);
                if (g_mock_raycast_calls != 0 || fake_scc[0xD9] != 1 || hits != 1 || misses != 0 || site_out != (uintptr_t)call_site) {
                    printf("SCC_HOOK_TEST_FAIL: case1 short-circuit (calls=%d abs=%u hits=%llu misses=%llu)\n",
                           g_mock_raycast_calls, fake_scc[0xD9], (unsigned long long)hits, (unsigned long long)misses);
                    hook_fails++;
                }

                /* Case 2: _isGrounded=0, raycast=0 -> must invoke mock_physics_raycast with intact Win64 args, abs=0 */
                fake_scc[0xD8] = 0;
                fake_scc[0xD9] = 99;
                g_mock_raycast_ret = 0;
                fn(fake_scc);
                perfopt_scc_ground_hook_get_stats(&hits, &misses, NULL);
                if (g_mock_raycast_calls != 1 || g_mock_arg_errors != 0 || fake_scc[0xD9] != 0 || hits != 1 || misses != 1) {
                    printf("SCC_HOOK_TEST_FAIL: case2 miss0 (calls=%d argErr=%d abs=%u)\n",
                           g_mock_raycast_calls, g_mock_arg_errors, fake_scc[0xD9]);
                    hook_fails++;
                }

                /* Case 3: move to fresh frame/pos, _isGrounded=0, raycast=1 -> miss, populates native positive cache */
                perfopt_scc_ground_set_frame(103);
                g_mock_origin[0] = 20.0f; g_mock_origin[1] = 2.0f; g_mock_origin[2] = 30.0f;
                fake_scc[0xD8] = 0;
                fake_scc[0xD9] = 0;
                g_mock_raycast_ret = 1;
                fn(fake_scc);
                perfopt_scc_ground_hook_get_stats(&hits, &misses, NULL);
                if (g_mock_raycast_calls != 2 || g_mock_arg_errors != 0 || fake_scc[0xD9] != 1 || hits != 1 || misses != 2) {
                    printf("SCC_HOOK_TEST_FAIL: case3 miss1 (calls=%d abs=%u)\n", g_mock_raycast_calls, fake_scc[0xD9]);
                    hook_fails++;
                }

                /* Case 3b: _isGrounded=0, XZ <= 12cm & Y <= 2cm & <=6 frames -> native C cache HIT (calls stays 2!) */
                perfopt_scc_ground_set_frame(106);
                g_mock_origin[0] = 20.08f;
                g_mock_origin[1] = 2.01f;
                g_mock_raycast_ret = 0;
                fake_scc[0xD8] = 0;
                fake_scc[0xD9] = 0;
                fn(fake_scc);
                perfopt_scc_ground_hook_get_cache_hits(&cache_hits);
                if (g_mock_raycast_calls != 2 || fake_scc[0xD9] != 1 || cache_hits != 1) {
                    printf("SCC_HOOK_TEST_FAIL: case3b cache hit (calls=%d abs=%u chits=%llu)\n",
                           g_mock_raycast_calls, fake_scc[0xD9], (unsigned long long)cache_hits);
                    hook_fails++;
                }

                /* Case 3c: drop Y > 2cm & mock_ret=0 -> MISS + stores micro-stationary negative entry */
                g_mock_origin[0] = 20.08f;
                g_mock_origin[1] = 1.95f;
                g_mock_raycast_ret = 0;
                fake_scc[0xD8] = 0;
                fake_scc[0xD9] = 99;
                fn(fake_scc);
                if (g_mock_raycast_calls != 3 || g_mock_arg_errors != 0 || fake_scc[0xD9] != 0) {
                    printf("SCC_HOOK_TEST_FAIL: case3c y-drop miss (calls=%d abs=%u)\n",
                           g_mock_raycast_calls, fake_scc[0xD9]);
                    hook_fails++;
                }

                /* Case 3d: same pos <=2cm & <=2f -> negative cache HIT (calls stays 3, abs=0) */
                uint64_t neg_hits = 0;
                perfopt_scc_ground_set_frame(108);
                g_mock_origin[0] = 20.09f;
                g_mock_raycast_ret = 1;
                fn(fake_scc);
                perfopt_scc_ground_hook_get_neg_cache_hits(&neg_hits);
                if (g_mock_raycast_calls != 3 || neg_hits != 1 || fake_scc[0xD9] != 0) {
                    printf("SCC_HOOK_TEST_FAIL: case3d neg cache hit (calls=%d nhits=%llu abs=%u)\n",
                           g_mock_raycast_calls, (unsigned long long)neg_hits, fake_scc[0xD9]);
                    hook_fails++;
                }

                /* Case 3e: age > 2 frames -> negative cache expires and calls real raycast */
                perfopt_scc_ground_set_frame(110);
                g_mock_raycast_ret = 0;
                fn(fake_scc);
                if (g_mock_raycast_calls != 4 || g_mock_arg_errors != 0 || fake_scc[0xD9] != 0) {
                    printf("SCC_HOOK_TEST_FAIL: case3e neg expiry (calls=%d abs=%u)\n",
                           g_mock_raycast_calls, fake_scc[0xD9]);
                    hook_fails++;
                }

                /* Case 4: hot-disable -> _isGrounded=1 must still call mock_physics_raycast */
                perfopt_scc_ground_hook_set_enabled(0);
                fake_scc[0xD8] = 1;
                fake_scc[0xD9] = 0;
                g_mock_raycast_ret = 0;
                fn(fake_scc);
                perfopt_scc_ground_hook_get_stats(&hits, &misses, NULL);
                if (g_mock_raycast_calls != 5 || g_mock_arg_errors != 0 || fake_scc[0xD9] != 1 || hits != 1 || misses != 5) {
                    printf("SCC_HOOK_TEST_FAIL: case4 hot-disable (calls=%d misses=%llu)\n",
                           g_mock_raycast_calls, (unsigned long long)misses);
                    hook_fails++;
                }

                /* Verify cave range reporting for TelemetryBus RegisterCaveRange */
                uintptr_t cave_addr = 0;
                uint32_t cave_bytes = 0;
                perfopt_scc_ground_hook_get_cave(&cave_addr, &cave_bytes);
                if (cave_addr == 0 || cave_bytes < 30u || cave_bytes > 128u) {
                    printf("SCC_HOOK_TEST_FAIL: invalid cave range (addr=0x%llx bytes=%u)\n",
                           (unsigned long long)cave_addr, cave_bytes);
                    hook_fails++;
                }

                /* Case 5: uninstall restores exact 5 original bytes */
                perfopt_scc_ground_hook_uninstall();
                if (memcmp(call_site, orig_5, 5) != 0 || perfopt_scc_ground_hook_is_installed() != 0) {
                    printf("SCC_HOOK_TEST_FAIL: case5 uninstall byte restore\n");
                    hook_fails++;
                }
            }

            /* Case 6: Cross-version upgrade resilience — REX.B r14 + disp8 (0x58 / 0x59) layout */
            {
                uint8_t* p2 = mock_page + 256;
                /* push r14; sub rsp, 0x40; mov r14, rcx (REX.WR = 0x4C) */
                *p2++ = 0x41u; *p2++ = 0x56u;
                *p2++ = 0x48u; *p2++ = 0x83u; *p2++ = 0xECu; *p2++ = 0x40u;
                *p2++ = 0x4Cu; *p2++ = 0x8Bu; *p2++ = 0xF1u;
                *p2++ = 0x48u; *p2++ = 0xB9u; uint64_t v1 = 0x1111222233334444ULL; memcpy(p2, &v1, 8); p2 += 8;
                *p2++ = 0x48u; *p2++ = 0xBAu; uint64_t v2 = (uint64_t)(uintptr_t)g_mock_origin; memcpy(p2, &v2, 8); p2 += 8;
                *p2++ = 0x49u; *p2++ = 0xB8u; uint64_t v3 = 0x9999AAAABBBBCCCCULL; memcpy(p2, &v3, 8); p2 += 8;
                *p2++ = 0xB8u; uint32_t vf = 0x3E4CCCCDu; memcpy(p2, &vf, 4); p2 += 4;
                *p2++ = 0x66u; *p2++ = 0x0Fu; *p2++ = 0x6Eu; *p2++ = 0xD8u;
                *p2++ = 0xC7u; *p2++ = 0x44u; *p2++ = 0x24u; *p2++ = 0x20u; int32_t vm = 0x13572468; memcpy(p2, &vm, 4); p2 += 4;
                *p2++ = 0xC7u; *p2++ = 0x44u; *p2++ = 0x24u; *p2++ = 0x28u; int32_t vq = 1; memcpy(p2, &vq, 4); p2 += 4;
                *p2++ = 0x48u; *p2++ = 0xB8u; uint64_t vi = 0xDDDDEEEEFFFF0001ULL; memcpy(p2, &vi, 8); p2 += 8;
                *p2++ = 0x48u; *p2++ = 0x89u; *p2++ = 0x44u; *p2++ = 0x24u; *p2++ = 0x30u;

                uint8_t* cs2 = p2;
                uint32_t off2 = (uint32_t)(cs2 - (mock_page + 256));
                int32_t rel2 = (int32_t)((intptr_t)target_fn - (intptr_t)(cs2 + 5));
                *p2++ = 0xE8u; memcpy(p2, &rel2, 4); p2 += 4;
                /* or al, byte ptr [r14 + 0x58] -> 41 0A 46 58 */
                *p2++ = 0x41u; *p2++ = 0x0Au; *p2++ = 0x46u; *p2++ = 0x58u;
                /* setne al -> 0F 95 C0 */
                *p2++ = 0x0Fu; *p2++ = 0x95u; *p2++ = 0xC0u;
                /* mov byte ptr [r14 + 0x59], al -> 41 88 46 59 */
                *p2++ = 0x41u; *p2++ = 0x88u; *p2++ = 0x46u; *p2++ = 0x59u;
                /* xor eax, eax; add rsp, 0x40; pop r14; ret */
                *p2++ = 0x33u; *p2++ = 0xC0u;
                *p2++ = 0x48u; *p2++ = 0x83u; *p2++ = 0xC4u; *p2++ = 0x40u;
                *p2++ = 0x41u; *p2++ = 0x5Eu;
                *p2++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), mock_page + 256, 256);

                MockMoveFn fn2 = (MockMoveFn)(uintptr_t)(mock_page + 256);
                if (perfopt_scc_ground_hook_install((uintptr_t)(mock_page + 256), off2 - 2u, off2 + 4u, 0x58, 0x59) != 1) {
                    printf("SCC_HOOK_TEST_FAIL: case6 r14+disp8 install failed\n");
                    hook_fails++;
                } else {
                    perfopt_scc_ground_set_cache_enabled(0);
                    memset(fake_scc, 0, sizeof(fake_scc));
                    g_mock_raycast_calls = 0;
                    g_mock_arg_errors = 0;
                    fake_scc[0x58] = 1;
                    fn2(fake_scc);
                    fake_scc[0x58] = 0;
                    g_mock_raycast_ret = 1;
                    fn2(fake_scc);
                    if (g_mock_raycast_calls != 1 || g_mock_arg_errors != 0 || fake_scc[0x59] != 1) {
                        printf("SCC_HOOK_TEST_FAIL: case6 r14+disp8 execution failed\n");
                        hook_fails++;
                    }
                    perfopt_scc_ground_hook_uninstall();
                }
            }
            VirtualFree(mock_page, 0, MEM_RELEASE);
        }
        printf("SCC_GROUND_HOOK_TEST_FAILS=%d\n", hook_fails);
    }

    int bot_ray_fails = 0;
    {
        /* Synthetic x64 BotMover.CastFromPos page calling mock_physics_bot_raycast */
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
        const uintptr_t target_fn = (uintptr_t)&mock_physics_bot_raycast;
        const uintptr_t base_try = (target_fn & ~(gran - 1u));
        uint8_t* page = NULL;
        for (uintptr_t d = gran; d <= 0x40000000ULL; d += gran) {
            page = (uint8_t*)VirtualAlloc((LPVOID)(base_try - d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (page != NULL) break;
            page = (uint8_t*)VirtualAlloc((LPVOID)(base_try + d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (page != NULL) break;
        }
        if (page == NULL) {
            printf("BOT_RAY_TEST_FAIL: alloc\n");
            bot_ray_fails++;
        } else {
            memset(page, 0xCC, 4096u);
            /* uint8_t mock_cast(BotMover* rcx, float* ray_rdx, float* hit_r8) */
            uint8_t* p = page;
            *p++ = 0x57u; /* push rdi */
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xECu; *p++ = 0x30u; /* sub rsp, 0x30 */
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0xF9u; /* mov rdi, rcx (this) */
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0xCAu; /* mov rcx, rdx (ray) */
            *p++ = 0x49u; *p++ = 0x8Bu; *p++ = 0xD0u; /* mov rdx, r8  (hit_info) */
            *p++ = 0xB8u; uint32_t f20 = 0x3E4CCCCDu; memcpy(p, &f20, 4); p += 4;
            *p++ = 0x66u; *p++ = 0x0Fu; *p++ = 0x6Eu; *p++ = 0xD0u; /* movd xmm2, eax */
            *p++ = 0x41u; *p++ = 0xB9u; int32_t lm = 0x22446688; memcpy(p, &lm, 4); p += 4; /* mov r9d, mask */
            *p++ = 0x48u; *p++ = 0xB8u; uint64_t mi = 0xAAAABBBBCCCC1111ULL; memcpy(p, &mi, 8); p += 8;
            *p++ = 0x48u; *p++ = 0x89u; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x20u; /* mov [rsp+0x20], rax */

            uint8_t* cs = p;
            uint32_t call_off = (uint32_t)(cs - page);
            int32_t rel = (int32_t)((intptr_t)target_fn - (intptr_t)(cs + 5));
            *p++ = 0xE8u; memcpy(p, &rel, 4); p += 4;
            *p++ = 0x84u; *p++ = 0xC0u; /* test al, al */
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xC4u; *p++ = 0x30u; /* add rsp, 0x30 */
            *p++ = 0x5Fu; /* pop rdi */
            *p++ = 0xC3u; /* ret */

            uint8_t orig5[5]; memcpy(orig5, cs, 5);
            FlushInstructionCache(GetCurrentProcess(), page, (SIZE_T)(p - page));
            typedef uint8_t (*MockCastFn)(uintptr_t, const float*, float*);
            MockCastFn fn = (MockCastFn)(uintptr_t)page;

            if (perfopt_bot_ray_hook_install((uintptr_t)page, call_off - 4u, call_off + 6u, target_fn) != 1) {
                printf("BOT_RAY_TEST_FAIL: install\n");
                bot_ray_fails++;
            } else {
                float ray[6] = { 100.0f, 2.0f, 50.0f, 0.0f, -1.0f, 0.0f };
                float hit[12];
                uintptr_t fake_mover = 0x0000123400005678ULL;
                perfopt_bot_ray_set_frame(200);
                g_mock_bot_ray_calls = 0; g_mock_bot_ray_arg_err = 0; g_mock_bot_ray_ret = 1; g_mock_bot_ground_y = 1.92f;

                /* Miss populates ground_dy = 0.08 */
                uint8_t r0 = fn(fake_mover, ray, hit);
                if (r0 != 1 || g_mock_bot_ray_calls != 1 || g_mock_bot_ray_arg_err != 0 || fabsf(hit[1] - 1.92f) > 1e-4f) {
                    printf("BOT_RAY_TEST_FAIL: initial miss\n");
                    bot_ray_fails++;
                }

                /* Hit on flat terrain within 25cm XZ and 2.5cm Y -> returns cached ground_y = 1.92 and normal_y = 1.0 */
                perfopt_bot_ray_set_frame(204);
                ray[0] = 100.20f; ray[1] = 2.02f; ray[2] = 50.15f;
                memset(hit, 0, sizeof(hit));
                uint8_t r1 = fn(fake_mover, ray, hit);
                if (r1 != 1 || g_mock_bot_ray_calls != 1 || fabsf(hit[0] - 100.20f) > 1e-4f || fabsf(hit[1] - 1.92f) > 1e-4f || fabsf(hit[2] - 50.15f) > 1e-4f || fabsf(hit[4] - 1.0f) > 1e-4f) {
                    printf("BOT_RAY_TEST_FAIL: cache hit point mismatch (r1=%u calls=%d y=%.3f ny=%.3f)\n", r1, g_mock_bot_ray_calls, hit[1], hit[4]);
                    bot_ray_fails++;
                }

                /* Dead-flat extended age (24 -> 48f): at frame 240 (age=40 <= 48) still HIT! */
                perfopt_bot_ray_set_frame(240);
                uint8_t r1b = fn(fake_mover, ray, hit);
                if (r1b != 1 || g_mock_bot_ray_calls != 1) {
                    printf("BOT_RAY_TEST_FAIL: flat extended age miss (r1b=%u calls=%d)\n", r1b, g_mock_bot_ray_calls);
                    bot_ray_fails++;
                }

                /* Stair down-step check: ddy = -0.05m (> 2.5cm) must MISS immediately and re-raycast */
                perfopt_bot_ray_set_frame(241);
                ray[0] = 100.05f; ray[1] = 1.95f; ray[2] = 50.05f;
                g_mock_bot_ray_ret = 1;
                fn(fake_mover, ray, hit);
                if (g_mock_bot_ray_calls != 2) {
                    printf("BOT_RAY_TEST_FAIL: stair ddy=-0.05m failed to miss (calls=%d)\n", g_mock_bot_ray_calls);
                    bot_ray_fails++;
                }

                /* Move > 25cm XZ -> miss and return 0 invalidates cache */
                perfopt_bot_ray_set_frame(242);
                ray[0] = 100.40f; ray[1] = 1.95f; g_mock_bot_ray_ret = 0;
                uint8_t r2 = fn(fake_mover, ray, hit);
                if (r2 != 0 || g_mock_bot_ray_calls != 3) {
                    printf("BOT_RAY_TEST_FAIL: move miss\n");
                    bot_ray_fails++;
                }
                uint8_t r3 = fn(fake_mover, ray, hit);
                if (r3 != 0 || g_mock_bot_ray_calls != 4) {
                    printf("BOT_RAY_TEST_FAIL: invalidate check\n");
                    bot_ray_fails++;
                }

                /* Sloped surface (30 deg ramp: nx=-0.5, ny=0.8660254): 20cm projects exact y_new, 25cm misses */
                g_mock_bot_ray_ret = 1;
                g_mock_bot_ground_y = 1.92f;
                g_mock_bot_normal_x = -0.5f;
                g_mock_bot_normal_y = 0.8660254f;
                g_mock_bot_normal_z = 0.0f;
                ray[0] = 101.0f; ray[1] = 2.10f; ray[2] = 50.0f;
                fn(fake_mover, ray, hit); /* calls=5 */
                ray[0] = 101.10f;
                fn(fake_mover, ray, hit); /* 10cm -> HIT, calls=5 */
                ray[0] = 101.15f;
                memset(hit, 0, sizeof(hit));
                uint8_t r_slope = fn(fake_mover, ray, hit); /* 15cm <= 22cm -> planar HIT, calls=5 */
                const float exp_y_bot = 1.92f - (-0.5f * 0.15f) / 0.8660254f;
                if (r_slope != 1 || g_mock_bot_ray_calls != 5
                    || fabsf(hit[1] - exp_y_bot) > 1e-4f
                    || fabsf(hit[7] - (2.10f - exp_y_bot)) > 1e-4f)
                {
                    printf("BOT_RAY_TEST_FAIL: slope planar proj (r=%u calls=%d y=%.4f exp=%.4f)\n",
                           r_slope, g_mock_bot_ray_calls, hit[1], exp_y_bot);
                    bot_ray_fails++;
                }
                ray[0] = 101.25f;
                fn(fake_mover, ray, hit); /* 25cm > 22cm on slope -> MISS, calls=6 */
                if (g_mock_bot_ray_calls != 6) {
                    printf("BOT_RAY_TEST_FAIL: slope guard >22cm (calls=%d)\n", g_mock_bot_ray_calls);
                    bot_ray_fails++;
                }
                g_mock_bot_normal_x = 0.0f;
                g_mock_bot_normal_y = 1.0f;
                g_mock_bot_normal_z = 0.0f;

                /* 4-way linear probing check: store 3 colliding keys in same hash bucket */
                {
                    perfopt_bot_ray_cache_reset();
                    g_mock_bot_ray_calls = 0;
                    uint64_t m0 = 0x1000000000000001ULL;
                    uint64_t m1 = m0 + 512ULL; /* same hash top bits? Just loop until collision */
                    uint64_t m2 = m0;
                    int found = 0;
                    uint32_t target_b = (uint32_t)(((m0 ^ (m0 >> 17)) * 0x9E3779B97F4A7C15ULL) >> 48) & 511u;
                    for (uint64_t k = 2; k < 200000ULL && found < 2; ++k) {
                        uint64_t mk = 0x1000000000000000ULL + k;
                        uint64_t hk = mk ^ ((uint64_t)(uint32_t)0x22446688 * 0x9E3779B97F4A7C15ULL);
                        uint32_t b = (uint32_t)(((hk ^ (hk >> 17)) * 0x9E3779B97F4A7C15ULL) >> 48) & 511u;
                        if (found == 0) {
                            uint64_t h0 = m0 ^ ((uint64_t)(uint32_t)0x22446688 * 0x9E3779B97F4A7C15ULL);
                            target_b = (uint32_t)(((h0 ^ (h0 >> 17)) * 0x9E3779B97F4A7C15ULL) >> 48) & 511u;
                        }
                        if (b == target_b) {
                            if (found == 0) m1 = mk;
                            else m2 = mk;
                            ++found;
                        }
                    }
                    ray[0] = 10.0f; ray[1] = 2.0f; ray[2] = 10.0f;
                    fn(m0, ray, hit); fn(m1, ray, hit); fn(m2, ray, hit); /* 3 misses */
                    fn(m0, ray, hit); fn(m1, ray, hit); fn(m2, ray, hit); /* 3 HITS! */
                    if (g_mock_bot_ray_calls != 3) {
                        printf("BOT_RAY_TEST_FAIL: 4-way probe expected 3 calls (got=%d)\n", g_mock_bot_ray_calls);
                        bot_ray_fails++;
                    }
                }

                /* Disable bypass */
                perfopt_bot_ray_hook_set_enabled(0);
                g_mock_bot_ray_ret = 1;
                g_mock_bot_ray_calls = 3;
                ray[0] = 100.20f; ray[1] = 2.01f; ray[2] = 50.15f;
                fn(fake_mover, ray, hit);
                if (g_mock_bot_ray_calls != 4 || g_mock_bot_ray_arg_err != 0) {
                    printf("BOT_RAY_TEST_FAIL: disable bypass\n");
                    bot_ray_fails++;
                }

                /* Microbenchmark: 1,000,000 cache hits ns/call */
                perfopt_bot_ray_hook_set_enabled(1);
                g_mock_bot_ray_calls = 0;
                fn(fake_mover, ray, hit);
                LARGE_INTEGER qf, t0, t1;
                QueryPerformanceFrequency(&qf);
                QueryPerformanceCounter(&t0);
                for (int it = 0; it < 1000000; ++it) {
                    fn(fake_mover, ray, hit);
                }
                QueryPerformanceCounter(&t1);
                double hit_ns = (double)(t1.QuadPart - t0.QuadPart) * 1e9 / ((double)qf.QuadPart * 1000000.0);
                if (g_mock_bot_ray_calls != 1) {
                    printf("BOT_RAY_TEST_FAIL: bench triggered miss (%d)\n", g_mock_bot_ray_calls);
                    bot_ray_fails++;
                }
                printf("BENCH_BOT_RAY_CACHE_HIT_NS=%.2f\n", hit_ns);

                perfopt_bot_ray_hook_uninstall();
                if (memcmp(cs, orig5, 5) != 0 || perfopt_bot_ray_hook_is_installed() != 0) {
                    printf("BOT_RAY_TEST_FAIL: uninstall restore\n");
                    bot_ray_fails++;
                }
            }
            VirtualFree(page, 0, MEM_RELEASE);
        }
        printf("BOT_RAY_HOOK_TEST_FAILS=%d\n", bot_ray_fails);
    }

    int overlap_hook_fails = 0;
    {
        /* Test pure native CE + SCC overlap x64 trampolines */
        typedef struct FakeCol { uint64_t p0; uint64_t p1; uintptr_t cached_ptr; } FakeCol;
        typedef struct FakeArr { uint64_t h0; uint64_t h1; uint64_t h2; uint64_t h3; uintptr_t items[2]; } FakeArr;
        typedef struct FakeCeObj {
            uint64_t il2cpp_hdr[2]; /* +0x00..+0x0F */
            uintptr_t arr_ptr;      /* +0x10 */
            int32_t count;          /* +0x18 */
            uint8_t pad[8];
            float halo;             /* +0x24 */
        } FakeCeObj;
        typedef struct FakeCaObj {
            uint64_t il2cpp_hdr[2]; /* +0x00..+0x0F */
            uintptr_t arr_ptr;      /* +0x10 */
            int32_t count;          /* +0x18 */
        } FakeCaObj;
        typedef struct FakeSccObj {
            uint8_t pad[0x24];
            float halo;             /* +0x24 */
        } FakeSccObj;

        FakeCol c0 = { 0, 0, 0x1111u };
        FakeArr fArr = { 0, 0, 0, 2, { (uintptr_t)&c0, 0 } };
        FakeCeObj ceObj; memset(&ceObj, 0, sizeof(ceObj));
        ceObj.arr_ptr = (uintptr_t)&fArr; ceObj.count = 1; ceObj.halo = 0.05f;
        FakeCaObj caObj = { { 0, 0 }, (uintptr_t)&fArr, 1 };
        FakeSccObj sccObj; memset(&sccObj, 0, sizeof(sccObj));
        sccObj.halo = 0.03f;

        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
        const uintptr_t tgt_ce = (uintptr_t)&mock_ce_refresh;
        const uintptr_t base_try = (tgt_ce & ~(gran - 1u));
        uint8_t* page = NULL;
        for (uintptr_t d = gran; d <= 0x40000000ULL; d += gran) {
            page = (uint8_t*)VirtualAlloc((LPVOID)(base_try - d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (page != NULL) break;
            page = (uint8_t*)VirtualAlloc((LPVOID)(base_try + d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (page != NULL) break;
        }
        if (page == NULL) {
            overlap_hook_fails++;
        } else {
            memset(page, 0xCC, 4096u);
            /* Page+0: void call_ce(uintptr_t inst, const float* pos, const float* mot) -> 4-arg call mock_ce_refresh */
            uint8_t* p = page;
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xECu; *p++ = 0x28u; /* sub rsp, 0x28 */
            *p++ = 0x49u; *p++ = 0xB9u; uint64_t v_mi = 0x1122334455667788ULL; memcpy(p, &v_mi, 8); p += 8; /* mov r9, mi */
            uint8_t* cs_ce = p;
            uint32_t off_ce = (uint32_t)(cs_ce - page);
            int32_t rel_ce = (int32_t)((intptr_t)tgt_ce - (intptr_t)(cs_ce + 5));
            *p++ = 0xE8u; memcpy(p, &rel_ce, 4); p += 4;
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xC4u; *p++ = 0x28u;
            *p++ = 0xC3u;
            uint8_t orig_ce5[5]; memcpy(orig_ce5, cs_ce, 5);

            /* Page+256: void call_scc(uintptr_t scc, uintptr_t col, uintptr_t ca, const float* pt) -> 5-arg call mock_scc_update_neighbours */
            uint8_t* p2 = page + 256;
            *p2++ = 0x48u; *p2++ = 0x83u; *p2++ = 0xECu; *p2++ = 0x38u; /* sub rsp, 0x38 */
            *p2++ = 0x48u; *p2++ = 0xB8u; uint64_t v_mi2 = 0x5566778899AABBCCULL; memcpy(p2, &v_mi2, 8); p2 += 8;
            *p2++ = 0x48u; *p2++ = 0x89u; *p2++ = 0x44u; *p2++ = 0x24u; *p2++ = 0x20u; /* mov [rsp+0x20], rax */
            uint8_t* cs_scc = p2;
            uint32_t off_scc = (uint32_t)(cs_scc - (page + 256));
            int32_t rel_scc = (int32_t)((intptr_t)&mock_scc_update_neighbours - (intptr_t)(cs_scc + 5));
            *p2++ = 0xE8u; memcpy(p2, &rel_scc, 4); p2 += 4;
            *p2++ = 0x48u; *p2++ = 0x83u; *p2++ = 0xC4u; *p2++ = 0x38u;
            *p2++ = 0xC3u;
            uint8_t orig_scc5[5]; memcpy(orig_scc5, cs_scc, 5);
            FlushInstructionCache(GetCurrentProcess(), page, 512u);

            uintptr_t cb_arr[1] = { (uintptr_t)page };
            uint32_t ss_arr[1] = { off_ce - 2u };
            uint32_t se_arr[1] = { off_ce + 4u };
            if (perfopt_overlap_ce_hook_install(cb_arr, ss_arr, se_arr, 1, tgt_ce,
                    (int32_t)offsetof(FakeCeObj, arr_ptr),
                    (int32_t)offsetof(FakeCeObj, count),
                    (int32_t)offsetof(FakeCeObj, halo),
                    0x20, 0x10) != 1) {
                printf("OVERLAP_HOOK_TEST_FAIL: CE install\n");
                overlap_hook_fails++;
            }
            if (perfopt_overlap_scc_hook_install((uintptr_t)(page + 256), off_scc - 2u, off_scc + 4u,
                    (uintptr_t)&mock_scc_update_neighbours,
                    (int32_t)offsetof(FakeSccObj, halo),
                    (int32_t)offsetof(FakeCaObj, arr_ptr),
                    (int32_t)offsetof(FakeCaObj, count),
                    0x20, 0x10) != 1) {
                printf("OVERLAP_HOOK_TEST_FAIL: SCC install\n");
                overlap_hook_fails++;
            }

            typedef void (*CeFn)(uintptr_t, const float*, const float*);
            typedef void (*SccFn)(uintptr_t, uintptr_t, uintptr_t, const float*);
            CeFn fn_ce = (CeFn)(uintptr_t)page;
            SccFn fn_scc = (SccFn)(uintptr_t)(page + 256);

            perfopt_overlap_cache_reset();
            perfopt_overlap_set_frame(300);
            perfopt_overlap_ce_hook_set_params(8, 0.28f);
            perfopt_overlap_scc_hook_set_params(6, 0.12f);

            float pos[3] = { 10.0f, 1.0f, 20.0f };
            float mot[3] = { 0.0f, 0.0f, 0.0f };
            g_mock_ce_calls = 0; g_mock_ce_arg_err = 0;
            /* CE miss 1 -> pads halo by +0.285 and restores to 0.05 */
            fn_ce((uintptr_t)&ceObj, pos, mot);
            if (g_mock_ce_calls != 1 || g_mock_ce_arg_err != 0
                || fabsf(g_mock_ce_observed_halo - 0.335f) > 1e-4f || fabsf(ceObj.halo - 0.05f) > 1e-5f) {
                printf("OVERLAP_HOOK_TEST_FAIL: CE miss/halo (calls=%d obs=%.3f halo=%.3f)\n",
                       g_mock_ce_calls, g_mock_ce_observed_halo, ceObj.halo);
                overlap_hook_fails++;
            }
            /* CE move 0.25m @ +4f -> HIT! (wider 0.28m CE tolerance) */
            perfopt_overlap_set_frame(304);
            pos[0] = 10.25f;
            fn_ce((uintptr_t)&ceObj, pos, mot);
            if (g_mock_ce_calls != 1) {
                printf("OVERLAP_HOOK_TEST_FAIL: expected CE 0.25m HIT (calls=%d)\n", g_mock_ce_calls);
                overlap_hook_fails++;
            }

            /* SCC miss 1 -> pads halo by +0.125 and restores to 0.03 */
            g_mock_scc_upd_calls = 0; g_mock_scc_upd_arg_err = 0;
            pos[0] = 10.0f;
            fn_scc((uintptr_t)&sccObj, 0x4433221100AABBCCULL, (uintptr_t)&caObj, pos);
            if (g_mock_scc_upd_calls != 1 || g_mock_scc_upd_arg_err != 0
                || fabsf(g_mock_scc_observed_halo - 0.155f) > 1e-4f || fabsf(sccObj.halo - 0.03f) > 1e-5f) {
                printf("OVERLAP_HOOK_TEST_FAIL: SCC miss/halo (calls=%d obs=%.3f halo=%.3f)\n",
                       g_mock_scc_upd_calls, g_mock_scc_observed_halo, sccObj.halo);
                overlap_hook_fails++;
            }
            /* SCC move 0.08m -> HIT, move 0.18m -> MISS */
            pos[0] = 10.08f;
            fn_scc((uintptr_t)&sccObj, 0x4433221100AABBCCULL, (uintptr_t)&caObj, pos);
            pos[0] = 10.28f;
            fn_scc((uintptr_t)&sccObj, 0x4433221100AABBCCULL, (uintptr_t)&caObj, pos);
            if (g_mock_scc_upd_calls != 2) {
                printf("OVERLAP_HOOK_TEST_FAIL: SCC 0.08m hit / 0.18m miss (calls=%d)\n", g_mock_scc_upd_calls);
                overlap_hook_fails++;
            }

            perfopt_overlap_ce_hook_uninstall();
            perfopt_overlap_scc_hook_uninstall();
            if (memcmp(cs_ce, orig_ce5, 5) != 0 || memcmp(cs_scc, orig_scc5, 5) != 0) {
                printf("OVERLAP_HOOK_TEST_FAIL: uninstall bytes\n");
                overlap_hook_fails++;
            }
            VirtualFree(page, 0, MEM_RELEASE);
        }
        printf("OVERLAP_HOOK_TEST_FAILS=%d\n", overlap_hook_fails);
    }

    int ground_ray_fails = 0;
    {
        /* 10B-2 / 20B native GroundCollisionRaycast 10B prologue tier-aware cache tests */
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
        const uintptr_t tgt_gr = (uintptr_t)&mock_ground_raycast;
        const uintptr_t base_try = (tgt_gr & ~(gran - 1u));
        uint8_t* page = NULL;
        for (uintptr_t d = gran; d <= 0x40000000ULL; d += gran) {
            page = (uint8_t*)VirtualAlloc((LPVOID)(base_try - d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (page != NULL) break;
            page = (uint8_t*)VirtualAlloc((LPVOID)(base_try + d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (page != NULL) break;
        }
        if (page == NULL) {
            ground_ray_fails++;
        } else {
            memset(page, 0xCC, 4096u);
            static const uint8_t kGrPro[10] = { 0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u, 0x57u, 0x48u, 0x83u, 0xECu, 0x70u };
            static const uint8_t kGrMask[6] = { 0x8Bu, 0x9Bu, 0x44u, 0x01u, 0x00u, 0x00u };
            uint8_t* p = page;
            memcpy(p, kGrPro, 10u); p += 10u;
            *p++ = 0xEBu; *p++ = 0x06u;
            memcpy(p, kGrMask, 6u); p += 6u;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x84u; *p++ = 0x24u; { uint32_t o = 0xA0u; memcpy(p, &o, 4); } p += 4u;
            *p++ = 0x48u; *p++ = 0x89u; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x20u;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x84u; *p++ = 0x24u; { uint32_t o = 0xA8u; memcpy(p, &o, 4); } p += 4u;
            *p++ = 0x48u; *p++ = 0x89u; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x28u;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x84u; *p++ = 0x24u; { uint32_t o = 0xB0u; memcpy(p, &o, 4); } p += 4u;
            *p++ = 0x48u; *p++ = 0x89u; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x30u;
            *p++ = 0x48u; *p++ = 0xB8u; memcpy(p, &tgt_gr, 8); p += 8u;
            *p++ = 0xFFu; *p++ = 0xD0u;
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xC4u; *p++ = 0x70u;
            *p++ = 0x5Fu;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x5Cu; *p++ = 0x24u; *p++ = 0x08u;
            *p++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), page, (SIZE_T)(p - page));

            typedef uint8_t (*GrFn)(uintptr_t, const float*, float, float, float, float*, uintptr_t);
            GrFn fn = (GrFn)(uintptr_t)page;

            uint8_t fake_mc_loc[0x200]; memset(fake_mc_loc, 0, sizeof(fake_mc_loc));
            uint8_t fake_mc_occ[0x200]; memset(fake_mc_occ, 0, sizeof(fake_mc_occ));
            const uintptr_t p_loc = 0x1100001000ULL;
            const uintptr_t p_occ = 0x1100002000ULL;
            *(uintptr_t*)(fake_mc_loc + 0x40) = p_loc;
            *(int32_t*)(fake_mc_loc + 0x144) = 0x10203040;
            *(uintptr_t*)(fake_mc_occ + 0x40) = p_occ;
            *(int32_t*)(fake_mc_occ + 0x144) = 0x10203040;

            uintptr_t bot_p[1] = { p_occ };
            uint8_t bot_fl[1] = { 0x09u };
            perfopt_bot_late_sync_bots(1, bot_p, bot_fl);

            uintptr_t gr_site = 0;
            if (perfopt_install_ground_ray_hook((uintptr_t)page, 0x40, &gr_site) != 1 || gr_site != (uintptr_t)page) {
                printf("GROUND_RAY_TEST_FAIL: install\n");
                ground_ray_fails++;
            } else {
                perfopt_set_ground_ray_tier_enabled(1);
                perfopt_ground_ray_set_frame(400);
                perfopt_ground_ray_hook_set_params(24, 0.22f);
                float ray[6] = { 50.2f, 1.50f, -12.3f, 0.0f, -1.0f, 0.0f };
                float hit[12];
                g_mock_gr_calls = 0; g_mock_gr_arg_err = 0; g_mock_gr_ret = 1; g_mock_gr_ny = 1.0f; g_mock_gr_hit_y = 1.25f;

                /* 1) LocalPlayer: flat miss -> populates MC+cell, 0.20m hits, 0.45m misses */
                uint8_t r0 = fn((uintptr_t)fake_mc_loc, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                if (r0 != 1 || g_mock_gr_calls != 1 || g_mock_gr_arg_err != 0 || fabsf(hit[7] - 0.25f) > 1e-4f) {
                    printf("GROUND_RAY_TEST_FAIL: local flat miss (r0=%u calls=%d err=%d)\n", r0, g_mock_gr_calls, g_mock_gr_arg_err);
                    ground_ray_fails++;
                }
                perfopt_ground_ray_set_frame(403);
                ray[0] = 50.40f; ray[1] = 1.53f;
                memset(hit, 0, sizeof(hit));
                uint8_t r1 = fn((uintptr_t)fake_mc_loc, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                if (r1 != 1 || g_mock_gr_calls != 1 || fabsf(hit[0] - 50.40f) > 1e-4f || fabsf(hit[7] - 0.28f) > 1e-4f) {
                    printf("GROUND_RAY_TEST_FAIL: local 0.20m hit failed (calls=%d)\n", g_mock_gr_calls);
                    ground_ray_fails++;
                }
                ray[0] = 50.65f;
                fn((uintptr_t)fake_mc_loc, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                if (g_mock_gr_calls != 2) {
                    printf("GROUND_RAY_TEST_FAIL: local 0.45m should miss (calls=%d)\n", g_mock_gr_calls);
                    ground_ray_fails++;
                }

                /* 2) Occluded AI: 0.90m XZ + 0.10m Y HITS @ +90f; |dy|=0.14m MISSES */
                perfopt_ground_ray_cache_reset();
                g_mock_gr_calls = 0;
                perfopt_ground_ray_set_frame(500);
                ray[0] = 70.0f; ray[1] = 1.50f; ray[2] = 10.0f;
                fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                perfopt_ground_ray_set_frame(590);
                ray[0] = 70.90f; ray[1] = 1.60f;
                fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                if (g_mock_gr_calls != 1) {
                    printf("GROUND_RAY_TEST_FAIL: occluded AI 0.90m/90f/dy0.10 should HIT (calls=%d)\n", g_mock_gr_calls);
                    ground_ray_fails++;
                }
                ray[1] = 1.64f;
                fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                if (g_mock_gr_calls != 2) {
                    printf("GROUND_RAY_TEST_FAIL: occluded AI dy=0.14 should MISS (calls=%d)\n", g_mock_gr_calls);
                    ground_ray_fails++;
                }

                /* 3) Slope planar projection for occluded AI (30 deg ramp ny=0.8660254, nz=0.5):
                 *    0.15m dz hits with exact planar y_new; visible AI stays strict 0.03m */
                ray[0] = 90.0f; ray[1] = 2.00f; ray[2] = -10.0f;
                g_mock_gr_ny = 0.8660254f; g_mock_gr_hit_y = 1.70f;
                fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL); /* calls=3 */
                ray[2] = -9.85f; /* dz = +0.15 <= 0.20 */
                memset(hit, 0, sizeof(hit));
                uint8_t r_gr_slope = fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                const float exp_y_gr = 1.70f - (0.5f * 0.15f) / 0.8660254f;
                if (r_gr_slope != 1 || g_mock_gr_calls != 3
                    || fabsf(hit[1] - exp_y_gr) > 1e-4f
                    || fabsf(hit[7] - (2.00f - exp_y_gr)) > 1e-4f)
                {
                    printf("GROUND_RAY_TEST_FAIL: occluded slope planar proj (r=%u calls=%d y=%.4f exp=%.4f)\n",
                           r_gr_slope, g_mock_gr_calls, hit[1], exp_y_gr);
                    ground_ray_fails++;
                }
                ray[2] = -9.75f; /* dz = 0.25 > 0.20 -> MISS */
                fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL); /* calls=4 */
                if (g_mock_gr_calls != 4) {
                    printf("GROUND_RAY_TEST_FAIL: occluded AI slope 0.25m miss (calls=%d)\n", g_mock_gr_calls);
                    ground_ray_fails++;
                }

                /* 4) Air miss (ret=0) never cached + ai_tier_hits > 0 */
                ray[0] = 110.0f; g_mock_gr_ret = 0;
                uint8_t r2 = fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                g_mock_gr_ret = 1;
                uint8_t r3 = fn((uintptr_t)fake_mc_occ, ray, 0.50f, 0.30f, 0.25f, hit, 0xCAFEBABE12345678ULL);
                uint64_t tier_hits = 0;
                perfopt_get_ground_ray_tier_hits(&tier_hits);
                if (r2 != 0 || r3 != 1 || g_mock_gr_calls != 6 || tier_hits < 2u) {
                    printf("GROUND_RAY_TEST_FAIL: air/tier_hits (r2=%u r3=%u calls=%d tier=%llu)\n",
                           r2, r3, g_mock_gr_calls, (unsigned long long)tier_hits);
                    ground_ray_fails++;
                }

                perfopt_ground_ray_hook_uninstall();
                perfopt_bot_late_clear_bots();
                if (memcmp(page, kGrPro, 10u) != 0 || perfopt_ground_ray_hook_is_installed() != 0) {
                    printf("GROUND_RAY_TEST_FAIL: uninstall restore\n");
                    ground_ray_fails++;
                }
            }
            VirtualFree(page, 0, MEM_RELEASE);
        }
        printf("GROUND_RAY_HOOK_TEST_FAILS=%d\n", ground_ray_fails);
    }

    _aligned_free(px); _aligned_free(py); _aligned_free(pz); _aligned_free(pr);
    _aligned_free(flags); _aligned_free(aos); _aligned_free(tAos); _aligned_free(tAuto); _aligned_free(tAvx);

    return (mismatches == 0 && cache_fails == 0 && ray_fails == 0 && hook_fails == 0 && bot_ray_fails == 0 && overlap_hook_fails == 0 && ground_ray_fails == 0) ? 0 : 1;
}
