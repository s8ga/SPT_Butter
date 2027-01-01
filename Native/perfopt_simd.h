#pragma once
#include <stdint.h>

#ifdef _WIN32
#  ifdef PERFOPT_BUILD_DLL
#    define PERFOPT_API __declspec(dllexport)
#  else
#    define PERFOPT_API
#  endif
#else
#  define PERFOPT_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PERFOPT_FLAG_IN_COMBAT         (1u << 0)
#define PERFOPT_FLAG_RENDERER_VISIBLE  (1u << 1)
#define PERFOPT_FLAG_OCCLUDED_CONFIRMED (1u << 2)

#define PERFOPT_TIER_FULL             0u
#define PERFOPT_TIER_OFFFRUSTUM_MID   1u
#define PERFOPT_TIER_OFFFRUSTUM_FAR   2u
#define PERFOPT_TIER_VISIBLE_CAPPED   3u

#define PERFOPT_VIS_NONE              0u
#define PERFOPT_VIS_IN_MAIN           (1u << 0)
#define PERFOPT_VIS_IN_OPTIC          (1u << 1)

typedef struct BotInputAoS {
    float x;
    float y;
    float z;
    float radius;
    uint8_t flags;
} BotInputAoS;

/**
 * Baseline scalar AoS implementation (with control-flow early-outs) for compiler remarks comparison.
 */
PERFOPT_API void perfopt_classify_bots_aos_naive(
    int32_t count,
    const BotInputAoS* bots,
    float camX, float camY, float camZ,
    const float* planeNx, const float* planeNy, const float* planeNz, const float* planeDist,
    float nearSq, float farSq,
    uint8_t* outTier);

/**
 * Aligned SoA branchless implementation intended for Clang loop auto-vectorization (width=8 AVX2).
 */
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
    uint8_t* __restrict outTier);

/**
 * Explicit AVX2 + FMA3 8-wide SIMD implementation with scalar tail.
 */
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
    uint8_t* __restrict outTier);

/**
 * Dual-frustum AVX2 + FMA3 8-wide SIMD classifier (MainCamera union active PiP OpticCamera).
 */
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
    uint8_t* __restrict outTier);

/**
 * Dual-frustum AVX2 + FMA3 8-wide SIMD classifier v2 (outputs separate PERFOPT_VIS_IN_MAIN / PERFOPT_VIS_IN_OPTIC bits).
 */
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
    uint8_t* __restrict outVisMask);

/**
 * Spatial + temporal + collider-liveness cache for OverlapSphereNonAlloc results.
 */
PERFOPT_API void perfopt_overlap_cache_reset(void);

PERFOPT_API int32_t perfopt_overlap_cache_try_hit(
    uint64_t key,
    float px,
    float py,
    float pz,
    float max_dist_sq,
    int32_t frame,
    int32_t max_age_frames,
    uintptr_t arr_ptr,
    int32_t count,
    int32_t arr_data_offset,
    int32_t cached_ptr_offset);

PERFOPT_API int32_t perfopt_overlap_cache_try_hit_swept(
    uint64_t key,
    float mid_x,
    float mid_y,
    float mid_z,
    float half_len,
    float max_dist,
    int32_t frame,
    int32_t max_age_frames,
    uintptr_t arr_ptr,
    int32_t count,
    int32_t arr_data_offset,
    int32_t cached_ptr_offset);

PERFOPT_API void perfopt_overlap_cache_store(
    uint64_t key,
    float px,
    float py,
    float pz,
    int32_t frame,
    uintptr_t arr_ptr,
    int32_t count);

PERFOPT_API void perfopt_overlap_cache_store_swept(
    uint64_t key,
    float mid_x,
    float mid_y,
    float mid_z,
    float half_len,
    int32_t frame,
    uintptr_t arr_ptr,
    int32_t count);

/**
 * Spatial + temporal cache for synchronous Physics.Raycast(hit) and BotMover.CastFromPos results.
 */
#define PERFOPT_RAYCAST_CACHE_SLOTS   256u
#define PERFOPT_RAYCAST_HIT_MAX_BYTES 64

PERFOPT_API void perfopt_raycast_cache_reset(void);

PERFOPT_API int32_t perfopt_raycast_cache_try_hit(
    uint64_t key,
    float ox, float oy, float oz,
    float dx, float dy, float dz,
    float total_dist,
    int32_t mask_or_flags,
    float max_orig_dist_sq,
    float max_dir_dist_sq,
    int32_t current_frame,
    int32_t max_age_frames,
    int32_t* out_result_code,
    void* out_payload,
    int32_t payload_bytes);

PERFOPT_API void perfopt_raycast_cache_store(
    uint64_t key,
    float ox, float oy, float oz,
    float dx, float dy, float dz,
    float total_dist,
    int32_t mask_or_flags,
    int32_t current_frame,
    int32_t result_code,
    const void* payload,
    int32_t payload_bytes);

/**
 * Zero-marshaling native x64 short-circuit hook for SimpleCharacterController.Move tail
 * Grounded Raycast (`PhysicsScene.Raycast(...) || _isGrounded` -> `_isGrounded || PhysicsScene.Raycast(...)`).
 */
PERFOPT_API int32_t perfopt_scc_ground_hook_install(
    uintptr_t move_base_addr,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    int32_t is_grounded_offset,
    int32_t is_abs_grounded_offset);

