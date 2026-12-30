#define PERFOPT_BUILD_DLL
#include "perfopt_patch_util.h"
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Wave 6 (Item D): Single Call-Site Armor-Blocked Debug.Log Bypass
 *
 * Target: `EFT.InventoryLogic.ArmorComponent.SetPenetrationStatus(Shot)`
 *         (`BaseRVA 0x105E6A0`, Shared=1).
 * Patches ONLY the single 5B `E8` call to `UnityEngine.Debug.Log(object)`
 * (`+0x2E1`, RVA `0x105E981`) after verifying:
 *   1. Unique `E8` targeting `expected_debug_log_addr` in `[+0x200..+0x340]`;
 *   2. Exact 9B preceding sequence: `48 8B 0D <disp32> 33 D2`
 *      (`mov rcx, [rip + disp32]; xor edx, edx`);
 *   3. Literal slot `[rip + disp32]` holds either raw metadata token
 *      `0xA0001C9DULL` (v107 string literal ">>> Shot blocked by armor piece")
 *      OR an initialized `Il2CppString*` (len=31, prefix ">>> Shot blocked").
 *
 * All other Unity Debug.Log, warnings, errors, and mod logs are untouched.
 * ============================================================================ */

#define ARMOR_LOG_LITERAL_TOKEN   0xA0001C9DULL
#define ARMOR_LOG_EXPECTED_LEN    31

typedef struct ArmorLogHookState {
    int32_t installed;
    int32_t enabled;
    uintptr_t patch_site;
    uintptr_t target_base;
    uint8_t orig5[5];
    uint8_t pad0[3];
} ArmorLogHookState;

static ArmorLogHookState g_armor_log = { 0 };

static int verify_literal_slot(uintptr_t mov_rcx_site) {
    int32_t disp32 = 0;
    memcpy(&disp32, (const void*)(mov_rcx_site + 3u), sizeof(int32_t));
    const uintptr_t slot_addr = (uintptr_t)((intptr_t)(mov_rcx_site + 7u) + (intptr_t)disp32);
    const uint64_t val = *(const uint64_t*)slot_addr;
    if (val == ARMOR_LOG_LITERAL_TOKEN) {
        return 1;
    }
    if (val >= 0x10000ULL && (val & 7ULL) == 0ULL) {
        const uint8_t* str_obj = (const uint8_t*)(uintptr_t)val;
        const int32_t len = *(const int32_t*)(str_obj + 0x10u);
        if (len == ARMOR_LOG_EXPECTED_LEN) {
            static const uint16_t kPrefix[16] = {
                '>', '>', '>', ' ', 'S', 'h', 'o', 't',
                ' ', 'b', 'l', 'o', 'c', 'k', 'e', 'd'
            };
            if (memcmp(str_obj + 0x14u, kPrefix, sizeof(kPrefix)) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

PERFOPT_API void perfopt_armor_log_hook_uninstall(void);

PERFOPT_API int32_t perfopt_armor_log_hook_install(
    uintptr_t set_penetration_base,
    uintptr_t expected_debug_log_addr)
{
#ifndef _WIN32
    (void)set_penetration_base; (void)expected_debug_log_addr;
    return 0;
#else
    if (set_penetration_base == 0u || expected_debug_log_addr == 0u) {
        return 0;
    }
    if (g_armor_log.installed) {
        if (g_armor_log.target_base == set_penetration_base) {
            return 1;
        }
        perfopt_armor_log_hook_uninstall();
    }

    const uintptr_t site = perfopt_find_unique_e8_call(
        set_penetration_base, 0x200u, 0x340u, expected_debug_log_addr);
    if (site == 0u) {
        return 0;
    }

    const uint8_t* pre = (const uint8_t*)(site - 9u);
    if (pre[0] != 0x48u || pre[1] != 0x8Bu || pre[2] != 0x0Du || pre[7] != 0x33u || pre[8] != 0xD2u) {
        return 0;
    }
    if (!verify_literal_slot(site - 9u)) {
        return 0;
    }

    memcpy(g_armor_log.orig5, (const void*)site, 5u);
    g_armor_log.target_base = set_penetration_base;
    g_armor_log.patch_site = site;
    g_armor_log.enabled = 0;
    g_armor_log.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_armor_log_hook_set_enabled(int32_t enabled) {
#ifdef _WIN32
    if (!g_armor_log.installed || g_armor_log.patch_site == 0u) return;
    const int32_t want = enabled ? 1 : 0;
    if (g_armor_log.enabled == want) return;
    const uint8_t* bytes = want ? kPerfOptX64Nop5 : g_armor_log.orig5;
    if (perfopt_patch_bytes_atomic(g_armor_log.patch_site, bytes, 5u, 0)) {
        __atomic_store_n(&g_armor_log.enabled, want, __ATOMIC_RELEASE);
    }
#else
    (void)enabled;
#endif
}

PERFOPT_API int32_t perfopt_armor_log_hook_is_installed(void) {
    return g_armor_log.installed;
}

PERFOPT_API int32_t perfopt_armor_log_hook_is_enabled(void) {
    return __atomic_load_n(&g_armor_log.enabled, __ATOMIC_ACQUIRE);
}

PERFOPT_API uintptr_t perfopt_armor_log_hook_get_site(void) {
    return g_armor_log.patch_site;
}

PERFOPT_API void perfopt_armor_log_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_armor_log.installed) return;
    perfopt_armor_log_hook_set_enabled(0);
    g_armor_log.installed = 0;
    g_armor_log.patch_site = 0u;
    g_armor_log.target_base = 0u;
#endif
}
