/* ============================================================================
 * SPT_Butter Readable x64 Stub Templates (.intel_syntax noprefix)
 *
 * All templates live in `.rdata` as position-independent machine code blobs
 * copied to +-2GB near-executable pages by `perfopt_stub_copy_and_bind()`.
 *
 * Rules:
 *   1. ZERO RIP-relative instructions (only absolute `movabs rax, SENTINEL`
 *      and indirect `[rax + offset]` / `[r10 + offset]` loads).
 *   2. Exact sentinel `0x1122334455667788` appears ONCE per template and is
 *      bound at install time to the hook's `PerfOptStubHeader*`.
 *   3. `PerfOptStubHeader` offsets (verified by _Static_assert in C):
 *        +0x00 : int32_t   enabled
 *        +0x04 : int32_t   aux_flag     (e.g. SCC cache_enabled)
 *        +0x08 : uintptr_t dispatch_fn  (C dispatcher or should_skip)
 *        +0x10 : uintptr_t orig_target  (original callee or orig_trampoline)
 *        +0x18 : uint64_t  fast_counter (bypass misses / disabled executed)
 *        +0x20 : uint64_t  alt_counter  (SCC fast _isGrounded hits)
 *        +0x28 : int32_t   aux_offset   (SCC is_grounded_offset)
 * ============================================================================ */

    .intel_syntax noprefix
    .section .rdata,"dr"

    .globl perfopt_stub_e8_tail_start
    .globl perfopt_stub_e8_tail_end
    .globl perfopt_stub_direct_tail_start
    .globl perfopt_stub_direct_tail_end
    .globl perfopt_stub_prologue_tail_start
    .globl perfopt_stub_prologue_tail_end
    .globl perfopt_stub_prologue_void_gate_start
    .globl perfopt_stub_prologue_void_gate_end
    .globl perfopt_stub_prologue_void_gate_relay_start
    .globl perfopt_stub_prologue_void_gate_relay_end
    .globl perfopt_void_gate_static_body
    .globl perfopt_stub_rbx_void_elide_start
    .globl perfopt_stub_rbx_void_elide_end
    .globl perfopt_stub_bot_ray_start
    .globl perfopt_stub_bot_ray_end
    .globl perfopt_stub_scc_ground_start
    .globl perfopt_stub_scc_ground_end
    .globl perfopt_mov_r10_from_reg_start
    .globl perfopt_mov_r10_from_reg_end
    .globl perfopt_stub_unity_renderer_dirty_scan_start
    .globl perfopt_stub_unity_renderer_dirty_scan_end
    .globl perfopt_stub_unity_anim_collect_gate_start
    .globl perfopt_stub_unity_anim_collect_gate_end
    .globl perfopt_stub_unity_visnodes_prefetch_start
    .globl perfopt_stub_unity_visnodes_prefetch_end
    .globl perfopt_stub_phys_sim_gate_start
    .globl perfopt_stub_phys_sim_gate_end
    .globl perfopt_stub_support_rb_track_start
    .globl perfopt_stub_support_rb_track_end

/* ----------------------------------------------------------------------------
 * 1) Arity-agnostic E8 call-site tail-jump gate (CE, CE-Cam, SCC-Overlap,
 *    GroundRay, WOV). Preserves all stack/register arguments cleanly.
 * ---------------------------------------------------------------------------- */
perfopt_stub_e8_tail_start:
    movabs rax, 0x1122334455667788
    cmp dword ptr [rax + 0x00], 0
    je .Le8_bypass
    jmp qword ptr [rax + 0x08]
.Le8_bypass:
    inc qword ptr [rax + 0x18]
    jmp qword ptr [rax + 0x10]
perfopt_stub_e8_tail_end:

/* ----------------------------------------------------------------------------
 * 2) Direct tail-call thunk (DirectApplyMotion): C dispatcher handles both
 *    enabled and pending-flush states without extra asm branches.
 * ---------------------------------------------------------------------------- */