PERFOPT_API void perfopt_scc_ground_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_scc_ground_set_cache_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_scc_ground_is_cache_enabled(void);
PERFOPT_API void perfopt_scc_ground_set_frame(int32_t frame);
PERFOPT_API void perfopt_scc_ground_cache_reset(void);
PERFOPT_API int32_t perfopt_scc_ground_hook_is_installed(void);
PERFOPT_API int32_t perfopt_scc_ground_hook_is_enabled(void);
PERFOPT_API void perfopt_scc_ground_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site);
PERFOPT_API void perfopt_scc_ground_hook_get_cache_hits(uint64_t* out_cache_hits);
PERFOPT_API void perfopt_scc_ground_hook_get_neg_cache_hits(uint64_t* out_neg_hits);
PERFOPT_API void perfopt_scc_ground_hook_get_cave(
    uintptr_t* out_stub_addr,
    uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_scc_ground_hook_reset_stats(void);
PERFOPT_API void perfopt_scc_ground_hook_uninstall(void);

/**
 * Zero-marshaling native x64 raycast cache hook inside BotMover.CastFromPos.
 */
PERFOPT_API int32_t perfopt_bot_ray_hook_install(
    uintptr_t cast_base_addr,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    uintptr_t expected_raycast_target);
PERFOPT_API void perfopt_bot_ray_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_bot_ray_hook_set_params(int32_t max_age_frames, float max_xz_dist);
PERFOPT_API int32_t perfopt_bot_ray_hook_is_installed(void);
PERFOPT_API int32_t perfopt_bot_ray_hook_is_enabled(void);
PERFOPT_API void perfopt_bot_ray_set_frame(int32_t frame);
PERFOPT_API void perfopt_bot_ray_cache_reset(void);
PERFOPT_API void perfopt_bot_ray_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site);
PERFOPT_API void perfopt_bot_ray_hook_get_cave(
    uintptr_t* out_stub_addr,
    uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_bot_ray_hook_reset_stats(void);
PERFOPT_API void perfopt_bot_ray_hook_uninstall(void);

/**
 * Pure native x64 zero-marshaling hooks for ColliderExtrusion.RefreshNeighbours
 * and SimpleCharacterController.UpdateNeighboursColliders.
 */
PERFOPT_API void perfopt_overlap_set_frame(int32_t frame);

PERFOPT_API int32_t perfopt_overlap_ce_hook_install(
    const uintptr_t* caller_bases,
    const uint32_t* scan_starts,
    const uint32_t* scan_ends,
    int32_t caller_count,
    uintptr_t expected_refresh_target,
    int32_t ce_arr_off,
    int32_t ce_cnt_off,
    int32_t ce_halo_off,
    int32_t arr_data_off,
    int32_t cached_ptr_off);
PERFOPT_API void perfopt_overlap_ce_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_overlap_ce_hook_set_params(int32_t max_age_frames, float max_move_dist);
PERFOPT_API int32_t perfopt_overlap_ce_hook_is_installed(void);
PERFOPT_API int32_t perfopt_overlap_ce_hook_is_enabled(void);
PERFOPT_API void perfopt_overlap_ce_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_primary_site,
    uint32_t* out_site_count);
PERFOPT_API void perfopt_overlap_ce_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_overlap_ce_hook_uninstall(void);

/* Iteration 19A: CameraState.CalculateSafePosition RefreshNeighbours callsite */
PERFOPT_API int32_t perfopt_overlap_ce_cam_hook_install(
    uintptr_t cam_calc_base,
    uint32_t scan_start_off,
    uint32_t scan_end_off);
PERFOPT_API void perfopt_overlap_ce_cam_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_overlap_ce_cam_hook_is_installed(void);
PERFOPT_API int32_t perfopt_overlap_ce_cam_hook_is_enabled(void);
PERFOPT_API void perfopt_overlap_ce_cam_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_site);

PERFOPT_API int32_t perfopt_overlap_scc_hook_install(
    uintptr_t resolve_base_addr,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    uintptr_t expected_update_target,
    int32_t scc_halo_off,
    int32_t ca_arr_off,
    int32_t ca_cnt_off,
    int32_t arr_data_off,
    int32_t cached_ptr_off);
PERFOPT_API void perfopt_overlap_scc_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_overlap_scc_hook_set_params(int32_t max_age_frames, float max_move_dist);
PERFOPT_API int32_t perfopt_overlap_scc_hook_is_installed(void);
PERFOPT_API int32_t perfopt_overlap_scc_hook_is_enabled(void);
PERFOPT_API void perfopt_overlap_scc_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site);
PERFOPT_API void perfopt_overlap_scc_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_overlap_scc_hook_uninstall(void);

/**
 * Iteration 10B-2 / 20B: Pure native x64 tier-aware slope-guarded prologue cache for
 * `EFT.MovementContext.GroundCollisionRaycast` (`0x888A90`, 10B prologue).
 */
PERFOPT_API int32_t perfopt_install_ground_ray_hook(
    uintptr_t fn_addr,
    int32_t mc_player_off,
    uintptr_t* out_site);
PERFOPT_API void perfopt_ground_ray_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_ground_ray_hook_set_params(int32_t max_age_frames, float flat_max_xz_dist);
PERFOPT_API void perfopt_set_ground_ray_tier_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_get_ground_ray_tier_enabled(void);
PERFOPT_API void perfopt_get_ground_ray_tier_hits(uint64_t* out_ai_tier_hits);
PERFOPT_API void perfopt_ground_ray_set_frame(int32_t frame);
PERFOPT_API void perfopt_ground_ray_cache_reset(void);
PERFOPT_API int32_t perfopt_ground_ray_hook_is_installed(void);
PERFOPT_API int32_t perfopt_ground_ray_hook_is_enabled(void);
PERFOPT_API void perfopt_ground_ray_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_flat_hits,
    uint64_t* out_misses,
    uintptr_t* out_call_site);
PERFOPT_API void perfopt_ground_ray_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_ground_ray_hook_uninstall(void);

/**
 * Iteration 11B-1: Pure native x64 zero-marshaling gate for occluded AI bot
 * `FirearmController.WeaponOverlapping` inside `ManualLateUpdate`.
 */
PERFOPT_API void perfopt_bot_late_set_frame(uint32_t frame);
PERFOPT_API void perfopt_bot_late_clear_bots(void);
PERFOPT_API void perfopt_bot_late_set_shoot_offset(int32_t shootdata_shooting_off);
PERFOPT_API void perfopt_bot_late_sync_bots(
    int32_t count,
    const uintptr_t* player_ptrs,
    const uint8_t* flags);
PERFOPT_API void perfopt_bot_late_sync_bots_ex(
    int32_t count,
    const uintptr_t* player_ptrs,
    const uint8_t* flags,
    const uintptr_t* shoot_data_ptrs,
    const uint8_t* shooting_warm);
PERFOPT_API void perfopt_bot_late_set_bounded_combat(int32_t enabled);
PERFOPT_API int32_t perfopt_bot_late_get_bounded_combat(void);
PERFOPT_API void perfopt_bot_late_set_visible_period_us(uint32_t period_us);
PERFOPT_API uint32_t perfopt_bot_late_get_visible_period_us(void);

PERFOPT_API int32_t perfopt_wov_hook_install(
    uintptr_t manual_late_base,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    int32_t fc_player_off);
PERFOPT_API void perfopt_wov_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_wov_hook_set_skip_combat(int32_t skip_combat);
PERFOPT_API int32_t perfopt_wov_hook_get_skip_combat(void);
PERFOPT_API void perfopt_wov_hook_set_stride_visible(int32_t stride_visible);
PERFOPT_API int32_t perfopt_wov_hook_get_stride_visible(void);
PERFOPT_API int32_t perfopt_wov_hook_is_installed(void);
PERFOPT_API int32_t perfopt_wov_hook_is_enabled(void);
PERFOPT_API void perfopt_wov_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site);
PERFOPT_API void perfopt_wov_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_wov_hook_uninstall(void);

