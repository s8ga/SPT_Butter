#include "bench_common.h"

/* ============================================================================
 * Wave 6 Unit Tests:
 *   1. Dynamic stub Win64 `.pdata` unwind verification (RtlLookupFunctionEntry
 *      + CaptureStackBackTrace through live RX `perfopt_stub_prologue_void_gate`
 *      + cleanup verification after perfopt_free_executable_page).
 *   2. P0 (`PhysicsSimOpt`) Hz cap, dt clamp, cosmetic vs exempt caller flag,
 *      active grenade force full-rate, and all-sleeping skip.
 *   3. P3 (`BotGroupHostility`) de-LINQ direct List<T> scan and event/dirty gate.
 *   4. Item D (`ArmorLogOpt`) literal-verified single E8 call-site NOP & restore.
 * ============================================================================ */

extern int perfopt_stub_register_unwind(
    void* page,
    uint32_t stub_off,
    uint32_t sub_rsp_off,
    uint32_t after_add_rsp_off,
    uint32_t stack_alloc_bytes);
extern void perfopt_free_executable_page(void* page);
extern void* perfopt_alloc_near_executable_page(uintptr_t anchor);

extern float perfopt_phys_sim_test_step(float step_dt);
extern void perfopt_phys_sim_test_support_notify(uintptr_t rb_ptr, uintptr_t caller_ret_addr);
extern void perfopt_phys_sim_test_support_notify_ex(uintptr_t rb_ptr, uintptr_t caller_ret_addr, uint32_t quality_bits);
extern void perfopt_phys_sim_test_set_grenades(int32_t active);
extern void perfopt_phys_sim_set_gameworld(uintptr_t gw_ptr);
extern void perfopt_phys_sim_set_throwable_rb_off(int32_t throwable_rb_off);
extern void perfopt_phys_sim_set_raid_active(int32_t in_raid);
extern void perfopt_phys_sim_reset_state(void);
extern void perfopt_phys_sim_set_layout(
    uintptr_t rb_list_static_slot,
    int32_t cached_ptr_off,
    int32_t list_items_off,
    int32_t list_size_off,
    int32_t array_first_off,
    int32_t rb_data_stride,
    int32_t rb_data_rb_off,
    int32_t gw_grenades_off,
    int32_t hydra_list_off,
    uintptr_t rb_is_sleeping_fn,
    uintptr_t rb_is_sleeping_mi,
    uintptr_t rb_get_pos_fn,
    uintptr_t rb_get_pos_mi);
extern void perfopt_phys_sim_set_cosmetic_ranges(const uintptr_t* begins, const uintptr_t* ends, int32_t count);
extern void perfopt_phys_sim_set_vehicle_ranges(const uintptr_t* begins, const uintptr_t* ends, int32_t count);
extern void perfopt_phys_sim_set_camera(float x, float y, float z, int32_t has_cam);
extern void perfopt_phys_sim_set_target_hz(int32_t hz);
extern void perfopt_phys_sim_set_fresh_near_hz(int32_t hz);
extern int32_t perfopt_phys_sim_get_fresh_near_hz(void);
extern void perfopt_phys_sim_set_priority_hz(int32_t hz);
extern int32_t perfopt_phys_sim_get_priority_hz(void);
extern void perfopt_phys_sim_get_priority_stats(
    uint64_t* out_vehicle_near_forced,
    uint64_t* out_support_vehicle_events);
extern void perfopt_phys_sim_set_sleep_skip(int32_t enabled);
extern void perfopt_phys_sim_set_fresh_grace_ms(int32_t ms);
extern void perfopt_phys_sim_hook_get_stats(
    uint64_t* out_executed, uint64_t* out_hz_skipped, uint64_t* out_sleeping_skipped,
    uint64_t* out_exempt_forced, uint64_t* out_grenade_forced, uint64_t* out_fresh_near_forced,
    uint64_t* out_support_events, uint64_t* out_support_exempt,
    uintptr_t* out_sim_site, uintptr_t* out_supp_site);

extern void perfopt_notify_fixed_update_step(void);
extern void perfopt_phys_sync_early_init(uintptr_t phys_sync_fn, uintptr_t time_frame_fn);
extern uintptr_t perfopt_phys_sync_early_get_fn_slot(void);
extern void perfopt_phys_sync_early_set_state(int32_t raid_active, int32_t enabled, int32_t reset_epoch_sync);
extern void perfopt_phys_sync_early_get_stats(
    uint64_t* out_phase_syncs,
    uint64_t* out_early_calls,
    uint64_t* out_epoch_skips);

extern int32_t perfopt_bot_hearing_hook_install(
    uintptr_t add_point_base,
    uintptr_t check_prev_base,
    uintptr_t klass_place_for_check,
    const int32_t* offs13);
extern void perfopt_bot_hearing_set_enabled(int32_t enabled);
extern void perfopt_bot_hearing_set_raid_active(int32_t active);
extern void perfopt_bot_hearing_set_sain_loaded(int32_t loaded);
extern void perfopt_bot_hearing_set_budget(int32_t max_paths_per_frame, int32_t frame_budget_us);
extern void perfopt_bot_hearing_set_max_y_diff(float max_y_diff);
extern void perfopt_bot_hearing_get_stats(
    uint64_t* out_total_calls,
    uint64_t* out_group_dedup_hits,
    uint64_t* out_path_cache_hits,
    uint64_t* out_budget_throttled,
    uint64_t* out_paths_calculated,
    uintptr_t* out_add_site,
    uintptr_t* out_prev_site);
extern void perfopt_bot_hearing_hook_uninstall(void);

extern int32_t perfopt_hostility_hook_install(
    uintptr_t hostility_base,
    int32_t gw_reg_players_off,
    int32_t list_size_off,
    int32_t list_ver_off,
    int32_t cached_ptr_off);
extern void perfopt_hostility_hook_uninstall(void);
extern void perfopt_hostility_set_dirty_layout(
    int32_t gw_alive_players_off, int32_t list_items_off, int32_t array_first_off,
    int32_t hos_owned_group_off, int32_t hos_inner_data_off, int32_t group_members_off,
    int32_t hashset_count_off, int32_t dict_count_off, int32_t dict_ver_off,
    const int32_t* inner_coll_offs, const int32_t* inner_coll_kind, int32_t inner_coll_count,
    const int32_t* inner_bool_offs, int32_t inner_bool_count);
extern void perfopt_hostility_p3_set_enabled(int32_t delinq_enabled, int32_t dirty_gate_enabled);
extern void perfopt_hostility_set_fallback_ms(int32_t ms);
extern void perfopt_hostility_hook_reset_cache(void);
extern int32_t perfopt_hostility_test_should_skip(uintptr_t inst_ptr);
extern uint8_t perfopt_hostility_test_contains(uintptr_t list_ptr, uintptr_t bot_ptr);
extern void perfopt_hostility_test_bump_event(void);
extern void perfopt_bots_ctrl_set_gameworld(uintptr_t gw_ptr);
extern void perfopt_hostility_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site);

extern int32_t perfopt_armor_log_hook_install(uintptr_t set_penetration_base, uintptr_t expected_debug_log_addr);
extern void perfopt_armor_log_hook_set_enabled(int32_t enabled);
extern void perfopt_armor_log_hook_uninstall(void);

extern void perfopt_driver_begin_frame_ex(int32_t unity_frame, uint32_t dt_us);
extern void perfopt_driver_reset_clock(void);
extern uint64_t perfopt_driver_get_clock_us(void);

