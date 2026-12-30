#include "tests/bench_common.h"

/* ============================================================================
 * Non-inline mock callbacks, shared target structs, and RWX near-page helper
 * used by the 4 modularized native test suites.
 * ============================================================================ */

int g_mock_raycast_calls = 0;
uint8_t g_mock_raycast_ret = 0;
int g_mock_arg_errors = 0;
float g_mock_origin[3] = { 10.0f, 2.0f, 30.0f };

__declspec(noinline)
uint8_t mock_physics_raycast(
    uint64_t scene,
    uint64_t origin_ptr,
    uint64_t dir_ptr,
    float max_dist,
    int32_t layer_mask,
    int32_t qti,
    uint64_t method_info)
{
    ++g_mock_raycast_calls;
    if (scene != 0x1111222233334444ULL
        || origin_ptr != (uint64_t)(uintptr_t)g_mock_origin
        || dir_ptr != 0x9999AAAABBBBCCCCULL
        || fabsf(max_dist - 0.20f) > 1e-5f
        || layer_mask != 0x13572468
        || qti != 1
        || method_info != 0xDDDDEEEEFFFF0001ULL) {
        ++g_mock_arg_errors;
    }
    return g_mock_raycast_ret;
}

int g_mock_bot_ray_calls = 0;
uint8_t g_mock_bot_ray_ret = 1;
int g_mock_bot_ray_arg_err = 0;
float g_mock_bot_ground_y = 1.92f;
float g_mock_bot_normal_x = 0.0f;
float g_mock_bot_normal_y = 1.0f;
float g_mock_bot_normal_z = 0.0f;

__declspec(noinline)
uint8_t mock_physics_bot_raycast(
    const float* ray,
    float* hit_info,
    float max_dist,
    int32_t layer_mask,
    uint64_t method_info)
{
    ++g_mock_bot_ray_calls;
    if (ray == NULL || hit_info == NULL || fabsf(max_dist - 0.20f) > 1e-5f
        || layer_mask != 0x22446688 || method_info != 0xAAAABBBBCCCC1111ULL) {
        ++g_mock_bot_ray_arg_err;
    }
    if (g_mock_bot_ray_ret != 0 && ray != NULL && hit_info != NULL) {
        memset(hit_info, 0, 48u);
        hit_info[0] = ray[0];
        hit_info[1] = g_mock_bot_ground_y;
        hit_info[2] = ray[2];
        hit_info[3] = g_mock_bot_normal_x;
        hit_info[4] = g_mock_bot_normal_y;
        hit_info[5] = g_mock_bot_normal_z;
    }
    return g_mock_bot_ray_ret;
}

int g_mock_ovln_calls = 0;
float g_mock_ovln_ret = 0.0f;
uint8_t g_mock_ovln_is_player = 0;
int g_mock_get_up_calls = 0;
MockVec3 g_mock_up_vec = { 0.0f, 0.0f, 1.0f };

__declspec(noinline)
MockVec3* mock_transform_get_up(MockVec3* out_vec, uintptr_t tf, uintptr_t mi) {
    (void)tf; (void)mi;
    ++g_mock_get_up_calls;
    *out_vec = g_mock_up_vec;
    return out_vec;
}

__declspec(noinline)
float mock_ovln_body(
    uintptr_t fc, const MockVec3* pt, float len, uint8_t* out_is_player,
    const MockNullVec3* custom_dir, uintptr_t mi)
{
    (void)fc; (void)pt; (void)len; (void)custom_dir; (void)mi;
    ++g_mock_ovln_calls;
    if (out_is_player != NULL) *out_is_player = g_mock_ovln_is_player;
    return g_mock_ovln_ret;
}

int g_mock_audio_calls = 0;
__declspec(noinline)
void mock_audio_body(uintptr_t src) {
    (void)src;
    ++g_mock_audio_calls;
}

int g_mock_ce_calls = 0;
int g_mock_ce_arg_err = 0;
float g_mock_ce_observed_halo = 0.0f;

