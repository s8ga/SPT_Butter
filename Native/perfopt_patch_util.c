#define PERFOPT_BUILD_DLL
#include "perfopt_patch_util.h"
#include "perfopt_internal.h"
#include <string.h>
#ifdef _WIN32
#include <windows.h>

/* Scans +-0x70000000 around anchor at allocation granularity so emitted stubs stay within rel32 reach. */
void* perfopt_alloc_near_executable_page(uintptr_t anchor) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = (si.dwAllocationGranularity > 0) ? (uintptr_t)si.dwAllocationGranularity : (uintptr_t)0x10000u;
    const uintptr_t min_addr = (uintptr_t)si.lpMinimumApplicationAddress;
    const uintptr_t max_addr = (uintptr_t)si.lpMaximumApplicationAddress;
    const uintptr_t aligned_base = anchor & ~(gran - 1u);
    const uintptr_t max_span = (uintptr_t)0x70000000ULL;

    for (uintptr_t delta = gran; delta <= max_span; delta += gran) {
        for (int dir = 0; dir < 2; ++dir) {
            uintptr_t cand = 0;
            if (dir == 0) {
                if (aligned_base <= min_addr + delta) continue;
                cand = aligned_base - delta;
            } else {
                if (aligned_base + delta + 4096u >= max_addr) continue;
                cand = aligned_base + delta;
            }

            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((LPCVOID)cand, &mbi, sizeof(mbi)) == 0) {
                continue;
            }
            if (mbi.State != MEM_FREE || mbi.RegionSize < 4096u) {
                continue;
            }

            void* page = VirtualAlloc((LPVOID)cand, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (page != NULL) {
                const intptr_t diff = (intptr_t)(uintptr_t)page - (intptr_t)anchor;
                if (diff >= (intptr_t)INT32_MIN + 4096 && diff <= (intptr_t)INT32_MAX - 4096) {
                    return page;
                }
                VirtualFree(page, 0, MEM_RELEASE);
            }
        }
    }
    return NULL;
}

/* Scans up to max_scan prologue bytes for the callee-saved register holding rcx (`this`). */
int perfopt_detect_this_reg_from_prologue(const uint8_t* fn_base, uint32_t max_scan) {
    if (fn_base == NULL || max_scan < 3u) {
        return -1;
    }
    for (uint32_t i = 0; i + 2u < max_scan; ++i) {
        const uint8_t rex = fn_base[i];
        const uint8_t op = fn_base[i + 1u];
        const uint8_t modrm = fn_base[i + 2u];
        if ((modrm >> 6) != 3u) {
            continue;
        }
        int reg = -1;
        if (op == 0x8Bu && (rex == 0x48u || rex == 0x4Cu) && (modrm & 0x7u) == 1u) {
            reg = ((rex == 0x4Cu) ? 8 : 0) | (int)((modrm >> 3) & 7u);
        } else if (op == 0x89u && (rex == 0x48u || rex == 0x49u) && ((modrm >> 3) & 7u) == 1u) {
            reg = ((rex == 0x49u) ? 8 : 0) | (int)(modrm & 7u);
        }
        if (reg == 3 || reg == 5 || reg == 6 || reg == 7
            || reg == 12 || reg == 13 || reg == 14 || reg == 15) {
            return reg;
        }
    }
    return -1;
}

PERFOPT_API int perfopt_patch_bytes_rw(uintptr_t site, const uint8_t* bytes, uint32_t len, uint8_t* saved_orig) {
    if (site == 0 || bytes == NULL || len == 0) {
        return 0;
    }
    if (saved_orig != NULL) {
        memcpy(saved_orig, (const void*)site, len);
    }
    DWORD old_prot = 0;
    if (!VirtualProtect((LPVOID)site, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        return 0;
    }
    memcpy((void*)site, bytes, len);
    DWORD dummy = 0;
    VirtualProtect((LPVOID)site, len, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), (LPCVOID)site, len);
    return 1;
}