PERFOPT_API int32_t perfopt_trig_budget_hook_install(uintptr_t update_trig_base);
PERFOPT_API void perfopt_trig_budget_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_trig_budget_hook_set_local_half_rate(int32_t enabled);
PERFOPT_API int32_t perfopt_trig_budget_hook_get_local_half_rate(void);
PERFOPT_API int32_t perfopt_trig_budget_hook_is_installed(void);
PERFOPT_API int32_t perfopt_trig_budget_hook_is_enabled(void);
PERFOPT_API void perfopt_trig_budget_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site);
PERFOPT_API void perfopt_trig_budget_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_trig_budget_hook_uninstall(void);
/* Iteration 17A: local-player static gate for the interaction search (max_age_frames <= 0 disables). */
PERFOPT_API void perfopt_trig_budget_hook_set_local_static(
    int32_t max_age_frames, int32_t player_mc_off, int32_t mc_prev_pos_off, int32_t mc_rot_off, int32_t mc_pose_off);
PERFOPT_API int32_t perfopt_trig_budget_hook_get_local_static_max_age(void);
PERFOPT_API int32_t perfopt_trig_budget_hook_local_static_ready(void);
PERFOPT_API void perfopt_trig_budget_hook_get_local_static_stats(uint64_t* out_static_skipped);
/* Iteration 19B: AI bot static-pose gate for UpdateTriggerColliderSearcher (max_age_frames <= 0 disables). */
PERFOPT_API void perfopt_trig_budget_hook_set_ai_static_max_age(int32_t max_age_frames);
PERFOPT_API int32_t perfopt_trig_budget_hook_get_ai_static_max_age(void);
PERFOPT_API void perfopt_trig_budget_hook_get_ai_static_stats(uint64_t* out_ai_static_skipped);
PERFOPT_API void perfopt_trig_budget_hook_set_local_player(uintptr_t player_ptr);
PERFOPT_API uintptr_t perfopt_trig_budget_hook_get_local_player(void);

/**
 * Wave 2A.2: Zero-CLR native BotsControllerOpt + Player.ArmsLateUpdate budgeter.
 */
PERFOPT_API void perfopt_bots_ctrl_set_gameworld(uintptr_t gw_ptr);
PERFOPT_API int32_t perfopt_bots_ctrl_update_hook_install(
    uintptr_t update_by_unity_base,
    const int32_t* field_offs,
    const uintptr_t* fn_ptrs,
    const uintptr_t* mi_ptrs);
PERFOPT_API void perfopt_bots_ctrl_update_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_bots_ctrl_update_hook_is_installed(void);
PERFOPT_API int32_t perfopt_bots_ctrl_update_hook_is_enabled(void);
PERFOPT_API void perfopt_bots_ctrl_update_hook_get_stats(
    uint64_t* out_direct,
    uint64_t* out_fallback,
    uintptr_t* out_site);
PERFOPT_API void perfopt_bots_ctrl_update_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_bots_ctrl_update_hook_uninstall(void);

PERFOPT_API int32_t perfopt_hostility_hook_install(
    uintptr_t hostility_base,
    int32_t gw_reg_players_off,
    int32_t list_size_off,
    int32_t list_ver_off,
    int32_t cached_ptr_off);

/**
 * Wave 2B.3: Native CoverFindGraphSearchData.GetCover burst de-spiker + E-core DOD BotsPairData.UpdateDist pool.
 */
PERFOPT_API void perfopt_cover_cache_reset(void);
PERFOPT_API int32_t perfopt_cover_hook_install(
    uintptr_t get_cover_base,
    uintptr_t klass_bot_cover_info,
    const int32_t* offs13);
PERFOPT_API void perfopt_cover_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_cover_hook_set_headless_mode(int32_t headless);
PERFOPT_API void perfopt_cover_hook_set_max_per_frame(int32_t max_per_frame);
PERFOPT_API int32_t perfopt_cover_hook_get_max_per_frame(void);
PERFOPT_API void perfopt_cover_hook_set_budget_us(int32_t budget_us);
PERFOPT_API int32_t perfopt_cover_hook_get_budget_us(void);
PERFOPT_API int32_t perfopt_cover_hook_is_installed(void);
PERFOPT_API int32_t perfopt_cover_hook_is_enabled(void);
PERFOPT_API void perfopt_cover_hook_get_stats(
    uint64_t* out_rapid_hits,
    uint64_t* out_burst_hits,
    uint64_t* out_executed,
    uintptr_t* out_site);
PERFOPT_API void perfopt_cover_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_cover_hook_uninstall(void);

PERFOPT_API void perfopt_pair_table_reset(void);
PERFOPT_API void perfopt_pair_build_and_publish(
    uint32_t frame,
    int32_t count,
    const uintptr_t* players,
    const float* px,
    const float* py,
    const float* pz);
PERFOPT_API int32_t perfopt_pair_hook_install(
    uintptr_t update_dist_base,
    int32_t off_p1,
    int32_t off_p2,
    int32_t off_dist,
    int32_t off_dir);
PERFOPT_API void perfopt_pair_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_pair_hook_is_installed(void);
PERFOPT_API int32_t perfopt_pair_hook_is_enabled(void);
PERFOPT_API void perfopt_pair_hook_get_stats(uint64_t* out_hits, uint64_t* out_misses, uintptr_t* out_site);
PERFOPT_API void perfopt_pair_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_pair_hook_uninstall(void);

/**
 * Wave 2B.2: Zero-Wait RaycastCommand.ScheduleBatch AI Vision Elision (`perfopt_vision_batch_hook.c`).
 */
PERFOPT_API void perfopt_vision_batch_reset(void);
PERFOPT_API int32_t perfopt_vision_batch_drain_requests(
    uint32_t expected_frame,
    int32_t max_out,
    uintptr_t* out_ptrs,
    float* out_ox, float* out_oy, float* out_oz,
    float* out_tx, float* out_ty, float* out_tz,
    int32_t* out_masks);
PERFOPT_API void perfopt_vision_batch_publish_results(
    uint32_t verified_frame,
    int32_t count,
    const uintptr_t* vision_ptrs,
    const float* ox, const float* oy, const float* oz,
    const float* tx, const float* ty, const float* tz,
    const int32_t* masks,
    const uint8_t* is_clear);
PERFOPT_API int32_t perfopt_vision_hook_install(
    uintptr_t do_cast_base,
    int32_t off_has_los,
    int32_t off_bot_los,
    int32_t off_grenades,
    int32_t off_smoke);