__declspec(noinline)
void mock_ce_refresh(
    uintptr_t inst,
    const float* pos,
    const float* motion,
    uintptr_t method_info)
{
    ++g_mock_ce_calls;
    if (inst == 0 || pos == NULL || motion == NULL || method_info != 0x1122334455667788ULL) {
        ++g_mock_ce_arg_err;
    }
    if (inst != 0) {
        g_mock_ce_observed_halo = *(const float*)(inst + 0x24u);
    }
}

int g_mock_scc_upd_calls = 0;
int g_mock_scc_upd_arg_err = 0;
float g_mock_scc_observed_halo = 0.0f;

__declspec(noinline)
void mock_scc_update_neighbours(
    uintptr_t scc,
    uintptr_t collider,
    uintptr_t ca_ptr,
    const float* desired_pt,
    uintptr_t method_info)
{
    ++g_mock_scc_upd_calls;
    if (scc == 0 || collider != 0x4433221100AABBCCULL || ca_ptr == 0 || desired_pt == NULL
        || method_info != 0x5566778899AABBCCULL) {
        ++g_mock_scc_upd_arg_err;
    }
    if (scc != 0) {
        g_mock_scc_observed_halo = *(const float*)(scc + 0x24u);
    }
}

int g_mock_gr_calls = 0;
uint8_t g_mock_gr_ret = 1;
int g_mock_gr_arg_err = 0;
float g_mock_gr_ny = 1.0f;
float g_mock_gr_hit_y = 1.25f;

__declspec(noinline)
uint8_t mock_ground_raycast(
    uintptr_t mc,
    const float* ray,
    float dist,
    float extra,
    float arg5,
    float* hit_info,
    uintptr_t method_info)
{
    ++g_mock_gr_calls;
    if (mc == 0 || ray == NULL || hit_info == NULL
        || fabsf((dist + extra) - 0.80f) > 1e-5f
        || fabsf(arg5 - 0.25f) > 1e-5f
        || method_info != 0xCAFEBABE12345678ULL) {
        ++g_mock_gr_arg_err;
    }
    if (g_mock_gr_ret != 0 && ray != NULL && hit_info != NULL) {
        memset(hit_info, 0, 48u);
        hit_info[0] = ray[0];
        hit_info[1] = g_mock_gr_hit_y;
        hit_info[2] = ray[2];
        hit_info[3] = 0.0f;
        hit_info[4] = g_mock_gr_ny;
        hit_info[5] = (g_mock_gr_ny < 0.99f) ? sqrtf(1.0f - g_mock_gr_ny * g_mock_gr_ny) : 0.0f;
        hit_info[7] = ray[1] - g_mock_gr_hit_y;
    }
    return g_mock_gr_ret;
}

int g_mock_lm_calls = 0;
int g_mock_lm_arg_err = 0;

__declspec(noinline)
void mock_limit_motion_xz(
    uintptr_t mc,
    float* motion,
    float dt,
    float thresh,
    uintptr_t mi)
{
    ++g_mock_lm_calls;
    if (mc == 0 || motion == NULL || dt <= 0.0f || fabsf(thresh - 0.001f) > 1e-6f || mi != 0xBEEFCAFE11223344ULL) {
        ++g_mock_lm_arg_err;
    }
    if (mc != 0 && motion != NULL && dt > 1e-6f) {
        float* vel = (float*)(mc + 0x344u);
        vel[0] = motion[0] / dt;
        vel[1] = motion[1] / dt;
        vel[2] = motion[2] / dt;
    }
}

int g_mock_wov_calls = 0;
uintptr_t g_mock_wov_last_fc = 0;
uintptr_t g_mock_wov_last_mi = 0;

__declspec(noinline)
void mock_wov_method(uintptr_t fc, uintptr_t mi) {
    ++g_mock_wov_calls;
    g_mock_wov_last_fc = fc;
    g_mock_wov_last_mi = mi;
}

