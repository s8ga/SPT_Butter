#include "bench_common.h"
#include "perfopt_internal.h"

/* ============================================================================
 * Wave 5 Unit Tests:
 *   T1.1: FixedUpdate Epoch LocalArmsSync (AutoEpoch 200 FPS vs 50 FPS + PreShot)
 *   T1.2: Wall-Clock dt Invariance (48 FPS vs 160 FPS across AnimFilter/WOV/Audio)
 *   T2  : P_11 Dual-Frustum v2 Bit Flags & AngularAdaptive Subpixel Cadence
 *   T3  : Hardware Topology Auto-Calibration & Cover QPC Microsecond Budget
 *   T4  : Shadow-Verify Raycast Tolerance Auditor (mm Error + Bool Mismatch)
 * ============================================================================ */

static void build_test_frustum(
    float nx0, float nx1, float ny2, float ny3, float nz4, float nz5,
    float d0, float d1, float d2, float d3, float d4, float d5,
    float* out_nx, float* out_ny, float* out_nz, float* out_dist)
{
    out_nx[0] = nx0; out_ny[0] = 0.0f; out_nz[0] = 0.0f; out_dist[0] = d0;
    out_nx[1] = nx1; out_ny[1] = 0.0f; out_nz[1] = 0.0f; out_dist[1] = d1;
    out_nx[2] = 0.0f; out_ny[2] = ny2; out_nz[2] = 0.0f; out_dist[2] = d2;
    out_nx[3] = 0.0f; out_ny[3] = ny3; out_nz[3] = 0.0f; out_dist[3] = d3;
    out_nx[4] = 0.0f; out_ny[4] = 0.0f; out_nz[4] = nz4; out_dist[4] = d4;
    out_nx[5] = 0.0f; out_ny[5] = 0.0f; out_nz[5] = nz5; out_dist[5] = d5;
}

