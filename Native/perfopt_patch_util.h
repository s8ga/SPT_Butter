#pragma once
#include <stddef.h>
#include <stdint.h>

#define PERFOPT_STUB_SENTINEL_STATE  0x1122334455667788ULL
#define PERFOPT_STUB_SENTINEL_TARGET 0x2233445566778899ULL

/* Descriptor documenting each native code patch site and its ABI invariant. */
typedef struct PerfOptPatchDesc {
    const char* name;
    const char* target_symbol;
    const char* invariant;
    uint32_t patch_len;
} PerfOptPatchDesc;

/*
 * Universal header placed at +0x00 of every native hook state struct whose
 * x64 stub comes from `Native/perfopt_stubs.S`. Offsets are ABI-locked below.
 */
typedef struct PerfOptStubHeader {
    int32_t   enabled;       /* +0x00 */
    int32_t   aux_flag;      /* +0x04 (SCC cache_enabled / auxiliary) */
    uintptr_t dispatch_fn;   /* +0x08 (C dispatcher or should_skip) */
    uintptr_t orig_target;   /* +0x10 (original callee or orig_trampoline) */
    uint64_t  fast_counter;  /* +0x18 (bypass misses or disabled executed) */
    uint64_t  alt_counter;   /* +0x20 (SCC fast _isGrounded hits) */
    int32_t   aux_offset;    /* +0x28 (SCC is_grounded_offset) */
    int32_t   pad0;          /* +0x2C */
} PerfOptStubHeader;

_Static_assert(offsetof(PerfOptStubHeader, enabled) == 0x00u, "PerfOptStubHeader.enabled offset");
_Static_assert(offsetof(PerfOptStubHeader, aux_flag) == 0x04u, "PerfOptStubHeader.aux_flag offset");
_Static_assert(offsetof(PerfOptStubHeader, dispatch_fn) == 0x08u, "PerfOptStubHeader.dispatch_fn offset");
_Static_assert(offsetof(PerfOptStubHeader, orig_target) == 0x10u, "PerfOptStubHeader.orig_target offset");
_Static_assert(offsetof(PerfOptStubHeader, fast_counter) == 0x18u, "PerfOptStubHeader.fast_counter offset");
_Static_assert(offsetof(PerfOptStubHeader, alt_counter) == 0x20u, "PerfOptStubHeader.alt_counter offset");
_Static_assert(offsetof(PerfOptStubHeader, aux_offset) == 0x28u, "PerfOptStubHeader.aux_offset offset");
_Static_assert(sizeof(PerfOptStubHeader) == 0x30u, "PerfOptStubHeader size");

/* Readable Intel-syntax `.S` template boundary symbols (`.rdata`). */
extern const uint8_t perfopt_stub_e8_tail_start[];
extern const uint8_t perfopt_stub_e8_tail_end[];
extern const uint8_t perfopt_stub_direct_tail_start[];
extern const uint8_t perfopt_stub_direct_tail_end[];
extern const uint8_t perfopt_stub_prologue_tail_start[];
extern const uint8_t perfopt_stub_prologue_tail_end[];
extern const uint8_t perfopt_stub_prologue_void_gate_start[];
extern const uint8_t perfopt_stub_prologue_void_gate_end[];
extern const uint8_t perfopt_stub_prologue_void_gate_relay_start[];
extern const uint8_t perfopt_stub_prologue_void_gate_relay_end[];
extern void perfopt_void_gate_static_body(void);
extern const uint8_t perfopt_stub_rbx_void_elide_start[];
extern const uint8_t perfopt_stub_rbx_void_elide_end[];
extern const uint8_t perfopt_stub_bot_ray_start[];
extern const uint8_t perfopt_stub_bot_ray_end[];
extern const uint8_t perfopt_stub_scc_ground_start[];
extern const uint8_t perfopt_stub_scc_ground_end[];
extern const uint8_t perfopt_mov_r10_from_reg_start[];
extern const uint8_t perfopt_mov_r10_from_reg_end[];
extern const uint8_t perfopt_stub_unity_renderer_dirty_scan_start[];
extern const uint8_t perfopt_stub_unity_renderer_dirty_scan_end[];
extern const uint8_t perfopt_patch_unity_light_bake_mode_start[];
extern const uint8_t perfopt_patch_unity_light_bake_mode_end[];
extern const uint8_t perfopt_patch_unity_light_cull_start[];
extern const uint8_t perfopt_patch_unity_light_cull_je1[];
extern const uint8_t perfopt_patch_unity_light_cull_ja2[];
extern const uint8_t perfopt_patch_unity_light_cull_je3[];
extern const uint8_t perfopt_patch_unity_light_cull_je4[];
extern const uint8_t perfopt_patch_unity_light_cull_end[];
extern const uint8_t perfopt_stub_unity_anim_collect_gate_start[];
extern const uint8_t perfopt_stub_unity_anim_collect_gate_end[];
extern const uint8_t perfopt_stub_unity_visnodes_prefetch_start[];
extern const uint8_t perfopt_stub_unity_visnodes_prefetch_end[];
extern const uint8_t perfopt_stub_phys_sim_gate_start[];
extern const uint8_t perfopt_stub_phys_sim_gate_end[];
extern const uint8_t perfopt_stub_support_rb_track_start[];
extern const uint8_t perfopt_stub_support_rb_track_end[];

