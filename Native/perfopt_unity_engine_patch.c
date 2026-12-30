#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"
#include <immintrin.h>
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * 18A: UnityLightCountOpt (LightManager::PrepareLightCulling O(N) -> O(1))
 *
 * `LightManager::PrepareLightCulling` (`UnityPlayer.dll+0x143AE80`) walks the
 * intrusive `m_AllLights` linked list (`[rax + 0x08]`) solely to count total
 * lights into `rsi` as an initial vector capacity before calling
 * `GatherLightsForCulling` (`0x1479560`), which iterates only
 * `m_ActiveRealtimeLights` (`[rax + 0x10]`, dense hash map with active element
 * count already maintained at `uint32_t [rax + 0x1C]`).
 *
 * Pattern (38 bytes, wildcard +29..+32 for `call 0x1800c6b00` rel32):
 *   +00: 41 8B F4              mov esi, r12d
 *   +03: 48 8B 48 08           mov rcx, [rax + 8]
 *   +07: 48 3B C8              cmp rcx, rax
 *   +10: 74 10                 je +0x10 (-> +28)
 *   +12: 0F 1F 40 00           nop dword ptr [rax]
 *   +16: 48 8B 49 08           mov rcx, [rcx + 8]
 *   +20: 48 FF C6              inc rsi
 *   +23: 48 3B C8              cmp rcx, rax
 *   +26: 75 F4                 jne -0x0c (-> +16)
 *   +28: E8 ?? ?? ?? ??        call <GetTlsStorage>
 *   +33: 48 85 F6              test rsi, rsi
 *   +36: 75 24                 jne +0x24
 *
 * Patched 8 bytes at site + 0:
 *   8B 70 1C   mov esi, dword ptr [rax + 0x1C]  (zero-extends into rsi)
 *   EB 17      jmp short +0x17                  (lands at site + 28 = call)
 *   90 90 90   nop; nop; nop
 * ============================================================================ */

static const uint8_t kLightPatPrefix[29] = {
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
static const uint8_t kLightPatSuffix[5] = { 0x48u, 0x85u, 0xF6u, 0x75u, 0x24u };
static const uint8_t kLightOrig8[8]     = { 0x41u, 0x8Bu, 0xF4u, 0x48u, 0x8Bu, 0x48u, 0x08u, 0x48u };
static const uint8_t kLightPatch8[8]    = { 0x8Bu, 0x70u, 0x1Cu, 0xEBu, 0x17u, 0x90u, 0x90u, 0x90u };

/* ============================================================================
 * 18B: UnityJobQueueFenceOpt (JobQueue::Steal x86-64 TSO Load-Load Fence)
 *
 * Three Chase-Lev `steal()` loops emit `nop; lock or dword [rsp], 0` between
 * loading `queue->top` (`+0x80`) and loading `queue->bottom` (`+0xC0`), with
 * zero intervening stores and all commits guarded by `lock cmpxchg`.
 * Replacing the 5B fence (`F0 83 0C 24 00`) with 5B NOP (`0F 1F 44 00 00`)
 * elides the pipeline drain while preserving x86-64 TSO Load-Load ordering.
 *
 * FORBIDDEN REDLINE:
 *   `UnityPlayer.dll+0x14DC5A8` (`JobQueue::take()`, immediately before
 *   `+0x14DC5AD`) is a genuine Chase-Lev Store-Load barrier between decrementing
 *   `bottom` and reading `top`. Under x86-64 TSO, Store-Load is NOT ordered!
 *   `+0x14DC5A8` MUST NEVER be elided.
 * ============================================================================ */

static const uint8_t kStealPat0[21] = {
    0x4Du, 0x8Bu, 0x9Du, 0x80u, 0x00u, 0x00u, 0x00u, 0x90u,
    0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u,
    0x49u, 0x8Bu, 0xB5u, 0xC0u, 0x00u, 0x00u, 0x00u, 0x90u
};
static const uint8_t kStealPat1[21] = {
    0x48u, 0x8Bu, 0xB2u, 0x80u, 0x00u, 0x00u, 0x00u, 0x90u,
    0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u,
    0x4Cu, 0x8Bu, 0x9Au, 0xC0u, 0x00u, 0x00u, 0x00u, 0x90u
};
static const uint8_t kStealPat2[21] = {
    0x4Cu, 0x8Bu, 0x9Eu, 0x80u, 0x00u, 0x00u, 0x00u, 0x90u,
    0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u,
    0x4Cu, 0x8Bu, 0x86u, 0xC0u, 0x00u, 0x00u, 0x00u, 0x90u
};

static const PerfOptPatchDesc kLightCountPatchDesc = {
    "UnityLightCountOpt (18A)",
    "UnityPlayer.dll!LightManager::PrepareLightCulling (+0x143AEA0)",
    "Replace O(N) m_AllLights linked-list count walk with O(1) read of m_ActiveRealtimeLights count [rax+0x1C].",
    8u
};

static const PerfOptPatchDesc kJobFencePatchDesc = {
    "UnityJobQueueFenceOpt (18B)",
    "UnityPlayer.dll!JobQueue::Steal (+0x14DC704/+0x14DC901/+0x14DD898)",
    "Elide redundant Load-Load lock or [rsp],0 with 5B NOP under x86-64 TSO; JobQueue::take() Store-Load fence untouched.",
    5u
};

typedef struct UnityLightCountState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
} UnityLightCountState;

typedef struct UnityJobFenceState {
    uintptr_t sites[3];
    int32_t installed;
    int32_t enabled;
} UnityJobFenceState;

static UnityLightCountState g_light_count = { 0 };
static UnityJobFenceState g_job_fence = { 0 };

PERFOPT_API int32_t perfopt_unity_get_text_section(uintptr_t* out_base, uint32_t* out_size) {
#ifndef _WIN32
    if (out_base != NULL) *out_base = 0;
    if (out_size != NULL) *out_size = 0;
    return 0;
#else
    return perfopt_get_module_text_section(L"UnityPlayer.dll", out_base, out_size);
#endif
}

/* ---------- 18A: UnityLightCountOpt ---------- */

