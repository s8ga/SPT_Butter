using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.InteropServices;
using EFT;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 11B-1 + 13B + 14B + 15A + 17A + 19B + 20A (Pillar 4): Pure native x64
/// zero-marshaling AI simulation budgeter across seven `GameAssembly.dll` hooks:
/// 1. `FirearmController.WeaponOverlapping`: skips occluded AI 100% and round-robins visible AI &gt;8m (`1/8`) / &lt;=8m (`1/2`).
/// 2. `Player.UpdateTriggerColliderSearcher`: strides AI (`1/16` occluded patrol, `1/8` &gt;8m patrol, `1/4` visible/combat),
///    applies a stationary pose gate (`&lt;=4cm` / 32f), and gates the local player (half-rate + static `2cm/0.3deg` pose check).
/// 3. `MovementContext.DirectApplyMotion`: losslessly accumulates displacement &amp; `deltaTime` for occluded &gt;8m AI and flushes identically on wakeup.
/// 4. `Player.VisualPass`: strides occluded non-combat &gt;8m AI at `1/4` (~25 Hz).
/// 5. `Player.EnqueueLocalSceneIkPlayer` &amp; `Player.FBBIKUpdate`: skips occluded AI and distance-tiers visible AI (`&lt;=8m` 100%, `8-20m` 50%, `&gt;20m` 25%).
/// 6. `MovementContext.LimitMotionXZ`: strides collider extrusion for occluded/distant/static AI while preserving exact `Velocity` (`motion / dt`) and running prone AI 100%.
/// </summary>
internal static unsafe partial class BotLateTickNativeOpt
{
    private const uint WovScanStart = 0x80u;
    private const uint WovScanEnd = 0x130u;
    private const uint MotionScanStart = 0xA0u;
    private const uint MotionScanEnd = 0x130u;

    // `EFT.MovementContext.Velocity` (Vector3) written via `movsd [rdi+0x344], xmm3` inside
    // `LimitMotionXZ`; fail-closed verified against live machine code by `perfopt_install_limit_motion_hook`.
    private const int MovementContextVelocityOffset = 0x344;

    // `EFT.Player.get_MovementContext()` x64 prologue (`48 8B 41 disp8 C3` = `mov rax,[rcx+disp8]; ret`)
    private const byte RexW = 0x48;
    private const byte MovR64Rm64Opcode = 0x8B;
    private const byte ModRmRaxFromRcxDisp8 = 0x41;
    private const byte RetNearOpcode = 0xC3;