PERFOPT_API void perfopt_unpatch_bytes_rw(uintptr_t site, const uint8_t* orig, uint32_t len) {
    if (site == 0 || orig == NULL || len == 0) {
        return;
    }
    DWORD old_prot = 0;
    if (VirtualProtect((LPVOID)site, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        memcpy((void*)site, orig, len);
        DWORD dummy = 0;
        VirtualProtect((LPVOID)site, len, old_prot, &dummy);
        FlushInstructionCache(GetCurrentProcess(), (LPCVOID)site, len);
    }
}

/* Uses an 8B CAS within an aligned qword, 16B cmpxchg16b within an aligned oword, or RW fallback if !require_atomic. */
PERFOPT_API int perfopt_patch_bytes_atomic(uintptr_t site, const uint8_t* bytes, uint32_t len, int require_atomic) {
    if (site == 0 || bytes == NULL || len == 0 || len > 8u) {
        return 0;
    }

    const uint32_t off8 = (uint32_t)(site & 7u);
    const uint32_t off16 = (uint32_t)(site & 15u);
    if (off8 + len <= 8u) {
        uintptr_t base8 = site & ~(uintptr_t)7u;
        DWORD old_prot = 0;
        if (!VirtualProtect((LPVOID)base8, 8u, PAGE_EXECUTE_READWRITE, &old_prot)) {
            return 0;
        }
        volatile uint64_t* p8 = (volatile uint64_t*)base8;
        for (;;) {
            uint64_t expected = __atomic_load_n(p8, __ATOMIC_RELAXED);
            uint64_t desired = expected;
            memcpy((uint8_t*)&desired + off8, bytes, len);
            if (__atomic_compare_exchange_n(p8, &expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {
                break;
            }
        }
        DWORD dummy = 0;
        VirtualProtect((LPVOID)base8, 8u, old_prot, &dummy);
        FlushInstructionCache(GetCurrentProcess(), (LPCVOID)site, len);
        return 1;
    }

    if (off16 + len <= 16u) {
        uintptr_t base16 = site & ~(uintptr_t)15u;
        DWORD old_prot = 0;
        if (!VirtualProtect((LPVOID)base16, 16u, PAGE_EXECUTE_READWRITE, &old_prot)) {
            return 0;
        }
        volatile unsigned __int128* p16 = (volatile unsigned __int128*)base16;
        for (;;) {
            unsigned __int128 expected = *p16;
            unsigned __int128 desired = expected;
            memcpy((uint8_t*)&desired + off16, bytes, len);
            unsigned __int128 prev = __sync_val_compare_and_swap(p16, expected, desired);
            if (prev == expected) {
                break;
            }
        }
        DWORD dummy = 0;
        VirtualProtect((LPVOID)base16, 16u, old_prot, &dummy);
        FlushInstructionCache(GetCurrentProcess(), (LPCVOID)base16, 16u);
        return 1;
    }

    if (!require_atomic) {
        return perfopt_patch_bytes_rw(site, bytes, len, NULL);
    }

    return 0;
}

PERFOPT_API int perfopt_patch_e8_call(uintptr_t site, void* stub_target, uint8_t* saved_orig5) {
    if (site == 0 || stub_target == NULL) {
        return 0;
    }
    const uintptr_t next_ip = site + 5u;
    const intptr_t new_rel = (intptr_t)(uintptr_t)stub_target - (intptr_t)next_ip;
    if (new_rel < (intptr_t)INT32_MIN || new_rel > (intptr_t)INT32_MAX) {
        return 0;
    }
    const int32_t rel32 = (int32_t)new_rel;
    uint8_t patch[5];
    patch[0] = 0xE8u;
    memcpy(patch + 1u, &rel32, sizeof(int32_t));
    return perfopt_patch_bytes_rw(site, patch, 5u, saved_orig5);
}

PERFOPT_API void perfopt_unpatch_e8_call(uintptr_t site, const uint8_t* orig5) {
    perfopt_unpatch_bytes_rw(site, orig5, 5u);
}

PERFOPT_API uintptr_t perfopt_find_unique_e8_call(
    uintptr_t fn_base,
    uint32_t scan_start,
    uint32_t scan_end,
    uintptr_t expected_target)
{
    if (fn_base == 0 || scan_end < scan_start || expected_target == 0) {
        return 0;
    }
    uintptr_t matched = 0;
    int count = 0;
    for (uint32_t off = scan_start; off <= scan_end; ++off) {
        const uint8_t* p = (const uint8_t*)(fn_base + (uintptr_t)off);
        if (p[0] != 0xE8u) {
            continue;
        }
        int32_t rel = 0;
        memcpy(&rel, p + 1u, sizeof(int32_t));
        const uintptr_t next_ip = (uintptr_t)(p + 5u);
        const uintptr_t target = (uintptr_t)((intptr_t)next_ip + (intptr_t)rel);
        if (target == expected_target) {
            matched = (uintptr_t)p;
            ++count;
        }
    }
    return (count == 1) ? matched : 0u;
}

PERFOPT_API uintptr_t perfopt_find_unique_bytes(
    const uint8_t* base,
    uint32_t size,
    const uint8_t* pat,
    uint32_t pat_len)
{
    if (base == NULL || pat == NULL || pat_len == 0 || size < pat_len) {
        return 0;
    }
    uintptr_t found = 0;
    uint32_t hits = 0;
    const uint32_t limit = size - pat_len;
    const uint8_t first = pat[0];
    for (uint32_t i = 0; i <= limit; ++i) {
        if (base[i] == first && memcmp(base + i, pat, pat_len) == 0) {
            found = (uintptr_t)(base + i);
            ++hits;
            if (hits > 1u) {
                return 0;
            }
        }
    }
    return (hits == 1u) ? found : 0u;
}

int32_t perfopt_get_module_text_section(const wchar_t* module_name, uintptr_t* out_base, uint32_t* out_size) {
    if (out_base != NULL) *out_base = 0;
    if (out_size != NULL) *out_size = 0;
    if (module_name == NULL) {
        return 0;
    }
    HMODULE hMod = GetModuleHandleW(module_name);
    if (hMod == NULL) {
        return 0;
    }
    const uint8_t* img = (const uint8_t*)hMod;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)img;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) {
        return 0;
    }
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(img + (uintptr_t)dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.NumberOfSections == 0) {
        return 0;
    }
    const IMAGE_SECTION_HEADER* sec = (const IMAGE_SECTION_HEADER*)(
        (const uint8_t*)&nt->OptionalHeader + nt->FileHeader.SizeOfOptionalHeader);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (memcmp(sec[i].Name, ".text\0\0\0", 8u) == 0) {
            if (sec[i].Misc.VirtualSize == 0) {
                return 0;
            }
            if (out_base != NULL) *out_base = (uintptr_t)(img + sec[i].VirtualAddress);
            if (out_size != NULL) *out_size = (uint32_t)sec[i].Misc.VirtualSize;
            return 1;
        }
    }
    return 0;
}

