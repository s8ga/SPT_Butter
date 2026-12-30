using System;
using System.Collections.Generic;
using System.Reflection;
using System.Threading;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using SPTushonka.Reflection.Patching;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 11A + 12.1 (`A-2`): Event-driven `Behaviour.enabled` state gating for stationary
/// weapon ammo belts (`MgBelt`). Disables `MgBelt` MonoBehaviour + physics when idle (`!_on &amp;&amp; !_termination`)
/// via `Init` / raid scan / `set_On(bool)` without per-frame HarmonyX `LateUpdate` transitions, and restores
/// `enabled = true` immediately on `set_On(true)`, module disable, or raid exit.
/// </summary>
internal static unsafe class MgBeltOpt
{
    private sealed class BeltEntry
    {
        public MgBelt Belt;
        public Vector3 CachedPos;
        public float NextPosRefreshTime;
        public bool IsActive;
        public bool DisabledIdle;
        public bool SuppressedPhysics;
    }

    private const float PosRefreshIntervalSec = 0.35f;

    private static readonly Dictionary<IntPtr, BeltEntry> TrackedBelts = new(32);
    private static readonly List<BeltEntry> BeltList = new(32);
    private static readonly List<BeltEntry> ActiveBelts = new(8);

    private static int _offOn = -1;
    private static int _offTermination = -1;
    private static int _offTerminateTimer = -1;
    private static int _offIsVisible = -1;
    private static int _offPhysicsRegistered = -1;
    private static bool _offsetsValid;

    private static InitPatch _initPatch;
    private static SetOnPatch _setOnPatch;
    private static volatile bool _enabled = true;
    private static bool _isHealthy;
    private static string _healthDetail = "uninitialized";

    private static float _maxDist = 0.0f; // 0 = AutoPixel (P_11-scaled)
    private static float _maxDistSq = 45.0f * 45.0f;

    private static int _scanStage;