    private static readonly NativeHookGroup Hooks = new();
    private static readonly NativeHookSlot _wovSlot = Hooks.AddSlot(
        "FirearmController.ManualLateUpdate",
        en => NativeSimd.perfopt_wov_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_wov_hook_uninstall,
        nativeIsInstalledFn: () => NativeSimd.perfopt_wov_hook_is_installed() != 0,
        caves: ("WeaponOverlapNativeStub", NativeSimd.perfopt_wov_hook_get_cave));
    private static readonly NativeHookSlot _trigSlot = Hooks.AddSlot(
        "Player.UpdateTriggerColliderSearcher",
        en => NativeSimd.perfopt_trig_budget_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_trig_budget_hook_uninstall,
        nativeIsInstalledFn: () => NativeSimd.perfopt_trig_budget_hook_is_installed() != 0,
        caves: ("TriggerSearcherBudgetStub", NativeSimd.perfopt_trig_budget_hook_get_cave));
    private static readonly NativeHookSlot _motionSlot = Hooks.AddSlot(
        "Player.LateUpdate",
        en => NativeSimd.perfopt_motion_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_motion_hook_uninstall,
        nativeIsInstalledFn: () => NativeSimd.perfopt_motion_hook_is_installed() != 0,
        caves: ("DirectApplyMotionBudgetStub", NativeSimd.perfopt_motion_hook_get_cave));
    private static readonly NativeHookSlot _vpassSlot = Hooks.AddSlot(
        "Player.VisualPass",
        en => NativeSimd.perfopt_vpass_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_vpass_hook_uninstall,
        nativeIsInstalledFn: () => NativeSimd.perfopt_vpass_hook_is_installed() != 0,
        caves: ("VisualPassBudgetStub", NativeSimd.perfopt_vpass_hook_get_cave));
    private static readonly NativeHookSlot _ikBatchSlot = Hooks.AddSlot(
        "Player.EnqueueLocalSceneIkPlayer",
        en => NativeSimd.perfopt_ik_batch_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_ik_batch_hook_uninstall,
        nativeIsInstalledFn: () => NativeSimd.perfopt_ik_batch_hook_is_installed() != 0,
        caves: ("IkBatchBudgetStub", NativeSimd.perfopt_ik_batch_hook_get_cave));
    private static readonly NativeHookSlot _fbbikSlot = Hooks.AddSlot(
        "Player.FBBIKUpdate",
        en => NativeSimd.perfopt_fbbik_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_fbbik_hook_uninstall,
        nativeIsInstalledFn: () => NativeSimd.perfopt_fbbik_hook_is_installed() != 0,
        caves: ("FbbikBudgetStub", NativeSimd.perfopt_fbbik_hook_get_cave));
    private static readonly NativeHookSlot _limitMotionSlot = Hooks.AddSlot(
        "MovementContext.LimitMotionXZ",
        en => NativeSimd.perfopt_set_limit_motion_enabled(en ? 1 : 0),
        NativeSimd.perfopt_uninstall_limit_motion_hook,
        nativeIsInstalledFn: () => NativeSimd.perfopt_limit_motion_is_installed() != 0,
        caves: ("LimitMotionXzBudgetStub", NativeSimd.perfopt_limit_motion_get_cave));
    private static readonly NativeHookSlot _armsLateSlot = Hooks.AddSlot(
        "Player.ArmsLateUpdate",
        en => NativeSimd.perfopt_arms_late_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_arms_late_hook_uninstall,
        nativeIsInstalledFn: () => NativeSimd.perfopt_arms_late_hook_is_installed() != 0,
        caves: ("ArmsLateBudgetStub", NativeSimd.perfopt_arms_late_hook_get_cave));

    private static volatile bool _userEnabled;
    private static volatile bool _skipCombatWov = true;
    private static volatile bool _strideVisibleWov = true;
    private static volatile bool _motionSkipCombat = true;
    private static volatile bool _trigLocalHalfRate = true;
    private static volatile bool _boundedCombatCadence = true;
    private static volatile bool _trigUserEnabled = true;
    private static volatile bool _motionUserEnabled = true;
    private static volatile bool _vpassUserEnabled = true;
    private static volatile bool _ikBatchUserEnabled = true;
    private static volatile bool _fbbikUserEnabled = true;
    private static volatile bool _limitMotionUserEnabled = true;
    private static volatile bool _armsLateUserEnabled = true;
    private static volatile bool _remotePeersActive;
    private static volatile bool _presetBypass;
    private static int _trigLocalStaticMaxAge = 6;
    private static int _trigAiStaticMaxAge = 32;
    private static int _trigStaticPlayerMcOff;
    private static int _trigStaticPosOff;
    private static int _trigStaticRotOff;
    private static int _trigStaticPoseOff;
    private static nuint _limitMotionSite;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static void Initialize(
        bool initialEnabled,
        bool skipCombatWeaponOverlap = true,
        bool strideVisibleWov = true,
        bool trigBudgetEnabled = true,
        bool motionBudgetEnabled = true,
        bool motionSkipCombat = true,
        bool visualPassBudgetEnabled = true,
        bool ikBatchBudgetEnabled = true,
        bool fbbikBudgetEnabled = true,
        bool trigLocalHalfRate = true,
        int trigLocalStaticMaxAge = 6,
        int trigAiStaticMaxAge = 32,
        bool limitMotionBudgetEnabled = true,
        bool armsLateBudgetEnabled = true,
        bool boundedCombatCadence = true)
    {
        NativeSimd.perfopt_bot_late_clear_bots();

        _userEnabled = initialEnabled;
        _skipCombatWov = skipCombatWeaponOverlap;
        _strideVisibleWov = strideVisibleWov;
        _trigUserEnabled = trigBudgetEnabled;
        _motionUserEnabled = motionBudgetEnabled;
        _motionSkipCombat = motionSkipCombat;
        _vpassUserEnabled = visualPassBudgetEnabled;
        _ikBatchUserEnabled = ikBatchBudgetEnabled;
        _fbbikUserEnabled = fbbikBudgetEnabled;
        _trigLocalHalfRate = trigLocalHalfRate;
        _trigLocalStaticMaxAge = Math.Clamp(trigLocalStaticMaxAge, 0, 64);
        _trigAiStaticMaxAge = Math.Clamp(trigAiStaticMaxAge, 0, 120);
        _limitMotionUserEnabled = limitMotionBudgetEnabled;
        _armsLateUserEnabled = armsLateBudgetEnabled;
        _boundedCombatCadence = boundedCombatCadence;

        Hooks.PrepareDeferred();
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!Hooks.TryBeginDeferredInstall())
        {
            return;
        }

