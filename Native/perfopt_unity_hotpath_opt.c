#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Iteration 24 (`24B/24C/24D/24E`): Load-Time In-Place UnityPlayer.dll Rewrites
 *
 * All four optimizations patch unique `UnityPlayer.dll` machine-code windows
 * cleanly in-place at startup (`PerfOptFrameDriver.IsInRaid == false`) using
 * `.S` read-only templates (`.intel_syntax noprefix`) with zero trampoline indirection:
 *   - 24B (`+0x12DE17D`, 84B window): Skip duplicate `[r15+0xac]&3` check and
 *     duplicate pure read-only `AreAllMaterialsReady(rsi+0x50)` call inside
 *     `MeshRenderer::BuildVisibleNodes`.
 *   - 24C (`+0x17D1E0`, 47B window): Rewrite `CheckEntityIdVersion` (853 E8
 *     callers) as zero-stack leaf fast path + exact frame-restoring cold tail.
 *   - 24D (`+0x11710B0`, 97B window): Rewrite `Transform::IsDirty` (`1.24%` STR
 *     exclusive) as zero-stack leaf fast path when `[r8+0x68] == 0`.
 *   - 24E (`+0x10CBE90`, 251B window): Rewrite `Playable::CreateFrameData`
 *     (`#1` PMC insns retired) as pure-leaf zero-stack, zero-PSF rewrite with
 *     exact `GetPlayState` (`+0x10D2690`) inlined.
 * ============================================================================ */

/* ---------- Common Helpers ---------- */

#ifdef _WIN32
static uintptr_t resolve_rel32_target(uintptr_t disp_addr) {
    int32_t rel = 0;
    memcpy(&rel, (const void*)disp_addr, sizeof(rel));
    return (uintptr_t)((intptr_t)(disp_addr + 4u) + (intptr_t)rel);
}

static int encode_rel32(uintptr_t disp_addr, uintptr_t target, int32_t* out_rel) {
    const intptr_t diff = (intptr_t)target - (intptr_t)(disp_addr + 4u);
    if (diff < (intptr_t)INT32_MIN || diff > (intptr_t)INT32_MAX) {
        return 0;
    }
    *out_rel = (int32_t)diff;
    return 1;
}