    private static long _idleDisabled;
    private static long _activeCulled;
    private static long _activeExecuted;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool Enabled
    {
        get => _enabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            if (!value)
            {
                RestoreAllSuppressed();
            }
            else if (PerfOptFrameDriver.IsInRaid)
            {
                if (BeltList.Count == 0)
                {
                    _scanStage = 0;
                }
                int frame = PerfOptFrameDriver.CurrentFrame;
                for (int i = 0; i < BeltList.Count; i++)
                {
                    ApplyBeltState(BeltList[i], frame);
                }
            }
        }
    }

    public static float MaxDist
    {
        get => _maxDist;
        set
        {
            float clamped = (value <= 0.0f) ? 0.0f : Math.Clamp(value, 10.0f, 200.0f);
            _maxDist = clamped;
            if (clamped > 0.0f) _maxDistSq = clamped * clamped;
        }
    }

    private static float GetEffectiveMaxDistSq()
    {
        if (_maxDist > 0.0f) return _maxDistSq;
        float effDist = Math.Clamp(0.066f * PerfOptFrameDriver.EffectiveMaxPxScale, 25.0f, 200.0f);
        return effDist * effDist;
    }

    public static bool IsHealthy => _isHealthy;
    public static string HealthDetail => _healthDetail;
    public static long IdleSkipped => Volatile.Read(ref _idleDisabled);
    public static long CulledCalls => Volatile.Read(ref _activeCulled);
    public static long ExecutedCalls => Volatile.Read(ref _activeExecuted);

    public static double CullPct
    {
        get
        {
            long skip = IdleSkipped + CulledCalls;
            long total = skip + ExecutedCalls;
            return total > 0 ? Math.Round(100.0 * skip / total, 2) : 0.0;
        }
    }

    public static void Initialize(bool initialEnabled, float maxDist)
    {
        MaxDist = maxDist;
        var errors = new List<string>();
        bool fieldsOk =
            Il2CppLookup.TryGetFieldOffset<global::MgBelt>("_on", out _offOn, errors)
            & Il2CppLookup.TryGetFieldOffset<global::MgBelt>("_termination", out _offTermination, errors)
            & Il2CppLookup.TryGetFieldOffset<global::MgBelt>("_terminateTimer", out _offTerminateTimer, errors)
            & Il2CppLookup.TryGetFieldOffset<global::MgBelt>("_isVisible", out _offIsVisible, errors)
            & Il2CppLookup.TryGetFieldOffset<global::MgBelt>("_physicsAlreadyRegistered", out _offPhysicsRegistered, errors);

        _offsetsValid = fieldsOk;
        string initErr = null;
        string setOnErr = null;
        bool initOk = fieldsOk && PatchHelper.TryEnable(ref _initPatch, "mg_belt_opt", out initErr);
        bool setOnOk = fieldsOk && PatchHelper.TryEnable(ref _setOnPatch, "mg_belt_opt", out setOnErr);
        if (fieldsOk && !initOk && !string.IsNullOrEmpty(initErr)) errors.Add(initErr);
        if (fieldsOk && !setOnOk && !string.IsNullOrEmpty(setOnErr)) errors.Add(setOnErr);

        _isHealthy = _offsetsValid && _initPatch != null && _setOnPatch != null;
        _healthDetail = _isHealthy ? "ok" : (errors.Count > 0 ? string.Join("; ", errors) : "MgBelt patches failed");
        _enabled = initialEnabled && _isHealthy;
    }

    public static void OnRaidUpdate(int frame)
    {
        if (!_enabled || !_offsetsValid) return;

        if (_scanStage == 0)
        {
            if (BeltList.Count == 0)
            {
                ScanSceneBelts(frame);
            }
            _scanStage = 1;
        }

        if (ActiveBelts.Count == 0)
        {
            return;
        }

        bool hasCam = PerfOptFrameDriver.HasCamera;
        Vector3 camPos = PerfOptFrameDriver.CameraPosition;
        float nowTime = Time.unscaledTime;
        float effMaxDistSq = GetEffectiveMaxDistSq();

        for (int i = ActiveBelts.Count - 1; i >= 0; i--)
        {
            BeltEntry entry = ActiveBelts[i];
            global::MgBelt belt = entry.Belt;
            if (belt == null)
            {
                entry.IsActive = false;
                ActiveBelts.RemoveAt(i);
                continue;
            }

            IntPtr ptr = belt.Pointer;
            if (ptr == IntPtr.Zero)
            {
                entry.IsActive = false;
                ActiveBelts.RemoveAt(i);
                continue;
            }

            try
            {
                var uo = belt.TryCast<UnityEngine.Object>();
                if (uo == null || !uo)
                {
                    entry.IsActive = false;
                    ActiveBelts.RemoveAt(i);
                    continue;
                }
            }
            catch
            {
                entry.IsActive = false;
                ActiveBelts.RemoveAt(i);
                continue;
            }

            byte on = *(byte*)((byte*)ptr + _offOn);
            byte term = *(byte*)((byte*)ptr + _offTermination);
            byte physReg = *(byte*)((byte*)ptr + _offPhysicsRegistered);

            // Disable the belt MonoBehaviour and physics parts when neither active (_on) nor terminating (_termination).
            if (on == 0 && term == 0)
            {
                if (belt.enabled) belt.enabled = false;
                entry.DisabledIdle = true;
                if (physReg != 0)
                {
                    belt.SetPhysicsPartsEnabled(false);
                    entry.SuppressedPhysics = true;
                }
                entry.IsActive = false;
                ActiveBelts.RemoveAt(i);
                _idleDisabled++;
                continue;
            }

            if (nowTime >= entry.NextPosRefreshTime)
            {
                try
                {
                    entry.CachedPos = belt.transform.position;
                }
                catch { }
                entry.NextPosRefreshTime = nowTime + PosRefreshIntervalSec;
            }

            byte isVis = *(byte*)((byte*)ptr + _offIsVisible);
            bool shouldCull = isVis == 0;
            if (!shouldCull && hasCam)
            {
                float dx = entry.CachedPos.x - camPos.x;
                float dy = entry.CachedPos.y - camPos.y;
                float dz = entry.CachedPos.z - camPos.z;
                if ((dx * dx + dy * dy + dz * dz) > effMaxDistSq)
                {
                    shouldCull = true;
                }
            }

            if (shouldCull)
            {
                if (term != 0 && Time.time > *(float*)((byte*)ptr + _offTerminateTimer))
                {
                    *(byte*)((byte*)ptr + _offTermination) = 0;
                }
                if (belt.enabled) belt.enabled = false;
                entry.DisabledIdle = false;
                if (physReg != 0)
                {
                    belt.SetPhysicsPartsEnabled(false);
                    entry.SuppressedPhysics = true;
                }
                _activeCulled++;
            }
            else
            {
                if (!belt.enabled) belt.enabled = true;
                entry.DisabledIdle = false;
                if (entry.SuppressedPhysics)
                {
                    entry.SuppressedPhysics = false;
                    if (on != 0 && physReg == 0)
                    {
                        belt.SetPhysicsPartsEnabled(true);
                    }
                }
                _activeExecuted++;
            }
        }
    }

    private static void ScanSceneBelts(int frame)
    {
        try
        {
            var found = UnityEngine.Object.FindObjectsByType<global::MgBelt>(FindObjectsInactive.Exclude, FindObjectsSortMode.None);
            if (found == null) return;
            for (int i = 0; i < found.Length; i++)
            {
                global::MgBelt belt = found[i];
                if (belt == null || belt.Pointer == IntPtr.Zero) continue;
                BeltEntry entry = GetOrRegisterBelt(belt);
                ApplyBeltState(entry, frame);
            }
        }
        catch { }
    }

    private static BeltEntry GetOrRegisterBelt(global::MgBelt belt)
    {
        IntPtr ptr = belt.Pointer;
        if (!TrackedBelts.TryGetValue(ptr, out BeltEntry entry))
        {
            entry = new BeltEntry
            {
                Belt = belt,
                NextPosRefreshTime = -1000.0f
            };
            TrackedBelts[ptr] = entry;
            BeltList.Add(entry);
        }
        else
        {
            entry.Belt = belt;
        }
        return entry;
    }

    private static void ApplyBeltState(BeltEntry entry, int frame)
    {
        global::MgBelt belt = entry?.Belt;
        if (belt == null || belt.Pointer == IntPtr.Zero || !_offsetsValid) return;

        IntPtr ptr = belt.Pointer;
        byte on = *(byte*)((byte*)ptr + _offOn);
        byte term = *(byte*)((byte*)ptr + _offTermination);
        byte physReg = *(byte*)((byte*)ptr + _offPhysicsRegistered);

        if (!_enabled)
        {
            if (entry.DisabledIdle || !belt.enabled) belt.enabled = true;
            entry.DisabledIdle = false;
            return;
        }

        if (on == 0 && term == 0)
        {
            if (belt.enabled) belt.enabled = false;
            if (!entry.DisabledIdle) _idleDisabled++;
            entry.DisabledIdle = true;
            if (physReg != 0)
            {
                belt.SetPhysicsPartsEnabled(false);
                entry.SuppressedPhysics = true;
            }
            if (entry.IsActive)
            {
                entry.IsActive = false;
                ActiveBelts.Remove(entry);
            }
        }
        else
        {
            entry.DisabledIdle = false;
            if (!belt.enabled) belt.enabled = true;
            if (!entry.IsActive)
            {
                entry.IsActive = true;
                entry.NextPosRefreshTime = Math.Min(entry.NextPosRefreshTime, Time.unscaledTime);
                ActiveBelts.Add(entry);
            }
        }
    }

    public static void OnRaidExit()
    {
        RestoreAllSuppressed();
        TrackedBelts.Clear();
        BeltList.Clear();
        ActiveBelts.Clear();
        _scanStage = 0;
    }

    public static void Shutdown()
    {
        _enabled = false;
        OnRaidExit();
        PatchHelper.SafeDisable(ref _setOnPatch);
        PatchHelper.SafeDisable(ref _initPatch);
    }

    private static void RestoreAllSuppressed()
    {
        for (int i = 0; i < BeltList.Count; i++)
        {
            BeltEntry entry = BeltList[i];
            if (entry.Belt == null) continue;
            bool wasChanged = entry.DisabledIdle || entry.SuppressedPhysics || entry.IsActive;
            entry.DisabledIdle = false;
            entry.IsActive = false;
            if (!wasChanged) continue;

            try
            {
                var uo = entry.Belt.TryCast<UnityEngine.Object>();
                if (uo == null || !uo) continue;

                if (!entry.Belt.enabled) entry.Belt.enabled = true;
                if (entry.SuppressedPhysics)
                {
                    entry.SuppressedPhysics = false;
                    IntPtr ptr = entry.Belt.Pointer;
                    if (ptr != IntPtr.Zero && *(byte*)((byte*)ptr + _offOn) != 0)
                    {
                        entry.Belt.SetPhysicsPartsEnabled(true);
                    }
                }
            }
            catch { }
        }
        ActiveBelts.Clear();
    }

    private sealed class InitPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(global::MgBelt).GetMethod(
                nameof(global::MgBelt.Init),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                Type.EmptyTypes,
                null);

        [PatchPostfix]
        private static void Postfix(global::MgBelt __instance)
        {
            if (!_offsetsValid || __instance == null || __instance.Pointer == IntPtr.Zero) return;
            BeltEntry entry = GetOrRegisterBelt(__instance);
            if (_enabled && PerfOptFrameDriver.IsInRaid)
            {
                ApplyBeltState(entry, PerfOptFrameDriver.CurrentFrame);
            }
        }
    }

    /// <summary>Tracks <c>MgBelt.SetOn</c> active state transitions so <c>LateUpdate</c> can skip dormant belts.</summary>
    private sealed class SetOnPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(global::MgBelt).GetMethod(
                "set_On",
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[] { typeof(bool) },
                null);

        [PatchPostfix]
        private static void Postfix(global::MgBelt __instance, bool value)
        {
            if (!_offsetsValid || __instance == null || __instance.Pointer == IntPtr.Zero) return;
            BeltEntry entry = GetOrRegisterBelt(__instance);
            if (!_enabled)
            {
                if (!__instance.enabled) __instance.enabled = true;
                return;
            }

            if (value)
            {
                entry.DisabledIdle = false;
                if (!__instance.enabled) __instance.enabled = true;
                if (!entry.IsActive)
                {
                    entry.IsActive = true;
                    ActiveBelts.Add(entry);
                }
            }
            else if (!entry.IsActive)
            {
                entry.IsActive = true;
                ActiveBelts.Add(entry);
            }
        }
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "mg_belt_opt";
        public bool Enabled { get => MgBeltOpt.Enabled; set => MgBeltOpt.Enabled = value; }
        public bool IsHealthy => MgBeltOpt.IsHealthy;
        public string HealthDetail => MgBeltOpt.HealthDetail;
        public void OnRaidUpdate(int frame) => MgBeltOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => MgBeltOpt.OnRaidExit();
        public void Shutdown() => MgBeltOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:MgBeltOpt.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindFloat("perfopt:MgBeltOpt.MaxDist", () => MaxDist, v => MaxDist = v);
        }

        public object CaptureSnapshot() => new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            max_dist_cfg = MaxDist,
            effective_max_dist = Math.Round(MathF.Sqrt(GetEffectiveMaxDistSq()), 1),
            tracked_belts = TrackedBelts.Count,
            active_belts = ActiveBelts.Count,
            idle_disabled = IdleSkipped,
            idle_skipped = IdleSkipped,
            culled_calls = CulledCalls,
            executed_calls = ExecutedCalls,
            cull_pct = CullPct
        };
    }
}