#ifdef _WIN32
#  ifndef PERFOPT_API
#    ifdef PERFOPT_BUILD_DLL
#      define PERFOPT_API __declspec(dllexport)
#    else
#      define PERFOPT_API
#    endif
#  endif

PERFOPT_API int perfopt_patch_bytes_rw(uintptr_t site, const uint8_t* bytes, uint32_t len, uint8_t* saved_orig);
PERFOPT_API void perfopt_unpatch_bytes_rw(uintptr_t site, const uint8_t* orig, uint32_t len);
PERFOPT_API int perfopt_patch_bytes_atomic(uintptr_t site, const uint8_t* bytes, uint32_t len, int require_atomic);
PERFOPT_API int perfopt_patch_e8_call(uintptr_t site, void* stub_target, uint8_t* saved_orig5);
PERFOPT_API void perfopt_unpatch_e8_call(uintptr_t site, const uint8_t* orig5);
PERFOPT_API uintptr_t perfopt_find_unique_e8_call(uintptr_t fn_base, uint32_t scan_start, uint32_t scan_end, uintptr_t expected_target);
PERFOPT_API uintptr_t perfopt_find_unique_bytes(const uint8_t* base, uint32_t size, const uint8_t* pat, uint32_t pat_len);
int32_t perfopt_get_module_text_section(const wchar_t* module_name, uintptr_t* out_base, uint32_t* out_size);

/* Copies an .S stub template and binds its unique PERFOPT_STUB_SENTINEL_STATE imm64 placeholder to state_addr. */
uint32_t perfopt_stub_copy_and_bind(
    uint8_t* dst,
    uint32_t dst_cap,
    const uint8_t* tmpl_start,
    const uint8_t* tmpl_end,
    uint64_t state_addr);
uint32_t perfopt_stub_copy_and_bind2(
    uint8_t* dst,
    uint32_t dst_cap,
    const uint8_t* tmpl_start,
    const uint8_t* tmpl_end,
    uint64_t state_addr,
    uint64_t target_addr);
int perfopt_stub_patch_this_reg(uint8_t* dst, uint32_t dst_len, uint32_t nop4_off, int this_reg);
/* Emits saved prologue bytes followed by an absolute FF 25 jmp back to resume_addr. */
uint32_t perfopt_stub_emit_orig_trampoline(
    uint8_t* dst,
    uint32_t dst_cap,
    const uint8_t* saved_prologue,
    uint32_t pro_len,
    uintptr_t resume_addr);
int perfopt_stub_finalize_rx(void* page, uint32_t bytes);
int perfopt_stub_make_rw(void* page);
int perfopt_stub_register_unwind(
    void* page,
    uint32_t stub_off,
    uint32_t sub_rsp_off,
    uint32_t after_add_rsp_off,
    uint32_t stack_alloc_bytes);
void perfopt_free_executable_page(void* page);
int perfopt_patch_jmp_prologue(uintptr_t site, void* stub_target, uint32_t pro_len, uint8_t* saved_orig);

/* Verified Win64 unwind windows for non-leaf function-entry stub templates in perfopt_stubs.S. */
#define PERFOPT_UNWIND_VOID_GATE_SUB_OFF    0x0Fu
#define PERFOPT_UNWIND_VOID_GATE_END_OFF    0x64u
#define PERFOPT_UNWIND_VOID_GATE_ALLOC      0x58u

#define PERFOPT_UNWIND_RBX_ELIDE_SUB_OFF    0x0Fu
#define PERFOPT_UNWIND_RBX_ELIDE_END_OFF    0x27u
#define PERFOPT_UNWIND_RBX_ELIDE_ALLOC      0x28u

#define PERFOPT_UNWIND_BOT_RAY_SUB_OFF      0x13u
#define PERFOPT_UNWIND_BOT_RAY_END_OFF      0x2Du
#define PERFOPT_UNWIND_BOT_RAY_ALLOC        0x38u

#define PERFOPT_UNWIND_SCC_GROUND_SUB_OFF   0x2Bu
#define PERFOPT_UNWIND_SCC_GROUND_END_OFF   0x5Cu
#define PERFOPT_UNWIND_SCC_GROUND_ALLOC     0x48u

#define PERFOPT_UNWIND_PHYS_SIM_SUB_OFF     0x0Fu
#define PERFOPT_UNWIND_PHYS_SIM_END_OFF     0x24u
#define PERFOPT_UNWIND_PHYS_SIM_ALLOC       0x28u

#define PERFOPT_UNWIND_SUPP_RB_SUB_OFF      0x0Fu
#define PERFOPT_UNWIND_SUPP_RB_END_OFF      0x69u
#define PERFOPT_UNWIND_SUPP_RB_ALLOC        0x58u

#define PERFOPT_X64_NOP1       0x90u
#define PERFOPT_X64_FENCE5_LEN 5u
/* Redundant x86-64 TSO Load-Load `lock or dword ptr [rsp], 0` and its 5-byte NOP replacement. */
extern const uint8_t kPerfOptX64LockOrRsp0[PERFOPT_X64_FENCE5_LEN];
extern const uint8_t kPerfOptX64Nop5[PERFOPT_X64_FENCE5_LEN];
#endif