/* Copies a read-only .S stub template and replaces the single PERFOPT_STUB_SENTINEL_STATE imm64 with state_addr. */
uint32_t perfopt_stub_copy_and_bind(
    uint8_t* dst,
    uint32_t dst_cap,
    const uint8_t* tmpl_start,
    const uint8_t* tmpl_end,
    uint64_t state_addr)
{
    if (dst == NULL || tmpl_start == NULL || tmpl_end == NULL || tmpl_end <= tmpl_start) {
        return 0;
    }
    const uintptr_t span = (uintptr_t)(tmpl_end - tmpl_start);
    if (span > (uintptr_t)dst_cap || span < sizeof(uint64_t)) {
        return 0;
    }
    const uint32_t len = (uint32_t)span;
    memcpy(dst, tmpl_start, len);

    const uint64_t sentinel = PERFOPT_STUB_SENTINEL_STATE;
    uint32_t hit_off = 0;
    uint32_t hits = 0;
    for (uint32_t i = 0; i + 8u <= len; ++i) {
        if (memcmp(dst + i, &sentinel, sizeof(uint64_t)) == 0) {
            hit_off = i;
            ++hits;
        }
    }
    if (hits != 1u) {
        return 0;
    }
    memcpy(dst + hit_off, &state_addr, sizeof(uint64_t));
    return len;
}

