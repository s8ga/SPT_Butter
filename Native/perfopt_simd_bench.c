#include "tests/bench_common.h"

/* ============================================================================
 * SPT_ButterNative Verification & Microbenchmark Orchestrator
 *
 * Executes all 4 domain-split C test suites under `Native/tests/` in exact
 * canonical order covering AVX2+FMA3 bot classification, spatial/temporal
 * physics caches, GameAssembly.dll x64 hooks, CycleMeter, and UnityPlayer.dll
 * engine patches (35/35 unit tests).
 * ============================================================================ */

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);

    int fails = 0;
    fails += perfopt_run_part1_simd_caches_scc();
    fails += perfopt_run_part2_physics_ai_hooks();
    fails += perfopt_run_part3_audio_culling_unity_fences();
    fails += perfopt_run_part4_unity_cull_lod_hotpath();
    fails += perfopt_run_part5_wave5_adaptive();
    fails += perfopt_run_part6_wave6();

    return (fails == 0) ? 0 : 1;
}
