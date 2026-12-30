#include "tests/bench_common.h"

/* ============================================================================
 * Part 3: OverlapLn + AudioTick + PerfectCullingFence + UnityLightCount + UnityJobQueueFence + PatchUtil + CamOverlap + TrigAiStatic + LimitMotionXZ
 * ============================================================================ */

int perfopt_run_part3_audio_culling_unity_fences(void) {
    int iter16_fails = 0;
    {
        /* Allocate near executable page so 32-bit E9 jumps reach hooks cleanly */
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
        const uintptr_t anchor = (uintptr_t)&mock_ovln_body;
        const uintptr_t base_try = (anchor & ~(gran - 1u));
        uint8_t* p16 = NULL;
        for (uintptr_t d = gran; d <= 0x40000000ULL; d += gran) {
            p16 = (uint8_t*)VirtualAlloc((LPVOID)(base_try - d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (p16 != NULL) break;
            p16 = (uint8_t*)VirtualAlloc((LPVOID)(base_try + d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (p16 != NULL) break;
        }
        if (p16 == NULL) {
            printf("ITER16_TEST_FAIL: alloc\n");
            iter16_fails++;
        } else {
            memset(p16, 0xCC, 4096u);

            /* --- 16A: OverlapLn 14B prologue + Local clear-only + AI bot cache --- */
            int ovln_fails = 0;
            {
                uint8_t* fn_ovln = p16;
                uint8_t* q = fn_ovln;
                static const uint8_t kOvlnPro[14] = {
                    0x48u, 0x89u, 0x74u, 0x24u, 0x20u,
                    0x55u, 0x57u, 0x41u, 0x56u,
                    0x48u, 0x8Du, 0x6Cu, 0x24u, 0xC9u
                };
                memcpy(q, kOvlnPro, 14u); q += 14u;
                /* Reverse prologue + tail-jmp mock_ovln_body */
                *q++ = 0x41u; *q++ = 0x5Eu; /* pop r14 */
                *q++ = 0x5Fu;               /* pop rdi */
                *q++ = 0x5Du;               /* pop rbp */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x74u; *q++ = 0x24u; *q++ = 0x20u;
                *q++ = 0xFFu; *q++ = 0x25u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
                uint64_t dst = (uint64_t)(uintptr_t)&mock_ovln_body;
                memcpy(q, &dst, 8u); q += 8u;
                FlushInstructionCache(GetCurrentProcess(), fn_ovln, (SIZE_T)(q - fn_ovln));

                typedef float (*MockOvlnFn)(uintptr_t, const MockVec3*, float, uint8_t*, const MockNullVec3*, uintptr_t);
                MockOvlnFn f_ov = (MockOvlnFn)(uintptr_t)fn_ovln;

                uint8_t fake_fc_local[0x100]; memset(fake_fc_local, 0, sizeof(fake_fc_local));
                uint8_t fake_fc_bot[0x100];   memset(fake_fc_bot, 0, sizeof(fake_fc_bot));
                const uintptr_t p_local = 0x2000001000ULL;
                const uintptr_t p_bot   = 0x2000002000ULL;
                *(uintptr_t*)(fake_fc_local + 0x30) = 0xDEAD0001ULL;
                *(uintptr_t*)(fake_fc_local + 0x80) = p_local;
                *(uintptr_t*)(fake_fc_bot + 0x30)   = 0xDEAD0002ULL;
                *(uintptr_t*)(fake_fc_bot + 0x80)   = p_bot;

                uintptr_t bp_arr[1] = { p_bot };
                uint8_t   bf_arr[1] = { 8u }; /* BOT_LATE_FLAG_AI */
                perfopt_bot_late_sync_bots(1, bp_arr, bf_arr);

                if (perfopt_ovln_hook_install((uintptr_t)fn_ovln, (uintptr_t)&mock_transform_get_up, 0x30, 0x80) != 1) {
                    printf("OVLN_TEST_FAIL: install\n"); ovln_fails++;
                } else {
                    perfopt_ovln_hook_set_params(3, 12);
                    perfopt_ovln_hook_set_frame(100);
                    g_mock_ovln_calls = 0; g_mock_get_up_calls = 0; g_mock_ovln_ret = 0.0f; g_mock_ovln_is_player = 0;
                    g_mock_up_vec.x = 0.0f; g_mock_up_vec.y = 0.0f; g_mock_up_vec.z = 1.0f;
                    MockNullVec3 no_dir = { 0, {0,0,0}, 0,0,0 };
                    MockVec3 pt = { 1.0f, 1.5f, 2.0f };
                    uint8_t isp = 9;

                    /* Local clear miss -> calls orig & get_up */
                    float r0 = f_ov((uintptr_t)fake_fc_local, &pt, 0.7f, &isp, &no_dir, 0);
                    if (r0 != 0.0f || g_mock_ovln_calls != 1 || g_mock_get_up_calls != 1) {
                        printf("OVLN_TEST_FAIL: local miss (calls=%d getup=%d)\n", g_mock_ovln_calls, g_mock_get_up_calls); ovln_fails++;
                    }
                    /* Local clear HIT within 1.5cm, 1.6deg, 3f */
                    perfopt_ovln_hook_set_frame(102);
                    pt.x = 1.01f;
                    g_mock_up_vec.x = 0.02f; g_mock_up_vec.z = 0.9998f; /* dot ~ 0.9998 >= 0.9996 */
                    f_ov((uintptr_t)fake_fc_local, &pt, 0.7f, &isp, &no_dir, 0);
                    if (g_mock_ovln_calls != 1) {
                        printf("OVLN_TEST_FAIL: local clear hit expected (calls=%d)\n", g_mock_ovln_calls); ovln_fails++;
                    }
                    /* Local move >1.5cm -> MISS, and wall hit (ret=0.35f) MUST NOT cache for local! */
                    pt.x = 1.03f; g_mock_ovln_ret = 0.35f; g_mock_ovln_is_player = 1;
                    float rw = f_ov((uintptr_t)fake_fc_local, &pt, 0.7f, &isp, &no_dir, 0); /* calls=2 */
                    float rw2 = f_ov((uintptr_t)fake_fc_local, &pt, 0.7f, &isp, &no_dir, 0); /* must miss -> calls=3 */
                    if (fabsf(rw - 0.35f) > 1e-4f || fabsf(rw2 - 0.35f) > 1e-4f || isp != 1 || g_mock_ovln_calls != 3) {
                        printf("OVLN_TEST_FAIL: local wall hit cached! (calls=%d isp=%u)\n", g_mock_ovln_calls, isp); ovln_fails++;
                    }
                    /* Local turn >1.6deg -> MISS */
                    g_mock_ovln_ret = 0.0f;
                    MockNullVec3 dirA = { 1, {0,0,0}, 0.0f, 0.0f, 1.0f };
                    MockNullVec3 dirB = { 1, {0,0,0}, 0.1f, 0.0f, 0.994987f };
                    f_ov((uintptr_t)fake_fc_local, &pt, 0.7f, &isp, &dirA, 0); /* calls=4 */
                    f_ov((uintptr_t)fake_fc_local, &pt, 0.7f, &isp, &dirB, 0); /* calls=5 */
                    if (g_mock_ovln_calls != 5) {
                        printf("OVLN_TEST_FAIL: local turn invalidation (calls=%d)\n", g_mock_ovln_calls); ovln_fails++;
                    }
                    /* AI bot caches even non-zero hit within 8cm, 5.7deg, 12f */
                    g_mock_ovln_ret = 0.25f; g_mock_ovln_is_player = 1;
                    perfopt_ovln_hook_set_frame(200);
                    pt.x = 5.0f;
                    f_ov((uintptr_t)fake_fc_bot, &pt, 0.7f, &isp, &dirA, 0); /* calls=6 */
                    perfopt_ovln_hook_set_frame(211);
                    pt.x = 5.06f; isp = 0;
                    MockNullVec3 dirBot = { 1, {0,0,0}, 0.07f, 0.0f, 0.997547f }; /* dot=0.9975 >= 0.995 */
                    float rb = f_ov((uintptr_t)fake_fc_bot, &pt, 0.7f, &isp, &dirBot, 0); /* HIT -> calls=6 */
                    if (fabsf(rb - 0.25f) > 1e-4f || isp != 1 || g_mock_ovln_calls != 6) {
                        printf("OVLN_TEST_FAIL: bot cache hit (calls=%d rb=%.2f isp=%u)\n", g_mock_ovln_calls, rb, isp); ovln_fails++;
                    }
                    perfopt_ovln_hook_uninstall();
                    if (memcmp(fn_ovln, kOvlnPro, 14u) != 0 || perfopt_ovln_hook_is_installed() != 0) {
                        printf("OVLN_TEST_FAIL: uninstall restore\n"); ovln_fails++;
                    }
                }
            }
            printf("OVLN_HOOK_TEST_FAILS=%d\n", ovln_fails);
            iter16_fails += ovln_fails;

            /* --- 16B: BetterSource.ManualUpdate 15B prologue budgeter --- */
            int audio_fails = 0;
            {
                uint8_t* fn_aud = p16 + 256;
                uint8_t* q = fn_aud;
                static const uint8_t kAudPro[15] = {
                    0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,
                    0x48u, 0x89u, 0x4Cu, 0x24u, 0x08u,
                    0x57u,
                    0x48u, 0x83u, 0xECu, 0x70u
                };
                memcpy(q, kAudPro, 15u); q += 15u;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x70u;
                *q++ = 0x5Fu;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x4Cu; *q++ = 0x24u; *q++ = 0x08u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x10u;
                *q++ = 0xFFu; *q++ = 0x25u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
                uint64_t dst = (uint64_t)(uintptr_t)&mock_audio_body;
                memcpy(q, &dst, 8u); q += 8u;
                FlushInstructionCache(GetCurrentProcess(), fn_aud, (SIZE_T)(q - fn_aud));

                typedef void (*MockAudFn)(uintptr_t);
                MockAudFn f_aud = (MockAudFn)(uintptr_t)fn_aud;

                uint8_t src[0x40]; memset(src, 0, sizeof(src));
                if (perfopt_audio_hook_install((uintptr_t)fn_aud, 0x10, 0x11, 0x12, 0x13) != 1) {
                    printf("AUDIO_TEST_FAIL: install\n"); audio_fails++;
                } else {
                    /* _needUpdate==0 -> skip 100% */
                    g_mock_audio_calls = 0;
                    for (uint32_t f = 0; f < 16; ++f) { perfopt_audio_hook_set_frame(f); f_aud((uintptr_t)src); }
                    if (g_mock_audio_calls != 0) { printf("AUDIO_TEST_FAIL: idle skip\n"); audio_fails++; }

                    /* _isFading==1 -> 100% execute */
                    src[0x10] = 1; src[0x11] = 1; src[0x13] = 1;
                    g_mock_audio_calls = 0;
                    for (uint32_t f = 0; f < 16; ++f) { perfopt_audio_hook_set_frame(f); f_aud((uintptr_t)src); }
                    if (g_mock_audio_calls != 16) { printf("AUDIO_TEST_FAIL: fade exec\n"); audio_fails++; }

                    /* _stopScheduled==1 -> 100% execute */
                    src[0x11] = 0; src[0x12] = 1;
                    g_mock_audio_calls = 0;
                    for (uint32_t f = 0; f < 16; ++f) { perfopt_audio_hook_set_frame(f); f_aud((uintptr_t)src); }
                    if (g_mock_audio_calls != 16) { printf("AUDIO_TEST_FAIL: stop exec\n"); audio_fails++; }

                    /* IsCulled==1 -> 1/8 execute (2/16) */
                    src[0x12] = 0; src[0x13] = 1;
                    g_mock_audio_calls = 0;
                    for (uint32_t f = 0; f < 16; ++f) { perfopt_audio_hook_set_frame(f); f_aud((uintptr_t)src); }
                    if (g_mock_audio_calls != 2) { printf("AUDIO_TEST_FAIL: culled expected 2/16 (got=%d)\n", g_mock_audio_calls); audio_fails++; }

                    /* Active non-culled -> 1/2 execute (8/16) */
                    src[0x13] = 0;
                    perfopt_audio_hook_set_active_half_rate(1);
                    g_mock_audio_calls = 0;
                    for (uint32_t f = 0; f < 16; ++f) { perfopt_audio_hook_set_frame(f); f_aud((uintptr_t)src); }
                    if (g_mock_audio_calls != 8) { printf("AUDIO_TEST_FAIL: active half expected 8/16 (got=%d)\n", g_mock_audio_calls); audio_fails++; }

                    /* active_half_rate=0 -> 100% execute */
                    perfopt_audio_hook_set_active_half_rate(0);
                    g_mock_audio_calls = 0;
                    for (uint32_t f = 0; f < 16; ++f) { perfopt_audio_hook_set_frame(f); f_aud((uintptr_t)src); }
                    if (g_mock_audio_calls != 16) { printf("AUDIO_TEST_FAIL: active full expected 16/16\n"); audio_fails++; }

                    perfopt_audio_hook_uninstall();
                    if (memcmp(fn_aud, kAudPro, 15u) != 0 || perfopt_audio_hook_is_installed() != 0) {
                        printf("AUDIO_TEST_FAIL: uninstall restore\n"); audio_fails++;
                    }
                }
            }
            printf("AUDIO_HOOK_TEST_FAILS=%d\n", audio_fails);
            iter16_fails += audio_fails;

            /* --- 16C: PerfectCulling UpdateSwitchQueuesMT TSO fence elision --- */
            int fence_fails = 0;
            {
                uint8_t* fn_cf = p16 + 512;
                memset(fn_cf, 0x90, 0x50);
                static const uint8_t kPat[8] = { 0x8Bu, 0x40u, 0x18u, 0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u };
                static const uint8_t kNop5[5] = { 0x0Fu, 0x1Fu, 0x44u, 0x00u, 0x00u };
                static const uint8_t kOrig5[5] = { 0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u };
                memcpy(fn_cf + 0x15, kPat, 8u);
                memcpy(fn_cf + 0x2D, kPat, 8u);

                if (perfopt_culling_fence_install((uintptr_t)fn_cf) != 1) {
                    printf("FENCE_TEST_FAIL: install\n"); fence_fails++;
                } else {
                    perfopt_culling_fence_set_enabled(1);
                    if (memcmp(fn_cf + 0x18, kNop5, 5u) != 0 || memcmp(fn_cf + 0x30, kNop5, 5u) != 0) {
                        printf("FENCE_TEST_FAIL: nop patch\n"); fence_fails++;
                    }
                    perfopt_culling_fence_set_enabled(0);
                    if (memcmp(fn_cf + 0x18, kOrig5, 5u) != 0 || memcmp(fn_cf + 0x30, kOrig5, 5u) != 0) {
                        printf("FENCE_TEST_FAIL: disable restore\n"); fence_fails++;
                    }
                    perfopt_culling_fence_set_enabled(1);
                    perfopt_culling_fence_uninstall();
                    if (memcmp(fn_cf + 0x18, kOrig5, 5u) != 0 || memcmp(fn_cf + 0x30, kOrig5, 5u) != 0 || perfopt_culling_fence_is_installed() != 0) {
                        printf("FENCE_TEST_FAIL: uninstall restore\n"); fence_fails++;
                    }
                }
            }
            printf("CULLING_FENCE_TEST_FAILS=%d\n", fence_fails);
            iter16_fails += fence_fails;

            VirtualFree(p16, 0, MEM_RELEASE);
        }
        printf("ITER16_HOOK_TEST_FAILS=%d\n", iter16_fails);
    }

    int iter18_fails = 0;
    {
        /* ============================================================================
         * 18A: UnityLightCountOpt (38B unique pattern + O(1) active count vs O(N) list)
         * 18B: UnityJobQueueFenceOpt (3x 21B steal patterns + 8B/16B atomic patching)
         * ============================================================================ */
        int light_fails = 0;
        typedef uint64_t (*LightMockFn)(uintptr_t mgr);
        typedef struct MockLightNode {
            uintptr_t prev;
            uintptr_t next;
        } MockLightNode;
        struct {
            uintptr_t prev;
            uintptr_t next;
            uint64_t pad0;
            uint32_t pad1;
            uint32_t active_count;
        } mock_mgr;
        MockLightNode nodes[5];
        mock_mgr.prev = (uintptr_t)&nodes[4];
        mock_mgr.next = (uintptr_t)&nodes[0];
        mock_mgr.active_count = 42u;
        for (int i = 0; i < 5; ++i) {
            nodes[i].prev = (i == 0) ? (uintptr_t)&mock_mgr : (uintptr_t)&nodes[i - 1];
            nodes[i].next = (i == 4) ? (uintptr_t)&mock_mgr : (uintptr_t)&nodes[i + 1];
        }

        uint8_t* p18a = (uint8_t*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p18a == NULL) {
            printf("UNITY_LIGHT_TEST_FAIL: VirtualAlloc failed\n");
            light_fails++;
        } else {
            memset(p18a, 0xCC, 4096);
            /* Fail-closed on empty buffer */
            if (perfopt_unity_light_count_install((uintptr_t)p18a, 256u) != 0) {
                printf("UNITY_LIGHT_TEST_FAIL: expected fail-closed on empty buffer\n");
                light_fails++;
            }
            /* Build callable mock starting at +0x17; 38B pattern sits at +0x20 (= 16B aligned, matching 0x18143AEA0) */
            uint8_t* fn = p18a + 0x17;
            const uint8_t prolog[8] = { 0x56u, 0x41u, 0x54u, 0x48u, 0x89u, 0xC8u, 0x45u, 0x31u };
            /* Wait: xor r12d, r12d is 3 bytes (45 31 E4); push rbx unused; align cleanly: */
            /* 0..0: 56 (push rsi), 1..2: 41 54 (push r12), 3..5: 48 89 C8 (mov rax, rcx), 6..8: 45 31 E4 (xor r12d, r12d) -> site at fn+9! */
            (void)prolog;
            fn[0] = 0x56u;
            fn[1] = 0x41u; fn[2] = 0x54u;
            fn[3] = 0x48u; fn[4] = 0x89u; fn[5] = 0xC8u;
            fn[6] = 0x45u; fn[7] = 0x31u; fn[8] = 0xE4u;
            uint8_t* site = fn + 9;
            static const uint8_t kPatPre[29] = {
                0x41u, 0x8Bu, 0xF4u,
                0x48u, 0x8Bu, 0x48u, 0x08u,
                0x48u, 0x3Bu, 0xC8u,
                0x74u, 0x10u,
                0x0Fu, 0x1Fu, 0x40u, 0x00u,
                0x48u, 0x8Bu, 0x49u, 0x08u,
                0x48u, 0xFFu, 0xC6u,
                0x48u, 0x3Bu, 0xC8u,
                0x75u, 0xF4u,
                0xE8u
            };
            memcpy(site, kPatPre, 29u);
            const int32_t rel_ret = 44 - 33; /* call from site+28 (next=site+33) -> site+44 ret */
            memcpy(site + 29, &rel_ret, 4u);
            static const uint8_t kPatSuf[5] = { 0x48u, 0x85u, 0xF6u, 0x75u, 0x24u };
            memcpy(site + 33, kPatSuf, 5u);
            static const uint8_t kEpilog[7] = { 0x48u, 0x89u, 0xF0u, 0x41u, 0x5Cu, 0x5Eu, 0xC3u }; /* mov rax, rsi; pop r12; pop rsi; ret */
            memcpy(site + 38, kEpilog, 7u);
            site[44] = 0xC3u; /* wait: kEpilog is 7 bytes (38..44), so place E8 ret target at site+45! Fix rel_ret: */
            const int32_t rel_ret2 = 45 - 33;
            memcpy(site + 29, &rel_ret2, 4u);
            site[45] = 0xC3u;
            memcpy(site + 74, kEpilog, 7u); /* jne +0x24 from site+38 lands at site+74 */

            /* Duplicate pattern check in upper half */
            memcpy(p18a + 0x800, site, 38u);
            if (perfopt_unity_light_count_install((uintptr_t)p18a, 4096u) != 0) {
                printf("UNITY_LIGHT_TEST_FAIL: expected fail-closed on duplicate match\n");
                light_fails++;
            }
            memset(p18a + 0x800, 0xCC, 38u);

            if (perfopt_unity_light_count_install((uintptr_t)p18a, 4096u) != 1 || perfopt_unity_light_count_get_site() != (uintptr_t)site) {
                printf("UNITY_LIGHT_TEST_FAIL: install failed\n");
                light_fails++;
            } else {
                LightMockFn mock_fn = (LightMockFn)(uintptr_t)fn;
                uint64_t r0 = mock_fn((uintptr_t)&mock_mgr);
                if (r0 != 5ULL || perfopt_unity_light_count_is_patched() != 0) {
                    printf("UNITY_LIGHT_TEST_FAIL: unpatched expected 5, got %llu\n", (unsigned long long)r0);
                    light_fails++;
                }
                perfopt_unity_light_count_set_enabled(1);
                uint64_t r1 = mock_fn((uintptr_t)&mock_mgr);
                if (r1 != 42ULL || perfopt_unity_light_count_is_patched() != 1) {
                    printf("UNITY_LIGHT_TEST_FAIL: patched expected 42, got %llu\n", (unsigned long long)r1);
                    light_fails++;
                }
                perfopt_unity_light_count_set_enabled(0);
                uint64_t r2 = mock_fn((uintptr_t)&mock_mgr);
                if (r2 != 5ULL || perfopt_unity_light_count_is_patched() != 0) {
                    printf("UNITY_LIGHT_TEST_FAIL: disabled expected 5, got %llu\n", (unsigned long long)r2);
                    light_fails++;
                }
                perfopt_unity_light_count_set_enabled(1);
                perfopt_unity_light_count_uninstall();
                if (perfopt_unity_light_count_is_installed() != 0 || mock_fn((uintptr_t)&mock_mgr) != 5ULL) {
                    printf("UNITY_LIGHT_TEST_FAIL: uninstall did not restore cleanly\n");
                    light_fails++;
                }
            }
            VirtualFree(p18a, 0, MEM_RELEASE);
        }
        printf("UNITY_LIGHT_TEST_FAILS=%d\n", light_fails);
        iter18_fails += light_fails;

        int jfence_fails = 0;
        uint8_t* p18b = (uint8_t*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p18b == NULL) {
            printf("UNITY_JOB_FENCE_TEST_FAIL: VirtualAlloc failed\n");
            jfence_fails++;
        } else {
            static const uint8_t kS0[21] = {
                0x4Du, 0x8Bu, 0x9Du, 0x80u, 0x00u, 0x00u, 0x00u, 0x90u,
                0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u,
                0x49u, 0x8Bu, 0xB5u, 0xC0u, 0x00u, 0x00u, 0x00u, 0x90u
            };
            static const uint8_t kS1[21] = {
                0x48u, 0x8Bu, 0xB2u, 0x80u, 0x00u, 0x00u, 0x00u, 0x90u,
                0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u,
                0x4Cu, 0x8Bu, 0x9Au, 0xC0u, 0x00u, 0x00u, 0x00u, 0x90u
            };
            static const uint8_t kS2[21] = {
                0x4Cu, 0x8Bu, 0x9Eu, 0x80u, 0x00u, 0x00u, 0x00u, 0x90u,
                0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u,
                0x4Cu, 0x8Bu, 0x86u, 0xC0u, 0x00u, 0x00u, 0x00u, 0x90u
            };
            static const uint8_t kOrig5[5] = { 0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u };
            static const uint8_t kNop5[5]  = { 0x0Fu, 0x1Fu, 0x44u, 0x00u, 0x00u };
            memset(p18b, 0xA5, 4096);
            /* Only 2 of 3 patterns -> must fail closed */
            memcpy(p18b + 0x1C, kS0, 21u); /* fence at +0x24 (0x24 & 15 == 4 -> crosses 8B boundary -> tests 16B cmpxchg16b) */
            memcpy(p18b + 0x50, kS1, 21u); /* fence at +0x58 (aligned 8B -> tests 8B CAS) */
            if (perfopt_unity_job_fence_install((uintptr_t)p18b, 4096u) != 0) {
                printf("UNITY_JOB_FENCE_TEST_FAIL: partial patterns should fail closed\n");
                jfence_fails++;
            }
            memcpy(p18b + 0x90, kS2, 21u); /* fence at +0x98 */
            /* Duplicate check */
            memcpy(p18b + 0x200, kS1, 21u);
            if (perfopt_unity_job_fence_install((uintptr_t)p18b, 4096u) != 0) {
                printf("UNITY_JOB_FENCE_TEST_FAIL: duplicate pattern should fail closed\n");
                jfence_fails++;
            }
            memset(p18b + 0x200, 0xA5, 21u);

            if (perfopt_unity_job_fence_install((uintptr_t)p18b, 4096u) != 1) {
                printf("UNITY_JOB_FENCE_TEST_FAIL: install failed\n");
                jfence_fails++;
            } else {
                uintptr_t s0 = 0, s1 = 0, s2 = 0;
                perfopt_unity_job_fence_get_sites(&s0, &s1, &s2);
                if (s0 != (uintptr_t)(p18b + 0x24) || s1 != (uintptr_t)(p18b + 0x58) || s2 != (uintptr_t)(p18b + 0x98)) {
                    printf("UNITY_JOB_FENCE_TEST_FAIL: unexpected sites\n");
                    jfence_fails++;
                }
                perfopt_unity_job_fence_set_enabled(1);
                if (perfopt_unity_job_fence_is_patched() != 1
                    || memcmp(p18b + 0x24, kNop5, 5u) != 0
                    || memcmp(p18b + 0x58, kNop5, 5u) != 0
                    || memcmp(p18b + 0x98, kNop5, 5u) != 0
                    || p18b[0x23] != 0x90u || p18b[0x29] != 0x49u
                    || p18b[0x57] != 0x90u || p18b[0x5D] != 0x4Cu) {
                    printf("UNITY_JOB_FENCE_TEST_FAIL: NOP5 patch or neighbor corruption\n");
                    jfence_fails++;
                }
                perfopt_unity_job_fence_set_enabled(0);
                if (perfopt_unity_job_fence_is_patched() != 0
                    || memcmp(p18b + 0x24, kOrig5, 5u) != 0
                    || memcmp(p18b + 0x58, kOrig5, 5u) != 0
                    || memcmp(p18b + 0x98, kOrig5, 5u) != 0) {
                    printf("UNITY_JOB_FENCE_TEST_FAIL: disable restore failed\n");
                    jfence_fails++;
                }
                perfopt_unity_job_fence_set_enabled(1);
                perfopt_unity_job_fence_uninstall();
                if (perfopt_unity_job_fence_is_installed() != 0
                    || memcmp(p18b + 0x24, kOrig5, 5u) != 0
                    || memcmp(p18b + 0x58, kOrig5, 5u) != 0
                    || memcmp(p18b + 0x98, kOrig5, 5u) != 0) {
                    printf("UNITY_JOB_FENCE_TEST_FAIL: uninstall restore failed\n");
                    jfence_fails++;
                }
            }
            VirtualFree(p18b, 0, MEM_RELEASE);
        }
        printf("UNITY_JOB_FENCE_TEST_FAILS=%d\n", jfence_fails);
        iter18_fails += jfence_fails;
    }

    int iter19_fails = 0;
    {
        /* ============================================================================
         * Iter 19 Unit Tests:
         *  - perfopt_patch_util (8B/16B atomic CAS + rw patch/unpatch + E8 helpers)
         *  - #20 (19A): Swept-sphere containment + CameraState.CalculateSafePosition hook
         *  - #21 (19B): AI Bot Static-Pose Trigger Searcher gate (4 cm, max_age=32, 1/8 >8m)
         * ============================================================================ */
        int patch_util_fails = 0;
        {
            uint8_t* pbuf = (uint8_t*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (pbuf == NULL) {
                printf("PATCH_UTIL_TEST_FAIL: alloc\n");
                patch_util_fails++;
            } else {
                memset(pbuf, 0xCC, 4096);
                static const uint8_t kOrig[8]  = { 0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u };
                static const uint8_t kPat8[8]  = { 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xEEu, 0xFFu, 0x12u, 0x34u };
                static const uint8_t kPat5[5]  = { 0x0Fu, 0x1Fu, 0x44u, 0x00u, 0x00u };
                uint8_t saved[8] = { 0 };
                /* RW patch/unpatch */
                memcpy(pbuf + 0x10, kOrig, 8u);
                if (!perfopt_patch_bytes_rw((uintptr_t)(pbuf + 0x10), kPat8, 8u, saved)
                    || memcmp(saved, kOrig, 8u) != 0 || memcmp(pbuf + 0x10, kPat8, 8u) != 0) {
                    printf("PATCH_UTIL_TEST_FAIL: rw patch\n");
                    patch_util_fails++;
                }
                perfopt_unpatch_bytes_rw((uintptr_t)(pbuf + 0x10), saved, 8u);
                if (memcmp(pbuf + 0x10, kOrig, 8u) != 0) {
                    printf("PATCH_UTIL_TEST_FAIL: rw unpatch\n");
                    patch_util_fails++;
                }
                /* 8B atomic CAS (aligned inside 8B slot) */
                memcpy(pbuf + 0x20, kOrig, 8u);
                if (!perfopt_patch_bytes_atomic((uintptr_t)(pbuf + 0x20), kPat8, 8u, 1)
                    || memcmp(pbuf + 0x20, kPat8, 8u) != 0) {
                    printf("PATCH_UTIL_TEST_FAIL: atomic 8B\n");
                    patch_util_fails++;
                }
                /* 16B atomic cmpxchg16b (crosses 8B boundary: +0x34..+0x39 within [0x30..0x40)) */
                memcpy(pbuf + 0x34, kOrig, 5u);
                if (!perfopt_patch_bytes_atomic((uintptr_t)(pbuf + 0x34), kPat5, 5u, 1)
                    || memcmp(pbuf + 0x34, kPat5, 5u) != 0
                    || pbuf[0x33] != 0xCCu || pbuf[0x39] != 0xCCu) {
                    printf("PATCH_UTIL_TEST_FAIL: atomic 16B\n");
                    patch_util_fails++;
                }
                /* Cross-16B boundary with require_atomic=1 must fail closed; require_atomic=0 succeeds */
                if (perfopt_patch_bytes_atomic((uintptr_t)(pbuf + 0x4D), kPat5, 5u, 1) != 0) {
                    printf("PATCH_UTIL_TEST_FAIL: cross-16B require_atomic should fail\n");
                    patch_util_fails++;
                }
                if (perfopt_patch_bytes_atomic((uintptr_t)(pbuf + 0x4D), kPat5, 5u, 0) == 0
                    || memcmp(pbuf + 0x4D, kPat5, 5u) != 0) {
                    printf("PATCH_UTIL_TEST_FAIL: cross-16B fallback failed\n");
                    patch_util_fails++;
                }
                VirtualFree(pbuf, 0, MEM_RELEASE);
            }
        }
        printf("PATCH_UTIL_TEST_FAILS=%d\n", patch_util_fails);
        iter19_fails += patch_util_fails;

        /* Test #20 (19A): CameraState swept-sphere containment & camera callsite hook */
        int cam_fails = 0;
        {
            struct { uint64_t a; uint64_t b; float c; uint32_t d; uintptr_t arr; int32_t cnt; float halo; } ceCamObj;
            uint8_t col0[0x20]; memset(col0, 0, sizeof(col0)); *(uintptr_t*)(col0 + 0x10) = 0x12345ULL;
            uint8_t arr_buf[0x30]; memset(arr_buf, 0, sizeof(arr_buf));
            *(uintptr_t*)(arr_buf + 0x20) = (uintptr_t)col0;
            ceCamObj.arr = (uintptr_t)arr_buf;
            ceCamObj.cnt = 1;
            ceCamObj.halo = 0.05f;

            uint8_t* p19a = NULL;
            const uintptr_t tgt_ce = (uintptr_t)&mock_ce_refresh;
            for (uintptr_t d = 0x200000ULL; d <= 0x20000000ULL; d += 0x10000ULL) {
                uintptr_t base_try = (tgt_ce > d) ? (tgt_ce - d) : (tgt_ce + d);
                p19a = (uint8_t*)VirtualAlloc((LPVOID)base_try, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                if (p19a != NULL) break;
            }
            if (p19a == NULL) {
                printf("CAM_OVERLAP_TEST_FAIL: alloc\n");
                cam_fails++;
            } else {
                memset(p19a, 0xCC, 4096u);
                /* Function 0 at p19a+0 (main CE site) */
                uint8_t* f0 = p19a;
                *f0++ = 0x48u; *f0++ = 0x83u; *f0++ = 0xECu; *f0++ = 0x28u;
                *f0++ = 0x49u; *f0++ = 0xB9u; { uint64_t mi = 0x1122334455667788ULL; memcpy(f0, &mi, 8); } f0 += 8;
                uint8_t* cs0 = f0;
                int32_t rel0 = (int32_t)((intptr_t)tgt_ce - (intptr_t)(cs0 + 5));
                *f0++ = 0xE8u; memcpy(f0, &rel0, 4); f0 += 4;
                *f0++ = 0x48u; *f0++ = 0x83u; *f0++ = 0xC4u; *f0++ = 0x28u; *f0++ = 0xC3u;

                /* Function 1 at p19a+256 (CameraState.CalculateSafePosition mock at offset +0x220 inside fn? Use +0x20 for test) */
                uint8_t* cam_fn = p19a + 256;
                uint8_t* q = cam_fn + 0x20;
                memset(cam_fn, 0x90, 0x20);
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x28u;
                *q++ = 0x49u; *q++ = 0xB9u; { uint64_t mi = 0x1122334455667788ULL; memcpy(q, &mi, 8); } q += 8;
                uint8_t* cs_cam = q;
                uint32_t off_cam = (uint32_t)(cs_cam - cam_fn);
                int32_t rel_cam = (int32_t)((intptr_t)tgt_ce - (intptr_t)(cs_cam + 5));
                *q++ = 0xE8u; memcpy(q, &rel_cam, 4); q += 4;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x28u; *q++ = 0xC3u;
                uint8_t orig_cam5[5]; memcpy(orig_cam5, cs_cam, 5u);
                FlushInstructionCache(GetCurrentProcess(), p19a, 512u);

                typedef void (*CeCallFn)(uintptr_t, const float*, const float*);
                CeCallFn fn_main = (CeCallFn)(uintptr_t)p19a;
                CeCallFn fn_cam  = (CeCallFn)(uintptr_t)cam_fn;

                uintptr_t cb_arr[1] = { (uintptr_t)p19a };
                uint32_t ss_arr[1] = { (uint32_t)(cs0 - p19a) - 2u };
                uint32_t se_arr[1] = { (uint32_t)(cs0 - p19a) + 4u };
                if (perfopt_overlap_ce_hook_install(cb_arr, ss_arr, se_arr, 1, tgt_ce,
                        (int32_t)((uintptr_t)&ceCamObj.arr - (uintptr_t)&ceCamObj),
                        (int32_t)((uintptr_t)&ceCamObj.cnt - (uintptr_t)&ceCamObj),
                        (int32_t)((uintptr_t)&ceCamObj.halo - (uintptr_t)&ceCamObj),
                        0x20, 0x10) != 1) {
                    printf("CAM_OVERLAP_TEST_FAIL: base install\n");
                    cam_fails++;
                } else if (perfopt_overlap_ce_cam_hook_install((uintptr_t)cam_fn, off_cam - 4u, off_cam + 4u) != 1
                           || perfopt_overlap_ce_cam_hook_is_installed() != 1) {
                    printf("CAM_OVERLAP_TEST_FAIL: cam install\n");
                    cam_fails++;
                } else {
                    perfopt_overlap_cache_reset();
                    perfopt_overlap_set_frame(500);
                    perfopt_overlap_ce_hook_set_params(16, 0.28f);
                    perfopt_overlap_ce_cam_hook_set_enabled(1);
                    perfopt_overlap_ce_hook_set_enabled(1);

                    g_mock_ce_calls = 0; g_mock_ce_arg_err = 0;
                    /* 1) Small motion (0.02m): miss then hit */
                    float pos[3] = { 1.0f, 2.0f, 3.0f };
                    float mot_s[3] = { 0.02f, 0.0f, 0.0f };
                    fn_main((uintptr_t)&ceCamObj, pos, mot_s); /* miss -> calls=1 */
                    fn_main((uintptr_t)&ceCamObj, pos, mot_s); /* hit -> calls=1 */
                    if (g_mock_ce_calls != 1) {
                        printf("CAM_OVERLAP_TEST_FAIL: small motion hit failed (calls=%d)\n", g_mock_ce_calls);
                        cam_fails++;
                    }
                    /* 2) Constant camera arm (mot = 0.60m -> half_len=0.30m): first miss, slight shift (0.05m) hits! */
                    float cpos[3] = { 50.0f, 1.8f, 20.0f };
                    float cmot[3] = { 0.60f, 0.0f, 0.0f }; /* half_len = 0.30 */
                    perfopt_overlap_cache_reset();
                    g_mock_ce_calls = 0;
                    fn_cam((uintptr_t)&ceCamObj, cpos, cmot); /* miss -> calls=1, stores half_len=0.30 */
                    cpos[0] = 50.05f;
                    fn_cam((uintptr_t)&ceCamObj, cpos, cmot); /* mid shift=0.05 <= 0.28, half_len=0.30 -> HIT! */
                    if (g_mock_ce_calls != 1) {
                        printf("CAM_OVERLAP_TEST_FAIL: constant camera arm should HIT (calls=%d)\n", g_mock_ce_calls);
                        cam_fails++;
                    }
                    /* 3) Camera arm grows past slack (half_len increases by +0.30m > 0.28m): slack < 0 -> MUST MISS! */
                    float cmot_big[3] = { 1.20f, 0.0f, 0.0f }; /* half_len = 0.60 -> extra_r=0.30 -> slack=-0.02 -> miss! */
                    float cpos_same_mid[3] = { 49.75f, 1.8f, 20.0f }; /* same midpoint as (50.05 + 0.30) */
                    fn_cam((uintptr_t)&ceCamObj, cpos_same_mid, cmot_big);
                    if (g_mock_ce_calls != 2) {
                        printf("CAM_OVERLAP_TEST_FAIL: growing arm > slack must MISS (calls=%d)\n", g_mock_ce_calls);
                        cam_fails++;
                    }
                    /* 4) Midpoint shift past slack -> MUST MISS! */
                    float cpos_far[3] = { 55.0f, 1.8f, 20.0f };
                    fn_cam((uintptr_t)&ceCamObj, cpos_far, cmot);
                    if (g_mock_ce_calls != 3) {
                        printf("CAM_OVERLAP_TEST_FAIL: midpoint shift > slack must MISS (calls=%d)\n", g_mock_ce_calls);
                        cam_fails++;
                    }
                    /* 5) Independent cam_enabled=0 bypasses camera calls even with main CE enabled */
                    perfopt_overlap_ce_cam_hook_set_enabled(0);
                    fn_cam((uintptr_t)&ceCamObj, cpos_far, cmot); /* must execute orig -> calls=4 */
                    if (g_mock_ce_calls != 4 || perfopt_overlap_ce_cam_hook_is_enabled() != 0) {
                        printf("CAM_OVERLAP_TEST_FAIL: cam_enabled=0 bypass failed (calls=%d)\n", g_mock_ce_calls);
                        cam_fails++;
                    }
                    /* Check cam stats */
                    uint64_t ch = 0, cm = 0; uintptr_t csite = 0;
                    perfopt_overlap_ce_cam_hook_get_stats(&ch, &cm, &csite);
                    if (ch != 1u || cm != 4u || csite != (uintptr_t)cs_cam) {
                        printf("CAM_OVERLAP_TEST_FAIL: stats mismatch (hits=%llu misses=%llu)\n",
                               (unsigned long long)ch, (unsigned long long)cm);
                        cam_fails++;
                    }
                    perfopt_overlap_ce_hook_uninstall();
                    if (perfopt_overlap_ce_cam_hook_is_installed() != 0 || memcmp(cs_cam, orig_cam5, 5u) != 0) {
                        printf("CAM_OVERLAP_TEST_FAIL: uninstall did not restore cam site\n");
                        cam_fails++;
                    }
                }
                VirtualFree(p19a, 0, MEM_RELEASE);
            }
        }
        printf("CAM_OVERLAP_TEST_FAILS=%d\n", cam_fails);
        iter19_fails += cam_fails;

        /* Test #21 (19B): AI Bot Static-Pose Trigger Searcher gate */
        int ai_trig_fails = 0;
        {
            uint8_t* p19b = NULL;
            const uintptr_t tgt_t = (uintptr_t)&mock_trig_cb;
            for (uintptr_t d = 0x200000ULL; d <= 0x20000000ULL; d += 0x10000ULL) {
                uintptr_t base_try = (tgt_t > d) ? (tgt_t - d) : (tgt_t + d);
                p19b = (uint8_t*)VirtualAlloc((LPVOID)base_try, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                if (p19b != NULL) break;
            }
            if (p19b == NULL) {
                printf("TRIG_AI_STATIC_TEST_FAIL: alloc\n");
                ai_trig_fails++;
            } else {
                memset(p19b, 0xCC, 4096u);
                uint8_t* q = p19b;
                static const uint8_t kTrigPro[10] = { 0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u, 0x57u, 0x48u, 0x83u, 0xECu, 0x20u };
                memcpy(q, kTrigPro, 10u); q += 10u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u; /* mov rbx, rcx */
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x20u;
                *q++ = 0x5Fu;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x08u;
                *q++ = 0xFFu; *q++ = 0x25u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
                uint64_t dst = (uint64_t)tgt_t;
                memcpy(q, &dst, 8u); q += 8u;
                FlushInstructionCache(GetCurrentProcess(), p19b, (SIZE_T)(q - p19b));

                typedef void (*MockTrigFn)(uintptr_t, float, uint8_t);
                MockTrigFn fn_trig = (MockTrigFn)(uintptr_t)p19b;

                struct { uint64_t pad0; uintptr_t mc; } bot_p, loc_p;
                struct { uint64_t pad0; float prev_pos[3]; float rot[2]; float pose; } bot_mc, loc_mc;
                memset(&bot_mc, 0, sizeof(bot_mc));
                memset(&loc_mc, 0, sizeof(loc_mc));
                bot_p.mc = (uintptr_t)&bot_mc;
                loc_p.mc = (uintptr_t)&loc_mc;
                bot_mc.prev_pos[0] = 10.0f; bot_mc.prev_pos[1] = 0.0f; bot_mc.prev_pos[2] = 5.0f;
                loc_mc.prev_pos[0] = 20.0f; loc_mc.prev_pos[1] = 0.0f; loc_mc.prev_pos[2] = 5.0f;

                const int off_mc = (int)((uintptr_t)&bot_p.mc - (uintptr_t)&bot_p);
                const int off_pos = (int)((uintptr_t)&bot_mc.prev_pos - (uintptr_t)&bot_mc);
                const int off_rot = (int)((uintptr_t)&bot_mc.rot - (uintptr_t)&bot_mc);
                const int off_pose = (int)((uintptr_t)&bot_mc.pose - (uintptr_t)&bot_mc);

                /* Visible non-combat >8m AI bot (AI | DIST_GT_8M = 12), bucket=0 */
                uintptr_t ptrs[1] = { (uintptr_t)&bot_p };
                uint8_t flgs[1] = { 0x0Cu }; /* AI | DIST_GT_8M */
                perfopt_bot_late_sync_bots(1, ptrs, flgs);

                if (perfopt_trig_budget_hook_install((uintptr_t)p19b) != 1) {
                    printf("TRIG_AI_STATIC_TEST_FAIL: install\n");
                    ai_trig_fails++;
                } else {
                    perfopt_trig_budget_hook_set_local_half_rate(0);
                    perfopt_trig_budget_hook_set_local_static(6, off_mc, off_pos, off_rot, off_pose);
                    perfopt_trig_budget_hook_set_ai_static_max_age(32);

                    /* 1) Stationary AI over 40 frames (0..39): strides at 0,8,16,24,32; age=8,16,24,32 skip; age=40? At f=0 runs, f=8/16/24/32 hit static skip -> only 1 call in f=0..32! */
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f <= 32u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_trig((uintptr_t)&bot_p, 1.0f, 1u);
                    }
                    uint64_t ai_skip = 0;
                    perfopt_trig_budget_hook_get_ai_static_stats(&ai_skip);
                    if (g_mock_trig_calls != 1 || ai_skip != 4u) {
                        printf("TRIG_AI_STATIC_TEST_FAIL: stationary AI expected 1 exec + 4 static skips in 0..32 (calls=%d skip=%llu)\n",
                               g_mock_trig_calls, (unsigned long long)ai_skip);
                        ai_trig_fails++;
                    }
                    /* 2) Age expires at f=40 (age=40 > 32) -> executes! */
                    perfopt_bot_late_set_frame(40u);
                    fn_trig((uintptr_t)&bot_p, 1.0f, 1u);
                    if (g_mock_trig_calls != 2) {
                        printf("TRIG_AI_STATIC_TEST_FAIL: AI age expiry at f=40 failed (calls=%d)\n", g_mock_trig_calls);
                        ai_trig_fails++;
                    }
                    /* 3) Move > 4 cm -> executes on next stride frame (f=48)! */
                    bot_mc.prev_pos[0] += 0.10f;
                    perfopt_bot_late_set_frame(48u);
                    fn_trig((uintptr_t)&bot_p, 1.0f, 1u);
                    if (g_mock_trig_calls != 3) {
                        printf("TRIG_AI_STATIC_TEST_FAIL: AI >4cm move failed to trigger exec (calls=%d)\n", g_mock_trig_calls);
                        ai_trig_fails++;
                    }
                    /* 4) max_age=0 disables AI static gate & reverts stride to 1/4 -> f=48,52,56,60 all execute */
                    perfopt_trig_budget_hook_set_ai_static_max_age(0);
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 48u; f <= 60u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_trig((uintptr_t)&bot_p, 1.0f, 1u);
                    }
                    if (g_mock_trig_calls != 4 || perfopt_trig_budget_hook_get_ai_static_max_age() != 0) {
                        printf("TRIG_AI_STATIC_TEST_FAIL: max_age=0 expected 4/13 calls (calls=%d)\n", g_mock_trig_calls);
                        ai_trig_fails++;
                    }
                    /* 5) Verify AI table does not touch local player 17A tracking */
                    perfopt_trig_budget_hook_set_ai_static_max_age(32);
                    g_mock_trig_calls = 0;
                    perfopt_bot_late_set_frame(100u);
                    fn_trig((uintptr_t)&loc_p, 1.0f, 1u); /* local executes */
                    perfopt_bot_late_set_frame(101u);
                    fn_trig((uintptr_t)&loc_p, 1.0f, 1u); /* local skips (static) */
                    loc_mc.prev_pos[0] += 0.10f;
                    perfopt_bot_late_set_frame(102u);
                    fn_trig((uintptr_t)&loc_p, 1.0f, 1u); /* local moves -> executes */
                    if (g_mock_trig_calls != 2) {
                        printf("TRIG_AI_STATIC_TEST_FAIL: local 17A isolation check (calls=%d)\n", g_mock_trig_calls);
                        ai_trig_fails++;
                    }

                    perfopt_trig_budget_hook_uninstall();
                    perfopt_bot_late_clear_bots();
                    if (memcmp(p19b, kTrigPro, 10u) != 0) {
                        printf("TRIG_AI_STATIC_TEST_FAIL: uninstall restore\n");
                        ai_trig_fails++;
                    }
                }
                VirtualFree(p19b, 0, MEM_RELEASE);
            }
        }
        printf("TRIG_AI_STATIC_TEST_FAILS=%d\n", ai_trig_fails);
        iter19_fails += ai_trig_fails;
    }

    int iter20_fails = 0;
    {
        /* Test #22 (20A): LimitMotionXZ 11B prologue AI strider */
        int lm_fails = 0;
        const uintptr_t tgt_lm = (uintptr_t)&mock_limit_motion_xz;
        uint8_t* p20 = NULL;
        for (uintptr_t d = 0x200000ULL; d <= 0x20000000ULL; d += 0x10000ULL) {
            uintptr_t base_try = (tgt_lm > d) ? (tgt_lm - d) : (tgt_lm + d);
            p20 = (uint8_t*)VirtualAlloc((LPVOID)base_try, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (p20 != NULL) break;
        }
        if (p20 == NULL) {
            printf("LIMIT_MOTION_TEST_FAIL: alloc\n");
            lm_fails++;
        } else {
            memset(p20, 0xCC, 4096u);
            static const uint8_t kLmPro[11] = { 0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u, 0x48u, 0x89u, 0x74u, 0x24u, 0x18u, 0x57u };
            static const uint8_t kSigBytes[23] = {
                0x48u, 0x8Bu, 0x5Fu, 0x40u,
                0xF2u, 0x0Fu, 0x11u, 0x9Fu, 0x44u, 0x03u, 0x00u, 0x00u,
                0x48u, 0x8Bu, 0x9Bu, 0x58u, 0x07u, 0x00u, 0x00u,
                0x83u, 0x7Bu, 0x4Cu, 0x01u
            };
            uint8_t* q = p20;
            memcpy(q, kLmPro, 11u); q += 11u;
            *q++ = 0xEBu; *q++ = 23u;
            memcpy(q, kSigBytes, 23u); q += 23u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x30u;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x44u; *q++ = 0x24u; *q++ = 0x60u;
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x44u; *q++ = 0x24u; *q++ = 0x20u;
            *q++ = 0x48u; *q++ = 0xB8u; memcpy(q, &tgt_lm, 8u); q += 8u;
            *q++ = 0xFFu; *q++ = 0xD0u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u;
            *q++ = 0x5Fu;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x74u; *q++ = 0x24u; *q++ = 0x18u;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x10u;
            *q++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), p20, (SIZE_T)(q - p20));

            typedef void (*LmFn)(uintptr_t, float*, float, float, uintptr_t);
            LmFn fn_lm = (LmFn)(uintptr_t)p20;

            uint8_t fake_mc[0x360]; memset(fake_mc, 0, sizeof(fake_mc));
            uint8_t p_loc[0x800]; memset(p_loc, 0, sizeof(p_loc));
            uint8_t p_occ[0x800]; memset(p_occ, 0, sizeof(p_occ));
            uint8_t p_prone[0x800]; memset(p_prone, 0, sizeof(p_prone));
            uint8_t p_cbt[0x800]; memset(p_cbt, 0, sizeof(p_cbt));
            uint8_t ovmgr_norm[0x60]; memset(ovmgr_norm, 0, sizeof(ovmgr_norm)); *(uintptr_t*)(ovmgr_norm + 0x10) = 1u;
            uint8_t ovmgr_prone[0x60]; memset(ovmgr_prone, 0, sizeof(ovmgr_prone)); *(uintptr_t*)(ovmgr_prone + 0x10) = 1u; *(uint32_t*)(ovmgr_prone + 0x4c) = 1u;
            *(uintptr_t*)(p_loc + 0x758) = (uintptr_t)ovmgr_norm;
            *(uintptr_t*)(p_occ + 0x758) = (uintptr_t)ovmgr_norm;
            *(uintptr_t*)(p_prone + 0x758) = (uintptr_t)ovmgr_prone;
            *(uintptr_t*)(p_cbt + 0x758) = (uintptr_t)ovmgr_norm;

            uintptr_t lm_ptrs[3] = { (uintptr_t)p_occ, (uintptr_t)p_prone, (uintptr_t)p_cbt };
            uint8_t lm_flags[3] = { 0x09u, 0x09u, 0x0Au };
            perfopt_bot_late_sync_bots(3, lm_ptrs, lm_flags);

            uintptr_t lm_site = 0;
            if (perfopt_install_limit_motion_hook((uintptr_t)p20, 0x40, 0x344, 0x758, 0x4C, &lm_site) != 1) {
                printf("LIMIT_MOTION_TEST_FAIL: install\n");
                lm_fails++;
            } else {
                perfopt_set_limit_motion_enabled(1);
                float mot[3] = { 0.02f, 0.0f, -0.04f };
                float* vel = (float*)(fake_mc + 0x344);
                g_mock_lm_calls = 0; g_mock_lm_arg_err = 0;

                *(uintptr_t*)(fake_mc + 0x40) = (uintptr_t)p_loc;
                for (uint32_t f = 0; f < 8u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    fn_lm((uintptr_t)fake_mc, mot, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                }
                if (g_mock_lm_calls != 8 || g_mock_lm_arg_err != 0) {
                    printf("LIMIT_MOTION_TEST_FAIL: localplayer (calls=%d err=%d)\n", g_mock_lm_calls, g_mock_lm_arg_err);
                    lm_fails++;
                }

                g_mock_lm_calls = 0;
                *(uintptr_t*)(fake_mc + 0x40) = (uintptr_t)p_prone;
                for (uint32_t f = 0; f < 8u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    fn_lm((uintptr_t)fake_mc, mot, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                }
                if (g_mock_lm_calls != 8) {
                    printf("LIMIT_MOTION_TEST_FAIL: prone AI (calls=%d)\n", g_mock_lm_calls);
                    lm_fails++;
                }

                g_mock_lm_calls = 0;
                *(uintptr_t*)(fake_mc + 0x40) = (uintptr_t)p_cbt;
                for (uint32_t f = 0; f < 8u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    fn_lm((uintptr_t)fake_mc, mot, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                }
                if (g_mock_lm_calls != 8) {
                    printf("LIMIT_MOTION_TEST_FAIL: combat AI (calls=%d)\n", g_mock_lm_calls);
                    lm_fails++;
                }

                g_mock_lm_calls = 0;
                *(uintptr_t*)(fake_mc + 0x40) = (uintptr_t)p_occ;
                vel[0] = -999.0f; vel[1] = -999.0f; vel[2] = -999.0f;
                for (uint32_t f = 0; f < 16u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    fn_lm((uintptr_t)fake_mc, mot, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                    if (fabsf(vel[0] - 2.0f) > 1e-4f || fabsf(vel[2] + 4.0f) > 1e-4f) {
                        printf("LIMIT_MOTION_TEST_FAIL: velocity mismatch on f=%u (%.2f, %.2f)\n", f, vel[0], vel[2]);
                        lm_fails++;
                    }
                }
                if (g_mock_lm_calls != 2) {
                    printf("LIMIT_MOTION_TEST_FAIL: occluded moving AI expected 2/16 (got=%d)\n", g_mock_lm_calls);
                    lm_fails++;
                }

                g_mock_lm_calls = 0;
                float mot0[3] = { 0.0f, 0.0f, 0.0f };
                for (uint32_t f = 0; f < 16u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    fn_lm((uintptr_t)fake_mc, mot0, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                }
                if (g_mock_lm_calls != 1) {
                    printf("LIMIT_MOTION_TEST_FAIL: occluded static AI expected 1/16 (got=%d)\n", g_mock_lm_calls);
                    lm_fails++;
                }

                uint64_t lms = 0, lme = 0;
                perfopt_get_limit_motion_stats(&lms, &lme);
                if (lms != 29u || lme != 27u) {
                    printf("LIMIT_MOTION_TEST_FAIL: stats mismatch (skip=%llu exec=%llu)\n",
                           (unsigned long long)lms, (unsigned long long)lme);
                    lm_fails++;
                }

                perfopt_uninstall_limit_motion_hook();
                perfopt_bot_late_clear_bots();
                if (memcmp(p20, kLmPro, 11u) != 0 || perfopt_limit_motion_is_installed() != 0) {
                    printf("LIMIT_MOTION_TEST_FAIL: uninstall restore\n");
                    lm_fails++;
                }
            }
            VirtualFree(p20, 0, MEM_RELEASE);
        }
        printf("LIMIT_MOTION_HOOK_TEST_FAILS=%d\n", lm_fails);
        iter20_fails += lm_fails;
    }

    return (iter16_fails == 0 && iter18_fails == 0 && iter19_fails == 0 && iter20_fails == 0) ? 0 : 1;
}