uint32_t perfopt_stub_copy_and_bind2(
    uint8_t* dst,
    uint32_t dst_cap,
    const uint8_t* tmpl_start,
    const uint8_t* tmpl_end,
    uint64_t state_addr,
    uint64_t target_addr)
{
    const uint32_t len = perfopt_stub_copy_and_bind(dst, dst_cap, tmpl_start, tmpl_end, state_addr);
    if (len == 0u) {
        return 0u;
    }
    const uint64_t sentinel2 = PERFOPT_STUB_SENTINEL_TARGET;
    uint32_t hit_off = 0u;
    uint32_t hits = 0u;
    for (uint32_t i = 0u; i + 8u <= len; ++i) {
        if (memcmp(dst + i, &sentinel2, sizeof(uint64_t)) == 0) {
            hit_off = i;
            ++hits;
        }
    }
    if (hits != 1u) {
        return 0u;
    }
    memcpy(dst + hit_off, &target_addr, sizeof(uint64_t));
    return len;
}

int perfopt_stub_patch_this_reg(uint8_t* dst, uint32_t dst_len, uint32_t nop4_off, int this_reg) {
    if (dst == NULL || nop4_off + 4u > dst_len) {
        return 0;
    }
    static const int kRegIds[8] = { 3, 5, 6, 7, 12, 13, 14, 15 };
    int idx = -1;
    for (int k = 0; k < 8; ++k) {
        if (kRegIds[k] == this_reg) {
            idx = k;
            break;
        }
    }
    if (idx < 0) {
        return 0;
    }
    const uintptr_t tbl_len = (uintptr_t)(perfopt_mov_r10_from_reg_end - perfopt_mov_r10_from_reg_start);
    if (tbl_len != 32u) {
        return 0;
    }
    memcpy(dst + nop4_off, perfopt_mov_r10_from_reg_start + ((uint32_t)idx * 4u), 4u);
    return 1;
}

/* Copies saved_prologue bytes and appends FF 25 00000000 <abs64> to resume execution at resume_addr. */
uint32_t perfopt_stub_emit_orig_trampoline(
    uint8_t* dst,
    uint32_t dst_cap,
    const uint8_t* saved_prologue,
    uint32_t pro_len,
    uintptr_t resume_addr)
{
    if (dst == NULL || saved_prologue == NULL || pro_len == 0 || pro_len + 14u > dst_cap) {
        return 0;
    }
    memcpy(dst, saved_prologue, pro_len);
    dst[pro_len + 0u] = 0xFFu;
    dst[pro_len + 1u] = 0x25u;
    dst[pro_len + 2u] = 0x00u;
    dst[pro_len + 3u] = 0x00u;
    dst[pro_len + 4u] = 0x00u;
    dst[pro_len + 5u] = 0x00u;
    const uint64_t dst64 = (uint64_t)resume_addr;
    memcpy(dst + pro_len + 6u, &dst64, sizeof(uint64_t));
    return pro_len + 14u;
}

/* ============================================================================
 * Win64 Dynamic Stub `.pdata` Unwind Registration (kernel32.dll via GetProcAddress)
 *
 * Keeps PE import table strictly limited to KERNEL32.dll + msvcrt.dll while
 * allowing ETW / RtlVirtualUnwind / CaptureStackBackTrace to unwind cleanly
 * through non-leaf function-entry stubs copied into 4KB RX pages.
 *
 * Mid-function E9 stubs (`perfopt_stub_unity_renderer_dirty_scan`,
 * `perfopt_stub_unity_anim_collect_gate`) MUST NOT register standalone `.pdata`
 * because `rsp` sits inside UnityPlayer.dll's already-allocated frame.
 * ============================================================================ */
#define PERFOPT_UNWIND_AREA_OFF      0xF00u
#define PERFOPT_UNWIND_MAX_PER_PAGE  4u
#define PERFOPT_MAX_UNWIND_PAGES     64u

typedef BOOLEAN (WINAPI *RtlAddFunctionTableFn)(PRUNTIME_FUNCTION, DWORD, DWORD64);
typedef BOOLEAN (WINAPI *RtlDeleteFunctionTableFn)(PRUNTIME_FUNCTION);

typedef struct PerfOptUnwindInfo {
    uint8_t VersionAndFlags; /* Version=1, Flags=0 -> 0x01 */
    uint8_t SizeOfProlog;    /* 4 (sub rsp, imm8) */
    uint8_t CountOfCodes;    /* 1 */
    uint8_t FrameRegister;   /* 0 */
    uint8_t CodeOffset;      /* 4 */
    uint8_t OpAndInfo;       /* UWOP_ALLOC_SMALL (2) | (op_info << 4) */
    uint16_t Pad;            /* align to 4B / 8B */
} PerfOptUnwindInfo;