perfopt_stub_direct_tail_start:
    movabs rax, 0x1122334455667788
    jmp qword ptr [rax + 0x08]
perfopt_stub_direct_tail_end:

/* ----------------------------------------------------------------------------
 * 3) Prologue tail-jump gate (CheckFriendlyFire 15B, OverlapLn 14B):
 *    Calls `dispatch_fn` when enabled; otherwise jumps to `orig_target`
 *    (which points to the replayed prologue trampoline).
 * ---------------------------------------------------------------------------- */
perfopt_stub_prologue_tail_start:
    movabs rax, 0x1122334455667788
    cmp dword ptr [rax + 0x00], 0
    je .Lpt_orig
    jmp qword ptr [rax + 0x08]
.Lpt_orig:
    jmp qword ptr [rax + 0x10]
perfopt_stub_prologue_tail_end:

/* ----------------------------------------------------------------------------
 * 4) Prologue void budgeter gate (AudioTick, TrigSearcher, VisualPass,
 *    IkBatch, FBBIK): saves arg regs (rcx,rdx,r8,r9,xmm0,xmm1) + rax, calls
 *    `dispatch_fn` returning nonzero to early-ret, else replays `orig_target`.
 * ---------------------------------------------------------------------------- */
perfopt_stub_prologue_void_gate_start:
    movabs rax, 0x1122334455667788
    cmp dword ptr [rax + 0x00], 0
    je .Lvg_disabled
    sub rsp, 0x58
    mov qword ptr [rsp + 0x20], rcx
    mov qword ptr [rsp + 0x28], rdx
    mov qword ptr [rsp + 0x30], r8
    mov qword ptr [rsp + 0x38], r9
    movss dword ptr [rsp + 0x40], xmm0
    movss dword ptr [rsp + 0x44], xmm1
    mov qword ptr [rsp + 0x48], rax
    call qword ptr [rax + 0x08]
    mov r10, qword ptr [rsp + 0x48]
    movss xmm1, dword ptr [rsp + 0x44]
    movss xmm0, dword ptr [rsp + 0x40]
    mov r9, qword ptr [rsp + 0x38]
    mov r8, qword ptr [rsp + 0x30]
    mov rdx, qword ptr [rsp + 0x28]
    mov rcx, qword ptr [rsp + 0x20]
    add rsp, 0x58
    test eax, eax
    jz .Lvg_run_orig
    ret
.Lvg_run_orig:
    jmp qword ptr [r10 + 0x10]
.Lvg_disabled:
    inc qword ptr [rax + 0x18]
    jmp qword ptr [rax + 0x10]
perfopt_stub_prologue_void_gate_end:

/* ----------------------------------------------------------------------------
 * 4b) Zero-arg E8 void elision gate passing `rbx` (Player*) to `dispatch_fn`:
 *     If enabled && dispatch_fn(rbx) != 0 -> `ret` (elide callee).
 *     Otherwise `xor ecx, ecx` and tail-jump `orig_target` (`Simulation.SyncTransforms`).
 * ---------------------------------------------------------------------------- */
perfopt_stub_rbx_void_elide_start:
    movabs rax, 0x1122334455667788
    cmp dword ptr [rax + 0x00], 0
    je .Lrve_disabled
    sub rsp, 0x28
    mov qword ptr [rsp + 0x20], rax
    mov rcx, rbx
    call qword ptr [rax + 0x08]
    mov r10, qword ptr [rsp + 0x20]
    add rsp, 0x28
    test eax, eax
    jz .Lrve_run_orig
    ret
.Lrve_run_orig:
    xor ecx, ecx
    jmp qword ptr [r10 + 0x10]
.Lrve_disabled:
    inc qword ptr [rax + 0x18]
    xor ecx, ecx
    jmp qword ptr [rax + 0x10]
perfopt_stub_rbx_void_elide_end:

/* ----------------------------------------------------------------------------
 * 5) BotMover.CastFromPos -> PhysicsExtensions.Raycast 5-arg + this_ptr arg6.
 *    Offset +0x00 is a 4-byte slot patched by `perfopt_stub_patch_this_reg()`.
 * ---------------------------------------------------------------------------- */