PERFOPT_API void perfopt_vision_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_vision_hook_is_installed(void);
PERFOPT_API int32_t perfopt_vision_hook_is_enabled(void);
PERFOPT_API void perfopt_vision_hook_get_stats(
    uint64_t* out_elided,
    uint64_t* out_sync_exec,
    uint64_t* out_enqueued,
    uint64_t* out_worker_clear,
    uint64_t* out_worker_blocked,
    uintptr_t* out_site);
PERFOPT_API void perfopt_vision_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_vision_hook_uninstall(void);
PERFOPT_API void perfopt_hostility_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_hostility_hook_set_stride(int32_t stride);
PERFOPT_API int32_t perfopt_hostility_hook_get_stride(void);
PERFOPT_API int32_t perfopt_hostility_hook_is_installed(void);
PERFOPT_API int32_t perfopt_hostility_hook_is_enabled(void);
PERFOPT_API void perfopt_hostility_hook_get_stats(
    uint64_t* out_skipped,
    uint64_t* out_executed,
    uintptr_t* out_site);
PERFOPT_API void perfopt_hostility_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_hostility_hook_reset_cache(void);
PERFOPT_API void perfopt_hostility_hook_uninstall(void);

PERFOPT_API int32_t perfopt_arms_late_hook_install(uintptr_t arms_late_base);
PERFOPT_API void perfopt_arms_late_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_arms_late_hook_is_installed(void);
PERFOPT_API int32_t perfopt_arms_late_hook_is_enabled(void);
PERFOPT_API void perfopt_arms_late_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site);
PERFOPT_API void perfopt_arms_late_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_arms_late_hook_uninstall(void);

PERFOPT_API int32_t perfopt_arms_sync_elide_install(uintptr_t arms_late_addr, uint32_t scan_len, uintptr_t sync_target_addr);
PERFOPT_API void perfopt_arms_sync_elide_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_arms_sync_elide_set_raid_active(int32_t active);
PERFOPT_API void perfopt_arms_sync_elide_set_elide_ai(int32_t elide_ai);
PERFOPT_API void perfopt_arms_sync_elide_set_local_stride(int32_t stride);
PERFOPT_API int32_t perfopt_arms_sync_elide_get_local_stride(void);
PERFOPT_API void perfopt_arms_sync_elide_notify_manual_sync(uint32_t frame);
PERFOPT_API void perfopt_arms_sync_elide_set_elide_unclipped_local(int32_t enabled);
PERFOPT_API void perfopt_arms_sync_notify_local_overlap(int32_t is_overlapping);
PERFOPT_API int32_t perfopt_arms_sync_elide_is_installed(void);
PERFOPT_API int32_t perfopt_arms_sync_elide_is_enabled(void);
PERFOPT_API void perfopt_arms_sync_elide_get_stats(
    uint64_t* out_elided,
    uint64_t* out_executed,
    uint64_t* out_total,
    uintptr_t* out_site0,
    uintptr_t* out_site1);
PERFOPT_API void perfopt_arms_sync_elide_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_arms_sync_elide_uninstall(void);

/**
 * Iteration 15A (Pillar 1 Phase 3): Native x64 distance-tiered IK batch decoupling
 * (`EnqueueLocalSceneIkPlayer` 6B prologue + `FBBIKUpdate` 13B prologue).
 */
PERFOPT_API int32_t perfopt_ik_batch_hook_install(uintptr_t enqueue_ik_base);
PERFOPT_API void perfopt_ik_batch_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_ik_batch_hook_is_installed(void);
PERFOPT_API int32_t perfopt_ik_batch_hook_is_enabled(void);
PERFOPT_API void perfopt_ik_batch_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site);
PERFOPT_API void perfopt_ik_batch_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_ik_batch_hook_uninstall(void);

PERFOPT_API int32_t perfopt_fbbik_hook_install(uintptr_t fbbik_update_base);
PERFOPT_API void perfopt_fbbik_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_fbbik_hook_is_installed(void);
PERFOPT_API int32_t perfopt_fbbik_hook_is_enabled(void);
PERFOPT_API void perfopt_fbbik_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site);
PERFOPT_API void perfopt_fbbik_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_fbbik_hook_uninstall(void);

/**
 * Iteration 15B (Pillar 2 Phase 2): Native x64 zero-marshaling cache for
 * `ShootData.CheckFriendlyFire(Vector3 from, Vector3 to)` (15B prologue), plus
 * live 3-gate barrel/analytic capsule friendly-fire guard across CheckFriendlyFire,
 * ShootData.Shoot (10B), and ShootData.ManualUpdate (13B).
 */
typedef struct PerfOptFfGuardConfig {
    int32_t sd_owner_off;
    int32_t sd_player_off;
    int32_t sd_gameworld_off;
    int32_t sd_shooting_off;
    int32_t bot_memory_off;
    int32_t bot_group_off;
    int32_t mem_goal_enemy_off;
    int32_t enemy_person_off;
    int32_t player_hands_off;
    int32_t player_is_dead_off;
    int32_t player_id_off;
    int32_t player_profile_off;
    int32_t player_aidata_off;
    int32_t player_bones_off;
    int32_t profile_info_off;
    int32_t info_side_off;
    int32_t aidata_bot_owner_off;
    int32_t pb_weapon_root_off;
    int32_t pb_body_tf_off;
    int32_t fc_weapon_root_off;
    int32_t fc_fireport_off;
    int32_t gw_alive_list_off;
    int32_t list_items_off;
    int32_t list_size_off;
    int32_t array_first_off;
    int32_t cached_ptr_off;
    int32_t wall_los_mask;
    int32_t pb_head_tf_off;
    uintptr_t firearm_ctrl_klass;
    uintptr_t ai_firearm_ctrl_klass;
    uintptr_t mouselook_fn;
    uintptr_t mouselook_mi;
    uintptr_t tf_get_pos_fn;
    uintptr_t tf_get_pos_mi;
    uintptr_t bf_get_pos_fn;
    uintptr_t bf_get_pos_mi;
    uintptr_t fc_get_wdir_fn;
    uintptr_t fc_get_wdir_mi;
    uintptr_t ai_get_wdir_fn;
    uintptr_t ai_get_wdir_mi;
    uintptr_t linecast_fn;
    uintptr_t linecast_mi;
    uintptr_t sd_end_shoot_fn;
    uintptr_t sd_end_shoot_mi;
} PerfOptFfGuardConfig;

_Static_assert(sizeof(PerfOptFfGuardConfig) == 240u, "PerfOptFfGuardConfig ABI size");

