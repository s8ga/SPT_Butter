using System;
using System.Diagnostics;
using System.Reflection;
using EFT.UI;
using HarmonyLib;
using SPT_Butter.Core;
using SPTushonka.Reflection.Patching;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Optional fix for EFT 1.3.5 console <c>fps 3</c> <c>1% Low FPS</c> counter, which is
/// permanently stuck at <c>0</c> in vanilla IL2CPP because <c>TMP_FPSCounter.InitGraph</c>
/// hardcodes <c>_showUiGraph = false</c> and leaves <c>RenderFpsGraph()</c> dead-code-elided.
/// Leaves <c>_showUiGraph = false</c> and <c>_uiGraphTexture = null</c> untouched (zero Texture2D
/// allocation/upload) and lazily allocates its fixed ring buffer only when <c>fps 3</c> is open.
/// When disabled (<c>Enabled = false</c>) or running headless, unpatches all 3 Harmony hooks
/// for zero runtime overhead.
/// </summary>
internal static class FpsCounterLowFixOpt
{
    private const int Capacity = 8192;
    private const int IndexMask = Capacity - 1;
    private static readonly double InvFreq = 1.0 / Stopwatch.Frequency;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    private static ShowPatch _showPatch;
    private static HidePatch _hidePatch;
    private static LateUpdatePatch _lateUpdatePatch;

    private static volatile bool _enabled = true;
    private static volatile bool _useTailAverage;
    private static volatile float _windowSeconds = 5.0f;
    private static volatile float _ignoreHitchAboveSeconds = 2.0f;
    private static volatile float _updateIntervalSeconds = 0.5f;
    private static volatile bool _forceRecompute;

    private static bool _isHealthy = true;
    private static string _healthDetail = "uninitialized";
    private static bool _loggedError;

    // Lazily allocated on first active fps 3 frame so never-opened sessions pay 0 bytes.
    private static double[] _timestamps;
    private static float[] _frameTimesSec;
    private static float[] _scratch;

    private static int _writeIdx;
    private static int _count;
    private static long _lastTicks;
    private static double _lastComputeSec;
    private static bool _wasActive;
    private static float _lastComputedLowFps;
    private static TMP_FPSCounter _lastCounter;