static uintptr_t find_unique_masked(
    const uint8_t* base,
    uint32_t size,
    const uint8_t* pat,
    const uint8_t* mask,
    uint32_t pat_len,
    uint32_t min_offset)
{
    if (base == NULL || pat == NULL || mask == NULL || size < min_offset + pat_len) {
        return 0;
    }
    uintptr_t found = 0;
    const uint32_t limit = size - pat_len;
    for (uint32_t i = min_offset; i <= limit; ++i) {
        if (base[i] != pat[0]) continue;
        int match = 1;
        for (uint32_t k = 1; k < pat_len; ++k) {
            if (mask[k] != 0u && base[i + k] != pat[k]) {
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
#endif

/* ============================================================================
 * 24B: MeshRenderer::BuildVisibleNodes Duplicate Check Elimination (+0x12DE17D)
 * ============================================================================ */

#define VISNODES_WINDOW_LEN       84u
#define VISNODES_PRE_OFF          33u
#define VISNODES_PRE_SIG_LEN      10u
#define VISNODES_CALL1_REL_OFF    0x05u
#define VISNODES_R15_PATCH_OFF    0x22u
#define VISNODES_R15_PATCH_LEN    14u
#define VISNODES_CALL2_PATCH_OFF  0x43u
#define VISNODES_CALL2_REL_OFF    0x48u
#define VISNODES_CALL2_PATCH_LEN  17u
#define VISNODES_MATS_PROLOG_LEN  22u

static const uint8_t kVisNodesPreSig10[VISNODES_PRE_SIG_LEN] = {
    0x41u, 0xF6u, 0x87u, 0xACu, 0x00u, 0x00u, 0x00u, 0x03u, 0x0Fu, 0x85u
};

static const uint8_t kVisNodesMatsProlog22[VISNODES_MATS_PROLOG_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x18u,
    0x55u, 0x56u, 0x57u, 0x41u, 0x56u, 0x41u, 0x57u,
    0x48u, 0x83u, 0xECu, 0x30u,
    0x48u, 0x8Bu, 0x01u,
    0x4Cu, 0x8Bu, 0xF1u
};

static const uint8_t kVisNodesPat84[VISNODES_WINDOW_LEN] = {
    /* +0x00 */ 0x48u, 0x8Du, 0x4Eu, 0x50u,
    /* +0x04 */ 0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* +0x09 */ 0x84u, 0xC0u, 0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* +0x11 */ 0x66u, 0x83u, 0xBEu, 0x12u, 0x01u, 0x00u, 0x00u, 0x00u, 0x75u, 0x07u,
                0x4Cu, 0x8Bu, 0xB6u, 0x08u, 0x02u, 0x00u, 0x00u,
    /* +0x22 */ 0x41u, 0xF6u, 0x87u, 0xACu, 0x00u, 0x00u, 0x00u, 0x03u, 0x0Fu, 0x85u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* +0x30 */ 0x4Du, 0x85u, 0xF6u, 0x74u, 0x0Eu,
                0x41u, 0xF6u, 0x86u, 0xACu, 0x00u, 0x00u, 0x00u, 0x03u, 0x0Fu, 0x85u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* +0x43 */ 0x48u, 0x8Du, 0x4Eu, 0x50u,
    /* +0x47 */ 0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* +0x4C */ 0x84u, 0xC0u, 0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u
};

static const uint8_t kVisNodesMask84[VISNODES_WINDOW_LEN] = {
    1,1,1,1, 1,0,0,0,0, 1,1,1,1,0,0,0,0,
    1,1,1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,0,0,0,0,
    1,1,1,1,1, 1,1,1,1,1,1,1,1,1,1,0,0,0,0,
    1,1,1,1, 1,0,0,0,0, 1,1,1,1,0,0,0,0
};

typedef struct UnityVisNodesDedupState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
    uint8_t orig_r15[VISNODES_R15_PATCH_LEN];
    uint8_t orig_call2[VISNODES_CALL2_PATCH_LEN];
    uint8_t patch_r15[VISNODES_R15_PATCH_LEN];
    uint8_t patch_call2[VISNODES_CALL2_PATCH_LEN];
} UnityVisNodesDedupState;

static UnityVisNodesDedupState g_visnodes_dedup = { 0 };

PERFOPT_API int32_t perfopt_unity_visnodes_dedup_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    if (scan_base == 0 || scan_size < VISNODES_PRE_OFF + VISNODES_WINDOW_LEN) return 0;
    const uintptr_t site = find_unique_masked(
        (const uint8_t*)scan_base, scan_size, kVisNodesPat84, kVisNodesMask84, VISNODES_WINDOW_LEN, VISNODES_PRE_OFF);
    if (site == 0) return 0;

    if (memcmp((const void*)(site - VISNODES_PRE_OFF), kVisNodesPreSig10, VISNODES_PRE_SIG_LEN) != 0) {
        return 0;
    }

    const uintptr_t tgt1 = resolve_rel32_target(site + VISNODES_CALL1_REL_OFF);
    const uintptr_t tgt2 = resolve_rel32_target(site + VISNODES_CALL2_REL_OFF);
    if (tgt1 == 0 || tgt1 != tgt2) return 0;
    if (tgt1 < scan_base || tgt1 + VISNODES_MATS_PROLOG_LEN > scan_base + scan_size) return 0;
    if (memcmp((const void*)tgt1, kVisNodesMatsProlog22, VISNODES_MATS_PROLOG_LEN) != 0) return 0;

    if (g_visnodes_dedup.installed) {
        if (g_visnodes_dedup.site == site) return 1;
        perfopt_unity_visnodes_dedup_uninstall();
    }

    memcpy(g_visnodes_dedup.orig_r15, (const void*)(site + VISNODES_R15_PATCH_OFF), VISNODES_R15_PATCH_LEN);
    memcpy(g_visnodes_dedup.orig_call2, (const void*)(site + VISNODES_CALL2_PATCH_OFF), VISNODES_CALL2_PATCH_LEN);

    memset(g_visnodes_dedup.patch_r15, PERFOPT_X64_NOP1, VISNODES_R15_PATCH_LEN);
    g_visnodes_dedup.patch_r15[0] = 0xEBu;
    g_visnodes_dedup.patch_r15[1] = (uint8_t)(VISNODES_R15_PATCH_LEN - 2u);

    memset(g_visnodes_dedup.patch_call2, PERFOPT_X64_NOP1, VISNODES_CALL2_PATCH_LEN);
    g_visnodes_dedup.patch_call2[0] = 0xEBu;
    g_visnodes_dedup.patch_call2[1] = (uint8_t)(VISNODES_CALL2_PATCH_LEN - 2u);

    g_visnodes_dedup.site = site;
    g_visnodes_dedup.installed = 1;
    g_visnodes_dedup.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_visnodes_dedup_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_visnodes_dedup.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_visnodes_dedup.enabled == want) return;
    const uintptr_t site = g_visnodes_dedup.site;
    if (want) {
        if (!perfopt_patch_bytes_rw(site + VISNODES_R15_PATCH_OFF, g_visnodes_dedup.patch_r15, VISNODES_R15_PATCH_LEN, NULL)) {
            return;
        }
        if (!perfopt_patch_bytes_rw(site + VISNODES_CALL2_PATCH_OFF, g_visnodes_dedup.patch_call2, VISNODES_CALL2_PATCH_LEN, NULL)) {
            perfopt_unpatch_bytes_rw(site + VISNODES_R15_PATCH_OFF, g_visnodes_dedup.orig_r15, VISNODES_R15_PATCH_LEN);
            return;
        }
    } else {
        perfopt_unpatch_bytes_rw(site + VISNODES_R15_PATCH_OFF, g_visnodes_dedup.orig_r15, VISNODES_R15_PATCH_LEN);
        perfopt_unpatch_bytes_rw(site + VISNODES_CALL2_PATCH_OFF, g_visnodes_dedup.orig_call2, VISNODES_CALL2_PATCH_LEN);
    }
    g_visnodes_dedup.enabled = want;
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_visnodes_dedup_is_installed(void) { return g_visnodes_dedup.installed; }
PERFOPT_API int32_t perfopt_unity_visnodes_dedup_is_patched(void) { return g_visnodes_dedup.installed && g_visnodes_dedup.enabled; }
PERFOPT_API uintptr_t perfopt_unity_visnodes_dedup_get_site(void) { return g_visnodes_dedup.installed ? g_visnodes_dedup.site : 0u; }

PERFOPT_API void perfopt_unity_visnodes_dedup_uninstall(void) {
#ifdef _WIN32
    if (!g_visnodes_dedup.installed) return;
    if (g_visnodes_dedup.enabled) {
        perfopt_unpatch_bytes_rw(g_visnodes_dedup.site + VISNODES_R15_PATCH_OFF, g_visnodes_dedup.orig_r15, VISNODES_R15_PATCH_LEN);
        perfopt_unpatch_bytes_rw(g_visnodes_dedup.site + VISNODES_CALL2_PATCH_OFF, g_visnodes_dedup.orig_call2, VISNODES_CALL2_PATCH_LEN);
    }
    g_visnodes_dedup.site = 0;
    g_visnodes_dedup.installed = 0;
    g_visnodes_dedup.enabled = 0;
#endif
}

/* ============================================================================
 * 28A: MeshRenderer::BuildVisibleNodes Two-Stage Lookahead Prefetch (+0x12DE0E1)
 * ============================================================================ */

#define VISNODES_PF_SITE_LEN      10u
#define VISNODES_PF_PRE_LEN        4u
#define VISNODES_PF_POST_LEN       5u
#define VISNODES_PF_DEDUP_DELTA 0x9Cu
#define VISNODES_PF_STUB_CAP     256u

static const uint8_t kVisNodesPfPre4[VISNODES_PF_PRE_LEN] = {
    0x4Du, 0x89u, 0x7Bu, 0xC0u /* mov qword [r11 - 0x40], r15 (unique vs BuildVisibleShadowNodes r13 loop) */
};

static const uint8_t kVisNodesPfSite10[VISNODES_PF_SITE_LEN] = {
    0x8Bu, 0x4Du, 0x10u,       /* mov ecx, dword [rbp + 0x10] */
    0x48u, 0x63u, 0xC1u,       /* movsxd rax, ecx */
    0x48u, 0x63u, 0x14u, 0x82u /* movsxd rdx, dword [rdx + rax*4] */
};

static const uint8_t kVisNodesPfPost5[VISNODES_PF_POST_LEN] = {
    0x4Du, 0x85u, 0xC0u, 0x74u, 0x0Eu /* test r8, r8; je +0x0E */
};

typedef struct UnityVisNodesPrefetchState {
    PerfOptStubHeader hdr;
    uintptr_t site;
    void* stub_page;
    uint32_t stub_bytes;
    int32_t installed;
    uint8_t orig[VISNODES_PF_SITE_LEN];
    uint8_t pad1[6];
} UnityVisNodesPrefetchState;

static UnityVisNodesPrefetchState g_visnodes_prefetch = { 0 };

PERFOPT_API int32_t perfopt_unity_visnodes_prefetch_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    if (scan_base == 0 || scan_size < VISNODES_PF_PRE_LEN + VISNODES_PF_SITE_LEN + VISNODES_PF_POST_LEN) return 0;

    uintptr_t site = 0;
    if (g_visnodes_dedup.installed && g_visnodes_dedup.site >= scan_base + VISNODES_PF_DEDUP_DELTA) {
        site = g_visnodes_dedup.site - VISNODES_PF_DEDUP_DELTA;
    } else {
        uint8_t sig19[VISNODES_PF_PRE_LEN + VISNODES_PF_SITE_LEN + VISNODES_PF_POST_LEN];
        memcpy(sig19, kVisNodesPfPre4, VISNODES_PF_PRE_LEN);
        memcpy(sig19 + VISNODES_PF_PRE_LEN, kVisNodesPfSite10, VISNODES_PF_SITE_LEN);
        memcpy(sig19 + VISNODES_PF_PRE_LEN + VISNODES_PF_SITE_LEN, kVisNodesPfPost5, VISNODES_PF_POST_LEN);
        const uintptr_t match = perfopt_find_unique_bytes((const uint8_t*)scan_base, scan_size, sig19, sizeof(sig19));
        if (match == 0) return 0;
        site = match + VISNODES_PF_PRE_LEN;
    }

    if (site < scan_base + VISNODES_PF_PRE_LEN || site + VISNODES_PF_SITE_LEN + VISNODES_PF_POST_LEN > scan_base + scan_size) {
        return 0;
    }

    if (g_visnodes_prefetch.installed) {
        if (g_visnodes_prefetch.site == site) return 1;
        perfopt_unity_visnodes_prefetch_uninstall();
    }

    if (memcmp((const void*)(site - VISNODES_PF_PRE_LEN), kVisNodesPfPre4, VISNODES_PF_PRE_LEN) != 0
        || memcmp((const void*)site, kVisNodesPfSite10, VISNODES_PF_SITE_LEN) != 0
        || memcmp((const void*)(site + VISNODES_PF_SITE_LEN), kVisNodesPfPost5, VISNODES_PF_POST_LEN) != 0)
    {
        return 0;
    }

    void* page = perfopt_alloc_near_executable_page(site + 5u);
    if (page == NULL) return 0;

    memset(&g_visnodes_prefetch.hdr, 0, sizeof(g_visnodes_prefetch.hdr));
    g_visnodes_prefetch.hdr.enabled = 0;
    g_visnodes_prefetch.hdr.orig_target = site + VISNODES_PF_SITE_LEN;

    const uint32_t stub_len = perfopt_stub_copy_and_bind(
        (uint8_t*)page,
        VISNODES_PF_STUB_CAP,
        perfopt_stub_unity_visnodes_prefetch_start,
        perfopt_stub_unity_visnodes_prefetch_end,
        (uint64_t)(uintptr_t)&g_visnodes_prefetch.hdr);
    if (stub_len == 0u || !perfopt_stub_finalize_rx(page, stub_len)) {
        perfopt_free_executable_page(page);
        return 0;
    }

    uint8_t orig_saved[VISNODES_PF_SITE_LEN];
    if (!perfopt_patch_jmp_prologue(site, page, VISNODES_PF_SITE_LEN, orig_saved)) {
        perfopt_free_executable_page(page);
        return 0;
    }

    memcpy(g_visnodes_prefetch.orig, orig_saved, VISNODES_PF_SITE_LEN);
    g_visnodes_prefetch.site = site;
    g_visnodes_prefetch.stub_page = page;
    g_visnodes_prefetch.stub_bytes = stub_len;
    g_visnodes_prefetch.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_visnodes_prefetch_set_enabled(int32_t enabled) {
    if (!g_visnodes_prefetch.installed) return;
    __atomic_store_n(&g_visnodes_prefetch.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_unity_visnodes_prefetch_is_installed(void) {
    return g_visnodes_prefetch.installed;
}

PERFOPT_API int32_t perfopt_unity_visnodes_prefetch_is_enabled(void) {
    return (g_visnodes_prefetch.installed && __atomic_load_n(&g_visnodes_prefetch.hdr.enabled, __ATOMIC_RELAXED) != 0) ? 1 : 0;
}

PERFOPT_API uintptr_t perfopt_unity_visnodes_prefetch_get_site(void) {
    return g_visnodes_prefetch.installed ? g_visnodes_prefetch.site : 0u;
}

PERFOPT_API void perfopt_unity_visnodes_prefetch_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_visnodes_prefetch.installed ? (uintptr_t)g_visnodes_prefetch.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_visnodes_prefetch.installed ? g_visnodes_prefetch.stub_bytes : 0u;
}

PERFOPT_API void perfopt_unity_visnodes_prefetch_uninstall(void) {
#ifdef _WIN32
    if (!g_visnodes_prefetch.installed) return;
    __atomic_store_n(&g_visnodes_prefetch.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_visnodes_prefetch.site, g_visnodes_prefetch.orig, VISNODES_PF_SITE_LEN);
    if (g_visnodes_prefetch.stub_page != NULL) {
        perfopt_free_executable_page(g_visnodes_prefetch.stub_page);
        g_visnodes_prefetch.stub_page = NULL;
    }
    g_visnodes_prefetch.site = 0;
    g_visnodes_prefetch.stub_bytes = 0;
    g_visnodes_prefetch.installed = 0;
#endif
}

/* ============================================================================
 * 24C: CheckEntityIdVersion Zero-Stack Leaf Rewrite (+0x17D1E0, 47B window)
 * ============================================================================ */

#define ENTITY_ID_WINDOW_LEN   47u
#define ENTITY_ID_TAIL_LEN     9u

static const uint8_t kEntityIdPat47[ENTITY_ID_WINDOW_LEN] = {
    0x48u, 0x8Bu, 0xC4u,
    0x57u,
    0x48u, 0x81u, 0xECu, 0xE0u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x83u, 0x39u, 0x00u,
    0x48u, 0x8Bu, 0xF9u,
    0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x89u, 0x58u, 0x08u,
    0x48u, 0x8Bu, 0x19u,
    0x48u, 0xC1u, 0xEBu, 0x20u,
    0x81u, 0xFBu, 0x05u, 0x51u, 0xE2u, 0x07u,
    0x0Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u
};

static const uint8_t kEntityIdMask47[ENTITY_ID_WINDOW_LEN] = {
    1,1,1, 1, 1,1,1,1,1,1,1, 1,1,1,1, 1,1,1,
    1,1,0,0,0,0,
    1,1,1,1, 1,1,1, 1,1,1,1, 1,1,1,1,1,1,
    1,1,0,0,0,0
};

static const uint8_t kEntityIdColdTail9[ENTITY_ID_TAIL_LEN] = {
    0xB9u, 0x02u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x89u, 0x70u, 0x10u
};

typedef struct UnityEntityIdCheckState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
    uint8_t orig[ENTITY_ID_WINDOW_LEN];
    uint8_t patched[ENTITY_ID_WINDOW_LEN];
} UnityEntityIdCheckState;

static UnityEntityIdCheckState g_entity_id_check = { 0 };

PERFOPT_API int32_t perfopt_unity_entity_id_check_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    if (scan_base == 0 || scan_size < ENTITY_ID_WINDOW_LEN + ENTITY_ID_TAIL_LEN) return 0;
    const size_t tmpl_len = (size_t)(perfopt_patch_unity_entity_id_check_end - perfopt_patch_unity_entity_id_check_start);
    if (tmpl_len == 0 || tmpl_len > ENTITY_ID_WINDOW_LEN) return 0;

    const uintptr_t site = find_unique_masked(
        (const uint8_t*)scan_base, scan_size - ENTITY_ID_TAIL_LEN, kEntityIdPat47, kEntityIdMask47, ENTITY_ID_WINDOW_LEN, 0u);
    if (site == 0) return 0;

    if (memcmp((const void*)(site + ENTITY_ID_WINDOW_LEN), kEntityIdColdTail9, ENTITY_ID_TAIL_LEN) != 0) {
        return 0;
    }

    if (g_entity_id_check.installed) {
        if (g_entity_id_check.site == site) return 1;
        perfopt_unity_entity_id_check_uninstall();
    }

    memcpy(g_entity_id_check.orig, (const void*)site, ENTITY_ID_WINDOW_LEN);
    memset(g_entity_id_check.patched, PERFOPT_X64_NOP1, ENTITY_ID_WINDOW_LEN);
    memcpy(g_entity_id_check.patched, perfopt_patch_unity_entity_id_check_start, tmpl_len);

    g_entity_id_check.site = site;
    g_entity_id_check.installed = 1;
    g_entity_id_check.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_entity_id_check_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_entity_id_check.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_entity_id_check.enabled == want) return;
    const uint8_t* bytes = want ? g_entity_id_check.patched : g_entity_id_check.orig;
    if (perfopt_patch_bytes_rw(g_entity_id_check.site, bytes, ENTITY_ID_WINDOW_LEN, NULL)) {
        g_entity_id_check.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_entity_id_check_is_installed(void) { return g_entity_id_check.installed; }
PERFOPT_API int32_t perfopt_unity_entity_id_check_is_patched(void) { return g_entity_id_check.installed && g_entity_id_check.enabled; }
PERFOPT_API uintptr_t perfopt_unity_entity_id_check_get_site(void) { return g_entity_id_check.installed ? g_entity_id_check.site : 0u; }

PERFOPT_API void perfopt_unity_entity_id_check_uninstall(void) {
#ifdef _WIN32
    if (!g_entity_id_check.installed) return;
    if (g_entity_id_check.enabled) {
        perfopt_unpatch_bytes_rw(g_entity_id_check.site, g_entity_id_check.orig, ENTITY_ID_WINDOW_LEN);
    }
    g_entity_id_check.site = 0;
    g_entity_id_check.installed = 0;
    g_entity_id_check.enabled = 0;
#endif
}

/* ============================================================================
 * 24D: Transform::IsDirty Zero-Stack Leaf Fast Path (+0x11710B0, 97B window)
 * ============================================================================ */

#define XDIRTY_WINDOW_LEN      97u
#define XDIRTY_SHIFT_REL_OFF   0x19u
#define XDIRTY_CALL1_REL_OFF   0x32u
#define XDIRTY_CALL2_REL_OFF   0x3Bu

static const uint8_t kTransformDirtyPat97[XDIRTY_WINDOW_LEN] = {
    0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u,
    0x48u, 0x89u, 0x74u, 0x24u, 0x10u,
    0x57u,
    0x48u, 0x83u, 0xECu, 0x20u,
    0x48u, 0x8Bu, 0xF1u,
    0xBFu, 0x01u, 0x00u, 0x00u, 0x00u,
    0x8Bu, 0x0Du, 0x00u, 0x00u, 0x00u, 0x00u,
    0x48u, 0xD3u, 0xE7u,
    0x48u, 0x8Bu, 0x5Eu, 0x60u,
    0x48u, 0x83u, 0x7Bu, 0x68u, 0x00u,
    0x74u, 0x14u,
    0x33u, 0xD2u,
    0x48u, 0x8Du, 0x4Bu, 0x68u,
    0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x8Du, 0x4Bu, 0x68u,
    0xE8u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x8Bu, 0x46u, 0x60u,
    0x8Bu, 0x56u, 0x68u,
    0x48u, 0x8Bu, 0x5Cu, 0x24u, 0x30u,
    0x48u, 0x8Bu, 0x74u, 0x24u, 0x38u,
    0x48u, 0x8Bu, 0x48u, 0x40u,
    0x48u, 0x85u, 0x3Cu, 0xD1u,
    0x0Fu, 0x95u, 0xC0u,
    0x48u, 0x83u, 0xC4u, 0x20u,
    0x5Fu,
    0xC3u
};

static const uint8_t kTransformDirtyMask97[XDIRTY_WINDOW_LEN] = {
    1,1,1,1,1, 1,1,1,1,1, 1, 1,1,1,1, 1,1,1, 1,1,1,1,1,
    1,1,0,0,0,0,
    1,1,1, 1,1,1,1, 1,1,1,1,1, 1,1, 1,1, 1,1,1,1,
    1,0,0,0,0,
    1,1,1,1,
    1,0,0,0,0,
    1,1,1,1, 1,1,1, 1,1,1,1,1, 1,1,1,1,1, 1,1,1,1, 1,1,1,1, 1,1,1, 1,1,1,1, 1, 1
};

typedef struct UnityTransformDirtyState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
    uint8_t orig[XDIRTY_WINDOW_LEN];
    uint8_t patched[XDIRTY_WINDOW_LEN];
} UnityTransformDirtyState;

static UnityTransformDirtyState g_transform_dirty = { 0 };

PERFOPT_API int32_t perfopt_unity_transform_dirty_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    if (scan_base == 0 || scan_size < XDIRTY_WINDOW_LEN) return 0;
    const size_t tmpl_len = (size_t)(perfopt_patch_unity_transform_dirty_end - perfopt_patch_unity_transform_dirty_start);
    if (tmpl_len == 0 || tmpl_len > XDIRTY_WINDOW_LEN) return 0;

    const uintptr_t site = find_unique_masked(
        (const uint8_t*)scan_base, scan_size, kTransformDirtyPat97, kTransformDirtyMask97, XDIRTY_WINDOW_LEN, 0u);
    if (site == 0) return 0;

    const uintptr_t shift_addr = resolve_rel32_target(site + XDIRTY_SHIFT_REL_OFF);
    const uintptr_t call1_tgt  = resolve_rel32_target(site + XDIRTY_CALL1_REL_OFF);
    const uintptr_t call2_tgt  = resolve_rel32_target(site + XDIRTY_CALL2_REL_OFF);
    if (shift_addr == 0 || call1_tgt == 0 || call2_tgt == 0) return 0;

    if (g_transform_dirty.installed) {
        if (g_transform_dirty.site == site) return 1;
        perfopt_unity_transform_dirty_uninstall();
    }

    uint8_t buf[XDIRTY_WINDOW_LEN];
    memset(buf, PERFOPT_X64_NOP1, sizeof(buf));
    memcpy(buf, perfopt_patch_unity_transform_dirty_start, tmpl_len);

    const uint32_t shift_disp_off = (uint32_t)(perfopt_patch_unity_transform_dirty_shift_rip - perfopt_patch_unity_transform_dirty_start) + 2u;
    const uint32_t call1_disp_off = (uint32_t)(perfopt_patch_unity_transform_dirty_call1 - perfopt_patch_unity_transform_dirty_start) + 1u;
    const uint32_t call2_disp_off = (uint32_t)(perfopt_patch_unity_transform_dirty_call2 - perfopt_patch_unity_transform_dirty_start) + 1u;

    int32_t rel_shift = 0, rel_c1 = 0, rel_c2 = 0;
    if (!encode_rel32(site + shift_disp_off, shift_addr, &rel_shift)
        || !encode_rel32(site + call1_disp_off, call1_tgt, &rel_c1)
        || !encode_rel32(site + call2_disp_off, call2_tgt, &rel_c2))
    {
        return 0;
    }

    memcpy(buf + shift_disp_off, &rel_shift, sizeof(rel_shift));
    memcpy(buf + call1_disp_off, &rel_c1, sizeof(rel_c1));
    memcpy(buf + call2_disp_off, &rel_c2, sizeof(rel_c2));

    memcpy(g_transform_dirty.orig, (const void*)site, XDIRTY_WINDOW_LEN);
    memcpy(g_transform_dirty.patched, buf, XDIRTY_WINDOW_LEN);
    g_transform_dirty.site = site;
    g_transform_dirty.installed = 1;
    g_transform_dirty.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_transform_dirty_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_transform_dirty.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_transform_dirty.enabled == want) return;
    const uint8_t* bytes = want ? g_transform_dirty.patched : g_transform_dirty.orig;
    if (perfopt_patch_bytes_rw(g_transform_dirty.site, bytes, XDIRTY_WINDOW_LEN, NULL)) {
        g_transform_dirty.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_transform_dirty_is_installed(void) { return g_transform_dirty.installed; }
PERFOPT_API int32_t perfopt_unity_transform_dirty_is_patched(void) { return g_transform_dirty.installed && g_transform_dirty.enabled; }
PERFOPT_API uintptr_t perfopt_unity_transform_dirty_get_site(void) { return g_transform_dirty.installed ? g_transform_dirty.site : 0u; }

PERFOPT_API void perfopt_unity_transform_dirty_uninstall(void) {
#ifdef _WIN32
    if (!g_transform_dirty.installed) return;
    if (g_transform_dirty.enabled) {
        perfopt_unpatch_bytes_rw(g_transform_dirty.site, g_transform_dirty.orig, XDIRTY_WINDOW_LEN);
    }
    g_transform_dirty.site = 0;
    g_transform_dirty.installed = 0;
    g_transform_dirty.enabled = 0;
#endif
}

/* ============================================================================
 * 24E: Playable::CreateFrameData Zero-Stack Pure-Leaf (+0x10CBE90, 251B window)
 * ============================================================================ */

#define PFD_WINDOW_LEN        251u
#define PFD_CALL1_REL_OFF     0xA5u
#define PFD_CALL2_REL_OFF     0xC6u
#define GET_PLAY_STATE_LEN    26u

static const uint8_t kPlayableCreateFdPat251[PFD_WINDOW_LEN] = {
    /* +0x00 */ 0x48u, 0x89u, 0x5Cu, 0x24u, 0x08u, 0x48u, 0x89u, 0x74u, 0x24u, 0x10u, 0x57u, 0x48u, 0x83u, 0xECu, 0x30u, 0x48u,
    /* +0x10 */ 0x8Bu, 0xBCu, 0x24u, 0x80u, 0x00u, 0x00u, 0x00u, 0x41u, 0x8Bu, 0xF1u, 0x0Fu, 0x29u, 0x74u, 0x24u, 0x20u, 0x48u,
    /* +0x20 */ 0x8Bu, 0xDAu, 0xF3u, 0x0Fu, 0x10u, 0x74u, 0x24u, 0x60u, 0x0Fu, 0x10u, 0x01u, 0x0Fu, 0x11u, 0x07u, 0x0Fu, 0x10u,
    /* +0x30 */ 0x49u, 0x10u, 0x0Fu, 0x11u, 0x4Fu, 0x10u, 0x0Fu, 0x10u, 0x41u, 0x20u, 0x0Fu, 0x11u, 0x47u, 0x20u, 0xF2u, 0x0Fu,
    /* +0x40 */ 0x10u, 0x49u, 0x30u, 0x0Fu, 0x28u, 0xC2u, 0xF3u, 0x0Fu, 0x59u, 0x44u, 0x24u, 0x68u, 0xF2u, 0x0Fu, 0x11u, 0x4Fu,
    /* +0x50 */ 0x30u, 0x48u, 0x89u, 0x57u, 0x08u, 0x48u, 0x8Bu, 0x41u, 0x08u, 0x48u, 0x89u, 0x47u, 0x10u, 0x8Bu, 0x44u, 0x24u,
    /* +0x60 */ 0x78u, 0x89u, 0x47u, 0x18u, 0x48u, 0x8Bu, 0x07u, 0xF3u, 0x0Fu, 0x11u, 0x57u, 0x30u, 0xF3u, 0x0Fu, 0x11u, 0x40u,
    /* +0x70 */ 0x28u, 0x48u, 0x8Bu, 0x07u, 0xF2u, 0x0Fu, 0x10u, 0x44u, 0x24u, 0x70u, 0xF3u, 0x0Fu, 0x11u, 0x50u, 0x2Cu, 0x48u,
    /* +0x80 */ 0x8Bu, 0x07u, 0xF2u, 0x0Fu, 0x11u, 0x40u, 0x30u, 0x48u, 0x8Bu, 0x07u, 0x44u, 0x89u, 0x48u, 0x3Cu, 0x48u, 0x8Bu,
    /* +0x90 */ 0x07u, 0xF3u, 0x0Fu, 0x11u, 0x70u, 0x38u, 0x45u, 0x85u, 0xC9u, 0x74u, 0x19u, 0x41u, 0x83u, 0xF9u, 0x01u, 0x75u,
    /* +0xA0 */ 0x2Bu, 0x48u, 0x8Bu, 0xCAu, 0xE8u, 0x00u, 0x00u, 0x00u, 0x00u, 0x85u, 0xC0u, 0x74u, 0x15u, 0xF2u, 0x0Fu, 0x10u,
    /* +0xB0 */ 0x4Bu, 0x58u, 0xEBu, 0x05u, 0xF2u, 0x0Fu, 0x10u, 0x4Au, 0x58u, 0x0Fu, 0x57u, 0xC0u, 0x66u, 0x0Fu, 0x2Fu, 0xC8u,
    /* +0xC0 */ 0x76u, 0x0Au, 0x48u, 0x8Bu, 0xCBu, 0xE8u, 0x00u, 0x00u, 0x00u, 0x00u, 0x8Bu, 0xF0u, 0x48u, 0x8Bu, 0x07u, 0x0Fu,
    /* +0xD0 */ 0x5Au, 0xC6u, 0x89u, 0x70u, 0x44u, 0x48u, 0x8Bu, 0x07u, 0x48u, 0x8Bu, 0x74u, 0x24u, 0x48u, 0x0Fu, 0x28u, 0x74u,
    /* +0xE0 */ 0x24u, 0x20u, 0xF2u, 0x0Fu, 0x59u, 0x43u, 0x78u, 0x48u, 0x8Bu, 0x5Cu, 0x24u, 0x40u, 0x66u, 0x0Fu, 0x5Au, 0xC8u,
    /* +0xF0 */ 0xF3u, 0x0Fu, 0x11u, 0x48u, 0x40u, 0x48u, 0x83u, 0xC4u, 0x30u, 0x5Fu, 0xC3u
};

static const uint8_t kGetPlayState26[GET_PLAY_STATE_LEN] = {
    0xF2u, 0x0Fu, 0x10u, 0x49u, 0x58u,
    0x0Fu, 0x57u, 0xC0u,
    0x66u, 0x0Fu, 0x2Fu, 0xC8u,
    0xB8u, 0x02u, 0x00u, 0x00u, 0x00u,
    0x77u, 0x06u,
    0x8Bu, 0x81u, 0x84u, 0x00u, 0x00u, 0x00u,
    0xC3u
};

typedef struct UnityPlayableCreateFdState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
    uint8_t orig[PFD_WINDOW_LEN];
    uint8_t patched[PFD_WINDOW_LEN];
} UnityPlayableCreateFdState;

