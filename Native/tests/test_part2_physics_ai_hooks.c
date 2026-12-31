#include "tests/bench_common.h"

static int g_mock_ff_sync_calls = 0;
__declspec(noinline) static void mock_ff_sync_cb(uintptr_t mi) {
    (void)mi;
    ++g_mock_ff_sync_calls;
}

typedef struct MockMgVec3 { float x, y, z; } MockMgVec3;
typedef struct MockMgTf { uintptr_t pad0[2]; uintptr_t cached; MockMgVec3 pos; } MockMgTf;
typedef struct MockMgBf { uintptr_t pad0[2]; MockMgVec3 pos; } MockMgBf;
typedef struct MockMgPb { uintptr_t pad0[2]; uintptr_t cached; uintptr_t weapon_root_bf; uintptr_t body_tf_bf; uintptr_t head_tf_bf; } MockMgPb;
typedef struct MockMgProfInfo { uintptr_t pad0[2]; int32_t side; } MockMgProfInfo;
typedef struct MockMgProf { uintptr_t pad0[2]; uintptr_t info; } MockMgProf;
typedef struct MockMgAiData { uintptr_t pad0[2]; uintptr_t bot_owner; } MockMgAiData;
typedef struct MockMgFc {
    uintptr_t klass;
    uintptr_t pad0[2];
    uintptr_t weapon_root_tf;
    uintptr_t fireport_bf;
    MockMgVec3 wdir;
} MockMgFc;
typedef struct MockMgPlayer {
    uintptr_t pad0[2];
    uintptr_t cached;
    uintptr_t hands_ctrl;
    uint8_t is_dead;
    uint8_t pad_dead[3];
    int32_t player_id;
    uintptr_t profile;
    uintptr_t aidata;
    uintptr_t player_bones;
} MockMgPlayer;
typedef struct MockMgEnemy { uintptr_t pad0[2]; uintptr_t person; } MockMgEnemy;
typedef struct MockMgMem { uintptr_t pad0[2]; uintptr_t goal_enemy; } MockMgMem;
typedef struct MockMgBotOwner { uintptr_t pad0[2]; uintptr_t cached; uintptr_t memory; uintptr_t bots_group; } MockMgBotOwner;
typedef struct MockMgList { uintptr_t pad0[2]; uintptr_t items; int32_t size; } MockMgList;
typedef struct MockMgListArr { uintptr_t pad0[4]; uintptr_t elems[16]; } MockMgListArr;
typedef struct MockMgGw { uintptr_t pad0[2]; uintptr_t cached; uintptr_t alive_list; } MockMgGw;
typedef struct MockMgShootData {
    uintptr_t pad0[2];
    uintptr_t owner;
    uintptr_t player;
    uintptr_t gw;
    uint8_t shooting;
} MockMgShootData;

static int g_mock_mg_mouselook_calls = 0;
__declspec(noinline) static void mock_mg_mouselook(uintptr_t player_ptr, uint8_t force, uintptr_t mi) {
    (void)force; (void)mi;
    ++g_mock_mg_mouselook_calls;
    MockMgPlayer* pl = (MockMgPlayer*)player_ptr;
    MockMgFc* fc = (MockMgFc*)pl->hands_ctrl;
    MockMgTf* wr = (MockMgTf*)fc->weapon_root_tf;
    MockMgPb* pb = (MockMgPb*)pl->player_bones;
    if (pb != NULL && pb->weapon_root_bf != 0u) {
        wr->pos = ((const MockMgBf*)pb->weapon_root_bf)->pos;
        if (fc->fireport_bf != 0u) {
            MockMgBf* fp = (MockMgBf*)fc->fireport_bf;
            fp->pos.x = wr->pos.x + fc->wdir.x * 0.45f;
            fp->pos.y = wr->pos.y + fc->wdir.y * 0.45f;
            fp->pos.z = wr->pos.z + fc->wdir.z * 0.45f;
        }
    } else {
        wr->pos.x += 0.20f;
    }
}

__declspec(noinline) static MockMgVec3* mock_mg_get_pos(MockMgVec3* out, uintptr_t tf_ptr, uintptr_t mi) {
    (void)mi;
    const MockMgTf* tf = (const MockMgTf*)tf_ptr;
    *out = tf->pos;
    return out;
}

__declspec(noinline) static MockMgVec3* mock_mg_get_bf_pos(MockMgVec3* out, uintptr_t bf_ptr, uintptr_t mi) {
    (void)mi;
    const MockMgBf* bf = (const MockMgBf*)bf_ptr;
    *out = bf->pos;
    return out;
}

__declspec(noinline) static MockMgVec3* mock_mg_get_wdir(MockMgVec3* out, uintptr_t fc_ptr, uintptr_t mi) {
    (void)mi;
    const MockMgFc* fc = (const MockMgFc*)fc_ptr;
    *out = fc->wdir;
    return out;
}

static int g_mock_mg_wall_blocked = 0;
__declspec(noinline) static uint8_t mock_mg_linecast(const float* s, const float* e, int32_t mask, int32_t qti, uintptr_t mi) {
    (void)s; (void)e; (void)mask; (void)qti; (void)mi;
    return g_mock_mg_wall_blocked ? 1u : 0u;
}

static int g_mock_mg_shoot_calls = 0;
__declspec(noinline) static uint8_t mock_mg_shoot_cb(uintptr_t sd, uintptr_t mi) {
    (void)sd; (void)mi;
    ++g_mock_mg_shoot_calls;
    return 1u;
}

static int g_mock_mg_manual_calls = 0;
__declspec(noinline) static void mock_mg_manual_cb(uintptr_t sd, uintptr_t mi) {
    (void)sd; (void)mi;
    ++g_mock_mg_manual_calls;
}

__declspec(noinline) static void mock_mg_end_shoot(uintptr_t sd_ptr, uintptr_t mi) {
    (void)mi;
    MockMgShootData* sd = (MockMgShootData*)sd_ptr;
    sd->shooting = 0u;
}

static int g_mock_mg_ff_calls = 0;
__declspec(noinline) static uint8_t mock_mg_ff_cb(uintptr_t self, const float* from, const float* to, uintptr_t mi) {
    (void)self; (void)from; (void)mi;
    ++g_mock_mg_ff_calls;
    return (to != NULL && to[0] > 5.0f) ? 1u : 0u;
}

/* ============================================================================
 * Part 2: WOV + TriggerSearcher + LocalStatic + DirectApplyMotion + VisualPass + IK/FBBIK + CheckFriendlyFire + CycleMeter
 * ============================================================================ */