PERFOPT_API int32_t perfopt_unity_light_count_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    (void)kLightCountPatchDesc;
    if (scan_base == 0 || scan_size < 38u) {
        return 0;
    }
    const uint8_t* base = (const uint8_t*)scan_base;
    uintptr_t found = 0;
    uint32_t hits = 0;
    const uint32_t limit = scan_size - 38u;
    for (uint32_t i = 0; i <= limit; ++i) {
        if (base[i] == kLightPatPrefix[0]
            && memcmp(base + i, kLightPatPrefix, sizeof(kLightPatPrefix)) == 0
            && memcmp(base + i + 33u, kLightPatSuffix, sizeof(kLightPatSuffix)) == 0)
        {
            found = (uintptr_t)(base + i);
            ++hits;
            if (hits > 1u) {
                return 0;
            }
        }
    }
    if (hits != 1u || found == 0) {
        return 0;
    }

    if (g_light_count.installed) {
        if (g_light_count.site == found) {
            return 1;
        }
        perfopt_unity_light_count_uninstall();
    }

    g_light_count.site = found;
    g_light_count.installed = 1;
    g_light_count.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_light_count_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_light_count.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_light_count.enabled == want) return;
    const uint8_t* bytes = want ? kLightPatch8 : kLightOrig8;
    if (perfopt_patch_bytes_atomic(g_light_count.site, bytes, 8u, 0)) {
        g_light_count.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_light_count_is_installed(void) {
    return g_light_count.installed;
}

PERFOPT_API int32_t perfopt_unity_light_count_is_patched(void) {
    return g_light_count.installed && g_light_count.enabled;
}

PERFOPT_API uintptr_t perfopt_unity_light_count_get_site(void) {
    return g_light_count.installed ? g_light_count.site : 0u;
}

PERFOPT_API void perfopt_unity_light_count_uninstall(void) {
#ifdef _WIN32
    if (!g_light_count.installed) return;
    if (g_light_count.enabled) {
        perfopt_patch_bytes_atomic(g_light_count.site, kLightOrig8, 8u, 0);
    }
    g_light_count.site = 0;
    g_light_count.installed = 0;
    g_light_count.enabled = 0;
#endif
}

/* ---------- 18B: UnityJobQueueFenceOpt ---------- */

PERFOPT_API int32_t perfopt_unity_job_fence_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    (void)kJobFencePatchDesc;
    if (scan_base == 0 || scan_size < 21u) {
        return 0;
    }
    const uint8_t* base = (const uint8_t*)scan_base;
    uintptr_t p0 = perfopt_find_unique_bytes(base, scan_size, kStealPat0, sizeof(kStealPat0));
    uintptr_t p1 = perfopt_find_unique_bytes(base, scan_size, kStealPat1, sizeof(kStealPat1));
    uintptr_t p2 = perfopt_find_unique_bytes(base, scan_size, kStealPat2, sizeof(kStealPat2));
    if (p0 == 0 || p1 == 0 || p2 == 0) {
        return 0;
    }
    uintptr_t f0 = p0 + 8u;
    uintptr_t f1 = p1 + 8u;
    uintptr_t f2 = p2 + 8u;

    if (g_job_fence.installed) {
        if (g_job_fence.sites[0] == f0 && g_job_fence.sites[1] == f1 && g_job_fence.sites[2] == f2) {
            return 1;
        }
        perfopt_unity_job_fence_uninstall();
    }

    g_job_fence.sites[0] = f0;
    g_job_fence.sites[1] = f1;
    g_job_fence.sites[2] = f2;
    g_job_fence.installed = 1;
    g_job_fence.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_job_fence_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_job_fence.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_job_fence.enabled == want) return;
    const uint8_t* bytes = want ? kPerfOptX64Nop5 : kPerfOptX64LockOrRsp0;
    if (perfopt_patch_bytes_atomic(g_job_fence.sites[0], bytes, PERFOPT_X64_FENCE5_LEN, 1)
        && perfopt_patch_bytes_atomic(g_job_fence.sites[1], bytes, PERFOPT_X64_FENCE5_LEN, 1)
        && perfopt_patch_bytes_atomic(g_job_fence.sites[2], bytes, PERFOPT_X64_FENCE5_LEN, 1))
    {
        g_job_fence.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_job_fence_is_installed(void) {
    return g_job_fence.installed;
}

PERFOPT_API int32_t perfopt_unity_job_fence_is_patched(void) {
    return g_job_fence.installed && g_job_fence.enabled;
}

PERFOPT_API void perfopt_unity_job_fence_get_sites(uintptr_t* out0, uintptr_t* out1, uintptr_t* out2) {
    if (out0 != NULL) *out0 = g_job_fence.installed ? g_job_fence.sites[0] : 0u;
    if (out1 != NULL) *out1 = g_job_fence.installed ? g_job_fence.sites[1] : 0u;
    if (out2 != NULL) *out2 = g_job_fence.installed ? g_job_fence.sites[2] : 0u;
}

PERFOPT_API void perfopt_unity_job_fence_uninstall(void) {
#ifdef _WIN32
    if (!g_job_fence.installed) return;
    if (g_job_fence.enabled) {
        perfopt_patch_bytes_atomic(g_job_fence.sites[0], kPerfOptX64LockOrRsp0, PERFOPT_X64_FENCE5_LEN, 1);
        perfopt_patch_bytes_atomic(g_job_fence.sites[1], kPerfOptX64LockOrRsp0, PERFOPT_X64_FENCE5_LEN, 1);
        perfopt_patch_bytes_atomic(g_job_fence.sites[2], kPerfOptX64LockOrRsp0, PERFOPT_X64_FENCE5_LEN, 1);
    }
    g_job_fence.sites[0] = 0;
    g_job_fence.sites[1] = 0;
    g_job_fence.sites[2] = 0;
    g_job_fence.installed = 0;
    g_job_fence.enabled = 0;
#endif
}

/* ============================================================================
 * 21A: UnityTransformDispatchOpt (`UnityPlayer.dll+0x117C012`)
 *
 * Inside `TransformChangeDispatch`, Unity computes `rcx = r8 & ~rsi` and
 * unconditionally writes `mask[edi] = rcx` BEFORE testing `test rsi, r8; je`.
 * When `(r8 & rsi) == 0`, `(r8 & ~rsi) == r8`, so the store wrote back the
 * unchanged value and dirtied the cache line. Reordering `test rsi, r8; je`
 * ahead of the mask update elides all clean-line writebacks in-place (15B).
 * ============================================================================ */

#define XFORM_DISPATCH_ANCHOR_LEN   23u
#define XFORM_DISPATCH_PATCH_OFFSET 8u
#define XFORM_DISPATCH_PATCH_LEN    15u

static const PerfOptPatchDesc kXformDispatchPatchDesc = {
    "UnityTransformDispatchOpt (21A)",
    "UnityPlayer.dll!TransformChangeDispatch (+0x117C012)",
    "Reorder test+je before mask write so clean transform cache lines are never dirtied.",
    XFORM_DISPATCH_PATCH_LEN
};

static const uint8_t kXformDispatchAnchor[XFORM_DISPATCH_ANCHOR_LEN] = {
    0x48u, 0x8Bu, 0x43u, 0x40u,              /* mov rax, qword [rbx + 0x40] */
    0x4Cu, 0x8Bu, 0x04u, 0x02u,              /* mov r8, qword [rdx + rax] */
    0x49u, 0x8Bu, 0xC8u,                     /* mov rcx, r8 */
    0x49u, 0x23u, 0xCFu,                     /* and rcx, r15 */
    0x48u, 0x89u, 0x0Cu, 0x02u,              /* mov qword [rdx + rax], rcx */
    0x4Cu, 0x85u, 0xC6u,                     /* test rsi, r8 */
    0x74u, 0x4Du                             /* je +0x4D */
};

static const uint8_t kXformDispatchOrig15[XFORM_DISPATCH_PATCH_LEN] = {
    0x49u, 0x8Bu, 0xC8u,                     /* mov rcx, r8 */
    0x49u, 0x23u, 0xCFu,                     /* and rcx, r15 */
    0x48u, 0x89u, 0x0Cu, 0x02u,              /* mov qword [rdx + rax], rcx */
    0x4Cu, 0x85u, 0xC6u,                     /* test rsi, r8 */
    0x74u, 0x4Du                             /* je +0x4D */
};

static const uint8_t kXformDispatchPatched15[XFORM_DISPATCH_PATCH_LEN] = {
    0x4Cu, 0x85u, 0xC6u,                     /* test rsi, r8 */
    0x74u, 0x57u,                            /* je +0x57 (identical target: +0x17+0x57 == +0x21+0x4D) */
    0x49u, 0x8Bu, 0xC8u,                     /* mov rcx, r8 */
    0x49u, 0x23u, 0xCFu,                     /* and rcx, r15 */
    0x48u, 0x89u, 0x0Cu, 0x02u               /* mov qword [rdx + rax], rcx */
};

typedef struct UnityXformDispatchState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
} UnityXformDispatchState;