PERFOPT_API int32_t perfopt_ff_hook_install(uintptr_t check_ff_base);
PERFOPT_API void perfopt_ff_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_ff_hook_set_frame(int32_t frame);
PERFOPT_API void perfopt_ff_hook_set_max_age(int32_t max_age_frames);
PERFOPT_API int32_t perfopt_ff_hook_get_max_age(void);
PERFOPT_API void perfopt_ff_hook_set_sync_fn(uintptr_t sync_fn, uintptr_t sync_mi);
PERFOPT_API void perfopt_ff_hook_set_guard_config(const PerfOptFfGuardConfig* cfg);
PERFOPT_API void perfopt_ff_hook_set_wall_mask(int32_t wall_los_mask);
PERFOPT_API int32_t perfopt_ff_aux_hooks_install(uintptr_t shoot_base, uintptr_t manual_upd_base);
PERFOPT_API void perfopt_ff_aux_hooks_uninstall(void);
PERFOPT_API void perfopt_ff_shoot_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_ff_manual_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_ff_hook_set_muzzle_guard(
    int32_t sd_player_off,
    int32_t player_hands_off,
    int32_t fc_weapon_root_off,
    int32_t cached_ptr_off,
    uintptr_t firearm_ctrl_klass,
    uintptr_t ai_firearm_ctrl_klass,
    uintptr_t mouselook_fn,
    uintptr_t mouselook_mi,
    uintptr_t tf_get_pos_fn,
    uintptr_t tf_get_pos_mi,
    uintptr_t fc_get_wdir_fn,
    uintptr_t fc_get_wdir_mi,
    uintptr_t ai_get_wdir_fn,
    uintptr_t ai_get_wdir_mi);
PERFOPT_API void perfopt_ff_cache_reset(void);
PERFOPT_API int32_t perfopt_ff_hook_is_installed(void);
PERFOPT_API int32_t perfopt_ff_hook_is_enabled(void);
PERFOPT_API void perfopt_ff_hook_get_stats(uint64_t* out_hits, uint64_t* out_misses, uintptr_t* out_site);
PERFOPT_API void perfopt_ff_hook_get_muzzle_stats(
    uint64_t* out_refreshes,
    uint64_t* out_muzzle_checks,
    uint64_t* out_muzzle_blocks);
PERFOPT_API void perfopt_ff_hook_get_guard_stats(
    uint64_t* out_refreshes,
    uint64_t* out_muzzle_checks,
    uint64_t* out_muzzle_blocks,
    uint64_t* out_ally_sweep_blocks,
    uint64_t* out_shoot_blocks,
    uint64_t* out_midburst_aborts);
PERFOPT_API void perfopt_ff_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_ff_hook_uninstall(void);

/**
 * Iteration 14B-1 (Pillar 1 Phase 2): Native x64 zero-marshaling motion-accumulating
 * budgeter for `EFT.Player.LateUpdate` -> `MovementContext.DirectApplyMotion`.
 */
PERFOPT_API int32_t perfopt_motion_hook_install(
    uintptr_t player_late_base,
    uint32_t scan_start_off,
    uint32_t scan_end_off,
    int32_t mc_player_off,
    int32_t mc_motion_off,
    int32_t mc_dt_off);
PERFOPT_API void perfopt_motion_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_motion_hook_is_installed(void);
PERFOPT_API int32_t perfopt_motion_hook_is_enabled(void);
PERFOPT_API void perfopt_motion_hook_set_skip_combat(int32_t skip_combat);
PERFOPT_API int32_t perfopt_motion_hook_get_skip_combat(void);
PERFOPT_API void perfopt_motion_hook_get_stats(
    uint64_t* out_skipped,
    uint64_t* out_executed,
    uint64_t* out_flushed,
    uintptr_t* out_site);
PERFOPT_API void perfopt_motion_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_motion_hook_uninstall(void);

/**
 * Iteration 20A: Native x64 11B prologue strider for `EFT.MovementContext.LimitMotionXZ`.
 */
PERFOPT_API int32_t perfopt_install_limit_motion_hook(
    uintptr_t fn_addr,
    int32_t mc_player_off,
    int32_t mc_vel_off,
    int32_t player_ovmgr_off,
    int32_t ovmgr_prone_off,
    uintptr_t* out_site);
PERFOPT_API void perfopt_uninstall_limit_motion_hook(void);
PERFOPT_API void perfopt_set_limit_motion_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_limit_motion_is_installed(void);
PERFOPT_API int32_t perfopt_limit_motion_is_enabled(void);
PERFOPT_API void perfopt_get_limit_motion_stats(uint64_t* out_skipped, uint64_t* out_executed);
PERFOPT_API void perfopt_limit_motion_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);

/**
 * Iteration 14B-2 (Pillar 1 Phase 2): Native x64 18B prologue budgeter for
 * `EFT.Player.VisualPass` (occluded non-combat >8m AI @ 25 Hz round-robin).
 */
PERFOPT_API int32_t perfopt_vpass_hook_install(uintptr_t visual_pass_base);
PERFOPT_API void perfopt_vpass_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_vpass_hook_is_installed(void);
PERFOPT_API int32_t perfopt_vpass_hook_is_enabled(void);
PERFOPT_API void perfopt_vpass_hook_get_stats(uint64_t* out_skipped, uint64_t* out_executed, uintptr_t* out_site);
PERFOPT_API void perfopt_vpass_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_vpass_hook_uninstall(void);

/**
 * Iteration 16A: Pure native x64 spatial+direction cache for
 * `EFT.Player+FirearmController.OverlapLn` (14B prologue).
 */
PERFOPT_API void perfopt_ovln_cache_reset(void);
PERFOPT_API void perfopt_ovln_hook_set_frame(int32_t frame);
PERFOPT_API int32_t perfopt_ovln_hook_install(
    uintptr_t ovln_base,
    uintptr_t get_up_fn,
    int32_t off_weapon_root,
    int32_t off_fc_player);
PERFOPT_API void perfopt_ovln_hook_uninstall(void);
PERFOPT_API void perfopt_ovln_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_ovln_hook_set_params(int32_t local_max_age, int32_t bot_max_age);
PERFOPT_API int32_t perfopt_ovln_hook_is_installed(void);
PERFOPT_API int32_t perfopt_ovln_hook_is_enabled(void);
PERFOPT_API void perfopt_ovln_hook_get_stats(
    uint64_t* out_hits,
    uint64_t* out_local_hits,
    uint64_t* out_bot_hits,
    uint64_t* out_misses,
    uintptr_t* out_site);
PERFOPT_API void perfopt_ovln_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);

/**
 * Iteration 16B: Pure native x64 budgeter for `BetterSource.ManualUpdate` (15B prologue).
 */
PERFOPT_API void perfopt_audio_hook_set_frame(uint32_t frame);
PERFOPT_API int32_t perfopt_audio_hook_install(
    uintptr_t manual_update_base,
    int32_t off_need_update,
    int32_t off_is_fading,
    int32_t off_stop_scheduled,
    int32_t off_is_culled);