    public static bool IsHealthy => _isHealthy;
    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => _enabled && _isHealthy && !PerfOptFrameDriver.IsHeadless && _lateUpdatePatch != null;
        set
        {
            bool target = value && !PerfOptFrameDriver.IsHeadless;
            if (target)
            {
                _enabled = true;
                EnsurePatchesEnabled();
            }
            else
            {
                _enabled = false;
                DisablePatches();
            }
        }
    }

    public static string CalculationMode
    {
        get => _useTailAverage ? "TailAverage" : "Percentile";
        set
        {
            bool nextTail = string.Equals(value, "TailAverage", StringComparison.OrdinalIgnoreCase);
            if (_useTailAverage != nextTail)
            {
                _useTailAverage = nextTail;
                _forceRecompute = true;
            }
        }
    }

    public static float WindowSeconds
    {
        get => _windowSeconds;
        set
        {
            float clamped = Math.Clamp(value, 1.0f, 60.0f);
            if (Math.Abs(_windowSeconds - clamped) > 0.001f)
            {
                _windowSeconds = clamped;
                _forceRecompute = true;
            }
        }
    }

    public static float IgnoreHitchAboveSeconds
    {
        get => _ignoreHitchAboveSeconds;
        set
        {
            float clamped = Math.Clamp(value, 0.25f, 10.0f);
            if (Math.Abs(_ignoreHitchAboveSeconds - clamped) > 0.001f)
            {
                _ignoreHitchAboveSeconds = clamped;
                _forceRecompute = true;
            }
        }
    }

    public static float UpdateIntervalSeconds
    {
        get => _updateIntervalSeconds;
        set => _updateIntervalSeconds = Math.Clamp(value, 0.1f, 2.0f);
    }

    public static void Initialize(
        bool initialEnabled,
        string calculationMode = "Percentile",
        float windowSeconds = 5.0f,
        float ignoreHitchAboveSeconds = 2.0f,
        float updateIntervalSeconds = 0.5f)
    {
        _useTailAverage = string.Equals(calculationMode, "TailAverage", StringComparison.OrdinalIgnoreCase);
        _windowSeconds = Math.Clamp(windowSeconds, 1.0f, 60.0f);
        _ignoreHitchAboveSeconds = Math.Clamp(ignoreHitchAboveSeconds, 0.25f, 10.0f);
        _updateIntervalSeconds = Math.Clamp(updateIntervalSeconds, 0.1f, 2.0f);
        _enabled = initialEnabled && !PerfOptFrameDriver.IsHeadless;
        ResetBuffer();

        if (PerfOptFrameDriver.IsHeadless)
        {
            _isHealthy = true;
            _healthDetail = "headless_disabled";
            return;
        }

        if (!_enabled)
        {
            _isHealthy = true;
            _healthDetail = "disabled";
            Plugin.Log?.LogInfo("[FpsCounterLowFixOpt] Disabled by config (0 patches installed).");
            return;
        }

        EnsurePatchesEnabled();
        if (_isHealthy)
        {
            Plugin.Log?.LogInfo(
                $"[FpsCounterLowFixOpt] Ready (Mode={CalculationMode}, Window={_windowSeconds:F1}s, MaxFrame={_ignoreHitchAboveSeconds:F2}s, UpdateInterval={_updateIntervalSeconds:F2}s).");
        }
    }

    internal static void RefreshTopology()
    {
        if (PerfOptFrameDriver.IsHeadless && (_showPatch != null || _hidePatch != null || _lateUpdatePatch != null))
        {
            _enabled = false;
            DisablePatches();
            _healthDetail = "headless_disabled";
        }
    }

    public static void Shutdown()
    {
        _enabled = false;
        DisablePatches();
        _timestamps = null;
        _frameTimesSec = null;
        _scratch = null;
    }

    private static void EnsurePatchesEnabled()
    {
        if (PerfOptFrameDriver.IsHeadless)
        {
            _isHealthy = true;
            _healthDetail = "headless_disabled";
            return;
        }

        bool okShow = PatchHelper.TryEnable(ref _showPatch, "fps_counter_low_fix", out string errShow);
        bool okHide = PatchHelper.TryEnable(ref _hidePatch, "fps_counter_low_fix", out string errHide);
        bool okLate = PatchHelper.TryEnable(ref _lateUpdatePatch, "fps_counter_low_fix", out string errLate);

        if (okShow && okHide && okLate)
        {
            _isHealthy = true;
            _healthDetail = "ok";
            return;
        }

        DisablePatches();
        _enabled = false;
        _isHealthy = false;
        _healthDetail = errShow ?? errHide ?? errLate ?? "patch enable failed";
    }

    private static void DisablePatches()
    {
        try
        {
            if (_lastCounter != null)
            {
                _lastCounter._onePercentLow = 0f;
            }
        }
        catch { }

        _lastCounter = null;
        ResetBuffer();
        PatchHelper.SafeDisable(ref _lateUpdatePatch);
        PatchHelper.SafeDisable(ref _hidePatch);
        PatchHelper.SafeDisable(ref _showPatch);

        if (!_enabled)
        {
            _isHealthy = true;
            _healthDetail = PerfOptFrameDriver.IsHeadless ? "headless_disabled" : "disabled";
        }
    }

    private static void EnsureBuffers()
    {
        if (_timestamps != null)
        {
            return;
        }
        _timestamps = new double[Capacity];
        _frameTimesSec = new float[Capacity];
        _scratch = new float[Capacity];
    }

    private static void ResetBuffer()
    {
        _writeIdx = 0;
        _count = 0;
        _lastTicks = 0;
        _lastComputeSec = 0.0;
        _wasActive = false;
        _forceRecompute = false;
        _lastComputedLowFps = 0f;
    }

    private static void OnShow(TMP_FPSCounter instance)
    {
        _lastCounter = instance;
        ResetBuffer();
        if (instance != null)
        {
            instance._onePercentLow = 0f;
        }
    }

    private static void OnHide(TMP_FPSCounter instance)
    {
        ResetBuffer();
        _lastCounter = null;
        if (instance != null)
        {
            instance._onePercentLow = 0f;
        }
    }

    private static void OnLateUpdate(TMP_FPSCounter instance)
    {
        if (!_enabled || instance == null || !instance._Active_k__BackingField)
        {
            if (_wasActive)
            {
                ResetBuffer();
            }
            return;
        }

        GameObject extPanel = instance._extendedLabelsPanel;
        if (extPanel == null || !extPanel.activeInHierarchy)
        {
            if (_wasActive)
            {
                ResetBuffer();
            }
            return;
        }

        _lastCounter = instance;
        long nowTicks = Stopwatch.GetTimestamp();
        if (!_wasActive || _lastTicks == 0)
        {
            EnsureBuffers();
            ResetBuffer();
            _wasActive = true;
            _lastTicks = nowTicks;
            _lastComputeSec = nowTicks * InvFreq;
            return;
        }

        double dtSec = (nowTicks - _lastTicks) * InvFreq;
        _lastTicks = nowTicks;
        double nowSec = nowTicks * InvFreq;

        if (dtSec <= 0.0001 || dtSec > _ignoreHitchAboveSeconds)
        {
            if (_forceRecompute && _count > 0)
            {
                _forceRecompute = false;
                _lastComputeSec = nowSec;
                float recomputed = ComputeOnePercentLowFps(nowSec, _windowSeconds);
                _lastComputedLowFps = recomputed;
                instance._onePercentLow = recomputed;
            }
            return;
        }

        _timestamps[_writeIdx] = nowSec;
        _frameTimesSec[_writeIdx] = (float)dtSec;
        _writeIdx = (_writeIdx + 1) & IndexMask;
        if (_count < Capacity)
        {
            _count++;
        }

        if (_count == 1 || _forceRecompute || (nowSec - _lastComputeSec) >= _updateIntervalSeconds)
        {
            _forceRecompute = false;
            _lastComputeSec = nowSec;
            float lowFps = ComputeOnePercentLowFps(nowSec, _windowSeconds);
            _lastComputedLowFps = lowFps;
            instance._onePercentLow = lowFps;
        }
    }

    private static float ComputeOnePercentLowFps(double nowSec, float windowSec)
    {
        if (_timestamps == null || _frameTimesSec == null || _scratch == null || _count <= 0)
        {
            return 0f;
        }

        double cutoff = nowSec - windowSec;
        int n = 0;
        for (int i = 0; i < _count; i++)
        {
            int idx = (_writeIdx - 1 - i) & IndexMask;
            if (_timestamps[idx] < cutoff)
            {
                break;
            }
            _scratch[n++] = _frameTimesSec[idx];
        }

        if (n == 0)
        {
            return 0f;
        }

        Array.Sort(_scratch, 0, n);
        int k = Math.Max(1, (int)Math.Ceiling(n * 0.01));
        if (!_useTailAverage)
        {
            float p99Sec = _scratch[n - k];
            return p99Sec > 0f ? (1.0f / p99Sec) : 0f;
        }

        double worstSum = 0.0;
        for (int i = n - k; i < n; i++)
        {
            worstSum += _scratch[i];
        }

        return worstSum > 0.0 ? (float)(k / worstSum) : 0f;
    }

    private static void LogErrorOnce(string context, Exception ex)
    {
        if (_loggedError)
        {
            return;
        }
        _loggedError = true;
        Plugin.Log?.LogWarning($"[FpsCounterLowFixOpt] [{context}] {ex.Message}");
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "fps_counter_low_fix";
        public bool Enabled { get => FpsCounterLowFixOpt.Enabled; set => FpsCounterLowFixOpt.Enabled = value; }
        public bool IsHealthy => FpsCounterLowFixOpt.IsHealthy;
        public string HealthDetail => FpsCounterLowFixOpt.HealthDetail;
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => ResetBuffer();
        public void Shutdown() => FpsCounterLowFixOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:FpsCounterLowFix.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindString("perfopt:FpsCounterLowFix.Mode", () => CalculationMode, v => CalculationMode = v);
            mutators.BindFloat("perfopt:FpsCounterLowFix.WindowSeconds", () => WindowSeconds, v => WindowSeconds = v);
            mutators.BindFloat("perfopt:FpsCounterLowFix.IgnoreHitchAboveSeconds", () => IgnoreHitchAboveSeconds, v => IgnoreHitchAboveSeconds = v);
            mutators.BindFloat("perfopt:FpsCounterLowFix.UpdateIntervalSeconds", () => UpdateIntervalSeconds, v => UpdateIntervalSeconds = v);
        }

        public object CaptureSnapshot() => new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            mode = CalculationMode,
            window_seconds = _windowSeconds,
            ignore_hitch_above_sec = _ignoreHitchAboveSeconds,
            update_interval_sec = _updateIntervalSeconds,
            panel_active = _wasActive,
            sample_count = _count,
            last_low_fps = Math.Round(_lastComputedLowFps, 2)
        };
    }

    private sealed class ShowPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => AccessTools.DeclaredMethod(typeof(TMP_FPSCounter), nameof(TMP_FPSCounter.Show), new[] { typeof(int) });

        [PatchPostfix]
        private static void Postfix(TMP_FPSCounter __instance)
        {
            try
            {
                OnShow(__instance);
            }
            catch (Exception ex)
            {
                LogErrorOnce(nameof(ShowPatch), ex);
            }
        }
    }

    private sealed class HidePatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => AccessTools.DeclaredMethod(typeof(TMP_FPSCounter), nameof(TMP_FPSCounter.Hide), Type.EmptyTypes);

        [PatchPostfix]
        private static void Postfix(TMP_FPSCounter __instance)
        {
            try
            {
                OnHide(__instance);
            }
            catch (Exception ex)
            {
                LogErrorOnce(nameof(HidePatch), ex);
            }
        }
    }

    private sealed class LateUpdatePatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => AccessTools.DeclaredMethod(typeof(TMP_FPSCounter), nameof(TMP_FPSCounter.LateUpdate), Type.EmptyTypes);

        [PatchPostfix]
        private static void Postfix(TMP_FPSCounter __instance)
        {
            try
            {
                OnLateUpdate(__instance);
            }
            catch (Exception ex)
            {
                LogErrorOnce(nameof(LateUpdatePatch), ex);
            }
        }
    }
}