static UnityXformDispatchState g_xform_dispatch = { 0 };

PERFOPT_API int32_t perfopt_unity_transform_dispatch_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    (void)kXformDispatchPatchDesc;
    if (scan_base == 0 || scan_size < XFORM_DISPATCH_ANCHOR_LEN) {
        return 0;
    }
    const uint8_t* base = (const uint8_t*)scan_base;
    const uintptr_t anchor = perfopt_find_unique_bytes(
        base, scan_size, kXformDispatchAnchor, XFORM_DISPATCH_ANCHOR_LEN);
    if (anchor == 0) {
        return 0;
    }
    const uintptr_t site = anchor + XFORM_DISPATCH_PATCH_OFFSET;
    if (memcmp((const void*)site, kXformDispatchOrig15, XFORM_DISPATCH_PATCH_LEN) != 0) {
        return 0;
    }

    if (g_xform_dispatch.installed) {
        if (g_xform_dispatch.site == site) {
            return 1;
        }
        perfopt_unity_transform_dispatch_uninstall();
    }

    g_xform_dispatch.site = site;
    g_xform_dispatch.installed = 1;
    g_xform_dispatch.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_transform_dispatch_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_xform_dispatch.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_xform_dispatch.enabled == want) return;
    const uint8_t* bytes = want ? kXformDispatchPatched15 : kXformDispatchOrig15;
    if (perfopt_patch_bytes_rw(g_xform_dispatch.site, bytes, XFORM_DISPATCH_PATCH_LEN, NULL)) {
        g_xform_dispatch.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_transform_dispatch_is_installed(void) {
    return g_xform_dispatch.installed;
}

PERFOPT_API int32_t perfopt_unity_transform_dispatch_is_patched(void) {
    return g_xform_dispatch.installed && g_xform_dispatch.enabled;
}

PERFOPT_API uintptr_t perfopt_unity_transform_dispatch_get_site(void) {
    return g_xform_dispatch.installed ? g_xform_dispatch.site : 0u;
}

PERFOPT_API void perfopt_unity_transform_dispatch_uninstall(void) {
#ifdef _WIN32
    if (!g_xform_dispatch.installed) return;
    if (g_xform_dispatch.enabled) {
        perfopt_unpatch_bytes_rw(g_xform_dispatch.site, kXformDispatchOrig15, XFORM_DISPATCH_PATCH_LEN);
    }
    g_xform_dispatch.site = 0;
    g_xform_dispatch.installed = 0;
    g_xform_dispatch.enabled = 0;
#endif
}

/* ============================================================================
 * 21B: UnityRendererDirtyScanOpt (`UnityPlayer.dll+0x1470370`)
 *
 * Replaces the byte-at-a-time dirty-flag scan inside `RendererScene::UpdateDirty`
 * with a pure C AVX2 vector scan (`_mm256_cmpeq_epi8` + `_mm256_movemask_epi8`).
 * Maintains exact sequential semantics when a virtual callback modifies later
 * flags or reallocates the flags buffer mid-pass.
 * ============================================================================ */

#define RENDERER_ENTRY_ANCHOR_LEN    34u
#define RENDERER_PATCH_OFFSET        10u
#define RENDERER_LOOP_HDR_OFFSET     0x2Au
#define RENDERER_LOOP_HDR_LEN        14u
#define RENDERER_RESUME_OFFSET       0x78u
#define RENDERER_MIN_SCAN_BYTES      (RENDERER_RESUME_OFFSET + 5u)
#define RENDERER_PATCH_LEN           5u
#define RENDERER_STUB_CAP            128u

#define RENDERER_SCENE_ARRAY_OFF     0x88u
#define RENDERER_SCENE_COUNT_OFF     0x98u
#define RENDERER_SCENE_FLAGS_OFF     0xC8u
#define RENDERER_ENTRY_STRIDE        0x18u
#define RENDERER_BASE_ADJUST         0x50u
#define RENDERER_UPDATE_VTBL_OFF     0xE8u
#define RENDERER_FLAG_NEEDS_UPDATE   1u
#define RENDERER_FLAG_UPDATED_MARK   4u
#define AVX2_LANE_BYTES              32u

static const PerfOptPatchDesc kRendererDirtyScanDesc = {
    "UnityRendererDirtyScanOpt (21B)",
    "UnityPlayer.dll!RendererScene::UpdateDirty (+0x1470370)",
    "AVX2 32B/iter flag scanner via perfopt_stub_unity_renderer_dirty_scan; exact sequential equivalence.",
    RENDERER_PATCH_LEN
};

static const uint8_t kRendererEntryAnchor[RENDERER_ENTRY_ANCHOR_LEN] = {
    0x8Bu, 0x83u, 0x98u, 0x00u, 0x00u, 0x00u, /* mov eax, dword [rbx + 0x98] */
    0x85u, 0xC0u,                             /* test eax, eax */
    0x74u, 0x6Eu,                             /* je +0x6E (resume) */
    0x48u, 0x89u, 0x6Cu, 0x24u, 0x40u,        /* mov qword [rsp + 0x40], rbp  <-- patch site */
    0x49u, 0x8Bu, 0xFFu,                      /* mov rdi, r15 */
    0x48u, 0x89u, 0x74u, 0x24u, 0x48u,        /* mov qword [rsp + 0x48], rsi */
    0x49u, 0x8Bu, 0xF7u,                      /* mov rsi, r15 */
    0x4Cu, 0x89u, 0x74u, 0x24u, 0x50u,        /* mov qword [rsp + 0x50], r14 */
    0x44u, 0x8Bu, 0xF0u                       /* mov r14d, eax */
};

static const uint8_t kRendererLoopHdr[RENDERER_LOOP_HDR_LEN] = {
    0x48u, 0x8Bu, 0xABu, 0xC8u, 0x00u, 0x00u, 0x00u, /* mov rbp, qword [rbx + 0xC8] */
    0x80u, 0x7Cu, 0x3Du, 0x00u, 0x01u,               /* cmp byte [rbp + rdi], 1 */
    0x75u, 0x24u                                     /* jne +0x24 */
};

static const uint8_t kRendererOrig5[RENDERER_PATCH_LEN] = {
    0x48u, 0x89u, 0x6Cu, 0x24u, 0x40u         /* mov qword [rsp + 0x40], rbp */
};

typedef void (*RendererNodeUpdateFn)(uintptr_t obj);

typedef struct UnityRendererDirtyScanState {
    PerfOptStubHeader hdr;      /* +0x08 dispatch_fn, +0x10 resume_addr */
    uint64_t calls;
    uint64_t total_scanned;
    uint64_t dirty_hits;
    uintptr_t site;
    void* stub_page;
    uint32_t stub_bytes;
    int32_t installed;
    int32_t enabled;
    uint8_t orig5[RENDERER_PATCH_LEN];
    uint8_t pad0[3];
} UnityRendererDirtyScanState;

static UnityRendererDirtyScanState g_renderer_dirty_scan = { 0 };

__attribute__((target("avx2")))
static void unity_renderer_dirty_scan_avx2(uintptr_t scene, uint32_t count) {
    ++g_renderer_dirty_scan.calls;
    g_renderer_dirty_scan.total_scanned += (uint64_t)count;
    if (scene == 0 || count == 0u) {
        return;
    }

    const __m256i target_v = _mm256_set1_epi8((char)RENDERER_FLAG_NEEDS_UPDATE);
    uint32_t i = 0u;
    while (i < count) {
        uint8_t* flags = *(uint8_t* const*)(scene + RENDERER_SCENE_FLAGS_OFF);
        if (i + AVX2_LANE_BYTES <= count) {
            const __m256i chunk = _mm256_loadu_si256((const __m256i*)(const void*)(flags + i));
            const uint32_t mask = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, target_v));
            if (mask == 0u) {
                i += AVX2_LANE_BYTES;
                continue;
            }
            const uint32_t idx = i + (uint32_t)__builtin_ctz(mask);
            ++g_renderer_dirty_scan.dirty_hits;
            const uintptr_t arr_base = *(const uintptr_t*)(scene + RENDERER_SCENE_ARRAY_OFF);
            const uintptr_t node = *(const uintptr_t*)(arr_base + (size_t)idx * RENDERER_ENTRY_STRIDE);
            if (node != 0) {
                const uintptr_t obj = node - RENDERER_BASE_ADJUST;
                const uintptr_t vtbl = *(const uintptr_t*)obj;
                const RendererNodeUpdateFn fn = *(const RendererNodeUpdateFn*)(vtbl + RENDERER_UPDATE_VTBL_OFF);
                fn(obj);
            }
            flags = *(uint8_t* const*)(scene + RENDERER_SCENE_FLAGS_OFF);
            flags[idx] |= (uint8_t)RENDERER_FLAG_UPDATED_MARK;
            i = idx + 1u;
            continue;
        }

        if (flags[i] == (uint8_t)RENDERER_FLAG_NEEDS_UPDATE) {
            ++g_renderer_dirty_scan.dirty_hits;
            const uintptr_t arr_base = *(const uintptr_t*)(scene + RENDERER_SCENE_ARRAY_OFF);
            const uintptr_t node = *(const uintptr_t*)(arr_base + (size_t)i * RENDERER_ENTRY_STRIDE);
            if (node != 0) {
                const uintptr_t obj = node - RENDERER_BASE_ADJUST;
                const uintptr_t vtbl = *(const uintptr_t*)obj;
                const RendererNodeUpdateFn fn = *(const RendererNodeUpdateFn*)(vtbl + RENDERER_UPDATE_VTBL_OFF);
                fn(obj);
            }
            flags = *(uint8_t* const*)(scene + RENDERER_SCENE_FLAGS_OFF);
            flags[i] |= (uint8_t)RENDERER_FLAG_UPDATED_MARK;
        }
        ++i;
    }
}