int g_mock_trig_calls = 0;
uintptr_t g_mock_trig_last_player = 0;
float g_mock_trig_last_dt = 0.0f;
uint8_t g_mock_trig_last_close = 0;

__declspec(noinline)
void mock_trig_cb(uintptr_t player, float dt, uint8_t close_to_cam) {
    ++g_mock_trig_calls;
    g_mock_trig_last_player = player;
    g_mock_trig_last_dt = dt;
    g_mock_trig_last_close = close_to_cam;
}

int g_mock_motion_calls = 0;
uintptr_t g_mock_motion_last_mc = 0;
float g_mock_motion_sum_x = 0.0f;
float g_mock_motion_sum_y = 0.0f;
float g_mock_motion_sum_z = 0.0f;
float g_mock_motion_sum_dt = 0.0f;
uintptr_t g_mock_motion_last_mi = 0;

__declspec(noinline)
void mock_direct_apply_motion(uintptr_t mc, const float* mot, float dt, uintptr_t mi) {
    ++g_mock_motion_calls;
    g_mock_motion_last_mc = mc;
    if (mot != NULL) {
        g_mock_motion_sum_x += mot[0];
        g_mock_motion_sum_y += mot[1];
        g_mock_motion_sum_z += mot[2];
    }
    g_mock_motion_sum_dt += dt;
    g_mock_motion_last_mi = mi;
}

uintptr_t g_mock_rdr_vtbl[32] = { 0 };
int g_mock_rdr_updates = 0;
int g_mock_rdr_resumes = 0;
uint32_t g_mock_rdr_order_sum = 0;

__declspec(noinline)
void mock_renderer_node_update(uintptr_t obj) {
    MockRendererNode* n = (MockRendererNode*)obj;
    ++g_mock_rdr_updates;
    g_mock_rdr_order_sum = g_mock_rdr_order_sum * 131u + (n->index + 1u);
    if (n->mutate_next_flag && n->flags_ref != NULL) {
        n->flags_ref[n->index + 1u] = 1u;
    }
}

__declspec(noinline)
void mock_renderer_resume_cb(uintptr_t scene) {
    (void)scene;
    ++g_mock_rdr_resumes;
}

int g_mock_vpass_calls = 0;
uintptr_t g_mock_vpass_last_player = 0;

__declspec(noinline)
void mock_vpass_cb(uintptr_t player) {
    ++g_mock_vpass_calls;
    g_mock_vpass_last_player = player;
}

int g_mock_ik_calls = 0;
uintptr_t g_mock_ik_last_player = 0;
float g_mock_ik_last_dist = 0.0f;

__declspec(noinline)
void mock_ik_cb(uintptr_t player, float dist) {
    ++g_mock_ik_calls;
    g_mock_ik_last_player = player;
    g_mock_ik_last_dist = dist;
}

int g_mock_ff_calls = 0;
uint8_t g_mock_ff_ret = 1;
uintptr_t g_mock_ff_last_self = 0;

__declspec(noinline)
uint8_t mock_ff_cb(uintptr_t self, const float* from, const float* to, uintptr_t mi) {
    (void)from; (void)to; (void)mi;
    ++g_mock_ff_calls;
    g_mock_ff_last_self = self;
    return g_mock_ff_ret;
}

MockLocalPlayer g_mock_local_player;
MockLocalMc g_mock_local_mc;

int g_mock24b_calls = 0;
uint8_t g_mock24b_ret = 1u;
__declspec(noinline)
uint8_t mock_24b_are_mats_ready(uintptr_t ptr) {
    (void)ptr;
    ++g_mock24b_calls;
    return g_mock24b_ret;
}

int g_mock24c_cold_calls = 0;
uintptr_t g_mock24c_rdi = 0;
uint64_t g_mock24c_rbx = 0;
uintptr_t g_mock24c_rax = 0;
uintptr_t g_mock24c_rsp = 0;
__declspec(noinline)
void mock_24c_record_cold(uintptr_t a_rdi, uint64_t a_rbx, uintptr_t a_rax, uintptr_t a_rsp) {
    ++g_mock24c_cold_calls;
    g_mock24c_rdi = a_rdi;
    g_mock24c_rbx = a_rbx;
    g_mock24c_rax = a_rax;
    g_mock24c_rsp = a_rsp;
}

