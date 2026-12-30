using System;
using System.IO;
using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 14A (Pillar 3): Zero-privilege per-frame MainThread On-CPU Cycle Meter
/// (`QueryThreadCycleTime`) paired with wall-clock `wall_us`. Immune to OS/Defender
/// off-CPU preemptions and GPU PresentWait stalls; joins 1:1 with `frames.csv` by frame.
/// </summary>
internal static unsafe class CycleMeterOpt
{
    private static volatile bool _enabled = true;
    private static volatile bool _healthy;
    private static string _healthDetail = "uninitialized";
    private static volatile int _phaseTag;
    private static volatile string _lastDumpPath = string.Empty;
    private static volatile int _lastDumpRows;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool IsHealthy => _healthy;
    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => _enabled && _healthy;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            if (value && _healthy)
            {
                NativeSimd.perfopt_cycle_meter_reset();
            }
        }
    }

    public static int PhaseTag
    {
        get => _phaseTag;
        set => _phaseTag = value;
    }

    public static float ShadowVerifyRate
    {
        get => NativeSimd.perfopt_shadow_verify_get_rate();
        set => NativeSimd.perfopt_shadow_verify_set_rate(Math.Clamp(value, 0.0f, 1.0f));
    }

    public static void Initialize(bool initialEnabled, float shadowVerifyRate = 0.0f)
    {
        _enabled = initialEnabled;
        _phaseTag = 0;
        try
        {
            NativeSimd.perfopt_cycle_meter_reset();
            NativeSimd.perfopt_shadow_verify_reset();
            NativeSimd.perfopt_shadow_verify_set_rate(Math.Clamp(shadowVerifyRate, 0.0f, 1.0f));
            _healthy = true;
            _healthDetail = "ok";
            Plugin.Log?.LogInfo($"[CycleMeterOpt] Ready (Enabled={initialEnabled}, ShadowVerifyRate={ShadowVerifyRate:0.###}, Backend=QueryThreadCycleTime).");
        }
        catch (Exception ex)
        {
            _healthy = false;
            _healthDetail = ex.Message;
            Plugin.Log?.LogWarning($"[UpgradeCheck] [cycle_meter] Failed native CycleMeter init ({ex.Message}).");
        }
    }

    public static void OnRaidEnter()
    {
        if (!_healthy) return;
        NativeSimd.perfopt_shadow_verify_reset();
        if (!_enabled) return;
        NativeSimd.perfopt_cycle_meter_reset();
    }

    public static int DumpNow(string customPath = null)
    {
        if (!_healthy) return -1;
        GetSummary(out ulong frames, out _, out _, out _);
        if (frames == 0) return 0;

        string path = string.IsNullOrWhiteSpace(customPath) ? ResolveDefaultDumpPath() : customPath;
        try
        {
            string dir = Path.GetDirectoryName(path);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            int written = NativeSimd.perfopt_cycle_meter_dump_csv(path);
            if (written >= 0)
            {
                _lastDumpPath = path;
                _lastDumpRows = written;
            }
            return written;
        }
        catch
        {
            return -1;
        }
    }

    public static void GetSummary(out ulong frames, out ulong totalCycles, out ulong maxCycles, out ulong lastCycles)
    {
        ulong f = 0, t = 0, mx = 0, ls = 0;
        if (_healthy)
        {
            NativeSimd.perfopt_cycle_meter_get_summary(&f, &t, &mx, &ls);
        }
        frames = f;
        totalCycles = t;
        maxCycles = mx;
        lastCycles = ls;
    }

    private static string ResolveDefaultDumpPath()
    {
        string modDir = Path.GetDirectoryName(typeof(Plugin).Assembly.Location) ?? AppContext.BaseDirectory;
        string pluginsRoot = Path.GetDirectoryName(modDir);
        if (!string.IsNullOrEmpty(pluginsRoot))
        {
            string telemCapDir = Path.Combine(pluginsRoot, "ODT-Telemetry", "captures");
            if (Directory.Exists(telemCapDir))
            {
                return Path.Combine(telemCapDir, "perfopt_cycles_latest.csv");
            }
        }
        return Path.Combine(modDir, "perfopt_cycles_latest.csv");
    }

    private static void OnRaidUpdate(int frame)
    {
        if (!_enabled || !_healthy) return;
        NativeSimd.perfopt_cycle_meter_tick(frame, _phaseTag);
    }

    private static void OnRaidExit()
    {
        if (!_healthy) return;
        GetSummary(out ulong frames, out _, out _, out _);
        if (frames > 0)
        {
            int rows = DumpNow();
            if (rows > 0)
            {
                Plugin.Log?.LogInfo($"[CycleMeterOpt] Dumped {rows} On-CPU cycle samples -> {_lastDumpPath}");
            }
        }
        NativeSimd.perfopt_cycle_meter_reset();
    }

    private static void Shutdown()
    {
        OnRaidExit();
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "cycle_meter";
        public bool Enabled { get => CycleMeterOpt.Enabled; set => CycleMeterOpt.Enabled = value; }
        public bool IsHealthy => CycleMeterOpt.IsHealthy;
        public string HealthDetail => CycleMeterOpt.HealthDetail;
        public void OnRaidUpdate(int frame) => CycleMeterOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => CycleMeterOpt.OnRaidExit();
        public void Shutdown() => CycleMeterOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:CycleMeter.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindInt("perfopt:CycleMeter.PhaseTag", () => PhaseTag, v => PhaseTag = v);
            mutators.BindFloat("perfopt:Diagnostics.ShadowVerifyRate", () => ShadowVerifyRate, v => ShadowVerifyRate = v);
        }

        public object CaptureShadowVerifySnapshot()
        {
            ulong samples = 0, boolMm = 0;
            float maxErrMm = 0.0f, p99ErrMm = 0.0f;
            NativeSimd.perfopt_shadow_verify_get_stats(&samples, &boolMm, &maxErrMm, &p99ErrMm);
            return new
            {
                rate = Math.Round(ShadowVerifyRate, 4),
                samples,
                bool_mismatches = boolMm,
                false_hit_rate_pct = NativeHookHelper.ComputePct(boolMm, samples),
                max_err_mm = Math.Round(maxErrMm, 2),
                p99_err_mm = Math.Round(p99ErrMm, 2)
            };
        }

        public object CaptureSnapshot()
        {
            GetSummary(out ulong frames, out ulong total, out ulong max, out ulong last);
            double avgMc = frames > 0 ? Math.Round((double)total / frames / 1000000.0, 4) : 0.0;
            double maxMc = Math.Round((double)max / 1000000.0, 4);
            double lastMc = Math.Round((double)last / 1000000.0, 4);
            return new
            {
                enabled = Enabled,
                healthy = IsHealthy,
                phase_tag = _phaseTag,
                frames,
                avg_mcycles = avgMc,
                max_mcycles = maxMc,
                last_mcycles = lastMc,
                last_dump_rows = _lastDumpRows,
                last_dump_path = _lastDumpPath,
                shadow_verify = CaptureShadowVerifySnapshot()
            };
        }
    }
}