static UnityPlayableCreateFdState g_playable_create_fd = { 0 };

PERFOPT_API int32_t perfopt_unity_playable_create_fd_install(uintptr_t scan_base, uint32_t scan_size) {
#ifndef _WIN32
    (void)scan_base; (void)scan_size;
    return 0;
#else
    if (scan_base == 0 || scan_size < PFD_WINDOW_LEN) return 0;
    const size_t tmpl_len = (size_t)(perfopt_patch_unity_playable_create_fd_end - perfopt_patch_unity_playable_create_fd_start);
    if (tmpl_len == 0 || tmpl_len > PFD_WINDOW_LEN) return 0;

    uint8_t mask[PFD_WINDOW_LEN];
    memset(mask, 1, sizeof(mask));
    memset(mask + PFD_CALL1_REL_OFF, 0, 4u);
    memset(mask + PFD_CALL2_REL_OFF, 0, 4u);

    const uintptr_t site = find_unique_masked(
        (const uint8_t*)scan_base, scan_size, kPlayableCreateFdPat251, mask, PFD_WINDOW_LEN, 0u);
    if (site == 0) return 0;

    const uintptr_t tgt1 = resolve_rel32_target(site + PFD_CALL1_REL_OFF);
    const uintptr_t tgt2 = resolve_rel32_target(site + PFD_CALL2_REL_OFF);
    if (tgt1 == 0 || tgt1 != tgt2) return 0;
    if (tgt1 < scan_base || tgt1 + GET_PLAY_STATE_LEN > scan_base + scan_size) return 0;
    if (memcmp((const void*)tgt1, kGetPlayState26, GET_PLAY_STATE_LEN) != 0) return 0;

    if (g_playable_create_fd.installed) {
        if (g_playable_create_fd.site == site) return 1;
        perfopt_unity_playable_create_fd_uninstall();
    }

    memcpy(g_playable_create_fd.orig, (const void*)site, PFD_WINDOW_LEN);
    memset(g_playable_create_fd.patched, PERFOPT_X64_NOP1, PFD_WINDOW_LEN);
    memcpy(g_playable_create_fd.patched, perfopt_patch_unity_playable_create_fd_start, tmpl_len);

    g_playable_create_fd.site = site;
    g_playable_create_fd.installed = 1;
    g_playable_create_fd.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_playable_create_fd_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_playable_create_fd.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_playable_create_fd.enabled == want) return;
    const uint8_t* bytes = want ? g_playable_create_fd.patched : g_playable_create_fd.orig;
    if (perfopt_patch_bytes_rw(g_playable_create_fd.site, bytes, PFD_WINDOW_LEN, NULL)) {
        g_playable_create_fd.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_unity_playable_create_fd_is_installed(void) { return g_playable_create_fd.installed; }
PERFOPT_API int32_t perfopt_unity_playable_create_fd_is_patched(void) { return g_playable_create_fd.installed && g_playable_create_fd.enabled; }
PERFOPT_API uintptr_t perfopt_unity_playable_create_fd_get_site(void) { return g_playable_create_fd.installed ? g_playable_create_fd.site : 0u; }

PERFOPT_API void perfopt_unity_playable_create_fd_uninstall(void) {
#ifdef _WIN32
    if (!g_playable_create_fd.installed) return;
    if (g_playable_create_fd.enabled) {
        perfopt_unpatch_bytes_rw(g_playable_create_fd.site, g_playable_create_fd.orig, PFD_WINDOW_LEN);
    }
    g_playable_create_fd.site = 0;
    g_playable_create_fd.installed = 0;
    g_playable_create_fd.enabled = 0;
#endif
}

/* ============================================================================
 * 25A: JobQueue::ProcessJobs Worker Spin Threshold (+0x14DCAA6, 32B anchor)
 *
 * Inside the worker-only spin loop (`cmp dword [rsp+0xb0], 0; je +0xc9`),
 * Unity hardcodes `cmp eax, 0x0A` (10 PAUSE iterations) before locking and
 * calling `WaitOnAddress` (`+0x14DCB36`, `0xE8`). Tuning the signed imm8
 * (`0x0A..0x7F`, default `20`) cuts unnecessary kernel sleep/wake churn
 * (`WakeByAddressSingle` + `ntkrnlmp!+0x349915`) during bursty frame jobs.
 * ============================================================================ */

#define JOB_SPIN_WINDOW_LEN       32u
#define JOB_SPIN_CMP_OFF          12u
#define JOB_SPIN_IMM_OFF          14u
#define JOB_SPIN_WAIT_CALL_OFF    0x90u
#define JOB_SPIN_WAIT_CALL_LEN    5u
#define JOB_SPIN_WAIT_CALL_OP     0xE8u
#define JOB_SPIN_ORIG_VAL         0x0Au
#define JOB_SPIN_MIN_VAL          10u
#define JOB_SPIN_MAX_VAL          127u
#define JOB_SPIN_DEFAULT_VAL      20u

static const uint8_t kJobSpinAnchor32[JOB_SPIN_WINDOW_LEN] = {
    /* +0x00 */ 0x8Bu, 0x4Cu, 0x24u, 0x34u, /* mov ecx, [rsp+0x34] */
    /* +0x04 */ 0x8Bu, 0xC1u,               /* mov eax, ecx */
    /* +0x06 */ 0xFFu, 0xC1u,               /* inc ecx */
    /* +0x08 */ 0x89u, 0x4Cu, 0x24u, 0x34u, /* mov [rsp+0x34], ecx */
    /* +0x0C */ 0x83u, 0xF8u, 0x0Au,        /* cmp eax, 0x0A */
    /* +0x0F */ 0x0Fu, 0x8Cu, 0x8Du, 0x00u, 0x00u, 0x00u, /* jl +0x8d (pause) */
    /* +0x15 */ 0x41u, 0x8Bu, 0x06u,        /* mov eax, [r14] */
    /* +0x18 */ 0xC7u, 0x44u, 0x24u, 0x34u, 0x00u, 0x00u, 0x00u, 0x00u /* mov dword [rsp+0x34], 0 */
};

typedef struct UnityJobSpinState {
    uintptr_t site;
    int32_t installed;
    int32_t enabled;
    uint32_t spin_count;
} UnityJobSpinState;

static UnityJobSpinState g_job_spin = {
    .spin_count = JOB_SPIN_DEFAULT_VAL
};

static uint32_t clamp_job_spin_count(uint32_t v) {
    if (v < JOB_SPIN_MIN_VAL) return JOB_SPIN_MIN_VAL;
    if (v > JOB_SPIN_MAX_VAL) return JOB_SPIN_MAX_VAL;
    return v;
}

PERFOPT_API int32_t perfopt_unity_job_spin_install(
    uintptr_t scan_base,
    uint32_t scan_size,
    uint32_t spin_count)
{
#ifndef _WIN32
    (void)scan_base; (void)scan_size; (void)spin_count;
    return 0;
#else
    if (scan_base == 0 || scan_size < JOB_SPIN_WAIT_CALL_OFF + JOB_SPIN_WAIT_CALL_LEN) {
        return 0;
    }

    uint8_t mask[JOB_SPIN_WINDOW_LEN];
    memset(mask, 1, sizeof(mask));
    const uintptr_t site = find_unique_masked(
        (const uint8_t*)scan_base, scan_size - (JOB_SPIN_WAIT_CALL_OFF + JOB_SPIN_WAIT_CALL_LEN - JOB_SPIN_WINDOW_LEN),
        kJobSpinAnchor32, mask, JOB_SPIN_WINDOW_LEN, 0u);
    if (site == 0) {
        return 0;
    }

    const uint8_t* call_ptr = (const uint8_t*)(site + JOB_SPIN_WAIT_CALL_OFF);
    if ((uintptr_t)call_ptr + JOB_SPIN_WAIT_CALL_LEN > scan_base + scan_size
        || call_ptr[0] != JOB_SPIN_WAIT_CALL_OP)
    {
        return 0;
    }

    if (g_job_spin.installed) {
        if (g_job_spin.site == site) {
            perfopt_unity_job_spin_set_count(spin_count);
            return 1;
        }
        perfopt_unity_job_spin_uninstall();
    }

    g_job_spin.site = site;
    g_job_spin.spin_count = clamp_job_spin_count(spin_count);
    g_job_spin.installed = 1;
    g_job_spin.enabled = 0;
    return 1;
#endif
}

PERFOPT_API void perfopt_unity_job_spin_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_job_spin.installed) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_job_spin.enabled == want) return;
    const uint8_t val = want ? (uint8_t)g_job_spin.spin_count : (uint8_t)JOB_SPIN_ORIG_VAL;
    if (perfopt_patch_bytes_atomic(g_job_spin.site + JOB_SPIN_IMM_OFF, &val, 1u, 1)) {
        g_job_spin.enabled = want;
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API void perfopt_unity_job_spin_set_count(uint32_t spin_count) {
    const uint32_t clamped = clamp_job_spin_count(spin_count);
    g_job_spin.spin_count = clamped;
#ifdef _WIN32
    if (g_job_spin.installed && g_job_spin.enabled) {
        const uint8_t val = (uint8_t)clamped;
        perfopt_patch_bytes_atomic(g_job_spin.site + JOB_SPIN_IMM_OFF, &val, 1u, 1);
    }
#endif
}

PERFOPT_API int32_t perfopt_unity_job_spin_is_installed(void) { return g_job_spin.installed; }
PERFOPT_API int32_t perfopt_unity_job_spin_is_patched(void) { return g_job_spin.installed && g_job_spin.enabled; }
PERFOPT_API uint32_t perfopt_unity_job_spin_get_count(void) {
    return g_job_spin.installed ? (g_job_spin.enabled ? g_job_spin.spin_count : JOB_SPIN_ORIG_VAL) : JOB_SPIN_ORIG_VAL;
}
PERFOPT_API uintptr_t perfopt_unity_job_spin_get_site(void) {
    return g_job_spin.installed ? (g_job_spin.site + JOB_SPIN_CMP_OFF) : 0u;
}

PERFOPT_API void perfopt_unity_job_spin_uninstall(void) {
#ifdef _WIN32
    if (!g_job_spin.installed) return;
    if (g_job_spin.enabled) {
        const uint8_t orig = (uint8_t)JOB_SPIN_ORIG_VAL;
        perfopt_patch_bytes_atomic(g_job_spin.site + JOB_SPIN_IMM_OFF, &orig, 1u, 1);
    }
    g_job_spin.site = 0;
    g_job_spin.installed = 0;
    g_job_spin.enabled = 0;
#endif
}

PERFOPT_API void perfopt_auto_calibrate_topology(
    uint32_t max_l3_mb,
    int32_t active_workers,
    int32_t logical_cores,
    int32_t* out_enable_prefetch,
    int32_t* out_job_spin_count)
{
    if (out_enable_prefetch != NULL) {
        *out_enable_prefetch = (max_l3_mb >= 64u) ? 0 : 1;
    }
    if (out_job_spin_count != NULL) {
        *out_job_spin_count = (logical_cores > 0 && active_workers > logical_cores) ? 10 : 20;
    }
}