PERFOPT_API void perfopt_audio_hook_uninstall(void);
PERFOPT_API void perfopt_audio_hook_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_audio_hook_set_active_half_rate(int32_t enabled);
PERFOPT_API int32_t perfopt_audio_hook_get_active_half_rate(void);
PERFOPT_API int32_t perfopt_audio_hook_is_installed(void);
PERFOPT_API int32_t perfopt_audio_hook_is_enabled(void);
PERFOPT_API void perfopt_audio_hook_get_stats(
    uint64_t* out_skipped,
    uint64_t* out_culled_skipped,
    uint64_t* out_active_skipped,
    uint64_t* out_executed,
    uintptr_t* out_site);
PERFOPT_API void perfopt_audio_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);

/**
 * Iteration 16C: `PerfectCullingCrossSceneGroup.UpdateSwitchQueuesMT` x86-64 TSO fence elision.
 */
PERFOPT_API int32_t perfopt_culling_fence_install(uintptr_t update_queues_mt_base);
PERFOPT_API void perfopt_culling_fence_uninstall(void);
PERFOPT_API void perfopt_culling_fence_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_culling_fence_is_installed(void);
PERFOPT_API int32_t perfopt_culling_fence_is_enabled(void);
PERFOPT_API void perfopt_culling_fence_get_sites(uintptr_t* out_site0, uintptr_t* out_site1);

/**
 * Iteration 18A / 18B: UnityPlayer.dll engine-level optimizations (`18A` LightManager
 * O(1) active count + `18B` JobQueue::Steal x86-64 TSO Load-Load fence elision).
 */
PERFOPT_API int32_t perfopt_unity_get_text_section(uintptr_t* out_base, uint32_t* out_size);
PERFOPT_API int32_t perfopt_unity_light_count_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_light_count_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_light_count_is_installed(void);
PERFOPT_API int32_t perfopt_unity_light_count_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_light_count_get_site(void);
PERFOPT_API void perfopt_unity_light_count_uninstall(void);

PERFOPT_API int32_t perfopt_unity_job_fence_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_job_fence_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_job_fence_is_installed(void);
PERFOPT_API int32_t perfopt_unity_job_fence_is_patched(void);
PERFOPT_API void perfopt_unity_job_fence_get_sites(uintptr_t* out0, uintptr_t* out1, uintptr_t* out2);
PERFOPT_API void perfopt_unity_job_fence_uninstall(void);

/* 21A: UnityPlayer.dll!TransformChangeDispatch clean-cacheline store avoidance */
PERFOPT_API int32_t perfopt_unity_transform_dispatch_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_transform_dispatch_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_transform_dispatch_is_installed(void);
PERFOPT_API int32_t perfopt_unity_transform_dispatch_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_transform_dispatch_get_site(void);
PERFOPT_API void perfopt_unity_transform_dispatch_uninstall(void);

/* 21B: UnityPlayer.dll!RendererScene::UpdateDirty AVX2 flag scanner */
PERFOPT_API int32_t perfopt_unity_renderer_dirty_scan_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_renderer_dirty_scan_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_renderer_dirty_scan_is_installed(void);
PERFOPT_API int32_t perfopt_unity_renderer_dirty_scan_is_patched(void);
PERFOPT_API void perfopt_unity_renderer_dirty_scan_get_stats(
    uint64_t* out_calls,
    uint64_t* out_scanned,
    uint64_t* out_dirty,
    uintptr_t* out_site);
PERFOPT_API void perfopt_unity_renderer_dirty_scan_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_unity_renderer_dirty_scan_uninstall(void);
PERFOPT_API void perfopt_unity_renderer_dirty_scan_avx2_direct(uintptr_t scene, uint32_t count);

/* 22A: UnityPlayer.dll!GetLightmappingMode pure leaf fast-path */
PERFOPT_API int32_t perfopt_unity_light_bake_mode_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_light_bake_mode_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_light_bake_mode_is_installed(void);
PERFOPT_API int32_t perfopt_unity_light_bake_mode_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_light_bake_mode_get_site(void);
PERFOPT_API void perfopt_unity_light_bake_mode_uninstall(void);

/* 22B: UnityPlayer.dll!CullLights CL0-first branch reorder */
PERFOPT_API int32_t perfopt_unity_light_cull_install(uintptr_t scan_base, uint32_t scan_size, uintptr_t bake_mode_site);
PERFOPT_API void perfopt_unity_light_cull_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_light_cull_is_installed(void);
PERFOPT_API int32_t perfopt_unity_light_cull_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_light_cull_get_site(void);
PERFOPT_API void perfopt_unity_light_cull_uninstall(void);

/* 23A/23B/23C: UnityPlayer.dll LODGroup & CullScene AVX2/prefetch job hooks */
typedef struct UnityCullOutList {
    uint32_t* data;
    uint32_t count;
} UnityCullOutList;

PERFOPT_API int32_t perfopt_unity_lod_calc_job_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_lod_calc_job_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_lod_calc_job_is_installed(void);
PERFOPT_API int32_t perfopt_unity_lod_calc_job_is_patched(void);
PERFOPT_API void perfopt_unity_lod_calc_job_get_stats(uint64_t* out_calls, uint64_t* out_items, uint64_t* out_emitted, uintptr_t* out_site);
PERFOPT_API void perfopt_unity_lod_calc_job_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_unity_lod_calc_job_uninstall(void);
PERFOPT_API void perfopt_unity_lod_calc_job_avx2_direct(const uint8_t* job_data, uint32_t job_index);

PERFOPT_API int32_t perfopt_unity_cull_filter_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_cull_filter_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_cull_filter_is_installed(void);
PERFOPT_API int32_t perfopt_unity_cull_filter_is_patched(void);
PERFOPT_API void perfopt_unity_cull_filter_get_stats(uint64_t* out_calls, uint64_t* out_items, uint64_t* out_emitted, uintptr_t* out_site);
PERFOPT_API void perfopt_unity_cull_filter_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_unity_cull_filter_uninstall(void);
PERFOPT_API void perfopt_unity_cull_filter_avx2_direct(
    const uint8_t* cull_ctx,
    const uint8_t* entries,
    uint64_t start,
    uint64_t end,
    UnityCullOutList* out_list);