perfopt_stub_bot_ray_start:
    nop
    nop
    nop
    nop
    movabs rax, 0x1122334455667788
    cmp dword ptr [rax + 0x00], 0
    je .Lbr_bypass
    sub rsp, 0x38
    mov r11, qword ptr [rsp + 0x60]
    mov qword ptr [rsp + 0x20], r11
    mov qword ptr [rsp + 0x28], r10
    call qword ptr [rax + 0x08]
    add rsp, 0x38
    ret
.Lbr_bypass:
    inc qword ptr [rax + 0x18]
    jmp qword ptr [rax + 0x10]
perfopt_stub_bot_ray_end:

/* ----------------------------------------------------------------------------
 * 6) SimpleCharacterController.Move tail PhysicsScene.Raycast 7-arg +
 *    this_ptr arg8 + 1ns _isGrounded short-circuit.
 *    Offset +0x00 is a 4-byte slot patched by `perfopt_stub_patch_this_reg()`.
 * ---------------------------------------------------------------------------- */
perfopt_stub_scc_ground_start:
    nop
    nop
    nop
    nop
    movabs rax, 0x1122334455667788
    cmp dword ptr [rax + 0x00], 0
    je .Lsg_bypass
    movsxd r11, dword ptr [rax + 0x28]
    cmp byte ptr [r10 + r11], 0
    je .Lsg_check_cache
    inc qword ptr [rax + 0x20]
    mov al, 1
    ret
.Lsg_check_cache:
    cmp dword ptr [rax + 0x04], 0
    je .Lsg_bypass
    sub rsp, 0x48
    mov r11d, dword ptr [rsp + 0x70]
    mov dword ptr [rsp + 0x20], r11d
    mov r11d, dword ptr [rsp + 0x78]
    mov dword ptr [rsp + 0x28], r11d
    mov r11, qword ptr [rsp + 0x80]
    mov qword ptr [rsp + 0x30], r11
    mov qword ptr [rsp + 0x38], r10
    call qword ptr [rax + 0x08]
    add rsp, 0x48
    ret
.Lsg_bypass:
    inc qword ptr [rax + 0x18]
    jmp qword ptr [rax + 0x10]
perfopt_stub_scc_ground_end:

/* ----------------------------------------------------------------------------
 * 7) Fixed 4-byte `mov r10, <reg>; nop` snippet table for callee-saved
 *    registers: [rbx, rbp, rsi, rdi, r12, r13, r14, r15] (8 * 4B = 32B).
 * ---------------------------------------------------------------------------- */
perfopt_mov_r10_from_reg_start:
    mov r10, rbx
    nop
    mov r10, rbp
    nop
    mov r10, rsi
    nop
    mov r10, rdi
    nop
    mov r10, r12
    nop
    mov r10, r13
    nop
    mov r10, r14
    nop
    mov r10, r15
    nop
perfopt_mov_r10_from_reg_end:

/* ----------------------------------------------------------------------------
 * 8) 21B: UnityRendererDirtyScanOpt (`UnityPlayer.dll+0x1470370`)
 *    Installed once; runtime enable/disable uses atomic data-gate on `hdr.enabled`
 *    (zero runtime .text writes). When `hdr.enabled == 0`, replays the 5B
 *    `mov qword ptr [rsp + 0x40], rbp` and jumps to `site + 5` (`hdr.alt_counter`).
 * ---------------------------------------------------------------------------- */
perfopt_stub_unity_renderer_dirty_scan_start:
    movabs r11, 0x1122334455667788
    cmp  dword ptr [r11 + 0x00], 0
    je   .Lrds_disabled
    push r11
    sub  rsp, 0x28
    mov  rcx, rbx
    mov  edx, eax
    call qword ptr [r11 + 0x08]
    add  rsp, 0x28
    pop  r11
    jmp  qword ptr [r11 + 0x10]