        var errors = new List<string>();

        // 1) FirearmController.ManualLateUpdate(float deltaTime) -> WeaponOverlapping vtable call (mid-function)
        if (_wovSlot.InstallMidFunction(
            typeof(Player.FirearmController),
            nameof(Player.FirearmController.ManualLateUpdate),
            new[] { typeof(float) },
            (fcManualLatePtr, _, errs) =>
                Il2CppLookup.TryGetFieldOffset<Player.FirearmController>("_player", out int offFcPlayer, errs)
                && NativeSimd.perfopt_wov_hook_install((nuint)fcManualLatePtr, WovScanStart, WovScanEnd, offFcPlayer) != 0,
            $"WOV x64 vtable signature mismatch in ManualLateUpdate [0x{WovScanStart:X}..0x{WovScanEnd:X}]",
            errors))
        {
            NativeSimd.perfopt_wov_hook_set_skip_combat(_skipCombatWov ? 1 : 0);
            NativeSimd.perfopt_wov_hook_set_stride_visible(_strideVisibleWov ? 1 : 0);
        }

        // 2) EFT.Player.UpdateTriggerColliderSearcher(float deltaTime, bool isCloseToCamera)
        bool trigInstalled = _trigSlot.InstallPrologue(
            typeof(Player),
            nameof(Player.UpdateTriggerColliderSearcher),
            new[] { typeof(float), typeof(bool) },
            (trigUpdatePtr, _, _) => NativeSimd.perfopt_trig_budget_hook_install((nuint)trigUpdatePtr) != 0,
            "TriggerSearcher prologue x64 signature mismatch in UpdateTriggerColliderSearcher",
            errors);

        // MovementContext.PreviousPosition is unpopulated (always 0,0,0) in live EFT 5.0 raids;
        // keep static-pose gating off so UpdateTriggerColliderSearcher runs at its 1/2 local & 1/4..1/16 AI cadence.
        _trigLocalStaticMaxAge = 0;
        _trigAiStaticMaxAge = 0;
        _trigStaticPlayerMcOff = 0;
        _trigStaticPosOff = 0;
        _trigStaticRotOff = 0;
        _trigStaticPoseOff = 0;
        if (trigInstalled)
        {
            ApplyTrigLocalStatic();
            ApplyTrigAiStatic();
            NativeSimd.perfopt_trig_budget_hook_set_local_half_rate(_trigLocalHalfRate ? 1 : 0);
        }

        bool mcPlayerOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("_player", out int offMcPlayer, errors);

        // 3) EFT.Player.LateUpdate() -> MovementContext.DirectApplyMotion (mid-function)
        if (_motionSlot.InstallMidFunction(
            typeof(Player),
            nameof(Player.LateUpdate),
            Type.EmptyTypes,
            (playerLatePtr, _, errs) =>
            {
                bool mcMotOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("_scheduledMotion", out int offMcMotion, errs);
                bool mcDtOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("_scheduledDeltaTime", out int offMcDt, errs);
                return mcPlayerOk && mcMotOk && mcDtOk
                    && NativeSimd.perfopt_motion_hook_install(
                        (nuint)playerLatePtr, MotionScanStart, MotionScanEnd, offMcPlayer, offMcMotion, offMcDt) != 0;
            },
            $"DirectApplyMotion x64 call-site mismatch in Player.LateUpdate [0x{MotionScanStart:X}..0x{MotionScanEnd:X}]",
            errors))
        {
            NativeSimd.perfopt_motion_hook_set_skip_combat(_motionSkipCombat ? 1 : 0);
        }