PERFOPT_API void perfopt_unity_renderer_dirty_scan_avx2_direct(uintptr_t scene, uint32_t count) {
    unity_renderer_dirty_scan_avx2(scene, count);
}

PERFOPT_API int32_t perfopt_unity_renderer_dirty_scan_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    (void)kRendererDirtyScanDesc;
    if (scan_base == 0 || scan_size < RENDERER_MIN_SCAN_BYTES) {
        return 0;
    }
    const uint8_t* base = (const uint8_t*)scan_base;
    const uintptr_t anchor = perfopt_find_unique_bytes(
        base, scan_size, kRendererEntryAnchor, RENDERER_ENTRY_ANCHOR_LEN);
    if (anchor == 0) {
        return 0;
    }
    if ((anchor - scan_base) + RENDERER_MIN_SCAN_BYTES > (uintptr_t)scan_size) {
        return 0;
    }
    const uintptr_t site = anchor + RENDERER_PATCH_OFFSET;
    const uintptr_t loop_hdr = anchor + RENDERER_LOOP_HDR_OFFSET;
    const uintptr_t resume_addr = anchor + RENDERER_RESUME_OFFSET;
    if (memcmp((const void*)site, kRendererOrig5, RENDERER_PATCH_LEN) != 0
        || memcmp((const void*)loop_hdr, kRendererLoopHdr, RENDERER_LOOP_HDR_LEN) != 0
        || *(const uint8_t*)resume_addr != 0xE8u)
    {
        return 0;
    }

    if (g_renderer_dirty_scan.installed) {
        if (g_renderer_dirty_scan.site == site) {
            return 1;
        }
        perfopt_unity_renderer_dirty_scan_uninstall();
    }

    void* stub_page = perfopt_alloc_near_executable_page(site + RENDERER_PATCH_LEN);
    if (stub_page == NULL) {
        return 0;
    }

