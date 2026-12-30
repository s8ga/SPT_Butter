#include "tests/bench_common.h"

/* ============================================================================
 * Part 4: UnityTransformDispatch + RendererDirtyScan + LightBakeMode/LightCull + LOD/CullFilter/FrustumCull + VisNodes/EntityId/TransformDirty/PlayableCreateFd + JobSpin
 * ============================================================================ */

int perfopt_run_part4_unity_cull_lod_hotpath(void) {
    int iter21_fails = 0;
    {
        /* Test #23 (21A): UnityTransformDispatchOpt 15B in-place reorder + PAGE_READONLY clean test */
        int xform_fails = 0;
        static const uint8_t kXformAnchor23[23] = {
            0x48u, 0x8Bu, 0x43u, 0x40u,              /* mov rax, [rbx+0x40] */
            0x4Cu, 0x8Bu, 0x04u, 0x02u,              /* mov r8, [rdx+rax] */
            0x49u, 0x8Bu, 0xC8u,                     /* mov rcx, r8 */
            0x49u, 0x23u, 0xCFu,                     /* and rcx, r15 */
            0x48u, 0x89u, 0x0Cu, 0x02u,              /* mov [rdx+rax], rcx */
            0x4Cu, 0x85u, 0xC6u,                     /* test rsi, r8 */
            0x74u, 0x4Du                             /* je +0x4D */
        };
        /* Wrapper: void fn(uintptr_t mgr_rbx, uintptr_t byte_off_rdx, uint64_t bit_rsi, uint64_t* out_dirty_cnt) */
        uint8_t* p21a = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p21a == NULL) {
            printf("UNITY_TRANSFORM_DISPATCH_TEST_FAIL: alloc\n");
            xform_fails++;
        } else {
            memset(p21a, 0xCC, 4096u);
            uint8_t* q = p21a;
            *q++ = 0x53u; /* push rbx */
            *q++ = 0x56u; /* push rsi */
            *q++ = 0x41u; *q++ = 0x57u; /* push r15 */
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u; /* mov rbx, rcx (mgr) */
            *q++ = 0x49u; *q++ = 0x8Bu; *q++ = 0xF0u; /* mov rsi, r8 (bit) */
            *q++ = 0x4Cu; *q++ = 0x8Bu; *q++ = 0xFEu; /* mov r15, rsi */
            *q++ = 0x49u; *q++ = 0xF7u; *q++ = 0xD7u; /* not r15 (~bit) */
            /* rdx already = byte_off, r9 = out_dirty_cnt */
            uint8_t* anchor = q;
            memcpy(q, kXformAnchor23, 23u); q += 23u;
            /* Dirty path (+0x00 from anchor+23): increment *r9 */
            *q++ = 0x49u; *q++ = 0xFFu; *q++ = 0x01u; /* inc qword [r9] */
            /* Pad exactly 0x4D - 3 = 74 bytes so je +0x4D lands on epilogue */
            memset(q, 0x90u, 0x4Du - 3u);
            q += (0x4Du - 3u);
            /* Epilogue (also verifies rcx is overwritten right here just like real UnityPlayer) */
            *q++ = 0xB9u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; /* mov ecx, 0 */
            *q++ = 0x41u; *q++ = 0x5Fu; /* pop r15 */
            *q++ = 0x5Eu; /* pop rsi */
            *q++ = 0x5Bu; /* pop rbx */
            *q++ = 0xC3u; /* ret */
            FlushInstructionCache(GetCurrentProcess(), p21a, (SIZE_T)(q - p21a));

            typedef void (*XformTestFn)(uintptr_t mgr, uintptr_t byte_off, uint64_t bit, uint64_t* out_cnt);
            XformTestFn fn_xf = (XformTestFn)(uintptr_t)p21a;

            if (perfopt_unity_transform_dispatch_install((uintptr_t)p21a, 256u) != 1) {
                printf("UNITY_TRANSFORM_DISPATCH_TEST_FAIL: install\n");
                xform_fails++;
            } else {
                uint8_t mgr[0x60]; memset(mgr, 0, sizeof(mgr));
                uint64_t* ro_clean_page = (uint64_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                uint64_t* rw_dirty_page = (uint64_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                if (ro_clean_page == NULL || rw_dirty_page == NULL) {
                    xform_fails++;
                } else {
                    ro_clean_page[0] = 0x0000FFFF00000000ULL;
                    DWORD old_p = 0;
                    VirtualProtect(ro_clean_page, 4096u, PAGE_READONLY, &old_p);

                    rw_dirty_page[0] = 0x0000000000000005ULL;
                    rw_dirty_page[1] = 0x0000000000000004ULL;
                    uint64_t dirty_cnt = 0;

                    /* Off mode baseline on RW dirty slots */
                    *(uintptr_t*)(mgr + 0x40) = (uintptr_t)rw_dirty_page;
                    fn_xf((uintptr_t)mgr, 0u, 1ULL, &dirty_cnt);
                    if (rw_dirty_page[0] != 4ULL || dirty_cnt != 1ULL) {
                        printf("UNITY_TRANSFORM_DISPATCH_TEST_FAIL: baseline off\n");
                        xform_fails++;
                    }

                    /* Enable 21A: test clean cacheline on PAGE_READONLY -> MUST NOT fault or write! */
                    perfopt_unity_transform_dispatch_set_enabled(1);
                    if (perfopt_unity_transform_dispatch_is_patched() != 1) {
                        xform_fails++;
                    }
                    *(uintptr_t*)(mgr + 0x40) = (uintptr_t)ro_clean_page;
                    fn_xf((uintptr_t)mgr, 0u, 1ULL, &dirty_cnt);
                    if (dirty_cnt != 1ULL || ro_clean_page[0] != 0x0000FFFF00000000ULL) {
                        printf("UNITY_TRANSFORM_DISPATCH_TEST_FAIL: clean check\n");
                        xform_fails++;
                    }

                    /* Test dirty clearing while enabled */
                    *(uintptr_t*)(mgr + 0x40) = (uintptr_t)rw_dirty_page;
                    fn_xf((uintptr_t)mgr, 8u, 4ULL, &dirty_cnt);
                    if (rw_dirty_page[1] != 0ULL || dirty_cnt != 2ULL) {
                        printf("UNITY_TRANSFORM_DISPATCH_TEST_FAIL: patched dirty check\n");
                        xform_fails++;
                    }

                    /* Disable + uninstall restores original 15 bytes */
                    perfopt_unity_transform_dispatch_set_enabled(0);
                    if (perfopt_unity_transform_dispatch_is_patched() != 0
                        || memcmp(anchor, kXformAnchor23, 23u) != 0)
                    {
                        printf("UNITY_TRANSFORM_DISPATCH_TEST_FAIL: disable restore\n");
                        xform_fails++;
                    }
                    perfopt_unity_transform_dispatch_set_enabled(1);
                    perfopt_unity_transform_dispatch_uninstall();
                    if (perfopt_unity_transform_dispatch_is_installed() != 0
                        || memcmp(anchor, kXformAnchor23, 23u) != 0)
                    {
                        printf("UNITY_TRANSFORM_DISPATCH_TEST_FAIL: uninstall restore\n");
                        xform_fails++;
                    }
                    VirtualFree(ro_clean_page, 0, MEM_RELEASE);
                    VirtualFree(rw_dirty_page, 0, MEM_RELEASE);
                }
            }
            VirtualFree(p21a, 0, MEM_RELEASE);
        }
        printf("UNITY_TRANSFORM_DISPATCH_TEST_FAILS=%d\n", xform_fails);
        iter21_fails += xform_fails;

        /* Test #24 (21B): UnityRendererDirtyScanOpt AVX2 + stub equivalence test */
        int rdr_fails = 0;
        enum { RDR_MAX = 4105 };
        uint8_t* rdr_arr = (uint8_t*)calloc(RDR_MAX, 0x18u);
        uint8_t* rdr_flags = (uint8_t*)calloc(RDR_MAX, 1u);
        MockRendererNode* rdr_nodes = (MockRendererNode*)calloc(RDR_MAX, sizeof(MockRendererNode));
        if (!rdr_arr || !rdr_flags || !rdr_nodes) {
            rdr_fails++;
        } else {
            g_mock_rdr_vtbl[0xE8u / 8u] = (uintptr_t)&mock_renderer_node_update;
            for (uint32_t k = 0; k < RDR_MAX; ++k) {
                rdr_nodes[k].vptr = g_mock_rdr_vtbl;
                rdr_nodes[k].index = k;
                rdr_nodes[k].flags_ref = rdr_flags;
                *(uintptr_t*)(rdr_arr + (size_t)k * 0x18u) = (uintptr_t)&rdr_nodes[k] + 0x50u;
            }
            uint8_t scene[0x100]; memset(scene, 0, sizeof(scene));
            *(uintptr_t*)(scene + 0x88u) = (uintptr_t)rdr_arr;
            *(uintptr_t*)(scene + 0xC8u) = (uintptr_t)rdr_flags;

            /* 1) Direct AVX2 checks across counts 0, 31, 32, 4099 incl. mid-scan mutation of flags[idx+1]=1 */
            perfopt_unity_renderer_dirty_scan_avx2_direct((uintptr_t)scene, 0u);
            memset(rdr_flags, 0, 31u); rdr_flags[0] = 1u; rdr_flags[30] = 1u; rdr_flags[12] = 5u;
            g_mock_rdr_updates = 0; g_mock_rdr_order_sum = 0;
            perfopt_unity_renderer_dirty_scan_avx2_direct((uintptr_t)scene, 31u);
            if (g_mock_rdr_updates != 2 || rdr_flags[0] != 5u || rdr_flags[30] != 5u || rdr_flags[12] != 5u) {
                printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: count=31 (%d)\n", g_mock_rdr_updates);
                rdr_fails++;
            }

            memset(rdr_flags, 0, 32u); rdr_flags[31] = 1u;
            g_mock_rdr_updates = 0;
            perfopt_unity_renderer_dirty_scan_avx2_direct((uintptr_t)scene, 32u);
            if (g_mock_rdr_updates != 1 || rdr_flags[31] != 5u) {
                printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: count=32\n");
                rdr_fails++;
            }

            /* Sequential mutation test inside 32B vector boundary: idx=62 sets flags[63]=1 and idx=4098 in tail */
            memset(rdr_flags, 0, 4099u);
            rdr_flags[62] = 1u; rdr_flags[4098] = 1u;
            rdr_nodes[62].mutate_next_flag = 1u;
            g_mock_rdr_updates = 0; g_mock_rdr_order_sum = 0;
            perfopt_unity_renderer_dirty_scan_avx2_direct((uintptr_t)scene, 4099u);
            uint32_t exp_sum = ((63u * 131u) + 64u) * 131u + 4099u;
            if (g_mock_rdr_updates != 3 || g_mock_rdr_order_sum != exp_sum
                || rdr_flags[62] != 5u || rdr_flags[63] != 5u || rdr_flags[4098] != 5u)
            {
                printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: count=4099 mut (upd=%d sum=%u vs %u)\n",
                       g_mock_rdr_updates, g_mock_rdr_order_sum, exp_sum);
                rdr_fails++;
            }
            rdr_nodes[62].mutate_next_flag = 0u;

            /* 2) Executable hook + .S stub + resume landing test */
            const uintptr_t tgt_res = (uintptr_t)&mock_renderer_resume_cb;
            uint8_t* p21b = NULL;
            for (uintptr_t d = 0x200000ULL; d <= 0x20000000ULL; d += 0x10000ULL) {
                uintptr_t base_try = (tgt_res > d) ? (tgt_res - d) : (tgt_res + d);
                p21b = (uint8_t*)VirtualAlloc((LPVOID)base_try, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                if (p21b != NULL) break;
            }
            if (p21b == NULL) {
                printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: alloc\n");
                rdr_fails++;
            } else {
                static const uint8_t kEntry34[34] = {
                    0x8Bu, 0x83u, 0x98u, 0x00u, 0x00u, 0x00u,
                    0x85u, 0xC0u, 0x74u, 0x6Eu,
                    0x48u, 0x89u, 0x6Cu, 0x24u, 0x40u,
                    0x49u, 0x8Bu, 0xFFu,
                    0x48u, 0x89u, 0x74u, 0x24u, 0x48u,
                    0x49u, 0x8Bu, 0xF7u,
                    0x4Cu, 0x89u, 0x74u, 0x24u, 0x50u,
                    0x44u, 0x8Bu, 0xF0u
                };
                static const uint8_t kHdr14[14] = {
                    0x48u, 0x8Bu, 0xABu, 0xC8u, 0x00u, 0x00u, 0x00u,
                    0x80u, 0x7Cu, 0x3Du, 0x00u, 0x01u, 0x75u, 0x24u
                };
                memset(p21b, 0x90u, 4096u);
                /* Wrapper prologue: push 6 callee-saved regs + sub rsp, 0x58 (align 16 + spill slots 0x40/48/50) */
                uint8_t* w = p21b;
                *w++ = 0x53u; /* push rbx */
                *w++ = 0x55u; /* push rbp */
                *w++ = 0x56u; /* push rsi */
                *w++ = 0x57u; /* push rdi */
                *w++ = 0x41u; *w++ = 0x56u; /* push r14 */
                *w++ = 0x41u; *w++ = 0x57u; /* push r15 */
                *w++ = 0x48u; *w++ = 0x83u; *w++ = 0xECu; *w++ = 0x58u;
                *w++ = 0x48u; *w++ = 0x8Bu; *w++ = 0xD9u; /* mov rbx, rcx */
                *w++ = 0x45u; *w++ = 0x33u; *w++ = 0xFFu; /* xor r15d, r15d */
                uint8_t* anchor = w;
                memcpy(anchor, kEntry34, 34u);
                memcpy(anchor + 0x2Au, kHdr14, 14u);
                anchor[0x78u] = 0xE8u;
                int32_t rel_res = (int32_t)((intptr_t)tgt_res - (intptr_t)(anchor + 0x78u + 5u));
                memcpy(anchor + 0x78u + 1u, &rel_res, 4u);
                uint8_t* ep = anchor + 0x78u + 5u;
                *ep++ = 0x48u; *ep++ = 0x83u; *ep++ = 0xC4u; *ep++ = 0x58u;
                *ep++ = 0x41u; *ep++ = 0x5Fu;
                *ep++ = 0x41u; *ep++ = 0x5Eu;
                *ep++ = 0x5Fu;
                *ep++ = 0x5Eu;
                *ep++ = 0x5Du;
                *ep++ = 0x5Bu;
                *ep++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), p21b, 512u);

                typedef void (*RdrFn)(uintptr_t sc);
                RdrFn fn_rdr = (RdrFn)(uintptr_t)p21b;

                if (perfopt_unity_renderer_dirty_scan_install((uintptr_t)p21b, 300u) != 1) {
                    printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: install\n");
                    rdr_fails++;
                } else {
                    if (*(const uint8_t*)(anchor + 10u) != 0xE9u || perfopt_unity_renderer_dirty_scan_is_patched() != 0) {
                        printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: 1-time install + default off\n");
                        rdr_fails++;
                    }
                    perfopt_unity_renderer_dirty_scan_set_enabled(1);
                    if (perfopt_unity_renderer_dirty_scan_is_patched() != 1) rdr_fails++;

                    /* count=0 skips via je +0x6E -> hits resume */
                    g_mock_rdr_resumes = 0; g_mock_rdr_updates = 0;
                    *(uint32_t*)(scene + 0x98u) = 0u;
                    fn_rdr((uintptr_t)scene);
                    if (g_mock_rdr_resumes != 1 || g_mock_rdr_updates != 0) {
                        printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: count=0 hook\n");
                        rdr_fails++;
                    }

                    /* count=100 routes through .S stub -> AVX2 scan -> resume */
                    memset(rdr_flags, 0, 100u); rdr_flags[5] = 1u; rdr_flags[99] = 1u;
                    *(uint32_t*)(scene + 0x98u) = 100u;
                    fn_rdr((uintptr_t)scene);
                    uint64_t rc_calls = 0, rc_scan = 0, rc_dirty = 0; uintptr_t rc_site = 0;
                    perfopt_unity_renderer_dirty_scan_get_stats(&rc_calls, &rc_scan, &rc_dirty, &rc_site);
                    if (g_mock_rdr_resumes != 2 || g_mock_rdr_updates != 2 || rdr_flags[5] != 5u || rdr_flags[99] != 5u
                        || rc_calls == 0 || rc_scan < 100u || rc_dirty < 2u || rc_site != (uintptr_t)(anchor + 10u))
                    {
                        printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: count=100 hook (res=%d upd=%d)\n",
                               g_mock_rdr_resumes, g_mock_rdr_updates);
                        rdr_fails++;
                    }

                    /* Data-gated disable: keeps 0xE9 in .text, replays mov [rsp+0x40], rbp -> anchor+15 -> resume */
                    uint64_t calls_before_off = rc_calls;
                    perfopt_unity_renderer_dirty_scan_set_enabled(0);
                    if (perfopt_unity_renderer_dirty_scan_is_patched() != 0 || *(const uint8_t*)(anchor + 10u) != 0xE9u) {
                        printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: data-gate disable touched .text\n");
                        rdr_fails++;
                    }
                    memset(rdr_flags, 0, 100u);
                    *(uint32_t*)(scene + 0x98u) = 100u;
                    fn_rdr((uintptr_t)scene);
                    perfopt_unity_renderer_dirty_scan_get_stats(&rc_calls, &rc_scan, &rc_dirty, &rc_site);
                    if (g_mock_rdr_resumes != 3 || rc_calls != calls_before_off || *(const uint8_t*)(anchor + 10u) != 0xE9u) {
                        printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: disabled passthrough (res=%d calls=%llu/%llu)\n",
                               g_mock_rdr_resumes, (unsigned long long)rc_calls, (unsigned long long)calls_before_off);
                        rdr_fails++;
                    }

                    perfopt_unity_renderer_dirty_scan_set_enabled(1);
                    perfopt_unity_renderer_dirty_scan_uninstall();
                    if (perfopt_unity_renderer_dirty_scan_is_installed() != 0
                        || memcmp(anchor + 10u, kEntry34 + 10u, 5u) != 0)
                    {
                        printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAIL: uninstall restore\n");
                        rdr_fails++;
                    }
                }
                VirtualFree(p21b, 0, MEM_RELEASE);
            }
            free(rdr_arr); free(rdr_flags); free(rdr_nodes);
        }
        printf("UNITY_RENDERER_DIRTY_SCAN_TEST_FAILS=%d\n", rdr_fails);
        iter21_fails += rdr_fails;
    }

    int iter22_fails = 0;
    {
        /* Test #25 (22A) & Test #26 (22B): UnityLightBakeModeOpt + UnityLightCullOpt */
        int bm_fails = 0;
        int lc_fails = 0;
        static const uint8_t kOrigH0[86] = {
            0x48u, 0x83u, 0xECu, 0x28u, 0x83u, 0x79u, 0x38u, 0x04u, 0x74u, 0x42u,
            0x44u, 0x0Fu, 0xB6u, 0xC2u, 0x48u, 0x8Bu, 0xD1u, 0x48u, 0x8Du, 0x4Cu, 0x24u, 0x30u,
            0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,
            0x48u, 0x8Bu, 0x44u, 0x24u, 0x30u, 0x83u, 0xF8u, 0x04u, 0x74u, 0x20u,
            0x8Bu, 0x4Cu, 0x24u, 0x34u, 0x83u, 0xF8u, 0x01u, 0x75u, 0x04u, 0x85u, 0xC9u, 0x74u, 0x13u,
            0x83u, 0xF8u, 0x02u, 0x74u, 0x15u, 0x83u, 0xF8u, 0x01u, 0x75u, 0x09u, 0x3Bu, 0xC8u, 0x75u, 0x05u,
            0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u,
            0x33u, 0xC0u, 0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u,
            0xB8u, 0x02u, 0x00u, 0x00u, 0x00u, 0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u
        };
        static const uint8_t kOrigH1[32] = {
            0x40u, 0x53u, 0x48u, 0x83u, 0xECu, 0x20u,
            0x48u, 0x8Bu, 0xC2u, 0x48u, 0x8Bu, 0xD9u, 0x48u, 0x8Bu, 0xD1u, 0x48u, 0x8Bu, 0xC8u,
            0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,
            0x48u, 0x8Bu, 0xC3u, 0x48u, 0x83u, 0xC4u, 0x20u, 0x5Bu, 0xC3u
        };
        static const uint8_t kOrigH2[26] = {
            0x80u, 0xB9u, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,
            0x48u, 0x8Bu, 0x41u, 0x7Cu, 0x48u, 0x89u, 0x02u,
            0x48u, 0x8Bu, 0xC2u, 0x75u, 0x06u,
            0xC7u, 0x02u, 0x04u, 0x00u, 0x00u, 0x00u, 0xC3u
        };
        uint8_t* p22 = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p22 == NULL) {
            printf("UNITY_LIGHT_BAKE_MODE_TEST_FAIL: alloc\n");
            bm_fails++; lc_fails++;
        } else {
            memset(p22, 0xCC, 4096u);
            uint8_t* h0 = p22 + 0x000u;
            uint8_t* h1 = p22 + 0x100u;
            uint8_t* h2 = p22 + 0x180u;
            memcpy(h0, kOrigH0, sizeof(kOrigH0));
            memcpy(h1, kOrigH1, sizeof(kOrigH1));
            memcpy(h2, kOrigH2, sizeof(kOrigH2));
            int32_t rel_h0_h1 = (int32_t)((intptr_t)h1 - (intptr_t)(h0 + 0x1Bu));
            int32_t rel_h1_h2 = (int32_t)((intptr_t)h2 - (intptr_t)(h1 + 23u));
            memcpy(h0 + 0x17u, &rel_h0_h1, 4u);
            memcpy(h1 + 19u, &rel_h1_h2, 4u);

            typedef int32_t (*LightBakeModeFn)(uintptr_t light, uint8_t hint);
            LightBakeModeFn fn_bm = (LightBakeModeFn)(uintptr_t)h0;

            if (perfopt_unity_light_bake_mode_install((uintptr_t)p22, 512u) != 1
                || perfopt_unity_light_bake_mode_get_site() != (uintptr_t)h0)
            {
                printf("UNITY_LIGHT_BAKE_MODE_TEST_FAIL: install\n");
                bm_fails++; lc_fails++;
            } else {
                uint8_t light[0x90];
                int expected[7][2][6][4];
                for (int lt = 0; lt <= 6; ++lt) {
                    for (int hb = 0; hb <= 1; ++hb) {
                        for (int bt = 0; bt <= 5; ++bt) {
                            for (int mm = 0; mm <= 3; ++mm) {
                                memset(light, 0, sizeof(light));
                                *(uint32_t*)(light + 0x38u) = (uint32_t)lt;
                                *(uint8_t*)(light + 0x84u) = (uint8_t)hb;
                                *(uint32_t*)(light + 0x7Cu) = (uint32_t)bt;
                                *(uint32_t*)(light + 0x80u) = (uint32_t)mm;
                                expected[lt][hb][bt][mm] = fn_bm((uintptr_t)light, 1u);
                            }
                        }
                    }
                }

                perfopt_unity_light_bake_mode_set_enabled(1);
                if (perfopt_unity_light_bake_mode_is_patched() != 1) bm_fails++;
                for (int lt = 0; lt <= 6; ++lt) {
                    for (int hb = 0; hb <= 1; ++hb) {
                        for (int bt = 0; bt <= 5; ++bt) {
                            for (int mm = 0; mm <= 3; ++mm) {
                                memset(light, 0, sizeof(light));
                                *(uint32_t*)(light + 0x38u) = (uint32_t)lt;
                                *(uint8_t*)(light + 0x84u) = (uint8_t)hb;
                                *(uint32_t*)(light + 0x7Cu) = (uint32_t)bt;
                                *(uint32_t*)(light + 0x80u) = (uint32_t)mm;
                                int32_t got = fn_bm((uintptr_t)light, (uint8_t)(lt & 1));
                                if (got != expected[lt][hb][bt][mm]) {
                                    printf("UNITY_LIGHT_BAKE_MODE_TEST_FAIL: lt=%d hb=%d bt=%d mm=%d got=%d exp=%d\n",
                                           lt, hb, bt, mm, got, expected[lt][hb][bt][mm]);
                                    bm_fails++;
                                }
                            }
                        }
                    }
                }

                perfopt_unity_light_bake_mode_set_enabled(0);
                if (perfopt_unity_light_bake_mode_is_patched() != 0) bm_fails++;
                if (memcmp(h0, kOrigH0, 10u) != 0) bm_fails++;

                static const uint8_t kOrigWindow78[78] = {
                    0x0Fu, 0xB6u, 0x95u, 0xB0u, 0x00u, 0x00u, 0x00u,
                    0x48u, 0x8Bu, 0x47u, 0x68u,
                    0x4Cu, 0x8Bu, 0x6Fu, 0x68u,
                    0x49u, 0x8Bu, 0xCDu,
                    0x44u, 0x8Bu, 0x78u, 0x38u,
                    0x48u, 0x8Bu, 0x85u, 0xA8u, 0x00u, 0x00u, 0x00u,
                    0x8Bu, 0x80u, 0x40u, 0x02u, 0x00u, 0x00u,
                    0x89u, 0x44u, 0x24u, 0x40u,
                    0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,
                    0x83u, 0xF8u, 0x02u,
                    0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,
                    0x8Bu, 0x44u, 0x24u, 0x40u,
                    0x41u, 0x85u, 0x45u, 0x30u,
                    0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,
                    0x45u, 0x0Fu, 0x2Fu, 0x65u, 0x3Cu,
                    0x0Fu, 0x87u, 0x00u, 0x00u, 0x00u, 0x00u
                };
                uint8_t* h_cull = p22 + 0x200u;
                uint8_t* c = h_cull;
                *c++ = 0x53u; /* push rbx */
                *c++ = 0x55u; /* push rbp */
                *c++ = 0x56u; /* push rsi */
                *c++ = 0x57u; /* push rdi */
                *c++ = 0x41u; *c++ = 0x55u; /* push r13 */
                *c++ = 0x41u; *c++ = 0x57u; /* push r15 */
                *c++ = 0x48u; *c++ = 0x83u; *c++ = 0xECu; *c++ = 0x68u;
                *c++ = 0x44u; *c++ = 0x0Fu; *c++ = 0x29u; *c++ = 0x64u; *c++ = 0x24u; *c++ = 0x50u;
                *c++ = 0x45u; *c++ = 0x0Fu; *c++ = 0x57u; *c++ = 0xE4u;
                *c++ = 0x48u; *c++ = 0x89u; *c++ = 0xCFu;
                *c++ = 0x48u; *c++ = 0x89u; *c++ = 0xD5u;
                *c++ = 0x4Cu; *c++ = 0x89u; *c++ = 0xC6u;
                /* Pre-seed [rsp+0x40] = 0xDEADBEEF to verify stack-slot spill parity */
                *c++ = 0xC7u; *c++ = 0x44u; *c++ = 0x24u; *c++ = 0x40u;
                *c++ = 0xEFu; *c++ = 0xBEu; *c++ = 0xADu; *c++ = 0xDEu;
                uint8_t* win = c;
                memcpy(win, kOrigWindow78, 78u);
                c += 78u;
                *c++ = 0x44u; *c++ = 0x89u; *c++ = 0x3Eu;              /* mov [rsi], r15d */
                *c++ = 0x8Bu; *c++ = 0x44u; *c++ = 0x24u; *c++ = 0x40u; /* mov eax, [rsp+0x40] */
                *c++ = 0x89u; *c++ = 0x46u; *c++ = 0x04u;              /* mov [rsi+4], eax */
                *c++ = 0xB8u; *c++ = 0x01u; *c++ = 0x00u; *c++ = 0x00u; *c++ = 0x00u;
                *c++ = 0xEBu; *c++ = 0x0Cu;
                uint8_t* skip_lbl = c;
                *c++ = 0x44u; *c++ = 0x89u; *c++ = 0x3Eu;
                *c++ = 0x8Bu; *c++ = 0x44u; *c++ = 0x24u; *c++ = 0x40u;
                *c++ = 0x89u; *c++ = 0x46u; *c++ = 0x04u;
                *c++ = 0x33u; *c++ = 0xC0u;
                *c++ = 0x44u; *c++ = 0x0Fu; *c++ = 0x28u; *c++ = 0x64u; *c++ = 0x24u; *c++ = 0x50u;
                *c++ = 0x48u; *c++ = 0x83u; *c++ = 0xC4u; *c++ = 0x68u;
                *c++ = 0x41u; *c++ = 0x5Fu;
                *c++ = 0x41u; *c++ = 0x5Du;
                *c++ = 0x5Fu;
                *c++ = 0x5Eu;
                *c++ = 0x5Du;
                *c++ = 0x5Bu;
                *c++ = 0xC3u;

                int32_t r_call = (int32_t)((intptr_t)h0 - (intptr_t)(win + 0x2Cu));
                int32_t r_je1  = (int32_t)((intptr_t)skip_lbl - (intptr_t)(win + 0x35u));
                int32_t r_je2  = (int32_t)((intptr_t)skip_lbl - (intptr_t)(win + 0x43u));
                int32_t r_ja3  = (int32_t)((intptr_t)skip_lbl - (intptr_t)(win + 0x4Eu));
                memcpy(win + 0x28u, &r_call, 4u);
                memcpy(win + 0x31u, &r_je1, 4u);
                memcpy(win + 0x3Fu, &r_je2, 4u);
                memcpy(win + 0x4Au, &r_ja3, 4u);
                FlushInstructionCache(GetCurrentProcess(), p22, 1024u);

                typedef int32_t (*LightCullFn)(uintptr_t rdi_node, uintptr_t rbp_ctx, int32_t* out_pair);
                LightCullFn fn_lc = (LightCullFn)(uintptr_t)h_cull;

                if (perfopt_unity_light_cull_install((uintptr_t)h_cull, (uint32_t)(c - h_cull), (uintptr_t)h0) != 1
                    || perfopt_unity_light_cull_get_site() != (uintptr_t)win)
                {
                    printf("UNITY_LIGHT_CULL_TEST_FAIL: install\n");
                    lc_fails++;
                } else {
                    uint8_t node[0x80]; memset(node, 0, sizeof(node));
                    uint8_t cam[0x280]; memset(cam, 0, sizeof(cam));
                    uint8_t ctx[0xC0]; memset(ctx, 0, sizeof(ctx));
                    *(uintptr_t*)(ctx + 0xA8u) = (uintptr_t)cam;
                    *(uint8_t*)(ctx + 0xB0u) = 1u;
                    *(uint32_t*)(cam + 0x240u) = 0x04u;
                    *(uintptr_t*)(node + 0x68u) = (uintptr_t)light;

                    static const uint32_t kIntBits[5] = {
                        0xBF800000u, /* -1.0f */
                        0x00000000u, /*  0.0f */
                        0x358637BDu, /*  1e-6f */
                        0x3F800000u, /*  1.0f */
                        0x7FC00000u  /*  NaN */
                    };

                    int exp_keep[2][5][7][2][5][3];
                    int32_t exp_r15[2][5][7][2][5][3];
                    for (int mk = 0; mk <= 1; ++mk) {
                        for (int iv = 0; iv < 5; ++iv) {
                            for (int lt = 0; lt <= 6; ++lt) {
                                for (int hb = 0; hb <= 1; ++hb) {
                                    for (int bt = 0; bt <= 4; ++bt) {
                                        for (int mm = 0; mm <= 2; ++mm) {
                                            memset(light, 0, sizeof(light));
                                            *(uint32_t*)(light + 0x30u) = mk ? 0x04u : 0x01u;
                                            *(uint32_t*)(light + 0x38u) = (uint32_t)lt;
                                            *(uint32_t*)(light + 0x3Cu) = kIntBits[iv];
                                            *(uint8_t*)(light + 0x84u) = (uint8_t)hb;
                                            *(uint32_t*)(light + 0x7Cu) = (uint32_t)bt;
                                            *(uint32_t*)(light + 0x80u) = (uint32_t)mm;
                                            int32_t out_pair[2] = { -1, -1 };
                                            exp_keep[mk][iv][lt][hb][bt][mm] = fn_lc((uintptr_t)node, (uintptr_t)ctx, out_pair);
                                            exp_r15[mk][iv][lt][hb][bt][mm] = out_pair[0];
                                            if (out_pair[1] != 0x04) lc_fails++;
                                        }
                                    }
                                }
                            }
                        }
                    }

                    perfopt_unity_light_cull_set_enabled(1);
                    if (perfopt_unity_light_cull_is_patched() != 1) lc_fails++;
                    for (int mk = 0; mk <= 1; ++mk) {
                        for (int iv = 0; iv < 5; ++iv) {
                            for (int lt = 0; lt <= 6; ++lt) {
                                for (int hb = 0; hb <= 1; ++hb) {
                                    for (int bt = 0; bt <= 4; ++bt) {
                                        for (int mm = 0; mm <= 2; ++mm) {
                                            memset(light, 0, sizeof(light));
                                            *(uint32_t*)(light + 0x30u) = mk ? 0x04u : 0x01u;
                                            *(uint32_t*)(light + 0x38u) = (uint32_t)lt;
                                            *(uint32_t*)(light + 0x3Cu) = kIntBits[iv];
                                            *(uint8_t*)(light + 0x84u) = (uint8_t)hb;
                                            *(uint32_t*)(light + 0x7Cu) = (uint32_t)bt;
                                            *(uint32_t*)(light + 0x80u) = (uint32_t)mm;
                                            int32_t out_pair[2] = { -1, -1 };
                                            int got = fn_lc((uintptr_t)node, (uintptr_t)ctx, out_pair);
                                            if (got != exp_keep[mk][iv][lt][hb][bt][mm]
                                                || out_pair[1] != 0x04
                                                || (got != 0 && out_pair[0] != exp_r15[mk][iv][lt][hb][bt][mm]))
                                            {
                                                printf("UNITY_LIGHT_CULL_TEST_FAIL: mk=%d iv=%d lt=%d hb=%d bt=%d mm=%d got=%d/%d/0x%X exp=%d/%d\n",
                                                       mk, iv, lt, hb, bt, mm, got, out_pair[0], out_pair[1],
                                                       exp_keep[mk][iv][lt][hb][bt][mm], exp_r15[mk][iv][lt][hb][bt][mm]);
                                                lc_fails++;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    uint8_t* guard_pages = (uint8_t*)VirtualAlloc(NULL, 8192u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                    if (guard_pages == NULL) {
                        lc_fails++;
                    } else {
                        DWORD old_gp = 0;
                        VirtualProtect(guard_pages + 4096u, 4096u, PAGE_NOACCESS, &old_gp);
                        uint8_t* g_light = (guard_pages + 4096u) - 0x80u;
                        *(uintptr_t*)(node + 0x68u) = (uintptr_t)g_light;

                        *(uint32_t*)(g_light + 0x30u) = 0x01u;
                        *(uint32_t*)(g_light + 0x38u) = 2u;
                        *(uint32_t*)(g_light + 0x3Cu) = kIntBits[3];
                        int32_t r15_g[2] = { -1, -1 };
                        if (fn_lc((uintptr_t)node, (uintptr_t)ctx, r15_g) != 0 || r15_g[1] != 0x04) lc_fails++;

                        /* intensity < xmm12 (0.0f > -1.0f) -> ja skips before CL1 */
                        *(uint32_t*)(g_light + 0x30u) = 0x04u;
                        *(uint32_t*)(g_light + 0x3Cu) = kIntBits[0];
                        if (fn_lc((uintptr_t)node, (uintptr_t)ctx, r15_g) != 0 || r15_g[1] != 0x04) lc_fails++;

                        *(uint32_t*)(g_light + 0x38u) = 4u;
                        *(uint32_t*)(g_light + 0x3Cu) = kIntBits[3];
                        if (fn_lc((uintptr_t)node, (uintptr_t)ctx, r15_g) != 0 || r15_g[1] != 0x04) lc_fails++;

                        VirtualFree(guard_pages, 0, MEM_RELEASE);
                    }

                    perfopt_unity_light_cull_set_enabled(0);
                    if (perfopt_unity_light_cull_is_patched() != 0 || *(uint8_t*)win != kOrigWindow78[0]) lc_fails++;
                    perfopt_unity_light_cull_uninstall();
                    if (perfopt_unity_light_cull_is_installed() != 0) lc_fails++;
                }
                perfopt_unity_light_bake_mode_uninstall();
                if (perfopt_unity_light_bake_mode_is_installed() != 0 || memcmp(h0, kOrigH0, 10u) != 0) bm_fails++;
            }
            VirtualFree(p22, 0, MEM_RELEASE);
        }
        printf("UNITY_LIGHT_BAKE_MODE_TEST_FAILS=%d\n", bm_fails);
        printf("UNITY_LIGHT_CULL_TEST_FAILS=%d\n", lc_fails);
        iter22_fails += bm_fails + lc_fails;
    }

    int iter23_fails = 0;
    {
        /* Test #28 (23A): LODGroupManager::CalculateLODJob bit-exact parity + live hook test */
        int lod_fails = 0;
        enum { LOD_N = 4096 };
        uint8_t* groups = (uint8_t*)calloc(LOD_N, 0x68u);
        uint8_t* masks_got = (uint8_t*)calloc(LOD_N, 1u);
        float*   fades_got = (float*)calloc(LOD_N, sizeof(float));
        uint8_t* masks_ref = (uint8_t*)calloc(LOD_N, 1u);
        float*   fades_ref = (float*)calloc(LOD_N, sizeof(float));
        uint8_t* job_data  = (uint8_t*)calloc(1, 0x100u);

        if (!groups || !masks_got || !fades_got || !masks_ref || !fades_ref || !job_data) {
            lod_fails++;
        } else {
            uint32_t seed28 = 0x23A023A1u;
            for (uint32_t i = 0; i < LOD_N; ++i) {
                uint8_t* g = groups + (size_t)i * 0x68u;
                float* gp = (float*)g;
                gp[0] = randf(&seed28, -200.0f, 200.0f);
                gp[1] = randf(&seed28, -20.0f, 50.0f);
                gp[2] = randf(&seed28, -200.0f, 200.0f);
                float min_d = randf(&seed28, 1.0f, 5.0f);
                memcpy(g + 0x0Cu, &min_d, 4u);
                uint32_t lcnt = (i % 13u == 0u) ? 0u : ((i % 11u == 0u) ? 8u : (1u + (i % 4u)));
                *(uint32_t*)(g + 0x14u) = lcnt;
                float d = min_d + 5.0f;
                for (uint32_t l = 0; l < 8u; ++l) {
                    d += 8.0f + randf(&seed28, 1.0f, 12.0f);
                    *(float*)(g + 0x18u + l * 4u) = d;
                    uint32_t mode = (i + l) % 6u;
                    uint32_t fw_bits = 0u;
                    if (mode == 1u) {
                        float fw = 2.5f;
                        memcpy(&fw_bits, &fw, 4u);
                    } else if (mode == 2u) {
                        fw_bits = 0x80000000u; /* SpeedTree (-0.0f) */
                    } else if (mode == 3u) {
                        fw_bits = 0x80000001u; /* AnimCrossFade */
                    } else if (mode == 4u) {
                        fw_bits = 0x80000003u; /* AnimCrossFade + bit 1 */
                    }
                    *(uint32_t*)(g + 0x38u + l * 4u) = fw_bits;
                }
                float max_d = (lcnt > 0u) ? (*(float*)(g + 0x18u + (lcnt - 1u) * 4u)) : (min_d + 10.0f);
                memcpy(g + 0x10u, &max_d, 4u);
                g[0x60u] = (i % 17u == 0u) ? 0x03u : 0x00u; /* forceLOD on some */
            }
            /* Deliberate corner cases in indices 0..19 */
            groups[0 * 0x68u + 0x60u] = 0x05u; /* forceLOD */
            *(float*)(groups + 1 * 0x68u + 0x00u) = NAN; /* NaN pos -> NaN dist */
            *(uint32_t*)(groups + 2 * 0x68u + 0x14u) = 0u; /* lodCount == 0 */
            *(uint32_t*)(groups + 3 * 0x68u + 0x14u) = 8u; /* lodCount == 8 */

            *(uint8_t**)(job_data + 0xC0u) = groups;
            *(uint8_t**)(job_data + 0xC8u) = masks_got;
            *(float**)(job_data + 0xD0u)  = fades_got;
            *(float*)(job_data + 0xD8u) = 12.5f;
            *(float*)(job_data + 0xDCu) = 2.0f;
            *(float*)(job_data + 0xE0u) = -7.5f;
            *(float*)(job_data + 0xE4u) = 1.44f;
            *(float*)(job_data + 0xE8u) = 0.25f;
            job_data[0xECu] = 0u;
            job_data[0xEDu] = 1u;

            /* Seed initial states to test AnimCrossFade transitions (prev, both, target) */
            for (uint32_t i = 0; i < LOD_N; ++i) {
                masks_got[i] = (uint8_t)((i % 3u == 0u) ? 0x02u : ((i % 3u == 1u) ? 0x06u : 0x01u));
                fades_got[i] = 0.60f;
            }
            memcpy(masks_ref, masks_got, LOD_N);
            memcpy(fades_ref, fades_got, (size_t)LOD_N * sizeof(float));

            /* Independent scalar reference matching UnityPlayer.dll!+0x12E8E40/+0x12E9340 */
            for (uint32_t len_case = 0; len_case <= 19u; ++len_case) {
                uint32_t start = len_case * 5u;
                uint32_t count = len_case;
                *(int32_t*)(job_data + 0u) = (int32_t)start;
                *(int32_t*)(job_data + 4u) = (int32_t)count;
                for (uint32_t k = 0; k < count; ++k) {
                    const uint8_t* g = groups + (size_t)(start + k) * 0x68u;
                    float dx = *(const float*)(g + 0) - 12.5f;
                    float dy = *(const float*)(g + 4) - 2.0f;
                    float dz = *(const float*)(g + 8) + 7.5f;
                    float d2 = ((dy * dy + dx * dx) + dz * dz) * 1.44f;
                    float dist = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(d2)));
                    uint8_t* om = &masks_ref[start + k];
                    float* of = &fades_ref[start + k];
                    if (g[0x60u] != 0u) {
                        *om = g[0x60u]; *of = 0.0f; continue;
                    }
                    float max_d = *(const float*)(g + 0x10u);
                    uint32_t lc = *(const uint32_t*)(g + 0x14u);
                    if (_mm_comige_ss(_mm_set_ss(dist), _mm_set_ss(max_d)) || 0u >= lc) {
                        int anim = (lc != 0u && lc < 8u && (((*(const uint32_t*)(g + 0x38u + (lc - 1u) * 4u)) & ~2u) == 0x80000001u));
                        if (!anim) { *om = 0u; *of = 0.0f; continue; }
                        uint8_t tgt = (uint8_t)(1u << lc);
                        uint8_t prv = (uint8_t)(tgt >> 1u), bth = (uint8_t)(prv | tgt);
                        if (*om == prv) { *om = bth; *of = 1.0f; }
                        else if (*om == bth && _mm_comilt_ss(_mm_set_ss(0.0f), _mm_set_ss(*of - 0.25f))) { *of -= 0.25f; }
                        else { *om = tgt; *of = 0.0f; }
                        continue;
                    }
                    uint32_t l = 0u; uint8_t msk = 1u; float thr = 0.0f; int fnd = 0;
                    while (l < lc) {
                        thr = *(const float*)(g + 0x18u + l * 4u);
                        if (!_mm_comige_ss(_mm_set_ss(dist), _mm_set_ss(thr))) { fnd = 1; break; }
                        msk = (uint8_t)(msk + msk); ++l;
                    }
                    if (!fnd) { *om = 0u; *of = 0.0f; continue; }
                    uint32_t fwb = *(const uint32_t*)(g + 0x38u + l * 4u);
                    float fw = 0.0f; memcpy(&fw, &fwb, 4u);
                    if (_mm_comigt_ss(_mm_set_ss(fw), _mm_set_ss(0.0f))) {
                        float rem = thr - dist;
                        if (_mm_comigt_ss(_mm_set_ss(fw), _mm_set_ss(rem))) { *om = (uint8_t)((uint8_t)(msk + msk) | msk); *of = rem / fw; }
                        else { *om = msk; *of = 0.0f; }
                    } else if (fwb == 0x80000000u) {
                        float pd = (l >= 1u) ? *(const float*)(g + 0x18u + (l - 1u) * 4u) : *(const float*)(g + 0x0Cu);
                        float num = _mm_cvtss_f32(_mm_max_ss(_mm_set_ss(0.0f), _mm_set_ss(dist - pd)));
                        *om = msk; *of = num / (thr - pd);
                    } else if ((fwb & ~2u) == 0x80000001u) {
                        int done = 0;
                        if (fwb & 2u) {
                            uint8_t prv = (uint8_t)(msk >> 1u), bth = (uint8_t)(prv | msk);
                            if (*om == prv) { *om = bth; *of = 1.0f; done = 1; }
                            else if (*om == bth) { *of -= 0.25f; if (_mm_comilt_ss(_mm_set_ss(0.0f), _mm_set_ss(*of))) done = 1; else { *om = msk; *of = 0.0f; done = 1; } }
                        }
                        if (!done && msk < 0x80u) {
                            uint8_t nxt = (uint8_t)(msk + msk), bth = (uint8_t)(nxt | msk);
                            if (*om == nxt) { *om = bth; *of = 0.0f; done = 1; }
                            else if (*om == bth) { *of += 0.25f; if (_mm_comilt_ss(_mm_set_ss(*of), _mm_set_ss(1.0f))) done = 1; else { *om = msk; *of = 0.0f; done = 1; } }
                        }
                        if (!done) { *om = msk; *of = 0.0f; }
                    } else {
                        *om = msk; *of = 0.0f;
                    }
                }
                perfopt_unity_lod_calc_job_avx2_direct(job_data, 0u);
                for (uint32_t k = 0; k < count; ++k) {
                    uint32_t u_got = 0, u_ref = 0;
                    memcpy(&u_got, &fades_got[start + k], 4u);
                    memcpy(&u_ref, &fades_ref[start + k], 4u);
                    if (masks_got[start + k] != masks_ref[start + k] || u_got != u_ref) {
                        printf("UNITY_LOD_CALC_JOB_TEST_FAIL: len=%u k=%u mask=%02X/%02X fade=0x%08X/0x%08X\n",
                               len_case, k, masks_got[start + k], masks_ref[start + k], u_got, u_ref);
                        lod_fails++;
                        break;
                    }
                }
            }

            /* Also test maxLod >= lodCount and full 4096-group sweep + live prologue hook */
            job_data[0xECu] = 5u;
            *(int32_t*)(job_data + 0u) = 0;
            *(int32_t*)(job_data + 4u) = 16;
            for (uint32_t k = 0; k < 16u; ++k) { masks_got[k] = 0x01u; fades_got[k] = 0.5f; }
            perfopt_unity_lod_calc_job_avx2_direct(job_data, 0u);
            job_data[0xECu] = 0u;

            /* 4096-group microbenchmark */
            *(int32_t*)(job_data + 0u) = 0;
            *(int32_t*)(job_data + 4u) = LOD_N;
            LARGE_INTEGER f28, t0_28, t1_28;
            QueryPerformanceFrequency(&f28);
            QueryPerformanceCounter(&t0_28);
            for (int rep = 0; rep < 200; ++rep) {
                perfopt_unity_lod_calc_job_avx2_direct(job_data, 0u);
            }
            QueryPerformanceCounter(&t1_28);
            double ms28 = (double)(t1_28.QuadPart - t0_28.QuadPart) * 1000.0 / (double)f28.QuadPart;
            printf("23A_LOD_4096x200_MS=%.3f\n", ms28);

            /* Live atomic install / data-gate toggle / uninstall test on RWX dummy */
            uint8_t* p23a = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (!p23a) {
                lod_fails++;
            } else {
                static const uint8_t kAnchor23A[32] = {
                    0x4Cu, 0x8Bu, 0xDCu, 0x53u, 0x56u, 0x57u, 0x48u, 0x83u,
                    0xECu, 0x50u, 0x8Bu, 0xC2u, 0x48u, 0x8Bu, 0xD9u, 0x4Cu,
                    0x8Du, 0x04u, 0x40u, 0x8Bu, 0xC2u, 0x4Au, 0x63u, 0x3Cu,
                    0x81u, 0x48u, 0x8Bu, 0xCFu, 0x48u, 0x8Du, 0x14u, 0x40u
                };
                memset(p23a, 0xCC, 4096u);
                memcpy(p23a, kAnchor23A, 32u);
                /* Epilogue over +5..32 replaced with simple fallback write to verify orig_trampoline */
                p23a[5] = 0x48u; p23a[6] = 0x83u; p23a[7] = 0xC1u; p23a[8] = 0x00u; /* add rcx, 0 */
                p23a[9] = 0xB8u; p23a[10] = 0x77u; p23a[11] = 0u; p23a[12] = 0u; p23a[13] = 0u;
                p23a[14] = 0x5Eu; p23a[15] = 0x5Bu; p23a[16] = 0xC3u; /* pop rsi; pop rbx; ret */
                FlushInstructionCache(GetCurrentProcess(), p23a, 64u);
                /* Restore full 32B anchor for unique scan, then verify fallback path with count=0 + off toggle */
                memcpy(p23a, kAnchor23A, 32u);
                /* Put clean ret right after push rbx; push rsi via modifying +5.. only after install? No!
                   In real binary +5..+32 starts with push rdi; sub rsp, 0x50; let's just emit a proper matching epilogue at +32 that unwinds rsp+0x50 and pops rdi/rsi/rbx! */
                uint8_t* ep = p23a + 32u;
                *ep++ = 0x48u; *ep++ = 0x83u; *ep++ = 0xC4u; *ep++ = 0x50u;
                *ep++ = 0x5Fu; *ep++ = 0x5Eu; *ep++ = 0x5Bu; *ep++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), p23a, 64u);

                typedef void (*LodJobFn)(const uint8_t*, uint32_t);
                LodJobFn fn_lod = (LodJobFn)(uintptr_t)p23a;
                if (perfopt_unity_lod_calc_job_install((uintptr_t)p23a, 64u) != 1 || p23a[0] != 0xE9u) {
                    printf("UNITY_LOD_CALC_JOB_TEST_FAIL: install\n");
                    lod_fails++;
                } else {
                    *(int32_t*)(job_data + 0u) = 0;
                    *(int32_t*)(job_data + 4u) = 0;
                    /* Disabled passthrough runs orig_trampoline (mov r11,rsp; push rbx; push rsi -> +5 -> pop -> ret) */
                    fn_lod(job_data, 0u);
                    if (perfopt_unity_lod_calc_job_is_patched() != 0) lod_fails++;
                    perfopt_unity_lod_calc_job_set_enabled(1);
                    if (perfopt_unity_lod_calc_job_is_patched() != 1) lod_fails++;
                    *(int32_t*)(job_data + 4u) = 16;
                    masks_got[0] = 0u;
                    fn_lod(job_data, 0u);
                    if (masks_got[0] != 0x05u) {
                        printf("UNITY_LOD_CALC_JOB_TEST_FAIL: live hook dispatch\n");
                        lod_fails++;
                    }
                    perfopt_unity_lod_calc_job_uninstall();
                    if (perfopt_unity_lod_calc_job_is_installed() != 0 || memcmp(p23a, kAnchor23A, 5u) != 0) {
                        printf("UNITY_LOD_CALC_JOB_TEST_FAIL: uninstall restore\n");
                        lod_fails++;
                    }
                }
                VirtualFree(p23a, 0, MEM_RELEASE);
            }
        }
        free(groups); free(masks_got); free(fades_got); free(masks_ref); free(fades_ref); free(job_data);
        printf("UNITY_LOD_CALC_JOB_TEST_FAILS=%d\n", lod_fails);
        iter23_fails += lod_fails;

        /* Test #29 (23B): CullScene::FilterRenderers bit-exact parity + live hook */
        int cf_fails = 0;
        enum { CF_N = 1024 };
        uint8_t* cf_entries = (uint8_t*)calloc(CF_N, 24u);
        uint8_t* cf_ctx = (uint8_t*)calloc(1, 0x200u);
        const uint8_t** cf_mgrs = (const uint8_t**)calloc(4u * 3u, sizeof(uint8_t*));
        uint8_t* cf_mask0 = (uint8_t*)calloc(CF_N, 1u);
        uint8_t* cf_mask1 = (uint8_t*)calloc(CF_N, 1u);
        uint32_t* cf_out_got = (uint32_t*)calloc(CF_N, sizeof(uint32_t));
        uint32_t* cf_out_ref = (uint32_t*)calloc(CF_N, sizeof(uint32_t));
        if (!cf_entries || !cf_ctx || !cf_mgrs || !cf_mask0 || !cf_mask1 || !cf_out_got || !cf_out_ref) {
            cf_fails++;
        } else {
            cf_mgrs[0] = cf_mask0;
            cf_mgrs[3] = cf_mask1;
            *(uint32_t*)(cf_ctx + 0xC0u) = 0x55AA55AAu;
            *(const uint8_t***)(cf_ctx + 0x1B8u) = cf_mgrs;
            uint32_t seed29 = 0x23B023B1u;
            for (uint32_t i = 0; i < CF_N; ++i) {
                cf_mask0[i] = (uint8_t)(0x01u << (i & 3u));
                cf_mask1[i] = (uint8_t)(0x02u << (i & 2u));
                uint8_t* e = cf_entries + (size_t)i * 24u;
                *(uintptr_t*)(e + 0x00u) = (i % 13u == 0u) ? 0u : (0x100000ULL + i * 8u);
                *(uint32_t*)(e + 0x08u) = xorshift32(&seed29) & 0x3Fu; /* test layer > 31 masking too */
                *(uint16_t*)(e + 0x10u) = (uint16_t)(i & 1u);
                e[0x12u] = (uint8_t)(1u << (i & 3u));
                e[0x13u] = (uint8_t)(((i % 7u == 0u) ? 2u : 0u) | ((i % 11u == 0u) ? 4u : 0u) | 1u);
                uint32_t top = (i % 5u == 0u) ? 0xC0000000u : ((i % 9u == 0u) ? 0x20000000u : ((i & 1u) ? 0x40000000u : 0u));
                *(uint32_t*)(e + 0x14u) = top | ((i % 3u == 0u) ? 0u : (i & 0xFFu));
            }
            UnityCullOutList og = { cf_out_got, 999u };
            perfopt_unity_cull_filter_avx2_direct(cf_ctx, cf_entries, 50u, 20u, &og);
            if (og.count != 0u) cf_fails++;

            perfopt_unity_cull_filter_avx2_direct(cf_ctx, cf_entries, 17u, 913u, &og);
            uint32_t rc = 0u;
            uint32_t cmask = *(const uint32_t*)(cf_ctx + 0xC0u);
            for (uint32_t i = 17u; i < 913u; ++i) {
                const uint8_t* e = cf_entries + (size_t)i * 24u;
                uint32_t pk = *(const uint32_t*)(e + 0x14u);
                if ((pk & 0xC0000000u) == 0xC0000000u) continue;
                if (!((cmask >> (*(const uint32_t*)(e + 0x08u) & 31u)) & 1u)) continue;
                if (*(const uintptr_t*)(e + 0x00u) == 0u) continue;
                if ((pk & 0x20000000u) != 0u || (e[0x13u] & 0x06u) != 0u) continue;
                uint32_t lidx = pk & 0x0FFFFFFFu;
                if (lidx != 0u) {
                    const uint8_t* ma = cf_mgrs[(size_t)(*(const uint16_t*)(e + 0x10u)) * 3u];
                    if ((ma[lidx] & e[0x12u]) == 0u) continue;
                }
                cf_out_ref[rc++] = i;
            }
            if (og.count != rc || memcmp(cf_out_got, cf_out_ref, (size_t)rc * sizeof(uint32_t)) != 0) {
                printf("UNITY_CULL_FILTER_TEST_FAIL: count=%u vs %u\n", og.count, rc);
                cf_fails++;
            }

            /* Live install/toggle test on 16-byte-aligned RWX dummy */
            uint8_t* p23b = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (!p23b) {
                cf_fails++;
            } else {
                static const uint8_t kAnchor23B[32] = {
                    0x48u, 0x89u, 0x74u, 0x24u, 0x10u, 0x57u, 0x45u, 0x33u,
                    0xDBu, 0x49u, 0x8Bu, 0xF1u, 0x4Du, 0x8Bu, 0xD0u, 0x48u,
                    0x8Bu, 0xF9u, 0x4Du, 0x3Bu, 0xC1u, 0x0Fu, 0x83u, 0xB4u,
                    0x00u, 0x00u, 0x00u, 0x4Cu, 0x8Bu, 0x4Cu, 0x24u, 0x30u
                };
                memset(p23b, 0xCC, 4096u);
                memcpy(p23b, kAnchor23B, 32u);
                /* Put valid target at anchor + 27 + 0xB4 (= 0xCF): mov [rax+8], 777; mov rsi, [rsp+0x18]; pop rdi; ret */
                uint8_t* jtgt = p23b + 27u + 0xB4u;
                *jtgt++ = 0x48u; *jtgt++ = 0x8Bu; *jtgt++ = 0x44u; *jtgt++ = 0x24u; *jtgt++ = 0x30u; /* mov rax, [rsp+0x30] (5th arg + push rdi = 0x30) */
                *jtgt++ = 0xC7u; *jtgt++ = 0x40u; *jtgt++ = 0x08u; *jtgt++ = 0x09u; *jtgt++ = 0x03u; *jtgt++ = 0u; *jtgt++ = 0u;
                *jtgt++ = 0x48u; *jtgt++ = 0x8Bu; *jtgt++ = 0x74u; *jtgt++ = 0x24u; *jtgt++ = 0x18u;
                *jtgt++ = 0x5Fu; *jtgt++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), p23b, 512u);

                typedef void (*CullFilterFn)(const uint8_t*, const uint8_t*, uint64_t, uint64_t, UnityCullOutList*);
                CullFilterFn fn_cf = (CullFilterFn)(uintptr_t)p23b;
                if (perfopt_unity_cull_filter_install((uintptr_t)p23b, 64u) != 1 || p23b[0] != 0xE9u) {
                    printf("UNITY_CULL_FILTER_TEST_FAIL: install\n");
                    cf_fails++;
                } else {
                    UnityCullOutList og2 = { cf_out_got, 0u };
                    fn_cf(cf_ctx, cf_entries, 10u, 5u, &og2); /* disabled -> jae runs mock fallback setting count=777 */
                    if (og2.count != 777u) {
                        printf("UNITY_CULL_FILTER_TEST_FAIL: disabled passthrough (%u)\n", og2.count);
                        cf_fails++;
                    }
                    perfopt_unity_cull_filter_set_enabled(1);
                    og2.count = 0u;
                    fn_cf(cf_ctx, cf_entries, 17u, 913u, &og2);
                    if (og2.count != rc || memcmp(cf_out_got, cf_out_ref, (size_t)rc * sizeof(uint32_t)) != 0) {
                        printf("UNITY_CULL_FILTER_TEST_FAIL: live hook enabled mismatch\n");
                        cf_fails++;
                    }
                    perfopt_unity_cull_filter_uninstall();
                    if (perfopt_unity_cull_filter_is_installed() != 0 || memcmp(p23b, kAnchor23B, 5u) != 0) cf_fails++;
                }
                VirtualFree(p23b, 0, MEM_RELEASE);
            }
        }
        free(cf_entries); free(cf_ctx); free(cf_mgrs); free(cf_mask0); free(cf_mask1); free(cf_out_got); free(cf_out_ref);
        printf("UNITY_CULL_FILTER_TEST_FAILS=%d\n", cf_fails);
        iter23_fails += cf_fails;

        /* Test #30 (23C): CullScene::FrustumCull12Planes 10,000-AABB bit-exact SSE2 parity + bench */
        int fc_fails = 0;
        enum { FC_N = 10000 };
        uint8_t* fc_meta = (uint8_t*)calloc(FC_N, 24u);
        float*   fc_bnds = (float*)calloc(FC_N, 6u * sizeof(float));
        uint8_t* fc_ctx  = (uint8_t*)calloc(1, 0x200u);
        const uint8_t** fc_mgrs = (const uint8_t**)calloc(4u * 3u, sizeof(uint8_t*));
        uint8_t* fc_mask0 = (uint8_t*)calloc(FC_N, 1u);
        uint32_t* fc_out_got = (uint32_t*)calloc(FC_N, sizeof(uint32_t));
        uint32_t* fc_out_ref = (uint32_t*)calloc(FC_N, sizeof(uint32_t));
        float planes12[48];

        if (!fc_meta || !fc_bnds || !fc_ctx || !fc_mgrs || !fc_mask0 || !fc_out_got || !fc_out_ref) {
            fc_fails++;
        } else {
            fc_mgrs[0] = fc_mask0;
            *(uint32_t*)(fc_ctx + 0xC0u) = 0xFFFFFFFFu;
            /* 12 varied planes (unit-length normals + grazing distances; blocks 0,1,2) */
            for (int p = 0; p < 12; ++p) {
                int blk = p >> 2, lane = p & 3;
                float a = (float)p * 0.5235987f;
                float nx = cosf(a) * 0.8f, ny = ((p & 1) ? 0.6f : -0.6f), nz = sinf(a) * 0.8f;
                float pd = 120.0f + (float)(p * 5);
                planes12[blk * 16 + 0 + lane]  = nx;
                planes12[blk * 16 + 4 + lane]  = ny;
                planes12[blk * 16 + 8 + lane]  = nz;
                planes12[blk * 16 + 12 + lane] = pd;
            }
            uint32_t seed30 = 0x23C023C1u;
            for (uint32_t i = 0; i < FC_N; ++i) {
                fc_mask0[i] = (i % 9u == 0u) ? 0x02u : 0x01u;
                uint8_t* m = fc_meta + (size_t)i * 24u;
                *(uintptr_t*)(m + 0x00u) = (i % 29u == 0u) ? 0u : (0x200000ULL + i * 8u);
                *(uint32_t*)(m + 0x08u) = i & 31u;
                *(uint16_t*)(m + 0x10u) = 0u;
                m[0x12u] = 0x01u;
                m[0x13u] = (i % 19u == 0u) ? 0x02u : 0x01u;
                uint32_t top = (i % 11u == 0u) ? 0x00000000u : 0x40000000u; /* test < 0x40000000 skip */
                *(uint32_t*)(m + 0x14u) = top | ((i % 4u == 0u) ? 0u : (i & 0x3FFu));

                float* b = fc_bnds + (size_t)i * 6u;
                b[0] = randf(&seed30, -250.0f, 250.0f);
                b[1] = randf(&seed30, -100.0f, 100.0f);
                b[2] = randf(&seed30, -250.0f, 250.0f);
                b[3] = randf(&seed30, 0.1f, 8.0f);
                b[4] = randf(&seed30, 0.1f, 8.0f);
                b[5] = randf(&seed30, 0.1f, 8.0f);
            }
            /* Grazing boundary case at index 0 */
            *(uint32_t*)(fc_meta + 0x14u) = 0x40000000u;
            fc_bnds[0] = -140.0f; fc_bnds[1] = 0.0f; fc_bnds[2] = 0.0f;
            fc_bnds[3] = 20.0f;   fc_bnds[4] = 0.0f; fc_bnds[5] = 0.0f;

            /* Exact scalar/SSE2 reference matching UnityPlayer.dll!+0x13F5170 */
            uint32_t ref_cnt = 0u;
            const __m128 s4 = _mm_castsi128_ps(_mm_set1_epi32((int)0x80000000u));
            const __m128 a4 = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
            __m128 npx[3], npy[3], npz[3], npd[3], apx[3], apy[3], apz[3];
            for (int blk = 0; blk < 3; ++blk) {
                npx[blk] = _mm_xor_ps(s4, _mm_loadu_ps(planes12 + blk * 16 + 0));
                npy[blk] = _mm_xor_ps(s4, _mm_loadu_ps(planes12 + blk * 16 + 4));
                npz[blk] = _mm_xor_ps(s4, _mm_loadu_ps(planes12 + blk * 16 + 8));
                npd[blk] = _mm_xor_ps(s4, _mm_loadu_ps(planes12 + blk * 16 + 12));
                apx[blk] = _mm_and_ps(a4, npx[blk]);
                apy[blk] = _mm_and_ps(a4, npy[blk]);
                apz[blk] = _mm_and_ps(a4, npz[blk]);
            }
            const uint32_t cmask = *(const uint32_t*)(fc_ctx + 0xC0u);
            for (uint32_t i = 0; i < FC_N; ++i) {
                const uint8_t* m = fc_meta + (size_t)i * 24u;
                uint32_t pk = *(const uint32_t*)(m + 0x14u);
                if (pk < 0x40000000u) continue;
                if (!((cmask >> (*(const uint32_t*)(m + 0x08u) & 31u)) & 1u)) continue;
                if (*(const uintptr_t*)(m + 0x00u) == 0u) continue;
                if ((pk & 0x20000000u) != 0u || (m[0x13u] & 0x06u) != 0u) continue;
                uint32_t lidx = pk & 0x0FFFFFFFu;
                if (lidx != 0u && ((fc_mgrs[(size_t)(*(const uint16_t*)(m + 0x10u)) * 3u][lidx] & m[0x12u]) == 0u)) continue;
                const float* b = fc_bnds + (size_t)i * 6u;
                __m128 cx = _mm_set1_ps(b[0]), cy = _mm_set1_ps(b[1]), cz = _mm_set1_ps(b[2]);
                __m128 ex = _mm_set1_ps(b[3]), ey = _mm_set1_ps(b[4]), ez = _mm_set1_ps(b[5]);
                int vis = 1;
                for (int blk = 0; blk < 3; ++blk) {
                    __m128 rhs = _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(cx, npx[blk]), _mm_mul_ps(cy, npy[blk])), _mm_mul_ps(cz, npz[blk])), npd[blk]);
                    __m128 lhs = _mm_add_ps(_mm_add_ps(_mm_mul_ps(ex, apx[blk]), _mm_mul_ps(ey, apy[blk])), _mm_mul_ps(ez, apz[blk]));
                    if (_mm_movemask_ps(_mm_cmplt_ps(lhs, rhs)) != 0) { vis = 0; break; }
                }
                if (vis) fc_out_ref[ref_cnt++] = i;
            }

            UnityCullOutList fog = { fc_out_got, 999u };
            perfopt_unity_frustum_cull_avx2_direct(&fog, fc_ctx, fc_mgrs, fc_meta, (const uint8_t*)fc_bnds, 100u, 100u, planes12);
            if (fog.count != 0u) fc_fails++;

            perfopt_unity_frustum_cull_avx2_direct(&fog, fc_ctx, fc_mgrs, fc_meta, (const uint8_t*)fc_bnds, 0u, FC_N, planes12);
            if (fog.count != ref_cnt || memcmp(fc_out_got, fc_out_ref, (size_t)ref_cnt * sizeof(uint32_t)) != 0) {
                printf("UNITY_FRUSTUM_CULL_TEST_FAIL: count=%u vs %u\n", fog.count, ref_cnt);
                fc_fails++;
            }

            /* 10,000-AABB microbenchmark */
            LARGE_INTEGER f30, t0_30, t1_30;
            QueryPerformanceFrequency(&f30);
            QueryPerformanceCounter(&t0_30);
            for (int rep = 0; rep < 200; ++rep) {
                perfopt_unity_frustum_cull_avx2_direct(&fog, fc_ctx, fc_mgrs, fc_meta, (const uint8_t*)fc_bnds, 0u, FC_N, planes12);
            }
            QueryPerformanceCounter(&t1_30);
            double ms30 = (double)(t1_30.QuadPart - t0_30.QuadPart) * 1000.0 / (double)f30.QuadPart;
            printf("23C_FRUSTUM_10000x200_MS=%.3f (emitted=%u)\n", ms30, fog.count);

            /* Live 6B atomic prologue install / data-gate toggle / uninstall test */
            uint8_t* p23c = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (!p23c) {
                fc_fails++;
            } else {
                static const uint8_t kAnchor23C[46] = {
                    0x48u, 0x8Bu, 0xC4u, 0x57u, 0x41u, 0x54u, 0x41u, 0x55u,
                    0x41u, 0x57u, 0x48u, 0x81u, 0xECu, 0x48u, 0x01u, 0x00u,
                    0x00u, 0x4Cu, 0x8Bu, 0xBCu, 0x24u, 0xA0u, 0x01u, 0x00u,
                    0x00u, 0x4Du, 0x8Bu, 0xE0u, 0x4Cu, 0x8Bu, 0x84u, 0x24u,
                    0x98u, 0x01u, 0x00u, 0x00u, 0x45u, 0x33u, 0xDBu, 0x0Fu,
                    0x29u, 0x78u, 0xB8u, 0x4Cu, 0x8Bu, 0xEAu
                };
                memset(p23c, 0xCC, 4096u);
                memcpy(p23c, kAnchor23C, 46u);
                uint8_t* ep = p23c + 46u;
                *ep++ = 0xC7u; *ep++ = 0x41u; *ep++ = 0x08u; *ep++ = 0x79u; *ep++ = 0x03u; *ep++ = 0u; *ep++ = 0u; /* mov dword [rcx+8], 889 */
                *ep++ = 0x48u; *ep++ = 0x81u; *ep++ = 0xC4u; *ep++ = 0x48u; *ep++ = 0x01u; *ep++ = 0u; *ep++ = 0u;
                *ep++ = 0x41u; *ep++ = 0x5Fu; *ep++ = 0x41u; *ep++ = 0x5Du; *ep++ = 0x41u; *ep++ = 0x5Cu; *ep++ = 0x5Fu; *ep++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), p23c, 128u);

                typedef void (*FrustumFn)(UnityCullOutList*, const uint8_t*, const uint8_t* const*, const uint8_t*, const uint8_t*, uint64_t, uint64_t, const float*);
                FrustumFn fn_fc = (FrustumFn)(uintptr_t)p23c;
                if (perfopt_unity_frustum_cull_install((uintptr_t)p23c, 128u) != 1 || p23c[0] != 0xE9u || p23c[5] != 0x90u) {
                    printf("UNITY_FRUSTUM_CULL_TEST_FAIL: install\n");
                    fc_fails++;
                } else {
                    UnityCullOutList fog2 = { fc_out_got, 0u };
                    fn_fc(&fog2, fc_ctx, fc_mgrs, fc_meta, (const uint8_t*)fc_bnds, 0u, FC_N, planes12); /* disabled -> orig fallback sets 889 */
                    if (fog2.count != 889u) {
                        printf("UNITY_FRUSTUM_CULL_TEST_FAIL: disabled passthrough (%u)\n", fog2.count);
                        fc_fails++;
                    }
                    perfopt_unity_frustum_cull_set_enabled(1);
                    fog2.count = 0u;
                    fn_fc(&fog2, fc_ctx, fc_mgrs, fc_meta, (const uint8_t*)fc_bnds, 0u, FC_N, planes12);
                    if (fog2.count != ref_cnt || memcmp(fc_out_got, fc_out_ref, (size_t)ref_cnt * sizeof(uint32_t)) != 0) {
                        printf("UNITY_FRUSTUM_CULL_TEST_FAIL: live hook enabled mismatch\n");
                        fc_fails++;
                    }
                    perfopt_unity_frustum_cull_uninstall();
                    if (perfopt_unity_frustum_cull_is_installed() != 0 || memcmp(p23c, kAnchor23C, 6u) != 0) fc_fails++;
                }
                VirtualFree(p23c, 0, MEM_RELEASE);
            }
        }
        free(fc_meta); free(fc_bnds); free(fc_ctx); free(fc_mgrs); free(fc_mask0); free(fc_out_got); free(fc_out_ref);
        printf("UNITY_FRUSTUM_CULL_TEST_FAILS=%d\n", fc_fails);
        iter23_fails += fc_fails;
    }

    int iter24_fails = 0;
    {
        /* Test #31 (24B): BuildVisibleNodes duplicate check elimination */
        int vn_fails = 0;
        uint8_t* p24b = alloc_near_rwx((uintptr_t)&mock_24b_are_mats_ready);
        if (!p24b) {
            vn_fails++;
        } else {
            memset(p24b, 0xCC, 4096u);
            /* +0..+13: preceding [r15+0xac]&3 check -> je fail (+200) */
            uint8_t* fail_lbl = p24b + 240u;
            uint8_t* ok_lbl = p24b + 200u;
            static const uint8_t kPre[10] = { 0x41u,0xF6u,0x87u,0xACu,0x00u,0x00u,0x00u,0x03u,0x0Fu,0x85u };
            memcpy(p24b, kPre, 10u);
            int32_t r_fail = bench_rel32((uintptr_t)(p24b + 10u), (uintptr_t)fail_lbl);
            memcpy(p24b + 10u, &r_fail, 4u);
            memset(p24b + 14u, 0x90u, 19u);

            uint8_t* site = p24b + 33u;
            static const uint8_t kWin[84] = {
                0x48u,0x8Du,0x4Eu,0x50u, 0xE8u,0,0,0,0, 0x84u,0xC0u,0x0Fu,0x84u,0,0,0,0,
                0x66u,0x83u,0xBEu,0x12u,0x01u,0x00u,0x00u,0x00u,0x75u,0x07u,0x4Cu,0x8Bu,0xB6u,0x08u,0x02u,0x00u,0x00u,
                0x41u,0xF6u,0x87u,0xACu,0x00u,0x00u,0x00u,0x03u,0x0Fu,0x85u,0,0,0,0,
                0x4Du,0x85u,0xF6u,0x74u,0x0Eu, 0x41u,0xF6u,0x86u,0xACu,0x00u,0x00u,0x00u,0x03u,0x0Fu,0x85u,0,0,0,0,
                0x48u,0x8Du,0x4Eu,0x50u, 0xE8u,0,0,0,0, 0x84u,0xC0u,0x0Fu,0x84u,0,0,0,0
            };
            memcpy(site, kWin, 84u);
            uint8_t* mock_mats = p24b + 512u;
            int32_t r_c1 = bench_rel32((uintptr_t)(site + 0x05u), (uintptr_t)mock_mats);
            int32_t r_j1 = bench_rel32((uintptr_t)(site + 0x0Du), (uintptr_t)fail_lbl);
            int32_t r_j2 = bench_rel32((uintptr_t)(site + 0x2Cu), (uintptr_t)fail_lbl);
            int32_t r_j3 = bench_rel32((uintptr_t)(site + 0x3Fu), (uintptr_t)fail_lbl);
            int32_t r_c2 = bench_rel32((uintptr_t)(site + 0x48u), (uintptr_t)mock_mats);
            int32_t r_j4 = bench_rel32((uintptr_t)(site + 0x50u), (uintptr_t)fail_lbl);
            memcpy(site + 0x05u, &r_c1, 4u); memcpy(site + 0x0Du, &r_j1, 4u);
            memcpy(site + 0x2Cu, &r_j2, 4u); memcpy(site + 0x3Fu, &r_j3, 4u);
            memcpy(site + 0x48u, &r_c2, 4u); memcpy(site + 0x50u, &r_j4, 4u);

            /* Fallthrough at site+84 -> jmp ok_lbl */
            site[84] = 0xE9u;
            int32_t r_ok = bench_rel32((uintptr_t)(site + 85u), (uintptr_t)ok_lbl);
            memcpy(site + 85u, &r_ok, 4u);

            /* ok_lbl (+200): mov al, 1; ret */
            ok_lbl[0] = 0xB0u; ok_lbl[1] = 0x01u; ok_lbl[2] = 0xC3u;
            /* fail_lbl (+240): xor al, al; ret */
            fail_lbl[0] = 0x32u; fail_lbl[1] = 0xC0u; fail_lbl[2] = 0xC3u;

            /* mock AreAllMaterialsReady at +512 */
            static const uint8_t kMatsPro[22] = {
                0x48u,0x89u,0x5Cu,0x24u,0x18u, 0x55u,0x56u,0x57u,0x41u,0x56u,0x41u,0x57u,
                0x48u,0x83u,0xECu,0x30u, 0x48u,0x8Bu,0x01u, 0x4Cu,0x8Bu,0xF1u
            };
            memcpy(mock_mats, kMatsPro, 22u);
            uint8_t* m = mock_mats + 22u;
            *m++ = 0x48u; *m++ = 0xB8u;
            uintptr_t cb_addr = (uintptr_t)&mock_24b_are_mats_ready;
            memcpy(m, &cb_addr, 8u); m += 8u;
            *m++ = 0xFFu; *m++ = 0xD0u; /* call rax */
            *m++ = 0x48u; *m++ = 0x8Bu; *m++ = 0x5Cu; *m++ = 0x24u; *m++ = 0x70u; /* mov rbx,[rsp+0x70] */
            *m++ = 0x48u; *m++ = 0x83u; *m++ = 0xC4u; *m++ = 0x30u;
            *m++ = 0x41u; *m++ = 0x5Fu; *m++ = 0x41u; *m++ = 0x5Eu;
            *m++ = 0x5Fu; *m++ = 0x5Eu; *m++ = 0x5Du; *m++ = 0xC3u;

            /* Callable harness at +768: uint8_t run(r15, rsi, r14) */
            uint8_t* run_stub = p24b + 768u;
            uint8_t* rs = run_stub;
            *rs++ = 0x53u; *rs++ = 0x56u; *rs++ = 0x41u; *rs++ = 0x56u; *rs++ = 0x41u; *rs++ = 0x57u; /* 6 pushes -> Wait: 4 pushes = rsp 0mod16? Entry 8-32 = 8mod16; call p24b -> 0mod16! */
            /* Wait: 4 pushes (rbx, rsi, r14, r15) keeps rsp 8 mod 16 before `call p24b`, so inside p24b rsp is 0 mod 16! */
            rs = run_stub;
            *rs++ = 0x53u; *rs++ = 0x56u; *rs++ = 0x41u; *rs++ = 0x56u; *rs++ = 0x41u; *rs++ = 0x57u; /* push rbx, rsi, r14, r15 */
            *rs++ = 0x48u; *rs++ = 0x83u; *rs++ = 0xECu; *rs++ = 0x20u; /* sub rsp, 0x20 (shadow space so mock_mats [rsp+0x18] preserves saved regs) */
            *rs++ = 0x49u; *rs++ = 0x89u; *rs++ = 0xCFu; /* mov r15, rcx */
            *rs++ = 0x48u; *rs++ = 0x89u; *rs++ = 0xD6u; /* mov rsi, rdx */
            *rs++ = 0x4Du; *rs++ = 0x89u; *rs++ = 0xC6u; /* mov r14, r8 */
            *rs++ = 0xE8u;
            int32_t r_go = bench_rel32((uintptr_t)rs, (uintptr_t)p24b);
            memcpy(rs, &r_go, 4u); rs += 4u;
            *rs++ = 0x48u; *rs++ = 0x83u; *rs++ = 0xC4u; *rs++ = 0x20u; /* add rsp, 0x20 */
            *rs++ = 0x41u; *rs++ = 0x5Fu; *rs++ = 0x41u; *rs++ = 0x5Eu; *rs++ = 0x5Eu; *rs++ = 0x5Bu; *rs++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), p24b, 1024u);

            uint8_t obj_r15[0xC0], obj_rsi[0x240], obj_r14[0xC0];
            memset(obj_r15, 0, sizeof(obj_r15));
            memset(obj_rsi, 0, sizeof(obj_rsi));
            memset(obj_r14, 0, sizeof(obj_r14));
            *(uint16_t*)(obj_rsi + 0x112u) = 1u;

            typedef uint8_t (*VnFn)(void*, void*, void*);
            VnFn fn_vn = (VnFn)(uintptr_t)run_stub;

            if (perfopt_unity_visnodes_dedup_install((uintptr_t)p24b, 1024u) != 1) {
                vn_fails++;
            } else {
                g_mock24b_calls = 0; g_mock24b_ret = 1u;
                if (fn_vn(obj_r15, obj_rsi, obj_r14) != 1u || g_mock24b_calls != 2) vn_fails++;

                perfopt_unity_visnodes_dedup_set_enabled(1);
                if (perfopt_unity_visnodes_dedup_is_patched() != 1) vn_fails++;

                g_mock24b_calls = 0; g_mock24b_ret = 1u;
                if (fn_vn(obj_r15, obj_rsi, obj_r14) != 1u || g_mock24b_calls != 1) vn_fails++;

                /* r14+0xAC check still rejects bad shadow caster */
                obj_r14[0xACu] = 2u;
                g_mock24b_calls = 0;
                if (fn_vn(obj_r15, obj_rsi, obj_r14) != 0u || g_mock24b_calls != 1) vn_fails++;
                obj_r14[0xACu] = 0u;

                /* mats not ready rejects cleanly */
                g_mock24b_calls = 0; g_mock24b_ret = 0u;
                if (fn_vn(obj_r15, obj_rsi, obj_r14) != 0u || g_mock24b_calls != 1) vn_fails++;

                perfopt_unity_visnodes_dedup_uninstall();
                g_mock24b_calls = 0; g_mock24b_ret = 1u;
                if (fn_vn(obj_r15, obj_rsi, obj_r14) != 1u || g_mock24b_calls != 2) vn_fails++;
            }
            VirtualFree(p24b, 0, MEM_RELEASE);
        }
        printf("UNITY_VISNODES_DEDUP_TEST_FAILS=%d\n", vn_fails);
        iter24_fails += vn_fails;
    }

    {
        /* Test #32 (24C): CheckEntityIdVersion zero-stack leaf + exact cold tail */
        int eid_fails = 0;
        uint8_t* p24c = alloc_near_rwx((uintptr_t)&mock_24c_record_cold);
        if (!p24c) {
            eid_fails++;
        } else {
            memset(p24c, 0xCC, 4096u);
            static const uint8_t kEidPro[47] = {
                0x48u,0x8Bu,0xC4u, 0x57u, 0x48u,0x81u,0xECu,0xE0u,0x00u,0x00u,0x00u,
                0x48u,0x83u,0x39u,0x00u, 0x48u,0x8Bu,0xF9u, 0x0Fu,0x84u,0,0,0,0,
                0x48u,0x89u,0x58u,0x08u, 0x48u,0x8Bu,0x19u, 0x48u,0xC1u,0xEBu,0x20u,
                0x81u,0xFBu,0x05u,0x51u,0xE2u,0x07u, 0x0Fu,0x84u,0,0,0,0
            };
            static const uint8_t kCold9[9] = { 0xB9u,0x02u,0x00u,0x00u,0x00u, 0x48u,0x89u,0x70u,0x10u };
            memcpy(p24c, kEidPro, 47u);
            memcpy(p24c + 47u, kCold9, 9u);

            uint8_t* ep_rbx = p24c + 128u;
            uint8_t* ep_ret = ep_rbx + 5u;
            ep_rbx[0] = 0x48u; ep_rbx[1] = 0x8Bu; ep_rbx[2] = 0x9Cu; ep_rbx[3] = 0x24u;
            uint32_t off_f0 = 0xF0u; memcpy(ep_rbx + 4u, &off_f0, 4u); ep_ret = ep_rbx + 8u;
            ep_ret[0] = 0x48u; ep_ret[1] = 0x81u; ep_ret[2] = 0xC4u;
            uint32_t off_e0 = 0xE0u; memcpy(ep_ret + 3u, &off_e0, 4u);
            ep_ret[7] = 0x5Fu; ep_ret[8] = 0xC3u;

            int32_t r_je1 = bench_rel32((uintptr_t)(p24c + 0x14u), (uintptr_t)ep_ret);
            int32_t r_je2 = bench_rel32((uintptr_t)(p24c + 0x2Bu), (uintptr_t)ep_rbx);
            memcpy(p24c + 0x14u, &r_je1, 4u);
            memcpy(p24c + 0x2Bu, &r_je2, 4u);

            /* At +56 (+0x38): record (rdi, rbx, rax, rsp) via mock_24c_record_cold, then jmp ep_rbx */
            uint8_t* c = p24c + 56u;
            *c++ = 0x48u; *c++ = 0x89u; *c++ = 0xF9u; /* mov rcx, rdi */
            *c++ = 0x48u; *c++ = 0x89u; *c++ = 0xDAu; /* mov rdx, rbx */
            *c++ = 0x49u; *c++ = 0x89u; *c++ = 0xC0u; /* mov r8, rax */
            *c++ = 0x49u; *c++ = 0x89u; *c++ = 0xE1u; /* mov r9, rsp */
            *c++ = 0x49u; *c++ = 0xBAu;
            uintptr_t rc_addr = (uintptr_t)&mock_24c_record_cold;
            memcpy(c, &rc_addr, 8u); c += 8u;
            *c++ = 0x41u; *c++ = 0xFFu; *c++ = 0xD2u; /* call r10 */
            *c++ = 0xE9u;
            int32_t r_ep = bench_rel32((uintptr_t)c, (uintptr_t)ep_rbx);
            memcpy(c, &r_ep, 4u);
            FlushInstructionCache(GetCurrentProcess(), p24c, 256u);

            typedef void (*EidFn)(const uint64_t*);
            EidFn fn_eid = (EidFn)(uintptr_t)p24c;
            uint64_t val_zero = 0ULL;
            uint64_t val_ok   = 0x07E2510512345678ULL;
            uint64_t val_bad  = 0x1122334455667788ULL;

            if (perfopt_unity_entity_id_check_install((uintptr_t)p24c, 128u) != 1) {
                eid_fails++;
            } else {
                perfopt_unity_entity_id_check_set_enabled(1);
                if (perfopt_unity_entity_id_check_is_patched() != 1) eid_fails++;

                g_mock24c_cold_calls = 0;
                fn_eid(&val_zero);
                fn_eid(&val_ok);
                if (g_mock24c_cold_calls != 0) eid_fails++;

                fn_eid(&val_bad);
                if (g_mock24c_cold_calls != 1
                    || g_mock24c_rdi != (uintptr_t)&val_bad
                    || g_mock24c_rbx != 0x11223344ULL
                    || (g_mock24c_rsp & 0xFu) != 0u
                    || g_mock24c_rax != g_mock24c_rsp + 0xE8u)
                {
                    printf("UNITY_ENTITY_ID_CHECK_TEST_FAIL: cold mismatch calls=%d rbx=0x%llX rax=0x%llX rsp=0x%llX\n",
                        g_mock24c_cold_calls, (unsigned long long)g_mock24c_rbx,
                        (unsigned long long)g_mock24c_rax, (unsigned long long)g_mock24c_rsp);
                    eid_fails++;
                }

                perfopt_unity_entity_id_check_uninstall();
                if (perfopt_unity_entity_id_check_is_installed() != 0 || p24c[0] != kEidPro[0]) eid_fails++;
            }
            VirtualFree(p24c, 0, MEM_RELEASE);
        }
        printf("UNITY_ENTITY_ID_CHECK_TEST_FAILS=%d\n", eid_fails);
        iter24_fails += eid_fails;
    }

    {
        /* Test #33 (24D): Transform::IsDirty fast path + slow fence path parity */
        int xd_fails = 0;
        uint8_t* p24d = alloc_near_rwx((uintptr_t)&g_mock24d_shift);
        if (!p24d) {
            xd_fails++;
        } else {
            memset(p24d, 0xCC, 4096u);
            static const uint8_t kXdm97[97] = {
                0x48u,0x89u,0x5Cu,0x24u,0x08u, 0x48u,0x89u,0x74u,0x24u,0x10u, 0x57u, 0x48u,0x83u,0xECu,0x20u,
                0x48u,0x8Bu,0xF1u, 0xBFu,0x01u,0x00u,0x00u,0x00u, 0x8Bu,0x0Du,0,0,0,0, 0x48u,0xD3u,0xE7u,
                0x48u,0x8Bu,0x5Eu,0x60u, 0x48u,0x83u,0x7Bu,0x68u,0x00u, 0x74u,0x14u,
                0x33u,0xD2u, 0x48u,0x8Du,0x4Bu,0x68u, 0xE8u,0,0,0,0,
                0x48u,0x8Du,0x4Bu,0x68u, 0xE8u,0,0,0,0,
                0x48u,0x8Bu,0x46u,0x60u, 0x8Bu,0x56u,0x68u, 0x48u,0x8Bu,0x5Cu,0x24u,0x30u,
                0x48u,0x8Bu,0x74u,0x24u,0x38u, 0x48u,0x8Bu,0x48u,0x40u, 0x48u,0x85u,0x3Cu,0xD1u,
                0x0Fu,0x95u,0xC0u, 0x48u,0x83u,0xC4u,0x20u, 0x5Fu, 0xC3u
            };
            memcpy(p24d, kXdm97, 97u);
            int32_t rs  = bench_rel32((uintptr_t)(p24d + 0x19u), (uintptr_t)&g_mock24d_shift);
            int32_t rc1 = bench_rel32((uintptr_t)(p24d + 0x32u), (uintptr_t)&mock_24d_fence1);
            int32_t rc2 = bench_rel32((uintptr_t)(p24d + 0x3Bu), (uintptr_t)&mock_24d_fence2);
            memcpy(p24d + 0x19u, &rs, 4u);
            memcpy(p24d + 0x32u, &rc1, 4u);
            memcpy(p24d + 0x3Bu, &rc2, 4u);
            FlushInstructionCache(GetCurrentProcess(), p24d, 128u);

            uint64_t masks[4] = { 0ULL, (1ULL << 7), (1ULL << 45) | (1ULL << 63), 0xFFFFFFFFFFFFFFFFULL };
            uint8_t hier[0x80]; memset(hier, 0, sizeof(hier));
            *(uint64_t**)(hier + 0x40u) = masks;
            uint8_t tf[0x80]; memset(tf, 0, sizeof(tf));
            *(uint8_t**)(tf + 0x60u) = hier;

            typedef uint8_t (*XdmFn)(void*);
            XdmFn fn_xdm = (XdmFn)(uintptr_t)p24d;
            uint8_t exp_fast[5][4];
            const uint32_t shifts[5] = { 0u, 7u, 31u, 45u, 63u };
            for (int s = 0; s < 5; ++s) {
                g_mock24d_shift = shifts[s];
                for (int idx = 0; idx < 4; ++idx) {
                    *(uint32_t*)(tf + 0x68u) = (uint32_t)idx;
                    exp_fast[s][idx] = fn_xdm(tf);
                }
            }

            if (perfopt_unity_transform_dirty_install((uintptr_t)p24d, 128u) != 1) {
                xd_fails++;
            } else {
                perfopt_unity_transform_dirty_set_enabled(1);
                if (perfopt_unity_transform_dirty_is_patched() != 1) xd_fails++;
                for (int s = 0; s < 5; ++s) {
                    g_mock24d_shift = shifts[s];
                    for (int idx = 0; idx < 4; ++idx) {
                        *(uint32_t*)(tf + 0x68u) = (uint32_t)idx;
                        *(uint64_t*)(hier + 0x68u) = 0ULL;
                        g_mock24d_fence_calls = 0;
                        uint8_t got = fn_xdm(tf);
                        if (got != exp_fast[s][idx] || g_mock24d_fence_calls != 0) xd_fails++;
                    }
                }
                /* Slow path with fence != 0 */
                g_mock24d_shift = 45u;
                *(uint32_t*)(tf + 0x68u) = 2u;
                *(uint64_t*)(hier + 0x68u) = 0x1234ULL;
                g_mock24d_fence_calls = 0;
                uint8_t got_slow = fn_xdm(tf);
                if (got_slow != 1u || g_mock24d_fence_calls != 11 || *(uint64_t*)(hier + 0x68u) != 0ULL) {
                    printf("UNITY_TRANSFORM_DIRTY_TEST_FAIL: slow path mismatch got=%u calls=%d\n", got_slow, g_mock24d_fence_calls);
                    xd_fails++;
                }

                perfopt_unity_transform_dirty_uninstall();
                if (perfopt_unity_transform_dirty_is_installed() != 0 || memcmp(p24d, kXdm97, 15u) != 0) xd_fails++;
            }
            VirtualFree(p24d, 0, MEM_RELEASE);
        }
        printf("UNITY_TRANSFORM_DIRTY_TEST_FAILS=%d\n", xd_fails);
        iter24_fails += xd_fails;
    }

    {
        /* Test #34 (24E): Playable::CreateFrameData pure-leaf byte-for-byte parity + bench */
        int pfd_fails = 0;
        uint8_t* p24e = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!p24e) {
            pfd_fails++;
        } else {
            memset(p24e, 0xCC, 4096u);
            static const uint8_t kPfd251[251] = {
                0x48u,0x89u,0x5Cu,0x24u,0x08u,0x48u,0x89u,0x74u,0x24u,0x10u,0x57u,0x48u,0x83u,0xECu,0x30u,0x48u,
                0x8Bu,0xBCu,0x24u,0x80u,0x00u,0x00u,0x00u,0x41u,0x8Bu,0xF1u,0x0Fu,0x29u,0x74u,0x24u,0x20u,0x48u,
                0x8Bu,0xDAu,0xF3u,0x0Fu,0x10u,0x74u,0x24u,0x60u,0x0Fu,0x10u,0x01u,0x0Fu,0x11u,0x07u,0x0Fu,0x10u,
                0x49u,0x10u,0x0Fu,0x11u,0x4Fu,0x10u,0x0Fu,0x10u,0x41u,0x20u,0x0Fu,0x11u,0x47u,0x20u,0xF2u,0x0Fu,
                0x10u,0x49u,0x30u,0x0Fu,0x28u,0xC2u,0xF3u,0x0Fu,0x59u,0x44u,0x24u,0x68u,0xF2u,0x0Fu,0x11u,0x4Fu,
                0x30u,0x48u,0x89u,0x57u,0x08u,0x48u,0x8Bu,0x41u,0x08u,0x48u,0x89u,0x47u,0x10u,0x8Bu,0x44u,0x24u,
                0x78u,0x89u,0x47u,0x18u,0x48u,0x8Bu,0x07u,0xF3u,0x0Fu,0x11u,0x57u,0x30u,0xF3u,0x0Fu,0x11u,0x40u,
                0x28u,0x48u,0x8Bu,0x07u,0xF2u,0x0Fu,0x10u,0x44u,0x24u,0x70u,0xF3u,0x0Fu,0x11u,0x50u,0x2Cu,0x48u,
                0x8Bu,0x07u,0xF2u,0x0Fu,0x11u,0x40u,0x30u,0x48u,0x8Bu,0x07u,0x44u,0x89u,0x48u,0x3Cu,0x48u,0x8Bu,
                0x07u,0xF3u,0x0Fu,0x11u,0x70u,0x38u,0x45u,0x85u,0xC9u,0x74u,0x19u,0x41u,0x83u,0xF9u,0x01u,0x75u,
                0x2Bu,0x48u,0x8Bu,0xCAu,0xE8u,0,0,0,0,0x85u,0xC0u,0x74u,0x15u,0xF2u,0x0Fu,0x10u,
                0x4Bu,0x58u,0xEBu,0x05u,0xF2u,0x0Fu,0x10u,0x4Au,0x58u,0x0Fu,0x57u,0xC0u,0x66u,0x0Fu,0x2Fu,0xC8u,
                0x76u,0x0Au,0x48u,0x8Bu,0xCBu,0xE8u,0,0,0,0,0x8Bu,0xF0u,0x48u,0x8Bu,0x07u,0x0Fu,
                0x5Au,0xC6u,0x89u,0x70u,0x44u,0x48u,0x8Bu,0x07u,0x48u,0x8Bu,0x74u,0x24u,0x48u,0x0Fu,0x28u,0x74u,
                0x24u,0x20u,0xF2u,0x0Fu,0x59u,0x43u,0x78u,0x48u,0x8Bu,0x5Cu,0x24u,0x40u,0x66u,0x0Fu,0x5Au,0xC8u,
                0xF3u,0x0Fu,0x11u,0x48u,0x40u,0x48u,0x83u,0xC4u,0x30u,0x5Fu,0xC3u
            };
            static const uint8_t kGps26[26] = {
                0xF2u,0x0Fu,0x10u,0x49u,0x58u, 0x0Fu,0x57u,0xC0u, 0x66u,0x0Fu,0x2Fu,0xC8u,
                0xB8u,0x02u,0x00u,0x00u,0x00u, 0x77u,0x06u, 0x8Bu,0x81u,0x84u,0x00u,0x00u,0x00u, 0xC3u
            };
            uint8_t* gps = p24e + 256u;
            uint8_t* orig_copy = p24e + 512u;
            memcpy(p24e, kPfd251, 251u);
            memcpy(gps, kGps26, 26u);
            int32_t rg1 = bench_rel32((uintptr_t)(p24e + 0xA5u), (uintptr_t)gps);
            int32_t rg2 = bench_rel32((uintptr_t)(p24e + 0xC6u), (uintptr_t)gps);
            memcpy(p24e + 0xA5u, &rg1, 4u);
            memcpy(p24e + 0xC6u, &rg2, 4u);

            memcpy(orig_copy, kPfd251, 251u);
            int32_t og1 = bench_rel32((uintptr_t)(orig_copy + 0xA5u), (uintptr_t)gps);
            int32_t og2 = bench_rel32((uintptr_t)(orig_copy + 0xC6u), (uintptr_t)gps);
            memcpy(orig_copy + 0xA5u, &og1, 4u);
            memcpy(orig_copy + 0xC6u, &og2, 4u);
            FlushInstructionCache(GetCurrentProcess(), p24e, 1024u);

            typedef uint8_t* (*PfdFn)(const uint8_t* src, const uint8_t* node, float dt, int32_t evalMode, float weight, float speed, double time, int32_t frameId, uint8_t* dst);
            PfdFn fn_pfd = (PfdFn)(uintptr_t)p24e;
            PfdFn fn_ref = (PfdFn)(uintptr_t)orig_copy;

            if (perfopt_unity_playable_create_fd_install((uintptr_t)p24e, 320u) != 1) {
                pfd_fails++;
            } else {
                perfopt_unity_playable_create_fd_set_enabled(1);
                if (perfopt_unity_playable_create_fd_is_patched() != 1) pfd_fails++;

                const int32_t modes[5] = { -1, 0, 1, 2, 3 };
                const double delays[4] = { -1.0, 0.0, 0.5, (double)NAN };
                const int32_t states[3] = { 0, 1, 2 };
                uint8_t src_init[56], node_buf[0x90], dst_got[56], dst_ref[56], payload_got[0x50], payload_ref[0x50];

                for (int m = 0; m < 5; ++m) {
                    for (int dl = 0; dl < 4; ++dl) {
                        for (int st = 0; st < 3; ++st) {
                            for (int alias = 0; alias <= 1; ++alias) {
                                memset(node_buf, 0, sizeof(node_buf));
                                *(double*)(node_buf + 0x58u) = delays[dl];
                                *(double*)(node_buf + 0x78u) = 0.75;
                                *(int32_t*)(node_buf + 0x84u) = states[st];
                                for (int k = 0; k < 56; ++k) src_init[k] = (uint8_t)(0xA0u + k);

                                /* Reference run */
                                memset(payload_ref, 0x55u, sizeof(payload_ref));
                                memset(dst_ref, 0x22u, sizeof(dst_ref));
                                if (alias) {
                                    memcpy(dst_ref, src_init, sizeof(dst_ref));
                                    *(uint8_t**)dst_ref = payload_ref;
                                } else {
                                    *(uint8_t**)src_init = payload_ref;
                                }
                                uint8_t* ret_ref = fn_ref(alias ? dst_ref : src_init, node_buf, 0.016f, modes[m], 0.8f, 1.5f, 12.345, 777, dst_ref);

                                /* Patched run */
                                memset(payload_got, 0x55u, sizeof(payload_got));
                                memset(dst_got, 0x22u, sizeof(dst_got));
                                if (alias) {
                                    memcpy(dst_got, src_init, sizeof(dst_got));
                                    *(uint8_t**)dst_got = payload_got;
                                } else {
                                    *(uint8_t**)src_init = payload_got;
                                }
                                uint8_t* ret_got = fn_pfd(alias ? dst_got : src_init, node_buf, 0.016f, modes[m], 0.8f, 1.5f, 12.345, 777, dst_got);

                                if (ret_got != payload_got || ret_ref != payload_ref
                                    || memcmp(dst_got + 8u, dst_ref + 8u, sizeof(dst_got) - 8u) != 0
                                    || memcmp(payload_got, payload_ref, sizeof(payload_got)) != 0)
                                {
                                    printf("UNITY_PLAYABLE_CREATE_FD_TEST_FAIL: m=%d dl=%d st=%d alias=%d\n", modes[m], dl, states[st], alias);
                                    pfd_fails++;
                                }
                            }
                        }
                    }
                }

                /* 10M-iteration microbench: orig_copy vs patched p24e */
                memset(node_buf, 0, sizeof(node_buf));
                *(double*)(node_buf + 0x58u) = 0.0;
                *(double*)(node_buf + 0x78u) = 0.75;
                *(int32_t*)(node_buf + 0x84u) = 1;
                *(uint8_t**)src_init = payload_got;
                LARGE_INTEGER freq, t0, t1, t2;
                QueryPerformanceFrequency(&freq);
                QueryPerformanceCounter(&t0);
                for (int r = 0; r < 10000000; ++r) {
                    fn_ref(src_init, node_buf, 0.016f, 1, 0.8f, 1.5f, 12.345, r, dst_ref);
                }
                QueryPerformanceCounter(&t1);
                for (int r = 0; r < 10000000; ++r) {
                    fn_pfd(src_init, node_buf, 0.016f, 1, 0.8f, 1.5f, 12.345, r, dst_got);
                }
                QueryPerformanceCounter(&t2);
                double orig_ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
                double opt_ms  = (double)(t2.QuadPart - t1.QuadPart) * 1000.0 / (double)freq.QuadPart;
                printf("24E_CREATE_FD_10Mx_MS=%.3f -> %.3f (%.2fx)\n", orig_ms, opt_ms, orig_ms / (opt_ms > 0.001 ? opt_ms : 0.001));

                perfopt_unity_playable_create_fd_uninstall();
                if (perfopt_unity_playable_create_fd_is_installed() != 0 || memcmp(p24e, kPfd251, 16u) != 0) pfd_fails++;
            }
            VirtualFree(p24e, 0, MEM_RELEASE);
        }
        printf("UNITY_PLAYABLE_CREATE_FD_TEST_FAILS=%d\n", pfd_fails);
        iter24_fails += pfd_fails;
    }

    int iter25_fails = 0;
    {
        /* Test 35 (25A): JobQueue::ProcessJobs worker spin threshold atomic patch */
        int spin_fails = 0;
        static const uint8_t kSpinAnchor32[32] = {
            0x8Bu, 0x4Cu, 0x24u, 0x34u,
            0x8Bu, 0xC1u,
            0xFFu, 0xC1u,
            0x89u, 0x4Cu, 0x24u, 0x34u,
            0x83u, 0xF8u, 0x0Au,
            0x0Fu, 0x8Cu, 0x8Du, 0x00u, 0x00u, 0x00u,
            0x41u, 0x8Bu, 0x06u,
            0xC7u, 0x44u, 0x24u, 0x34u, 0x00u, 0x00u, 0x00u, 0x00u
        };
        uint8_t* p25 = (uint8_t*)VirtualAlloc(NULL, 512u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p25 == NULL) {
            spin_fails++;
        } else {
            memset(p25, 0x90, 512u);
            memcpy(p25 + 16u, kSpinAnchor32, 32u);
            /* Fail-closed if +0x90 is not E8 */
            if (perfopt_unity_job_spin_install((uintptr_t)p25, 512u, 48u) != 0) spin_fails++;
            p25[16u + 0x90u] = 0xE8u;

            /* Clamping check + atomic patch to 48 (0x30) */
            if (perfopt_unity_job_spin_install((uintptr_t)p25, 512u, 200u) != 1) {
                spin_fails++;
            } else {
                perfopt_unity_job_spin_set_enabled(1);
                if (perfopt_unity_job_spin_is_patched() != 1
                    || perfopt_unity_job_spin_get_count() != 127u
                    || p25[16u + 14u] != 127u
                    || perfopt_unity_job_spin_get_site() != (uintptr_t)(p25 + 16u + 12u))
                {
                    spin_fails++;
                }
                perfopt_unity_job_spin_set_count(48u);
                if (perfopt_unity_job_spin_get_count() != 48u || p25[16u + 14u] != 48u) spin_fails++;
                perfopt_unity_job_spin_set_enabled(0);
                if (perfopt_unity_job_spin_is_patched() != 0
                    || perfopt_unity_job_spin_get_count() != 10u
                    || p25[16u + 14u] != 0x0Au)
                {
                    spin_fails++;
                }
                perfopt_unity_job_spin_set_enabled(1);
                perfopt_unity_job_spin_uninstall();
                if (perfopt_unity_job_spin_is_installed() != 0 || memcmp(p25 + 16u, kSpinAnchor32, 32u) != 0) {
                    spin_fails++;
                }
            }
            VirtualFree(p25, 0, MEM_RELEASE);
        }
        printf("UNITY_JOB_SPIN_TEST_FAILS=%d\n", spin_fails);
        iter25_fails += spin_fails;
    }

    int wave3_fails = 0;
    {
        /* Test 36 (W3A): UnityAnimFilterOpt PlayableGraph::EvaluateAndWait + CollectActiveAnimators */
        int w3a_fails = 0;
        const uintptr_t pg_anchor_ref = (uintptr_t)&mock_pg_schedule_parallel_for;
        uint8_t* pw3a = alloc_near_rwx(pg_anchor_ref);
        if (pw3a == NULL) {
            w3a_fails++;
        } else {
            memset(pw3a, 0xCC, 4096u);
            /* Mock EvaluateAndWait wrapper at pw3a + 0: uint64_t fn_pg(uint8_t* rdi_mgr, int idx) */
            uint8_t* fn_pg = pw3a;
            uint8_t* p = fn_pg;
            *p++ = 0x53u; *p++ = 0x55u; *p++ = 0x57u; *p++ = 0x41u; *p++ = 0x54u; /* push rbx, rbp, rdi, r12 */
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xECu; *p++ = 0x58u; /* sub rsp, 0x58 (rsp%16==0) */
            *p++ = 0x48u; *p++ = 0x89u; *p++ = 0xCFu;               /* mov rdi, rcx (mgr) */
            *p++ = 0x49u; *p++ = 0x89u; *p++ = 0xD4u;               /* mov r12, rdx (idx) */
            *p++ = 0x31u; *p++ = 0xEDu;                             /* xor ebp, ebp (0) */
            *p++ = 0x49u; *p++ = 0x8Du; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x05u; /* lea rax, [r12+5] */
            *p++ = 0x48u; *p++ = 0xC1u; *p++ = 0xE0u; *p++ = 0x05u; /* shl rax, 5 */
            *p++ = 0x4Cu; *p++ = 0x8Bu; *p++ = 0x0Cu; *p++ = 0x38u; /* mov r9, [rax+rdi] */
            static const uint8_t kPgHead38[38] = {
                0x48u, 0x8Du, 0x4Cu, 0x24u, 0x40u,
                0x4Du, 0x8Bu, 0xC4u,
                0x89u, 0x6Cu, 0x24u, 0x28u,
                0x49u, 0xC1u, 0xE0u, 0x05u,
                0x48u, 0x89u, 0x6Cu, 0x24u, 0x40u,
                0x89u, 0x6Cu, 0x24u, 0x48u,
                0x48u, 0x89u, 0x6Cu, 0x24u, 0x20u,
                0x4Du, 0x8Bu, 0x84u, 0x38u, 0x90u, 0x00u, 0x00u, 0x00u
            };
            memcpy(p, kPgHead38, 38u); p += 38u;
            uint8_t* pg_e8_site = p;
            uint8_t orig_pg5[5];
            *p++ = 0xE8u;
            int32_t rel_pg = bench_rel32((uintptr_t)p, (uintptr_t)&mock_pg_schedule_parallel_for);
            memcpy(p, &rel_pg, 4u); p += 4u;
            memcpy(orig_pg5, pg_e8_site, 5u);
            *p++ = 0x48u; *p++ = 0x39u; *p++ = 0x6Cu; *p++ = 0x24u; *p++ = 0x40u; /* cmp [rsp+0x40], rbp */
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x40u; /* mov rax, [rsp+0x40] */
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xC4u; *p++ = 0x58u;
            *p++ = 0x41u; *p++ = 0x5Cu; *p++ = 0x5Fu; *p++ = 0x5Du; *p++ = 0x5Bu; *p++ = 0xC3u;

            /* Mock CollectActiveAnimators at pw3a + 512: int32_t fn_ac(uintptr_t anim_rbx, uintptr_t test_rax) */
            uint8_t* fn_ac = pw3a + 512u;
            uint8_t* q = fn_ac;
            *q++ = 0x53u; *q++ = 0x56u; /* push rbx, rsi */
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x48u; /* sub rsp, 0x48 (2*8+8+0x48 -> rsp%16==0!) */
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0xCBu; /* mov rbx, rcx (anim) */
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0xD0u; /* mov rax, rdx (nonnull) */
            static const uint8_t kAcBlk1[10] = { 0x89u,0x44u,0x24u,0x30u, 0x48u,0x8Bu,0xF0u, 0x48u,0x85u,0xC0u };
            memcpy(q, kAcBlk1, 10u); q += 10u;
            *q++ = 0x0Fu; *q++ = 0x84u;
            uint8_t* je_disp = q; q += 4u;
            uint8_t* ac_patch_site = q;
            static const uint8_t kAcCall12[12] = {
                0x48u,0x8Bu,0x13u, 0x48u,0x8Bu,0xCBu, 0xFFu,0x92u,0xD8u,0x00u,0x00u,0x00u
            };
            memcpy(q, kAcCall12, 12u); q += 12u;
            *q++ = 0x84u; *q++ = 0xC0u; /* test al, al */
            *q++ = 0x75u; *q++ = 0x0Du; /* jne +0x0D -> skip body to ret_kept */
            /* if fell through (al==0), return 0 */
            *q++ = 0x31u; *q++ = 0xC0u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x48u; *q++ = 0x5Eu; *q++ = 0x5Bu; *q++ = 0xC3u;
            /* pad 4 bytes so jne +0x0D (9+4=13) lands at ret_kept */
            for (int z = 0; z < 4; ++z) *q++ = 0x90u;
            /* ret_kept: return 1 */
            *q++ = 0xB8u; *q++ = 0x01u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x48u; *q++ = 0x5Eu; *q++ = 0x5Bu; *q++ = 0xC3u;
            /* skip_target: return 2 */
            uint8_t* ac_skip_dst = q;
            *q++ = 0xB8u; *q++ = 0x02u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x48u; *q++ = 0x5Eu; *q++ = 0x5Bu; *q++ = 0xC3u;
            int32_t je_rel = bench_rel32((uintptr_t)je_disp, (uintptr_t)ac_skip_dst);
            memcpy(je_disp, &je_rel, 4u);
            FlushInstructionCache(GetCurrentProcess(), pw3a, 1024u);

            typedef uint64_t (*MockPgFn)(uint8_t* mgr, int idx);
            typedef int32_t (*MockAcFn)(uintptr_t anim_rbx, uintptr_t nonnull);
            MockPgFn f_pg = (MockPgFn)(uintptr_t)fn_pg;
            MockAcFn f_ac = (MockAcFn)(uintptr_t)fn_ac;

            if (perfopt_unity_anim_filter_install((uintptr_t)pw3a, 1024u) != 1) {
                printf("W3A_ANIM_FILTER_TEST_FAIL: install\n");
                w3a_fails++;
            } else {
                uint8_t anim0[0x680], anim1[0x680], anim2[0x680], anim2_arms[0x680], anim_scene[0x680];
                memset(anim0, 0, sizeof(anim0)); memset(anim1, 0, sizeof(anim1));
                memset(anim2, 0, sizeof(anim2)); memset(anim2_arms, 0, sizeof(anim2_arms));
                memset(anim_scene, 0, sizeof(anim_scene));
                uintptr_t vtbl_ac[32]; memset(vtbl_ac, 0, sizeof(vtbl_ac));
                vtbl_ac[0xD8u / 8u] = (uintptr_t)&mock_ac_is_visible;
                *(uintptr_t*)anim0 = (uintptr_t)vtbl_ac;
                *(uintptr_t*)anim1 = (uintptr_t)vtbl_ac;
                *(uintptr_t*)anim2 = (uintptr_t)vtbl_ac;
                *(uintptr_t*)anim2_arms = (uintptr_t)vtbl_ac;
                *(uintptr_t*)anim_scene = (uintptr_t)vtbl_ac;

                uint8_t g0[0x40], g1[0x40], g2[0x40], g2a[0x40], gs[0x40];
                memset(g0, 0, sizeof(g0)); memset(g1, 0, sizeof(g1)); memset(g2, 0, sizeof(g2));
                memset(g2a, 0, sizeof(g2a)); memset(gs, 0, sizeof(gs));
                uint8_t he0[0x40], he1[0x40], he2[0x40], he2a[0x40];
                memset(he0, 0, sizeof(he0)); memset(he1, 0, sizeof(he1));
                memset(he2, 0, sizeof(he2)); memset(he2a, 0, sizeof(he2a));

                /* Wire Animator+0x638 / +0x640 -> HandleEntry+0x20 / +0x28 -> PlayableGraph* */
                *(uintptr_t*)(anim0 + 0x638u) = (uintptr_t)he0; *(uint32_t*)(anim0 + 0x640u) = 0x11u;
                *(uint32_t*)(he0 + 0x20u) = 0x10u; *(uintptr_t*)(he0 + 0x28u) = (uintptr_t)g0;
                *(uintptr_t*)(anim1 + 0x638u) = (uintptr_t)he1; *(uint32_t*)(anim1 + 0x640u) = 0x21u;
                *(uint32_t*)(he1 + 0x20u) = 0x20u; *(uintptr_t*)(he1 + 0x28u) = (uintptr_t)g1;
                *(uintptr_t*)(anim2 + 0x638u) = (uintptr_t)he2; *(uint32_t*)(anim2 + 0x640u) = 0x31u;
                *(uint32_t*)(he2 + 0x20u) = 0x30u; *(uintptr_t*)(he2 + 0x28u) = (uintptr_t)g2;
                *(uintptr_t*)(anim2_arms + 0x638u) = (uintptr_t)he2a; *(uint32_t*)(anim2_arms + 0x640u) = 0x41u;
                *(uint32_t*)(he2a + 0x20u) = 0x40u; *(uintptr_t*)(he2a + 0x28u) = (uintptr_t)g2a;

                g_mock_pg_watch_graphs[0] = (uintptr_t)g0;
                g_mock_pg_watch_graphs[1] = (uintptr_t)g1;
                g_mock_pg_watch_graphs[2] = (uintptr_t)g2;
                g_mock_pg_watch_graphs[3] = (uintptr_t)g2a;
                g_mock_pg_watch_graphs[4] = (uintptr_t)gs;

                /* DirectorManager struct entries at mgr+0x90 (ptr) & mgr+0xA0 (count=5) for idx=0 */
                uint8_t pg_entries[5 * 0x50u]; memset(pg_entries, 0, sizeof(pg_entries));
                uintptr_t g_ptrs[5] = { (uintptr_t)g0, (uintptr_t)g1, (uintptr_t)g2, (uintptr_t)g2a, (uintptr_t)gs };
                for (int i = 0; i < 5; ++i) {
                    *(float*)(pg_entries + i * 0x50u + 0x08u) = 0.01f;
                    *(uintptr_t*)(pg_entries + i * 0x50u + 0x48u) = g_ptrs[i];
                }
                uint8_t mgr[0x200]; memset(mgr, 0, sizeof(mgr));
                *(uintptr_t*)(mgr + 0x90u) = (uintptr_t)pg_entries;
                *(uint64_t*)(mgr + 0xA0u) = 5u;

                uintptr_t b_arr[3] = { (uintptr_t)anim0, (uintptr_t)anim1, (uintptr_t)anim2 };
                uintptr_t a_arr[3] = { 0u, 0u, (uintptr_t)anim2_arms };
                uint8_t t_arr[3] = { 0u, 1u, 2u };
                uint8_t k_arr[3] = { 0u, 0u, 1u };
                perfopt_unity_anim_filter_set_enabled(1);
                perfopt_unity_anim_filter_set_raid_active(1);
                perfopt_unity_anim_filter_set_filter_ai_arms(1);
                perfopt_unity_anim_filter_set_stride_masks(3u, 7u);
                perfopt_unity_anim_filter_sync_bots(3, b_arr, a_arr, NULL, NULL, t_arr, k_arr);

                /* Frames 1..3: anim0(T0) & gs(scene) run; anim1(T1,b=0) & anim2/arms(T2,b=1) skip */
                for (uint32_t f = 1u; f <= 3u; ++f) {
                    perfopt_unity_anim_filter_set_frame(f);
                    f_pg(mgr, 0);
                    if (g_mock_pg_last_count != 2u || g_mock_pg_last_dt_by_graph[0] < 0.0f || g_mock_pg_last_dt_by_graph[4] < 0.0f
                        || g_mock_pg_last_dt_by_graph[1] >= 0.0f || g_mock_pg_last_dt_by_graph[2] >= 0.0f)
                    {
                        printf("W3A_ANIM_FILTER_TEST_FAIL: frame=%u pg filter (cnt=%llu)\n", f, (unsigned long long)g_mock_pg_last_count);
                        w3a_fails++;
                    }
                    if (f_ac((uintptr_t)anim0, 1u) != 1 || f_ac((uintptr_t)anim_scene, 1u) != 1
                        || f_ac((uintptr_t)anim1, 1u) != 2 || f_ac((uintptr_t)anim2, 1u) != 2 || f_ac((uintptr_t)anim2_arms, 1u) != 2)
                    {
                        printf("W3A_ANIM_FILTER_TEST_FAIL: frame=%u ac collect mismatch\n", f);
                        w3a_fails++;
                    }
                }
                /* Frame 4: (4+0)&3==0 -> anim1 runs with accumulated dt=0.04f; anim2(b=1 -> (4+1)&7=5) still skips */
                perfopt_unity_anim_filter_set_frame(4u);
                f_pg(mgr, 0);
                if (g_mock_pg_last_count != 3u || fabsf(g_mock_pg_last_dt_by_graph[1] - 0.04f) > 1e-4f
                    || f_ac((uintptr_t)anim1, 1u) != 1 || f_ac((uintptr_t)anim2, 1u) != 2)
                {
                    printf("W3A_ANIM_FILTER_TEST_FAIL: frame=4 dt flush (cnt=%llu dt1=%.4f)\n",
                           (unsigned long long)g_mock_pg_last_count, g_mock_pg_last_dt_by_graph[1]);
                    w3a_fails++;
                }
                /* Frame 5: Hardware visibility anim2[+0x1A1]=1 triggers 0-frame wake for BOTH anim2 AND anim2_arms! */
                anim2[0x1A1u] = 1u;
                perfopt_unity_anim_filter_set_frame(5u);
                f_pg(mgr, 0);
                if (g_mock_pg_last_count != 4u
                    || fabsf(g_mock_pg_last_dt_by_graph[2] - 0.05f) > 1e-4f
                    || fabsf(g_mock_pg_last_dt_by_graph[3] - 0.05f) > 1e-4f
                    || f_ac((uintptr_t)anim2, 1u) != 1 || f_ac((uintptr_t)anim2_arms, 1u) != 1)
                {
                    printf("W3A_ANIM_FILTER_TEST_FAIL: 0-frame hw wake (cnt=%llu dt2=%.4f dt2a=%.4f)\n",
                           (unsigned long long)g_mock_pg_last_count, g_mock_pg_last_dt_by_graph[2], g_mock_pg_last_dt_by_graph[3]);
                    w3a_fails++;
                }
                /* Frame 6: g_ignore_hw_vis=1 must suppress shadow-cascade m_Visible wakeups for anim2 (Tier 2). */
                perfopt_unity_anim_filter_set_ignore_hw_visible(1);
                perfopt_unity_anim_filter_set_frame(6u);
                if (f_ac((uintptr_t)anim2, 1u) != 2) {
                    printf("W3A_ANIM_FILTER_TEST_FAIL: ignore_hw_vis=1 did not suppress hw wake\n");
                    w3a_fails++;
                }
                perfopt_unity_anim_filter_set_ignore_hw_visible(0);
                anim2[0x1A1u] = 0u;
                /* Fence skip when only anim1 (skipped) is submitted -> ScheduleParallelFor not called, fence stays 0 */
                *(uint64_t*)(mgr + 0xA0u) = 1u;
                *(uintptr_t*)(pg_entries + 0x48u) = (uintptr_t)g1;
                int before_calls = g_mock_pg_sched_calls;
                uint64_t fence_out = f_pg(mgr, 0);
                if (g_mock_pg_sched_calls != before_calls || fence_out != 0u) {
                    printf("W3A_ANIM_FILTER_TEST_FAIL: empty fence skip failed\n");
                    w3a_fails++;
                }

                perfopt_unity_anim_filter_uninstall();
                if (perfopt_unity_anim_filter_is_installed() != 0
                    || memcmp(pg_e8_site, orig_pg5, 5u) != 0
                    || memcmp(ac_patch_site, kAcCall12, 12u) != 0)
                {
                    printf("W3A_ANIM_FILTER_TEST_FAIL: uninstall restore\n");
                    w3a_fails++;
                }
            }
            VirtualFree(pw3a, 0, MEM_RELEASE);
        }
        printf("W3A_ANIM_FILTER_TEST_FAILS=%d\n", w3a_fails);
        wave3_fails += w3a_fails;

        /* Test 37 (W3B.3): AudioSourceCullingHandler.GetPosition 10B prologue cache */
        int w3b_fails = 0;
        uint8_t* pw3b = alloc_near_rwx((uintptr_t)&mock_audio_get_pos);
        if (pw3b == NULL) {
            w3b_fails++;
        } else {
            memset(pw3b, 0xCC, 512u);
            static const uint8_t kAudPos16[16] = {
                0x48u,0x89u,0x5Cu,0x24u,0x10u, 0x56u, 0x48u,0x83u,0xECu,0x30u,
                0x48u,0x8Bu,0xF1u, 0x4Du,0x85u,0xC0u
            };
            uint8_t* q = pw3b;
            memcpy(q, kAudPos16, 16u); q += 16u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u;
            *q++ = 0x5Eu;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x10u;
            *q++ = 0xFFu; *q++ = 0x25u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
            uint64_t tgt = (uint64_t)(uintptr_t)&mock_audio_get_pos;
            memcpy(q, &tgt, 8u);
            FlushInstructionCache(GetCurrentProcess(), pw3b, 64u);

            typedef float* (*AudPosFn)(float*, uintptr_t, uintptr_t, uintptr_t);
            AudPosFn f_pos = (AudPosFn)(uintptr_t)pw3b;
            uint8_t src[0x20]; memset(src, 0, sizeof(src));
            *(uintptr_t*)(src + 0x10u) = 0x55667788ULL;

            if (perfopt_audio_pos_hook_install((uintptr_t)pw3b, 0x10) != 1) {
                w3b_fails++;
            } else {
                perfopt_audio_pos_hook_set_max_age(16);
                perfopt_audio_pos_hook_set_enabled(1);
                perfopt_audio_pos_hook_set_frame(100u);
                g_mock_audio_pos_calls = 0;
                float outv[3] = { 0 };
                float* r1 = f_pos(outv, 1u, (uintptr_t)src, 0u);
                g_mock_audio_pos_vec[0] = 99.0f;
                perfopt_audio_pos_hook_set_frame(105u);
                float outv2[3] = { 0 };
                float* r2 = f_pos(outv2, 1u, (uintptr_t)src, 0u);
                if (r1 != outv || r2 != outv2 || g_mock_audio_pos_calls != 1 || fabsf(outv2[0] - 11.5f) > 1e-4f) {
                    printf("W3B_AUDIO_POS_TEST_FAIL: cache hit mismatch (calls=%d x=%.2f)\n", g_mock_audio_pos_calls, outv2[0]);
                    w3b_fails++;
                }
                /* Expiry at +25 frames refreshes */
                perfopt_audio_pos_hook_set_frame(125u);
                float* r3 = f_pos(outv2, 1u, (uintptr_t)src, 0u);
                if (r3 != outv2 || g_mock_audio_pos_calls != 2 || fabsf(outv2[0] - 99.0f) > 1e-4f) {
                    printf("W3B_AUDIO_POS_TEST_FAIL: expiry refresh failed\n");
                    w3b_fails++;
                }
                /* Destroyed cachedPtr==0 bypasses cache safely */
                *(uintptr_t*)(src + 0x10u) = 0u;
                f_pos(outv2, 1u, (uintptr_t)src, 0u);
                if (g_mock_audio_pos_calls != 3) {
                    printf("W3B_AUDIO_POS_TEST_FAIL: destroyed ptr bypass failed\n");
                    w3b_fails++;
                }
                g_mock_audio_pos_vec[0] = 11.5f;
                perfopt_audio_pos_hook_uninstall();
                if (perfopt_audio_pos_hook_is_installed() != 0 || memcmp(pw3b, kAudPos16, 10u) != 0) {
                    printf("W3B_AUDIO_POS_TEST_FAIL: uninstall restore failed\n");
                    w3b_fails++;
                }
            }
            VirtualFree(pw3b, 0, MEM_RELEASE);
        }
        printf("W3B_AUDIO_POS_TEST_FAILS=%d\n", w3b_fails);
        wave3_fails += w3b_fails;

        /* Test 38 (W3C.1): ArmsLateUpdate local stride & notify_manual_sync */
        int w3c_fails = 0;
        const uintptr_t lp_fake = 0x3000001000ULL;
        const uintptr_t ai_fake = 0x3000002000ULL;
        uint8_t* pw3c = alloc_near_rwx((uintptr_t)&mock_audio_body);
        if (pw3c == NULL) {
            w3c_fails++;
        } else {
            memset(pw3c, 0xCC, 512u);
            /* Mock ArmsLateUpdate calling 2x `33 C9 E8 -> mock_audio_body` using rbx=Player* */
            uint8_t* q = pw3c;
            *q++ = 0x53u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x20u; /* push rbx; sub rsp, 0x20 */
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0xCBu; /* mov rbx, rcx */
            for (int s = 0; s < 2; ++s) {
                *q++ = 0x33u; *q++ = 0xC9u; *q++ = 0xE8u;
                int32_t r = bench_rel32((uintptr_t)q, (uintptr_t)&mock_audio_body);
                memcpy(q, &r, 4u); q += 4u;
            }
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x20u; *q++ = 0x5Bu; *q++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), pw3c, 128u);

            typedef void (*MockArmsFn)(uintptr_t player);
            MockArmsFn f_arms = (MockArmsFn)(uintptr_t)pw3c;
            if (perfopt_arms_sync_elide_install((uintptr_t)pw3c, 64u, (uintptr_t)&mock_audio_body) != 1) {
                w3c_fails++;
            } else {
                perfopt_trig_budget_hook_set_local_player(lp_fake);
                perfopt_arms_sync_elide_set_raid_active(1);
                perfopt_arms_sync_elide_set_elide_ai(0);
                perfopt_arms_sync_elide_set_local_stride(2);
                perfopt_arms_sync_elide_set_enabled(1);

                g_mock_audio_calls = 0;
                perfopt_bot_late_set_frame(10u); f_arms(lp_fake); /* even -> exec (+2) */
                perfopt_bot_late_set_frame(11u); f_arms(lp_fake); /* odd  -> elided (+0) */
                perfopt_bot_late_set_frame(12u);
                perfopt_arms_sync_elide_notify_manual_sync(12u);
                f_arms(lp_fake); /* already manually synced on f=12 -> elided (+0) */
                f_arms(ai_fake); /* elide_ai=0 -> exec (+2) */
                if (g_mock_audio_calls != 4) {
                    printf("W3C_ARMS_STRIDE_TEST_FAIL: expected 4 sync calls, got %d\n", g_mock_audio_calls);
                    w3c_fails++;
                }
                perfopt_arms_sync_elide_set_local_stride(4);
                g_mock_audio_calls = 0;
                perfopt_bot_late_set_frame(16u); f_arms(lp_fake); /* %4==0 -> exec (+2) */
                perfopt_bot_late_set_frame(17u); f_arms(lp_fake); /* %4==1 -> elide (+0) */
                perfopt_bot_late_set_frame(18u); f_arms(lp_fake); /* %4==2 -> elide (+0) */
                perfopt_bot_late_set_frame(19u); f_arms(lp_fake); /* %4==3 -> elide (+0) */
                if (g_mock_audio_calls != 2 || perfopt_arms_sync_elide_get_local_stride() != 4) {
                    printf("W3C_ARMS_STRIDE_TEST_FAIL: expected 2 sync calls for stride=4, got %d\n", g_mock_audio_calls);
                    w3c_fails++;
                }

                perfopt_arms_sync_elide_uninstall();
                perfopt_trig_budget_hook_set_local_player(0u);
            }
            VirtualFree(pw3c, 0, MEM_RELEASE);
        }
        printf("W3C_ARMS_STRIDE_TEST_FAILS=%d\n", w3c_fails);
        wave3_fails += w3c_fails;
    }

    int wave4_fails = 0;
    {
        /* Test 39 (28A): MeshRenderer::BuildVisibleNodes Two-Stage Lookahead Prefetch */
        int vis_pf_fails = 0;
        static const uint8_t kPre4[4]   = { 0x4Du, 0x89u, 0x7Bu, 0xC0u };
        static const uint8_t kSite10[10] = { 0x8Bu, 0x4Du, 0x10u, 0x48u, 0x63u, 0xC1u, 0x48u, 0x63u, 0x14u, 0x82u };
        static const uint8_t kPost5[5]  = { 0x4Du, 0x85u, 0xC0u, 0x74u, 0x0Eu };
        uint8_t* pw4 = alloc_near_rwx((uintptr_t)&perfopt_unity_visnodes_prefetch_install);
        if (pw4 == NULL) {
            vis_pf_fails++;
        } else {
            memset(pw4, 0xCC, 4096u);
            /* Mock loop signature:
               uint64_t mock_vis_loop(uint32_t end, const int32_t* indices, const uintptr_t* entries, uint8_t* ctx_rbp, uint8_t* opt_mask_r8) */
            uint8_t* fn = pw4;
            uint8_t* q = fn;
            *q++ = 0x53u; *q++ = 0x55u; *q++ = 0x56u; *q++ = 0x57u;
            *q++ = 0x41u; *q++ = 0x54u; *q++ = 0x41u; *q++ = 0x56u; *q++ = 0x41u; *q++ = 0x57u; /* 7 pushes (56B) */
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x50u; /* sub rsp, 0x50 (rsp%16 == 8 -> stack args / locals) */
            *q++ = 0x4Cu; *q++ = 0x8Du; *q++ = 0x9Cu; *q++ = 0x24u; *q++ = 0x80u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; /* lea r11, [rsp+0x80] */
            *q++ = 0x4Du; *q++ = 0x89u; *q++ = 0xCDu; /* mov rbp, r9 (ctx) */
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0xC7u; /* ... fix: rcx=end, rdx=indices, r8=entries, r9=ctx, [rsp+0xB0]=mask */
            /* Re-write argument staging cleanly from rsp+0xB0 (7 pushes + 0x50 = 0x88; ret=0x88, arg5=[rsp+0x88+0x28]=[rsp+0xB0]) */
            q = fn + 14u;
            *q++ = 0x4Cu; *q++ = 0x8Du; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x60u; /* lea r11, [rsp+0x60] so [r11-0x40]=[rsp+0x20] scratch */
            *q++ = 0x4Cu; *q++ = 0x89u; *q++ = 0xCDu; /* mov rbp, r9 */
            *q++ = 0x4Cu; *q++ = 0x89u; *q++ = 0xC7u; /* mov rdi, r8 (entries) */
            *q++ = 0x89u; *q++ = 0x4Cu; *q++ = 0x24u; *q++ = 0x38u; /* mov [rsp+0x38], ecx (end) */
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x54u; *q++ = 0x24u; *q++ = 0x40u; /* mov [rsp+0x40], rdx (indices) */
            *q++ = 0x4Cu; *q++ = 0x8Bu; *q++ = 0x84u; *q++ = 0x24u; *q++ = 0xB0u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; /* mov r8, [rsp+0xB0] (mask) */
            *q++ = 0x45u; *q++ = 0x31u; *q++ = 0xE4u; /* xor r12d, r12d (sum) */
            *q++ = 0x45u; *q++ = 0x31u; *q++ = 0xF6u; /* xor r14d, r14d (0) */
            *q++ = 0xC7u; *q++ = 0x45u; *q++ = 0x10u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; /* mov dword [rbp+0x10], 0 */
            *q++ = 0x39u; *q++ = 0x4Du; *q++ = 0x10u; /* cmp [rbp+0x10], ecx */
            *q++ = 0x0Fu; *q++ = 0x83u;
            uint8_t* exit_jae = q; q += 4u;

            memcpy(q, kPre4, 4u); q += 4u;
            uint8_t* loop_site = q;
            memcpy(q, kSite10, 10u); q += 10u;
            memcpy(q, kPost5, 5u); q += 5u;
            /* 14 bytes when r8 != NULL (je +0x0E skips these exact 14 bytes) */
            *q++ = 0x42u; *q++ = 0x0Fu; *q++ = 0xB6u; *q++ = 0x0Cu; *q++ = 0x01u; /* movzx ecx, byte [rcx + r8] */
            *q++ = 0x44u; *q++ = 0x01u; *q++ = 0xE1u; /* ... wait: add r12d, ecx (41 01 CC)! */
            q -= 3;
            *q++ = 0x41u; *q++ = 0x01u; *q++ = 0xCCu; /* add r12d, ecx */
            for (int n = 0; n < 6; ++n) *q++ = 0x90u;

            /* body (+14B): read entries[idx] and [MeshRenderer + 0x140] */
            *q++ = 0x48u; *q++ = 0x8Du; *q++ = 0x1Cu; *q++ = 0x52u; /* lea rbx, [rdx + rdx*2] */
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x04u; *q++ = 0xDFu; /* mov rax, [rdi + rbx*8] */
            *q++ = 0x48u; *q++ = 0x85u; *q++ = 0xC0u; /* test rax, rax */
            *q++ = 0x74u; *q++ = 0x07u; /* je +7 */
            *q++ = 0x44u; *q++ = 0x03u; *q++ = 0xA0u; *q++ = 0xF0u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; /* add r12d, [rax + 0xF0] */
            *q++ = 0xFFu; *q++ = 0x45u; *q++ = 0x10u; /* inc dword [rbp+0x10] */
            *q++ = 0x8Bu; *q++ = 0x44u; *q++ = 0x24u; *q++ = 0x38u; /* mov eax, [rsp+0x38] */
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x54u; *q++ = 0x24u; *q++ = 0x40u; /* mov rdx, [rsp+0x40] */
            *q++ = 0x39u; *q++ = 0x45u; *q++ = 0x10u; /* cmp [rbp+0x10], eax */
            *q++ = 0x0Fu; *q++ = 0x82u;
            int32_t back_rel = bench_rel32((uintptr_t)q, (uintptr_t)loop_site);
            memcpy(q, &back_rel, 4u); q += 4u;

            uint8_t* done_lbl = q;
            int32_t exit_rel = bench_rel32((uintptr_t)exit_jae, (uintptr_t)done_lbl);
            memcpy(exit_jae, &exit_rel, 4u);
            *q++ = 0x44u; *q++ = 0x89u; *q++ = 0xE0u; /* mov eax, r12d */
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x50u;
            *q++ = 0x41u; *q++ = 0x5Fu; *q++ = 0x41u; *q++ = 0x5Eu; *q++ = 0x41u; *q++ = 0x5Cu;
            *q++ = 0x5Fu; *q++ = 0x5Eu; *q++ = 0x5Du; *q++ = 0x5Bu; *q++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), pw4, 512u);

            typedef uint32_t (*MockVisFn)(uint32_t end, const int32_t* indices, const uintptr_t* entries, uint8_t* ctx, const uint8_t* mask);
            MockVisFn f_vis = (MockVisFn)(uintptr_t)fn;

            /* Build 32 MeshRenderer mock objects + entries + indices (including NULL pointer + negative lookahead slot) */
            uint8_t mr_buf[32][0x220];
            memset(mr_buf, 0, sizeof(mr_buf));
            uintptr_t entries[32 * 3];
            memset(entries, 0, sizeof(entries));
            int32_t indices[34];
            uint8_t masks[34];
            for (int i = 0; i < 32; ++i) {
                *(uint32_t*)(mr_buf[i] + 0x140u) = (uint32_t)(i + 10);
                entries[i * 3] = (i == 9 || i == 15) ? 0u : (uintptr_t)(mr_buf[i] + 0x50u);
                indices[i] = i;
                masks[i] = (uint8_t)(i & 7);
            }
            indices[12] = -1; /* tests js skip when k+8 or k+4 encounters negative index? Keep valid in loop, set negative only on idx >= 32! */
            indices[12] = 12;
            uint8_t ctx[0x40];
            memset(ctx, 0, sizeof(ctx));

            uint32_t ref32_nomask = f_vis(32u, indices, entries, ctx, NULL);
            uint32_t ref32_mask = f_vis(32u, indices, entries, ctx, masks);
            uint32_t ref6 = f_vis(6u, indices, entries, ctx, masks);
            uint32_t ref2 = f_vis(2u, indices, entries, ctx, masks);

            if (perfopt_unity_visnodes_prefetch_install((uintptr_t)pw4, 512u) != 1) {
                printf("UNITY_VISNODES_PREFETCH_TEST_FAIL: install failed\n");
                vis_pf_fails++;
            } else {
                uintptr_t cave_addr = 0; uint32_t cave_sz = 0;
                perfopt_unity_visnodes_prefetch_get_cave(&cave_addr, &cave_sz);
                if (cave_addr == 0 || cave_sz == 0 || perfopt_unity_visnodes_prefetch_get_site() != (uintptr_t)loop_site) {
                    vis_pf_fails++;
                }

                /* Disabled bypass parity */
                perfopt_unity_visnodes_prefetch_set_enabled(0);
                if (perfopt_unity_visnodes_prefetch_is_enabled() != 0
                    || f_vis(32u, indices, entries, ctx, NULL) != ref32_nomask
                    || f_vis(32u, indices, entries, ctx, masks) != ref32_mask)
                {
                    vis_pf_fails++;
                }

                /* Enabled parity (N=32, N=6, N=2) */
                perfopt_unity_visnodes_prefetch_set_enabled(1);
                if (perfopt_unity_visnodes_prefetch_is_enabled() != 1
                    || f_vis(32u, indices, entries, ctx, NULL) != ref32_nomask
                    || f_vis(32u, indices, entries, ctx, masks) != ref32_mask
                    || f_vis(6u, indices, entries, ctx, masks) != ref6
                    || f_vis(2u, indices, entries, ctx, masks) != ref2)
                {
                    printf("UNITY_VISNODES_PREFETCH_TEST_FAIL: parity mismatch\n");
                    vis_pf_fails++;
                }

                perfopt_unity_visnodes_prefetch_uninstall();
                if (perfopt_unity_visnodes_prefetch_is_installed() != 0 || memcmp(loop_site, kSite10, 10u) != 0) {
                    printf("UNITY_VISNODES_PREFETCH_TEST_FAIL: uninstall restore\n");
                    vis_pf_fails++;
                }
            }
            VirtualFree(pw4, 0, MEM_RELEASE);
        }
        printf("UNITY_VISNODES_PREFETCH_TEST_FAILS=%d\n", vis_pf_fails);
        wave4_fails += vis_pf_fails;
    }

    return (iter21_fails == 0 && iter22_fails == 0 && iter23_fails == 0 && iter24_fails == 0 && iter25_fails == 0 && wave3_fails == 0 && wave4_fails == 0) ? 0 : 1;
}