uint32_t g_mock24d_shift = 0;
int g_mock24d_fence_calls = 0;
__declspec(noinline)
void mock_24d_fence1(void* fence, int32_t zero) {
    (void)fence;
    if (zero == 0) g_mock24d_fence_calls += 1;
}
__declspec(noinline)
void mock_24d_fence2(void* fence) {
    if (fence != NULL) *(uint64_t*)fence = 0u;
    g_mock24d_fence_calls += 10;
}

uint8_t* alloc_near_rwx(uintptr_t anchor) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    const uintptr_t base_try = (anchor & ~(gran - 1u));
    for (uintptr_t d = gran; d <= 0x40000000ULL; d += gran) {
        uint8_t* p = (uint8_t*)VirtualAlloc((LPVOID)(base_try - d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p != NULL) return p;
        p = (uint8_t*)VirtualAlloc((LPVOID)(base_try + d), 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p != NULL) return p;
    }
    return NULL;
}

int32_t bench_rel32(uintptr_t disp_addr, uintptr_t target) {
    return (int32_t)((intptr_t)target - (intptr_t)(disp_addr + 4u));
}

int g_mock_pg_sched_calls = 0;
uint64_t g_mock_pg_last_count = 0;
float g_mock_pg_last_dt_by_graph[8] = { 0 };
uintptr_t g_mock_pg_watch_graphs[8] = { 0 };

__declspec(noinline)
void mock_pg_schedule_parallel_for(
    void* fence_rcx, uintptr_t job_fn_rdx, uint8_t* entries_r8, uint64_t count_r9,
    uint64_t stk20, uint32_t stk28, uint32_t stk30, uint64_t stk38)
{
    (void)job_fn_rdx; (void)stk20; (void)stk28; (void)stk30; (void)stk38;
    ++g_mock_pg_sched_calls;
    g_mock_pg_last_count = count_r9;
    if (fence_rcx != NULL) *(uint64_t*)fence_rcx = 0xCAFEu;
    for (int k = 0; k < 8; ++k) g_mock_pg_last_dt_by_graph[k] = -1.0f;
    for (uint64_t i = 0; i < count_r9; ++i) {
        const uint8_t* e = entries_r8 + (size_t)i * 0x50u;
        const uintptr_t g = *(const uintptr_t*)(e + 0x48u);
        const int32_t upd_mode = (g != 0u) ? *(const int32_t*)(g + 0x18u) : 0;
        const size_t dt_off = (upd_mode == 1) ? 0x00u : ((upd_mode == 2) ? 0x04u : 0x08u);
        const float dt = *(const float*)(e + dt_off);
        for (int k = 0; k < 8; ++k) {
            if (g_mock_pg_watch_graphs[k] == g) {
                g_mock_pg_last_dt_by_graph[k] = dt;
            }
        }
    }
}

int g_mock_ac_isvis_calls = 0;
__declspec(noinline)
uint8_t mock_ac_is_visible(uintptr_t anim) {
    (void)anim;
    ++g_mock_ac_isvis_calls;
    return 1u;
}

int g_mock_audio_pos_calls = 0;
float g_mock_audio_pos_vec[3] = { 11.5f, 2.25f, -33.75f };
__declspec(noinline)
float* mock_audio_get_pos(float* out_vec, uintptr_t handler, uintptr_t audio_src, uintptr_t mi) {
    (void)handler; (void)audio_src; (void)mi;
    ++g_mock_audio_pos_calls;
    if (out_vec != NULL) {
        out_vec[0] = g_mock_audio_pos_vec[0];
        out_vec[1] = g_mock_audio_pos_vec[1];
        out_vec[2] = g_mock_audio_pos_vec[2];
    }
    return out_vec;
}