/* 21B: mid-function E9 jump into UnityPlayer.dll!RendererScene::UpdateDirty.
 * Standalone .pdata MUST NOT be registered here because rsp lies inside
 * UnityPlayer.dll's already-allocated frame (no return address at [rsp]). */
    const uint32_t stub_len = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        RENDERER_STUB_CAP,
        perfopt_stub_unity_renderer_dirty_scan_start,
        perfopt_stub_unity_renderer_dirty_scan_end,
        (uint64_t)(uintptr_t)&g_renderer_dirty_scan.hdr);
    if (stub_len == 0 || !perfopt_stub_finalize_rx(stub_page, stub_len)) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    /* Check +/-2GB signed rel32 reach and patch JMP once at install (runtime toggle is pure data-gating). */
    const intptr_t rel_check = (intptr_t)(uintptr_t)stub_page - (intptr_t)(site + RENDERER_PATCH_LEN);
    if (rel_check < (intptr_t)INT32_MIN || rel_check > (intptr_t)INT32_MAX) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_renderer_dirty_scan.hdr, 0, sizeof(g_renderer_dirty_scan.hdr));
    g_renderer_dirty_scan.hdr.enabled = 0;
    g_renderer_dirty_scan.hdr.dispatch_fn = (uintptr_t)&unity_renderer_dirty_scan_avx2;
    g_renderer_dirty_scan.hdr.orig_target = resume_addr;
    g_renderer_dirty_scan.hdr.alt_counter = (uint64_t)(site + RENDERER_PATCH_LEN);

    const int32_t rel32 = (int32_t)rel_check;
    uint8_t jmp5[RENDERER_PATCH_LEN];
    jmp5[0] = 0xE9u;
    memcpy(jmp5 + 1u, &rel32, sizeof(int32_t));
    if (!perfopt_patch_bytes_atomic(site, jmp5, RENDERER_PATCH_LEN, 0)) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    g_renderer_dirty_scan.calls = 0;
    g_renderer_dirty_scan.total_scanned = 0;
    g_renderer_dirty_scan.dirty_hits = 0;
    g_renderer_dirty_scan.site = site;
    g_renderer_dirty_scan.stub_page = stub_page;
    g_renderer_dirty_scan.stub_bytes = stub_len;
    memcpy(g_renderer_dirty_scan.orig5, kRendererOrig5, RENDERER_PATCH_LEN);
    g_renderer_dirty_scan.installed = 1;
    g_renderer_dirty_scan.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_renderer_dirty_scan_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_renderer_dirty_scan.installed) return;
    const int32_t want = enabled ? 1 : 0;
    __atomic_store_n(&g_renderer_dirty_scan.hdr.enabled, want, __ATOMIC_RELEASE);
    g_renderer_dirty_scan.enabled = want;
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_renderer_dirty_scan_is_installed(void) {
    return g_renderer_dirty_scan.installed;
}

PERFOPT_API int32_t perfopt_unity_renderer_dirty_scan_is_patched(void) {
    return g_renderer_dirty_scan.installed
        && (__atomic_load_n(&g_renderer_dirty_scan.hdr.enabled, __ATOMIC_RELAXED) != 0);
}

PERFOPT_API void perfopt_unity_renderer_dirty_scan_get_stats(
    uint64_t* out_calls,
    uint64_t* out_scanned,
    uint64_t* out_dirty,
    uintptr_t* out_site)
{
    if (out_calls != NULL) *out_calls = g_renderer_dirty_scan.calls;
    if (out_scanned != NULL) *out_scanned = g_renderer_dirty_scan.total_scanned;
    if (out_dirty != NULL) *out_dirty = g_renderer_dirty_scan.dirty_hits;
    if (out_site != NULL) *out_site = g_renderer_dirty_scan.installed ? g_renderer_dirty_scan.site : 0u;
}

PERFOPT_API void perfopt_unity_renderer_dirty_scan_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_renderer_dirty_scan.installed ? (uintptr_t)g_renderer_dirty_scan.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_renderer_dirty_scan.installed ? g_renderer_dirty_scan.stub_bytes : 0u;
}