.Lrds_disabled:
    mov  qword ptr [rsp + 0x40], rbp
    jmp  qword ptr [r11 + 0x20]
perfopt_stub_unity_renderer_dirty_scan_end:

/* ----------------------------------------------------------------------------
 * 9) 22A: UnityLightBakeModeOpt (`UnityPlayer.dll!GetLightmappingMode +0x1460200`)
 *    Pure leaf fast-path (46 bytes <= 86-byte body, zero stack frame, zero calls).
 *    Input : rcx = Light*, dl = unused mixed-mode query hint
 *    Output: eax = 2 (area/baked-only), 1 (mixed/subtractive), or 0 (realtime)
 * ---------------------------------------------------------------------------- */
.globl perfopt_patch_unity_light_bake_mode_start
.globl perfopt_patch_unity_light_bake_mode_end
perfopt_patch_unity_light_bake_mode_start:
    cmp  dword ptr [rcx + 0x38], 4
    je   .Lbm_ret2
    cmp  byte ptr [rcx + 0x84], 0
    je   .Lbm_ret0
    mov  eax, dword ptr [rcx + 0x7C]
    cmp  eax, 2
    je   .Lbm_ret_eax
    cmp  eax, 1
    jne  .Lbm_ret0
    cmp  dword ptr [rcx + 0x80], 1
    je   .Lbm_ret_eax
.Lbm_ret0:
    xor  eax, eax
.Lbm_ret_eax:
    ret
.Lbm_ret2:
    mov  eax, 2
    ret
perfopt_patch_unity_light_bake_mode_end:

/* ----------------------------------------------------------------------------
 * 10) 22B: UnityLightCullOpt (`UnityPlayer.dll!CullLights +0x1479674`, 78B window)
 *     Checks cheap CL0 fields (`cullingMask` + `intensity`) BEFORE reading CL1/CL2
 *     or inlining `hasBaked && bakeType == 2` check, preserving `[rsp + 0x40]`
 *     camera cullingMask spill parity (77 bytes + 1B NOP = 78B).
 *     Rel32 displacements at `je1/ja2/je3/je4` (+2..+5) are bound at install.
 * ---------------------------------------------------------------------------- */
.globl perfopt_patch_unity_light_cull_start
.globl perfopt_patch_unity_light_cull_je1
.globl perfopt_patch_unity_light_cull_ja2
.globl perfopt_patch_unity_light_cull_je3
.globl perfopt_patch_unity_light_cull_je4
.globl perfopt_patch_unity_light_cull_end
perfopt_patch_unity_light_cull_start:
    mov    r13, qword ptr [rdi + 0x68]
    mov    rax, qword ptr [rbp + 0xA8]
    mov    eax, dword ptr [rax + 0x240]
    mov    dword ptr [rsp + 0x40], eax
    test   dword ptr [r13 + 0x30], eax
perfopt_patch_unity_light_cull_je1:
    .byte  0x0F, 0x84, 0, 0, 0, 0
    comiss xmm12, dword ptr [r13 + 0x3C]
perfopt_patch_unity_light_cull_ja2:
    .byte  0x0F, 0x87, 0, 0, 0, 0
    mov    r15d, dword ptr [r13 + 0x38]
    cmp    r15d, 4
perfopt_patch_unity_light_cull_je3:
    .byte  0x0F, 0x84, 0, 0, 0, 0
    cmp    byte ptr [r13 + 0x84], 0
    je     .Llc_keep
    cmp    dword ptr [r13 + 0x7C], 2
perfopt_patch_unity_light_cull_je4:
    .byte  0x0F, 0x84, 0, 0, 0, 0
.Llc_keep:
perfopt_patch_unity_light_cull_end:

/* ----------------------------------------------------------------------------
 * 11) 24C: CheckEntityIdVersion (`UnityPlayer.dll+0x17D1E0`, 47B window)
 *     Pure-leaf zero-stack fast path (`(*rcx >> 32) == 0x7e25105 || *rcx == 0`);
 *     cold mismatch reconstructs exact frame expected at `site + 47` (`+0x17D20F`).
 * ---------------------------------------------------------------------------- */
