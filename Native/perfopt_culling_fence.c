#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"
#include <stddef.h>
#include <string.h>

/* ============================================================================
 * 16C: PerfectCullingCrossSceneGroup.UpdateSwitchQueuesMT TSO Fence Elision
 *
 * Replaces two redundant Load-Load `lock or dword ptr [rsp], 0` barriers
 * immediately following `mov eax, dword ptr [rax + 0x18]` with 5-byte NOPs
 * (`0F 1F 44 00 00`), preserving x86-64 TSO Load-Load ordering.
 * ============================================================================ */

static const PerfOptPatchDesc kCullingFencePatchDesc = {
    "PerfectCullingFenceOpt (16C)",
    "Koenigz.PerfectCulling.EFT.PerfectCullingCrossSceneGroup.UpdateSwitchQueuesMT",
    "Elides 2x redundant Load-Load lock or [rsp],0 barriers with NOP5 inside [+0x08..+0x48].",
    5u
};

static const uint8_t kFencePattern[8] = {
    0x8Bu, 0x40u, 0x18u,                   /* mov eax, dword ptr [rax + 0x18] */
    0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u      /* lock or dword ptr [rsp], 0 */
};

typedef struct CullingFenceState {
    uintptr_t target_base;
    uintptr_t site0;
    uintptr_t site1;
    int32_t installed;
    int32_t enabled;
} CullingFenceState;

static CullingFenceState g_culling_fence = { 0 };

PERFOPT_API int32_t perfopt_culling_fence_install(uintptr_t update_queues_mt_base) {
#ifndef _WIN32
    (void)update_queues_mt_base;
    return 0;
#else
    (void)kCullingFencePatchDesc;
    if (update_queues_mt_base == 0) {
        return 0;
    }
    if (g_culling_fence.installed) {
        if (g_culling_fence.target_base == update_queues_mt_base) {
            return 1;
        }
        perfopt_culling_fence_uninstall();
    }

    uintptr_t found[2] = { 0, 0 };
    int match_count = 0;
    for (uint32_t off = 0x08u; off + 8u <= 0x48u; ++off) {
        const uint8_t* p = (const uint8_t*)(update_queues_mt_base + (uintptr_t)off);
        if (memcmp(p, kFencePattern, sizeof(kFencePattern)) == 0) {
            if (match_count < 2) {
                found[match_count] = (uintptr_t)(p + 3u);
            }
            ++match_count;
        }
    }

    if (match_count != 2 || found[0] == 0 || found[1] == 0) {
        return 0;
    }

    g_culling_fence.target_base = update_queues_mt_base;
    g_culling_fence.site0 = found[0];
    g_culling_fence.site1 = found[1];
    g_culling_fence.installed = 1;
    g_culling_fence.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_culling_fence_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_culling_fence.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_culling_fence.enabled == want) return;
    const uint8_t* bytes = want ? kPerfOptX64Nop5 : kPerfOptX64LockOrRsp0;
    if (perfopt_patch_bytes_atomic(g_culling_fence.site0, bytes, PERFOPT_X64_FENCE5_LEN, 1)
        && perfopt_patch_bytes_atomic(g_culling_fence.site1, bytes, PERFOPT_X64_FENCE5_LEN, 1))
    {
        g_culling_fence.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_culling_fence_is_installed(void) {
    return g_culling_fence.installed;
}

PERFOPT_API int32_t perfopt_culling_fence_is_enabled(void) {
    return g_culling_fence.enabled;
}

PERFOPT_API void perfopt_culling_fence_get_sites(uintptr_t* out_site0, uintptr_t* out_site1) {
    if (out_site0 != NULL) *out_site0 = g_culling_fence.installed ? g_culling_fence.site0 : 0u;
    if (out_site1 != NULL) *out_site1 = g_culling_fence.installed ? g_culling_fence.site1 : 0u;
}

PERFOPT_API void perfopt_culling_fence_uninstall(void) {
#ifdef _WIN32
    if (!g_culling_fence.installed) return;
    if (g_culling_fence.enabled) {
        perfopt_patch_bytes_atomic(g_culling_fence.site0, kPerfOptX64LockOrRsp0, PERFOPT_X64_FENCE5_LEN, 1);
        perfopt_patch_bytes_atomic(g_culling_fence.site1, kPerfOptX64LockOrRsp0, PERFOPT_X64_FENCE5_LEN, 1);
    }
    g_culling_fence.target_base = 0;
    g_culling_fence.site0 = 0;
    g_culling_fence.site1 = 0;
    g_culling_fence.installed = 0;
    g_culling_fence.enabled = 0;
#endif
}