PERFOPT_API void perfopt_unity_renderer_dirty_scan_uninstall(void) {
#ifdef _WIN32
    if (!g_renderer_dirty_scan.installed) return;
    __atomic_store_n(&g_renderer_dirty_scan.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_patch_bytes_atomic(
        g_renderer_dirty_scan.site, g_renderer_dirty_scan.orig5, RENDERER_PATCH_LEN, 0);
    if (g_renderer_dirty_scan.stub_page != NULL) {
        perfopt_free_executable_page(g_renderer_dirty_scan.stub_page);
        g_renderer_dirty_scan.stub_page = NULL;
    }
    g_renderer_dirty_scan.site = 0;
    g_renderer_dirty_scan.stub_bytes = 0;
    g_renderer_dirty_scan.installed = 0;
    g_renderer_dirty_scan.enabled = 0;
#endif
}

/* ============================================================================
 * 22A: UnityLightBakeModeOpt (`UnityPlayer.dll!GetLightmappingMode +0x1460200`)
 *
 * Collapses the 3-level call chain (`+0x1460200 -> +0x10DDB50 -> +0x144FCF0`)
 * into a 46-byte leaf function with zero stack allocations and zero calls.
 * ============================================================================ */

#define LIGHT_BAKE_MODE_BODY_LEN       86u
#define LIGHT_BAKE_MODE_CALL_OP_OFF    0x16u
#define LIGHT_BAKE_MODE_REL32_OFF      0x17u
#define LIGHT_BAKE_MODE_NEXT_IP_OFF    0x1Bu
#define LIGHT_BAKE_HELPER1_PRE_LEN     18u
#define LIGHT_BAKE_HELPER1_REL32_OFF   19u
#define LIGHT_BAKE_HELPER1_NEXT_IP_OFF 23u
#define LIGHT_BAKE_HELPER1_POST_LEN    9u
#define LIGHT_BAKE_HELPER2_LEN         26u

static const uint8_t kLightBakeOrigPrefix[LIGHT_BAKE_MODE_REL32_OFF] = {
    0x48u, 0x83u, 0xECu, 0x28u,               /* sub rsp, 0x28 */
    0x83u, 0x79u, 0x38u, 0x04u,               /* cmp dword [rcx + 0x38], 4 */
    0x74u, 0x42u,                             /* je +0x42 */
    0x44u, 0x0Fu, 0xB6u, 0xC2u,               /* movzx r8d, dl */
    0x48u, 0x8Bu, 0xD1u,                      /* mov rdx, rcx */
    0x48u, 0x8Du, 0x4Cu, 0x24u, 0x30u,        /* lea rcx, [rsp + 0x30] */
    0xE8u                                     /* call helper1 */
};

static const uint8_t kLightBakeOrigSuffix[LIGHT_BAKE_MODE_BODY_LEN - LIGHT_BAKE_MODE_NEXT_IP_OFF] = {
    0x48u, 0x8Bu, 0x44u, 0x24u, 0x30u,
    0x83u, 0xF8u, 0x04u,
    0x74u, 0x20u,
    0x8Bu, 0x4Cu, 0x24u, 0x34u,
    0x83u, 0xF8u, 0x01u,
    0x75u, 0x04u,
    0x85u, 0xC9u,
    0x74u, 0x13u,
    0x83u, 0xF8u, 0x02u,
    0x74u, 0x15u,
    0x83u, 0xF8u, 0x01u,
    0x75u, 0x09u,
    0x3Bu, 0xC8u,
    0x75u, 0x05u,
    0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u,
    0x33u, 0xC0u, 0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u,
    0xB8u, 0x02u, 0x00u, 0x00u, 0x00u, 0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u
};

static const uint8_t kLightBakeHelper1Pre[LIGHT_BAKE_HELPER1_PRE_LEN] = {
    0x40u, 0x53u,
    0x48u, 0x83u, 0xECu, 0x20u,
    0x48u, 0x8Bu, 0xC2u,
    0x48u, 0x8Bu, 0xD9u,
    0x48u, 0x8Bu, 0xD1u,
    0x48u, 0x8Bu, 0xC8u
};

static const uint8_t kLightBakeHelper1Post[LIGHT_BAKE_HELPER1_POST_LEN] = {
    0x48u, 0x8Bu, 0xC3u,
    0x48u, 0x83u, 0xC4u, 0x20u,
    0x5Bu,
    0xC3u
};

static const uint8_t kLightBakeHelper2[LIGHT_BAKE_HELPER2_LEN] = {
    0x80u, 0xB9u, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x8Bu, 0x41u, 0x7Cu,
    0x48u, 0x89u, 0x02u,
    0x48u, 0x8Bu, 0xC2u,
    0x75u, 0x06u,
    0xC7u, 0x02u, 0x04u, 0x00u, 0x00u, 0x00u,
    0xC3u
};

typedef struct UnityLightBakeModeState {
    uintptr_t site;
    uint32_t patch_len;
    int32_t installed;
    int32_t enabled;
    uint8_t orig[LIGHT_BAKE_MODE_BODY_LEN];
} UnityLightBakeModeState;

static UnityLightBakeModeState g_light_bake_mode = { 0 };

static uintptr_t find_unique_light_bake_mode(const uint8_t* base, uint32_t size) {
    if (base == NULL || size < LIGHT_BAKE_MODE_BODY_LEN) return 0;
    const uint32_t suf_len = (uint32_t)sizeof(kLightBakeOrigSuffix);
    uintptr_t found = 0;
    const uint32_t limit = size - LIGHT_BAKE_MODE_BODY_LEN;
    for (uint32_t i = 0; i <= limit; ++i) {
        if (memcmp(base + i, kLightBakeOrigPrefix, LIGHT_BAKE_MODE_REL32_OFF) != 0) continue;
        if (memcmp(base + i + LIGHT_BAKE_MODE_NEXT_IP_OFF, kLightBakeOrigSuffix, suf_len) != 0) continue;
        if (found != 0) return 0;
        found = (uintptr_t)(base + i);
    }
    return found;
}

static int verify_light_bake_mode_callees(uintptr_t site, uintptr_t scan_base, uint32_t scan_size) {
    int32_t rel1 = 0;
    memcpy(&rel1, (const void*)(site + LIGHT_BAKE_MODE_REL32_OFF), sizeof(rel1));
    const uintptr_t h1 = (uintptr_t)((intptr_t)(site + LIGHT_BAKE_MODE_NEXT_IP_OFF) + (intptr_t)rel1);
    const uintptr_t scan_end = scan_base + scan_size;
    if (h1 < scan_base || h1 + LIGHT_BAKE_HELPER1_NEXT_IP_OFF + LIGHT_BAKE_HELPER1_POST_LEN > scan_end) {
        return 0;
    }
    if (memcmp((const void*)h1, kLightBakeHelper1Pre, LIGHT_BAKE_HELPER1_PRE_LEN) != 0) return 0;
    if (*(const uint8_t*)(h1 + LIGHT_BAKE_HELPER1_PRE_LEN) != 0xE8u) return 0;
    if (memcmp((const void*)(h1 + LIGHT_BAKE_HELPER1_NEXT_IP_OFF), kLightBakeHelper1Post, LIGHT_BAKE_HELPER1_POST_LEN) != 0) {
        return 0;
    }
    int32_t rel2 = 0;
    memcpy(&rel2, (const void*)(h1 + LIGHT_BAKE_HELPER1_REL32_OFF), sizeof(rel2));
    const uintptr_t h2 = (uintptr_t)((intptr_t)(h1 + LIGHT_BAKE_HELPER1_NEXT_IP_OFF) + (intptr_t)rel2);
    if (h2 < scan_base || h2 + LIGHT_BAKE_HELPER2_LEN > scan_end) {
        return 0;
    }
    return memcmp((const void*)h2, kLightBakeHelper2, LIGHT_BAKE_HELPER2_LEN) == 0 ? 1 : 0;
}

PERFOPT_API int32_t perfopt_unity_light_bake_mode_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    if (scan_base == 0 || scan_size < LIGHT_BAKE_MODE_BODY_LEN) return 0;
    const size_t tmpl_len = (size_t)(perfopt_patch_unity_light_bake_mode_end - perfopt_patch_unity_light_bake_mode_start);
    if (tmpl_len == 0 || tmpl_len > LIGHT_BAKE_MODE_BODY_LEN) return 0;

    const uintptr_t site = find_unique_light_bake_mode((const uint8_t*)scan_base, scan_size);
    if (site == 0) return 0;
    if (!verify_light_bake_mode_callees(site, scan_base, scan_size)) return 0;

    if (g_light_bake_mode.installed) {
        if (g_light_bake_mode.site == site) return 1;
        perfopt_unity_light_bake_mode_uninstall();
    }

    memcpy(g_light_bake_mode.orig, (const void*)site, tmpl_len);
    g_light_bake_mode.site = site;
    g_light_bake_mode.patch_len = (uint32_t)tmpl_len;
    g_light_bake_mode.installed = 1;
    g_light_bake_mode.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_light_bake_mode_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_light_bake_mode.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_light_bake_mode.enabled == want) return;
    const uint8_t* bytes = want ? perfopt_patch_unity_light_bake_mode_start : g_light_bake_mode.orig;
    if (perfopt_patch_bytes_rw(g_light_bake_mode.site, bytes, g_light_bake_mode.patch_len, NULL)) {
        g_light_bake_mode.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_light_bake_mode_is_installed(void) {
    return g_light_bake_mode.installed;
}

PERFOPT_API int32_t perfopt_unity_light_bake_mode_is_patched(void) {
    return g_light_bake_mode.installed && g_light_bake_mode.enabled;
}

PERFOPT_API uintptr_t perfopt_unity_light_bake_mode_get_site(void) {
    return g_light_bake_mode.installed ? g_light_bake_mode.site : 0u;
}

PERFOPT_API void perfopt_unity_light_bake_mode_uninstall(void) {
#ifdef _WIN32
    if (!g_light_bake_mode.installed) return;
    if (g_light_bake_mode.enabled) {
        perfopt_unpatch_bytes_rw(
            g_light_bake_mode.site, g_light_bake_mode.orig, g_light_bake_mode.patch_len);
    }
    g_light_bake_mode.site = 0;
    g_light_bake_mode.patch_len = 0;
    g_light_bake_mode.installed = 0;
    g_light_bake_mode.enabled = 0;
#endif
}

/* ============================================================================
 * 22B: UnityLightCullOpt (`UnityPlayer.dll!CullLights +0x1479674`, 78B window)
 *
 * Reorders `CullLights` per-light filter to test cheap CL0 fields (`cullingMask`
 * and `intensity`) before reading CL1/CL2 or checking `hasBaked && bakeType==2`.
 * ============================================================================ */

#define LIGHT_CULL_WINDOW_LEN     78u
#define LIGHT_CULL_CALL_OP_OFF    0x27u
#define LIGHT_CULL_CALL_REL32_OFF 0x28u
#define LIGHT_CULL_JE1_REL32_OFF  0x31u
#define LIGHT_CULL_JE2_REL32_OFF  0x3Fu
#define LIGHT_CULL_JA3_REL32_OFF  0x4Au
#define LIGHT_CULL_REL32_BYTES    4u
#define LIGHT_CULL_REL32_DISP_OFF 2u
#define LIGHT_CULL_JCC6_LEN       6u

/* 78B CullLights filter sequence with 4 rel32 slots masked during scan */
static const uint8_t kLightCullOrigPat[LIGHT_CULL_WINDOW_LEN] = {
    0x0Fu, 0xB6u, 0x95u, 0xB0u, 0x00u, 0x00u, 0x00u, /* +0x00 movzx edx, byte [rbp+0xB0] */
    0x48u, 0x8Bu, 0x47u, 0x68u,                      /* +0x07 mov rax, [rdi+0x68] */
    0x4Cu, 0x8Bu, 0x6Fu, 0x68u,                      /* +0x0B mov r13, [rdi+0x68] */
    0x49u, 0x8Bu, 0xCDu,                             /* +0x0F mov rcx, r13 */
    0x44u, 0x8Bu, 0x78u, 0x38u,                      /* +0x12 mov r15d, [rax+0x38] */
    0x48u, 0x8Bu, 0x85u, 0xA8u, 0x00u, 0x00u, 0x00u, /* +0x16 mov rax, [rbp+0xA8] */
    0x8Bu, 0x80u, 0x40u, 0x02u, 0x00u, 0x00u,        /* +0x1D mov eax, [rax+0x240] */
    0x89u, 0x44u, 0x24u, 0x40u,                      /* +0x23 mov [rsp+0x40], eax */
    0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,               /* +0x27 call GetLightmappingMode */
    0x83u, 0xF8u, 0x02u,                             /* +0x2C cmp eax, 2 */
    0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,        /* +0x2F je skip */
    0x8Bu, 0x44u, 0x24u, 0x40u,                      /* +0x35 mov eax, [rsp+0x40] */
    0x41u, 0x85u, 0x45u, 0x30u,                      /* +0x39 test [r13+0x30], eax */
    0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,        /* +0x3D je skip */
    0x45u, 0x0Fu, 0x2Fu, 0x65u, 0x3Cu,               /* +0x43 comiss xmm12, [r13+0x3C] */
    0x0Fu, 0x87u, 0x00u, 0x00u, 0x00u, 0x00u         /* +0x48 ja skip */
};

static int is_light_cull_masked_byte(uint32_t off) {
    return (off >= LIGHT_CULL_CALL_REL32_OFF && off < LIGHT_CULL_CALL_REL32_OFF + LIGHT_CULL_REL32_BYTES)
        || (off >= LIGHT_CULL_JE1_REL32_OFF && off < LIGHT_CULL_JE1_REL32_OFF + LIGHT_CULL_REL32_BYTES)
        || (off >= LIGHT_CULL_JE2_REL32_OFF && off < LIGHT_CULL_JE2_REL32_OFF + LIGHT_CULL_REL32_BYTES)
        || (off >= LIGHT_CULL_JA3_REL32_OFF && off < LIGHT_CULL_JA3_REL32_OFF + LIGHT_CULL_REL32_BYTES);
}

static uintptr_t find_unique_light_cull_window(const uint8_t* base, uint32_t size) {
    if (base == NULL || size < LIGHT_CULL_WINDOW_LEN) return 0;
    uintptr_t found = 0;
    const uint32_t limit = size - LIGHT_CULL_WINDOW_LEN;
    for (uint32_t i = 0; i <= limit; ++i) {
        if (base[i] != kLightCullOrigPat[0] || base[i + LIGHT_CULL_CALL_OP_OFF] != 0xE8u) continue;
        int match = 1;
        for (uint32_t k = 1; k < LIGHT_CULL_WINDOW_LEN; ++k) {
            if (!is_light_cull_masked_byte(k) && base[i + k] != kLightCullOrigPat[k]) {
                match = 0;
                break;
            }
        }
        if (!match) continue;
        if (found != 0) return 0;
        found = (uintptr_t)(base + i);
    }
    return found;
}

static uintptr_t resolve_rel32_branch_target(uintptr_t disp_addr) {
    int32_t rel = 0;
    memcpy(&rel, (const void*)disp_addr, sizeof(rel));
    return (uintptr_t)((intptr_t)(disp_addr + LIGHT_CULL_REL32_BYTES) + (intptr_t)rel);
}

static void write_patch_jcc_rel32(
    uint8_t* buf,
    uintptr_t site,
    const uint8_t* label,
    uintptr_t target)
{
    const uint32_t disp_off = (uint32_t)(label - perfopt_patch_unity_light_cull_start) + LIGHT_CULL_REL32_DISP_OFF;
    const intptr_t next_ip = (intptr_t)(site + disp_off + LIGHT_CULL_REL32_BYTES);
    const int32_t rel = (int32_t)((intptr_t)target - next_ip);
    memcpy(buf + disp_off, &rel, sizeof(rel));
}

typedef struct UnityLightCullState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
    uint8_t orig[LIGHT_CULL_WINDOW_LEN];
    uint8_t patched[LIGHT_CULL_WINDOW_LEN];
} UnityLightCullState;