PERFOPT_API int32_t perfopt_unity_frustum_cull_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_frustum_cull_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_frustum_cull_is_installed(void);
PERFOPT_API int32_t perfopt_unity_frustum_cull_is_patched(void);
PERFOPT_API void perfopt_unity_frustum_cull_get_stats(uint64_t* out_calls, uint64_t* out_items, uint64_t* out_emitted, uintptr_t* out_site);
PERFOPT_API void perfopt_unity_frustum_cull_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_unity_frustum_cull_uninstall(void);
PERFOPT_API void perfopt_unity_frustum_cull_avx2_direct(
    UnityCullOutList* out_list,
    const uint8_t* cull_ctx,
    const uint8_t* const* lod_mgrs,
    const uint8_t* meta_entries,
    const uint8_t* bounds_entries,
    uint64_t start,
    uint64_t end,
    const float* planes12);

/**
 * Iteration 24 (24B/24C/24D/24E): Zero-trampoline in-place UnityPlayer.dll hotpath rewrites.
 */
PERFOPT_API int32_t perfopt_unity_visnodes_dedup_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_visnodes_dedup_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_visnodes_dedup_is_installed(void);
PERFOPT_API int32_t perfopt_unity_visnodes_dedup_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_visnodes_dedup_get_site(void);
PERFOPT_API void perfopt_unity_visnodes_dedup_uninstall(void);

PERFOPT_API int32_t perfopt_unity_visnodes_prefetch_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_visnodes_prefetch_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_visnodes_prefetch_is_installed(void);
PERFOPT_API int32_t perfopt_unity_visnodes_prefetch_is_enabled(void);
PERFOPT_API uintptr_t perfopt_unity_visnodes_prefetch_get_site(void);
PERFOPT_API void perfopt_unity_visnodes_prefetch_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_unity_visnodes_prefetch_uninstall(void);

PERFOPT_API int32_t perfopt_unity_entity_id_check_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_entity_id_check_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_entity_id_check_is_installed(void);
PERFOPT_API int32_t perfopt_unity_entity_id_check_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_entity_id_check_get_site(void);
PERFOPT_API void perfopt_unity_entity_id_check_uninstall(void);

PERFOPT_API int32_t perfopt_unity_transform_dirty_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_transform_dirty_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_transform_dirty_is_installed(void);
PERFOPT_API int32_t perfopt_unity_transform_dirty_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_transform_dirty_get_site(void);
PERFOPT_API void perfopt_unity_transform_dirty_uninstall(void);

PERFOPT_API int32_t perfopt_unity_playable_create_fd_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_playable_create_fd_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_playable_create_fd_is_installed(void);
PERFOPT_API int32_t perfopt_unity_playable_create_fd_is_patched(void);
PERFOPT_API uintptr_t perfopt_unity_playable_create_fd_get_site(void);
PERFOPT_API void perfopt_unity_playable_create_fd_uninstall(void);

/**
 * Iteration 25 (25A): UnityPlayer JobQueue::ProcessJobs worker spin threshold tuning (+0x14DCAA6).
 */
PERFOPT_API int32_t perfopt_unity_job_spin_install(uintptr_t scan_base, uint32_t scan_size, uint32_t spin_count);
PERFOPT_API void perfopt_unity_job_spin_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_unity_job_spin_set_count(uint32_t spin_count);
PERFOPT_API int32_t perfopt_unity_job_spin_is_installed(void);
PERFOPT_API int32_t perfopt_unity_job_spin_is_patched(void);
PERFOPT_API uint32_t perfopt_unity_job_spin_get_count(void);
PERFOPT_API uintptr_t perfopt_unity_job_spin_get_site(void);
PERFOPT_API void perfopt_unity_job_spin_uninstall(void);

/* Wave 5 Track 3: Hardware topology auto-calibration helper (`perfopt_unity_hotpath_opt.c`). */
PERFOPT_API void perfopt_auto_calibrate_topology(
    uint32_t max_l3_mb,
    int32_t active_workers,
    int32_t logical_cores,
    int32_t* out_enable_prefetch,
    int32_t* out_job_spin_count);

/**
 * Wave 3A: Native UnityPlayer.dll PlayableGraph::EvaluateAndWait & CollectActiveAnimators
 * occluded AI filter (`perfopt_unity_anim_filter.c`).
 */
PERFOPT_API int32_t perfopt_unity_anim_filter_install(uintptr_t scan_base, uint32_t scan_size);
PERFOPT_API void perfopt_unity_anim_filter_uninstall(void);
PERFOPT_API void perfopt_unity_anim_filter_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_unity_anim_filter_set_raid_active(int32_t active);
PERFOPT_API void perfopt_unity_anim_filter_set_frame(uint32_t frame);
PERFOPT_API void perfopt_unity_anim_filter_clear_bots(void);
PERFOPT_API void perfopt_unity_anim_filter_sync_bots(
    int32_t count,
    const uintptr_t* body_anims,
    const uintptr_t* arms_anims,
    const uintptr_t* body_graphs_opt,
    const uintptr_t* arms_graphs_opt,
    const uint8_t* tiers,
    const uint8_t* buckets);
PERFOPT_API void perfopt_unity_anim_filter_sync_bots_ex(
    int32_t count,
    const uintptr_t* body_anims,
    const uintptr_t* arms_anims,
    const uintptr_t* body_graphs_opt,
    const uintptr_t* arms_graphs_opt,
    const uintptr_t* phase_keys_opt,
    const uint8_t* tiers,
    const uint8_t* buckets);
PERFOPT_API void perfopt_unity_anim_filter_set_filter_ai_arms(int32_t enabled);
PERFOPT_API int32_t perfopt_unity_anim_filter_get_filter_ai_arms(void);
PERFOPT_API void perfopt_unity_anim_filter_set_stride_masks(uint32_t mid_mask, uint32_t far_mask);
PERFOPT_API void perfopt_unity_anim_filter_set_periods_us(uint32_t mid_period_us, uint32_t far_period_us);
PERFOPT_API void perfopt_unity_anim_filter_set_visible_period_us(uint32_t visible_period_us);
PERFOPT_API uint32_t perfopt_unity_anim_filter_get_visible_period_us(void);
PERFOPT_API void perfopt_unity_anim_filter_set_ignore_hw_visible(int32_t ignore);
PERFOPT_API int32_t perfopt_unity_anim_filter_get_ignore_hw_visible(void);
PERFOPT_API int32_t perfopt_unity_anim_filter_is_installed(void);
PERFOPT_API int32_t perfopt_unity_anim_filter_is_enabled(void);
PERFOPT_API void perfopt_unity_anim_filter_get_stats(
    uint64_t* out_pg_emitted,
    uint64_t* out_pg_skipped,
    uint64_t* out_pg_flushes,
    uint64_t* out_pg_fence_skips,
    uint64_t* out_anim_kept,
    uint64_t* out_anim_skipped,
    uintptr_t* out_pg_site,
    uintptr_t* out_ac_site);