int perfopt_run_part5_wave5_adaptive(void) {
    int wave5_fails = 0;

    /* T1.1: FixedUpdate Epoch LocalArmsSync */
    {
        int t11_fails = 0;
        const uintptr_t lp_fake = 0x4000001000ULL;
        uint8_t* pcode = alloc_near_rwx((uintptr_t)&mock_audio_body);
        if (pcode == NULL) {
            t11_fails++;
        } else {
            memset(pcode, 0xCC, 512u);
            uint8_t* q = pcode;
            *q++ = 0x53u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x20u;
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0xCBu;
            for (int s = 0; s < 2; ++s) {
                *q++ = 0x33u; *q++ = 0xC9u; *q++ = 0xE8u;
                int32_t r = bench_rel32((uintptr_t)q, (uintptr_t)&mock_audio_body);
                memcpy(q, &r, 4u); q += 4u;
            }
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x20u; *q++ = 0x5Bu; *q++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), pcode, 128u);

            typedef void (*MockArmsFn)(uintptr_t player);
            MockArmsFn f_arms = (MockArmsFn)(uintptr_t)pcode;
            if (perfopt_arms_sync_elide_install((uintptr_t)pcode, 64u, (uintptr_t)&mock_audio_body) != 1) {
                printf("W5_EPOCH_TEST_FAIL: install\n");
                t11_fails++;
            } else {
                perfopt_trig_budget_hook_set_local_player(lp_fake);
                perfopt_arms_sync_elide_set_raid_active(1);
                perfopt_arms_sync_elide_set_elide_ai(0);
                perfopt_arms_sync_elide_set_local_stride(0);
                perfopt_arms_sync_elide_set_enabled(1);
                perfopt_bot_late_clear_bots();

                /* 200 FPS: FixedUpdate ticks 3 times over 12 frames -> 3 * 1 deduped call = 3 calls (87.5% elision) */
                g_mock_audio_calls = 0;
                for (uint32_t f = 1u; f <= 12u; ++f) {
                    if ((f - 1u) % 4u == 0u) perfopt_notify_fixed_update_step();
                    perfopt_bot_late_set_frame(f);
                    f_arms(lp_fake);
                }
                if (g_mock_audio_calls != 3) {
                    printf("W5_EPOCH_TEST_FAIL: 200 FPS expected 3 calls, got %d\n", g_mock_audio_calls);
                    t11_fails++;
                }

                /* 50 FPS: FixedUpdate ticks before every frame -> 6 * 1 deduped call = 6 calls */
                g_mock_audio_calls = 0;
                for (uint32_t f = 20u; f <= 25u; ++f) {
                    perfopt_notify_fixed_update_step();
                    perfopt_bot_late_set_frame(f);
                    f_arms(lp_fake);
                }
                if (g_mock_audio_calls != 6) {
                    printf("W5_EPOCH_TEST_FAIL: 50 FPS expected 6 calls, got %d\n", g_mock_audio_calls);
                    t11_fails++;
                }

                /* Unclipped local Arms sync elision + wall-clip immediate wakeup */
                perfopt_arms_sync_elide_set_elide_unclipped_local(1);
                perfopt_arms_sync_notify_local_overlap(0);
                g_mock_audio_calls = 0;
                perfopt_notify_fixed_update_step();
                perfopt_bot_late_set_frame(28u);
                f_arms(lp_fake);
                if (g_mock_audio_calls != 0) {
                    printf("W5_EPOCH_TEST_FAIL: unclipped local expected 0 calls, got %d\n", g_mock_audio_calls);
                    t11_fails++;
                }
                perfopt_arms_sync_notify_local_overlap(1);
                perfopt_notify_fixed_update_step();
                perfopt_bot_late_set_frame(29u);
                f_arms(lp_fake);
                if (g_mock_audio_calls != 1) {
                    printf("W5_EPOCH_TEST_FAIL: wall-clipped wake expected 1 call, got %d\n", g_mock_audio_calls);
                    t11_fails++;
                }
                perfopt_arms_sync_elide_set_elide_unclipped_local(0);
                perfopt_arms_sync_elide_set_raid_active(0);
                perfopt_arms_sync_elide_set_raid_active(1);

                /* PreShotSyncGuard manual notify on frame 30 elides frame 30 */
                g_mock_audio_calls = 0;
                perfopt_notify_fixed_update_step();
                perfopt_bot_late_set_frame(30u);
                perfopt_arms_sync_elide_notify_manual_sync(30u);
                f_arms(lp_fake);
                if (g_mock_audio_calls != 0) {
                    printf("W5_EPOCH_TEST_FAIL: manual pre-shot elide expected 0 calls, got %d\n", g_mock_audio_calls);
                    t11_fails++;
                }

                perfopt_arms_sync_elide_set_local_stride(4);
                perfopt_arms_sync_elide_uninstall();
                perfopt_trig_budget_hook_set_local_player(0u);
            }
            VirtualFree(pcode, 0, MEM_RELEASE);
        }
        printf("W5_EPOCH_TEST_FAILS=%d\n", t11_fails);
        wave5_fails += t11_fails;
    }

    /* T1.2: Wall-Clock dt Hz Invariance (48 FPS vs 160 FPS) */
    {
        int t12_fails = 0;
        const uintptr_t vis_ai_player = 0x5000001000ULL;
        const uintptr_t wov_fc = 0x5000002000ULL;
        uint8_t fake_player_obj[64];
        memset(fake_player_obj, 0, sizeof(fake_player_obj));
        uint8_t* p_fc = fake_player_obj;
        *(uintptr_t*)(p_fc + 0x20u) = vis_ai_player;

        uintptr_t vtbl_wov[64];
        memset(vtbl_wov, 0, sizeof(vtbl_wov));
        vtbl_wov[0x120u / 8u] = (uintptr_t)&mock_wov_method;
        uint8_t fc_obj[64];
        memset(fc_obj, 0, sizeof(fc_obj));
        *(uintptr_t*)fc_obj = (uintptr_t)vtbl_wov;
        *(uintptr_t*)(fc_obj + 0x20u) = vis_ai_player;

        uint8_t* p_wov = alloc_near_rwx((uintptr_t)&perfopt_wov_hook_install);
        uint8_t* p_aud = alloc_near_rwx((uintptr_t)&mock_audio_body);
        if (p_wov == NULL || p_aud == NULL) {
            t12_fails++;
        } else {
            /* Mock FirearmController.ManualLateUpdate calling vtable+0x120 */
            memset(p_wov, 0xCC, 512u);
            uint8_t* qw = p_wov + 0x90u;
            *qw++ = 0x53u; *qw++ = 0x48u; *qw++ = 0x83u; *qw++ = 0xECu; *qw++ = 0x20u;
            *qw++ = 0x48u; *qw++ = 0x8Bu; *qw++ = 0xD9u;
            static const uint8_t kWovCall22[22] = {
                0x48u, 0x8Bu, 0x13u,
                0x48u, 0x8Bu, 0xCBu,
                0x48u, 0x8Bu, 0x82u, 0x20u, 0x01u, 0x00u, 0x00u,
                0x48u, 0x8Bu, 0x92u, 0x28u, 0x01u, 0x00u, 0x00u,
                0xFFu, 0xD0u
            };
            memcpy(qw, kWovCall22, 22u); qw += 22u;
            *qw++ = 0x48u; *qw++ = 0x83u; *qw++ = 0xC4u; *qw++ = 0x20u; *qw++ = 0x5Bu; *qw++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), p_wov, 256u);

            /* Mock BetterSource.ManualUpdate 15B prologue */
            static const uint8_t kAudPro15[15] = {
                0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,
                0x48u, 0x89u, 0x4Cu, 0x24u, 0x08u,
                0x57u, 0x48u, 0x83u, 0xECu, 0x70u
            };
            memset(p_aud, 0xCC, 512u);
            uint8_t* qa = p_aud;
            memcpy(qa, kAudPro15, 15u); qa += 15u;
            *qa++ = 0x48u; *qa++ = 0x83u; *qa++ = 0xC4u; *qa++ = 0x70u; *qa++ = 0x5Fu;
            *qa++ = 0xFFu; *qa++ = 0x25u; *qa++ = 0x00u; *qa++ = 0x00u; *qa++ = 0x00u; *qa++ = 0x00u;
            uint64_t tgt_aud = (uint64_t)(uintptr_t)&mock_audio_body;
            memcpy(qa, &tgt_aud, 8u);
            FlushInstructionCache(GetCurrentProcess(), p_aud, 128u);

            typedef void (*WovFn)(uintptr_t fc);
            typedef void (*AudFn)(uintptr_t src);
            WovFn f_wov = (WovFn)(uintptr_t)(p_wov + 0x90u);
            AudFn f_aud = (AudFn)(uintptr_t)p_aud;
            (void)wov_fc;

            if (perfopt_wov_hook_install((uintptr_t)p_wov, 0x80u, 0xD0u, 0x20) != 1
                || perfopt_audio_hook_install((uintptr_t)p_aud, 0x10, 0x11, 0x12, 0x13) != 1)
            {
                t12_fails++;
            } else {
                uint8_t flags = (1u << 3) | (1u << 2); /* BOT_LATE_FLAG_AI | BOT_LATE_FLAG_DIST_GT_8M */
                perfopt_bot_late_sync_bots(1, &vis_ai_player, &flags);
                perfopt_wov_hook_set_stride_visible(1);
                perfopt_wov_hook_set_enabled(1);
                perfopt_audio_hook_set_enabled(1);
                perfopt_audio_hook_set_active_half_rate(1);

                uint8_t aud_src[0x20];
                memset(aud_src, 0, sizeof(aud_src));
                aud_src[0x10] = 1u; /* need_update = 1 */
                aud_src[0x13] = 1u; /* is_culled = 1 -> 20 Hz (50000 us) */

                /* 2.0 seconds @ 160 FPS (320 frames * 6250 us) */
                perfopt_driver_reset_clock();
                g_mock_wov_calls = 0;
                g_mock_audio_calls = 0;
                for (int32_t f = 1; f <= 320; ++f) {
                    perfopt_driver_begin_frame_ex(f, 6250u);
                    f_wov((uintptr_t)fc_obj);
                    f_aud((uintptr_t)aud_src);
                }
                int wov_160 = g_mock_wov_calls;
                int aud_160 = g_mock_audio_calls;

                /* 2.0 seconds @ 48 FPS (96 frames * 20833 us) */
                perfopt_driver_reset_clock();
                g_mock_wov_calls = 0;
                g_mock_audio_calls = 0;
                for (int32_t f = 1; f <= 96; ++f) {
                    perfopt_driver_begin_frame_ex(f, 20833u);
                    f_wov((uintptr_t)fc_obj);
                    f_aud((uintptr_t)aud_src);
                }
                int wov_48 = g_mock_wov_calls;
                int aud_48 = g_mock_audio_calls;

                /* Target is 20 Hz * 2.0s = 40 executions at BOTH 160 FPS and 48 FPS (allow +/- 2) */
                if (wov_160 < 38 || wov_160 > 42 || wov_48 < 38 || wov_48 > 42) {
                    printf("W5_WALL_HZ_FAIL: WOV expected ~40@2s (160fps=%d, 48fps=%d)\n", wov_160, wov_48);
                    t12_fails++;
                }
                if (aud_160 < 38 || aud_160 > 42 || aud_48 < 38 || aud_48 > 42) {
                    printf("W5_WALL_HZ_FAIL: Audio culled expected ~40@2s (160fps=%d, 48fps=%d)\n", aud_160, aud_48);
                    t12_fails++;
                }

                perfopt_driver_reset_clock();
                perfopt_audio_hook_uninstall();
                perfopt_wov_hook_uninstall();
                perfopt_bot_late_clear_bots();
            }
            if (p_wov) VirtualFree(p_wov, 0, MEM_RELEASE);
            if (p_aud) VirtualFree(p_aud, 0, MEM_RELEASE);
        }
        printf("W5_WALL_HZ_TEST_FAILS=%d\n", t12_fails);
        wave5_fails += t12_fails;
    }

    /* T2: P_11 Dual-Frustum v2 Bit Flags & AngularAdaptive 62.5 Hz Bone-Solver Cadence */
    {
        int t2_fails = 0;
        float mainNx[6], mainNy[6], mainNz[6], mainDist[6];
        float opticNx[6], opticNy[6], opticNz[6], opticDist[6];
        /* MainCamera: [-15, 15] x [-15, 15] x [1, 100] */
        build_test_frustum(1, -1, 1, -1, 1, -1, 15, 15, 15, 15, -1, 100, mainNx, mainNy, mainNz, mainDist);
        /* OpticCamera aiming off at +X=200m, Z=300m: [190, 210] x [-10, 10] x [250, 350] */
        build_test_frustum(1, -1, 1, -1, 1, -1, -190, 210, 10, 10, -250, 350, opticNx, opticNy, opticNz, opticDist);

        float* px = (float*)_aligned_malloc(16 * sizeof(float), 32);
        float* py = (float*)_aligned_malloc(16 * sizeof(float), 32);
        float* pz = (float*)_aligned_malloc(16 * sizeof(float), 32);
        float* pr = (float*)_aligned_malloc(16 * sizeof(float), 32);
        uint8_t* fl = (uint8_t*)_aligned_malloc(16, 32);
        uint8_t* tier = (uint8_t*)_aligned_malloc(16, 32);
        uint8_t* vmask = (uint8_t*)_aligned_malloc(16, 32);
        memset(px, 0, 16 * sizeof(float));
        memset(py, 0, 16 * sizeof(float));
        memset(pz, 0, 16 * sizeof(float));
        for (int i = 0; i < 16; ++i) { pr[i] = 1.0f; fl[i] = 0u; }

        /* 0: Main only (unscoped far visible 50m -> TierFull, VisInMain) */
        px[0] = 0.0f; pz[0] = 50.0f;
        /* 1: Optic only (300m target outside Main -> TierFull, VisInOptic!) */
        px[1] = 200.0f; pz[1] = 300.0f;
        /* 2: Outside both (far behind -> TierOffFrustumFar, VisNone) */
        px[2] = 0.0f; pz[2] = -80.0f;
        /* 3: Both Main + Optic (if optic overlaps main -> overlap test with close-in point in second call or keep distinct) */
        px[3] = 5.0f; pz[3] = 20.0f;

        perfopt_classify_bots_dual_v2_avx2(
            10, px, py, pz, pr, fl,
            0.0f, 0.0f, 0.0f,
            mainNx, mainNy, mainNz, mainDist,
            1, opticNx, opticNy, opticNz, opticDist,
            15.0f * 15.0f, 29.0f * 29.0f,
            tier, vmask);

        if (tier[0] != PERFOPT_TIER_FULL || vmask[0] != PERFOPT_VIS_IN_MAIN) {
            printf("W5_V2_FRUSTUM_FAIL: bot0 tier=%u vm=0x%X\n", tier[0], vmask[0]);
            t2_fails++;
        }
        if (tier[1] != PERFOPT_TIER_FULL || vmask[1] != PERFOPT_VIS_IN_OPTIC) {
            printf("W5_V2_FRUSTUM_FAIL: bot1 optic 300m tier=%u vm=0x%X\n", tier[1], vmask[1]);
            t2_fails++;
        }
        if (tier[2] != PERFOPT_TIER_OFFFRUSTUM_FAR || vmask[2] != PERFOPT_VIS_NONE) {
            printf("W5_V2_FRUSTUM_FAIL: bot2 outside tier=%u vm=0x%X\n", tier[2], vmask[2]);
            t2_fails++;
        }
        if (tier[3] != PERFOPT_TIER_FULL || vmask[3] != PERFOPT_VIS_IN_MAIN) {
            printf("W5_V2_FRUSTUM_FAIL: bot3 near main tier=%u vm=0x%X\n", tier[3], vmask[3]);
            t2_fails++;
        }

        _aligned_free(px); _aligned_free(py); _aligned_free(pz); _aligned_free(pr);
        _aligned_free(fl); _aligned_free(tier); _aligned_free(vmask);

        /* Verify BOT_LATE_FLAG_SUBPIXEL_FAR_VIS vs BOT_LATE_FLAG_IN_OPTIC on IkBatch, FBBIK, ArmsLate & VisualPass */
        uint8_t* p_ik = alloc_near_rwx((uintptr_t)&perfopt_ik_batch_hook_install);
        uint8_t* p_fbbik = alloc_near_rwx((uintptr_t)&perfopt_fbbik_hook_install);
        uint8_t* p_arms = alloc_near_rwx((uintptr_t)&perfopt_arms_late_hook_install);
        uint8_t* p_vp = alloc_near_rwx((uintptr_t)&perfopt_vpass_hook_install);
        if (p_ik == NULL || p_fbbik == NULL || p_arms == NULL || p_vp == NULL) {
            t2_fails++;
        } else {
            const uintptr_t ik_cb_addr = (uintptr_t)&mock_ik_cb;
            const uintptr_t arms_cb_addr = (uintptr_t)&mock_trig_cb;
            const uintptr_t vp_cb_addr = (uintptr_t)&mock_vpass_cb;

            memset(p_ik, 0xCC, 256u);
            uint8_t* qi = p_ik;
            *qi++ = 0x40u; *qi++ = 0x53u; *qi++ = 0x48u; *qi++ = 0x83u; *qi++ = 0xECu; *qi++ = 0x30u;
            *qi++ = 0x48u; *qi++ = 0x8Bu; *qi++ = 0xD9u;
            *qi++ = 0x48u; *qi++ = 0xB8u; memcpy(qi, &ik_cb_addr, 8u); qi += 8u;
            *qi++ = 0xFFu; *qi++ = 0xD0u;
            *qi++ = 0x48u; *qi++ = 0x83u; *qi++ = 0xC4u; *qi++ = 0x30u; *qi++ = 0x5Bu; *qi++ = 0xC3u;

            memset(p_fbbik, 0xCC, 256u);
            uint8_t* qf = p_fbbik;
            *qf++ = 0x48u; *qf++ = 0x89u; *qf++ = 0x5Cu; *qf++ = 0x24u; *qf++ = 0x10u; /* mov [rsp+0x10], rbx */
            *qf++ = 0x57u;                                                            /* push rdi */
            *qf++ = 0x48u; *qf++ = 0x81u; *qf++ = 0xECu;
            uint32_t sub_c0 = 0xC0u; memcpy(qf, &sub_c0, 4u); qf += 4u;                /* sub rsp, 0xC0 */
            *qf++ = 0x48u; *qf++ = 0x8Bu; *qf++ = 0xD9u;                              /* mov rbx, rcx */
            *qf++ = 0x48u; *qf++ = 0xB8u; memcpy(qf, &ik_cb_addr, 8u); qf += 8u;
            *qf++ = 0xFFu; *qf++ = 0xD0u;                                             /* call rax */
            *qf++ = 0x48u; *qf++ = 0x8Bu; *qf++ = 0x9Cu; *qf++ = 0x24u;
            uint32_t rbx_off = 0xD8u; memcpy(qf, &rbx_off, 4u); qf += 4u;             /* mov rbx, [rsp+0xD8] */
            *qf++ = 0x48u; *qf++ = 0x81u; *qf++ = 0xC4u; memcpy(qf, &sub_c0, 4u); qf += 4u;
            *qf++ = 0x5Fu; *qf++ = 0xC3u;

            memset(p_arms, 0xCC, 256u);
            uint8_t* qa = p_arms;
            *qa++ = 0x48u; *qa++ = 0x89u; *qa++ = 0x5Cu; *qa++ = 0x24u; *qa++ = 0x08u;
            *qa++ = 0x57u; *qa++ = 0x48u; *qa++ = 0x83u; *qa++ = 0xECu; *qa++ = 0x30u;
            *qa++ = 0x48u; *qa++ = 0x8Bu; *qa++ = 0xD9u;
            *qa++ = 0x48u; *qa++ = 0xB8u; memcpy(qa, &arms_cb_addr, 8u); qa += 8u;
            *qa++ = 0xFFu; *qa++ = 0xD0u;
            *qa++ = 0x48u; *qa++ = 0x8Bu; *qa++ = 0x5Cu; *qa++ = 0x24u; *qa++ = 0x40u;
            *qa++ = 0x48u; *qa++ = 0x83u; *qa++ = 0xC4u; *qa++ = 0x30u; *qa++ = 0x5Fu; *qa++ = 0xC3u;

            memset(p_vp, 0xCC, 256u);
            uint8_t* qv = p_vp;
            *qv++ = 0x40u; *qv++ = 0x55u;                                             /* push rbp */
            *qv++ = 0x57u;                                                            /* push rdi */
            *qv++ = 0x48u; *qv++ = 0x8Du; *qv++ = 0xACu; *qv++ = 0x24u;
            int32_t lea_d = -0x88; memcpy(qv, &lea_d, 4u); qv += 4u;                  /* lea rbp, [rsp-0x88] */
            *qv++ = 0x48u; *qv++ = 0x81u; *qv++ = 0xECu;
            uint32_t sub_d = 0x188u; memcpy(qv, &sub_d, 4u); qv += 4u;                /* sub rsp, 0x188 */
            *qv++ = 0x48u; *qv++ = 0x8Bu; *qv++ = 0xF9u;                              /* mov rdi, rcx */
            *qv++ = 0x48u; *qv++ = 0xB8u; memcpy(qv, &vp_cb_addr, 8u); qv += 8u;
            *qv++ = 0xFFu; *qv++ = 0xD0u;                                             /* call rax */
            *qv++ = 0x48u; *qv++ = 0x81u; *qv++ = 0xC4u; memcpy(qv, &sub_d, 4u); qv += 4u;
            *qv++ = 0x5Fu;                                                            /* pop rdi */
            *qv++ = 0x5Du;                                                            /* pop rbp */
            *qv++ = 0xC3u;                                                            /* ret */

            FlushInstructionCache(GetCurrentProcess(), p_ik, 128u);
            FlushInstructionCache(GetCurrentProcess(), p_fbbik, 128u);
            FlushInstructionCache(GetCurrentProcess(), p_arms, 128u);
            FlushInstructionCache(GetCurrentProcess(), p_vp, 128u);

            typedef void (*FbbikFn)(uintptr_t p, float dt);
            typedef void (*VpFn)(uintptr_t p);
            FbbikFn f_ik = (FbbikFn)(uintptr_t)p_ik;
            FbbikFn f_fb = (FbbikFn)(uintptr_t)p_fbbik;
            FbbikFn f_ar = (FbbikFn)(uintptr_t)p_arms;
            VpFn f_vp = (VpFn)(uintptr_t)p_vp;

            if (perfopt_ik_batch_hook_install((uintptr_t)p_ik) != 1
                || perfopt_fbbik_hook_install((uintptr_t)p_fbbik) != 1
                || perfopt_arms_late_hook_install((uintptr_t)p_arms) != 1
                || perfopt_vpass_hook_install((uintptr_t)p_vp) != 1)
            {
                t2_fails++;
            } else {
                const uintptr_t players[2] = { 0x6000001000ULL, 0x6000002000ULL };
                const uint8_t bflags[2] = {
                    (uint8_t)((1u << 3) | (1u << 7)),             /* SUBPIXEL_FAR_VIS */
                    (uint8_t)((1u << 3) | (1u << 6) | (1u << 7))  /* IN_OPTIC overrides SUBPIXEL */
                };
                perfopt_bot_late_sync_bots(2, players, bflags);
                perfopt_bot_late_set_visible_period_us(0u);
                perfopt_ik_batch_hook_set_enabled(1);
                perfopt_fbbik_hook_set_enabled(1);
                perfopt_arms_late_hook_set_enabled(1);
                perfopt_vpass_hook_set_enabled(1);
                perfopt_driver_reset_clock();

                int sub_ik = 0, sub_fb = 0, sub_ar = 0, sub_vp = 0;
                int opt_ik = 0, opt_fb = 0, opt_ar = 0, opt_vp = 0;
                for (int32_t f = 1; f <= 160; ++f) {
                    perfopt_driver_begin_frame_ex(f, 6250u); /* 1.0 sec @ 160 FPS */
                    perfopt_bot_late_set_frame((uint32_t)f);
                    g_mock_ik_calls = 0; f_ik(players[0], 0.00625f); sub_ik += g_mock_ik_calls;
                    g_mock_ik_calls = 0; f_fb(players[0], 0.00625f); sub_fb += g_mock_ik_calls;
                    g_mock_trig_calls = 0; f_ar(players[0], 0.00625f); sub_ar += g_mock_trig_calls;
                    g_mock_vpass_calls = 0; f_vp(players[0]); sub_vp += g_mock_vpass_calls;
                    g_mock_ik_calls = 0; f_ik(players[1], 0.00625f); opt_ik += g_mock_ik_calls;
                    g_mock_ik_calls = 0; f_fb(players[1], 0.00625f); opt_fb += g_mock_ik_calls;
                    g_mock_trig_calls = 0; f_ar(players[1], 0.00625f); opt_ar += g_mock_trig_calls;
                    g_mock_vpass_calls = 0; f_vp(players[1]); opt_vp += g_mock_vpass_calls;
                }
                /* In Fidelity (visible_period == 0): IkBatch, FBBIK, ArmsLate, and VisualPass all stay 100% (160/160) */
                /* In-Optic bot: all four stay 100% (160/160) */
                if (sub_ik != 160 || sub_fb != 160 || sub_ar != 160 || sub_vp != 160
                    || opt_ik != 160 || opt_fb != 160 || opt_ar != 160 || opt_vp != 160)
                {
                    printf("W5_ANGULAR_ADAPTIVE_FAIL: sub(ik=%d fb=%d ar=%d vp=%d) opt(ik=%d fb=%d ar=%d vp=%d)\n",
                           sub_ik, sub_fb, sub_ar, sub_vp, opt_ik, opt_fb, opt_ar, opt_vp);
                    t2_fails++;
                }

                perfopt_driver_reset_clock();
                perfopt_ik_batch_hook_uninstall();
                perfopt_fbbik_hook_uninstall();
                perfopt_arms_late_hook_uninstall();
                perfopt_vpass_hook_uninstall();
                perfopt_bot_late_clear_bots();
            }
            if (p_ik) VirtualFree(p_ik, 0, MEM_RELEASE);
            if (p_fbbik) VirtualFree(p_fbbik, 0, MEM_RELEASE);
            if (p_arms) VirtualFree(p_arms, 0, MEM_RELEASE);
            if (p_vp) VirtualFree(p_vp, 0, MEM_RELEASE);
        }
        printf("W5_PIXEL_ADAPTIVE_TEST_FAILS=%d\n", t2_fails);
        wave5_fails += t2_fails;
    }

    /* T3: Hardware Topology Auto-Calibration & Cover Budget */
    {
        int t3_fails = 0;
        int32_t pf = -1, sp = -1;
        perfopt_auto_calibrate_topology(30u, 19, 20, &pf, &sp);
        if (pf != 1 || sp != 20) t3_fails++;
        perfopt_auto_calibrate_topology(96u, 15, 16, &pf, &sp);
        if (pf != 0 || sp != 20) t3_fails++;
        perfopt_auto_calibrate_topology(32u, 31, 32, &pf, &sp);
        if (pf != 1 || sp != 20) t3_fails++;
        perfopt_auto_calibrate_topology(30u, 19, 8, &pf, &sp);
        if (pf != 1 || sp != 10) t3_fails++;

        perfopt_cover_hook_set_budget_us(250);
        if (perfopt_cover_hook_get_budget_us() != 250) t3_fails++;
        printf("W5_CALIBRATION_TEST_FAILS=%d\n", t3_fails);
        wave5_fails += t3_fails;
    }

    /* T4: Shadow-Verify Tolerance Auditor */
    {
        int t4_fails = 0;
        uint8_t* p_ray = alloc_near_rwx((uintptr_t)&mock_physics_bot_raycast);
        if (p_ray == NULL) {
            t4_fails++;
        } else {
            memset(p_ray, 0xCC, 512u);
            uint8_t* qr = p_ray;
            *qr++ = 0x57u;                                                            /* push rdi */
            *qr++ = 0x48u; *qr++ = 0x83u; *qr++ = 0xECu; *qr++ = 0x30u;               /* sub rsp, 0x30 */
            *qr++ = 0x48u; *qr++ = 0x8Bu; *qr++ = 0xF9u;                              /* mov rdi, rcx (this) */
            *qr++ = 0x48u; *qr++ = 0x8Bu; *qr++ = 0xCAu;                              /* mov rcx, rdx (ray) */
            *qr++ = 0x49u; *qr++ = 0x8Bu; *qr++ = 0xD0u;                              /* mov rdx, r8  (hit) */
            *qr++ = 0xB8u; uint32_t f20 = 0x3E4CCCCDu; memcpy(qr, &f20, 4u); qr += 4u;
            *qr++ = 0x66u; *qr++ = 0x0Fu; *qr++ = 0x6Eu; *qr++ = 0xD0u;               /* movd xmm2, eax */
            *qr++ = 0x41u; *qr++ = 0xB9u; int32_t lm = 0x22446688; memcpy(qr, &lm, 4u); qr += 4u; /* mov r9d, mask */
            *qr++ = 0x48u; *qr++ = 0xB8u; uint64_t mi = 0xAAAABBBBCCCC1111ULL; memcpy(qr, &mi, 8u); qr += 8u;
            *qr++ = 0x48u; *qr++ = 0x89u; *qr++ = 0x44u; *qr++ = 0x24u; *qr++ = 0x20u; /* mov [rsp+0x20], rax */

            uint8_t* qcall = qr;
            uint32_t call_off = (uint32_t)(qcall - p_ray);
            *qr++ = 0xE8u;
            int32_t rel_ray = bench_rel32((uintptr_t)qr, (uintptr_t)&mock_physics_bot_raycast);
            memcpy(qr, &rel_ray, 4u); qr += 4u;
            *qr++ = 0x84u; *qr++ = 0xC0u;                                             /* test al, al */
            *qr++ = 0x48u; *qr++ = 0x83u; *qr++ = 0xC4u; *qr++ = 0x30u;
            *qr++ = 0x5Fu; *qr++ = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), p_ray, 512u);

            typedef uint8_t (*MockCastFn)(uintptr_t self, const float* ray, float* hit);
            MockCastFn f_cast = (MockCastFn)(uintptr_t)p_ray;
            uint8_t bot_mover[32];
            memset(bot_mover, 0, sizeof(bot_mover));

            perfopt_bot_ray_cache_reset();
            if (perfopt_bot_ray_hook_install((uintptr_t)p_ray, call_off - 4u, call_off + 6u, (uintptr_t)&mock_physics_bot_raycast) != 1) {
                printf("W5_SHADOW_TEST_FAIL: install\n");
                t4_fails++;
            } else {
                float ray[6] = { 10.0f, 10.10f, 10.0f, 0.0f, -1.0f, 0.0f };
                float hit[12];
                g_mock_bot_ray_ret = 1u;
                g_mock_bot_ground_y = 10.0f;
                g_mock_bot_normal_x = 0.0f; g_mock_bot_normal_y = 1.0f; g_mock_bot_normal_z = 0.0f;

                perfopt_shadow_verify_reset();
                perfopt_shadow_verify_set_rate(1.0f);
                perfopt_bot_ray_hook_set_params(24, 0.60f);
                perfopt_bot_ray_hook_set_enabled(1);
                perfopt_bot_ray_set_frame(10);

                f_cast((uintptr_t)bot_mover, ray, hit); /* miss -> populate cache */
                g_mock_bot_ground_y = 10.014f; /* 14 mm shift */
                ray[0] = 10.10f;
                perfopt_bot_ray_set_frame(11);
                f_cast((uintptr_t)bot_mover, ray, hit); /* cache hit + shadow sample (~14 mm) */

                g_mock_bot_ray_ret = 0u; /* boolean mismatch */
                ray[0] = 10.15f;
                perfopt_bot_ray_set_frame(12);
                f_cast((uintptr_t)bot_mover, ray, hit);

                uint64_t samples = 0, mm = 0;
                float max_mm = 0.0f, p99_mm = 0.0f;
                perfopt_shadow_verify_get_stats(&samples, &mm, &max_mm, &p99_mm);
                if (samples != 2u || mm != 1u || fabsf(max_mm - 14.0f) > 0.5f || p99_mm < 12.0f) {
                    printf("W5_SHADOW_TEST_FAIL: s=%llu mm=%llu max=%.2f p99=%.2f\n",
                           (unsigned long long)samples, (unsigned long long)mm, max_mm, p99_mm);
                    t4_fails++;
                }

                /* When disabled (0.0f), zero additional samples collected */
                perfopt_shadow_verify_set_rate(0.0f);
                perfopt_shadow_verify_reset();
                g_mock_bot_ray_ret = 1u;
                perfopt_bot_ray_set_frame(13);
                f_cast((uintptr_t)bot_mover, ray, hit);
                perfopt_shadow_verify_get_stats(&samples, &mm, &max_mm, &p99_mm);
                if (samples != 0u) {
                    printf("W5_SHADOW_TEST_FAIL: rate=0 recorded %llu samples\n", (unsigned long long)samples);
                    t4_fails++;
                }

                perfopt_bot_ray_hook_uninstall();
                perfopt_bot_ray_cache_reset();
                g_mock_bot_ground_y = 0.0f;
                g_mock_bot_normal_x = 0.0f; g_mock_bot_normal_y = 1.0f; g_mock_bot_normal_z = 0.0f;
                g_mock_bot_ray_ret = 1u;
            }
            VirtualFree(p_ray, 0, MEM_RELEASE);
        }
        printf("W5_SHADOW_TEST_FAILS=%d\n", t4_fails);
        wave5_fails += t4_fails;
    }

    /* T5 (Wave 6 / v0.30.0): Balanced60Hz TIER_VISIBLE_CAPPED Lockstep Cadence, acc_dt Conservation & 0-Frame Promotion */
    {
        int w6_fails = 0;
        uint8_t* pw = alloc_near_rwx((uintptr_t)&mock_pg_schedule_parallel_for);
        uint8_t* ph = alloc_near_rwx((uintptr_t)&mock_vpass_cb);
        if (pw == NULL || ph == NULL) {
            w6_fails++;
        } else {
            memset(pw, 0xCC, 1024u);
            memset(ph, 0xCC, 1024u);

            /* Build mock PlayableGraph::EvaluateAndWait caller at pw+0 */
            uint8_t* fn_pg = pw;
            uint8_t* p = fn_pg;
            *p++ = 0x53u; *p++ = 0x55u; *p++ = 0x57u; *p++ = 0x41u; *p++ = 0x54u;
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xECu; *p++ = 0x58u;
            *p++ = 0x48u; *p++ = 0x89u; *p++ = 0xCFu;
            *p++ = 0x49u; *p++ = 0x89u; *p++ = 0xD4u;
            *p++ = 0x31u; *p++ = 0xEDu;
            *p++ = 0x49u; *p++ = 0x8Du; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x05u;
            *p++ = 0x48u; *p++ = 0xC1u; *p++ = 0xE0u; *p++ = 0x05u;
            *p++ = 0x4Cu; *p++ = 0x8Bu; *p++ = 0x0Cu; *p++ = 0x38u;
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
            *p++ = 0xE8u;
            int32_t rel_pg = bench_rel32((uintptr_t)p, (uintptr_t)&mock_pg_schedule_parallel_for);
            memcpy(p, &rel_pg, 4u); p += 4u;
            *p++ = 0x48u; *p++ = 0x39u; *p++ = 0x6Cu; *p++ = 0x24u; *p++ = 0x40u;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x44u; *p++ = 0x24u; *p++ = 0x40u;
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xC4u; *p++ = 0x58u;
            *p++ = 0x41u; *p++ = 0x5Cu; *p++ = 0x5Fu; *p++ = 0x5Du; *p++ = 0x5Bu; *p++ = 0xC3u;

            /* Build mock CollectActiveAnimators at pw+512 */
            uint8_t* fn_ac = pw + 512u;
            uint8_t* q = fn_ac;
            *q++ = 0x53u; *q++ = 0x56u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x48u;
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0xCBu;
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0xD0u;
            static const uint8_t kAcBlk1[10] = { 0x89u,0x44u,0x24u,0x30u, 0x48u,0x8Bu,0xF0u, 0x48u,0x85u,0xC0u };
            memcpy(q, kAcBlk1, 10u); q += 10u;
            *q++ = 0x0Fu; *q++ = 0x84u;
            uint8_t* je_disp = q; q += 4u;
            static const uint8_t kAcCall12[12] = {
                0x48u,0x8Bu,0x13u, 0x48u,0x8Bu,0xCBu, 0xFFu,0x92u,0xD8u,0x00u,0x00u,0x00u
            };
            memcpy(q, kAcCall12, 12u); q += 12u;
            *q++ = 0x84u; *q++ = 0xC0u;
            *q++ = 0x75u; *q++ = 0x0Du;
            *q++ = 0x31u; *q++ = 0xC0u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x48u; *q++ = 0x5Eu; *q++ = 0x5Bu; *q++ = 0xC3u;
            for (int z = 0; z < 4; ++z) *q++ = 0x90u;
            *q++ = 0xB8u; *q++ = 0x01u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x48u; *q++ = 0x5Eu; *q++ = 0x5Bu; *q++ = 0xC3u;
            uint8_t* ac_skip_dst = q;
            *q++ = 0xB8u; *q++ = 0x02u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x48u; *q++ = 0x5Eu; *q++ = 0x5Bu; *q++ = 0xC3u;
            int32_t je_rel = bench_rel32((uintptr_t)je_disp, (uintptr_t)ac_skip_dst);
            memcpy(je_disp, &je_rel, 4u);

            /* Build mock VisualPass(18B), EnqueueIK(6B), FBBIK(13B), ArmsLate(10B) on ph */
            uint8_t* vp_fn = ph;
            q = vp_fn;
            *q++ = 0x40u; *q++ = 0x55u; *q++ = 0x57u;
            *q++ = 0x48u; *q++ = 0x8Du; *q++ = 0xACu; *q++ = 0x24u;
            int32_t lea_d = -0x88; memcpy(q, &lea_d, 4); q += 4;
            *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xECu;
            uint32_t sub_d = 0x188u; memcpy(q, &sub_d, 4); q += 4;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xF9u;
            *q++ = 0x48u; *q++ = 0xB8u;
            uintptr_t vp_cb = (uintptr_t)&mock_vpass_cb; memcpy(q, &vp_cb, 8); q += 8;
            *q++ = 0xFFu; *q++ = 0xD0u;
            *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xC4u; memcpy(q, &sub_d, 4); q += 4;
            *q++ = 0x5Fu; *q++ = 0x5Du; *q++ = 0xC3u;

            uint8_t* ik_fn = ph + 256u;
            q = ik_fn;
            *q++ = 0x40u; *q++ = 0x53u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x30u;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;
            *q++ = 0x48u; *q++ = 0xB8u;
            uintptr_t ik_cb = (uintptr_t)&mock_ik_cb; memcpy(q, &ik_cb, 8); q += 8;
            *q++ = 0xFFu; *q++ = 0xD0u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u; *q++ = 0x5Bu; *q++ = 0xC3u;

            uint8_t* fb_fn = ph + 512u;
            q = fb_fn;
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x10u; *q++ = 0x57u;
            *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xECu;
            uint32_t sub_c0 = 0xC0u; memcpy(q, &sub_c0, 4); q += 4;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;
            *q++ = 0x48u; *q++ = 0xB8u; memcpy(q, &ik_cb, 8); q += 8;
            *q++ = 0xFFu; *q++ = 0xD0u;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x9Cu; *q++ = 0x24u;
            uint32_t rbx_off = 0xD8u; memcpy(q, &rbx_off, 4); q += 4;
            *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xC4u; memcpy(q, &sub_c0, 4); q += 4;
            *q++ = 0x5Fu; *q++ = 0xC3u;

            uint8_t* arms_fn = ph + 768u;
            q = arms_fn;
            *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x08u;
            *q++ = 0x57u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x30u;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;
            *q++ = 0x48u; *q++ = 0xB8u;
            uintptr_t arms_cb = (uintptr_t)&mock_trig_cb; memcpy(q, &arms_cb, 8); q += 8;
            *q++ = 0xFFu; *q++ = 0xD0u;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x40u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u; *q++ = 0x5Fu; *q++ = 0xC3u;

            FlushInstructionCache(GetCurrentProcess(), pw, 1024u);
            FlushInstructionCache(GetCurrentProcess(), ph, 1024u);

            if (perfopt_unity_anim_filter_install((uintptr_t)pw, 1024u) != 1
                || perfopt_vpass_hook_install((uintptr_t)vp_fn) != 1
                || perfopt_ik_batch_hook_install((uintptr_t)ik_fn) != 1
                || perfopt_fbbik_hook_install((uintptr_t)fb_fn) != 1
                || perfopt_arms_late_hook_install((uintptr_t)arms_fn) != 1)
            {
                printf("W6_VIS_CAP_TEST_FAIL: install\n");
                w6_fails++;
            } else {
                typedef uint64_t (*PgFn)(uint8_t*, int);
                typedef int32_t (*AcFn)(uintptr_t, uintptr_t);
                typedef void (*VpFn)(uintptr_t);
                typedef void (*IkFn)(uintptr_t, float);
                PgFn f_pg = (PgFn)(uintptr_t)fn_pg;
                AcFn f_ac = (AcFn)(uintptr_t)fn_ac;
                VpFn f_vp = (VpFn)(uintptr_t)vp_fn;
                IkFn f_ik = (IkFn)(uintptr_t)ik_fn;
                IkFn f_fb = (IkFn)(uintptr_t)fb_fn;
                IkFn f_arms = (IkFn)(uintptr_t)arms_fn;

                uint8_t animA[0x680], animB[0x680], animBa[0x680];
                memset(animA, 0, sizeof(animA));
                memset(animB, 0, sizeof(animB));
                memset(animBa, 0, sizeof(animBa));
                animA[0x1A1u] = 1u;  /* Hardware m_Visible = 1 */
                animB[0x1A1u] = 1u;  /* Hardware m_Visible = 1 */
                animBa[0x1A1u] = 1u;

                uintptr_t vtbl_ac[32]; memset(vtbl_ac, 0, sizeof(vtbl_ac));
                vtbl_ac[0xD8u / 8u] = (uintptr_t)&mock_ac_is_visible;
                *(uintptr_t*)animA = (uintptr_t)vtbl_ac;
                *(uintptr_t*)animB = (uintptr_t)vtbl_ac;
                *(uintptr_t*)animBa = (uintptr_t)vtbl_ac;

                uint8_t gA[0x40], gB[0x40], gBa[0x40];
                memset(gA, 0, sizeof(gA)); memset(gB, 0, sizeof(gB)); memset(gBa, 0, sizeof(gBa));
                uint8_t heA[0x40], heB[0x40], heBa[0x40];
                memset(heA, 0, sizeof(heA)); memset(heB, 0, sizeof(heB)); memset(heBa, 0, sizeof(heBa));
                *(uintptr_t*)(animA + 0x638u) = (uintptr_t)heA;   *(uint32_t*)(animA + 0x640u) = 0x11u;
                *(uint32_t*)(heA + 0x20u) = 0x10u;                *(uintptr_t*)(heA + 0x28u) = (uintptr_t)gA;
                *(uintptr_t*)(animB + 0x638u) = (uintptr_t)heB;   *(uint32_t*)(animB + 0x640u) = 0x21u;
                *(uint32_t*)(heB + 0x20u) = 0x20u;                *(uintptr_t*)(heB + 0x28u) = (uintptr_t)gB;
                *(uintptr_t*)(animBa + 0x638u) = (uintptr_t)heBa; *(uint32_t*)(animBa + 0x640u) = 0x31u;
                *(uint32_t*)(heBa + 0x20u) = 0x30u;               *(uintptr_t*)(heBa + 0x28u) = (uintptr_t)gBa;

                memset(g_mock_pg_watch_graphs, 0, sizeof(g_mock_pg_watch_graphs));
                g_mock_pg_watch_graphs[0] = (uintptr_t)gA;
                g_mock_pg_watch_graphs[1] = (uintptr_t)gB;
                g_mock_pg_watch_graphs[2] = (uintptr_t)gBa;

                uint8_t pg_entries[3 * 0x50u];
                uintptr_t g_ptrs[3] = { (uintptr_t)gA, (uintptr_t)gB, (uintptr_t)gBa };
                const float dt_sec = 0.005556f;
                uint8_t mgr[0x200]; memset(mgr, 0, sizeof(mgr));
                *(uintptr_t*)(mgr + 0x90u) = (uintptr_t)pg_entries;
                *(uint64_t*)(mgr + 0xA0u) = 3u;

                const uintptr_t pA = 0x5000001000ULL;
                const uintptr_t pB = 0x5000002000ULL;
                uintptr_t p_arr[2] = { pA, pB };
                uint8_t late_fl[2] = {
                    (uint8_t)(BOT_LATE_FLAG_AI | BOT_LATE_FLAG_IN_OPTIC),
                    (uint8_t)(BOT_LATE_FLAG_AI | BOT_LATE_FLAG_DIST_GT_8M | BOT_LATE_FLAG_SUBPIXEL_FAR_VIS)
                };
                uintptr_t b_arr[2] = { (uintptr_t)animA, (uintptr_t)animB };
                uintptr_t a_arr[2] = { 0u, (uintptr_t)animBa };
                uintptr_t pk_arr[2] = { pA, pB };
                uint8_t t_arr[2] = { PERFOPT_TIER_FULL, PERFOPT_TIER_VISIBLE_CAPPED };
                uint8_t k_arr[2] = { 0u, 1u };

                perfopt_driver_reset_clock();
                perfopt_unity_anim_filter_set_enabled(1);
                perfopt_unity_anim_filter_set_raid_active(1);
                perfopt_unity_anim_filter_set_filter_ai_arms(1);
                perfopt_unity_anim_filter_set_visible_period_us(16667u);
                perfopt_bot_late_set_visible_period_us(16667u);
                perfopt_vpass_hook_set_enabled(1);
                perfopt_ik_batch_hook_set_enabled(1);
                perfopt_fbbik_hook_set_enabled(1);
                perfopt_arms_late_hook_set_enabled(1);

                perfopt_bot_late_sync_bots(2, p_arr, late_fl);
                perfopt_unity_anim_filter_sync_bots_ex(2, b_arr, a_arr, NULL, NULL, pk_arr, t_arr, k_arr);

                int a_runs = 0, b_runs = 0, lockstep_err = 0;
                float dt_sum_A = 0.0f, dt_sum_B = 0.0f;
                for (int32_t f = 1; f <= 360; ++f) {
                    memset(pg_entries, 0, sizeof(pg_entries));
                    for (int gi = 0; gi < 3; ++gi) {
                        *(float*)(pg_entries + gi * 0x50u + 0x08u) = dt_sec;
                        *(uintptr_t*)(pg_entries + gi * 0x50u + 0x48u) = g_ptrs[gi];
                    }
                    for (int gi = 0; gi < 8; ++gi) g_mock_pg_last_dt_by_graph[gi] = -1.0f;
                    perfopt_driver_begin_frame_ex(f, 5556u);
                    perfopt_bot_late_set_frame((uint32_t)f);
                    perfopt_unity_anim_filter_set_frame((uint32_t)f);

                    f_pg(mgr, 0);
                    int pgA = (g_mock_pg_last_dt_by_graph[0] >= 0.0f);
                    int pgB = (g_mock_pg_last_dt_by_graph[1] >= 0.0f);
                    int pgBa = (g_mock_pg_last_dt_by_graph[2] >= 0.0f);
                    if (pgA) dt_sum_A += g_mock_pg_last_dt_by_graph[0];
                    if (pgB) dt_sum_B += g_mock_pg_last_dt_by_graph[1];

                    int acA = (f_ac((uintptr_t)animA, 1u) == 1);
                    int acB = (f_ac((uintptr_t)animB, 1u) == 1);
                    int acBa = (f_ac((uintptr_t)animBa, 1u) == 1);

                    g_mock_vpass_calls = 0; f_vp(pA); int vpA = g_mock_vpass_calls;
                    g_mock_vpass_calls = 0; f_vp(pB); int vpB = g_mock_vpass_calls;
                    g_mock_ik_calls = 0; f_ik(pA, 50.0f); int ikA = g_mock_ik_calls;
                    g_mock_ik_calls = 0; f_ik(pB, 50.0f); int ikB = g_mock_ik_calls;
                    g_mock_ik_calls = 0; f_fb(pA, 50.0f); int fbA = g_mock_ik_calls;
                    g_mock_ik_calls = 0; f_fb(pB, 50.0f); int fbB = g_mock_ik_calls;
                    g_mock_trig_calls = 0; f_arms(pA, dt_sec); int armsA = g_mock_trig_calls;
                    g_mock_trig_calls = 0; f_arms(pB, dt_sec); int armsB = g_mock_trig_calls;

                    if (pgA && acA && vpA && ikA && fbA && armsA) a_runs++;
                    else w6_fails++;

                    if (pgB) b_runs++;
                    if (!(pgB == pgBa && pgB == acB && pgB == acBa
                          && pgB == vpB && pgB == ikB && pgB == fbB && pgB == armsB))
                    {
                        if (lockstep_err < 5) {
                            printf("W6_VIS_CAP_TEST_FAIL: f=%d lockstep mismatch (pg=%d pgA=%d ac=%d acA=%d vp=%d ik=%d fb=%d arms=%d)\n",
                                   f, pgB, pgBa, acB, acBa, vpB, ikB, fbB, armsB);
                        }
                        lockstep_err++;
                        w6_fails++;
                    }
                }

                if (a_runs != 360 || b_runs < 115 || b_runs > 125) {
                    printf("W6_VIS_CAP_TEST_FAIL: cadence a=%d (exp 360), b=%d (exp ~120)\n", a_runs, b_runs);
                    w6_fails++;
                }

                /* Advance frames until Bot B has >= 1 skipped frame in acc_dt, then verify 0-frame promotion TIER_VISIBLE_CAPPED -> TIER_FULL */
                int32_t pf = 361;
                int total_frames = 360;
                for (; pf <= 370; ++pf) {
                    memset(pg_entries, 0, sizeof(pg_entries));
                    for (int gi = 0; gi < 3; ++gi) {
                        *(float*)(pg_entries + gi * 0x50u + 0x08u) = dt_sec;
                        *(uintptr_t*)(pg_entries + gi * 0x50u + 0x48u) = g_ptrs[gi];
                    }
                    for (int gi = 0; gi < 8; ++gi) g_mock_pg_last_dt_by_graph[gi] = -1.0f;
                    perfopt_driver_begin_frame_ex(pf, 5556u);
                    perfopt_bot_late_set_frame((uint32_t)pf);
                    perfopt_unity_anim_filter_set_frame((uint32_t)pf);
                    f_pg(mgr, 0);
                    total_frames++;
                    if (g_mock_pg_last_dt_by_graph[0] >= 0.0f) dt_sum_A += g_mock_pg_last_dt_by_graph[0];
                    if (g_mock_pg_last_dt_by_graph[1] >= 0.0f) dt_sum_B += g_mock_pg_last_dt_by_graph[1];
                    else break; /* skipped frame -> acc_dt > 0! */
                }

                /* Now promote Bot B immediately to TIER_FULL (e.g. entered OpticCamera or <=8m) */
                late_fl[1] = (uint8_t)(BOT_LATE_FLAG_AI | BOT_LATE_FLAG_IN_OPTIC);
                t_arr[1] = PERFOPT_TIER_FULL;
                perfopt_bot_late_sync_bots(2, p_arr, late_fl);
                perfopt_unity_anim_filter_sync_bots_ex(2, b_arr, a_arr, NULL, NULL, pk_arr, t_arr, k_arr);

                pf++;
                total_frames++;
                memset(pg_entries, 0, sizeof(pg_entries));
                for (int gi = 0; gi < 3; ++gi) {
                    *(float*)(pg_entries + gi * 0x50u + 0x08u) = dt_sec;
                    *(uintptr_t*)(pg_entries + gi * 0x50u + 0x48u) = g_ptrs[gi];
                }
                for (int gi = 0; gi < 8; ++gi) g_mock_pg_last_dt_by_graph[gi] = -1.0f;
                perfopt_driver_begin_frame_ex(pf, 5556u);
                perfopt_bot_late_set_frame((uint32_t)pf);
                perfopt_unity_anim_filter_set_frame((uint32_t)pf);
                f_pg(mgr, 0);
                if (g_mock_pg_last_dt_by_graph[1] < (1.5f * dt_sec) || f_ac((uintptr_t)animB, 1u) != 1 || f_ac((uintptr_t)animBa, 1u) != 1) {
                    printf("W6_VIS_CAP_TEST_FAIL: 0-frame promotion flush failed (dtB=%.5f)\n", g_mock_pg_last_dt_by_graph[1]);
                    w6_fails++;
                } else {
                    dt_sum_B += g_mock_pg_last_dt_by_graph[1];
                }
                if (g_mock_pg_last_dt_by_graph[0] >= 0.0f) dt_sum_A += g_mock_pg_last_dt_by_graph[0];

                const float exp_dt = (float)total_frames * dt_sec;
                if (fabsf(dt_sum_A - exp_dt) > 1e-3f || fabsf(dt_sum_B - exp_dt) > 1e-3f) {
                    printf("W6_VIS_CAP_TEST_FAIL: dt conservation exp=%.5f A=%.5f B=%.5f\n", exp_dt, dt_sum_A, dt_sum_B);
                    w6_fails++;
                }

                /* Occluded FAR ArmsAnimator regression check: phase_key points to EFT.Player memory with [pkey+0x1A1]==0xFF;
                   ensure vis_anim_ptr reads animB[0x1A1]==0 (NOT pkey+0x1A1) so BOTH animB and animBa stride at ~20 Hz (<=50/360)! */
                {
                    uint8_t fakePlayerC[0x200];
                    memset(fakePlayerC, 0xFF, sizeof(fakePlayerC));
                    const uintptr_t pC = (uintptr_t)fakePlayerC;
                    animB[0x1A1u] = 0u;
                    animBa[0x1A1u] = 1u; /* Even if arms animator itself has stale m_Visible=1, body vis_anim_ptr==0 controls it */
                    t_arr[1] = PERFOPT_TIER_OFFFRUSTUM_FAR;
                    pk_arr[1] = pC;
                    perfopt_driver_reset_clock();
                    perfopt_unity_anim_filter_set_periods_us(25000u, 50000u); /* 20 Hz far period */
                    perfopt_unity_anim_filter_sync_bots_ex(2, b_arr, a_arr, NULL, NULL, pk_arr, t_arr, k_arr);
                    int occ_pgB = 0, occ_pgBa = 0, occ_acB = 0, occ_acBa = 0;
                    for (int32_t f = 1; f <= 360; ++f) {
                        memset(pg_entries, 0, sizeof(pg_entries));
                        for (int gi = 0; gi < 3; ++gi) {
                            *(float*)(pg_entries + gi * 0x50u + 0x08u) = dt_sec;
                            *(uintptr_t*)(pg_entries + gi * 0x50u + 0x48u) = g_ptrs[gi];
                        }
                        for (int gi = 0; gi < 8; ++gi) g_mock_pg_last_dt_by_graph[gi] = -1.0f;
                        perfopt_driver_begin_frame_ex(f, 5556u);
                        perfopt_unity_anim_filter_set_frame((uint32_t)f);
                        f_pg(mgr, 0);
                        if (g_mock_pg_last_dt_by_graph[1] >= 0.0f) occ_pgB++;
                        if (g_mock_pg_last_dt_by_graph[2] >= 0.0f) occ_pgBa++;
                        if (f_ac((uintptr_t)animB, 1u) == 1) occ_acB++;
                        if (f_ac((uintptr_t)animBa, 1u) == 1) occ_acBa++;
                    }
                    if (occ_pgB > 50 || occ_pgBa > 50 || occ_acB > 50 || occ_acBa > 50
                        || occ_pgB != occ_pgBa || occ_acB != occ_acBa) {
                        printf("W6_VIS_CAP_TEST_FAIL: occluded a_anim false-wake pgB=%d pgBa=%d acB=%d acBa=%d (exp <=50 & equal)\n",
                               occ_pgB, occ_pgBa, occ_acB, occ_acBa);
                        w6_fails++;
                    }
                }

                /* Anti-hand-twitch fail-safe: if UnityAnimFilter is disabled while visible_period_us > 0,
                   FBBIK & ArmsLate must immediately fail-open to 100% on the very same frame instead of desyncing. */
                {
                    animB[0x1A1u] = 1u;
                    animBa[0x1A1u] = 1u;
                    late_fl[1] = (uint8_t)(BOT_LATE_FLAG_AI | BOT_LATE_FLAG_DIST_GT_8M | BOT_LATE_FLAG_SUBPIXEL_FAR_VIS);
                    pk_arr[1] = pB;
                    t_arr[1] = PERFOPT_TIER_VISIBLE_CAPPED;
                    perfopt_driver_reset_clock();
                    perfopt_unity_anim_filter_set_enabled(1);
                    perfopt_unity_anim_filter_set_visible_period_us(16667u);
                    perfopt_bot_late_set_visible_period_us(16667u);
                    perfopt_bot_late_sync_bots(2, p_arr, late_fl);
                    perfopt_unity_anim_filter_sync_bots_ex(2, b_arr, a_arr, NULL, NULL, pk_arr, t_arr, k_arr);

                    int verified_failsafe = 0;
                    for (int32_t f = 1; f <= 30; ++f) {
                        memset(pg_entries, 0, sizeof(pg_entries));
                        for (int gi = 0; gi < 3; ++gi) {
                            *(float*)(pg_entries + gi * 0x50u + 0x08u) = dt_sec;
                            *(uintptr_t*)(pg_entries + gi * 0x50u + 0x48u) = g_ptrs[gi];
                        }
                        for (int gi = 0; gi < 8; ++gi) g_mock_pg_last_dt_by_graph[gi] = -1.0f;
                        perfopt_driver_begin_frame_ex(f, 5556u);
                        perfopt_bot_late_set_frame((uint32_t)f);
                        perfopt_unity_anim_filter_set_frame((uint32_t)f);
                        f_pg(mgr, 0);
                        if (g_mock_pg_last_dt_by_graph[1] < 0.0f) {
                            /* Confirm normal lockstep skips FBBIK/ArmsLate on this frame, then flip filter off */
                            g_mock_ik_calls = 0; f_fb(pB, 50.0f); int fb_locked = g_mock_ik_calls;
                            g_mock_trig_calls = 0; f_arms(pB, dt_sec); int ar_locked = g_mock_trig_calls;
                            perfopt_unity_anim_filter_set_enabled(0);
                            g_mock_ik_calls = 0; f_fb(pB, 50.0f); int fb_open = g_mock_ik_calls;
                            g_mock_trig_calls = 0; f_arms(pB, dt_sec); int ar_open = g_mock_trig_calls;
                            if (fb_locked != 0 || ar_locked != 0 || fb_open != 1 || ar_open != 1) {
                                printf("W6_VIS_CAP_TEST_FAIL: anti-twitch failsafe locked=(%d,%d) open=(%d,%d)\n",
                                       fb_locked, ar_locked, fb_open, ar_open);
                                w6_fails++;
                            }
                            verified_failsafe = 1;
                            break;
                        }
                    }
                    if (!verified_failsafe) {
                        printf("W6_VIS_CAP_TEST_FAIL: failed to hit skipped frame for anti-twitch failsafe test\n");
                        w6_fails++;
                    }
                }

                /* Real EFT Unity 6 topology check: ArmsAnimator (animBa) has NO PlayableGraph (graph_ptr == 0),
                   evaluated solely by CollectActiveAnimators. GrounderFBBIK (fbB), EnqueueIK (ikB), VisualPass (vpB),
                   and ArmsLate (armsB) must STILL freeze in 1:1 lockstep with BodyAnimator (pgB/acB) and acBa
                   at 60 Hz (~120/360) instead of running FBBIK 360/360 on un-reset bones! */
                {
                    uintptr_t b_g_real[2] = { g_ptrs[0], g_ptrs[1] };
                    uintptr_t a_g_real[2] = { 0u, 0u };
                    animB[0x1A1u] = 1u;
                    animBa[0x1A1u] = 1u;
                    late_fl[1] = (uint8_t)(BOT_LATE_FLAG_AI | BOT_LATE_FLAG_DIST_GT_8M | BOT_LATE_FLAG_SUBPIXEL_FAR_VIS);
                    pk_arr[1] = pB;
                    t_arr[1] = PERFOPT_TIER_VISIBLE_CAPPED;
                    perfopt_driver_reset_clock();
                    perfopt_unity_anim_filter_set_enabled(1);
                    perfopt_unity_anim_filter_set_visible_period_us(16667u);
                    perfopt_bot_late_set_visible_period_us(16667u);
                    perfopt_bot_late_sync_bots(2, p_arr, late_fl);
                    perfopt_unity_anim_filter_sync_bots_ex(2, b_arr, a_arr, b_g_real, a_g_real, pk_arr, t_arr, k_arr);

                    int real_pgB = 0, real_fbB = 0, real_lock_err = 0;
                    for (int32_t f = 1; f <= 360; ++f) {
                        memset(pg_entries, 0, sizeof(pg_entries));
                        for (int gi = 0; gi < 2; ++gi) {
                            *(float*)(pg_entries + gi * 0x50u + 0x08u) = dt_sec;
                            *(uintptr_t*)(pg_entries + gi * 0x50u + 0x48u) = g_ptrs[gi];
                        }
                        for (int gi = 0; gi < 8; ++gi) g_mock_pg_last_dt_by_graph[gi] = -1.0f;
                        perfopt_driver_begin_frame_ex(f, 5556u);
                        perfopt_bot_late_set_frame((uint32_t)f);
                        perfopt_unity_anim_filter_set_frame((uint32_t)f);
                        f_pg(mgr, 0);
                        int pgB = (g_mock_pg_last_dt_by_graph[1] >= 0.0f);
                        int acB = (f_ac((uintptr_t)animB, 1u) == 1);
                        int acBa = (f_ac((uintptr_t)animBa, 1u) == 1);
                        g_mock_vpass_calls = 0; f_vp(pB); int vpB = g_mock_vpass_calls;
                        g_mock_ik_calls = 0; f_ik(pB, 50.0f); int ikB = g_mock_ik_calls;
                        g_mock_ik_calls = 0; f_fb(pB, 50.0f); int fbB = g_mock_ik_calls;
                        g_mock_trig_calls = 0; f_arms(pB, dt_sec); int armsB = g_mock_trig_calls;
                        if (pgB) real_pgB++;
                        if (fbB) real_fbB++;
                        if (!(pgB == acB && pgB == acBa && pgB == vpB && pgB == ikB && pgB == fbB && pgB == armsB)) {
                            if (real_lock_err < 5) {
                                printf("W6_VIS_CAP_TEST_FAIL: null-arms-graph f=%d mismatch (pg=%d ac=%d acA=%d vp=%d ik=%d fb=%d arms=%d)\n",
                                       f, pgB, acB, acBa, vpB, ikB, fbB, armsB);
                            }
                            real_lock_err++;
                            w6_fails++;
                        }
                    }
                    if (real_pgB < 115 || real_pgB > 125 || real_fbB != real_pgB) {
                        printf("W6_VIS_CAP_TEST_FAIL: null-arms-graph cadence pgB=%d fbB=%d (exp ~120 & equal)\n", real_pgB, real_fbB);
                        w6_fails++;
                    }
                }

                perfopt_unity_anim_filter_set_visible_period_us(0u);
                perfopt_bot_late_set_visible_period_us(0u);
                perfopt_driver_reset_clock();
                perfopt_arms_late_hook_uninstall();
                perfopt_fbbik_hook_uninstall();
                perfopt_ik_batch_hook_uninstall();
                perfopt_vpass_hook_uninstall();
                perfopt_unity_anim_filter_uninstall();
                perfopt_bot_late_clear_bots();
            }
            if (pw) VirtualFree(pw, 0, MEM_RELEASE);
            if (ph) VirtualFree(ph, 0, MEM_RELEASE);
        }
        printf("W6_VIS_CAP_TEST_FAILS=%d\n", w6_fails);
        wave5_fails += w6_fails;
    }

    /* T6 (Wave 6 P0): AudioSourceCullingHandler.GetPosition 4-Way Hash Collision Resolution */
    {
        int w6_aud_fails = 0;
        uint8_t* pw_aud = alloc_near_rwx((uintptr_t)&mock_audio_get_pos);
        uint8_t* pool = (uint8_t*)VirtualAlloc(NULL, 128u * 1024u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (pw_aud == NULL || pool == NULL) {
            w6_aud_fails++;
        } else {
            static const uint8_t kAudPos16[16] = {
                0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,
                0x56u,
                0x48u, 0x83u, 0xECu, 0x30u,
                0x48u, 0x8Bu, 0xF1u,
                0x4Du, 0x85u, 0xC0u
            };
            memset(pw_aud, 0xCC, 64u);
            memcpy(pw_aud, kAudPos16, 16u);
            uint8_t* q = pw_aud + 16u;
            *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u;
            *q++ = 0x5Eu;
            *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x10u;
            *q++ = 0xFFu; *q++ = 0x25u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u; *q++ = 0x00u;
            uint64_t tgt = (uint64_t)(uintptr_t)&mock_audio_get_pos;
            memcpy(q, &tgt, 8u);
            FlushInstructionCache(GetCurrentProcess(), pw_aud, 64u);

            typedef float* (*AudPosFn)(float*, uintptr_t, uintptr_t, uintptr_t);
            AudPosFn f_pos = (AudPosFn)(uintptr_t)pw_aud;

            if (perfopt_audio_pos_hook_install((uintptr_t)pw_aud, 0x10) != 1) {
                printf("W6_AUDIO_POS_4WAY_TEST_FAIL: install\n");
                w6_aud_fails++;
            } else {
                perfopt_audio_pos_cache_reset();
                perfopt_audio_pos_hook_set_max_age(16);
                perfopt_audio_pos_hook_set_enabled(1);
                perfopt_audio_pos_hook_set_frame(100u);

                /* Sub-test A: 4 aligned pointers spaced by 0x4000 (100% collision under old (src>>4)&1023). */
                uintptr_t aligned4[4] = {
                    (uintptr_t)(pool + 0x0000u),
                    (uintptr_t)(pool + 0x4000u),
                    (uintptr_t)(pool + 0x8000u),
                    (uintptr_t)(pool + 0xC000u)
                };
                for (int k = 0; k < 4; ++k) *(uintptr_t*)(aligned4[k] + 0x10u) = 0x9000ULL + (uintptr_t)k;
                g_mock_audio_pos_calls = 0;
                float outv[3] = { 0 };
                for (int k = 0; k < 4; ++k) {
                    g_mock_audio_pos_vec[0] = (float)(10 + k);
                    f_pos(outv, 1u, aligned4[k], 0u);
                }
                perfopt_audio_pos_hook_set_frame(102u);
                for (int k = 0; k < 4; ++k) {
                    g_mock_audio_pos_vec[0] = -999.0f;
                    f_pos(outv, 1u, aligned4[k], 0u);
                    if (fabsf(outv[0] - (float)(10 + k)) > 1e-4f) {
                        printf("W6_AUDIO_POS_4WAY_TEST_FAIL: 0x4000 stride k=%d got %.2f\n", k, outv[0]);
                        w6_aud_fails++;
                    }
                }
                if (g_mock_audio_pos_calls != 4) {
                    printf("W6_AUDIO_POS_4WAY_TEST_FAIL: 0x4000 stride calls=%d (exp 4)\n", g_mock_audio_pos_calls);
                    w6_aud_fails++;
                }

                /* Sub-test B: 4 pointers explicitly colliding into the SAME 8-bit Fibonacci set (255u). */
                perfopt_audio_pos_cache_reset();
                uint8_t* same_set[4] = { NULL, NULL, NULL, NULL };
                int found_n = 0;
                uint32_t target_set = 0u;
                for (uint32_t off = 0u; off + 32u <= 128u * 1024u && found_n < 4; off += 32u) {
                    uintptr_t cand = (uintptr_t)(pool + off);
                    uint32_t s = perfopt_hash_key_u64((uint64_t)cand, 255u);
                    if (found_n == 0) target_set = s;
                    if (s == target_set) {
                        same_set[found_n++] = (uint8_t*)cand;
                    }
                }
                if (found_n != 4) {
                    printf("W6_AUDIO_POS_4WAY_TEST_FAIL: could not find 4 colliding addrs (got %d)\n", found_n);
                    w6_aud_fails++;
                } else {
                    for (int k = 0; k < 4; ++k) *(uintptr_t*)(same_set[k] + 0x10u) = 0xA000ULL + (uintptr_t)k;
                    perfopt_audio_pos_hook_set_frame(100u);
                    g_mock_audio_pos_calls = 0;
                    for (int k = 0; k < 4; ++k) {
                        g_mock_audio_pos_vec[0] = (float)(100 * (k + 1));
                        f_pos(outv, 1u, (uintptr_t)same_set[k], 0u);
                    }
                    perfopt_audio_pos_hook_set_frame(105u);
                    for (int k = 0; k < 4; ++k) {
                        g_mock_audio_pos_vec[0] = -777.0f;
                        f_pos(outv, 1u, (uintptr_t)same_set[k], 0u);
                        if (fabsf(outv[0] - (float)(100 * (k + 1))) > 1e-4f) {
                            printf("W6_AUDIO_POS_4WAY_TEST_FAIL: same-set k=%d got %.2f\n", k, outv[0]);
                            w6_aud_fails++;
                        }
                    }
                    if (g_mock_audio_pos_calls != 4) {
                        printf("W6_AUDIO_POS_4WAY_TEST_FAIL: same-set calls=%d (exp 4, 0 evictions)\n", g_mock_audio_pos_calls);
                        w6_aud_fails++;
                    }
                }

                g_mock_audio_pos_vec[0] = 11.5f;
                perfopt_audio_pos_hook_uninstall();
            }
        }
        if (pw_aud) VirtualFree(pw_aud, 0, MEM_RELEASE);
        if (pool) VirtualFree(pool, 0, MEM_RELEASE);
        printf("W6_AUDIO_POS_4WAY_TEST_FAILS=%d\n", w6_aud_fails);
        wave5_fails += w6_aud_fails;
    }

    return (wave5_fails == 0) ? 0 : 1;
}