        // 4) EFT.Player.VisualPass() 18B prologue
        _vpassSlot.InstallPrologue(
            typeof(Player),
            nameof(Player.VisualPass),
            Type.EmptyTypes,
            (vpassPtr, _, _) => NativeSimd.perfopt_vpass_hook_install((nuint)vpassPtr) != 0,
            "VisualPass 18B prologue x64 signature mismatch in Player.VisualPass",
            errors);

        // 5) static EFT.Player.EnqueueLocalSceneIkPlayer(Player, float) 6B prologue
        _ikBatchSlot.InstallPrologue(
            typeof(Player),
            nameof(Player.EnqueueLocalSceneIkPlayer),
            new[] { typeof(Player), typeof(float) },
            (ikEnqueuePtr, _, _) => NativeSimd.perfopt_ik_batch_hook_install((nuint)ikEnqueuePtr) != 0,
            "EnqueueLocalSceneIkPlayer 6B prologue x64 signature mismatch",
            errors);

        // 6) instance EFT.Player.FBBIKUpdate(float) 13B prologue
        _fbbikSlot.InstallPrologue(
            typeof(Player),
            nameof(Player.FBBIKUpdate),
            new[] { typeof(float) },
            (fbbikPtr, _, _) => NativeSimd.perfopt_fbbik_hook_install((nuint)fbbikPtr) != 0,
            "FBBIKUpdate 13B prologue x64 signature mismatch",
            errors);

        // 7) EFT.MovementContext.LimitMotionXZ(ref Vector3, float, float) 11B prologue AI strider
        _limitMotionSlot.InstallPrologue(
            typeof(MovementContext),
            nameof(MovementContext.LimitMotionXZ),
            new[] { typeof(Vector3).MakeByRefType(), typeof(float), typeof(float) },
            (limitMotionPtr, _, errs) =>
            {
                bool pomOk = Il2CppLookup.TryGetFieldOffset<Player>(nameof(Player.POM), out int offPlayerOverlapMgr, errs);
                bool proneOk = Il2CppLookup.TryGetFieldOffset<global::PlayerOverlapManager>("_lastSetCollider", out int offOvmgrProneCollider, errs);
                if (!mcPlayerOk || !pomOk || !proneOk) return false;
                nuint lmSite = 0;
                bool ok = NativeSimd.perfopt_install_limit_motion_hook(
                    (nuint)limitMotionPtr,
                    offMcPlayer,
                    MovementContextVelocityOffset,
                    offPlayerOverlapMgr,
                    offOvmgrProneCollider,
                    &lmSite) != 0;
                _limitMotionSite = lmSite;
                return ok;
            },
            "LimitMotionXZ 11B prologue/offset signature mismatch",
            errors);

        // 8) EFT.Player.ArmsLateUpdate(float) 10B prologue AI strider
        _armsLateSlot.InstallPrologue(
            typeof(Player),
            nameof(Player.ArmsLateUpdate),
            new[] { typeof(float) },
            (armsLatePtr, _, _) => NativeSimd.perfopt_arms_late_hook_install((nuint)armsLatePtr) != 0,
            "ArmsLateUpdate 10B prologue x64 signature mismatch",
            errors);

        bool sdShootingOk = Il2CppLookup.TryGetFieldOffset<global::ShootData>("Shooting", out int offSdShooting, null);
        NativeSimd.perfopt_bot_late_set_shoot_offset((sdShootingOk && offSdShooting > 0) ? offSdShooting : -1);
        NativeSimd.perfopt_bot_late_set_bounded_combat(_boundedCombatCadence ? 1 : 0);
        _userEnabled = _userEnabled && AnyHookInstalled;
        ApplySubHookEnableFlags(PerfOptFrameDriver.IsInRaid);
        Hooks.FinalizeInstall(errors);