int perfopt_run_part2_physics_ai_hooks(void) {
    int bot_late_fails = 0;
    {
        /* 11B-1 native WeaponOverlapping gate unit tests */
        uint8_t* page = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (page == NULL) {
            bot_late_fails++;
        } else {
            memset(page, 0xCC, 4096u);
            uintptr_t* fake_vt = (uintptr_t*)calloc(0x200, sizeof(uintptr_t));
            fake_vt[0xF88 / 8] = (uintptr_t)&mock_wov_method;
            fake_vt[0xF90 / 8] = 0xDEADBEEF12345678ULL;
            uint8_t fake_fc[0x100];
            memset(fake_fc, 0, sizeof(fake_fc));
            *(uintptr_t*)fake_fc = (uintptr_t)fake_vt;
            const uintptr_t player_occ = 0x1000001000ULL;
            const uintptr_t player_vis = 0x1000002000ULL;
            const uintptr_t player_cbt = 0x1000003000ULL;

            /* Page+0: void call_wov(uintptr_t fc_in_rcx) matching ManualLateUpdate+0xC1 */
            uint8_t* p = page;
            *p++ = 0x53u; /* push rbx */
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xECu; *p++ = 0x20u; /* sub rsp, 0x20 */
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0xD9u; /* mov rbx, rcx */
            uint8_t* wov_seq = p;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x13u; /* mov rdx, [rbx] */
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0xCBu; /* mov rcx, rbx */
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x82u; uint32_t s1 = 0xF88u; memcpy(p, &s1, 4); p += 4;
            *p++ = 0x48u; *p++ = 0x8Bu; *p++ = 0x92u; uint32_t s2 = 0xF90u; memcpy(p, &s2, 4); p += 4;
            *p++ = 0xFFu; *p++ = 0xD0u; /* call rax */
            *p++ = 0x48u; *p++ = 0x83u; *p++ = 0xC4u; *p++ = 0x20u;
            *p++ = 0x5Bu; *p++ = 0xC3u;
            uint8_t orig_wov16[16];
            memcpy(orig_wov16, wov_seq + 6, 16u);
            FlushInstructionCache(GetCurrentProcess(), page, 256u);

            if (perfopt_wov_hook_install((uintptr_t)page, 0x04u, (uint32_t)(p - page), 0x80) != 1) {
                printf("BOT_LATE_TEST_FAIL: wov install\n");
                bot_late_fails++;
            }

            typedef void (*WovTestFn)(uintptr_t);
            WovTestFn fn_wov = (WovTestFn)(uintptr_t)page;

            uintptr_t p_arr[3] = { player_occ, player_vis, player_cbt };
            uint8_t   f_arr[3] = { 1u, 0u, 3u }; /* occ non-combat, vis, occ+combat */
            perfopt_bot_late_sync_bots(3, p_arr, f_arr);

            /* Default skip_combat=1: skips player_occ and player_cbt, executes player_vis */
            g_mock_wov_calls = 0;
            if (perfopt_wov_hook_get_skip_combat() != 1) {
                printf("BOT_LATE_TEST_FAIL: expected default skip_combat=1\n");
                bot_late_fails++;
            }
            *(uintptr_t*)(fake_fc + 0x80) = player_occ;
            fn_wov((uintptr_t)fake_fc); /* skipped */
            *(uintptr_t*)(fake_fc + 0x80) = player_vis;
            fn_wov((uintptr_t)fake_fc); /* executed -> calls=1 */
            *(uintptr_t*)(fake_fc + 0x80) = player_cbt;
            fn_wov((uintptr_t)fake_fc); /* skipped while skip_combat=1 */
            if (g_mock_wov_calls != 1 || g_mock_wov_last_fc != (uintptr_t)fake_fc || g_mock_wov_last_mi != 0xDEADBEEF12345678ULL) {
                printf("BOT_LATE_TEST_FAIL: wov skip_combat=1 filtering (calls=%d)\n", g_mock_wov_calls);
                bot_late_fails++;
            }

            /* Toggle skip_combat=0: occluded combat bot now executes */
            perfopt_wov_hook_set_skip_combat(0);
            *(uintptr_t*)(fake_fc + 0x80) = player_cbt;
            fn_wov((uintptr_t)fake_fc); /* executed -> calls=2 */
            *(uintptr_t*)(fake_fc + 0x80) = player_occ;
            fn_wov((uintptr_t)fake_fc); /* still skipped */
            if (g_mock_wov_calls != 2) {
                printf("BOT_LATE_TEST_FAIL: wov skip_combat=0 filtering (calls=%d)\n", g_mock_wov_calls);
                bot_late_fails++;
            }

            perfopt_wov_hook_set_enabled(0);
            *(uintptr_t*)(fake_fc + 0x80) = player_occ;
            fn_wov((uintptr_t)fake_fc); /* disabled bypass -> calls=3 */
            if (g_mock_wov_calls != 3) {
                printf("BOT_LATE_TEST_FAIL: wov disable bypass\n");
                bot_late_fails++;
            }

            perfopt_wov_hook_set_skip_combat(1);

            /* 13B-1 + 25B-3: Visible >8m WOV 1/8 stride vs <=8m 1/2 stride */
            {
                const uintptr_t p_vis_gt8 = 0x1000004000ULL;
                const uintptr_t p_vis_le8 = 0x1000005000ULL;
                uintptr_t sp_arr[2] = { p_vis_gt8, p_vis_le8 };
                uint8_t   sf_arr[2] = { (uint8_t)(8u | 4u), 8u }; /* AI|DIST_GT_8M vs AI<=8m */
                perfopt_bot_late_sync_bots(2, sp_arr, sf_arr);
                perfopt_wov_hook_set_enabled(1);
                perfopt_wov_hook_set_stride_visible(1);

                g_mock_wov_calls = 0;
                for (uint32_t f = 0; f < 16u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    *(uintptr_t*)(fake_fc + 0x80) = p_vis_gt8;
                    fn_wov((uintptr_t)fake_fc);
                }
                if (g_mock_wov_calls != 2) {
                    printf("BOT_LATE_TEST_FAIL: wov visible >8m 1/8 stride expected 2/16 calls (got=%d)\n", g_mock_wov_calls);
                    bot_late_fails++;
                }

                g_mock_wov_calls = 0;
                for (uint32_t f = 0; f < 8u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    *(uintptr_t*)(fake_fc + 0x80) = p_vis_le8;
                    fn_wov((uintptr_t)fake_fc);
                }
                if (g_mock_wov_calls != 4) {
                    printf("BOT_LATE_TEST_FAIL: wov visible <=8m 1/2 stride expected 4/8 calls (got=%d)\n", g_mock_wov_calls);
                    bot_late_fails++;
                }

                perfopt_wov_hook_set_stride_visible(0);
                g_mock_wov_calls = 0;
                for (uint32_t f = 0; f < 8u; ++f) {
                    perfopt_bot_late_set_frame(f);
                    *(uintptr_t*)(fake_fc + 0x80) = p_vis_gt8;
                    fn_wov((uintptr_t)fake_fc);
                }
                if (g_mock_wov_calls != 8) {
                    printf("BOT_LATE_TEST_FAIL: wov stride_visible=0 expected 8/8 calls (got=%d)\n", g_mock_wov_calls);
                    bot_late_fails++;
                }
                perfopt_wov_hook_set_stride_visible(1);
                perfopt_bot_late_set_frame(0u);
            }

            perfopt_wov_hook_uninstall();
            perfopt_bot_late_clear_bots();
            if (memcmp(wov_seq + 6, orig_wov16, 16u) != 0) {
                printf("BOT_LATE_TEST_FAIL: uninstall restore\n");
                bot_late_fails++;
            }

            /* 13B-2: UpdateTriggerColliderSearcher 10-byte prologue budgeter unit tests */
            {
                uint8_t* trig_fn = page + 256u;
                uint8_t* q = trig_fn;
                *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x08u; /* mov [rsp+8], rbx */
                *q++ = 0x57u;                                                       /* push rdi */
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x20u;             /* sub rsp, 0x20 */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;                           /* mov rbx, rcx */
                *q++ = 0x48u; *q++ = 0xB8u;                                         /* movabs rax, mock_trig_cb */
                const uintptr_t cb_addr = (uintptr_t)&mock_trig_cb;
                memcpy(q, &cb_addr, sizeof(uintptr_t)); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u;                                         /* call rax */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x30u; /* mov rbx, [rsp+0x30] */
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x20u;             /* add rsp, 0x20 */
                *q++ = 0x5Fu;                                                       /* pop rdi */
                *q++ = 0xC3u;                                                       /* ret */
                uint8_t orig_trig10[10];
                memcpy(orig_trig10, trig_fn, 10u);
                FlushInstructionCache(GetCurrentProcess(), trig_fn, (SIZE_T)(q - trig_fn));

                if (perfopt_trig_budget_hook_install((uintptr_t)trig_fn) != 1
                    || perfopt_trig_budget_hook_is_installed() != 1
                    || perfopt_trig_budget_hook_is_enabled() != 1)
                {
                    printf("BOT_LATE_TEST_FAIL: trig budget install\n");
                    bot_late_fails++;
                } else {
                    typedef void (*TrigTestFn)(uintptr_t, float, uint8_t);
                    TrigTestFn fn_trig = (TrigTestFn)(uintptr_t)trig_fn;

                    const uintptr_t t_occ = 0x1000006000ULL;
                    const uintptr_t t_vis = 0x1000007000ULL;
                    const uintptr_t t_loc = 0x1000009000ULL; /* not in table => local player */
                    uintptr_t tp_arr[2] = { t_occ, t_vis };
                    uint8_t   tf_arr[2] = { (uint8_t)(8u | 1u), 8u }; /* occ non-combat AI (1/8) vs vis AI (1/4) */
                    perfopt_bot_late_sync_bots(2, tp_arr, tf_arr);

                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 16u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_trig(t_occ, 12.5f, 1u);
                    }
                    if (g_mock_trig_calls != 1
                        || g_mock_trig_last_player != t_occ
                        || g_mock_trig_last_dt != 12.5f
                        || g_mock_trig_last_close != 1u)
                    {
                        printf("BOT_LATE_TEST_FAIL: trig occ 1/16 expected 1/16 calls + args (calls=%d)\n", g_mock_trig_calls);
                        bot_late_fails++;
                    }

                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_trig(t_vis, 7.25f, 0u);
                    }
                    if (g_mock_trig_calls != 2 || g_mock_trig_last_player != t_vis) {
                        printf("BOT_LATE_TEST_FAIL: trig vis 1/4 expected 2/8 calls (calls=%d)\n", g_mock_trig_calls);
                        bot_late_fails++;
                    }

                    /* 15D: Local player half-rate default (1) -> 4/8; when 0 -> 8/8 */
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_trig(t_loc, 1.0f, 1u);
                    }
                    if (g_mock_trig_calls != 4 || g_mock_trig_last_player != t_loc) {
                        printf("BOT_LATE_TEST_FAIL: trig local half-rate expected 4/8 calls (calls=%d)\n", g_mock_trig_calls);
                        bot_late_fails++;
                    }
                    perfopt_trig_budget_hook_set_local_half_rate(0);
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_trig(t_loc, 1.0f, 1u);
                    }
                    if (g_mock_trig_calls != 8 || g_mock_trig_last_player != t_loc) {
                        printf("BOT_LATE_TEST_FAIL: trig local full-rate expected 8/8 calls (calls=%d)\n", g_mock_trig_calls);
                        bot_late_fails++;
                    }
                    perfopt_trig_budget_hook_set_local_half_rate(1);

                    /* 17A: local-player static gate (half-rate off to isolate the gate) */
                    {
                        int static_fails = 0;
                        const int off_mc = (int)((uintptr_t)&g_mock_local_player.mc - (uintptr_t)&g_mock_local_player);
                        const int off_pos = (int)((uintptr_t)&g_mock_local_mc.prev_pos - (uintptr_t)&g_mock_local_mc);
                        const int off_rot = (int)((uintptr_t)&g_mock_local_mc.rot - (uintptr_t)&g_mock_local_mc);
                        const int off_pose = (int)((uintptr_t)&g_mock_local_mc.pose - (uintptr_t)&g_mock_local_mc);
                        const uintptr_t t_loc2 = (uintptr_t)&g_mock_local_player;
                        g_mock_local_player.mc = (uintptr_t)&g_mock_local_mc;
                        g_mock_local_mc.prev_pos[0] = 100.0f; g_mock_local_mc.prev_pos[1] = 1.5f; g_mock_local_mc.prev_pos[2] = -50.0f;
                        g_mock_local_mc.rot[0] = 45.0f; g_mock_local_mc.rot[1] = -5.0f;
                        g_mock_local_mc.pose = 0.0f;

                        perfopt_trig_budget_hook_set_local_half_rate(0);
                        perfopt_trig_budget_hook_set_local_static(6, off_mc, off_pos, off_rot, off_pose);
                        if (perfopt_trig_budget_hook_get_local_static_max_age() != 6
                            || perfopt_trig_budget_hook_local_static_ready() != 1) {
                            printf("BOT_LATE_TEST_FAIL: trig local static config\n");
                            static_fails++;
                        }

                        /* Still player: executes on f=0, 7, 14 (age>6) -> 3/21 calls, 18 static skips */
                        g_mock_trig_calls = 0;
                        for (uint32_t f = 0; f < 21u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            fn_trig(t_loc2, 1.0f, 1u);
                        }
                        uint64_t static_skipped = 0;
                        perfopt_trig_budget_hook_get_local_static_stats(&static_skipped);
                        if (g_mock_trig_calls != 3 || static_skipped != 18u) {
                            printf("BOT_LATE_TEST_FAIL: trig static expected 3/21 calls + 18 static skips (calls=%d skips=%llu)\n",
                                   g_mock_trig_calls, (unsigned long long)static_skipped);
                            static_fails++;
                        }

                        /* Move 5 cm (inside the age window) -> re-executes and re-arms; next still frame skips */
                        g_mock_local_mc.prev_pos[0] += 0.05f;
                        g_mock_trig_calls = 0;
                        perfopt_bot_late_set_frame(15u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        perfopt_bot_late_set_frame(16u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        if (g_mock_trig_calls != 1) {
                            printf("BOT_LATE_TEST_FAIL: trig static should execute once after 5cm move then re-arm (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        /* Turn 1 deg yaw -> executes; next still frame skips */
                        g_mock_local_mc.rot[0] += 1.0f;
                        perfopt_bot_late_set_frame(17u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        perfopt_bot_late_set_frame(18u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        if (g_mock_trig_calls != 2) {
                            printf("BOT_LATE_TEST_FAIL: trig static should execute once after 1deg yaw (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        /* Pitch 0.5 deg -> executes; pose +0.2 -> executes */
                        g_mock_local_mc.rot[1] += 0.5f;
                        perfopt_bot_late_set_frame(19u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        g_mock_local_mc.pose += 0.2f;
                        perfopt_bot_late_set_frame(20u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        if (g_mock_trig_calls != 4) {
                            printf("BOT_LATE_TEST_FAIL: trig static should execute on pitch/pose change (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        /* Yaw wraps at +-180: 179.95 -> -179.95 is a 0.1 deg turn -> still static */
                        g_mock_local_mc.rot[0] = 179.95f;
                        g_mock_local_mc.pose -= 0.2f;
                        perfopt_bot_late_set_frame(21u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        g_mock_local_mc.rot[0] = -179.95f;
                        perfopt_bot_late_set_frame(22u);
                        fn_trig(t_loc2, 1.0f, 1u);
                        if (g_mock_trig_calls != 5) {
                            printf("BOT_LATE_TEST_FAIL: trig static yaw wrap should stay static (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        /* Unreadable MovementContext (null) -> fail open, executes every frame */
                        g_mock_local_player.mc = 0;
                        g_mock_trig_calls = 0;
                        for (uint32_t f = 23u; f < 31u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            fn_trig(t_loc2, 1.0f, 1u);
                        }
                        if (g_mock_trig_calls != 8) {
                            printf("BOT_LATE_TEST_FAIL: trig static null mc should fail open 8/8 (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        g_mock_local_player.mc = (uintptr_t)&g_mock_local_mc;
                        /* max_age 0 -> gate disabled: every frame executes */
                        perfopt_trig_budget_hook_set_local_static(0, off_mc, off_pos, off_rot, off_pose);
                        g_mock_trig_calls = 0;
                        for (uint32_t f = 31u; f < 39u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            fn_trig(t_loc2, 1.0f, 1u);
                        }
                        if (g_mock_trig_calls != 8 || perfopt_trig_budget_hook_get_local_static_max_age() != 0) {
                            printf("BOT_LATE_TEST_FAIL: trig static max_age=0 should disable gate 8/8 (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        /* Gate + half-rate together: still player -> 3/21; moving player -> 1/2 */
                        perfopt_trig_budget_hook_set_local_static(6, off_mc, off_pos, off_rot, off_pose);
                        perfopt_trig_budget_hook_set_local_half_rate(1);
                        g_mock_trig_calls = 0;
                        for (uint32_t f = 100u; f < 121u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            fn_trig(t_loc2, 1.0f, 1u);
                        }
                        if (g_mock_trig_calls != 3) {
                            printf("BOT_LATE_TEST_FAIL: trig static+half-rate still player expected 3/21 (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        g_mock_trig_calls = 0;
                        for (uint32_t f = 200u; f < 208u; ++f) {
                            g_mock_local_mc.prev_pos[2] += 0.5f; /* moving every frame */
                            perfopt_bot_late_set_frame(f);
                            fn_trig(t_loc2, 1.0f, 1u);
                        }
                        if (g_mock_trig_calls != 4) {
                            printf("BOT_LATE_TEST_FAIL: trig static+half-rate moving player expected 4/8 (calls=%d)\n", g_mock_trig_calls);
                            static_fails++;
                        }
                        /* ObservedPlayer isolation: interleaved ObservedPlayer calls (!= local_player_ptr) execute 100% and do not clobber local static streak */
                        {
                            const uintptr_t t_obs = 0x100000AABB0ULL;
                            perfopt_trig_budget_hook_set_local_player(t_loc2);
                            perfopt_trig_budget_hook_set_local_half_rate(0);
                            perfopt_trig_budget_hook_set_local_static(6, off_mc, off_pos, off_rot, off_pose);
                            g_mock_trig_calls = 0;
                            for (uint32_t f = 300u; f < 314u; ++f) {
                                perfopt_bot_late_set_frame(f);
                                fn_trig(t_loc2, 1.0f, 1u);
                                if ((f % 3u) == 0u) {
                                    fn_trig(t_obs, 1.0f, 1u); /* should always execute & never poison g_trig_hook.local */
                                }
                            }
                            /* t_loc2 executes on f=300,307 (2x), t_obs executes on f=300,303,306,309,312 (5x) => total 7 */
                            if (g_mock_trig_calls != 7 || perfopt_trig_budget_hook_get_local_player() != t_loc2) {
                                printf("BOT_LATE_TEST_FAIL: trig ObservedPlayer isolation expected 7 calls (got=%d)\n", g_mock_trig_calls);
                                static_fails++;
                            }
                            perfopt_trig_budget_hook_set_local_player(0u);
                        }
                        perfopt_trig_budget_hook_set_local_half_rate(1);
                        printf("TRIG_LOCAL_STATIC_TEST_FAILS=%d\n", static_fails);
                        bot_late_fails += static_fails;
                    }

                    perfopt_trig_budget_hook_set_enabled(0);
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 2u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_trig(t_occ, 2.0f, 0u);
                    }
                    if (g_mock_trig_calls != 2) {
                        printf("BOT_LATE_TEST_FAIL: trig disabled expected 2/2 calls (calls=%d)\n", g_mock_trig_calls);
                        bot_late_fails++;
                    }

                    perfopt_trig_budget_hook_uninstall();
                    perfopt_bot_late_clear_bots();
                    perfopt_bot_late_set_frame(0u);
                    if (memcmp(trig_fn, orig_trig10, 10u) != 0 || perfopt_trig_budget_hook_is_installed() != 0) {
                        printf("BOT_LATE_TEST_FAIL: trig uninstall restore\n");
                        bot_late_fails++;
                    }
                }
            }

            /* 14B-1: DirectApplyMotion motion-accumulating budgeter unit tests */
            {
                SYSTEM_INFO si;
                GetSystemInfo(&si);
                const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
                const uintptr_t tgt_page = (uintptr_t)mock_direct_apply_motion & ~(gran - 1u);
                uint8_t* mpage = NULL;
                for (uintptr_t d = gran; d <= 0x40000000ULL; d += gran) {
                    mpage = (uint8_t*)VirtualAlloc((LPVOID)(tgt_page - d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                    if (mpage != NULL) break;
                    mpage = (uint8_t*)VirtualAlloc((LPVOID)(tgt_page + d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                    if (mpage != NULL) break;
                }
                if (mpage == NULL) {
                    printf("BOT_LATE_TEST_FAIL: motion alloc page\n");
                    bot_late_fails++;
                } else {
                    memset(mpage, 0xCC, 4096u);
                    uintptr_t* mvt = (uintptr_t*)calloc(0x100, sizeof(uintptr_t));
                    mvt[0x368 / 8] = (uintptr_t)&mock_direct_apply_motion;
                    mvt[0x370 / 8] = 0xCAFE112233445566ULL;

                    typedef struct FakeMc {
                        uintptr_t vtable;       /* +0x000 */
                        uint8_t pad0[0x58];     /* +0x008..+0x5F */
                        uintptr_t player;       /* +0x060 */
                        uint8_t pad1[0x364 - 0x68];
                        float mot[3];           /* +0x364..+0x36F */
                        float dt;               /* +0x370 */
                    } FakeMc;

                    uint8_t* mc_buf1 = (uint8_t*)calloc(1, 0x400);
                    uint8_t* mc_buf2 = (uint8_t*)calloc(1, 0x400);
                    *(uintptr_t*)(mc_buf1) = (uintptr_t)mvt;
                    *(uintptr_t*)(mc_buf2) = (uintptr_t)mvt;

                    /* Emit exact Player.LateUpdate+0xC0..+0xFC snippet in mpage+0xA0 */
                    uint8_t* q = mpage;
                    *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x58u; /* sub rsp, 0x58 (rsp%16==0) */
                    while ((q - mpage) < 0xA0) *q++ = 0x90u;
                    *q++ = 0x4Cu; *q++ = 0x8Bu; *q++ = 0x09u;             /* mov r9, [rcx] */
                    uint8_t* patch_seq = q;
                    *q++ = 0x49u; *q++ = 0x8Bu; *q++ = 0x81u; uint32_t s1 = 0x368u; memcpy(q, &s1, 4); q += 4;
                    *q++ = 0x4Du; *q++ = 0x8Bu; *q++ = 0x89u; uint32_t s2 = 0x370u; memcpy(q, &s2, 4); q += 4;
                    *q++ = 0xF3u; *q++ = 0x0Fu; *q++ = 0x10u; *q++ = 0x91u; uint32_t dtoff = 0x370u; memcpy(q, &dtoff, 4); q += 4;
                    *q++ = 0x48u; *q++ = 0x8Du; *q++ = 0x54u; *q++ = 0x24u; *q++ = 0x30u; /* lea rdx, [rsp+0x30] */
                    *q++ = 0xFFu; *q++ = 0xD0u;                           /* call rax */
                    *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x58u;
                    *q++ = 0xC3u;
                    uint8_t orig_mot29[29];
                    memcpy(orig_mot29, patch_seq, 29u);
                    FlushInstructionCache(GetCurrentProcess(), mpage, (SIZE_T)(q - mpage));

                    if (perfopt_motion_hook_install((uintptr_t)mpage, 0x90u, 0xE0u, 0x60, 0x364, 0x370) != 1
                        || perfopt_motion_hook_is_installed() != 1
                        || perfopt_motion_hook_is_enabled() != 1)
                    {
                        printf("BOT_LATE_TEST_FAIL: motion install\n");
                        bot_late_fails++;
                    } else {
                        typedef void (*MotFn)(uintptr_t);
                        MotFn fn_mot = (MotFn)(uintptr_t)mpage;
                        const uintptr_t p_occ_gt8 = 0x2000001000ULL; /* AI | OCC | GT8 (bucket 0) */
                        const uintptr_t p_cbt_gt8 = 0x2000002000ULL; /* AI | OCC | GT8 | CBT (bucket 1) */
                        const uintptr_t p_vis_gt8 = 0x2000003000ULL; /* AI | GT8 (bucket 2) */
                        const uintptr_t p_occ_le8 = 0x2000004000ULL; /* AI | OCC (bucket 3) */
                        const uintptr_t p_local   = 0x2000009000ULL; /* not in table => local player */
                        uintptr_t mp_arr[4] = { p_occ_gt8, p_cbt_gt8, p_vis_gt8, p_occ_le8 };
                        uint8_t   mf_arr[4] = { 13u, 15u, 12u, 9u }; /* 8|4|1, 8|4|2|1, 8|4, 8|1 */
                        perfopt_bot_late_sync_bots(4, mp_arr, mf_arr);
                        perfopt_motion_hook_set_skip_combat(1);

                        /* 1) Occluded patrol >8m: skips frames 1,2,3; flushes exact sum on frame 4 */
                        g_mock_motion_calls = 0; g_mock_motion_sum_x = 0; g_mock_motion_sum_y = 0; g_mock_motion_sum_z = 0; g_mock_motion_sum_dt = 0;
                        *(uintptr_t*)(mc_buf1 + 0x60) = p_occ_gt8;
                        for (uint32_t f = 1u; f <= 4u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            *(float*)(mc_buf1 + 0x364) = 0.01f * (float)f;
                            *(float*)(mc_buf1 + 0x368) = -0.02f;
                            *(float*)(mc_buf1 + 0x36C) = 0.03f;
                            *(float*)(mc_buf1 + 0x370) = 0.010f;
                            fn_mot((uintptr_t)mc_buf1);
                        }
                        uint64_t msk = 0, mex = 0, mfl = 0; uintptr_t ms = 0;
                        perfopt_motion_hook_get_stats(&msk, &mex, &mfl, &ms);
                        if (g_mock_motion_calls != 1 || msk != 3 || mfl != 1
                            || fabsf(g_mock_motion_sum_x - 0.10f) > 1e-4f
                            || fabsf(g_mock_motion_sum_y + 0.08f) > 1e-4f
                            || fabsf(g_mock_motion_sum_z - 0.12f) > 1e-4f
                            || fabsf(g_mock_motion_sum_dt - 0.040f) > 1e-4f
                            || g_mock_motion_last_mi != 0xCAFE112233445566ULL)
                        {
                            printf("BOT_LATE_TEST_FAIL: motion flush sum (calls=%d sk=%llu fl=%llu sx=%.3f sdt=%.3f)\n",
                                g_mock_motion_calls, (unsigned long long)msk, (unsigned long long)mfl, g_mock_motion_sum_x, g_mock_motion_sum_dt);
                            bot_late_fails++;
                        }

                        /* 2) Visible / <=8m / LocalPlayer run 100%, never accumulate */
                        g_mock_motion_calls = 0;
                        uintptr_t full_rate[3] = { p_vis_gt8, p_occ_le8, p_local };
                        for (int k = 0; k < 3; ++k) {
                            *(uintptr_t*)(mc_buf2 + 0x60) = full_rate[k];
                            for (uint32_t f = 1u; f <= 4u; ++f) {
                                perfopt_bot_late_set_frame(f);
                                *(float*)(mc_buf2 + 0x364) = 0.01f; *(float*)(mc_buf2 + 0x368) = 0; *(float*)(mc_buf2 + 0x36C) = 0; *(float*)(mc_buf2 + 0x370) = 0.01f;
                                fn_mot((uintptr_t)mc_buf2);
                            }
                        }
                        if (g_mock_motion_calls != 12) {
                            printf("BOT_LATE_TEST_FAIL: motion full-rate expected 12 calls (got=%d)\n", g_mock_motion_calls);
                            bot_late_fails++;
                        }

                        /* 3) 0-frame wakeup flush when bot turns visible mid-stride */
                        g_mock_motion_calls = 0; g_mock_motion_sum_x = 0; g_mock_motion_sum_dt = 0;
                        *(uintptr_t*)(mc_buf1 + 0x60) = p_occ_gt8;
                        perfopt_bot_late_set_frame(1u);
                        *(float*)(mc_buf1 + 0x364) = 0.05f; *(float*)(mc_buf1 + 0x370) = 0.010f;
                        fn_mot((uintptr_t)mc_buf1); /* skipped */
                        uint8_t mf_wake[4] = { 12u, 15u, 12u, 9u }; /* p_occ_gt8 now visible */
                        perfopt_bot_late_sync_bots(4, mp_arr, mf_wake);
                        perfopt_bot_late_set_frame(2u);
                        *(float*)(mc_buf1 + 0x364) = 0.02f; *(float*)(mc_buf1 + 0x370) = 0.010f;
                        fn_mot((uintptr_t)mc_buf1); /* immediate flush! */
                        if (g_mock_motion_calls != 1 || fabsf(g_mock_motion_sum_x - 0.07f) > 1e-4f || fabsf(g_mock_motion_sum_dt - 0.020f) > 1e-4f) {
                            printf("BOT_LATE_TEST_FAIL: motion 0-frame wakeup flush (calls=%d sx=%.3f)\n", g_mock_motion_calls, g_mock_motion_sum_x);
                            bot_late_fails++;
                        }

                        /* 4) Safety caps: >=0.055s dt OR >=0.60m total displacement force immediate flush */
                        perfopt_bot_late_sync_bots(4, mp_arr, mf_arr);
                        g_mock_motion_calls = 0; g_mock_motion_sum_x = 0; g_mock_motion_sum_dt = 0;
                        *(uintptr_t*)(mc_buf1 + 0x60) = p_occ_gt8;
                        perfopt_bot_late_set_frame(1u);
                        *(float*)(mc_buf1 + 0x364) = 0.02f; *(float*)(mc_buf1 + 0x370) = 0.030f;
                        fn_mot((uintptr_t)mc_buf1); /* skipped (acc_dt=0.030) */
                        perfopt_bot_late_set_frame(2u);
                        *(float*)(mc_buf1 + 0x364) = 0.02f; *(float*)(mc_buf1 + 0x370) = 0.030f;
                        fn_mot((uintptr_t)mc_buf1); /* total_dt=0.060 >= 0.055 -> immediate flush! */
                        if (g_mock_motion_calls != 1 || fabsf(g_mock_motion_sum_dt - 0.060f) > 1e-4f) {
                            printf("MOTION_HOOK_TEST_FAIL: dt cap flush (calls=%d sdt=%.3f)\n", g_mock_motion_calls, g_mock_motion_sum_dt);
                            bot_late_fails++;
                        }
                        g_mock_motion_calls = 0; g_mock_motion_sum_x = 0;
                        perfopt_bot_late_set_frame(1u);
                        *(float*)(mc_buf1 + 0x364) = 0.40f; *(float*)(mc_buf1 + 0x370) = 0.010f;
                        fn_mot((uintptr_t)mc_buf1); /* skipped (acc_x=0.40) */
                        perfopt_bot_late_set_frame(2u);
                        *(float*)(mc_buf1 + 0x364) = 0.40f; *(float*)(mc_buf1 + 0x370) = 0.010f;
                        fn_mot((uintptr_t)mc_buf1); /* total_x=0.80 >= 0.60m -> immediate flush! */
                        if (g_mock_motion_calls != 1 || fabsf(g_mock_motion_sum_x - 0.80f) > 1e-4f) {
                            printf("MOTION_HOOK_TEST_FAIL: dist cap flush (calls=%d sx=%.3f)\n", g_mock_motion_calls, g_mock_motion_sum_x);
                            bot_late_fails++;
                        }

                        /* 5) Occluded combat 1/2 when skip_combat=1, 100% when skip_combat=0; disable drains pending */
                        *(uintptr_t*)(mc_buf1 + 0x60) = p_cbt_gt8;
                        g_mock_motion_calls = 0;
                        for (uint32_t f = 0u; f < 4u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            *(float*)(mc_buf1 + 0x364) = 0.01f; *(float*)(mc_buf1 + 0x370) = 0.01f;
                            fn_mot((uintptr_t)mc_buf1);
                        }
                        if (g_mock_motion_calls != 2) {
                            printf("BOT_LATE_TEST_FAIL: motion combat 1/2 expected 2/4 (got=%d)\n", g_mock_motion_calls);
                            bot_late_fails++;
                        }
                        perfopt_motion_hook_set_skip_combat(0);
                        g_mock_motion_calls = 0;
                        for (uint32_t f = 0u; f < 4u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            fn_mot((uintptr_t)mc_buf1);
                        }
                        if (g_mock_motion_calls != 4) {
                            printf("BOT_LATE_TEST_FAIL: motion skip_combat=0 expected 4/4 (got=%d)\n", g_mock_motion_calls);
                            bot_late_fails++;
                        }
                        /* Accumulate on p_occ_gt8 then disable -> pending drains, then fast-path do_orig runs */
                        *(uintptr_t*)(mc_buf1 + 0x60) = p_occ_gt8;
                        perfopt_bot_late_set_frame(1u);
                        g_mock_motion_calls = 0; g_mock_motion_sum_x = 0;
                        *(float*)(mc_buf1 + 0x364) = 0.04f; *(float*)(mc_buf1 + 0x370) = 0.01f;
                        fn_mot((uintptr_t)mc_buf1); /* pending */
                        perfopt_motion_hook_set_enabled(0);
                        *(float*)(mc_buf1 + 0x364) = 0.03f; *(float*)(mc_buf1 + 0x370) = 0.01f;
                        fn_mot((uintptr_t)mc_buf1); /* drains 0.04+0.03=0.07 */
                        *(float*)(mc_buf1 + 0x364) = 0.05f; *(float*)(mc_buf1 + 0x370) = 0.01f;
                        fn_mot((uintptr_t)mc_buf1); /* fast-path do_orig 0.05 */
                        if (g_mock_motion_calls != 2 || fabsf(g_mock_motion_sum_x - 0.12f) > 1e-4f) {
                            printf("BOT_LATE_TEST_FAIL: motion disable drain (calls=%d sx=%.3f)\n", g_mock_motion_calls, g_mock_motion_sum_x);
                            bot_late_fails++;
                        }

                        perfopt_motion_hook_uninstall();
                        perfopt_bot_late_clear_bots();
                        perfopt_bot_late_set_frame(0u);
                        if (memcmp(patch_seq, orig_mot29, 29u) != 0 || perfopt_motion_hook_is_installed() != 0) {
                            printf("BOT_LATE_TEST_FAIL: motion uninstall restore\n");
                            bot_late_fails++;
                        }
                    }
                    free(mvt); free(mc_buf1); free(mc_buf2);
                    VirtualFree(mpage, 0, MEM_RELEASE);
                }
            }
            printf("MOTION_HOOK_TEST_FAILS=%d\n", bot_late_fails);

            /* 14B-2: Player.VisualPass 18-byte prologue budgeter unit tests */
            int vpass_fails = 0;
            {
                uint8_t* vp_fn = page + 512u;
                uint8_t* q = vp_fn;
                *q++ = 0x40u; *q++ = 0x55u;                                                       /* push rbp */
                *q++ = 0x57u;                                                                     /* push rdi */
                *q++ = 0x48u; *q++ = 0x8Du; *q++ = 0xACu; *q++ = 0x24u;
                int32_t lea_d = -0x88; memcpy(q, &lea_d, 4); q += 4;                              /* lea rbp, [rsp-0x88] */
                *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xECu;
                uint32_t sub_d = 0x188u; memcpy(q, &sub_d, 4); q += 4;                            /* sub rsp, 0x188 */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xF9u;                                         /* mov rdi, rcx */
                *q++ = 0x48u; *q++ = 0xB8u;
                const uintptr_t vp_cb = (uintptr_t)&mock_vpass_cb;
                memcpy(q, &vp_cb, sizeof(uintptr_t)); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u;                                                       /* call rax */
                *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xC4u; memcpy(q, &sub_d, 4); q += 4;           /* add rsp, 0x188 */
                *q++ = 0x5Fu;                                                                     /* pop rdi */
                *q++ = 0x5Du;                                                                     /* pop rbp */
                *q++ = 0xC3u;                                                                     /* ret */
                uint8_t orig_vp18[18];
                memcpy(orig_vp18, vp_fn, 18u);
                FlushInstructionCache(GetCurrentProcess(), vp_fn, (SIZE_T)(q - vp_fn));

                if (perfopt_vpass_hook_install((uintptr_t)vp_fn) != 1
                    || perfopt_vpass_hook_is_installed() != 1
                    || perfopt_vpass_hook_is_enabled() != 1)
                {
                    printf("VPASS_HOOK_TEST_FAIL: vpass install\n");
                    vpass_fails++;
                } else {
                    typedef void (*VPassTestFn)(uintptr_t);
                    VPassTestFn fn_vp = (VPassTestFn)(uintptr_t)vp_fn;

                    const uintptr_t vp_occ = 0x3000001000ULL; /* AI|OCC|GT8 (1/4) */
                    const uintptr_t vp_cbt = 0x3000002000ULL; /* AI|OCC|GT8|CBT (full) */
                    const uintptr_t vp_vis = 0x3000003000ULL; /* AI|GT8 (full) */
                    const uintptr_t vp_loc = 0x3000009000ULL; /* local player (full) */
                    uintptr_t vpp[3] = { vp_occ, vp_cbt, vp_vis };
                    uint8_t   vpf[3] = { 13u, 15u, 12u };
                    perfopt_bot_late_sync_bots(3, vpp, vpf);

                    g_mock_vpass_calls = 0;
                    for (uint32_t f = 0u; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_vp(vp_occ);
                    }
                    if (g_mock_vpass_calls != 2 || g_mock_vpass_last_player != vp_occ) {
                        printf("VPASS_HOOK_TEST_FAIL: vpass occ 1/4 expected 2/8 (calls=%d)\n", g_mock_vpass_calls);
                        vpass_fails++;
                    }

                    g_mock_vpass_calls = 0;
                    for (uint32_t f = 0u; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        fn_vp(vp_cbt);
                        fn_vp(vp_vis);
                        fn_vp(vp_loc);
                    }
                    if (g_mock_vpass_calls != 24) {
                        printf("VPASS_HOOK_TEST_FAIL: vpass combat/vis/local expected 24 (calls=%d)\n", g_mock_vpass_calls);
                        vpass_fails++;
                    }

                    perfopt_vpass_hook_uninstall();
                    perfopt_bot_late_clear_bots();
                    perfopt_bot_late_set_frame(0u);
                    if (memcmp(vp_fn, orig_vp18, 18u) != 0 || perfopt_vpass_hook_is_installed() != 0) {
                        printf("VPASS_HOOK_TEST_FAIL: vpass uninstall restore\n");
                        vpass_fails++;
                    }
                }
            }
            printf("VPASS_HOOK_TEST_FAILS=%d\n", vpass_fails);
            bot_late_fails += vpass_fails;

            /* 15A: EnqueueLocalSceneIkPlayer (6B prologue) & FBBIKUpdate (13B prologue) unit tests */
            int ik_fails = 0;
            {
                const uintptr_t ik_cb_addr = (uintptr_t)&mock_ik_cb;
                uint8_t* ik_fn = page + 1024u;
                uint8_t* q = ik_fn;
                *q++ = 0x40u; *q++ = 0x53u;                         /* push rbx */
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x30u; /* sub rsp, 0x30 */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;           /* mov rbx, rcx */
                *q++ = 0x48u; *q++ = 0xB8u; memcpy(q, &ik_cb_addr, 8); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u;                         /* call rax */
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u;
                *q++ = 0x5Bu; *q++ = 0xC3u;
                uint8_t orig_ik6[6]; memcpy(orig_ik6, ik_fn, 6u);

                uint8_t* fb_fn = page + 1280u;
                q = fb_fn;
                *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x10u; /* mov [rsp+0x10], rbx */
                *q++ = 0x57u;                                                         /* push rdi */
                *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xECu;
                uint32_t sub_c0 = 0xC0u; memcpy(q, &sub_c0, 4); q += 4;               /* sub rsp, 0xC0 */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;                             /* mov rbx, rcx */
                *q++ = 0x48u; *q++ = 0xB8u; memcpy(q, &ik_cb_addr, 8); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x9Cu; *q++ = 0x24u;
                uint32_t rbx_off = 0xD8u; memcpy(q, &rbx_off, 4); q += 4;             /* mov rbx, [rsp+0xD8] */
                *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xC4u; memcpy(q, &sub_c0, 4); q += 4;
                *q++ = 0x5Fu; *q++ = 0xC3u;
                uint8_t orig_fb13[13]; memcpy(orig_fb13, fb_fn, 13u);
                FlushInstructionCache(GetCurrentProcess(), page + 1024u, 512u);

                typedef void (*IkFn)(uintptr_t, float);
                const uintptr_t p_occ = 0x4000001000ULL;
                const uintptr_t p_vis = 0x4000002000ULL;
                const uintptr_t p_loc = 0x4000009000ULL;
                uintptr_t ipa[2] = { p_occ, p_vis };
                uint8_t   ifa[2] = { 9u, 8u }; /* AI|OCC vs AI visible */
                perfopt_bot_late_sync_bots(2, ipa, ifa);

                if (perfopt_ik_batch_hook_install((uintptr_t)ik_fn) != 1) {
                    printf("IK_HOOK_TEST_FAIL: ik_batch install\n"); ik_fails++;
                } else {
                    IkFn f_ik = (IkFn)(uintptr_t)ik_fn;
                    g_mock_ik_calls = 0;
                    for (uint32_t f = 0; f < 4u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_ik(p_occ, 15.0f);  /* 0/4 */
                        f_ik(p_loc, 50.0f);  /* 4/4 */
                        f_ik(p_vis, 7.0f);   /* 4/4 <=8m */
                    }
                    if (g_mock_ik_calls != 8 || fabsf(g_mock_ik_last_dist - 7.0f) > 1e-4f) {
                        printf("IK_HOOK_TEST_FAIL: ik_batch occ/loc/near (calls=%d dist=%.2f)\n", g_mock_ik_calls, g_mock_ik_last_dist);
                        ik_fails++;
                    }
                    g_mock_ik_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_ik(p_vis, 15.0f); /* visible mid 8..20m -> 100% full rate (8/8) */
                    }
                    if (g_mock_ik_calls != 8 || fabsf(g_mock_ik_last_dist - 15.0f) > 1e-4f) {
                        printf("IK_HOOK_TEST_FAIL: ik_batch visible mid expected 8/8 (calls=%d)\n", g_mock_ik_calls);
                        ik_fails++;
                    }
                    g_mock_ik_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_ik(p_vis, 25.0f); /* visible far >20m -> 100% full rate (8/8) */
                    }
                    if (g_mock_ik_calls != 8 || fabsf(g_mock_ik_last_dist - 25.0f) > 1e-4f) {
                        printf("IK_HOOK_TEST_FAIL: ik_batch visible far expected 8/8 (calls=%d)\n", g_mock_ik_calls);
                        ik_fails++;
                    }
                    perfopt_ik_batch_hook_uninstall();
                    if (memcmp(ik_fn, orig_ik6, 6u) != 0 || perfopt_ik_batch_hook_is_installed() != 0) {
                        printf("IK_HOOK_TEST_FAIL: ik_batch uninstall\n"); ik_fails++;
                    }
                }

                if (perfopt_fbbik_hook_install((uintptr_t)fb_fn) != 1) {
                    printf("IK_HOOK_TEST_FAIL: fbbik install\n"); ik_fails++;
                } else {
                    IkFn f_fb = (IkFn)(uintptr_t)fb_fn;
                    g_mock_ik_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_fb(p_occ, 5.0f);   /* 0/8 */
                        f_fb(p_vis, 35.0f);  /* visible AI 100% -> 8/8 */
                        f_fb(p_loc, 35.0f);  /* 8/8 */
                    }
                    if (g_mock_ik_calls != 16 || fabsf(g_mock_ik_last_dist - 35.0f) > 1e-4f) {
                        uint64_t fsk = 0, fex = 0; uintptr_t fst = 0;
                        perfopt_fbbik_hook_get_stats(&fsk, &fex, &fst);
                        printf("IK_HOOK_TEST_FAIL: fbbik expected 16 (calls=%d dist=%.2f sk=%llu ex=%llu)\n",
                            g_mock_ik_calls, g_mock_ik_last_dist, (unsigned long long)fsk, (unsigned long long)fex);
                        ik_fails++;
                    }
                    perfopt_fbbik_hook_uninstall();
                    if (memcmp(fb_fn, orig_fb13, 13u) != 0 || perfopt_fbbik_hook_is_installed() != 0) {
                        printf("IK_HOOK_TEST_FAIL: fbbik uninstall\n"); ik_fails++;
                    }
                }
                perfopt_bot_late_clear_bots();
                perfopt_bot_late_set_frame(0u);
            }
            printf("IK_TIER_HOOK_TEST_FAILS=%d\n", ik_fails);
            bot_late_fails += ik_fails;

            /* 15B: ShootData.CheckFriendlyFire 15B prologue cache unit tests */
            int ff_fails = 0;
            {
                const uintptr_t ff_cb_addr = (uintptr_t)&mock_ff_cb;
                uint8_t* ff_fn = page + 1536u;
                uint8_t* q = ff_fn;
                static const uint8_t kFfSig[15] = {
                    0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,
                    0x48u, 0x89u, 0x74u, 0x24u, 0x10u,
                    0x57u,
                    0x48u, 0x83u, 0xECu, 0x40u
                };
                memcpy(q, kFfSig, 15u); q += 15u;
                *q++ = 0x48u; *q++ = 0xB8u; memcpy(q, &ff_cb_addr, 8); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u; /* call mock_ff_cb */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x50u; /* mov rbx, [rsp+0x50] */
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x74u; *q++ = 0x24u; *q++ = 0x58u; /* mov rsi, [rsp+0x58] */
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x40u;             /* add rsp, 0x40 */
                *q++ = 0x5Fu; *q++ = 0xC3u;
                uint8_t orig_ff15[15]; memcpy(orig_ff15, ff_fn, 15u);
                FlushInstructionCache(GetCurrentProcess(), ff_fn, (SIZE_T)(q - ff_fn));

                if (perfopt_ff_hook_install((uintptr_t)ff_fn) != 1 || perfopt_ff_hook_is_installed() != 1) {
                    printf("FF_HOOK_TEST_FAIL: install\n"); ff_fails++;
                } else {
                    typedef uint8_t (*FfFn)(uintptr_t, const float*, const float*, uintptr_t);
                    FfFn f_ff = (FfFn)(uintptr_t)ff_fn;
                    const uintptr_t selfA = 0x5000001234ULL;
                    float from[3] = { 1.0f, 1.5f, 2.0f };
                    float to[3]   = { 20.0f, 1.5f, 5.0f };
                    g_mock_ff_calls = 0; g_mock_ff_ret = 1;
                    perfopt_ff_hook_set_max_age(3);
                    perfopt_ff_hook_set_frame(100);

                    uint8_t r0 = f_ff(selfA, from, to, 0); /* miss -> calls=1, res=1 */
                    perfopt_ff_hook_set_frame(102);
                    float from2[3] = { 1.20f, 1.5f, 2.0f };
                    float to2[3]   = { 20.30f, 1.5f, 5.0f };
                    uint8_t r1 = f_ff(selfA, from2, to2, 0); /* hit within 0.25/0.35m & 2f -> calls=1, res=1 */
                    if (r0 != 1 || r1 != 1 || g_mock_ff_calls != 1 || g_mock_ff_last_self != selfA) {
                        printf("FF_HOOK_TEST_FAIL: cache hit (r0=%u r1=%u calls=%d)\n", r0, r1, g_mock_ff_calls);
                        ff_fails++;
                    }

                    /* Move >0.25m on from -> miss */
                    from2[0] = 1.40f;
                    g_mock_ff_ret = 0;
                    uint8_t r2 = f_ff(selfA, from2, to2, 0); /* miss -> calls=2, res=0 */
                    /* Age >3f -> miss */
                    perfopt_ff_hook_set_frame(106);
                    uint8_t r3 = f_ff(selfA, from2, to2, 0); /* miss -> calls=3 */
                    /* Disabled -> bypass */
                    perfopt_ff_hook_set_enabled(0);
                    uint8_t r4 = f_ff(selfA, from2, to2, 0); /* bypass -> calls=4 */
                    if (r2 != 0 || r3 != 0 || r4 != 0 || g_mock_ff_calls != 4) {
                        printf("FF_HOOK_TEST_FAIL: miss/age/disable (calls=%d)\n", g_mock_ff_calls);
                        ff_fails++;
                    }

                    /* Cross-frame result == 0 ("clear to shoot") must NOT be reused across frames; same-frame dedup works and sync_fn runs once per miss frame. */
                    perfopt_ff_hook_set_enabled(1);
                    g_mock_ff_ret = 0;
                    g_mock_ff_sync_calls = 0;
                    perfopt_ff_hook_set_sync_fn((uintptr_t)&mock_ff_sync_cb, 0x1111ULL);
                    perfopt_ff_hook_set_max_age(2);
                    perfopt_ff_cache_reset();
                    perfopt_ff_hook_set_frame(200);
                    g_mock_ff_calls = 0;
                    uint8_t c0 = f_ff(selfA, from, to, 0); /* miss -> calls=1, sync=1 */
                    uint8_t c1 = f_ff(selfA, from, to, 0); /* same-frame clear -> hit, calls=1, sync=1 */
                    perfopt_ff_hook_set_frame(201);
                    uint8_t c2 = f_ff(selfA, from, to, 0); /* next frame clear -> MUST miss, calls=2, sync=2 */
                    uint8_t c3 = f_ff(selfA, from, to, 0); /* same frame 201 -> hit, calls=2, sync=2 */
                    perfopt_ff_hook_set_sync_fn(0u, 0u);
                    if (c0 != 0 || c1 != 0 || c2 != 0 || c3 != 0 || g_mock_ff_calls != 2 || g_mock_ff_sync_calls != 2) {
                        printf("FF_HOOK_TEST_FAIL: clear-0frame/sync (c=(%u,%u,%u,%u) calls=%d sync=%d)\n",
                            c0, c1, c2, c3, g_mock_ff_calls, g_mock_ff_sync_calls);
                        ff_fails++;
                    }

                    perfopt_ff_hook_uninstall();
                    if (memcmp(ff_fn, orig_ff15, 15u) != 0 || perfopt_ff_hook_is_installed() != 0) {
                        printf("FF_HOOK_TEST_FAIL: uninstall\n"); ff_fails++;
                    }
                }

                /* MuzzleGuard + 3-Gate Barrel & Analytic Capsule Guard sub-test */
                {
                    uint8_t* mg_page = (uint8_t*)VirtualAlloc(NULL, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                    if (mg_page == NULL) {
                        printf("FF_HOOK_TEST_FAIL: mg_page alloc\n"); ff_fails++;
                    } else {
                        memset(mg_page, 0xCC, 4096u);
                        const uintptr_t mg_cb_addr = (uintptr_t)&mock_mg_ff_cb;
                        uint8_t* mg_fn = mg_page + 0u;
                        uint8_t* qm = mg_fn;
                        memcpy(qm, kFfSig, 15u); qm += 15u;
                        *qm++ = 0x48u; *qm++ = 0xB8u; memcpy(qm, &mg_cb_addr, 8); qm += 8;
                        *qm++ = 0xFFu; *qm++ = 0xD0u;
                        *qm++ = 0x48u; *qm++ = 0x8Bu; *qm++ = 0x5Cu; *qm++ = 0x24u; *qm++ = 0x50u;
                        *qm++ = 0x48u; *qm++ = 0x8Bu; *qm++ = 0x74u; *qm++ = 0x24u; *qm++ = 0x58u;
                        *qm++ = 0x48u; *qm++ = 0x83u; *qm++ = 0xC4u; *qm++ = 0x40u;
                        *qm++ = 0x5Fu; *qm++ = 0xC3u;
                        uint8_t orig_mg15[15]; memcpy(orig_mg15, mg_fn, 15u);

                        /* ShootData.Shoot (10B prologue) mock */
                        const uintptr_t shoot_cb_addr = (uintptr_t)&mock_mg_shoot_cb;
                        uint8_t* shoot_fn = mg_page + 512u;
                        uint8_t* qs = shoot_fn;
                        *qs++ = 0x48u; *qs++ = 0x89u; *qs++ = 0x5Cu; *qs++ = 0x24u; *qs++ = 0x20u;
                        *qs++ = 0x57u;
                        *qs++ = 0x48u; *qs++ = 0x83u; *qs++ = 0xECu; *qs++ = 0x40u;
                        *qs++ = 0x48u; *qs++ = 0xB8u; memcpy(qs, &shoot_cb_addr, 8); qs += 8;
                        *qs++ = 0xFFu; *qs++ = 0xD0u;
                        *qs++ = 0x48u; *qs++ = 0x83u; *qs++ = 0xC4u; *qs++ = 0x40u;
                        *qs++ = 0x5Fu; *qs++ = 0xC3u;
                        uint8_t orig_shoot10[10]; memcpy(orig_shoot10, shoot_fn, 10u);

                        /* ShootData.ManualUpdate (13B prologue) mock */
                        const uintptr_t man_cb_addr = (uintptr_t)&mock_mg_manual_cb;
                        uint8_t* man_fn = mg_page + 1024u;
                        uint8_t* qn = man_fn;
                        *qn++ = 0x40u; *qn++ = 0x53u;
                        *qn++ = 0x48u; *qn++ = 0x83u; *qn++ = 0xECu; *qn++ = 0x30u;
                        *qn++ = 0x80u; *qn++ = 0x79u; *qn++ = 0x64u; *qn++ = 0x00u;
                        *qn++ = 0x48u; *qn++ = 0x8Bu; *qn++ = 0xD9u;
                        *qn++ = 0x48u; *qn++ = 0xB8u; memcpy(qn, &man_cb_addr, 8); qn += 8;
                        *qn++ = 0xFFu; *qn++ = 0xD0u;
                        *qn++ = 0x48u; *qn++ = 0x83u; *qn++ = 0xC4u; *qn++ = 0x30u;
                        *qn++ = 0x5Bu; *qn++ = 0xC3u;
                        uint8_t orig_man13[13]; memcpy(orig_man13, man_fn, 13u);
                        FlushInstructionCache(GetCurrentProcess(), mg_page, 2048u);

                        if (perfopt_ff_hook_install((uintptr_t)mg_fn) != 1
                            || perfopt_ff_aux_hooks_install((uintptr_t)shoot_fn, (uintptr_t)man_fn) != 1)
                        {
                            printf("FF_HOOK_TEST_FAIL: muzzle guard + aux install\n"); ff_fails++;
                        } else {
                            typedef uint8_t (*FfFn2)(uintptr_t, const float*, const float*, uintptr_t);
                            typedef uint8_t (*ShootFn2)(uintptr_t, uintptr_t);
                            typedef void (*ManFn2)(uintptr_t, uintptr_t);
                            FfFn2 f_mg = (FfFn2)(uintptr_t)mg_fn;
                            ShootFn2 f_sh = (ShootFn2)(uintptr_t)shoot_fn;
                            ManFn2 f_mn = (ManFn2)(uintptr_t)man_fn;

                            const uintptr_t ai_klass = 0xFEED000100001234ULL;
                            const uintptr_t pmc_klass = 0xFEED000100009999ULL;

                            /* Test 1: Legacy synthetic MouseLook + divergent AIFirearmController fallback */
                            {
                                MockMgTf wr_tf = { {0, 0}, 1u, { 1.0f, 1.5f, 0.0f } };
                                MockMgFc fc = { ai_klass, {0, 0}, (uintptr_t)&wr_tf, 0u, { 1.0f, 0.0f, 0.0f } };
                                MockMgPlayer pl = { {0, 0}, 1u, (uintptr_t)&fc, 0u, 1, 0u, 0u, 0u };
                                MockMgShootData sd = { {0, 0}, 0u, (uintptr_t)&pl, 0u, 0u };

                                perfopt_ff_hook_set_muzzle_guard(
                                    (int32_t)offsetof(MockMgShootData, player),
                                    (int32_t)offsetof(MockMgPlayer, hands_ctrl),
                                    (int32_t)offsetof(MockMgFc, weapon_root_tf),
                                    (int32_t)offsetof(MockMgPlayer, cached),
                                    0xFEED000000000001ULL,
                                    ai_klass,
                                    (uintptr_t)&mock_mg_mouselook, 0u,
                                    (uintptr_t)&mock_mg_get_pos, 0u,
                                    (uintptr_t)&mock_mg_get_wdir, 0u,
                                    (uintptr_t)&mock_mg_get_wdir, 0u);
                                perfopt_ff_cache_reset();
                                perfopt_ff_hook_set_frame(300);
                                g_mock_mg_mouselook_calls = 0;
                                g_mock_mg_ff_calls = 0;

                                float mg_from[3] = { 1.0f, 1.5f, 0.0f };
                                float mg_to[3]   = { 1.0f, 1.5f, 10.0f };
                                uint8_t blocked = f_mg((uintptr_t)&sd, mg_from, mg_to, 0);
                                uint64_t ref = 0, chk = 0, blk = 0;
                                perfopt_ff_hook_get_muzzle_stats(&ref, &chk, &blk);
                                if (blocked != 1u || g_mock_mg_mouselook_calls != 1 || ref != 1u || chk != 1u || blk != 1u
                                    || fabsf(wr_tf.pos.x - 1.20f) > 1e-4f || g_mock_mg_ff_calls != 1)
                                {
                                    printf("FF_HOOK_TEST_FAIL: legacy muzzle guard blk=%u ml=%d ref=%llu chk=%llu mblk=%llu ffc=%d\n",
                                        blocked, g_mock_mg_mouselook_calls,
                                        (unsigned long long)ref, (unsigned long long)chk, (unsigned long long)blk, g_mock_mg_ff_calls);
                                    ff_fails++;
                                }
                            }

                            /* Test 2: Full 3-Gate Config: PlayerBones.WeaponRoot lag recovery, point-blank/shoulder/behind-enemy/wall, Shoot() & ManualUpdate() */
                            {
                                MockMgBf shooter_pb_wr = { {0, 0}, { 0.0f, 1.40f, 0.0f } };
                                MockMgBf shooter_body = { {0, 0}, { 0.0f, 0.00f, 0.0f } };
                                MockMgPb shooter_pb = { {0, 0}, 1u, (uintptr_t)&shooter_pb_wr, (uintptr_t)&shooter_body, 0u };
                                /* Unparented fc->WeaponRoot lagged 0.80m behind PlayerBones.WeaponRoot before MouseLook(false) */
                                MockMgTf shooter_fc_wr = { {0, 0}, 1u, { 0.0f, 1.40f, -0.80f } };
                                MockMgBf shooter_fp = { {0, 0}, { 0.0f, 1.40f, -0.35f } };
                                MockMgFc shooter_fc = { ai_klass, {0, 0}, (uintptr_t)&shooter_fc_wr, (uintptr_t)&shooter_fp, { 0.0f, 0.0f, 1.0f } };
                                MockMgProfInfo sc_info = { {0, 0}, 4 }; /* Savage = 4 */
                                MockMgProf sc_prof = { {0, 0}, (uintptr_t)&sc_info };
                                MockMgProfInfo pmc_info = { {0, 0}, 1 }; /* Usec = 1 */
                                MockMgProf pmc_prof = { {0, 0}, (uintptr_t)&pmc_info };
                                const uintptr_t group5 = 0x55555000ULL;

                                /* Ally Scav */
                                MockMgBf ally_body = { {0, 0}, { 0.0f, 0.0f, 0.40f } };
                                MockMgBf ally_head = { {0, 0}, { 0.0f, 1.50f, 0.40f } };
                                MockMgPb ally_pb = { {0, 0}, 1u, 0u, (uintptr_t)&ally_body, (uintptr_t)&ally_head };
                                MockMgBotOwner ally_bot = { {0, 0}, 1u, 0u, group5 };
                                MockMgAiData ally_ai = { {0, 0}, (uintptr_t)&ally_bot };
                                MockMgPlayer ally_pl = { {0, 0}, 1u, 0u, 0u, {0u, 0u, 0u}, 2, (uintptr_t)&sc_prof, (uintptr_t)&ally_ai, (uintptr_t)&ally_pb };

                                /* GoalEnemy PMC at z=25m */
                                MockMgBf enemy_body = { {0, 0}, { 0.0f, 0.0f, 25.0f } };
                                MockMgPb enemy_pb = { {0, 0}, 1u, 0u, (uintptr_t)&enemy_body, 0u };
                                MockMgPlayer enemy_pl = { {ai_klass, 0}, 1u, 0u, 0u, {0u, 0u, 0u}, 99, (uintptr_t)&pmc_prof, 0u, (uintptr_t)&enemy_pb };

                                MockMgEnemy goal_enemy = { {0, 0}, (uintptr_t)&enemy_pl };
                                MockMgMem shooter_mem = { {0, 0}, (uintptr_t)&goal_enemy };
                                MockMgBotOwner shooter_bot = { {0, 0}, 1u, (uintptr_t)&shooter_mem, group5 };
                                MockMgAiData shooter_ai = { {0, 0}, (uintptr_t)&shooter_bot };
                                MockMgPlayer shooter_pl = { {ai_klass, 0}, 1u, (uintptr_t)&shooter_fc, 0u, {0u, 0u, 0u}, 1, (uintptr_t)&sc_prof, (uintptr_t)&shooter_ai, (uintptr_t)&shooter_pb };
                                (void)pmc_klass;

                                MockMgListArr alive_arr = { {0}, { (uintptr_t)&enemy_pl, (uintptr_t)&shooter_pl, (uintptr_t)&ally_pl } };
                                MockMgList alive_list = { {0, 0}, (uintptr_t)&alive_arr, 3 };
                                MockMgGw gw = { {0, 0}, 1u, (uintptr_t)&alive_list };
                                MockMgShootData sd = { {0, 0}, (uintptr_t)&shooter_bot, (uintptr_t)&shooter_pl, (uintptr_t)&gw, 0u };

                                PerfOptFfGuardConfig gcfg;
                                memset(&gcfg, 0, sizeof(gcfg));
                                gcfg.sd_owner_off = (int32_t)offsetof(MockMgShootData, owner);
                                gcfg.sd_player_off = (int32_t)offsetof(MockMgShootData, player);
                                gcfg.sd_gameworld_off = (int32_t)offsetof(MockMgShootData, gw);
                                gcfg.sd_shooting_off = (int32_t)offsetof(MockMgShootData, shooting);
                                gcfg.bot_memory_off = (int32_t)offsetof(MockMgBotOwner, memory);
                                gcfg.bot_group_off = (int32_t)offsetof(MockMgBotOwner, bots_group);
                                gcfg.mem_goal_enemy_off = (int32_t)offsetof(MockMgMem, goal_enemy);
                                gcfg.enemy_person_off = (int32_t)offsetof(MockMgEnemy, person);
                                gcfg.player_hands_off = (int32_t)offsetof(MockMgPlayer, hands_ctrl);
                                gcfg.player_is_dead_off = (int32_t)offsetof(MockMgPlayer, is_dead);
                                gcfg.player_id_off = (int32_t)offsetof(MockMgPlayer, player_id);
                                gcfg.player_profile_off = (int32_t)offsetof(MockMgPlayer, profile);
                                gcfg.player_aidata_off = (int32_t)offsetof(MockMgPlayer, aidata);
                                gcfg.player_bones_off = (int32_t)offsetof(MockMgPlayer, player_bones);
                                gcfg.profile_info_off = (int32_t)offsetof(MockMgProf, info);
                                gcfg.info_side_off = (int32_t)offsetof(MockMgProfInfo, side);
                                gcfg.aidata_bot_owner_off = (int32_t)offsetof(MockMgAiData, bot_owner);
                                gcfg.pb_weapon_root_off = (int32_t)offsetof(MockMgPb, weapon_root_bf);
                                gcfg.pb_body_tf_off = (int32_t)offsetof(MockMgPb, body_tf_bf);
                                gcfg.pb_head_tf_off = (int32_t)offsetof(MockMgPb, head_tf_bf);
                                gcfg.fc_weapon_root_off = (int32_t)offsetof(MockMgFc, weapon_root_tf);
                                gcfg.fc_fireport_off = (int32_t)offsetof(MockMgFc, fireport_bf);
                                gcfg.gw_alive_list_off = (int32_t)offsetof(MockMgGw, alive_list);
                                gcfg.list_items_off = (int32_t)offsetof(MockMgList, items);
                                gcfg.list_size_off = (int32_t)offsetof(MockMgList, size);
                                gcfg.array_first_off = (int32_t)offsetof(MockMgListArr, elems);
                                gcfg.cached_ptr_off = (int32_t)offsetof(MockMgPlayer, cached);
                                gcfg.wall_los_mask = 1;
                                gcfg.firearm_ctrl_klass = 0xFEED000000000001ULL;
                                gcfg.ai_firearm_ctrl_klass = ai_klass;
                                gcfg.mouselook_fn = (uintptr_t)&mock_mg_mouselook;
                                gcfg.tf_get_pos_fn = (uintptr_t)&mock_mg_get_pos;
                                gcfg.bf_get_pos_fn = (uintptr_t)&mock_mg_get_bf_pos;
                                gcfg.fc_get_wdir_fn = (uintptr_t)&mock_mg_get_wdir;
                                gcfg.ai_get_wdir_fn = (uintptr_t)&mock_mg_get_wdir;
                                gcfg.linecast_fn = (uintptr_t)&mock_mg_linecast;
                                gcfg.sd_end_shoot_fn = (uintptr_t)&mock_mg_end_shoot;

                                perfopt_ff_hook_set_guard_config(&gcfg);
                                perfopt_ff_cache_reset();

                                float f_from[3] = { 0.0f, 1.40f, 0.0f };
                                float f_to[3]   = { 0.0f, 1.00f, 25.0f };

                                /* 2a) Point-blank ally at z=0.40m (vanilla blind spot) + lagged fc_wr (0.80m) -> blocked! */
                                g_mock_mg_wall_blocked = 0;
                                g_mock_mg_ff_calls = 0;
                                perfopt_ff_hook_set_frame(400);
                                uint8_t r_pb = f_mg((uintptr_t)&sd, f_from, f_to, 0);
                                if (r_pb != 1u || g_mock_mg_ff_calls != 0 || fabsf(shooter_fc_wr.pos.z) > 1e-4f) {
                                    printf("FF_HOOK_TEST_FAIL: point-blank ally r=%u orig_calls=%d wrz=%.2f\n",
                                        r_pb, g_mock_mg_ff_calls, shooter_fc_wr.pos.z);
                                    ff_fails++;
                                }

                                /* 2b) Ally at 2.5m ahead while enemy at 25m -> blocked even if vanilla orig returns 0 */
                                ally_body.pos.z = 2.5f; ally_head.pos.z = 2.5f;
                                perfopt_ff_hook_set_frame(410);
                                if (f_mg((uintptr_t)&sd, f_from, f_to, 0) != 1u) {
                                    printf("FF_HOOK_TEST_FAIL: mid-ray ally 2.5m not blocked\n"); ff_fails++;
                                }

                                /* 2b2) High shot at head height (y=1.62m) on ally -> blocked by BodyTransform..Head capsule! */
                                {
                                    float f_high[3] = { 0.0f, 1.40f, 0.0f };
                                    float t_high[3] = { 0.0f, 2.00f, 8.0f };
                                    shooter_fc.wdir.y = 0.075f;
                                    ally_body.pos.y = 0.0f; ally_head.pos.y = 1.50f;
                                    perfopt_ff_hook_set_frame(415);
                                    if (f_mg((uintptr_t)&sd, f_high, t_high, 0) != 1u) {
                                        printf("FF_HOOK_TEST_FAIL: head-height shot not blocked\n"); ff_fails++;
                                    }
                                    shooter_fc.wdir.y = 0.0f;
                                }

                                /* 2c) Ally behind solid wall -> NOT blocked (wall_los_mask=1) */
                                g_mock_mg_wall_blocked = 1;
                                perfopt_ff_hook_set_frame(420);
                                if (f_mg((uintptr_t)&sd, f_from, f_to, 0) != 0u) {
                                    printf("FF_HOOK_TEST_FAIL: ally behind wall should not block\n"); ff_fails++;
                                }
                                g_mock_mg_wall_blocked = 0;

                                /* 2d) Parallel shoulder ally (x=0.45, z=0) & behind shooter (z=-0.40) -> NOT blocked */
                                ally_body.pos.x = 0.45f; ally_body.pos.z = 0.0f; ally_head.pos.x = 0.45f; ally_head.pos.z = 0.0f;
                                perfopt_ff_hook_set_frame(430);
                                if (f_mg((uintptr_t)&sd, f_from, f_to, 0) != 0u) {
                                    printf("FF_HOOK_TEST_FAIL: shoulder ally should not block\n"); ff_fails++;
                                }
                                ally_body.pos.x = 0.0f; ally_body.pos.z = -0.40f; ally_head.pos.x = 0.0f; ally_head.pos.z = -0.40f;
                                perfopt_ff_hook_set_frame(440);
                                if (f_mg((uintptr_t)&sd, f_from, f_to, 0) != 0u) {
                                    printf("FF_HOOK_TEST_FAIL: behind shooter ally should not block\n"); ff_fails++;
                                }

                                /* 2e) Ally behind GoalEnemy at z=30.0m -> NOT blocked */
                                ally_body.pos.x = 0.0f; ally_body.pos.z = 30.0f; ally_head.pos.x = 0.0f; ally_head.pos.z = 30.0f;
                                perfopt_ff_hook_set_frame(450);
                                if (f_mg((uintptr_t)&sd, f_from, f_to, 0) != 0u) {
                                    printf("FF_HOOK_TEST_FAIL: ally behind enemy should not block\n"); ff_fails++;
                                }

                                /* 2f) Direct ShootData.Shoot() (Gate 2) & mid-burst ShootData.ManualUpdate() (Gate 3) */
                                ally_body.pos.z = 3.0f; ally_head.pos.z = 3.0f;
                                g_mock_mg_shoot_calls = 0;
                                g_mock_mg_manual_calls = 0;
                                perfopt_ff_hook_set_frame(460);
                                uint8_t sh_ret = f_sh((uintptr_t)&sd, 0);
                                sd.shooting = 1u;
                                perfopt_ff_hook_set_frame(470);
                                f_mn((uintptr_t)&sd, 0);
                                uint64_t r2 = 0, c2 = 0, mb2 = 0, sw2 = 0, shb2 = 0, ma2 = 0;
                                perfopt_ff_hook_get_guard_stats(&r2, &c2, &mb2, &sw2, &shb2, &ma2);
                                if (sh_ret != 0u || g_mock_mg_shoot_calls != 0 || shb2 != 1u
                                    || sd.shooting != 0u || g_mock_mg_manual_calls != 0 || ma2 != 1u)
                                {
                                    printf("FF_HOOK_TEST_FAIL: aux gates sh_ret=%u sc=%d shb=%llu shooting=%u mc=%d ma=%llu\n",
                                        sh_ret, g_mock_mg_shoot_calls, (unsigned long long)shb2,
                                        sd.shooting, g_mock_mg_manual_calls, (unsigned long long)ma2);
                                    ff_fails++;
                                }
                            }

                            perfopt_ff_hook_set_guard_config(NULL);
                            perfopt_ff_hook_uninstall();
                            if (memcmp(mg_fn, orig_mg15, 15u) != 0
                                || memcmp(shoot_fn, orig_shoot10, 10u) != 0
                                || memcmp(man_fn, orig_man13, 13u) != 0)
                            {
                                printf("FF_HOOK_TEST_FAIL: muzzle guard + aux uninstall restore\n"); ff_fails++;
                            }

                            /* Test 3 (v0.32.0): Partial aux install (0, man_fn) for SAIN ShootData.Shoot yield */
                            if (perfopt_ff_hook_install((uintptr_t)mg_fn) != 1
                                || perfopt_ff_aux_hooks_install(0u, (uintptr_t)man_fn) != 1)
                            {
                                printf("FF_HOOK_TEST_FAIL: partial aux (0, man_fn) install\n"); ff_fails++;
                            } else {
                                uintptr_t sh_cave = 0u, mn_cave = 0u;
                                uint32_t sh_bytes = 0u, mn_bytes = 0u;
                                perfopt_ff_shoot_hook_get_cave(&sh_cave, &sh_bytes);
                                perfopt_ff_manual_hook_get_cave(&mn_cave, &mn_bytes);
                                if (sh_cave != 0u || sh_bytes != 0u || mn_cave == 0u || mn_bytes == 0u
                                    || memcmp(shoot_fn, orig_shoot10, 10u) != 0)
                                {
                                    printf("FF_HOOK_TEST_FAIL: partial aux cave/bytes sh=%llu mn=%llu\n",
                                        (unsigned long long)sh_cave, (unsigned long long)mn_cave);
                                    ff_fails++;
                                }
                                perfopt_ff_hook_uninstall();
                                if (memcmp(mg_fn, orig_mg15, 15u) != 0
                                    || memcmp(shoot_fn, orig_shoot10, 10u) != 0
                                    || memcmp(man_fn, orig_man13, 13u) != 0)
                                {
                                    printf("FF_HOOK_TEST_FAIL: partial aux uninstall restore\n"); ff_fails++;
                                }
                            }
                        }
                        VirtualFree(mg_page, 0, MEM_RELEASE);
                    }
                }
            }
            printf("FF_HOOK_TEST_FAILS=%d\n", ff_fails);
            bot_late_fails += ff_fails;

            /* Wave 2A.2: Player.ArmsLateUpdate 10B prologue budgeter + BotsController native hooks */
            int w2a_bots_arms_fails = 0;
            {
                /* 1) ArmsLateUpdate 10B prologue */
                uint8_t* arms_fn = page + 2048u;
                uint8_t* qa = arms_fn;
                *qa++ = 0x48u; *qa++ = 0x89u; *qa++ = 0x5Cu; *qa++ = 0x24u; *qa++ = 0x08u; /* mov [rsp+8], rbx */
                *qa++ = 0x57u;                                                            /* push rdi */
                *qa++ = 0x48u; *qa++ = 0x83u; *qa++ = 0xECu; *qa++ = 0x30u;              /* sub rsp, 0x30 */
                *qa++ = 0x48u; *qa++ = 0x8Bu; *qa++ = 0xD9u;                            /* mov rbx, rcx */
                *qa++ = 0x48u; *qa++ = 0xB8u;
                const uintptr_t arms_cb_addr = (uintptr_t)&mock_trig_cb;
                memcpy(qa, &arms_cb_addr, 8); qa += 8;
                *qa++ = 0xFFu; *qa++ = 0xD0u; /* call rax */
                *qa++ = 0x48u; *qa++ = 0x8Bu; *qa++ = 0x5Cu; *qa++ = 0x24u; *qa++ = 0x40u;
                *qa++ = 0x48u; *qa++ = 0x83u; *qa++ = 0xC4u; *qa++ = 0x30u;
                *qa++ = 0x5Fu; *qa++ = 0xC3u;
                uint8_t orig_arms10[10]; memcpy(orig_arms10, arms_fn, 10u);
                FlushInstructionCache(GetCurrentProcess(), arms_fn, (SIZE_T)(qa - arms_fn));

                if (perfopt_arms_late_hook_install((uintptr_t)arms_fn) != 1 || perfopt_arms_late_hook_is_installed() != 1) {
                    printf("W2A_ARMS_TEST_FAIL: install\n"); w2a_bots_arms_fails++;
                } else {
                    typedef void (*ArmsFn)(uintptr_t, float);
                    ArmsFn f_arms = (ArmsFn)(uintptr_t)arms_fn;
                    const uintptr_t a_occ_pat = 0x2000001000ULL;
                    const uintptr_t a_occ_cbt = 0x2000002000ULL;
                    const uintptr_t a_vis_gt8 = 0x2000003000ULL;
                    const uintptr_t a_vis_le8 = 0x2000004000ULL;
                    const uintptr_t a_local   = 0x2000005000ULL;
                    uintptr_t ap_arr[4] = { a_occ_pat, a_occ_cbt, a_vis_gt8, a_vis_le8 };
                    /* Flags: AI=8, >8m=4, COMBAT=2, OCCLUDED=1 */
                    uint8_t af_arr[4] = { (8u|1u), (8u|2u|1u), (8u|4u), 8u };
                    perfopt_bot_late_sync_bots(4, ap_arr, af_arr);
                    perfopt_arms_late_hook_set_enabled(1);

                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 16u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_arms(a_occ_pat, 0.01f); /* 1/8 => 2/16 */
                    }
                    if (g_mock_trig_calls != 2) {
                        printf("W2A_ARMS_TEST_FAIL: occ patrol expected 2/16 (got=%d)\n", g_mock_trig_calls);
                        w2a_bots_arms_fails++;
                    }
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_arms(a_occ_cbt, 0.01f); /* 1/4 => 2/8 */
                    }
                    if (g_mock_trig_calls != 2) {
                        printf("W2A_ARMS_TEST_FAIL: occ combat expected 2/8 (got=%d)\n", g_mock_trig_calls);
                        w2a_bots_arms_fails++;
                    }
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_arms(a_vis_gt8, 0.01f); /* visible >8m patrol 100% => 8/8 */
                    }
                    if (g_mock_trig_calls != 8) {
                        printf("W2A_ARMS_TEST_FAIL: vis >8m patrol expected 8/8 (got=%d)\n", g_mock_trig_calls);
                        w2a_bots_arms_fails++;
                    }
                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_arms(a_vis_le8, 0.01f); /* 100% => 8/8 */
                        f_arms(a_local, 0.01f);   /* 100% => 8/8 */
                    }
                    if (g_mock_trig_calls != 16) {
                        printf("W2A_ARMS_TEST_FAIL: vis <=8m + local expected 16/16 (got=%d)\n", g_mock_trig_calls);
                        w2a_bots_arms_fails++;
                    }
                    perfopt_arms_late_hook_uninstall();
                    if (memcmp(arms_fn, orig_arms10, 10u) != 0 || perfopt_arms_late_hook_is_installed() != 0) {
                        printf("W2A_ARMS_TEST_FAIL: uninstall restore\n");
                        w2a_bots_arms_fails++;
                    }
                    perfopt_bot_late_clear_bots();
                    perfopt_bot_late_set_frame(0u);
                }

                /* 2) BotsController.UpdateByUnity + BotGroupHostility 15B native hooks */
                {
                    struct MockSubLog { int count; int order[16]; int van_calls; } sub_log;
                    memset(&sub_log, 0, sizeof(sub_log));
                    static int* g_log_count = NULL; (void)g_log_count;
                    /* Build tiny machine-code mock sub-controller functions & 15B prologue functions */
                    /* Sub-fn i: mov dword ptr [rcx], i+1 (or simple C helper via mock pointers? Wait: use static C helpers!) */
                    uint8_t fake_bc[0x100];
                    memset(fake_bc, 0, sizeof(fake_bc));
                    struct MockSub { int id; int hits; int seq_slot; int* seq_arr; int* seq_n; } subs[6];
                    int seq_arr[32]; int seq_n = 0; int van_calls = 0;
                    for (int i = 0; i < 6; ++i) {
                        subs[i].id = i + 1; subs[i].hits = 0; subs[i].seq_arr = seq_arr; subs[i].seq_n = &seq_n;
                        *(uintptr_t*)(fake_bc + 0x10 + i * 8) = (uintptr_t)&subs[i];
                    }
                    /* Small C++ lambdas don't exist in C89/C11, so write tiny native sub-dispatcher stubs on `page + 2560` */
                    uint8_t* upd_fn = page + 2304u;
                    static const uint8_t kUpdPro15[15] = {
                        0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,
                        0x48u, 0x89u, 0x74u, 0x24u, 0x10u,
                        0x57u,
                        0x48u, 0x83u, 0xECu, 0x20u
                    };
                    uint8_t* qu = upd_fn;
                    memcpy(qu, kUpdPro15, 15u); qu += 15u;
                    /* vanilla body: increment *(int*)(rcx+0x80) */
                    *qu++ = 0xFFu; *qu++ = 0x81u; uint32_t voff = 0x80u; memcpy(qu, &voff, 4); qu += 4; /* inc dword [rcx+0x80] */
                    *qu++ = 0x48u; *qu++ = 0x8Bu; *qu++ = 0x5Cu; *qu++ = 0x24u; *qu++ = 0x30u; /* mov rbx, [rsp+0x30] */
                    *qu++ = 0x48u; *qu++ = 0x8Bu; *qu++ = 0x74u; *qu++ = 0x24u; *qu++ = 0x38u; /* mov rsi, [rsp+0x38] */
                    *qu++ = 0x48u; *qu++ = 0x83u; *qu++ = 0xC4u; *qu++ = 0x20u;
                    *qu++ = 0x5Fu; *qu++ = 0xC3u;
                    uint8_t orig_upd15[15]; memcpy(orig_upd15, upd_fn, 15u);

                    uintptr_t fn_ptrs[6], mi_ptrs[6];
                    int32_t f_offs[6];
                    uint8_t* sub_code = page + 2560u;
                    for (int i = 0; i < 6; ++i) {
                        /* Sub(sub_ptr=rcx, mi=rdx): checks rdx==mi_ptrs[i], increments subs[i].hits, records order */
                        uint8_t* qs = sub_code + i * 64u;
                        fn_ptrs[i] = (uintptr_t)qs;
                        mi_ptrs[i] = 0xABCD0000ULL + (uintptr_t)i;
                        f_offs[i] = 0x10 + i * 8;
                        /* mov rax, [rcx+8] -> wait: just write inc dword [rcx+4]; mov [rcx+16], edx; ret */
                        *qs++ = 0xFFu; *qs++ = 0x41u; *qs++ = 0x04u; /* inc dword [rcx+4] (hits) */
                        *qs++ = 0x89u; *qs++ = 0x51u; *qs++ = 0x08u; /* mov dword [rcx+8], edx (seq_slot) */
                        *qs++ = 0xC3u;
                    }
                    FlushInstructionCache(GetCurrentProcess(), upd_fn, 1024u);

                    if (perfopt_bots_ctrl_update_hook_install((uintptr_t)upd_fn, f_offs, fn_ptrs, mi_ptrs) != 1) {
                        printf("W2A_BOTS_CTRL_TEST_FAIL: update install\n");
                        w2a_bots_arms_fails++;
                    } else {
                        typedef void (*VoidObjFn)(uintptr_t);
                        VoidObjFn f_upd = (VoidObjFn)(uintptr_t)upd_fn;
                        /* Enabled=0 by default => calls vanilla (inc [rcx+0x80]) */
                        f_upd((uintptr_t)fake_bc);
                        if (*(int*)(fake_bc + 0x80) != 1 || subs[0].hits != 0) {
                            printf("W2A_BOTS_CTRL_TEST_FAIL: expected disabled vanilla fallback\n");
                            w2a_bots_arms_fails++;
                        }
                        /* Enable => invokes all 6 sub-controllers directly in order */
                        perfopt_bots_ctrl_update_hook_set_enabled(1);
                        f_upd((uintptr_t)fake_bc);
                        for (int i = 0; i < 6; ++i) {
                            if (subs[i].hits != 1 || (uint32_t)subs[i].seq_slot != (uint32_t)(0xABCD0000U + (uint32_t)i)) {
                                printf("W2A_BOTS_CTRL_TEST_FAIL: sub[%d] hits=%d seq=0x%X\n", i, subs[i].hits, subs[i].seq_slot);
                                w2a_bots_arms_fails++;
                            }
                        }
                        /* Null sub-controller pointer => fail-open to vanilla */
                        *(uintptr_t*)(fake_bc + 0x10 + 3 * 8) = 0;
                        f_upd((uintptr_t)fake_bc);
                        uint64_t df = 0, fb = 0; uintptr_t usite = 0;
                        perfopt_bots_ctrl_update_hook_get_stats(&df, &fb, &usite);
                        if (*(int*)(fake_bc + 0x80) != 2 || df != 1u || fb != 1u) {
                            printf("W2A_BOTS_CTRL_TEST_FAIL: null fallback van=%d df=%llu fb=%llu\n",
                                *(int*)(fake_bc + 0x80), (unsigned long long)df, (unsigned long long)fb);
                            w2a_bots_arms_fails++;
                        }
                        perfopt_bots_ctrl_update_hook_uninstall();
                        if (memcmp(upd_fn, orig_upd15, 15u) != 0 || perfopt_bots_ctrl_update_hook_is_installed() != 0) {
                            printf("W2A_BOTS_CTRL_TEST_FAIL: update uninstall\n");
                            w2a_bots_arms_fails++;
                        }
                    }

                    /* Dynamic MethodInfo->methodPointer update (v0.32.0 late-loading Harmony patch safety) */
                    {
                        *(uintptr_t*)(fake_bc + 0x10 + 3 * 8) = (uintptr_t)&subs[3];
                        uintptr_t live_mi_slots[6];
                        uintptr_t live_mi_ptrs[6];
                        for (int i = 0; i < 6; ++i) {
                            subs[i].hits = 0;
                            subs[i].seq_slot = 0;
                            live_mi_slots[i] = fn_ptrs[i];
                            live_mi_ptrs[i] = (uintptr_t)&live_mi_slots[i];
                        }
                        /* Alternate patched sub[1] handler: writes 0xBEEF into seq_slot and increments hits by 2 */
                        uint8_t* patched_sub1 = sub_code + 6 * 64u;
                        uint8_t* qp = patched_sub1;
                        *qp++ = 0x83u; *qp++ = 0x41u; *qp++ = 0x04u; *qp++ = 0x02u; /* add dword [rcx+4], 2 */
                        *qp++ = 0xC7u; *qp++ = 0x41u; *qp++ = 0x08u;
                        uint32_t beef = 0x0000BEEFu; memcpy(qp, &beef, 4); qp += 4; /* mov dword [rcx+8], 0xBEEF */
                        *qp++ = 0xC3u;
                        FlushInstructionCache(GetCurrentProcess(), patched_sub1, 64u);

                        if (perfopt_bots_ctrl_update_hook_install((uintptr_t)upd_fn, f_offs, fn_ptrs, live_mi_ptrs) != 1) {
                            printf("W2A_BOTS_CTRL_TEST_FAIL: live mi install\n");
                            w2a_bots_arms_fails++;
                        } else {
                            typedef void (*VoidObjFn)(uintptr_t);
                            VoidObjFn f_upd = (VoidObjFn)(uintptr_t)upd_fn;
                            perfopt_bots_ctrl_update_hook_set_enabled(1);
                            f_upd((uintptr_t)fake_bc);
                            if (subs[1].hits != 1) {
                                printf("W2A_BOTS_CTRL_TEST_FAIL: live mi initial hits=%d\n", subs[1].hits);
                                w2a_bots_arms_fails++;
                            }
                            /* Simulate late-loading Harmony patching sub[1] MethodInfo->methodPointer */
                            live_mi_slots[1] = (uintptr_t)patched_sub1;
                            f_upd((uintptr_t)fake_bc);
                            if (subs[1].hits != 3 || (uint32_t)subs[1].seq_slot != 0x0000BEEFu) {
                                printf("W2A_BOTS_CTRL_TEST_FAIL: live mi patched hits=%d seq=0x%X\n", subs[1].hits, subs[1].seq_slot);
                                w2a_bots_arms_fails++;
                            }
                            perfopt_bots_ctrl_update_hook_uninstall();
                        }

                        /* Fail-closed Il2CppMethodInfo +0x00 guard: cur_fn != fn_ptrs[i] must disable mi_live_deref */
                        {
                            uintptr_t bad_mi_slots[6];
                            uintptr_t bad_mi_ptrs[6];
                            for (int i = 0; i < 6; ++i) {
                                subs[i].hits = 0;
                                subs[i].seq_slot = 0;
                                bad_mi_slots[i] = fn_ptrs[i];
                                bad_mi_ptrs[i] = (uintptr_t)&bad_mi_slots[i];
                            }
                            bad_mi_slots[1] = (uintptr_t)0xDEADBEEFCAFEBABEULL;

                            if (perfopt_bots_ctrl_update_hook_install((uintptr_t)upd_fn, f_offs, fn_ptrs, bad_mi_ptrs) != 1) {
                                printf("W2A_BOTS_CTRL_TEST_FAIL: fail-closed mi install\n");
                                w2a_bots_arms_fails++;
                            } else {
                                typedef void (*VoidObjFn)(uintptr_t);
                                VoidObjFn f_upd = (VoidObjFn)(uintptr_t)upd_fn;
                                perfopt_bots_ctrl_update_hook_set_enabled(1);
                                f_upd((uintptr_t)fake_bc);
                                if (subs[1].hits != 1 || (uint32_t)subs[1].seq_slot != (uint32_t)bad_mi_ptrs[1]) {
                                    printf("W2A_BOTS_CTRL_TEST_FAIL: fail-closed mi initial hits=%d seq=0x%X\n", subs[1].hits, subs[1].seq_slot);
                                    w2a_bots_arms_fails++;
                                }
                                /* Mutating bad_mi_slots[1] afterward must NOT redirect sub[1] because mi_live_deref[1]==0 */
                                bad_mi_slots[1] = (uintptr_t)patched_sub1;
                                f_upd((uintptr_t)fake_bc);
                                if (subs[1].hits != 2 || (uint32_t)subs[1].seq_slot == 0x0000BEEFu) {
                                    printf("W2A_BOTS_CTRL_TEST_FAIL: fail-closed mi leaked deref hits=%d seq=0x%X\n", subs[1].hits, subs[1].seq_slot);
                                    w2a_bots_arms_fails++;
                                }
                                perfopt_bots_ctrl_update_hook_uninstall();
                            }
                        }
                    }
                    (void)van_calls;
                }

                /* 3) BotGroupHostility 15B native stride + world-stamp wakeup */
                {
                    uint8_t* hos_fn = page + 3072u;
                    static const uint8_t kHosPro15[15] = {
                        0x48u, 0x8Bu, 0xC4u,
                        0x48u, 0x89u, 0x58u, 0x10u,
                        0x48u, 0x89u, 0x70u, 0x20u,
                        0x48u, 0x89u, 0x48u, 0x08u
                    };
                    uint8_t* qh = hos_fn;
                    memcpy(qh, kHosPro15, 15u); qh += 15u;
                    /* vanilla body: inc dword [rcx+0x10]; ret */
                    *qh++ = 0xFFu; *qh++ = 0x41u; *qh++ = 0x10u;
                    *qh++ = 0xC3u;
                    uint8_t orig_hos15[15]; memcpy(orig_hos15, hos_fn, 15u);
                    FlushInstructionCache(GetCurrentProcess(), hos_fn, 64u);

                    struct MockList { uintptr_t hdr1; uintptr_t hdr2; int32_t size; int32_t ver; } mock_reg;
                    struct MockGw { uintptr_t cached_ptr; uintptr_t reg_ptr; } mock_gw;
                    mock_reg.hdr1 = 0; mock_reg.hdr2 = 0; mock_reg.size = 10; mock_reg.ver = 1;
                    mock_gw.cached_ptr = 1u; mock_gw.reg_ptr = (uintptr_t)&mock_reg;

                    struct MockGroup { uint8_t pad[16]; int32_t exec_count; } grpA;
                    memset(&grpA, 0, sizeof(grpA));

                    if (perfopt_hostility_hook_install(
                            (uintptr_t)hos_fn,
                            (int32_t)offsetof(struct MockGw, reg_ptr),
                            (int32_t)offsetof(struct MockList, size),
                            (int32_t)offsetof(struct MockList, ver),
                            (int32_t)offsetof(struct MockGw, cached_ptr)) != 1)
                    {
                        printf("W2A_HOSTILITY_TEST_FAIL: install\n");
                        w2a_bots_arms_fails++;
                    } else {
                        typedef void (*HosFn)(uintptr_t);
                        HosFn f_hos = (HosFn)(uintptr_t)hos_fn;
                        extern void perfopt_hostility_p3_set_enabled(int32_t delinq_enabled, int32_t dirty_gate_enabled);
                        perfopt_bots_ctrl_set_gameworld((uintptr_t)&mock_gw);
                        perfopt_hostility_p3_set_enabled(0, 0);
                        perfopt_hostility_hook_set_stride(4);
                        perfopt_hostility_hook_set_enabled(1);

                        /* Over 8 unchanged frames (f=100..107), first executes + 1/4 => 2..3 executions total */
                        for (uint32_t f = 100u; f < 108u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            f_hos((uintptr_t)&grpA);
                        }
                        const int32_t exec_before_wake = grpA.exec_count;
                        if (exec_before_wake < 2 || exec_before_wake > 3) {
                            printf("W2A_HOSTILITY_TEST_FAIL: expected 2..3/8 stride execs (got=%d)\n", exec_before_wake);
                            w2a_bots_arms_fails++;
                        }
                        /* Roster change on very next frame => 0-frame immediate wakeup regardless of bucket */
                        mock_reg.size = 11; mock_reg.ver = 2;
                        perfopt_bot_late_set_frame(108u);
                        f_hos((uintptr_t)&grpA);
                        if (grpA.exec_count != exec_before_wake + 1) {
                            printf("W2A_HOSTILITY_TEST_FAIL: roster change did not wake immediately (before=%d after=%d)\n",
                                   exec_before_wake, grpA.exec_count);
                            w2a_bots_arms_fails++;
                        }
                        perfopt_hostility_hook_uninstall();
                        perfopt_hostility_p3_set_enabled(1, 1);
                        if (memcmp(hos_fn, orig_hos15, 15u) != 0 || perfopt_hostility_hook_is_installed() != 0) {
                            printf("W2A_HOSTILITY_TEST_FAIL: uninstall\n");
                            w2a_bots_arms_fails++;
                        }
                        perfopt_bots_ctrl_set_gameworld(0u);
                        perfopt_bot_late_set_frame(0u);
                    }
                }
            }

            /* 3) ArmsLateUpdate dual 0x1D02F20 AI SyncTransforms elision test */
            {
                uint8_t* arms_sync_callee = page + 3200u;
                static int32_t g_mock_sync_calls = 0;
                g_mock_sync_calls = 0;
                /* mock callee (0 args): mov rax, imm64(&g_mock_sync_calls); inc dword [rax]; ret */
                uint8_t* qsc = arms_sync_callee;
                *qsc++ = 0x48u; *qsc++ = 0xB8u;
                uintptr_t cnt_ptr = (uintptr_t)&g_mock_sync_calls;
                memcpy(qsc, &cnt_ptr, 8u); qsc += 8u;
                *qsc++ = 0xFFu; *qsc++ = 0x00u; /* inc dword [rax] */
                *qsc++ = 0xC3u;

                uint8_t* arms_fn2 = page + 3264u;
                uint8_t* qa = arms_fn2;
                *qa++ = 0x53u;                         /* push rbx */
                *qa++ = 0x48u; *qa++ = 0x83u; *qa++ = 0xECu; *qa++ = 0x20u; /* sub rsp, 0x20 */
                *qa++ = 0x48u; *qa++ = 0x8Bu; *qa++ = 0xD9u; /* mov rbx, rcx */
                /* Callsite 0: xor ecx, ecx; call arms_sync_callee */
                *qa++ = 0x33u; *qa++ = 0xC9u;
                *qa++ = 0xE8u;
                int32_t rel0 = (int32_t)((intptr_t)arms_sync_callee - (intptr_t)(qa + 4));
                memcpy(qa, &rel0, 4u); qa += 4u;
                /* Callsite 1: xor ecx, ecx; call arms_sync_callee */
                *qa++ = 0x33u; *qa++ = 0xC9u;
                *qa++ = 0xE8u;
                int32_t rel1 = (int32_t)((intptr_t)arms_sync_callee - (intptr_t)(qa + 4));
                memcpy(qa, &rel1, 4u); qa += 4u;
                *qa++ = 0x48u; *qa++ = 0x83u; *qa++ = 0xC4u; *qa++ = 0x20u; /* add rsp, 0x20 */
                *qa++ = 0x5Bu;                         /* pop rbx */
                *qa++ = 0xC3u;                         /* ret */

                uint8_t orig_arms_body[64];
                uint32_t arms_len = (uint32_t)(qa - arms_fn2);
                memcpy(orig_arms_body, arms_fn2, arms_len);
                FlushInstructionCache(GetCurrentProcess(), page + 3200u, 256u);

                typedef void (*MockArmsVoidFn)(uintptr_t);
                MockArmsVoidFn call_arms = (MockArmsVoidFn)(uintptr_t)arms_fn2;

                if (perfopt_arms_sync_elide_install((uintptr_t)arms_fn2, arms_len, (uintptr_t)arms_sync_callee) != 1) {
                    printf("W2A_ARMS_SYNC_TEST_FAIL: install\n");
                    w2a_bots_arms_fails++;
                } else {
                    uintptr_t lp_mock = 0x60000100ULL;
                    uintptr_t ai_mock = 0x60000200ULL;
                    perfopt_trig_budget_hook_set_local_player(lp_mock);
                    perfopt_arms_sync_elide_set_local_stride(0);
                    perfopt_arms_sync_elide_set_elide_ai(1);
                    perfopt_arms_sync_elide_set_elide_unclipped_local(0);
                    perfopt_bot_late_set_frame(1u);
                    perfopt_arms_sync_elide_set_raid_active(1);
                    perfopt_arms_sync_elide_set_enabled(1);

                    g_mock_sync_calls = 0;
                    call_arms(lp_mock);
                    if (g_mock_sync_calls != 1) {
                        printf("W2A_ARMS_SYNC_TEST_FAIL: local player expected 1 deduped sync call (got=%d)\n", g_mock_sync_calls);
                        w2a_bots_arms_fails++;
                    }

                    g_mock_sync_calls = 0;
                    call_arms(ai_mock);
                    if (g_mock_sync_calls != 0) {
                        printf("W2A_ARMS_SYNC_TEST_FAIL: AI expected 0 sync calls (got=%d)\n", g_mock_sync_calls);
                        w2a_bots_arms_fails++;
                    }

                    perfopt_arms_sync_elide_set_enabled(0);
                    g_mock_sync_calls = 0;
                    call_arms(ai_mock);
                    if (g_mock_sync_calls != 2) {
                        printf("W2A_ARMS_SYNC_TEST_FAIL: disabled AI expected 2 sync calls (got=%d)\n", g_mock_sync_calls);
                        w2a_bots_arms_fails++;
                    }

                    uint64_t elided = 0, execd = 0, tot = 0;
                    perfopt_arms_sync_elide_get_stats(&elided, &execd, &tot, NULL, NULL);
                    if (elided != 3 || execd != 1 || tot != 4) {
                        printf("W2A_ARMS_SYNC_TEST_FAIL: stats e=%llu x=%llu t=%llu\n",
                            (unsigned long long)elided, (unsigned long long)execd, (unsigned long long)tot);
                        w2a_bots_arms_fails++;
                    }

                    perfopt_arms_sync_elide_uninstall();
                    perfopt_trig_budget_hook_set_local_player(0);
                    if (memcmp(arms_fn2, orig_arms_body, arms_len) != 0 || perfopt_arms_sync_elide_is_installed() != 0) {
                        printf("W2A_ARMS_SYNC_TEST_FAIL: uninstall restore\n");
                        w2a_bots_arms_fails++;
                    }
                }
            }
            printf("W2A_BOTS_ARMS_TEST_FAILS=%d\n", w2a_bots_arms_fails);
            bot_late_fails += w2a_bots_arms_fails;

            free(fake_vt);
            VirtualFree(page, 0, MEM_RELEASE);
        }
        printf("BOT_LATE_HOOK_TEST_FAILS=%d\n", bot_late_fails);
    }

    int cycle_meter_fails = 0;
    {
        /* 14A: QueryThreadCycleTime On-CPU cycle meter unit tests */
        perfopt_cycle_meter_reset();
        uint64_t cf = 999, ct = 999, cm = 999, cl = 999;
        perfopt_cycle_meter_get_summary(&cf, &ct, &cm, &cl);
        if (cf != 0 || ct != 0 || cm != 0 || cl != 0) {
            printf("CYCLE_METER_TEST_FAIL: initial reset\n");
            cycle_meter_fails++;
        }

        volatile uint64_t sink = 0;
        for (int32_t f = 100; f <= 103; ++f) {
            for (int k = 0; k < 4000; ++k) {
                sink += (uint64_t)(k ^ f);
            }
            perfopt_cycle_meter_tick(f, (f >= 102) ? 2 : 1);
        }
        (void)sink;

        perfopt_cycle_meter_get_summary(&cf, &ct, &cm, &cl);
        if (cf != 3 || ct == 0 || cm == 0 || cl == 0) {
            printf("CYCLE_METER_TEST_FAIL: summary cf=%llu ct=%llu cm=%llu cl=%llu\n",
                (unsigned long long)cf, (unsigned long long)ct, (unsigned long long)cm, (unsigned long long)cl);
            cycle_meter_fails++;
        }

        const char* csv_path = "test_cycle_meter_tmp.csv";
        int32_t rows = perfopt_cycle_meter_dump_csv(csv_path);
        if (rows != 3) {
            printf("CYCLE_METER_TEST_FAIL: dump_csv rows=%d\n", rows);
            cycle_meter_fails++;
        } else {
            FILE* fp = fopen(csv_path, "rb");
            if (fp == NULL) {
                printf("CYCLE_METER_TEST_FAIL: reopen csv\n");
                cycle_meter_fails++;
            } else {
                char buf[512];
                int lines = 0;
                while (fgets(buf, sizeof(buf), fp) != NULL) {
                    ++lines;
                }
                fclose(fp);
                if (lines != 4) { /* 1 header + 3 rows */
                    printf("CYCLE_METER_TEST_FAIL: expected 4 lines (got=%d)\n", lines);
                    cycle_meter_fails++;
                }
            }
            DeleteFileA(csv_path);
        }

        perfopt_cycle_meter_reset();
        perfopt_cycle_meter_get_summary(&cf, &ct, &cm, &cl);
        if (cf != 0 || ct != 0) {
            printf("CYCLE_METER_TEST_FAIL: post-reset\n");
            cycle_meter_fails++;
        }
        printf("CYCLE_METER_TEST_FAILS=%d\n", cycle_meter_fails);
    }

    int w2b_fails = 0;
    {
        uint8_t* w2b_page = (uint8_t*)VirtualAlloc(NULL, 8192u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (w2b_page == NULL) {
            w2b_fails++;
        } else {
            memset(w2b_page, 0xCC, 8192u);

            /* ----------------------------------------------------------------
             * Wave 2B.1: BoundedCombatCadence (>=15m & >=30m) across
             * DirectApplyMotion, VisualPass, ArmsLateUpdate, LimitMotionXZ, TriggerSearcher
             * ---------------------------------------------------------------- */
            int w2b1_fails = 0;
            {
                /* Flags: AI=8, >8m=4, COMBAT=2, OCC=1, GE15=16, GE30=32 */
                const uintptr_t p_cbt_cqb  = 0x7100001000ULL; /* <15m visible combat */
                const uintptr_t p_cbt_15   = 0x7100002000ULL; /* 15..30m visible combat */
                const uintptr_t p_cbt_30   = 0x7100003000ULL; /* >=30m visible combat */
                const uintptr_t p_cbt_occ15= 0x7100004000ULL; /* >=15m occluded combat */
                const uintptr_t p_cbt_occ30= 0x7100005000ULL; /* >=30m occluded combat */
                uintptr_t b_ptrs[5] = { p_cbt_cqb, p_cbt_15, p_cbt_30, p_cbt_occ15, p_cbt_occ30 };
                uint8_t   b_flgs[5] = {
                    (uint8_t)(8u | 2u | 4u),
                    (uint8_t)(8u | 2u | 4u | 16u),
                    (uint8_t)(8u | 2u | 4u | 16u | 32u),
                    (uint8_t)(8u | 2u | 4u | 1u | 16u),
                    (uint8_t)(8u | 2u | 4u | 1u | 16u | 32u)
                };
                perfopt_bot_late_sync_bots(5, b_ptrs, b_flgs);
                perfopt_bot_late_set_bounded_combat(1);

                /* 1) DirectApplyMotion (on page alloc at +0) */
                uintptr_t* mvt = (uintptr_t*)calloc(0x100, sizeof(uintptr_t));
                mvt[0x368 / 8] = (uintptr_t)&mock_direct_apply_motion;
                mvt[0x370 / 8] = 0xCAFE112233445566ULL;
                uint8_t* mc_b = (uint8_t*)calloc(1, 0x400);
                *(uintptr_t*)mc_b = (uintptr_t)mvt;
                uint8_t* mot_fn = w2b_page;
                uint8_t* q = mot_fn;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x58u;
                while ((q - mot_fn) < 0x40) *q++ = 0x90u;
                *q++ = 0x4Cu; *q++ = 0x8Bu; *q++ = 0x09u;
                *q++ = 0x49u; *q++ = 0x8Bu; *q++ = 0x81u; uint32_t ms1 = 0x368u; memcpy(q, &ms1, 4); q += 4;
                *q++ = 0x4Du; *q++ = 0x8Bu; *q++ = 0x89u; uint32_t ms2 = 0x370u; memcpy(q, &ms2, 4); q += 4;
                *q++ = 0xF3u; *q++ = 0x0Fu; *q++ = 0x10u; *q++ = 0x91u; uint32_t mdt = 0x370u; memcpy(q, &mdt, 4); q += 4;
                *q++ = 0x48u; *q++ = 0x8Du; *q++ = 0x54u; *q++ = 0x24u; *q++ = 0x30u;
                *q++ = 0xFFu; *q++ = 0xD0u;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x58u;
                *q++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), mot_fn, 0x100u);

                if (perfopt_motion_hook_install((uintptr_t)mot_fn, 0x30u, 0x90u, 0x60, 0x364, 0x370) != 1) {
                    printf("W2B1_TEST_FAIL: motion install\n"); w2b1_fails++;
                } else {
                    typedef void (*MotFn2)(uintptr_t);
                    MotFn2 fn_mot = (MotFn2)(uintptr_t)mot_fn;
                    perfopt_motion_hook_set_skip_combat(1);

                    /* Visible combat at all distances: 8/8; >=15m occluded combat: 2/8 */
                    const uintptr_t mot_targets[4] = { p_cbt_cqb, p_cbt_15, p_cbt_30, p_cbt_occ15 };
                    const uint8_t   mot_flgs[4]    = { b_flgs[0], b_flgs[1], b_flgs[2], b_flgs[3] };
                    const int expected_calls[4] = { 8, 8, 8, 2 };
                    for (int k = 0; k < 4; ++k) {
                        perfopt_bot_late_sync_bots(1, &mot_targets[k], &mot_flgs[k]); /* bucket=0 -> f=1..8 flushes cleanly at f=8 */
                        g_mock_motion_calls = 0; g_mock_motion_sum_x = 0; g_mock_motion_sum_dt = 0;
                        *(uintptr_t*)(mc_b + 0x60) = mot_targets[k];
                        for (uint32_t f = 1u; f <= 8u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            *(float*)(mc_b + 0x364) = 0.01f;
                            *(float*)(mc_b + 0x370) = 0.008f; /* 4*0.008 = 0.032 < 0.055 */
                            fn_mot((uintptr_t)mc_b);
                        }
                        if (g_mock_motion_calls != expected_calls[k]
                            || fabsf(g_mock_motion_sum_x - 0.08f) > 1e-4f
                            || fabsf(g_mock_motion_sum_dt - 0.064f) > 1e-4f)
                        {
                            printf("W2B1_TEST_FAIL: motion k=%d calls=%d (exp=%d) sx=%.3f sdt=%.3f\n",
                                k, g_mock_motion_calls, expected_calls[k], g_mock_motion_sum_x, g_mock_motion_sum_dt);
                            w2b1_fails++;
                        }
                    }
                    perfopt_bot_late_sync_bots(5, b_ptrs, b_flgs);

                    /* Disabling BoundedCombatCadence restores Wave 2A: 15m visible 100%, occ >=15m combat 1/2 */
                    perfopt_bot_late_set_bounded_combat(0);
                    g_mock_motion_calls = 0;
                    *(uintptr_t*)(mc_b + 0x60) = p_cbt_15;
                    for (uint32_t f = 0; f < 4u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        *(float*)(mc_b + 0x364) = 0.01f; *(float*)(mc_b + 0x370) = 0.008f;
                        fn_mot((uintptr_t)mc_b);
                    }
                    if (g_mock_motion_calls != 4) {
                        printf("W2B1_TEST_FAIL: motion bounded=0 visible expected 4/4 (got=%d)\n", g_mock_motion_calls);
                        w2b1_fails++;
                    }
                    perfopt_bot_late_set_bounded_combat(1);
                    perfopt_motion_hook_uninstall();
                }
                free(mvt); free(mc_b);

                /* 2) VisualPass + ArmsLateUpdate + TriggerSearcher BoundedCombatCadence */
                uint8_t* vp2 = w2b_page + 512u;
                q = vp2;
                *q++ = 0x40u; *q++ = 0x55u; *q++ = 0x57u;
                *q++ = 0x48u; *q++ = 0x8Du; *q++ = 0xACu; *q++ = 0x24u;
                int32_t vp_d = -0x88; memcpy(q, &vp_d, 4); q += 4;
                *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xECu;
                uint32_t vp_s = 0x188u; memcpy(q, &vp_s, 4); q += 4;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xF9u;
                *q++ = 0x48u; *q++ = 0xB8u; uintptr_t vpcb = (uintptr_t)&mock_vpass_cb; memcpy(q, &vpcb, 8); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u;
                *q++ = 0x48u; *q++ = 0x81u; *q++ = 0xC4u; memcpy(q, &vp_s, 4); q += 4;
                *q++ = 0x5Fu; *q++ = 0x5Du; *q++ = 0xC3u;

                uint8_t* arms2 = w2b_page + 768u;
                q = arms2;
                *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x08u;
                *q++ = 0x57u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x30u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;
                *q++ = 0x48u; *q++ = 0xB8u; uintptr_t acb = (uintptr_t)&mock_trig_cb; memcpy(q, &acb, 8); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x40u;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u; *q++ = 0x5Fu; *q++ = 0xC3u;

                uint8_t* trig2 = w2b_page + 1024u;
                q = trig2;
                *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x08u;
                *q++ = 0x57u; *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x20u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0xD9u;
                *q++ = 0x48u; *q++ = 0xB8u; memcpy(q, &acb, 8); q += 8;
                *q++ = 0xFFu; *q++ = 0xD0u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x30u;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x20u; *q++ = 0x5Fu; *q++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), w2b_page + 512u, 768u);

                if (perfopt_vpass_hook_install((uintptr_t)vp2) != 1
                    || perfopt_arms_late_hook_install((uintptr_t)arms2) != 1
                    || perfopt_trig_budget_hook_install((uintptr_t)trig2) != 1)
                {
                    printf("W2B1_TEST_FAIL: vpass/arms/trig install\n"); w2b1_fails++;
                } else {
                    typedef void (*VPass2Fn)(uintptr_t);
                    typedef void (*Arms2Fn)(uintptr_t, float);
                    typedef void (*Trig2Fn)(uintptr_t, float, uint8_t);
                    VPass2Fn f_vp = (VPass2Fn)(uintptr_t)vp2;
                    Arms2Fn f_ar = (Arms2Fn)(uintptr_t)arms2;
                    Trig2Fn f_tr = (Trig2Fn)(uintptr_t)trig2;

                    g_mock_vpass_calls = 0;
                    for (uint32_t f = 0u; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_vp(p_cbt_cqb);   /* 8/8 */
                        f_vp(p_cbt_15);    /* 8/8 */
                        f_vp(p_cbt_30);    /* 8/8 visible AI 100% full rate */
                        f_vp(p_cbt_occ15); /* 2/8 occluded >=15m combat 1/4 */
                    }
                    if (g_mock_vpass_calls != 26) {
                        printf("W2B1_TEST_FAIL: vpass expected 26 (got=%d)\n", g_mock_vpass_calls);
                        w2b1_fails++;
                    }

                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_ar(p_cbt_cqb, 0.01f);   /* 8/8 */
                        f_ar(p_cbt_15, 0.01f);    /* 8/8 visible AI 100% */
                        f_ar(p_cbt_30, 0.01f);    /* 8/8 visible AI 100% */
                        f_ar(p_cbt_occ30, 0.01f); /* 1/8 (1/8) */
                    }
                    if (g_mock_trig_calls != 25) {
                        printf("W2B1_TEST_FAIL: arms expected 25 (got=%d)\n", g_mock_trig_calls);
                        w2b1_fails++;
                    }

                    /* Active shooting exemption: occluded >=15m & >=30m combat bots run 100% in VisualPass & ArmsLateUpdate */
                    {
                        struct MockW2bShoot { uint8_t pad[8]; uint8_t shooting; } sd_occ15 = { {0}, 1u };
                        uintptr_t sd_arr[5] = { 0u, 0u, 0u, (uintptr_t)&sd_occ15, 0u };
                        uint8_t   warm_arr[5] = { 0u, 0u, 0u, 0u, 1u };
                        perfopt_bot_late_set_shoot_offset((int32_t)offsetof(struct MockW2bShoot, shooting));
                        perfopt_bot_late_sync_bots_ex(5, b_ptrs, b_flgs, sd_arr, warm_arr);
                        g_mock_vpass_calls = 0;
                        g_mock_trig_calls = 0;
                        for (uint32_t f = 0u; f < 8u; ++f) {
                            perfopt_bot_late_set_frame(f);
                            f_vp(p_cbt_occ15);
                            f_ar(p_cbt_occ30, 0.01f);
                        }
                        if (g_mock_vpass_calls != 8 || g_mock_trig_calls != 8) {
                            printf("W2B1_TEST_FAIL: shooting exemption expected (8,8) got (%d,%d)\n",
                                g_mock_vpass_calls, g_mock_trig_calls);
                            w2b1_fails++;
                        }
                        perfopt_bot_late_set_shoot_offset(-1);
                        perfopt_bot_late_sync_bots(5, b_ptrs, b_flgs);
                    }

                    g_mock_trig_calls = 0;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_tr(p_cbt_cqb, 0.01f, 0u);   /* 2/8 (1/4) */
                        f_tr(p_cbt_occ15, 0.01f, 0u); /* 1/8 (1/8) */
                        f_tr(p_cbt_30, 0.01f, 0u);    /* 1/8 (1/8) */
                    }
                    if (g_mock_trig_calls != 4) {
                        printf("W2B1_TEST_FAIL: trig expected 4 (got=%d)\n", g_mock_trig_calls);
                        w2b1_fails++;
                    }

                    perfopt_vpass_hook_uninstall();
                    perfopt_arms_late_hook_uninstall();
                    perfopt_trig_budget_hook_uninstall();
                }

                /* 3) LimitMotionXZ BoundedCombatCadence */
                uint8_t* lm2 = w2b_page + 1280u;
                static const uint8_t kLmPro2[11] = {
                    0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,
                    0x48u, 0x89u, 0x74u, 0x24u, 0x18u, 0x57u
                };
                static const uint8_t kLmBody2[23] = {
                    0x48u, 0x8Bu, 0x5Fu, 0x40u,
                    0xF2u, 0x0Fu, 0x11u, 0x9Fu, 0x44u, 0x03u, 0x00u, 0x00u,
                    0x48u, 0x8Bu, 0x9Bu, 0x58u, 0x07u, 0x00u, 0x00u,
                    0x83u, 0x7Bu, 0x4Cu, 0x01u
                };
                q = lm2;
                memcpy(q, kLmPro2, 11u); q += 11u;
                *q++ = 0xEBu; *q++ = 23u;
                memcpy(q, kLmBody2, 23u); q += 23u;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xECu; *q++ = 0x30u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x44u; *q++ = 0x24u; *q++ = 0x60u;
                *q++ = 0x48u; *q++ = 0x89u; *q++ = 0x44u; *q++ = 0x24u; *q++ = 0x20u;
                *q++ = 0x48u; *q++ = 0xB8u; uintptr_t lcb = (uintptr_t)&mock_limit_motion_xz; memcpy(q, &lcb, 8u); q += 8u;
                *q++ = 0xFFu; *q++ = 0xD0u;
                *q++ = 0x48u; *q++ = 0x83u; *q++ = 0xC4u; *q++ = 0x30u;
                *q++ = 0x5Fu;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x74u; *q++ = 0x24u; *q++ = 0x18u;
                *q++ = 0x48u; *q++ = 0x8Bu; *q++ = 0x5Cu; *q++ = 0x24u; *q++ = 0x10u;
                *q++ = 0xC3u;
                FlushInstructionCache(GetCurrentProcess(), lm2, 128u);

                uint8_t fake_mc2[0x360]; memset(fake_mc2, 0, sizeof(fake_mc2));
                uint8_t ovm_ok[0x60]; memset(ovm_ok, 0, sizeof(ovm_ok)); *(uintptr_t*)(ovm_ok + 0x10) = 1u;
                uint8_t pl_15[0x800]; memset(pl_15, 0, sizeof(pl_15)); *(uintptr_t*)(pl_15 + 0x758) = (uintptr_t)ovm_ok;
                uint8_t pl_30[0x800]; memset(pl_30, 0, sizeof(pl_30)); *(uintptr_t*)(pl_30 + 0x758) = (uintptr_t)ovm_ok;
                uint8_t pl_occ_30[0x800]; memset(pl_occ_30, 0, sizeof(pl_occ_30)); *(uintptr_t*)(pl_occ_30 + 0x758) = (uintptr_t)ovm_ok;
                uintptr_t lmp[3] = { (uintptr_t)pl_15, (uintptr_t)pl_30, (uintptr_t)pl_occ_30 };
                uint8_t   lmf[3] = {
                    (uint8_t)(8u | 2u | 4u | 16u),
                    (uint8_t)(8u | 2u | 4u | 16u | 32u),
                    (uint8_t)(8u | 2u | 4u | 16u | 32u | 1u)
                };
                perfopt_bot_late_sync_bots(3, lmp, lmf);

                uintptr_t lms2 = 0;
                if (perfopt_install_limit_motion_hook((uintptr_t)lm2, 0x40, 0x344, 0x758, 0x4C, &lms2) != 1) {
                    printf("W2B1_TEST_FAIL: lm2 install\n"); w2b1_fails++;
                } else {
                    typedef void (*Lm2Fn)(uintptr_t, float*, float, float, uintptr_t);
                    Lm2Fn f_lm2 = (Lm2Fn)(uintptr_t)lm2;
                    float motv[3] = { 0.03f, 0.0f, -0.05f };
                    float mot0[3] = { 0.0f, 0.0f, 0.0f };
                    float* velp = (float*)(fake_mc2 + 0x344);
                    g_mock_lm_calls = 0; g_mock_lm_arg_err = 0;
                    *(uintptr_t*)(fake_mc2 + 0x40) = (uintptr_t)pl_15;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_lm2((uintptr_t)fake_mc2, motv, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                    }
                    if (g_mock_lm_calls != 8) {
                        printf("W2B1_TEST_FAIL: lm2 visible moving 15..30m combat expected 8/8 (got=%d)\n", g_mock_lm_calls);
                        w2b1_fails++;
                    }
                    g_mock_lm_calls = 0;
                    *(uintptr_t*)(fake_mc2 + 0x40) = (uintptr_t)pl_30;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_lm2((uintptr_t)fake_mc2, motv, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                    }
                    if (g_mock_lm_calls != 8) {
                        printf("W2B1_TEST_FAIL: lm2 visible moving >=30m combat expected 8/8 (got=%d)\n", g_mock_lm_calls);
                        w2b1_fails++;
                    }
                    g_mock_lm_calls = 0;
                    *(uintptr_t*)(fake_mc2 + 0x40) = (uintptr_t)pl_15;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_lm2((uintptr_t)fake_mc2, mot0, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                    }
                    if (g_mock_lm_calls != 2) {
                        printf("W2B1_TEST_FAIL: lm2 visible static 15..30m expected 2/8 (got=%d)\n", g_mock_lm_calls);
                        w2b1_fails++;
                    }
                    g_mock_lm_calls = 0;
                    *(uintptr_t*)(fake_mc2 + 0x40) = (uintptr_t)pl_30;
                    for (uint32_t f = 0; f < 8u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_lm2((uintptr_t)fake_mc2, mot0, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                    }
                    if (g_mock_lm_calls != 1) {
                        printf("W2B1_TEST_FAIL: lm2 visible static >=30m expected 1/8 (got=%d)\n", g_mock_lm_calls);
                        w2b1_fails++;
                    }
                    g_mock_lm_calls = 0;
                    *(uintptr_t*)(fake_mc2 + 0x40) = (uintptr_t)pl_occ_30;
                    for (uint32_t f = 0; f < 16u; ++f) {
                        perfopt_bot_late_set_frame(f);
                        f_lm2((uintptr_t)fake_mc2, motv, 0.01f, 0.001f, 0xBEEFCAFE11223344ULL);
                    }
                    if (g_mock_lm_calls != 2 || fabsf(velp[0] - 3.0f) > 1e-4f || fabsf(velp[2] + 5.0f) > 1e-4f) {
                        printf("W2B1_TEST_FAIL: lm2 occluded moving >=30m expected 2/16 & exact vel (calls=%d v=%.2f)\n",
                            g_mock_lm_calls, velp[0]);
                        w2b1_fails++;
                    }
                    perfopt_uninstall_limit_motion_hook();
                }
                perfopt_bot_late_clear_bots();
                perfopt_bot_late_set_frame(0u);
            }
            printf("W2B1_BOUNDED_COMBAT_TEST_FAILS=%d\n", w2b1_fails);
            w2b_fails += w2b1_fails;

            /* ----------------------------------------------------------------
             * Wave 2B.2: VisionAsyncRayBatch (`EnemyPartVision.DoCastAndCacheObstacles` 14B)
             * ---------------------------------------------------------------- */
            int w2b2_fails = 0;
            {
                static int g_mock_vis_calls = 0;
                g_mock_vis_calls = 0;
                uint8_t* vis_cb = w2b_page + 2048u;
                uint8_t* qv = vis_cb;
                uintptr_t vis_cnt_ptr = (uintptr_t)&g_mock_vis_calls;
                *qv++ = 0x48u; *qv++ = 0xB8u; memcpy(qv, &vis_cnt_ptr, 8u); qv += 8u;
                *qv++ = 0xFFu; *qv++ = 0x00u; /* inc dword [rax] */
                *qv++ = 0xC3u;

                uint8_t* vis_fn = w2b_page + 2112u;
                static const uint8_t kVisPro14[14] = {
                    0x40u, 0x55u, 0x53u, 0x56u, 0x57u, 0x41u, 0x54u,
                    0x41u, 0x55u, 0x41u, 0x56u, 0x48u, 0x8Bu, 0xECu
                };
                qv = vis_fn;
                memcpy(qv, kVisPro14, 14u); qv += 14u;
                *qv++ = 0x48u; *qv++ = 0xB8u; uintptr_t vcbp = (uintptr_t)vis_cb; memcpy(qv, &vcbp, 8u); qv += 8u;
                *qv++ = 0xFFu; *qv++ = 0xD0u;
                *qv++ = 0x41u; *qv++ = 0x5Eu; *qv++ = 0x41u; *qv++ = 0x5Du; *qv++ = 0x41u; *qv++ = 0x5Cu;
                *qv++ = 0x5Fu; *qv++ = 0x5Eu; *qv++ = 0x5Bu; *qv++ = 0x5Du; *qv++ = 0xC3u;
                uint8_t orig_vis14[14]; memcpy(orig_vis14, vis_fn, 14u);
                FlushInstructionCache(GetCurrentProcess(), w2b_page + 2048u, 256u);

                typedef struct MockEnemyPartVision {
                    uint8_t pad[0x20];
                    uint8_t has_los;      /* +0x20 */
                    uint8_t bot_los;      /* +0x21 */
                    uint8_t pad1[2];
                    int32_t grenades;     /* +0x24 */
                    uintptr_t smoke;      /* +0x28 */
                } MockEnemyPartVision;
                MockEnemyPartVision epv;
                memset(&epv, 0, sizeof(epv));
                epv.has_los = 1u; epv.bot_los = 1u; epv.grenades = 0; epv.smoke = 0;

                if (perfopt_vision_hook_install((uintptr_t)vis_fn, 0x20, 0x21, 0x24, 0x28) != 1
                    || perfopt_vision_hook_is_installed() != 1)
                {
                    printf("W2B2_TEST_FAIL: vision install\n"); w2b2_fails++;
                } else {
                    typedef void (*VisFn)(uintptr_t, uintptr_t, int32_t, const MockVec3*, const MockVec3*, uintptr_t);
                    VisFn f_vis = (VisFn)(uintptr_t)vis_fn;
                    const uintptr_t bot0 = 0x7200001000ULL;
                    MockVec3 o = { 0.0f, 1.5f, 0.0f };
                    MockVec3 t_cqb = { 10.0f, 1.5f, 0.0f };  /* 10m < 15m */
                    MockVec3 t_far = { 25.0f, 1.5f, 0.0f };  /* 25m >= 15m */

                    perfopt_bot_late_set_frame(10u);
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o, &t_cqb, 0); /* <15m -> sync */
                    epv.has_los = 0u;
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o, &t_far, 0); /* no los -> sync */
                    epv.has_los = 1u; epv.grenades = 1;
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o, &t_far, 0); /* grenade -> sync */
                    epv.grenades = 0; epv.smoke = 0x1111u;
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o, &t_far, 0); /* smoke -> sync */
                    epv.smoke = 0u;

                    uintptr_t d_ptrs[8]; float d_ox[8], d_oy[8], d_oz[8], d_tx[8], d_ty[8], d_tz[8]; int32_t d_mask[8];
                    int32_t dn0 = perfopt_vision_batch_drain_requests(10u, 8, d_ptrs, d_ox, d_oy, d_oz, d_tx, d_ty, d_tz, d_mask);
                    if (g_mock_vis_calls != 4 || dn0 != 0) {
                        printf("W2B2_TEST_FAIL: cqb/obstructed expected 4 sync & 0 enqueued (calls=%d dn=%d)\n", g_mock_vis_calls, dn0);
                        w2b2_fails++;
                    }

                    /* Clear >=15m -> enqueue & drain -> publish clear -> elided within <=4f and tol */
                    perfopt_bot_late_set_frame(11u);
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o, &t_far, 0); /* cold miss -> sync=5, enq=1 */
                    int32_t dn1 = perfopt_vision_batch_drain_requests(11u, 8, d_ptrs, d_ox, d_oy, d_oz, d_tx, d_ty, d_tz, d_mask);
                    if (dn1 != 1 || d_ptrs[0] != (uintptr_t)&epv || d_mask[0] != 0x123) {
                        printf("W2B2_TEST_FAIL: drain expected 1 req (dn1=%d)\n", dn1);
                        w2b2_fails++;
                    }
                    uint8_t cl1[1] = { 1u };
                    perfopt_vision_batch_publish_results(11u, 1, d_ptrs, d_ox, d_oy, d_oz, d_tx, d_ty, d_tz, d_mask, cl1);

                    perfopt_bot_late_set_frame(13u); /* age=2 <= 4 */
                    MockVec3 o2 = { 0.15f, 1.5f, 0.0f };
                    MockVec3 t2 = { 25.20f, 1.5f, 0.0f };
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o2, &t2, 0); /* ELIDED! calls stays 5 */
                    if (g_mock_vis_calls != 5) {
                        printf("W2B2_TEST_FAIL: expected elision (calls=%d)\n", g_mock_vis_calls);
                        w2b2_fails++;
                    }

                    /* Exceed tolerance (>0.30m origin) -> synchronous fallback */
                    MockVec3 o_far = { 0.50f, 1.5f, 0.0f };
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o_far, &t2, 0); /* calls=6 */
                    /* Age > 4f -> synchronous fallback */
                    perfopt_bot_late_set_frame(16u);
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o2, &t2, 0); /* calls=7 */
                    /* Publish blocked (clear=0) -> synchronous fallback */
                    cl1[0] = 0u;
                    perfopt_vision_batch_publish_results(16u, 1, d_ptrs, d_ox, d_oy, d_oz, d_tx, d_ty, d_tz, d_mask, cl1);
                    perfopt_bot_late_set_frame(17u);
                    f_vis((uintptr_t)&epv, bot0, 0x123, &o, &t_far, 0); /* calls=8 */
                    if (g_mock_vis_calls != 8) {
                        printf("W2B2_TEST_FAIL: fallback miss checks expected calls=8 (got=%d)\n", g_mock_vis_calls);
                        w2b2_fails++;
                    }

                    perfopt_vision_hook_uninstall();
                    if (memcmp(vis_fn, orig_vis14, 14u) != 0 || perfopt_vision_hook_is_installed() != 0) {
                        printf("W2B2_TEST_FAIL: uninstall restore\n");
                        w2b2_fails++;
                    }
                    perfopt_bot_late_set_frame(0u);
                }
            }
            printf("W2B2_VISION_BATCH_TEST_FAILS=%d\n", w2b2_fails);
            w2b_fails += w2b2_fails;

            /* ----------------------------------------------------------------
             * Wave 2B.3: CoverBurstDeSpiker (10B) + ECorePairDistLookup (6B)
             * ---------------------------------------------------------------- */
            int w2b3_fails = 0;
            {
                static int g_mock_cov_calls = 0;
                static uintptr_t g_mock_cov_ret = 0;
                g_mock_cov_calls = 0; g_mock_cov_ret = 0;

                /* Mock Helper (not strictly needed since C writes return; use small native fn returning g_mock_cov_ret & inc counter) */
                uint8_t* cov_fn = w2b_page + 2560u;
                static const uint8_t kCovPro10[10] = {
                    0x40u, 0x53u, 0x56u, 0x57u, 0x41u, 0x57u, 0x48u, 0x83u, 0xECu, 0x58u
                };
                uint8_t* qc = cov_fn;
                memcpy(qc, kCovPro10, 10u); qc += 10u;
                *qc++ = 0x48u; *qc++ = 0xB8u; uintptr_t cc_p = (uintptr_t)&g_mock_cov_calls; memcpy(qc, &cc_p, 8u); qc += 8u;
                *qc++ = 0xFFu; *qc++ = 0x00u; /* inc dword [rax] */
                *qc++ = 0x48u; *qc++ = 0xB8u; uintptr_t cr_p = (uintptr_t)&g_mock_cov_ret; memcpy(qc, &cr_p, 8u); qc += 8u;
                *qc++ = 0x48u; *qc++ = 0x8Bu; *qc++ = 0x00u; /* mov rax, [rax] */
                *qc++ = 0x48u; *qc++ = 0x83u; *qc++ = 0xC4u; *qc++ = 0x58u;
                *qc++ = 0x41u; *qc++ = 0x5Fu; *qc++ = 0x5Fu; *qc++ = 0x5Eu; *qc++ = 0x5Bu; *qc++ = 0xC3u;
                uint8_t orig_cov10[10]; memcpy(orig_cov10, cov_fn, 10u);

                /* 6B Pair UpdateDist mock fn: sets Dist (+0x20) = 999.0f and increments g_mock_pair_calls */
                static int g_mock_pair_calls = 0;
                g_mock_pair_calls = 0;
                uint8_t* pair_fn = w2b_page + 2816u;
                static const uint8_t kPairPro6[6] = {
                    0x40u, 0x53u, 0x48u, 0x83u, 0xECu, 0x70u
                };
                uint8_t* qp = pair_fn;
                memcpy(qp, kPairPro6, 6u); qp += 6u;
                *qp++ = 0x48u; *qp++ = 0xB8u; uintptr_t pc_p = (uintptr_t)&g_mock_pair_calls; memcpy(qp, &pc_p, 8u); qp += 8u;
                *qp++ = 0xFFu; *qp++ = 0x00u; /* inc dword [rax] */
                /* write magic dist 77.0f at [rcx + 0x20] */
                *qp++ = 0xC7u; *qp++ = 0x41u; *qp++ = 0x20u;
                float magic_d = 77.0f; memcpy(qp, &magic_d, 4u); qp += 4u;
                *qp++ = 0x48u; *qp++ = 0x83u; *qp++ = 0xC4u; *qp++ = 0x70u;
                *qp++ = 0x5Bu; *qp++ = 0xC3u;
                uint8_t orig_pair6[6]; memcpy(orig_pair6, pair_fn, 6u);
                FlushInstructionCache(GetCurrentProcess(), w2b_page + 2560u, 512u);

                /* 3a) CoverFindGraphSearchData.GetCover tests */
                typedef struct MockIg { uint8_t pad0[0x14]; uint8_t spotted; uint8_t block; uint8_t pad1[2]; int32_t owner_id; } MockIg;
                typedef struct MockGp { uint8_t pad0[0x10]; uintptr_t ingame; } MockGp;
                typedef struct MockCnp { uint8_t pad0[0x10]; uintptr_t gp; } MockCnp;
                typedef struct MockBotOwner { uint8_t pad0[0x10]; int32_t id; int32_t pad1; uintptr_t player; } MockBotOwner;
                typedef struct MockCoverInfo { uintptr_t klass; uint8_t pad0[8]; uintptr_t owner; } MockCoverInfo;
                typedef struct MockCoverData {
                    uint8_t pad0[0x10];
                    uintptr_t bot;         /* +0x10 */
                    float center[3];       /* +0x14 */
                    int32_t search_type;   /* +0x20 */
                    int32_t shoot_hide;    /* +0x24 */
                    int32_t array_type;    /* +0x28 */
                } MockCoverData;

                const uintptr_t mock_klass = 0xDEAD000012340000ULL;
                MockIg ig[2]; memset(ig, 0, sizeof(ig));
                MockGp gp[2]; memset(gp, 0, sizeof(gp));
                MockCnp cnp[2]; memset(cnp, 0, sizeof(cnp));
                MockBotOwner bo[4]; memset(bo, 0, sizeof(bo));
                MockCoverInfo bci[4]; memset(bci, 0, sizeof(bci));
                MockCoverData cdata[4]; memset(cdata, 0, sizeof(cdata));
                for (int i = 0; i < 2; ++i) {
                    gp[i].ingame = (uintptr_t)&ig[i];
                    cnp[i].gp = (uintptr_t)&gp[i];
                }
                uint8_t dummy_players[4][0x40]; memset(dummy_players, 0, sizeof(dummy_players));
                for (int i = 0; i < 4; ++i) {
                    bo[i].id = 100 + i;
                    bo[i].player = (uintptr_t)dummy_players[i];
                    bci[i].klass = mock_klass;
                    bci[i].owner = (uintptr_t)&bo[i];
                    cdata[i].bot = (uintptr_t)&bci[i];
                    cdata[i].center[0] = 10.0f * (float)i;
                }
                /* Bot 0 is CQB (<8m -> NO DIST_GT_8M); Bots 1,2,3 are >8m AI */
                uintptr_t cov_p[4] = { (uintptr_t)dummy_players[0], (uintptr_t)dummy_players[1], (uintptr_t)dummy_players[2], (uintptr_t)dummy_players[3] };
                uint8_t   cov_f[4] = { 8u, (8u | 4u), (8u | 4u), (8u | 4u) };
                perfopt_bot_late_sync_bots(4, cov_p, cov_f);

                const int32_t offs13[13] = {
                    (int32_t)offsetof(MockCoverData, bot),
                    (int32_t)offsetof(MockCoverData, center),
                    (int32_t)offsetof(MockCoverData, search_type),
                    (int32_t)offsetof(MockCoverData, shoot_hide),
                    (int32_t)offsetof(MockCoverData, array_type),
                    (int32_t)offsetof(MockBotOwner, id),
                    (int32_t)offsetof(MockBotOwner, player),
                    (int32_t)offsetof(MockCoverInfo, owner),
                    (int32_t)offsetof(MockCnp, gp),
                    (int32_t)offsetof(MockGp, ingame),
                    (int32_t)offsetof(MockIg, owner_id),
                    (int32_t)offsetof(MockIg, spotted),
                    (int32_t)offsetof(MockIg, block)
                };

                if (perfopt_cover_hook_install((uintptr_t)cov_fn, mock_klass, offs13) != 1
                    || perfopt_cover_hook_is_installed() != 1)
                {
                    printf("W2B3_TEST_FAIL: cover install\n"); w2b3_fails++;
                } else {
                    typedef uintptr_t (*CovFn)(uintptr_t, uintptr_t, uintptr_t);
                    CovFn f_cov = (CovFn)(uintptr_t)cov_fn;
                    perfopt_cover_hook_set_max_per_frame(2);

                    /* Rapid cache hit & spotted/owner/block invalidation */
                    perfopt_bot_late_set_frame(50u);
                    g_mock_cov_ret = (uintptr_t)&cnp[0];
                    ig[0].owner_id = 0;
                    uintptr_t rA = f_cov(0x111u, (uintptr_t)&cdata[1], 0); /* cold miss -> exec=1 */
                    perfopt_bot_late_set_frame(55u);
                    cdata[1].center[0] += 0.5f; /* d2=0.25 <= 1.0, age=5 <= 12 -> rapid hit! */
                    uintptr_t rB = f_cov(0x111u, (uintptr_t)&cdata[1], 0);
                    if (rA != (uintptr_t)&cnp[0] || rB != (uintptr_t)&cnp[0] || g_mock_cov_calls != 1) {
                        printf("W2B3_TEST_FAIL: cover rapid hit expected calls=1 (got=%d)\n", g_mock_cov_calls);
                        w2b3_fails++;
                    }
                    /* Ownership stolen by another bot -> must re-execute */
                    ig[0].owner_id = 999;
                    f_cov(0x111u, (uintptr_t)&cdata[1], 0); /* exec=2 */
                    ig[0].owner_id = 101; /* own bot -> valid again, warm slot */
                    ig[0].spotted = 1u;
                    f_cov(0x111u, (uintptr_t)&cdata[1], 0); /* spotted -> exec=3 */
                    ig[0].spotted = 0u; ig[0].block = 1u;
                    f_cov(0x111u, (uintptr_t)&cdata[1], 0); /* block -> exec=4 */
                    ig[0].block = 0u;
                    if (g_mock_cov_calls != 4) {
                        printf("W2B3_TEST_FAIL: cover owner/spotted/block invalidation expected 4 (got=%d)\n", g_mock_cov_calls);
                        w2b3_fails++;
                    }

                    /* Burst capper: warm all 4 bots on f=70, then in synchronized storm on f=85 (>12f, d=2m -> burst),
                       2 far searches use budget (max_per_frame=2), 3rd far bot is burst-deferred, CQB bot[0] NEVER deferred! */
                    perfopt_bot_late_set_frame(70u);
                    g_mock_cov_ret = (uintptr_t)&cnp[1];
                    for (int i = 0; i < 4; ++i) {
                        f_cov(0x111u, (uintptr_t)&cdata[i], 0);
                    }
                    g_mock_cov_calls = 0;
                    perfopt_bot_late_set_frame(85u); /* age=15 (burst window), d=2m (burst dist) */
                    for (int i = 0; i < 4; ++i) cdata[i].center[0] += 2.0f;
                    f_cov(0x111u, (uintptr_t)&cdata[1], 0); /* search 1 */
                    f_cov(0x111u, (uintptr_t)&cdata[2], 0); /* search 2 (hits cap=2) */
                    uintptr_t def3 = f_cov(0x111u, (uintptr_t)&cdata[3], 0); /* >8m -> DEFERRED! */
                    uintptr_t cqb0 = f_cov(0x111u, (uintptr_t)&cdata[0], 0); /* <8m CQB -> NEVER deferred -> executes! */
                    uint64_t cr = 0, cb = 0, ce = 0;
                    perfopt_cover_hook_get_stats(&cr, &cb, &ce, NULL);
                    if (g_mock_cov_calls != 3 || def3 != (uintptr_t)&cnp[1] || cqb0 != (uintptr_t)&cnp[1] || cb != 1u) {
                        printf("W2B3_TEST_FAIL: burst/cqb expected calls=3 cb=1 (calls=%d cb=%llu)\n",
                            g_mock_cov_calls, (unsigned long long)cb);
                        w2b3_fails++;
                    }

                    /* Headless burst test (v0.32.0): with no camera flags (bot_late cleared), headless_mode=1 still defers over-budget burst */
                    perfopt_bot_late_clear_bots();
                    perfopt_cover_hook_set_headless_mode(1);
                    perfopt_bot_late_set_frame(100u);
                    for (int i = 0; i < 4; ++i) cdata[i].center[0] += 2.0f;
                    g_mock_cov_calls = 0;
                    f_cov(0x111u, (uintptr_t)&cdata[1], 0); /* search 1 */
                    f_cov(0x111u, (uintptr_t)&cdata[2], 0); /* search 2 (hits cap=2) */
                    uintptr_t hl_def = f_cov(0x111u, (uintptr_t)&cdata[0], 0); /* headless -> deferred even with 0 camera flags */
                    uint64_t cr2 = 0, cb2 = 0, ce2 = 0;
                    perfopt_cover_hook_get_stats(&cr2, &cb2, &ce2, NULL);
                    if (g_mock_cov_calls != 2 || hl_def != (uintptr_t)&cnp[1] || cb2 != 2u) {
                        printf("W2B3_TEST_FAIL: headless burst expected calls=2 cb=2 (calls=%d cb=%llu)\n",
                            g_mock_cov_calls, (unsigned long long)cb2);
                        w2b3_fails++;
                    }
                    perfopt_cover_hook_set_headless_mode(0);

                    perfopt_cover_hook_uninstall();
                    if (memcmp(cov_fn, orig_cov10, 10u) != 0 || perfopt_cover_hook_is_installed() != 0) {
                        printf("W2B3_TEST_FAIL: cover uninstall restore\n");
                        w2b3_fails++;
                    }
                }

                /* 3b) BotsPairData.UpdateDist E-core lookup tests */
                typedef struct MockPair {
                    uint8_t pad0[0x10];
                    uintptr_t p1;      /* +0x10 */
                    uintptr_t p2;      /* +0x18 */
                    float dist;        /* +0x20 */
                    float dir[3];      /* +0x24 */
                } MockPair;
                if (perfopt_pair_hook_install(
                        (uintptr_t)pair_fn,
                        (int32_t)offsetof(MockPair, p1),
                        (int32_t)offsetof(MockPair, p2),
                        (int32_t)offsetof(MockPair, dist),
                        (int32_t)offsetof(MockPair, dir)) != 1
                    || perfopt_pair_hook_is_installed() != 1)
                {
                    printf("W2B3_TEST_FAIL: pair install\n"); w2b3_fails++;
                } else {
                    typedef void (*PairFn)(uintptr_t, uintptr_t);
                    PairFn f_pair = (PairFn)(uintptr_t)pair_fn;
                    const uintptr_t p_arr_e[2] = { 0x7300002000ULL, 0x7300001000ULL }; /* intentionally unsorted pointers */
                    const float p_x[2] = { 10.0f, 7.0f };
                    const float p_y[2] = { 5.0f, 1.0f };
                    const float p_z[2] = { 0.0f, 0.0f };
                    perfopt_bot_late_set_frame(200u);
                    perfopt_pair_build_and_publish(200u, 2, p_arr_e, p_x, p_y, p_z);

                    MockPair mp12; memset(&mp12, 0, sizeof(mp12));
                    mp12.p1 = p_arr_e[0]; mp12.p2 = p_arr_e[1]; /* p1 > p2 -> Dir = (3, 4, 0), Dist = 5 */
                    MockPair mp21; memset(&mp21, 0, sizeof(mp21));
                    mp21.p1 = p_arr_e[1]; mp21.p2 = p_arr_e[0]; /* p1 < p2 -> Dir = (-3, -4, 0), Dist = 5 */

                    f_pair((uintptr_t)&mp12, 0);
                    f_pair((uintptr_t)&mp21, 0);
                    if (g_mock_pair_calls != 0
                        || fabsf(mp12.dist - 5.0f) > 1e-4f || fabsf(mp12.dir[0] - 3.0f) > 1e-4f || fabsf(mp12.dir[1] - 4.0f) > 1e-4f
                        || fabsf(mp21.dist - 5.0f) > 1e-4f || fabsf(mp21.dir[0] + 3.0f) > 1e-4f || fabsf(mp21.dir[1] + 4.0f) > 1e-4f)
                    {
                        printf("W2B3_TEST_FAIL: pair hit/sign (calls=%d d12=%.2f dir12=(%.1f,%.1f) dir21=(%.1f,%.1f))\n",
                            g_mock_pair_calls, mp12.dist, mp12.dir[0], mp12.dir[1], mp21.dir[0], mp21.dir[1]);
                        w2b3_fails++;
                    }

                    /* Stale table (>3 frames) -> fallback to orig setting dist=77.0f */
                    perfopt_bot_late_set_frame(204u);
                    f_pair((uintptr_t)&mp12, 0);
                    if (g_mock_pair_calls != 1 || fabsf(mp12.dist - 77.0f) > 1e-4f) {
                        printf("W2B3_TEST_FAIL: pair stale fallback expected calls=1 dist=77 (calls=%d dist=%.1f)\n",
                            g_mock_pair_calls, mp12.dist);
                        w2b3_fails++;
                    }

                    perfopt_pair_hook_uninstall();
                    if (memcmp(pair_fn, orig_pair6, 6u) != 0 || perfopt_pair_hook_is_installed() != 0) {
                        printf("W2B3_TEST_FAIL: pair uninstall restore\n");
                        w2b3_fails++;
                    }
                }
                perfopt_bot_late_clear_bots();
                perfopt_bot_late_set_frame(0u);
            }
            printf("W2B3_COVER_PAIR_TEST_FAILS=%d\n", w2b3_fails);
            w2b_fails += w2b3_fails;

            VirtualFree(w2b_page, 0, MEM_RELEASE);
        }
        printf("W2B_HOOK_TEST_FAILS=%d\n", w2b_fails);
    }

    return (bot_late_fails == 0 && cycle_meter_fails == 0 && w2b_fails == 0) ? 0 : 1;
}