static int g_pdata_rf_found = 0;
static int g_pdata_caller_seen = 0;
static uintptr_t g_pdata_expected_caller_lo = 0;
static uintptr_t g_pdata_expected_caller_hi = 0;
static void* g_pdata_stub_page = NULL;

__declspec(noinline) static int32_t pdata_test_dispatch(uintptr_t arg) {
    (void)arg;
    void* frames[16];
    USHORT n = CaptureStackBackTrace(0, 16, frames, NULL);
    for (USHORT i = 0; i < n; ++i) {
        uintptr_t pc = (uintptr_t)frames[i];
        if (pc >= (uintptr_t)g_pdata_stub_page && pc < (uintptr_t)g_pdata_stub_page + 256u) {
            DWORD64 img_base = 0;
            if (RtlLookupFunctionEntry((DWORD64)pc, &img_base, NULL) != NULL
                && img_base == (DWORD64)(uintptr_t)g_pdata_stub_page)
            {
                g_pdata_rf_found = 1;
            }
        }
        if (pc >= g_pdata_expected_caller_lo && pc < g_pdata_expected_caller_hi) {
            g_pdata_caller_seen = 1;
        }
    }
    return 1; /* early-ret without running orig_target */
}

__declspec(noinline) static void pdata_test_caller(void (*stub_fn)(uintptr_t)) {
    stub_fn(0x1234ULL);
}

static uint8_t g_mock_rb_sleeping = 0;
static float g_mock_rb_pos[3] = { 100.0f, 0.0f, 0.0f };
static uint8_t mock_rb_is_sleeping(uintptr_t rb_ptr, uintptr_t mi) {
    (void)rb_ptr; (void)mi;
    return g_mock_rb_sleeping;
}
static void mock_rb_get_pos(float* out3, uintptr_t rb_ptr, uintptr_t mi) {
    (void)rb_ptr; (void)mi;
    out3[0] = g_mock_rb_pos[0];
    out3[1] = g_mock_rb_pos[1];
    out3[2] = g_mock_rb_pos[2];
}

static uint32_t g_mock_phys_sync_calls = 0u;
static int32_t g_mock_time_frame = 100;
static void mock_phys_sync_fn(uintptr_t mi) {
    (void)mi;
    ++g_mock_phys_sync_calls;
}
static int32_t mock_time_frame_fn(uintptr_t mi) {
    (void)mi;
    return g_mock_time_frame;
}