static UnityLightCullState g_light_cull = { 0 };

PERFOPT_API int32_t perfopt_unity_light_cull_install(uintptr_t scan_base, uint32_t scan_size, uintptr_t bake_mode_site) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size; (void)bake_mode_site;
    return 0;
#else
    if (scan_base == 0 || scan_size < LIGHT_CULL_WINDOW_LEN) return 0;
    const size_t tmpl_len = (size_t)(perfopt_patch_unity_light_cull_end - perfopt_patch_unity_light_cull_start);
    if (tmpl_len == 0 || tmpl_len > LIGHT_CULL_WINDOW_LEN) return 0;

    const uintptr_t site = find_unique_light_cull_window((const uint8_t*)scan_base, scan_size);
    if (site == 0) return 0;

    const uintptr_t call_tgt = resolve_rel32_branch_target(site + LIGHT_CULL_CALL_REL32_OFF);
    if (bake_mode_site != 0 && call_tgt != bake_mode_site) return 0;

    const uintptr_t skip1 = resolve_rel32_branch_target(site + LIGHT_CULL_JE1_REL32_OFF);
    const uintptr_t skip2 = resolve_rel32_branch_target(site + LIGHT_CULL_JE2_REL32_OFF);
    const uintptr_t skip3 = resolve_rel32_branch_target(site + LIGHT_CULL_JA3_REL32_OFF);
    if (skip1 != skip2 || skip1 != skip3) return 0;

    if (g_light_cull.installed) {
        if (g_light_cull.site == site && g_light_cull.orig[0] == *(const uint8_t*)site) return 1;
        perfopt_unity_light_cull_uninstall();
    }

    memcpy(g_light_cull.orig, (const void*)site, LIGHT_CULL_WINDOW_LEN);
    memcpy(g_light_cull.patched, perfopt_patch_unity_light_cull_start, tmpl_len);
    if (tmpl_len < LIGHT_CULL_WINDOW_LEN) {
        memset(g_light_cull.patched + tmpl_len, PERFOPT_X64_NOP1, LIGHT_CULL_WINDOW_LEN - tmpl_len);
    }
    write_patch_jcc_rel32(g_light_cull.patched, site, perfopt_patch_unity_light_cull_je1, skip1);
    write_patch_jcc_rel32(g_light_cull.patched, site, perfopt_patch_unity_light_cull_ja2, skip1);
    write_patch_jcc_rel32(g_light_cull.patched, site, perfopt_patch_unity_light_cull_je3, skip1);
    write_patch_jcc_rel32(g_light_cull.patched, site, perfopt_patch_unity_light_cull_je4, skip1);

    g_light_cull.site = site;
    g_light_cull.installed = 1;
    g_light_cull.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_light_cull_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_light_cull.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_light_cull.enabled == want) return;
    const uint8_t* bytes = want ? g_light_cull.patched : g_light_cull.orig;
    if (perfopt_patch_bytes_rw(g_light_cull.site, bytes, LIGHT_CULL_WINDOW_LEN, NULL)) {
        g_light_cull.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_light_cull_is_installed(void) {
    return g_light_cull.installed;
}

PERFOPT_API int32_t perfopt_unity_light_cull_is_patched(void) {
    return g_light_cull.installed && g_light_cull.enabled;
}

PERFOPT_API uintptr_t perfopt_unity_light_cull_get_site(void) {
    return g_light_cull.installed ? g_light_cull.site : 0u;
}

PERFOPT_API void perfopt_unity_light_cull_uninstall(void) {
#ifdef _WIN32
    if (!g_light_cull.installed) return;
    if (g_light_cull.enabled) {
        perfopt_unpatch_bytes_rw(g_light_cull.site, g_light_cull.orig, LIGHT_CULL_WINDOW_LEN);
    }
    g_light_cull.site = 0;
    g_light_cull.installed = 0;
    g_light_cull.enabled = 0;
#endif
}