PERFOPT_API void perfopt_unity_anim_filter_get_pg_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_unity_anim_filter_get_ac_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);

/**
 * Wave 3B.3: AudioSourceCullingHandler.GetPosition Native Cache (`perfopt_audio_hook.c`).
 */
PERFOPT_API void perfopt_audio_pos_hook_set_frame(uint32_t frame);
PERFOPT_API void perfopt_audio_pos_cache_reset(void);
PERFOPT_API void perfopt_audio_pos_hook_set_max_age(int32_t max_age_frames);
PERFOPT_API int32_t perfopt_audio_pos_hook_get_max_age(void);
PERFOPT_API int32_t perfopt_audio_pos_hook_install(uintptr_t get_pos_base, int32_t cached_ptr_off);
PERFOPT_API void perfopt_audio_pos_hook_set_enabled(int32_t enabled);
PERFOPT_API int32_t perfopt_audio_pos_hook_is_installed(void);
PERFOPT_API int32_t perfopt_audio_pos_hook_is_enabled(void);
PERFOPT_API void perfopt_audio_pos_hook_get_stats(uint64_t* out_hits, uint64_t* out_misses, uintptr_t* out_site);
PERFOPT_API void perfopt_audio_pos_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_audio_pos_hook_uninstall(void);

/**
 * Wave 3C.1: ArmsLateUpdate SyncTransforms local stride & manual notify (`perfopt_bot_late_hook.c`).
 */
PERFOPT_API void perfopt_arms_sync_elide_set_elide_ai(int32_t elide_ai);
PERFOPT_API void perfopt_arms_sync_elide_set_local_stride(int32_t stride);
PERFOPT_API int32_t perfopt_arms_sync_elide_get_local_stride(void);
PERFOPT_API void perfopt_arms_sync_elide_notify_manual_sync(uint32_t frame);
PERFOPT_API void perfopt_notify_fixed_update_step(void);
PERFOPT_API uint32_t perfopt_get_fixed_update_epoch(void);

/**
 * Iteration 14A (Pillar 3): Zero-privilege MainThread On-CPU Cycle Meter (`QueryThreadCycleTime`)
 * & Wave 3B.2 / Wave 5 monotonic microsecond clock broadcast (`perfopt_driver_begin_frame_ex`).
 */
PERFOPT_API void perfopt_driver_begin_frame(int32_t frame);
PERFOPT_API void perfopt_driver_begin_frame_ex(int32_t frame, uint32_t dt_us);
PERFOPT_API void perfopt_driver_reset_clock(void);
PERFOPT_API uint64_t perfopt_driver_get_clock_us(void);

/**
 * Wave 5 Track 4: Diagnostic Shadow-Verify tolerance auditor (0.0 = OFF default).
 */
PERFOPT_API void perfopt_shadow_verify_set_rate(float rate);
PERFOPT_API float perfopt_shadow_verify_get_rate(void);
PERFOPT_API void perfopt_shadow_verify_reset(void);
PERFOPT_API void perfopt_shadow_verify_get_stats(
    uint64_t* out_samples,
    uint64_t* out_bool_mismatches,
    float* out_max_err_mm,
    float* out_p99_err_mm);
PERFOPT_API void perfopt_cycle_meter_reset(void);
PERFOPT_API void perfopt_cycle_meter_tick(int32_t frame, int32_t phase_tag);
PERFOPT_API void perfopt_cycle_meter_get_summary(
    uint64_t* out_frames,
    uint64_t* out_total_cycles,
    uint64_t* out_max_cycles,
    uint64_t* out_last_cycles);
PERFOPT_API int32_t perfopt_cycle_meter_dump_csv(const char* utf8_path);

/**
 * Wave 6 (P0): `PhysicsExtensions+Simulation.Update` death-ragdoll & Wave 7A priority/vehicle simulation rate.
 */
PERFOPT_API void perfopt_phys_sim_set_fresh_near_hz(int32_t hz);
PERFOPT_API int32_t perfopt_phys_sim_get_fresh_near_hz(void);
PERFOPT_API void perfopt_phys_sim_set_vehicle_ranges(const uintptr_t* begins, const uintptr_t* ends, int32_t count);
PERFOPT_API void perfopt_phys_sim_set_priority_hz(int32_t hz);
PERFOPT_API int32_t perfopt_phys_sim_get_priority_hz(void);
PERFOPT_API void perfopt_phys_sim_get_priority_stats(
    uint64_t* out_vehicle_near_forced,
    uint64_t* out_support_vehicle_events);

/**
 * Wave 7A-2: Native EarlyUpdate PlayerLoopSystem::updateFunction Sync Callback (`perfopt_bot_late_hook.c`).
 */
PERFOPT_API void perfopt_phys_sync_early_init(uintptr_t phys_sync_fn, uintptr_t time_frame_fn);
PERFOPT_API uintptr_t perfopt_phys_sync_early_get_fn_slot(void);
PERFOPT_API void perfopt_phys_sync_early_set_state(int32_t raid_active, int32_t enabled, int32_t reset_epoch_sync);
PERFOPT_API void perfopt_phys_sync_early_get_stats(
    uint64_t* out_phase_syncs,
    uint64_t* out_early_calls,
    uint64_t* out_epoch_skips);

/**
 * Wave 7B-2: Native BotHearingPathOpt (`perfopt_bot_hearing_hook.c`).
 */
PERFOPT_API int32_t perfopt_bot_hearing_hook_install(
    uintptr_t add_point_base,
    uintptr_t check_prev_base,
    uintptr_t klass_place_for_check,
    const int32_t* offs13);
PERFOPT_API void perfopt_bot_hearing_set_enabled(int32_t enabled);
PERFOPT_API void perfopt_bot_hearing_set_raid_active(int32_t active);
PERFOPT_API void perfopt_bot_hearing_set_sain_loaded(int32_t loaded);
PERFOPT_API void perfopt_bot_hearing_set_budget(int32_t max_paths_per_frame, int32_t frame_budget_us);
PERFOPT_API void perfopt_bot_hearing_set_max_y_diff(float max_y_diff);
PERFOPT_API void perfopt_bot_hearing_clear_caches(void);
PERFOPT_API void perfopt_bot_hearing_get_stats(
    uint64_t* out_total_calls,
    uint64_t* out_group_dedup_hits,
    uint64_t* out_path_cache_hits,
    uint64_t* out_budget_throttled,
    uint64_t* out_paths_calculated,
    uintptr_t* out_add_site,
    uintptr_t* out_prev_site);
PERFOPT_API void perfopt_bot_hearing_add_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_bot_hearing_prev_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes);
PERFOPT_API void perfopt_bot_hearing_hook_uninstall(void);

#ifdef __cplusplus
}
#endif