        GetWovStats(out _, out _, out _, out nuint wovSite);
        GetTrigStats(out _, out _, out _, out nuint trigSite);
        GetMotionStats(out _, out _, out _, out _, out nuint motionSite);
        GetVPassStats(out _, out _, out _, out nuint vpassSite);
        GetIkBatchStats(out _, out _, out _, out nuint ikSite);
        GetFbbikStats(out _, out _, out _, out nuint fbbikSite);
        GetArmsLateStats(out _, out _, out _, out nuint armsSite);
        if (IsHealthy)
        {
            Plugin.Log?.LogInfo($"[BotLateTickNativeOpt] Installed native x64 hooks (WOV=0x{wovSite:X}, Trig=0x{trigSite:X} LocalHalf={_trigLocalHalfRate} LocalStatic={(TrigLocalStaticReady ? TrigLocalStaticMaxAge.ToString() + "f" : "off")} AiStatic={(TrigLocalStaticReady ? TrigAiStaticMaxAge.ToString() + "f" : "off")} PlayerMc=+0x{_trigStaticPlayerMcOff:X}, Motion=0x{motionSite:X}, LimitMotion=0x{_limitMotionSite:X}, VPass=0x{vpassSite:X}, IkBatch=0x{ikSite:X}, Fbbik=0x{fbbikSite:X}, ArmsLate=0x{armsSite:X}, StrideVis={_strideVisibleWov}, SkipCombat={_skipCombatWov}, MotionSkipCbt={_motionSkipCombat}, Enabled={_userEnabled}).");
        }
        else
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [bot_late_tick] Failed native hook install ({Hooks.HealthDetail}).");
        }
    }

    internal static void SetRaidActive(bool inRaid)
    {
        if (inRaid)
        {
            Hooks.CheckRaidEnterLateYields();
        }
        else
        {
            NativeSimd.perfopt_bot_late_clear_bots();
        }
        ApplySubHookEnableFlags(inRaid);
    }

    public static void OnRaidExit()
    {
        NativeSimd.perfopt_bot_late_clear_bots();
    }

    public static void Shutdown()
    {
        Hooks.ShutdownAll();
        NativeSimd.perfopt_bot_late_clear_bots();
    }

    internal static void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        if (bypass)
        {
            NativeSimd.perfopt_bot_late_clear_bots();
        }
        ApplySubHookEnableFlags(PerfOptFrameDriver.IsInRaid);
    }

    internal static void SetRemotePeersActive(bool active)
    {
        if (_remotePeersActive == active) return;
        _remotePeersActive = active;
        _motionSlot.SetGate(_userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid && _motionUserEnabled && !_remotePeersActive);
    }

    private static void ApplySubHookEnableFlags(bool inRaid)
    {
        bool active = _userEnabled && !_presetBypass && inRaid;
        _wovSlot.SetGate(active);
        _trigSlot.SetGate(active && _trigUserEnabled);
        _motionSlot.SetGate(active && _motionUserEnabled && !_remotePeersActive);
        _vpassSlot.SetGate(active && _vpassUserEnabled);
        _ikBatchSlot.SetGate(active && _ikBatchUserEnabled);
        _fbbikSlot.SetGate(active && _fbbikUserEnabled);
        _limitMotionSlot.SetGate(active && _limitMotionUserEnabled);
        _armsLateSlot.SetGate(active && _armsLateUserEnabled);
    }

    /// <summary>
    /// `EFT.Player.get_MovementContext()` is a 5-byte field read (`48 8B 41 disp8 C3` = `mov rax,[rcx+disp8]; ret`).
    /// Parses and validates the prologue so the `Player -> MovementContext` offset is derived from the live binary
    /// instead of a hardcoded constant; returns false on any mismatch (static gate stays disabled, half-rate unaffected).
    /// </summary>
    internal static bool TryResolvePlayerMovementContextOffset(out int offset, List<string> errors)
    {
        offset = 0;
        if (!Il2CppLookup.TryGetDirectMethod(
                typeof(Player), "get_MovementContext", Type.EmptyTypes, out _, out IntPtr getterPtr, errors)
            || getterPtr == IntPtr.Zero)
        {
            return false;
        }
        byte[] prologue = new byte[5];
        Marshal.Copy(getterPtr, prologue, 0, 5);
        if (prologue[0] != RexW || prologue[1] != MovR64Rm64Opcode || prologue[2] != ModRmRaxFromRcxDisp8 || prologue[4] != RetNearOpcode)
        {
            errors?.Add($"Player.get_MovementContext prologue mismatch: {BitConverter.ToString(prologue)}");
            return false;
        }
        offset = (sbyte)prologue[3];
        if (offset <= 0)
        {
            errors?.Add($"Player.get_MovementContext disp8 out of range: {offset}");
            return false;
        }
        return true;
    }
}
