#pragma once

#include "perfopt_simd.h"
#include "perfopt_patch_util.h"
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* ============================================================================
 * Shared types, RNG helpers, mock callbacks, and suite entrypoints for the
 * modularized native verification & microbenchmark executable
 * (`Native/perfopt_simd_bench.c` + `Native/tests/test_part*.c`).
 * ============================================================================ */

typedef struct MockVec3 {
    float x, y, z;
} MockVec3;

typedef struct MockNullVec3 {
    uint8_t has_value;
    uint8_t pad[3];
    float x, y, z;
} MockNullVec3;

typedef struct MockRendererNode {
    uintptr_t* vptr;
    uint32_t index;
    uint32_t pad0;
    uint8_t* flags_ref;
    uint32_t mutate_next_flag;
} MockRendererNode;

typedef struct MockLocalPlayer {
    uintptr_t pad[8];
    uintptr_t mc;
} MockLocalPlayer;

typedef struct MockLocalMc {
    float pad[4];
    float prev_pos[3];
    float rot[2];
    float pose;
} MockLocalMc;

static inline uint32_t xorshift32(uint32_t* s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static inline float randf(uint32_t* s, float lo, float hi) {
    return lo + (hi - lo) * ((float)(xorshift32(s) & 0xFFFFFFu) / 16777216.0f);
}

uint8_t* alloc_near_rwx(uintptr_t anchor);
int32_t bench_rel32(uintptr_t disp_addr, uintptr_t target);

/* Shared mock state & callbacks (`Native/tests/bench_mocks.c`) */
extern int g_mock_raycast_calls;
extern uint8_t g_mock_raycast_ret;
extern int g_mock_arg_errors;
extern float g_mock_origin[3];
__declspec(noinline) uint8_t mock_physics_raycast(
    uint64_t scene, uint64_t origin_ptr, uint64_t dir_ptr,
    float max_dist, int32_t layer_mask, int32_t qti, uint64_t method_info);

extern int g_mock_bot_ray_calls;
extern uint8_t g_mock_bot_ray_ret;
extern int g_mock_bot_ray_arg_err;
extern float g_mock_bot_ground_y;
extern float g_mock_bot_normal_x;
extern float g_mock_bot_normal_y;
extern float g_mock_bot_normal_z;
__declspec(noinline) uint8_t mock_physics_bot_raycast(
    const float* ray, float* hit_info, float max_dist, int32_t layer_mask, uint64_t method_info);

extern int g_mock_ovln_calls;
extern float g_mock_ovln_ret;
extern uint8_t g_mock_ovln_is_player;
extern int g_mock_get_up_calls;
extern MockVec3 g_mock_up_vec;
__declspec(noinline) MockVec3* mock_transform_get_up(MockVec3* out_vec, uintptr_t tf, uintptr_t mi);
__declspec(noinline) float mock_ovln_body(
    uintptr_t fc, const MockVec3* pt, float len, uint8_t* out_is_player,
    const MockNullVec3* custom_dir, uintptr_t mi);

extern int g_mock_audio_calls;
__declspec(noinline) void mock_audio_body(uintptr_t src);

extern int g_mock_ce_calls;
extern int g_mock_ce_arg_err;
extern float g_mock_ce_observed_halo;
__declspec(noinline) void mock_ce_refresh(
    uintptr_t inst, const float* pos, const float* motion, uintptr_t method_info);

extern int g_mock_scc_upd_calls;
extern int g_mock_scc_upd_arg_err;
extern float g_mock_scc_observed_halo;
__declspec(noinline) void mock_scc_update_neighbours(
    uintptr_t scc, uintptr_t collider, uintptr_t ca_ptr, const float* desired_pt, uintptr_t method_info);

extern int g_mock_gr_calls;
extern uint8_t g_mock_gr_ret;
extern int g_mock_gr_arg_err;
extern float g_mock_gr_ny;
extern float g_mock_gr_hit_y;
__declspec(noinline) uint8_t mock_ground_raycast(
    uintptr_t mc, const float* ray, float dist, float extra, float arg5, float* hit_info, uintptr_t method_info);

extern int g_mock_lm_calls;
extern int g_mock_lm_arg_err;
__declspec(noinline) void mock_limit_motion_xz(
    uintptr_t mc, float* motion, float dt, float thresh, uintptr_t mi);

extern int g_mock_wov_calls;
extern uintptr_t g_mock_wov_last_fc;
extern uintptr_t g_mock_wov_last_mi;
__declspec(noinline) void mock_wov_method(uintptr_t fc, uintptr_t mi);

extern int g_mock_trig_calls;
extern uintptr_t g_mock_trig_last_player;
extern float g_mock_trig_last_dt;
extern uint8_t g_mock_trig_last_close;
__declspec(noinline) void mock_trig_cb(uintptr_t player, float dt, uint8_t close_to_cam);

extern int g_mock_motion_calls;
extern uintptr_t g_mock_motion_last_mc;
extern float g_mock_motion_sum_x;
extern float g_mock_motion_sum_y;
extern float g_mock_motion_sum_z;
extern float g_mock_motion_sum_dt;
extern uintptr_t g_mock_motion_last_mi;
__declspec(noinline) void mock_direct_apply_motion(
    uintptr_t mc, const float* mot, float dt, uintptr_t mi);

extern uintptr_t g_mock_rdr_vtbl[32];
extern int g_mock_rdr_updates;
extern int g_mock_rdr_resumes;
extern uint32_t g_mock_rdr_order_sum;
__declspec(noinline) void mock_renderer_node_update(uintptr_t obj);
__declspec(noinline) void mock_renderer_resume_cb(uintptr_t scene);

extern int g_mock_vpass_calls;
extern uintptr_t g_mock_vpass_last_player;
__declspec(noinline) void mock_vpass_cb(uintptr_t player);

extern int g_mock_ik_calls;
extern uintptr_t g_mock_ik_last_player;
extern float g_mock_ik_last_dist;
__declspec(noinline) void mock_ik_cb(uintptr_t player, float dist);

extern int g_mock_ff_calls;
extern uint8_t g_mock_ff_ret;
extern uintptr_t g_mock_ff_last_self;
__declspec(noinline) uint8_t mock_ff_cb(
    uintptr_t self, const float* from, const float* to, uintptr_t mi);

extern MockLocalPlayer g_mock_local_player;
extern MockLocalMc g_mock_local_mc;

extern int g_mock24b_calls;
extern uint8_t g_mock24b_ret;
__declspec(noinline) uint8_t mock_24b_are_mats_ready(uintptr_t ptr);

extern int g_mock24c_cold_calls;
extern uintptr_t g_mock24c_rdi;
extern uint64_t g_mock24c_rbx;
extern uintptr_t g_mock24c_rax;
extern uintptr_t g_mock24c_rsp;
__declspec(noinline) void mock_24c_record_cold(
    uintptr_t a_rdi, uint64_t a_rbx, uintptr_t a_rax, uintptr_t a_rsp);

extern uint32_t g_mock24d_shift;
extern int g_mock24d_fence_calls;
__declspec(noinline) void mock_24d_fence1(void* fence, int32_t zero);
__declspec(noinline) void mock_24d_fence2(void* fence);

/* Ordered test suite functions (returning 0 on pass, nonzero on fail) */
int perfopt_run_part1_simd_caches_scc(void);
int perfopt_run_part2_physics_ai_hooks(void);
int perfopt_run_part3_audio_culling_unity_fences(void);
int perfopt_run_part4_unity_cull_lod_hotpath(void);
int perfopt_run_part5_wave5_adaptive(void);
int perfopt_run_part6_wave6(void);

/* Wave 3 mock helpers (`Native/tests/bench_mocks.c`) */
extern int g_mock_pg_sched_calls;
extern uint64_t g_mock_pg_last_count;
extern float g_mock_pg_last_dt_by_graph[8];
extern uintptr_t g_mock_pg_watch_graphs[8];
__declspec(noinline) void mock_pg_schedule_parallel_for(
    void* fence_rcx, uintptr_t job_fn_rdx, uint8_t* entries_r8, uint64_t count_r9,
    uint64_t stk20, uint32_t stk28, uint32_t stk30, uint64_t stk38);

extern int g_mock_ac_isvis_calls;
__declspec(noinline) uint8_t mock_ac_is_visible(uintptr_t anim);

extern int g_mock_audio_pos_calls;
extern float g_mock_audio_pos_vec[3];
__declspec(noinline) float* mock_audio_get_pos(float* out_vec, uintptr_t handler, uintptr_t audio_src, uintptr_t mi);