.globl perfopt_patch_unity_entity_id_check_start
.globl perfopt_patch_unity_entity_id_check_end
perfopt_patch_unity_entity_id_check_start:
    mov    rax, qword ptr [rcx]
    test   rax, rax
    je     .L_eid_fast_ret
    shr    rax, 32
    cmp    eax, 0x7e25105
    jne    .L_eid_cold_error
.L_eid_fast_ret:
    ret
.L_eid_cold_error:
    mov    rdx, rsp
    push   rdi
    sub    rsp, 0xe0
    mov    qword ptr [rdx + 8], rbx
    mov    rdi, rcx
    mov    rbx, rax
    mov    rax, rdx
perfopt_patch_unity_entity_id_check_end:

/* ----------------------------------------------------------------------------
 * 12) 24D: Transform::IsDirty (`UnityPlayer.dll+0x11710B0`, 97B window)
 *     Zero-stack leaf fast path when fence `[r8 + 0x68] == 0`; reloads
 *     `r8 = [rsi + 0x60]` and `rcx = rsi` after slow-path fence calls.
 * ---------------------------------------------------------------------------- */
.globl perfopt_patch_unity_transform_dirty_start
.globl perfopt_patch_unity_transform_dirty_shift_rip
.globl perfopt_patch_unity_transform_dirty_call1
.globl perfopt_patch_unity_transform_dirty_call2
.globl perfopt_patch_unity_transform_dirty_end
perfopt_patch_unity_transform_dirty_start:
    mov    r8, qword ptr [rcx + 0x60]
    cmp    qword ptr [r8 + 0x68], 0
    jne    .L_xdirty_slow
.L_xdirty_fast_tail:
    mov    edx, dword ptr [rcx + 0x68]
    mov    r9, qword ptr [r8 + 0x40]
perfopt_patch_unity_transform_dirty_shift_rip:
    .byte  0x8B, 0x0D, 0, 0, 0, 0
    mov    eax, 1
    shl    rax, cl
    test   qword ptr [r9 + rdx*8], rax
    setne  al
    ret
.L_xdirty_slow:
    push   rbx
    push   rsi
    sub    rsp, 0x28
    mov    rsi, rcx
    mov    rbx, r8
    xor    edx, edx
    lea    rcx, [rbx + 0x68]
perfopt_patch_unity_transform_dirty_call1:
    .byte  0xE8, 0, 0, 0, 0
    lea    rcx, [rbx + 0x68]
perfopt_patch_unity_transform_dirty_call2:
    .byte  0xE8, 0, 0, 0, 0
    mov    r8, qword ptr [rsi + 0x60]
    mov    rcx, rsi
    add    rsp, 0x28
    pop    rsi
    pop    rbx
    jmp    .L_xdirty_fast_tail
perfopt_patch_unity_transform_dirty_end:

/* ----------------------------------------------------------------------------
 * 13) 24E: Playable::CreateFrameData (`UnityPlayer.dll+0x10CBE90`, 251B window)
 *     Pure-leaf zero-stack, zero-call, zero-PSF rewrite with exact `GetPlayState`
 *     inlined. Preserves all aliasing (`src == dst`) and returns `p = *dst` in `rax`.
 * ---------------------------------------------------------------------------- */