typedef struct PerfOptPageUnwindSlot {
    void* page;
    uint32_t count;
    uint32_t registered;
    RUNTIME_FUNCTION* rf_ptr;
} PerfOptPageUnwindSlot;

static volatile LONG g_unwind_lock = 0;
static PerfOptPageUnwindSlot g_unwind_pages[PERFOPT_MAX_UNWIND_PAGES];
static RtlAddFunctionTableFn g_pRtlAddFunctionTable = NULL;
static RtlDeleteFunctionTableFn g_pRtlDeleteFunctionTable = NULL;
static int g_unwind_apis_resolved = 0;

static void unwind_lock_acquire(void) {
    while (InterlockedCompareExchange(&g_unwind_lock, 1, 0) != 0) {
        YieldProcessor();
    }
}

static void unwind_lock_release(void) {
    InterlockedExchange(&g_unwind_lock, 0);
}

static void resolve_unwind_apis_locked(void) {
    if (g_unwind_apis_resolved) return;
    HMODULE hK32 = GetModuleHandleW(L"kernel32.dll");
    if (hK32 != NULL) {
        void* pAdd = (void*)GetProcAddress(hK32, "RtlAddFunctionTable");
        void* pDel = (void*)GetProcAddress(hK32, "RtlDeleteFunctionTable");
        memcpy(&g_pRtlAddFunctionTable, &pAdd, sizeof(pAdd));
        memcpy(&g_pRtlDeleteFunctionTable, &pDel, sizeof(pDel));
    }
    g_unwind_apis_resolved = 1;
}

int perfopt_stub_register_unwind(
    void* page,
    uint32_t stub_off,
    uint32_t sub_rsp_off,
    uint32_t after_add_rsp_off,
    uint32_t stack_alloc_bytes)
{
    if (page == NULL
        || after_add_rsp_off <= sub_rsp_off + 4u
        || stack_alloc_bytes < 8u
        || stack_alloc_bytes > 128u
        || (stack_alloc_bytes & 7u) != 0u)
    {
        return 0;
    }

    const uint32_t begin_rva = stub_off + sub_rsp_off;
    const uint32_t end_rva = stub_off + after_add_rsp_off;
    if (end_rva > PERFOPT_UNWIND_AREA_OFF) {
        return 0;
    }

    int ok = 0;
    unwind_lock_acquire();
    int idx = -1;
    int empty = -1;
    for (int i = 0; i < (int)PERFOPT_MAX_UNWIND_PAGES; ++i) {
        if (g_unwind_pages[i].page == page) {
            idx = i;
            break;
        }
        if (empty < 0 && g_unwind_pages[i].page == NULL) {
            empty = i;
        }
    }
    if (idx < 0 && empty >= 0) {
        idx = empty;
        g_unwind_pages[idx].page = page;
        g_unwind_pages[idx].count = 0u;
        g_unwind_pages[idx].registered = 0u;
        g_unwind_pages[idx].rf_ptr = (RUNTIME_FUNCTION*)((uint8_t*)page + PERFOPT_UNWIND_AREA_OFF);
        memset((uint8_t*)page + PERFOPT_UNWIND_AREA_OFF, 0, 4096u - PERFOPT_UNWIND_AREA_OFF);
    }

    if (idx >= 0 && g_unwind_pages[idx].count < PERFOPT_UNWIND_MAX_PER_PAGE && g_unwind_pages[idx].registered == 0u) {
        const uint32_t slot = g_unwind_pages[idx].count;
        const uint32_t ui_rva = PERFOPT_UNWIND_AREA_OFF + 0x80u + (slot * 8u);
        PerfOptUnwindInfo* ui = (PerfOptUnwindInfo*)((uint8_t*)page + ui_rva);
        ui->VersionAndFlags = 0x01u;
        ui->SizeOfProlog = 4u;
        ui->CountOfCodes = 1u;
        ui->FrameRegister = 0u;
        ui->CodeOffset = 4u;
        ui->OpAndInfo = (uint8_t)(2u | (((stack_alloc_bytes - 8u) / 8u) << 4));
        ui->Pad = 0u;

        RUNTIME_FUNCTION* rf = &g_unwind_pages[idx].rf_ptr[slot];
        rf->BeginAddress = (DWORD)begin_rva;
        rf->EndAddress = (DWORD)end_rva;
        rf->UnwindData = (DWORD)ui_rva;
        g_unwind_pages[idx].count = slot + 1u;
        ok = 1;
    }
    unwind_lock_release();
    return ok;
}