int perfopt_run_part6_wave6(void) {
    int fails = 0;

    /* --- Test 1: Win64 dynamic stub .pdata unwinding --- */
    {
        int pdata_fails = 0;
        void* page = perfopt_alloc_near_executable_page((uintptr_t)&pdata_test_caller);
        if (page == NULL) {
            printf("W6_PDATA_UNWIND_FAIL: alloc_near failed\n");
            pdata_fails++;
        } else {
            g_pdata_stub_page = page;
            g_pdata_rf_found = 0;
            g_pdata_caller_seen = 0;
            g_pdata_expected_caller_lo = (uintptr_t)&pdata_test_caller;
            g_pdata_expected_caller_hi = (uintptr_t)&pdata_test_caller + 0x100u;

            PerfOptStubHeader hdr;
            memset(&hdr, 0, sizeof(hdr));
            hdr.enabled = 1;
            hdr.dispatch_fn = (uintptr_t)&pdata_test_dispatch;
            hdr.orig_target = (uintptr_t)page; /* never jumped to because dispatch returns 1 */

            memset(page, 0xCC, 256u);
            uint32_t s = perfopt_stub_copy_and_bind(
                (uint8_t*)page, 192u,
                perfopt_stub_prologue_void_gate_start,
                perfopt_stub_prologue_void_gate_end,
                (uint64_t)(uintptr_t)&hdr);
            int reg_ok = perfopt_stub_register_unwind(
                page, 0u,
                PERFOPT_UNWIND_VOID_GATE_SUB_OFF,
                PERFOPT_UNWIND_VOID_GATE_END_OFF,
                PERFOPT_UNWIND_VOID_GATE_ALLOC);
            int fin_ok = (s > 0u) && perfopt_stub_finalize_rx(page, s);
            if (!reg_ok || !fin_ok) {
                printf("W6_PDATA_UNWIND_FAIL: reg_ok=%d fin_ok=%d s=%u\n", reg_ok, fin_ok, s);
                pdata_fails++;
            } else {
                void (*stub_fn)(uintptr_t) = (void (*)(uintptr_t))page;
                pdata_test_caller(stub_fn);
                if (!g_pdata_rf_found || !g_pdata_caller_seen) {
                    printf("W6_PDATA_UNWIND_FAIL: rf_found=%d caller_seen=%d\n", g_pdata_rf_found, g_pdata_caller_seen);
                    pdata_fails++;
                }
            }
            DWORD64 img_after = 0;
            uintptr_t probe_pc = (uintptr_t)page + PERFOPT_UNWIND_VOID_GATE_SUB_OFF + 0x20u;
            perfopt_free_executable_page(page);
            if (RtlLookupFunctionEntry((DWORD64)probe_pc, &img_after, NULL) != NULL) {
                printf("W6_PDATA_UNWIND_FAIL: RUNTIME_FUNCTION leaked after free\n");
                pdata_fails++;
            }
        }
        /* Static PE .pdata check on perfopt_void_gate_static_body */
        {
            DWORD64 img_s = 0;
            uintptr_t s_pc = (uintptr_t)&perfopt_void_gate_static_body + 0x20u;
            PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry((DWORD64)s_pc, &img_s, NULL);
            if (rf == NULL || img_s == 0) {
                printf("W6_PDATA_UNWIND_FAIL: static PE .pdata missing for perfopt_void_gate_static_body\n");
                pdata_fails++;
            }
        }
        /* SupportRigidbody stub PERFOPT_UNWIND_SUPP_RB_END_OFF exact instruction boundary check */
        if (memcmp(perfopt_stub_support_rb_track_start + PERFOPT_UNWIND_SUPP_RB_END_OFF - 4u, "\x48\x83\xC4\x58", 4u) != 0) {
            printf("W6_PDATA_UNWIND_FAIL: PERFOPT_UNWIND_SUPP_RB_END_OFF add rsp, 0x58 mismatch\n");
            pdata_fails++;
        }
        printf("W6_PDATA_UNWIND_FAILS=%d\n", pdata_fails);
        fails += pdata_fails;
    }

    /* --- Test 2: P0 PhysicsSimOpt --- */
    {
        int p0_fails = 0;
        perfopt_driver_reset_clock();
        perfopt_phys_sim_reset_state();
        perfopt_phys_sim_set_target_hz(50); /* 20000 us period */
        perfopt_phys_sim_set_priority_hz(0); /* Legacy uncapped baseline checks below */
        perfopt_phys_sim_set_sleep_skip(1);
        perfopt_phys_sim_set_fresh_grace_ms(500);
        perfopt_phys_sim_set_camera(0.0f, 0.0f, 0.0f, 1);
        perfopt_phys_sim_test_set_grenades(0);

        struct MockRbObj { uintptr_t pad0; uintptr_t pad1; uintptr_t cached; } rb1 = { 0, 0, 1 };
        struct MockRbData { uintptr_t rb; uintptr_t vis; } rb_arr[1] = { { (uintptr_t)&rb1, 0 } };
        uint8_t arr_buf[0x20 + sizeof(rb_arr)];
        memset(arr_buf, 0, sizeof(arr_buf));
        memcpy(arr_buf + 0x20, rb_arr, sizeof(rb_arr));
        struct MockList { uintptr_t k; uintptr_t m; uintptr_t items; int32_t size; int32_t ver; } rb_list = {
            0, 0, (uintptr_t)arr_buf, 1, 1
        };
        uintptr_t list_slot = (uintptr_t)&rb_list;
        uintptr_t cos_b = 0x500000ULL, cos_e = 0x501000ULL;
        perfopt_phys_sim_set_cosmetic_ranges(&cos_b, &cos_e, 1);
        perfopt_phys_sim_set_layout(
            (uintptr_t)&list_slot, 0x10, 0x10, 0x18, 0x20, 16, 0,
            -1, -1,
            (uintptr_t)&mock_rb_is_sleeping, 1u,
            (uintptr_t)&mock_rb_get_pos, 1u);

        g_mock_rb_sleeping = 0;
        g_mock_rb_pos[0] = 100.0f; /* far from camera */

        perfopt_driver_begin_frame_ex(1, 5000u);
        perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x500100ULL); /* cosmetic */

        float r1 = perfopt_phys_sim_test_step(0.005f); /* initial run */
        perfopt_driver_begin_frame_ex(2, 5000u);
        float r2 = perfopt_phys_sim_test_step(0.005f); /* 5ms < 20ms -> skip */
        perfopt_driver_begin_frame_ex(3, 5000u);
        float r3 = perfopt_phys_sim_test_step(0.005f); /* 10ms < 20ms -> skip */
        perfopt_driver_begin_frame_ex(4, 5000u);
        float r4 = perfopt_phys_sim_test_step(0.005f); /* 15ms < 20ms -> skip */
        perfopt_driver_begin_frame_ex(5, 5000u);
        float r5 = perfopt_phys_sim_test_step(0.005f); /* 20ms >= 20ms -> run with accumulated 0.020f */
        if (r1 <= 0.0f || r2 != 0.0f || r3 != 0.0f || r4 != 0.0f || fabsf(r5 - 0.020f) > 0.002f) {
            printf("W6_PHYS_SIM_FAIL: hz cap r=(%.4f, %.4f, %.4f, %.4f, %.4f)\n", r1, r2, r3, r4, r5);
            p0_fails++;
        }

        /* Sleep skip after >= 500ms fresh grace period (120 * 5ms = 600ms). */
        g_mock_rb_sleeping = 1;
        for (int f = 6; f < 120; ++f) perfopt_driver_begin_frame_ex(f, 5000u);
        float r_slp = perfopt_phys_sim_test_step(0.005f);
        if (r_slp != 0.0f) {
            printf("W6_PHYS_SIM_FAIL: expected sleep skip 0, got %.4f\n", r_slp);
            p0_fails++;
        }

        /* Active grenade forces full rate even when sleeping. */
        perfopt_phys_sim_test_set_grenades(1);
        float r_gr = perfopt_phys_sim_test_step(0.005f);
        perfopt_phys_sim_test_set_grenades(0);
        if (fabsf(r_gr - 0.005f) > 1e-5f) {
            printf("W6_PHYS_SIM_FAIL: expected grenade force 0.005, got %.4f\n", r_gr);
            p0_fails++;
        }

        /* Exempt caller forces full rate ONLY while awake; sleeping exempt allows sleep-skip, waking resumes immediately. */
        perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x900100ULL);
        g_mock_rb_sleeping = 0;
        float r_ex_awake = perfopt_phys_sim_test_step(0.005f);
        g_mock_rb_sleeping = 1;
        float r_ex_sleep = perfopt_phys_sim_test_step(0.005f);
        g_mock_rb_sleeping = 0;
        float r_ex_wake = perfopt_phys_sim_test_step(0.005f);
        if (fabsf(r_ex_awake - 0.005f) > 1e-5f || r_ex_sleep != 0.0f || fabsf(r_ex_wake - 0.005f) > 1e-5f) {
            printf("W6_PHYS_SIM_FAIL: exempt awake/sleep/wake=(%.4f, %.4f, %.4f)\n", r_ex_awake, r_ex_sleep, r_ex_wake);
            p0_fails++;
        }

        /* Throwable grenade list forces full rate while awake, skips when sleeping (e.g. settled smoke grenade). */
        {
            struct MockThrowable { uintptr_t pad0; uintptr_t pad1; uintptr_t cached; uintptr_t rb; } thr = { 0, 0, 1, (uintptr_t)&rb1 };
            uint8_t thr_arr[0x20 + sizeof(uintptr_t)];
            memset(thr_arr, 0, sizeof(thr_arr));
            *(uintptr_t*)(thr_arr + 0x20) = (uintptr_t)&thr;
            struct MockList thr_list = { 0, 0, (uintptr_t)thr_arr, 1, 1 };
            struct MockHydra { uintptr_t pad0; uintptr_t list; } hydra = { 0, (uintptr_t)&thr_list };
            struct MockGw { uintptr_t pad0; uintptr_t pad1; uintptr_t cached; uintptr_t grenades; } gw = { 0, 0, 1, (uintptr_t)&hydra };
            perfopt_phys_sim_set_layout(
                (uintptr_t)&list_slot, 0x10, 0x10, 0x18, 0x20, 16, 0,
                (int32_t)offsetof(struct MockGw, grenades),
                (int32_t)offsetof(struct MockHydra, list),
                (uintptr_t)&mock_rb_is_sleeping, 1u,
                (uintptr_t)&mock_rb_get_pos, 1u);
            perfopt_phys_sim_set_throwable_rb_off((int32_t)offsetof(struct MockThrowable, rb));
            perfopt_phys_sim_set_gameworld((uintptr_t)&gw);
            perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x500100ULL);
            for (int f = 121; f <= 260; ++f) perfopt_driver_begin_frame_ex(f, 5000u);
            g_mock_rb_sleeping = 1;
            float r_smk_slp = perfopt_phys_sim_test_step(0.005f);
            g_mock_rb_sleeping = 0;
            float r_smk_awk = perfopt_phys_sim_test_step(0.005f);
            if (r_smk_slp != 0.0f || fabsf(r_smk_awk - 0.005f) > 1e-5f) {
                printf("W6_PHYS_SIM_FAIL: grenade sleep/awake=(%.4f, %.4f)\n", r_smk_slp, r_smk_awk);
                p0_fails++;
            }
            perfopt_phys_sim_set_gameworld(0);
            perfopt_phys_sim_set_throwable_rb_off(-1);
        }

        /* 1,500 cosmetic bodies (> old 128-slot cap) must NOT evict rb1 or trigger false exempt_forced. */
        perfopt_phys_sim_set_raid_active(1);
        perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x500100ULL);
        g_mock_rb_sleeping = 1;
        uint64_t ex_before = 0, sup_ex_before = 0;
        perfopt_phys_sim_hook_get_stats(NULL, NULL, NULL, &ex_before, NULL, NULL, NULL, &sup_ex_before, NULL, NULL);
        for (int k = 1; k <= 1500; ++k) {
            perfopt_phys_sim_test_support_notify((uintptr_t)(0x20000000ULL + (uintptr_t)k * 0x40ULL), 0x500120ULL);
        }
        for (int f = 121; f <= 240; ++f) perfopt_driver_begin_frame_ex(f, 5000u);
        float r_big = perfopt_phys_sim_test_step(0.005f);
        uint64_t ex_after = 0, sup_ex_after = 0;
        perfopt_phys_sim_hook_get_stats(NULL, NULL, NULL, &ex_after, NULL, NULL, NULL, &sup_ex_after, NULL, NULL);
        if (r_big != 0.0f || ex_after != ex_before || sup_ex_after != sup_ex_before) {
            printf("W6_PHYS_SIM_FAIL: 1500-body eviction test r=%.4f ex=%llu->%llu sup_ex=%llu->%llu\n",
                   r_big, (unsigned long long)ex_before, (unsigned long long)ex_after,
                   (unsigned long long)sup_ex_before, (unsigned long long)sup_ex_after);
            p0_fails++;
        }

        /* Near-camera (<18m) fresh cosmetic ragdoll:
         *  - fresh_near_hz = 0: 100% uncapped full frame rate (clamped <= 33.3ms);
         *  - fresh_near_hz = 60: bounded ~16.67ms rate during 650ms grace;
         *  - Backpressure guard: on >=22ms frames, skip consecutive-frame Simulate calls and clamp <= 22.2ms;
         *  - quality == 0.0f from a non-whitelisted caller counts as cosmetic, quality > 0.0f stays exempt. */
        {
            perfopt_driver_reset_clock();
            perfopt_phys_sim_reset_state();
            perfopt_phys_sim_set_target_hz(55);
            perfopt_phys_sim_set_fresh_near_hz(0);
            perfopt_phys_sim_set_sleep_skip(1);
            perfopt_phys_sim_set_fresh_grace_ms(650);
            perfopt_phys_sim_set_camera(0.0f, 0.0f, 0.0f, 1);
            perfopt_phys_sim_test_set_grenades(0);
            g_mock_rb_sleeping = 0;
            g_mock_rb_pos[0] = 3.0f; /* < 18m near camera */
            perfopt_driver_begin_frame_ex(1, 5000u);
            perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x500100ULL);
            float fn1 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(2, 5000u);
            float fn2 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(3, 5000u);
            float fn3 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(4, 5000u);
            float fn4 = perfopt_phys_sim_test_step(0.005f);
            if (fabsf(fn1 - 0.005f) > 1e-5f || fabsf(fn2 - 0.005f) > 1e-5f
                || fabsf(fn3 - 0.005f) > 1e-5f || fabsf(fn4 - 0.005f) > 1e-5f)
            {
                printf("W6_PHYS_SIM_FAIL: near-camera fresh uncapped (%.4f, %.4f, %.4f, %.4f)\n",
                       fn1, fn2, fn3, fn4);
                p0_fails++;
            }

            /* fresh_near_hz = 60 (~16.67ms period): runs f=5, skips f=6..8 at 5ms dt, runs f=9 (~0.020f). */
            perfopt_driver_reset_clock();
            perfopt_phys_sim_reset_state();
            perfopt_phys_sim_set_fresh_near_hz(60);
            perfopt_phys_sim_set_camera(0.0f, 0.0f, 0.0f, 1);
            perfopt_driver_begin_frame_ex(5, 5000u);
            perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x500100ULL);
            float bd1 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(6, 5000u);
            float bd2 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(7, 5000u);
            float bd3 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(8, 5000u);
            float bd4 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(9, 5000u);
            float bd5 = perfopt_phys_sim_test_step(0.005f);
            if (bd1 <= 0.0f || bd2 != 0.0f || bd3 != 0.0f || bd4 != 0.0f || fabsf(bd5 - 0.020f) > 0.002f) {
                printf("W6_PHYS_SIM_FAIL: near-camera fresh bounded 60Hz (%.4f, %.4f, %.4f, %.4f, %.4f)\n",
                       bd1, bd2, bd3, bd4, bd5);
                p0_fails++;
            }

            /* 1% Low backpressure guard on heavy frames (>=22ms): never stack consecutive frames,
             * accumulate true wall-clock dt (clamped <= 0.100f) so low-FPS ragdolls keep 1.0x speed. */
            perfopt_driver_reset_clock();
            perfopt_phys_sim_reset_state();
            perfopt_phys_sim_set_camera(0.0f, 0.0f, 0.0f, 1);
            perfopt_driver_begin_frame_ex(10, 28000u);
            perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x500100ULL);
            float bp1 = perfopt_phys_sim_test_step(0.028f); /* runs at 0.028f */
            perfopt_driver_begin_frame_ex(11, 28000u);
            float bp2 = perfopt_phys_sim_test_step(0.028f); /* consecutive heavy frame -> MUST skip */
            perfopt_driver_begin_frame_ex(12, 28000u);
            float bp3 = perfopt_phys_sim_test_step(0.028f); /* runs full accumulated 0.056f (1.0x real-time) */
            perfopt_driver_begin_frame_ex(13, 150000u);
            float bp4 = perfopt_phys_sim_test_step(0.150f); /* consecutive heavy frame -> skip, acc clamped <= 0.100f */
            perfopt_driver_begin_frame_ex(14, 150000u);
            float bp5 = perfopt_phys_sim_test_step(0.150f); /* freeze spike clamped <= 0.1001f */
            if (fabsf(bp1 - 0.028f) > 1e-4f || bp2 != 0.0f || fabsf(bp3 - 0.056f) > 1e-4f
                || bp4 != 0.0f || bp5 <= 0.099f || bp5 > 0.1001f)
            {
                printf("W6_PHYS_SIM_FAIL: backpressure real-time dt (%.4f, %.4f, %.4f, %.4f, %.4f)\n",
                       bp1, bp2, bp3, bp4, bp5);
                p0_fails++;
            }

            /* Quality.Low (0.0f) from non-whitelisted caller = cosmetic; quality=1.0f = exempt. */
            uint64_t se_before = 0, se_mid = 0, se_after = 0;
            perfopt_phys_sim_hook_get_stats(NULL, NULL, NULL, NULL, NULL, NULL, NULL, &se_before, NULL, NULL);
            perfopt_phys_sim_test_support_notify_ex((uintptr_t)&rb1, 0x900100ULL, 0x00000000u);
            perfopt_phys_sim_hook_get_stats(NULL, NULL, NULL, NULL, NULL, NULL, NULL, &se_mid, NULL, NULL);
            perfopt_phys_sim_test_support_notify_ex((uintptr_t)&rb1, 0x900100ULL, 0x3F800000u);
            perfopt_phys_sim_hook_get_stats(NULL, NULL, NULL, NULL, NULL, NULL, NULL, &se_after, NULL, NULL);
            if (se_mid != se_before || se_after != se_before + 1u) {
                printf("W6_PHYS_SIM_FAIL: quality tagger se=(%llu,%llu,%llu)\n",
                       (unsigned long long)se_before, (unsigned long long)se_mid, (unsigned long long)se_after);
                p0_fails++;
            }

            /* Restore clean state and advance past 650ms grace window -> 55 Hz cap (~18.18ms period). */
            perfopt_driver_reset_clock();
            perfopt_phys_sim_reset_state();
            perfopt_phys_sim_set_camera(0.0f, 0.0f, 0.0f, 1);
            perfopt_driver_begin_frame_ex(13, 5000u);
            perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x500100ULL);
            for (int f = 14; f <= 150; ++f) perfopt_driver_begin_frame_ex(f, 5000u);
            float ag0 = perfopt_phys_sim_test_step(0.005f); /* anchor run after grace expiry */
            perfopt_driver_begin_frame_ex(151, 5000u);
            float ag1 = perfopt_phys_sim_test_step(0.005f); /* 5ms < 18.18ms -> skip */
            perfopt_driver_begin_frame_ex(152, 5000u);
            float ag2 = perfopt_phys_sim_test_step(0.005f); /* 10ms < 18.18ms -> skip */
            perfopt_driver_begin_frame_ex(153, 5000u);
            float ag3 = perfopt_phys_sim_test_step(0.005f); /* 15ms < 18.18ms -> skip */
            perfopt_driver_begin_frame_ex(154, 5000u);
            float ag4 = perfopt_phys_sim_test_step(0.005f); /* 20ms >= 18.18ms -> run with 0.020f */
            if (ag0 <= 0.0f || ag1 != 0.0f || ag2 != 0.0f || ag3 != 0.0f || fabsf(ag4 - 0.020f) > 0.002f) {
                printf("W6_PHYS_SIM_FAIL: post-grace 55Hz cap (%.4f, %.4f, %.4f, %.4f, %.4f)\n",
                       ag0, ag1, ag2, ag3, ag4);
                p0_fails++;
            }

            g_mock_rb_sleeping = 1;
            perfopt_driver_begin_frame_ex(155, 5000u);
            float ag_slp = perfopt_phys_sim_test_step(0.005f);
            if (ag_slp != 0.0f) {
                printf("W6_PHYS_SIM_FAIL: near-camera settled sleep skip %.4f\n", ag_slp);
                p0_fails++;
            }
            perfopt_phys_sim_set_fresh_near_hz(60);
        }

        /* Wave 7A-1: PriorityTargetHz (65 Hz) & RB_FLAG_VEHICLE near (<=45m) vs far (>45m) */
        {
            perfopt_driver_reset_clock();
            perfopt_phys_sim_reset_state();
            perfopt_phys_sim_set_target_hz(40);      /* 25000 us period for far/cosmetic */
            perfopt_phys_sim_set_priority_hz(65);    /* 15384 us period for grenades/exempt/near vehicles */
            perfopt_phys_sim_set_sleep_skip(1);
            perfopt_phys_sim_set_camera(0.0f, 0.0f, 0.0f, 1);
            perfopt_phys_sim_test_set_grenades(0);

            uintptr_t veh_b = 0x700000ULL, veh_e = 0x701000ULL;
            perfopt_phys_sim_set_vehicle_ranges(&veh_b, &veh_e, 1);
            perfopt_phys_sim_test_support_notify((uintptr_t)&rb1, 0x700100ULL); /* RB_FLAG_VEHICLE */

            /* Near vehicle (25m <= 45m): 65 Hz (~15.38ms) -> runs f1, skips f2..f4 (5ms, 10ms, 15ms), runs f5 (20ms). */
            g_mock_rb_sleeping = 0;
            g_mock_rb_pos[0] = 25.0f;
            perfopt_driver_begin_frame_ex(1, 5000u);
            float vn1 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(2, 5000u);
            float vn2 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(3, 5000u);
            float vn3 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(4, 5000u);
            float vn4 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(5, 5000u);
            float vn5 = perfopt_phys_sim_test_step(0.005f);
            if (vn1 <= 0.0f || vn2 != 0.0f || vn3 != 0.0f || vn4 != 0.0f || fabsf(vn5 - 0.020f) > 0.001f) {
                printf("W6_PHYS_SIM_FAIL: near vehicle 65Hz (%.4f, %.4f, %.4f, %.4f, %.4f)\n",
                       vn1, vn2, vn3, vn4, vn5);
                p0_fails++;
            }

            /* Far vehicle (80m > 45m): falls back to TargetHz=40 (25ms) -> skips 5..20ms, runs at 25ms (0.025f)! */
            g_mock_rb_pos[0] = 80.0f;
            perfopt_driver_begin_frame_ex(6, 5000u);
            float vf1 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(7, 5000u);
            float vf2 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(8, 5000u);
            float vf3 = perfopt_phys_sim_test_step(0.005f);
            perfopt_driver_begin_frame_ex(9, 5000u);
            float vf4 = perfopt_phys_sim_test_step(0.005f); /* 20ms < 25ms -> skip */
            perfopt_driver_begin_frame_ex(10, 5000u);
            float vf5 = perfopt_phys_sim_test_step(0.005f); /* 25ms >= 25ms -> run 0.025f */
            if (vf1 != 0.0f || vf2 != 0.0f || vf3 != 0.0f || vf4 != 0.0f || fabsf(vf5 - 0.025f) > 0.001f) {
                printf("W6_PHYS_SIM_FAIL: far vehicle 40Hz (%.4f, %.4f, %.4f, %.4f, %.4f)\n",
                       vf1, vf2, vf3, vf4, vf5);
                p0_fails++;
            }

            /* Sleeping vehicle skips cleanly, and waking after >16ms runs immediately (no sleep timestamp poison). */
            g_mock_rb_sleeping = 1;
            perfopt_driver_begin_frame_ex(11, 5000u);
            float vs1 = perfopt_phys_sim_test_step(0.005f);
            for (int f = 12; f <= 15; ++f) {
                perfopt_driver_begin_frame_ex(f, 5000u);
                if (perfopt_phys_sim_test_step(0.005f) != 0.0f) p0_fails++;
            }
            g_mock_rb_sleeping = 0;
            g_mock_rb_pos[0] = 25.0f;
            perfopt_driver_begin_frame_ex(16, 5000u);
            float vw1 = perfopt_phys_sim_test_step(0.005f); /* 30ms since f10 -> immediate wake run */
            if (vs1 != 0.0f || fabsf(vw1 - 0.005f) > 1e-4f) {
                printf("W6_PHYS_SIM_FAIL: vehicle sleep/wake=(%.4f, %.4f)\n", vs1, vw1);
                p0_fails++;
            }

            /* Active grenade at PriorityTargetHz=65 -> bounded 65 Hz with exact dt accumulation. */
            perfopt_phys_sim_test_set_grenades(1);
            perfopt_driver_begin_frame_ex(17, 5000u);
            float wg1 = perfopt_phys_sim_test_step(0.005f); /* 5ms < 15.38ms -> skip */
            perfopt_driver_begin_frame_ex(18, 5000u);
            float wg2 = perfopt_phys_sim_test_step(0.005f); /* 10ms -> skip */
            perfopt_driver_begin_frame_ex(19, 5000u);
            float wg3 = perfopt_phys_sim_test_step(0.005f); /* 15ms -> skip */
            perfopt_driver_begin_frame_ex(20, 5000u);
            float wg4 = perfopt_phys_sim_test_step(0.005f); /* 20ms -> run 0.020f */
            perfopt_phys_sim_test_set_grenades(0);
            if (wg1 != 0.0f || wg2 != 0.0f || wg3 != 0.0f || fabsf(wg4 - 0.020f) > 0.001f) {
                printf("W6_PHYS_SIM_FAIL: bounded grenade 65Hz (%.4f, %.4f, %.4f, %.4f)\n",
                       wg1, wg2, wg3, wg4);
                p0_fails++;
            }

            uint64_t veh_forced = 0, sup_veh = 0;
            perfopt_phys_sim_get_priority_stats(&veh_forced, &sup_veh);
            if (veh_forced == 0u || sup_veh == 0u) {
                printf("W6_PHYS_SIM_FAIL: priority stats veh_forced=%llu sup_veh=%llu\n",
                       (unsigned long long)veh_forced, (unsigned long long)sup_veh);
                p0_fails++;
            }

            perfopt_phys_sim_set_vehicle_ranges(NULL, NULL, 0);
            perfopt_phys_sim_set_target_hz(55);
            perfopt_phys_sim_set_priority_hz(65);
        }

        /* Reset layout pointers so later tests don't touch stack addresses. */
        perfopt_phys_sim_set_raid_active(0);
        perfopt_phys_sim_set_layout(0, 0x10, 0, 0, 0, 0, 0, -1, -1, 0, 0, 0, 0);
        perfopt_phys_sim_reset_state();
        printf("W6_PHYS_SIM_FAILS=%d\n", p0_fails);
        fails += p0_fails;
    }

    /* --- Test 3: P3 BotGroupHostility de-LINQ + dirty gate --- */
    {
        int p3_fails = 0;
        uint8_t arr_buf[0x20 + 3 * sizeof(uintptr_t)];
        memset(arr_buf, 0, sizeof(arr_buf));
        uintptr_t* elems = (uintptr_t*)(arr_buf + 0x20);
        elems[0] = 0x1111ULL;
        elems[1] = 0x2222ULL;
        elems[2] = 0x3333ULL;
        struct MockList2 { uintptr_t k; uintptr_t m; uintptr_t items; int32_t size; int32_t ver; } mem_list = {
            0, 0, (uintptr_t)arr_buf, 3, 1
        };
        struct MockGroup { uintptr_t pad[2]; uintptr_t members; } grp = { {0, 0}, (uintptr_t)&mem_list };
        struct MockHs { uintptr_t pad[2]; int32_t count; int32_t pad2; } hs = { {0, 0}, 0, 0 };
        struct MockInner { uintptr_t pad0; uintptr_t hs_hit; uint8_t flag0; uint8_t pad[7]; } inner = { 0, (uintptr_t)&hs, 0, {0} };
        struct MockHos { uintptr_t pad0; uintptr_t inner; uintptr_t owned_grp; } hos = { 0, (uintptr_t)&inner, (uintptr_t)&grp };

        /* Install hostility hook on a temporary mock 15B prologue page so list_size_off/list_ver_off match MockList2 (0x18/0x1C). */
        uint8_t* hpage = (uint8_t*)perfopt_alloc_near_executable_page((uintptr_t)&perfopt_run_part6_wave6);
        int h_inst = 0;
        if (hpage != NULL) {
            static const uint8_t kHosPro15[15] = {
                0x48u, 0x8Bu, 0xC4u,
                0x48u, 0x89u, 0x58u, 0x10u,
                0x48u, 0x89u, 0x70u, 0x20u,
                0x48u, 0x89u, 0x48u, 0x08u
            };
            memset(hpage, 0x90, 4096u);
            memcpy(hpage, kHosPro15, 15u);
            hpage[15u] = 0xC3u;
            FlushInstructionCache(GetCurrentProcess(), hpage, 32u);
            h_inst = perfopt_hostility_hook_install((uintptr_t)hpage, 8, 0x18, 0x1C, 0);
        }
        if (!h_inst) {
            printf("W6_HOSTILITY_P3_FAIL: mock install failed\n");
            p3_fails++;
        }

        int32_t c_offs[1] = { (int32_t)offsetof(struct MockInner, hs_hit) };
        int32_t c_kind[1] = { 0 };
        int32_t b_offs[1] = { (int32_t)offsetof(struct MockInner, flag0) };
        perfopt_bots_ctrl_set_gameworld(0);
        perfopt_hostility_set_dirty_layout(-1, 0x10, 0x20, 0x10, 0x08, 0x10, 0x10, -1, -1, c_offs, c_kind, 1, b_offs, 1);
        perfopt_hostility_p3_set_enabled(1, 1);
        perfopt_hostility_set_fallback_ms(333);
        perfopt_hostility_hook_reset_cache();

        uint8_t hit1 = perfopt_hostility_test_contains((uintptr_t)&mem_list, 0x2222ULL);
        uint8_t miss1 = perfopt_hostility_test_contains((uintptr_t)&mem_list, 0x9999ULL);
        if (hit1 != 1u || miss1 != 0u) {
            printf("W6_HOSTILITY_P3_FAIL: contains hit=%u miss=%u\n", hit1, miss1);
            p3_fails++;
        }

        /* 250-member group (> old 128 cap) must stay on native scan path without falling back. */
        {
            uint8_t big_arr[0x20 + 250 * sizeof(uintptr_t)];
            memset(big_arr, 0, sizeof(big_arr));
            uintptr_t* big_elems = (uintptr_t*)(big_arr + 0x20);
            for (int k = 0; k < 250; ++k) {
                big_elems[k] = 0x50000ULL + (uintptr_t)k * 8u;
            }
            struct MockList2 big_list = { 0, 0, (uintptr_t)big_arr, 250, 1 };
            uint8_t hit250 = perfopt_hostility_test_contains((uintptr_t)&big_list, big_elems[249]);
            uint8_t miss250 = perfopt_hostility_test_contains((uintptr_t)&big_list, 0x999999ULL);
            if (hit250 != 1u || miss250 != 0u) {
                printf("W6_HOSTILITY_P3_FAIL: 250-member contains hit=%u miss=%u\n", hit250, miss250);
                p3_fails++;
            }
        }

        perfopt_driver_reset_clock();
        perfopt_driver_begin_frame_ex(1, 10000u);
        int32_t s0 = perfopt_hostility_test_should_skip((uintptr_t)&hos); /* initial insert (staggered phase_off) */
        perfopt_hostility_test_bump_event();
        perfopt_driver_begin_frame_ex(2, 10000u);
        int32_t s1 = perfopt_hostility_test_should_skip((uintptr_t)&hos); /* dirty wakeup anchors last_us = now_us */
        perfopt_driver_begin_frame_ex(3, 10000u);
        int32_t s2 = perfopt_hostility_test_should_skip((uintptr_t)&hos); /* clean, 10ms < 333ms -> skip */
        hs.count = 1; /* hit aggro rule changed */
        perfopt_driver_begin_frame_ex(4, 10000u);
        int32_t s3 = perfopt_hostility_test_should_skip((uintptr_t)&hos); /* 0-frame wakeup */
        perfopt_driver_begin_frame_ex(5, 10000u);
        int32_t s4 = perfopt_hostility_test_should_skip((uintptr_t)&hos); /* clean -> skip */
        perfopt_hostility_test_bump_event();
        perfopt_driver_begin_frame_ex(6, 10000u);
        int32_t s5 = perfopt_hostility_test_should_skip((uintptr_t)&hos); /* event wakeup */
        if (s0 != 0 || s1 != 0 || s2 != 1 || s3 != 0 || s4 != 1 || s5 != 0) {
            printf("W6_HOSTILITY_P3_FAIL: skip seq=(%d,%d,%d,%d,%d,%d) exp=(0,0,1,0,1,0)\n", s0, s1, s2, s3, s4, s5);
            p3_fails++;
        }
        if (h_inst) {
            perfopt_hostility_hook_uninstall();
        }
        if (hpage != NULL) {
            perfopt_free_executable_page(hpage);
        }
        perfopt_hostility_hook_reset_cache();
        printf("W6_HOSTILITY_P3_FAILS=%d\n", p3_fails);
        fails += p3_fails;
    }

    /* --- Test 4: Item D ArmorLogOpt single-site literal-verified NOP/restore --- */
    {
        int d_fails = 0;
        uint8_t* page = (uint8_t*)perfopt_alloc_near_executable_page((uintptr_t)&perfopt_run_part6_wave6);
        if (page == NULL) {
            printf("W6_ARMOR_LOG_FAIL: alloc_near failed\n");
            d_fails++;
        } else {
            memset(page, 0x90, 4096u);
            uintptr_t fn_base = (uintptr_t)page;
            uintptr_t lit_slot = (uintptr_t)(page + 0x800u);
            *(uint64_t*)lit_slot = 0xA0001C9DULL;
            uintptr_t fake_log = (uintptr_t)(page + 0x900u);
            page[0x900u] = 0xC3u;

            /* +0x2D8: 48 8B 0D <disp32> 33 D2 E8 <rel32> */
            uintptr_t mov_at = fn_base + 0x2D8u;
            int32_t disp = (int32_t)((intptr_t)lit_slot - (intptr_t)(mov_at + 7u));
            page[0x2D8u] = 0x48u; page[0x2D9u] = 0x8Bu; page[0x2DAu] = 0x0Du;
            memcpy(page + 0x2DBu, &disp, 4u);
            page[0x2DFu] = 0x33u; page[0x2E0u] = 0xD2u;
            uintptr_t call_at = fn_base + 0x2E1u;
            int32_t rel = (int32_t)((intptr_t)fake_log - (intptr_t)(call_at + 5u));
            page[0x2E1u] = 0xE8u;
            memcpy(page + 0x2E2u, &rel, 4u);
            uint8_t orig5[5];
            memcpy(orig5, page + 0x2E1u, 5u);

            /* Wrong literal token must fail closed. */
            *(uint64_t*)lit_slot = 0xA0001234ULL;
            if (perfopt_armor_log_hook_install(fn_base, fake_log) != 0) {
                printf("W6_ARMOR_LOG_FAIL: wrong token should fail closed\n");
                d_fails++;
            }

            *(uint64_t*)lit_slot = 0xA0001C9DULL;
            if (perfopt_armor_log_hook_install(fn_base, fake_log) != 1) {
                printf("W6_ARMOR_LOG_FAIL: valid token install failed\n");
                d_fails++;
            } else {
                perfopt_armor_log_hook_set_enabled(1);
                if (memcmp(page + 0x2E1u, kPerfOptX64Nop5, 5u) != 0) {
                    printf("W6_ARMOR_LOG_FAIL: expected NOP5 when enabled\n");
                    d_fails++;
                }
                perfopt_armor_log_hook_uninstall();
                if (memcmp(page + 0x2E1u, orig5, 5u) != 0) {
                    printf("W6_ARMOR_LOG_FAIL: expected orig5 restored on uninstall\n");
                    d_fails++;
                }
            }
            perfopt_free_executable_page(page);
        }
        printf("W6_ARMOR_LOG_FAILS=%d\n", d_fails);
        fails += d_fails;
    }

    /* --- Test 5 (v0.32.0): Pause clock freeze (dt_us == 0u) and clean resume --- */
    {
        int p_fails = 0;
        perfopt_driver_reset_clock();
        perfopt_driver_begin_frame_ex(1, 10000u);
        uint64_t t1 = perfopt_driver_get_clock_us();
        /* Paused frames (Time.timeScale == 0 => dt_us == 0u) must NOT advance wall clock */
        for (int f = 2; f <= 20; ++f) {
            perfopt_driver_begin_frame_ex(f, 0u);
        }
        uint64_t t_paused = perfopt_driver_get_clock_us();
        if (t_paused != t1) {
            printf("W6_PAUSE_CLOCK_FAIL: expected frozen clock=%llu got=%llu\n",
                (unsigned long long)t1, (unsigned long long)t_paused);
            p_fails++;
        }
        /* Resume with dt_us=5000u must advance clock normally */
        perfopt_driver_begin_frame_ex(21, 5000u);
        uint64_t t_resumed = perfopt_driver_get_clock_us();
        if (t_resumed != t1 + 5000ULL) {
            printf("W6_PAUSE_CLOCK_FAIL: expected resumed clock=%llu got=%llu\n",
                (unsigned long long)(t1 + 5000ULL), (unsigned long long)t_resumed);
            p_fails++;
        }
        perfopt_driver_reset_clock();
        printf("W6_PAUSE_CLOCK_FAILS=%d\n", p_fails);
        fails += p_fails;
    }

    /* --- Test 6 (Wave 7A-2): Native PlayerLoopSystem::updateFunction EarlyUpdate Sync --- */
    {
        int s_fails = 0;
        g_mock_phys_sync_calls = 0u;
        g_mock_time_frame = 777;
        perfopt_phys_sync_early_init((uintptr_t)&mock_phys_sync_fn, (uintptr_t)&mock_time_frame_fn);
        perfopt_phys_sync_early_set_state(1, 1, 1);

        void (**slot)(void) = (void (**)(void))perfopt_phys_sync_early_get_fn_slot();
        if (slot == NULL || *slot == NULL) {
            printf("W7_PHYS_SYNC_EARLY_FAIL: fn_slot null\n");
            s_fails++;
        } else {
            (*slot)(); /* first call -> sync #1 */
            (*slot)(); /* same epoch -> skip */
            (*slot)(); /* same epoch -> skip */
            perfopt_notify_fixed_update_step();
            (*slot)(); /* new epoch -> sync #2 */

            uint64_t ps = 0, ec = 0, es = 0;
            perfopt_phys_sync_early_get_stats(&ps, &ec, &es);
            if (g_mock_phys_sync_calls != 2u || ps < 2u || es < 2u) {
                printf("W7_PHYS_SYNC_EARLY_FAIL: calls=%u ps=%llu ec=%llu es=%llu\n",
                       g_mock_phys_sync_calls,
                       (unsigned long long)ps, (unsigned long long)ec, (unsigned long long)es);
                s_fails++;
            }
        }
        perfopt_phys_sync_early_set_state(0, 0, 1);
        perfopt_phys_sync_early_init(0u, 0u);
        printf("W7_PHYS_SYNC_EARLY_FAILS=%d\n", s_fails);
        fails += s_fails;
    }

    /* --- Test 7 (Wave 7B-2): Native BotHearingPathOpt 15B prologues --- */
    {
        int h_fails = 0;
        uint8_t* hpage = (uint8_t*)perfopt_alloc_near_executable_page((uintptr_t)&perfopt_run_part6_wave6);
        if (hpage == NULL) {
            printf("W7_BOT_HEARING_FAIL: alloc_near failed\n");
            h_fails++;
        } else {
            /* Mock AddPointToSearch (15B prologue + mov rax, rcx + ret -> returns place_ptr passed via global?) */
            static uintptr_t g_mock_place_ret = 0;
            static uint32_t g_mock_add_calls = 0;
            static uint32_t g_mock_prev_calls = 0;
            /* Layout: add at +0x00, prev at +0x100, helpers at +0x200 */
            static const uint8_t kAddPro15[15] = {
                0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,
                0x48u, 0x89u, 0x74u, 0x24u, 0x10u,
                0x48u, 0x89u, 0x7Cu, 0x24u, 0x18u
            };
            static const uint8_t kPrevPro15[15] = {
                0x48u, 0x89u, 0x5Cu, 0x24u, 0x10u,
                0x48u, 0x89u, 0x6Cu, 0x24u, 0x18u,
                0x48u, 0x89u, 0x7Cu, 0x24u, 0x20u
            };
            memset(hpage, 0x90, 4096u);
            uintptr_t fn_add = (uintptr_t)(hpage + 0x000u);
            uintptr_t fn_prev = (uintptr_t)(hpage + 0x100u);

            /* At +0x0F of fn_add: call +0x200 (inc g_mock_add_calls; return g_mock_place_ret) - actually simpler: return r9 (owner) in rax!
             * Wait: if fn_add returns g_mock_place_ret via movabs rax, ... or via indirect pointer at +0x300,
             * let's read *(uintptr_t*)(rcx + 0x20) as return value! Even simpler: mov rax, [0x300]! */
            memcpy(hpage + 0x000u, kAddPro15, 15u);
            /* movabs rax, &g_mock_add_calls; inc dword [rax]; movabs rax, &g_mock_place_ret; mov rax, [rax]; ret */
            {
                uint8_t* p = hpage + 0x00Fu;
                uint64_t a_cnt = (uint64_t)(uintptr_t)&g_mock_add_calls;
                uint64_t a_ret = (uint64_t)(uintptr_t)&g_mock_place_ret;
                p[0] = 0x48u; p[1] = 0xB8u; memcpy(p + 2, &a_cnt, 8u);
                p[10] = 0xFFu; p[11] = 0x00u; /* inc dword [rax] */
                p[12] = 0x48u; p[13] = 0xB8u; memcpy(p + 14, &a_ret, 8u);
                p[22] = 0x48u; p[23] = 0x8Bu; p[24] = 0x00u; /* mov rax, [rax] */
                p[25] = 0xC3u;
            }
            memcpy(hpage + 0x100u, kPrevPro15, 15u);
            /* movabs rax, &g_mock_prev_calls; inc dword [rax]; mov al, 1; ret */
            {
                uint8_t* p = hpage + 0x10Fu;
                uint64_t p_cnt = (uint64_t)(uintptr_t)&g_mock_prev_calls;
                p[0] = 0x48u; p[1] = 0xB8u; memcpy(p + 2, &p_cnt, 8u);
                p[10] = 0xFFu; p[11] = 0x00u; /* inc dword [rax] */
                p[12] = 0xB0u; p[13] = 0x01u; /* mov al, 1 */
                p[14] = 0xC3u;
            }
            DWORD h_old = 0;
            VirtualProtect(hpage, 4096u, PAGE_EXECUTE_READWRITE, &h_old);
            FlushInstructionCache(GetCurrentProcess(), hpage, 4096u);

            struct MockPlace { uintptr_t klass; float base[3]; uint8_t reach; uint8_t is_come; uint8_t pad[2]; uintptr_t pt; int32_t conn; } place1 = {
                0xCAFEBABEULL, { 10.0f, 1.0f, 20.0f }, 1u, 0u, {0, 0}, 0u, 7
            };
            uint8_t pl_arr[0x20 + sizeof(uintptr_t)];
            memset(pl_arr, 0, sizeof(pl_arr));
            *(uintptr_t*)(pl_arr + 0x20) = (uintptr_t)&place1;
            struct MockPlList { uintptr_t k; uintptr_t m; uintptr_t items; int32_t size; int32_t ver; } pl_list = {
                0, 0, (uintptr_t)pl_arr, 1, 1
            };
            struct MockBotsGrp { uintptr_t pad[4]; uintptr_t places; } grp = {
                { 0, 0, 0, 0 }, (uintptr_t)&pl_list
            };
            struct MockBotMem { uintptr_t goal_enemy; } mem_e = { 0 };
            struct MockBotOwner { uintptr_t mem; } bot_o = { (uintptr_t)&mem_e };

            int32_t offs13[13] = {
                (int32_t)offsetof(struct MockBotsGrp, places),
                (int32_t)offsetof(struct MockPlList, items),
                (int32_t)offsetof(struct MockPlList, size),
                0x20,
                (int32_t)offsetof(struct MockPlace, base),
                (int32_t)offsetof(struct MockPlace, reach),
                (int32_t)offsetof(struct MockPlace, is_come),
                (int32_t)offsetof(struct MockPlace, pt),
                (int32_t)offsetof(struct MockPlace, conn),
                0x10,
                0x10,
                (int32_t)offsetof(struct MockBotOwner, mem),
                (int32_t)offsetof(struct MockBotMem, goal_enemy)
            };

            if (perfopt_bot_hearing_hook_install(fn_add, fn_prev, 0xCAFEBABEULL, offs13) != 1) {
                printf("W7_BOT_HEARING_FAIL: hook_install failed\n");
                h_fails++;
            } else {
                typedef uintptr_t (*AddFn)(uintptr_t, const float*, float, uintptr_t, uint8_t, uint8_t, uintptr_t);
                typedef uint8_t (*PrevFn)(uintptr_t, const float*, uintptr_t, uintptr_t);
                AddFn call_add = (AddFn)fn_add;
                PrevFn call_prev = (PrevFn)fn_prev;

                perfopt_driver_reset_clock();
                perfopt_driver_begin_frame_ex(1, 5000u);
                perfopt_bot_hearing_set_raid_active(1);
                perfopt_bot_hearing_set_enabled(1);
                perfopt_bot_hearing_set_sain_loaded(0);
                perfopt_bot_hearing_set_budget(1, 250);
                perfopt_bot_hearing_set_max_y_diff(3.5f);

                g_mock_add_calls = 0u;
                g_mock_prev_calls = 0u;
                g_mock_place_ret = (uintptr_t)&place1;

                float ptA[3] = { 10.2f, 1.0f, 20.3f };
                uintptr_t r1 = call_add((uintptr_t)&grp, ptA, 100.0f, (uintptr_t)&bot_o, 1u, 1u, 0u);
                uintptr_t r2 = call_add((uintptr_t)&grp, ptA, 100.0f, (uintptr_t)&bot_o, 1u, 1u, 0u);
                if (r1 != (uintptr_t)&place1 || r2 != (uintptr_t)&place1 || g_mock_add_calls != 1u) {
                    printf("W7_BOT_HEARING_FAIL: dedup r1=%p r2=%p calls=%u\n", (void*)r1, (void*)r2, g_mock_add_calls);
                    h_fails++;
                }

                /* When place1.is_come == 1, dedup must invalidate and re-call orig. */
                place1.is_come = 1u;
                uintptr_t r3 = call_add((uintptr_t)&grp, ptA, 100.0f, (uintptr_t)&bot_o, 1u, 1u, 0u);
                if (r3 != (uintptr_t)&place1 || g_mock_add_calls != 2u) {
                    printf("W7_BOT_HEARING_FAIL: is_come invalidation calls=%u\n", g_mock_add_calls);
                    h_fails++;
                }

                /* CheckOnDestinationsPrev: cache hit on repeat + budget throttle on distinct point #2 in same frame */
                float from1[3] = { 2.0f, 1.0f, 2.0f };
                uint8_t c1 = call_prev((uintptr_t)&grp, from1, (uintptr_t)&place1, 0u);
                uint8_t c2 = call_prev((uintptr_t)&grp, from1, (uintptr_t)&place1, 0u); /* cache hit */
                float from2[3] = { 50.0f, 1.0f, 50.0f };
                uint8_t c3 = call_prev((uintptr_t)&grp, from2, (uintptr_t)&place1, 0u); /* throttled (max_paths=1), dy=0 <= 3.5 -> 1 */
                if (c1 != 1u || c2 != 1u || c3 != 1u || g_mock_prev_calls != 1u) {
                    printf("W7_BOT_HEARING_FAIL: prev c=(%u,%u,%u) prev_calls=%u\n", c1, c2, c3, g_mock_prev_calls);
                    h_fails++;
                }

                uint64_t tot = 0, ded = 0, hit = 0, thr = 0, calc = 0;
                perfopt_bot_hearing_get_stats(&tot, &ded, &hit, &thr, &calc, NULL, NULL);
                if (ded != 1u || hit != 1u || thr != 1u || calc != 1u) {
                    printf("W7_BOT_HEARING_FAIL: stats ded=%llu hit=%llu thr=%llu calc=%llu\n",
                           (unsigned long long)ded, (unsigned long long)hit,
                           (unsigned long long)thr, (unsigned long long)calc);
                    h_fails++;
                }

                perfopt_bot_hearing_hook_uninstall();
                if (memcmp(hpage + 0x000u, kAddPro15, 15u) != 0 || memcmp(hpage + 0x100u, kPrevPro15, 15u) != 0) {
                    printf("W7_BOT_HEARING_FAIL: prologue restore mismatch\n");
                    h_fails++;
                }
            }
            perfopt_free_executable_page(hpage);
        }
        perfopt_driver_reset_clock();
        printf("W7_BOT_HEARING_FAILS=%d\n", h_fails);
        fails += h_fails;
    }

    return fails;
}
