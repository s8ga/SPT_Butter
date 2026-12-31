using System;
using System.Collections.Generic;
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

    private static bool _wovInstalled;
    private static bool _trigInstalled;
    private static bool _motionInstalled;
    private static bool _vpassInstalled;
    private static bool _ikBatchInstalled;
    private static bool _fbbikInstalled;
    private static bool _vpassYielded;
    private static bool _ikBatchYielded;
    private static bool _fbbikYielded;
    private static bool _limitMotionInstalled;
    private static bool _armsLateInstalled;
    private static volatile bool _userEnabled;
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
    private static string _healthDetail = "uninitialized";
    private static bool _wovCaveRegistered;
    private static bool _trigCaveRegistered;
    private static bool _motionCaveRegistered;
    private static bool _vpassCaveRegistered;
    private static bool _ikBatchCaveRegistered;
    private static bool _fbbikCaveRegistered;
    private static bool _limitMotionCaveRegistered;
    private static bool _armsLateCaveRegistered;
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
        _trigLocalStaticMaxAge = Math.Clamp(trigLocalStaticMaxAge, 0, 64);
        _trigAiStaticMaxAge = Math.Clamp(trigAiStaticMaxAge, 0, 120);

        var errors = new List<string>();

        // 1) FirearmController.ManualLateUpdate(float deltaTime) -> WeaponOverlapping vtable call
        bool fcOk = Il2CppLookup.TryGetDirectMethod(
            typeof(Player.FirearmController),
            nameof(Player.FirearmController.ManualLateUpdate),
            new[] { typeof(float) },
            out _,
            out IntPtr fcManualLatePtr,
            errors);

        bool fcPlayerOk = Il2CppLookup.TryGetFieldOffset<Player.FirearmController>(
            "_player", out int offFcPlayer, errors);

        if (fcOk && fcPlayerOk && fcManualLatePtr != IntPtr.Zero)
        {
            _wovInstalled = NativeSimd.perfopt_wov_hook_install(
                (nuint)fcManualLatePtr, WovScanStart, WovScanEnd, offFcPlayer) != 0;
            if (!_wovInstalled)
            {
                errors.Add($"WOV x64 vtable signature mismatch in ManualLateUpdate [0x{WovScanStart:X}..0x{WovScanEnd:X}]");
            }
        }

        // 2) EFT.Player.UpdateTriggerColliderSearcher(float deltaTime, bool isCloseToCamera)
        bool trigOk = Il2CppLookup.TryGetDirectMethod(
            typeof(Player),
            nameof(Player.UpdateTriggerColliderSearcher),
            new[] { typeof(float), typeof(bool) },
            out _,
            out IntPtr trigUpdatePtr,
            errors);

        if (trigOk && trigUpdatePtr != IntPtr.Zero)
        {
            _trigInstalled = NativeSimd.perfopt_trig_budget_hook_install((nuint)trigUpdatePtr) != 0;
            if (!_trigInstalled)
            {
                errors.Add("TriggerSearcher prologue x64 signature mismatch in UpdateTriggerColliderSearcher");
            }
        }

        // MovementContext.PreviousPosition is unpopulated (always 0,0,0) in live EFT 5.0 raids;
        // keep static-pose gating off so UpdateTriggerColliderSearcher runs at its 1/2 local & 1/4..1/16 AI cadence.
        _trigLocalStaticMaxAge = 0;
        _trigAiStaticMaxAge = 0;
        _trigStaticPlayerMcOff = 0;
        _trigStaticPosOff = 0;
        _trigStaticRotOff = 0;
        _trigStaticPoseOff = 0;
        if (_trigInstalled)
        {
            ApplyTrigLocalStatic();
            ApplyTrigAiStatic();
        }

        // 3) EFT.Player.LateUpdate() -> MovementContext.DirectApplyMotion
        bool lateOk = Il2CppLookup.TryGetDirectMethod(
            typeof(Player),
            nameof(Player.LateUpdate),
            Type.EmptyTypes,
            out _,
            out IntPtr playerLatePtr,
            errors);

        bool mcPlayerOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("_player", out int offMcPlayer, errors);
        bool mcMotOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("_scheduledMotion", out int offMcMotion, errors);
        bool mcDtOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("_scheduledDeltaTime", out int offMcDt, errors);

        if (lateOk && mcPlayerOk && mcMotOk && mcDtOk && playerLatePtr != IntPtr.Zero)
        {
            _motionInstalled = NativeSimd.perfopt_motion_hook_install(
                (nuint)playerLatePtr, MotionScanStart, MotionScanEnd, offMcPlayer, offMcMotion, offMcDt) != 0;
            if (!_motionInstalled)
            {
                errors.Add($"DirectApplyMotion x64 call-site mismatch in Player.LateUpdate [0x{MotionScanStart:X}..0x{MotionScanEnd:X}]");
            }
        }

        // 4) EFT.Player.VisualPass() 18B prologue
        _vpassYielded = false;
        if (Il2CppLookup.IsHarmonyPatched(typeof(Player), nameof(Player.VisualPass), Type.EmptyTypes, out string vpassOwners))
        {
            _vpassYielded = true;
            Il2CppLookup.RecordYieldedSubHook("Player.VisualPass", vpassOwners);
        }
        else
        {
            bool vpassOk = Il2CppLookup.TryGetDirectMethod(
                typeof(Player),
                nameof(Player.VisualPass),
                Type.EmptyTypes,
                out _,
                out IntPtr vpassPtr,
                errors);

            if (vpassOk && vpassPtr != IntPtr.Zero)
            {
                _vpassInstalled = NativeSimd.perfopt_vpass_hook_install((nuint)vpassPtr) != 0;
                if (!_vpassInstalled)
                {
                    errors.Add("VisualPass 18B prologue x64 signature mismatch in Player.VisualPass");
                }
            }
        }

        // 5) static EFT.Player.EnqueueLocalSceneIkPlayer(Player, float) 6B prologue
        _ikBatchYielded = false;
        if (Il2CppLookup.IsHarmonyPatched(typeof(Player), nameof(Player.EnqueueLocalSceneIkPlayer), new[] { typeof(Player), typeof(float) }, out string ikOwners))
        {
            _ikBatchYielded = true;
            Il2CppLookup.RecordYieldedSubHook("Player.EnqueueLocalSceneIkPlayer", ikOwners);
        }
        else
        {
            bool ikOk = Il2CppLookup.TryGetDirectMethod(
                typeof(Player),
                nameof(Player.EnqueueLocalSceneIkPlayer),
                new[] { typeof(Player), typeof(float) },
                out _,
                out IntPtr ikEnqueuePtr,
                errors);

            if (ikOk && ikEnqueuePtr != IntPtr.Zero)
            {
                _ikBatchInstalled = NativeSimd.perfopt_ik_batch_hook_install((nuint)ikEnqueuePtr) != 0;
                if (!_ikBatchInstalled)
                {
                    errors.Add("EnqueueLocalSceneIkPlayer 6B prologue x64 signature mismatch");
                }
            }
        }

        // 6) instance EFT.Player.FBBIKUpdate(float) 13B prologue
        _fbbikYielded = false;
        if (Il2CppLookup.IsHarmonyPatched(typeof(Player), nameof(Player.FBBIKUpdate), new[] { typeof(float) }, out string fbbikOwners))
        {
            _fbbikYielded = true;
            Il2CppLookup.RecordYieldedSubHook("Player.FBBIKUpdate", fbbikOwners);
        }
        else
        {
            bool fbbikOk = Il2CppLookup.TryGetDirectMethod(
                typeof(Player),
                nameof(Player.FBBIKUpdate),
                new[] { typeof(float) },
                out _,
                out IntPtr fbbikPtr,
                errors);

            if (fbbikOk && fbbikPtr != IntPtr.Zero)
            {
                _fbbikInstalled = NativeSimd.perfopt_fbbik_hook_install((nuint)fbbikPtr) != 0;
                if (!_fbbikInstalled)
                {
                    errors.Add("FBBIKUpdate 13B prologue x64 signature mismatch");
                }
            }
        }

        // 7) EFT.MovementContext.LimitMotionXZ(ref Vector3, float, float) 11B prologue AI strider
        bool lmOk = Il2CppLookup.TryGetDirectMethod(
            typeof(MovementContext),
            nameof(MovementContext.LimitMotionXZ),
            new[] { typeof(Vector3).MakeByRefType(), typeof(float), typeof(float) },
            out _,
            out IntPtr limitMotionPtr,
            errors);

        bool pomOk = Il2CppLookup.TryGetFieldOffset<Player>(
            nameof(Player.POM), out int offPlayerOverlapMgr, errors);
        bool proneOk = Il2CppLookup.TryGetFieldOffset<global::PlayerOverlapManager>(
            "_lastSetCollider", out int offOvmgrProneCollider, errors);

        if (lmOk && mcPlayerOk && pomOk && proneOk && limitMotionPtr != IntPtr.Zero)
        {
            nuint lmSite = 0;
            _limitMotionInstalled = NativeSimd.perfopt_install_limit_motion_hook(
                (nuint)limitMotionPtr,
                offMcPlayer,
                MovementContextVelocityOffset,
                offPlayerOverlapMgr,
                offOvmgrProneCollider,
                &lmSite) != 0;
            _limitMotionSite = lmSite;
            if (!_limitMotionInstalled)
            {
                errors.Add("LimitMotionXZ 11B prologue/offset signature mismatch");
            }
        }

        // 8) EFT.Player.ArmsLateUpdate(float) 10B prologue AI strider
        bool armsOk = Il2CppLookup.TryGetDirectMethod(
            typeof(Player),
            nameof(Player.ArmsLateUpdate),
            new[] { typeof(float) },
            out _,
            out IntPtr armsLatePtr,
            errors);

        if (armsOk && armsLatePtr != IntPtr.Zero)
        {
            _armsLateInstalled = NativeSimd.perfopt_arms_late_hook_install((nuint)armsLatePtr) != 0;
            if (!_armsLateInstalled)
            {
                errors.Add("ArmsLateUpdate 10B prologue x64 signature mismatch");
            }
        }

        if (_wovInstalled)
        {
            NativeSimd.perfopt_wov_hook_set_skip_combat(skipCombatWeaponOverlap ? 1 : 0);
            NativeSimd.perfopt_wov_hook_set_stride_visible(strideVisibleWov ? 1 : 0);
        }
        if (_trigInstalled)
        {
            NativeSimd.perfopt_trig_budget_hook_set_local_half_rate(trigLocalHalfRate ? 1 : 0);
        }
        if (_motionInstalled)
        {
            NativeSimd.perfopt_motion_hook_set_skip_combat(motionSkipCombat ? 1 : 0);
        }
        bool sdShootingOk = Il2CppLookup.TryGetFieldOffset<global::ShootData>("Shooting", out int offSdShooting, null);
        NativeSimd.perfopt_bot_late_set_shoot_offset((sdShootingOk && offSdShooting > 0) ? offSdShooting : -1);
        _trigUserEnabled = trigBudgetEnabled;
        _motionUserEnabled = motionBudgetEnabled;
        _vpassUserEnabled = visualPassBudgetEnabled;
        _ikBatchUserEnabled = ikBatchBudgetEnabled;
        _fbbikUserEnabled = fbbikBudgetEnabled;
        _limitMotionUserEnabled = limitMotionBudgetEnabled;
        _armsLateUserEnabled = armsLateBudgetEnabled;
        NativeSimd.perfopt_bot_late_set_bounded_combat(boundedCombatCadence ? 1 : 0);
        Enabled = initialEnabled && (_wovInstalled || _trigInstalled || _motionInstalled || _vpassInstalled || _ikBatchInstalled || _fbbikInstalled || _limitMotionInstalled || _armsLateInstalled);
        TryRegisterCodeCavesWithTelemetry();

        _healthDetail = IsHealthy ? "ok" : string.Join("; ", errors);
        GetWovStats(out _, out _, out _, out nuint wovSite);
        GetTrigStats(out _, out _, out _, out nuint trigSite);
        GetMotionStats(out _, out _, out _, out _, out nuint motionSite);
        GetVPassStats(out _, out _, out _, out nuint vpassSite);
        GetIkBatchStats(out _, out _, out _, out nuint ikSite);
        GetFbbikStats(out _, out _, out _, out nuint fbbikSite);
        GetArmsLateStats(out _, out _, out _, out nuint armsSite);
        if (IsHealthy)
        {
            Plugin.Log?.LogInfo($"[BotLateTickNativeOpt] Installed native x64 hooks (WOV=0x{wovSite:X}, Trig=0x{trigSite:X} LocalHalf={trigLocalHalfRate} LocalStatic={(TrigLocalStaticReady ? TrigLocalStaticMaxAge.ToString() + "f" : "off")} AiStatic={(TrigLocalStaticReady ? TrigAiStaticMaxAge.ToString() + "f" : "off")} PlayerMc=+0x{_trigStaticPlayerMcOff:X}, Motion=0x{motionSite:X}, LimitMotion=0x{_limitMotionSite:X}, VPass=0x{vpassSite:X}, IkBatch=0x{ikSite:X}, Fbbik=0x{fbbikSite:X}, ArmsLate=0x{armsSite:X}, StrideVis={strideVisibleWov}, SkipCombat={skipCombatWeaponOverlap}, MotionSkipCbt={motionSkipCombat}, Enabled={initialEnabled}).");
        }
        else
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [bot_late_tick] Failed native hook install ({_healthDetail}).");
        }
    }

    internal static void SetRaidActive(bool inRaid)
    {
        if (!inRaid) NativeSimd.perfopt_bot_late_clear_bots();
        ApplySubHookEnableFlags(inRaid);
    }

    public static void OnRaidExit()
    {
        NativeSimd.perfopt_bot_late_clear_bots();
    }

    public static void Shutdown()
    {
        if (_armsLateInstalled)
        {
            NativeSimd.perfopt_arms_late_hook_uninstall();
            _armsLateInstalled = false;
        }
        if (_limitMotionInstalled)
        {
            NativeSimd.perfopt_uninstall_limit_motion_hook();
            _limitMotionInstalled = false;
        }
        if (_fbbikInstalled)
        {
            NativeSimd.perfopt_fbbik_hook_uninstall();
            _fbbikInstalled = false;
        }
        if (_ikBatchInstalled)
        {
            NativeSimd.perfopt_ik_batch_hook_uninstall();
            _ikBatchInstalled = false;
        }
        if (_vpassInstalled)
        {
            NativeSimd.perfopt_vpass_hook_uninstall();
            _vpassInstalled = false;
        }
        if (_motionInstalled)
        {
            NativeSimd.perfopt_motion_hook_uninstall();
            _motionInstalled = false;
        }
        if (_trigInstalled)
        {
            NativeSimd.perfopt_trig_budget_hook_uninstall();
            _trigInstalled = false;
        }
        if (_wovInstalled)
        {
            NativeSimd.perfopt_wov_hook_uninstall();
            _wovInstalled = false;
        }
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
        if (_motionInstalled)
        {
            NativeSimd.perfopt_motion_hook_set_enabled((_userEnabled && !_presetBypass && PerfOptFrameDriver.IsInRaid && _motionUserEnabled && !_remotePeersActive) ? 1 : 0);
        }
    }

    private static void ApplySubHookEnableFlags(bool inRaid)
    {
        bool active = _userEnabled && !_presetBypass && inRaid;
        if (_wovInstalled) NativeSimd.perfopt_wov_hook_set_enabled(active ? 1 : 0);
        if (_trigInstalled) NativeSimd.perfopt_trig_budget_hook_set_enabled((active && _trigUserEnabled) ? 1 : 0);
        if (_motionInstalled) NativeSimd.perfopt_motion_hook_set_enabled((active && _motionUserEnabled && !_remotePeersActive) ? 1 : 0);
        if (_vpassInstalled) NativeSimd.perfopt_vpass_hook_set_enabled((active && _vpassUserEnabled) ? 1 : 0);
        if (_ikBatchInstalled) NativeSimd.perfopt_ik_batch_hook_set_enabled((active && _ikBatchUserEnabled) ? 1 : 0);
        if (_fbbikInstalled) NativeSimd.perfopt_fbbik_hook_set_enabled((active && _fbbikUserEnabled) ? 1 : 0);
        if (_limitMotionInstalled) NativeSimd.perfopt_set_limit_motion_enabled((active && _limitMotionUserEnabled) ? 1 : 0);
        if (_armsLateInstalled) NativeSimd.perfopt_arms_late_hook_set_enabled((active && _armsLateUserEnabled) ? 1 : 0);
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