int perfopt_stub_finalize_rx(void* page, uint32_t bytes) {
    if (page == NULL || bytes == 0 || bytes > 4096u) {
        return 0;
    }
    DWORD old_prot = 0;
    if (!VirtualProtect(page, 4096u, PAGE_EXECUTE_READ, &old_prot)) {
        return 0;
    }
    FlushInstructionCache(GetCurrentProcess(), page, bytes);

    unwind_lock_acquire();
    for (int i = 0; i < (int)PERFOPT_MAX_UNWIND_PAGES; ++i) {
        if (g_unwind_pages[i].page == page && g_unwind_pages[i].count > 0u && g_unwind_pages[i].registered == 0u) {
            resolve_unwind_apis_locked();
            if (g_pRtlAddFunctionTable != NULL) {
                if (g_pRtlAddFunctionTable(g_unwind_pages[i].rf_ptr, (DWORD)g_unwind_pages[i].count, (DWORD64)(uintptr_t)page)) {
                    g_unwind_pages[i].registered = 1u;
                }
            }
            break;
        }
    }
    unwind_lock_release();
    return 1;
}

void perfopt_free_executable_page(void* page) {
    if (page == NULL) {
        return;
    }
    unwind_lock_acquire();
    for (int i = 0; i < (int)PERFOPT_MAX_UNWIND_PAGES; ++i) {
        if (g_unwind_pages[i].page == page) {
            if (g_unwind_pages[i].registered != 0u && g_pRtlDeleteFunctionTable != NULL) {
                g_pRtlDeleteFunctionTable(g_unwind_pages[i].rf_ptr);
            }
            g_unwind_pages[i].page = NULL;
            g_unwind_pages[i].count = 0u;
            g_unwind_pages[i].registered = 0u;
            g_unwind_pages[i].rf_ptr = NULL;
            break;
        }
    }
    unwind_lock_release();
    VirtualFree(page, 0, MEM_RELEASE);
}

int perfopt_stub_make_rw(void* page) {
    if (page == NULL) {
        return 0;
    }
    DWORD old_prot = 0;
    return VirtualProtect(page, 4096u, PAGE_EXECUTE_READWRITE, &old_prot) ? 1 : 0;
}

/* Writes E9 rel32 at site and NOP-pads the remainder of the overwritten pro_len prologue. */
int perfopt_patch_jmp_prologue(uintptr_t site, void* stub_target, uint32_t pro_len, uint8_t* saved_orig) {
    if (site == 0 || stub_target == NULL || pro_len < 5u || pro_len > 32u) {
        return 0;
    }
    const intptr_t new_rel = (intptr_t)(uintptr_t)stub_target - (intptr_t)(site + 5u);
    if (new_rel < (intptr_t)INT32_MIN || new_rel > (intptr_t)INT32_MAX) {
        return 0;
    }
    const int32_t rel32 = (int32_t)new_rel;
    uint8_t patch[32];
    memset(patch, 0x90, pro_len);
    patch[0] = 0xE9u;
    memcpy(patch + 1u, &rel32, sizeof(int32_t));
    return perfopt_patch_bytes_rw(site, patch, pro_len, saved_orig);
}

const uint8_t kPerfOptX64LockOrRsp0[PERFOPT_X64_FENCE5_LEN] = {
    0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u /* lock or dword ptr [rsp], 0 */
};

const uint8_t kPerfOptX64Nop5[PERFOPT_X64_FENCE5_LEN] = {
    0x0Fu, 0x1Fu, 0x44u, 0x00u, 0x00u /* 5-byte nop [rax+rax*1+0] */
};
#endif
