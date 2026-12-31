using System;
using System.Collections.Generic;
using System.Reflection;
using System.Threading;
using RenderStackStructure.GlobalReflectionStructure;
using SPT_Butter.Core;
using SPTushonka.Reflection.Patching;

namespace SPT_Butter.Modules;

/// <summary>
/// Enforces a minimum <c>_renderDelay</c> on <c>GlobalReflection._profile</c> during <c>LateUpdate</c> after warmup.
/// </summary>
internal static class GlobalReflectionOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();
    private static bool _isHealthy;
    private static string _healthDetail = "uninitialized";
    private sealed class ReflectionState
    {
        public float OriginalDelay;
        public int WarmupFrames;
        public bool Overridden;
        public WeakReference<GlobalReflection> InstanceRef;
    }

    private const int WarmupFrameCount = 6;
    private static readonly Dictionary<IntPtr, ReflectionState> States = new(4);
    private static LateUpdatePatch _patch;
    private static volatile bool _enabled;
    private static float _delaySec = 1.0f;
    private static volatile float _observedOriginalDelay = -1f;
    private static long _throttledFrames;

    public static bool Enabled
    {
        get => _enabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            SyncPatchState();
        }
    }

    public static float DelaySec
    {
        get => _delaySec;
        set
        {
            float clamped = value < 0f ? 0f : (value > 5f ? 5f : value);
            if (Math.Abs(_delaySec - clamped) <= 0.0001f) return;
            _delaySec = clamped;
            SyncPatchState();
        }
    }

    public static int TrackedInstances => States.Count;
    public static float OriginalDelay => _observedOriginalDelay;
    public static long ThrottledFrames => Volatile.Read(ref _throttledFrames);

    public static void Initialize(bool initialEnabled, float delaySec)
    {
        _delaySec = delaySec < 0f ? 0f : (delaySec > 5f ? 5f : delaySec);
        _enabled = initialEnabled;
        SyncPatchState();
    }

    private static void SyncPatchState()
    {
        bool needPatch = _enabled && _delaySec > 1.001f;
        if (needPatch)
        {
            if (_patch == null)
            {
                _isHealthy = PatchHelper.TryEnable(ref _patch, "global_reflection", out string err);
                _healthDetail = _isHealthy ? "ok" : err;
                if (!_isHealthy) _enabled = false;
            }
            else
            {
                _isHealthy = true;
                _healthDetail = "ok";
            }
        }
        else
        {
            if (_patch != null)
            {
                RestoreAll();
                PatchHelper.SafeDisable(ref _patch);
            }
            _isHealthy = true;
            _healthDetail = _enabled ? "idle_default_1s" : "disabled";
        }
    }

    public static void OnRaidExit()
    {
        RestoreAll();
        States.Clear();
    }

    public static void Shutdown()
    {
        _enabled = false;
        RestoreAll();
        States.Clear();
        PatchHelper.SafeDisable(ref _patch);
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "global_reflection";
        public bool Enabled { get => GlobalReflectionOpt.Enabled; set => GlobalReflectionOpt.Enabled = value; }
        public bool IsHealthy => _isHealthy;
        public string HealthDetail => _healthDetail;
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => GlobalReflectionOpt.OnRaidExit();
        public void Shutdown() => GlobalReflectionOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:GlobalReflection.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindFloat("perfopt:GlobalReflection.DelaySec", () => DelaySec, v => DelaySec = v);
        }

        public object CaptureSnapshot() => new
        {
            enabled = Enabled,
            healthy = _isHealthy,
            delay_sec = DelaySec,
            original_delay_sec = OriginalDelay,
            tracked_instances = TrackedInstances,
            throttled_frames = ThrottledFrames
        };
    }

    private static void RestoreAll()
    {
        foreach (var kv in States)
        {
            var st = kv.Value;
            if (!st.Overridden) continue;
            if (st.InstanceRef != null && st.InstanceRef.TryGetTarget(out var inst) && inst != null)
            {
                try
                {
                    var profile = inst._profile;
                    if (profile != null)
                    {
                        profile._renderDelay = st.OriginalDelay;
                    }
                    st.Overridden = false;
                }
                catch { }
            }
        }
    }

    /// <summary>Applies the minimum <c>_delaySec</c> floor to <c>GlobalReflection._profile._renderDelay</c> after warmup and restores <c>OriginalDelay</c> when disabled.</summary>
    private sealed class LateUpdatePatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(GlobalReflection).GetMethod(
                nameof(GlobalReflection.LateUpdate),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);

        [PatchPrefix]
        private static void Prefix(GlobalReflection __instance)
        {
            if (PerfOptFrameDriver.IsHeadless || __instance == null) return;
            var profile = __instance._profile;
            if (profile == null) return;

            IntPtr ptr = __instance.Pointer;
            if (!States.TryGetValue(ptr, out var state))
            {
                if (States.Count >= 32)
                {
                    States.Clear();
                }
                _observedOriginalDelay = profile._renderDelay;
                state = new ReflectionState
                {
                    OriginalDelay = profile._renderDelay,
                    WarmupFrames = 0,
                    Overridden = false,
                    InstanceRef = new WeakReference<GlobalReflection>(__instance)
                };
                States[ptr] = state;
            }
            else
            {
                state.InstanceRef.SetTarget(__instance);
            }

            if (_enabled)
            {
                if (state.WarmupFrames < WarmupFrameCount)
                {
                    state.WarmupFrames++;
                    return;
                }

                float targetDelay = Math.Max(state.OriginalDelay, _delaySec);
                if (targetDelay > state.OriginalDelay + 0.0001f)
                {
                    if (Math.Abs(profile._renderDelay - targetDelay) > 0.0001f)
                    {
                        profile._renderDelay = targetDelay;
                    }
                    state.Overridden = true;
                    _throttledFrames++;
                }
                else if (state.Overridden)
                {
                    profile._renderDelay = state.OriginalDelay;
                    state.Overridden = false;
                }
            }
            else if (state.Overridden)
            {
                profile._renderDelay = state.OriginalDelay;
                state.Overridden = false;
            }
        }
    }
}