.globl perfopt_patch_unity_playable_create_fd_start
.globl perfopt_patch_unity_playable_create_fd_end
perfopt_patch_unity_playable_create_fd_start:
    mov    rax, qword ptr [rcx]
    mov    r8d, dword ptr [rcx + 0x1c]
    movups xmm4, xmmword ptr [rcx + 0x20]
    mov    r10d, dword ptr [rcx + 0x34]

    mov    r11, qword ptr [rsp + 0x48]
    mov    qword ptr [r11], rax
    mov    qword ptr [r11 + 8], rdx
    mov    rcx, qword ptr [rcx + 8]
    mov    qword ptr [r11 + 0x10], rcx
    mov    ecx, dword ptr [rsp + 0x40]
    mov    dword ptr [r11 + 0x18], ecx
    mov    dword ptr [r11 + 0x1c], r8d
    movups xmmword ptr [r11 + 0x20], xmm4
    movss  dword ptr [r11 + 0x30], xmm2
    mov    dword ptr [r11 + 0x34], r10d

    movaps xmm0, xmm2
    mulss  xmm0, dword ptr [rsp + 0x30]
    movss  dword ptr [rax + 0x28], xmm0
    movss  dword ptr [rax + 0x2c], xmm2
    movsd  xmm1, qword ptr [rsp + 0x38]
    movsd  qword ptr [rax + 0x30], xmm1
    movss  xmm0, dword ptr [rsp + 0x28]
    movss  dword ptr [rax + 0x38], xmm0
    mov    dword ptr [rax + 0x3c], r9d
    cvtps2pd xmm0, xmm0
    mulsd  xmm0, qword ptr [rdx + 0x78]
    cvtpd2ps xmm0, xmm0
    movss  dword ptr [rax + 0x40], xmm0

    cmp    r9d, 1
    ja     .L_pfd_store_state
    movsd  xmm1, qword ptr [rdx + 0x58]
    xorps  xmm0, xmm0
    comisd xmm1, xmm0
    jbe    .L_pfd_not_delayed
    mov    r9d, 2
    jmp    .L_pfd_store_state
.L_pfd_not_delayed:
    cmp    dword ptr [rdx + 0x84], 0
    jne    .L_pfd_store_state
    xor    r9d, r9d
.L_pfd_store_state:
    mov    dword ptr [rax + 0x44], r9d
    ret
perfopt_patch_unity_playable_create_fd_end:

/* ----------------------------------------------------------------------------
 * 14) Wave 3A: CollectActiveAnimators (+0x8E3628, 12B vtable call site):
 *     48 8B 13 48 8B CB FF 92 D8 00 00 00  ->  E9 <stub> + 7x NOP.
 *     At JMP entry rsp % 16 == 0 (no pushed ret addr).
 *     hdr.enabled   (+0x00) : gate flag
 *     hdr.dispatch_fn(+0x08): int32_t anim_collect_should_skip(uintptr_t rbx)
 *     hdr.orig_target(+0x10): resume_target (site + 12 = 0x8E3634)
 *     hdr.alt_counter(+0x20): skip_target (je skip destination = 0x8E3AF3)
 * ---------------------------------------------------------------------------- */
perfopt_stub_unity_anim_collect_gate_start:
    movabs r11, 0x1122334455667788
    cmp    dword ptr [r11 + 0x00], 0
    je     .Lacg_call_orig
    sub    rsp, 0x30
    mov    qword ptr [rsp + 0x20], r11
    mov    rcx, rbx
    call   qword ptr [r11 + 0x08]
    mov    r11, qword ptr [rsp + 0x20]
    add    rsp, 0x30
    test   eax, eax
    jnz    .Lacg_skip
.Lacg_call_orig:
    sub    rsp, 0x30
    mov    qword ptr [rsp + 0x20], r11
    mov    rdx, qword ptr [rbx]
    mov    rcx, rbx
    call   qword ptr [rdx + 0xD8]
    mov    r11, qword ptr [rsp + 0x20]
    add    rsp, 0x30
    jmp    qword ptr [r11 + 0x10]
.Lacg_skip:
    jmp    qword ptr [r11 + 0x20]
perfopt_stub_unity_anim_collect_gate_end:

/* ----------------------------------------------------------------------------
 * 15) Wave 4 (`28A`): MeshRenderer::BuildVisibleNodes Two-Stage Lookahead Prefetch
 *     Hooks `+0x12DE0E1` (10B: mov ecx,[rbp+0x10]; movsxd rax,ecx; movsxd rdx,[rdx+rax*4])
 *     via E9 rel32 + 5x NOP (`rsp` unchanged). Scratch rax/rcx/rbx/rsi/EFLAGS are all
 *     recomputed immediately after resume (`0x12DE0EB`). No shared counter mutations
 *     inside stub because Job.Workers execute concurrently.
 *     hdr.enabled   (+0x00): runtime toggle
 *     hdr.orig_target(+0x10): resume target (site + 10 = +0x12DE0EB)
 * ---------------------------------------------------------------------------- */
perfopt_stub_unity_visnodes_prefetch_start:
    movabs rax, 0x1122334455667788
    mov    ecx, dword ptr [rbp + 0x10]
    cmp    dword ptr [rax + 0x00], 0
    je     .Lvnp_orig
    mov    ebx, dword ptr [rsp + 0x38]
    sub    ebx, ecx
    cmp    ebx, 8
    jbe    .Lvnp_s2
    lea    esi, [rcx + 8]
    movsxd rsi, dword ptr [rdx + rsi*4]
    test   rsi, rsi
    js     .Lvnp_s2
    lea    rsi, [rsi + rsi*2]
    prefetcht0 byte ptr [rdi + rsi*8]
.Lvnp_s2:
    cmp    ebx, 4
    jbe    .Lvnp_orig
    lea    esi, [rcx + 4]
    movsxd rsi, dword ptr [rdx + rsi*4]
    test   rsi, rsi
    js     .Lvnp_orig
    lea    rsi, [rsi + rsi*2]
    mov    rsi, qword ptr [rdi + rsi*8]
    test   rsi, rsi
    jz     .Lvnp_orig
    prefetcht0 byte ptr [rsi + 0x00]
    prefetcht0 byte ptr [rsi + 0xF0]
    prefetcht0 byte ptr [rsi + 0x1A8]
.Lvnp_orig:
    mov    rbx, rax
    movsxd rax, ecx
    movsxd rdx, dword ptr [rdx + rax*4]
    jmp    qword ptr [rbx + 0x10]
perfopt_stub_unity_visnodes_prefetch_end:

/* ----------------------------------------------------------------------------
 * 16) Wave 6 (P0): `PhysicsExtensions+Simulation.Update` SmoothSimulate tail-jmp
 *     gate (`0x1D02CE2`). Entered with caller return address at `[rsp]`,
 *     `rsp % 16 == 8`, and `xmm0 = clamped_step_dt`.
 *     hdr.enabled     (+0x00): gate flag
 *     hdr.dispatch_fn (+0x08): float phys_sim_dispatch(float step_dt)
 *                              returns run_dt > 0.0f to tail-jmp orig_target,
 *                              or <= 0.0f to skip Physics.Simulate via `ret`.
 *     hdr.orig_target (+0x10): `UnityEngine.Physics.Simulate` (0x55D2B60)
 * ---------------------------------------------------------------------------- */
perfopt_stub_phys_sim_gate_start:
    movabs rax, 0x1122334455667788
    cmp    dword ptr [rax + 0x00], 0
    je     .Lpsg_disabled
    sub    rsp, 0x28
    mov    qword ptr [rsp + 0x20], rax
    call   qword ptr [rax + 0x08]
    mov    r10, qword ptr [rsp + 0x20]
    add    rsp, 0x28
    xorps  xmm1, xmm1
    ucomiss xmm0, xmm1
    jbe    .Lpsg_skip
    xor    edx, edx
    jmp    qword ptr [r10 + 0x10]
.Lpsg_skip:
    ret
.Lpsg_disabled:
    inc    qword ptr [rax + 0x18]
    xor    edx, edx
    jmp    qword ptr [rax + 0x10]
perfopt_stub_phys_sim_gate_end:

/* ----------------------------------------------------------------------------
 * 17) Wave 6 (P0): `PhysicsExtensions+UpdateController.SupportRigidbody`
 *     10B non-RIP prologue hook (`0x1D03570`). Saves rcx, rdx, r8, r9, xmm0,
 *     xmm1, passes (rcx = rb_ptr, rdx = caller_ret_addr) to dispatch_fn,
 *     restores all argument registers, and tail-jumps to orig_trampoline.
 * ---------------------------------------------------------------------------- */
perfopt_stub_support_rb_track_start:
    movabs rax, 0x1122334455667788
    cmp    dword ptr [rax + 0x00], 0
    je     .Lsrt_disabled
    sub    rsp, 0x58
    mov    qword ptr [rsp + 0x20], rcx
    mov    qword ptr [rsp + 0x28], rdx
    mov    qword ptr [rsp + 0x30], r8
    mov    qword ptr [rsp + 0x38], r9
    movss  dword ptr [rsp + 0x40], xmm0
    movss  dword ptr [rsp + 0x44], xmm1
    mov    qword ptr [rsp + 0x48], rax
    mov    rdx, qword ptr [rsp + 0x58]
    mov    r8d, dword ptr [rsp + 0x44]
    call   qword ptr [rax + 0x08]
    mov    r10, qword ptr [rsp + 0x48]
    movss  xmm1, dword ptr [rsp + 0x44]
    movss  xmm0, dword ptr [rsp + 0x40]
    mov    r9, qword ptr [rsp + 0x38]
    mov    r8, qword ptr [rsp + 0x30]
    mov    rdx, qword ptr [rsp + 0x28]
    mov    rcx, qword ptr [rsp + 0x20]
    add    rsp, 0x58
    jmp    qword ptr [r10 + 0x10]
.Lsrt_disabled:
    inc    qword ptr [rax + 0x18]
    jmp    qword ptr [rax + 0x10]
perfopt_stub_support_rb_track_end:

/* ----------------------------------------------------------------------------
 * 18) Wave 6 static PE `.pdata` zero-stack leaf relay for prologue void gates.
 *     Windows kernel PMI ETW (`DISPATCH_LEVEL`) walks ONLY static PE `.pdata`,
 *     not user-mode `RtlAddFunctionTable` dynamic pages. The near relay never
 *     modifies `rsp` and tail-jumps into `perfopt_void_gate_static_body` in
 *     SPT_ButterNative.dll `.text` (covered by `.seh_proc` / `.pdata`).
 * ---------------------------------------------------------------------------- */
perfopt_stub_prologue_void_gate_relay_start:
    movabs rax, 0x1122334455667788
    cmp    dword ptr [rax + 0x00], 0
    je     .Lvgr_disabled
    movabs r10, 0x2233445566778899
    jmp    r10
.Lvgr_disabled:
    inc    qword ptr [rax + 0x18]
    jmp    qword ptr [rax + 0x10]
perfopt_stub_prologue_void_gate_relay_end:

    .text
    .p2align 4
    .seh_proc perfopt_void_gate_static_body
perfopt_void_gate_static_body:
    sub    rsp, 0x58
    .seh_stackalloc 0x58
    .seh_endprologue
    mov    qword ptr [rsp + 0x20], rcx
    mov    qword ptr [rsp + 0x28], rdx
    mov    qword ptr [rsp + 0x30], r8
    mov    qword ptr [rsp + 0x38], r9
    movss  dword ptr [rsp + 0x40], xmm0
    movss  dword ptr [rsp + 0x44], xmm1
    mov    qword ptr [rsp + 0x48], rax
    call   qword ptr [rax + 0x08]
    mov    r10, qword ptr [rsp + 0x48]
    movss  xmm1, dword ptr [rsp + 0x44]
    movss  xmm0, dword ptr [rsp + 0x40]
    mov    r9, qword ptr [rsp + 0x38]
    mov    r8, qword ptr [rsp + 0x30]
    mov    rdx, qword ptr [rsp + 0x28]
    mov    rcx, qword ptr [rsp + 0x20]
    add    rsp, 0x58
    test   eax, eax
    jz     .Lvgs_run_orig
    ret
.Lvgs_run_orig:
    jmp    qword ptr [r10 + 0x10]
    .seh_endproc
