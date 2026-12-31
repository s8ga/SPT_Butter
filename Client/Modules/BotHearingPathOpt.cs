using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using System.Threading;
using BepInEx.Unity.IL2CPP;
using HarmonyLib;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using SPTushonka.Reflection.Patching;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 13A (Pillar 2): Downstream deduplication, spatial/temporal cache, and per-frame
/// synchronous NavMesh budgeter for firearm-animation-triggered `BotHearingSensor` -> `BotsGroup`
/// path storms inside `PreLateUpdate` (`F-18`).
/// Operates strictly downstream of `BotHearingSensor`/`OnMakingShot` for 100% custom AI brain layers compatibility.
/// </summary>
internal static class BotHearingPathOpt
{
    // Fixed-size open-addressed hash table preventing repeated hearing-triggered path searches within the same bot group and cell.
    private const int GroupDedupSlots = 128;
    private const int GroupDedupMask = GroupDedupSlots - 1;
    private const int GroupDedupProbe = 6;
    private const float GroupDedupCellMeters = 2.0f;
    private const float GroupDedupTtlSec = 0.75f;

    private const int PathCacheSlots = 256;
    private const int PathCacheMask = PathCacheSlots - 1;
    private const int PathCacheProbe = 8;
    private const float PathCacheCellMeters = 2.0f;
    private const float PathCacheTtlSec = 2.50f;
    private const float DefaultMaxYDiff = 3.5f;

    private struct GroupDedupEntry
    {
        public ulong Key;
        public IntPtr GroupPtr;
        public int Px, Py, Pz;
        public byte Flags;
        public float ExpireRealtime;
        public global::PlaceForCheck Place;
    }

    private struct PrevPathCacheEntry
    {
        public ulong Key;
        public int Fx, Fy, Fz;
        public int Tx, Ty, Tz;
        public float ExpireRealtime;
        public int ConnGroupId;
        public byte Result;
        public byte Reacheble;
    }

    private static readonly GroupDedupEntry[] _groupDedup = new GroupDedupEntry[GroupDedupSlots];
    private static readonly PrevPathCacheEntry[] _pathCache = new PrevPathCacheEntry[PathCacheSlots];
    private static readonly object _sync = new();

    private static AddPointToSearchPatch _addPointPatch;
    private static CheckOnDestinationsPrevPatch _checkPrevPatch;

    private static volatile bool _enabled = true;
    private static volatile bool _presetBypass;
    private static bool _sainLoaded;
    private static bool _isHealthy;
    private static string _healthDetail = "uninitialized";
    private static int _maxPathsPerFrame = 12;
    private static int _frameBudgetUs = 250;
    private static long _budgetTicks = (Stopwatch.Frequency * 250L) / 1_000_000L;

    private static int _budgetFrame = -1;
    private static int _framePathCount;
    private static long _frameTicksSpent;

    private static long _totalCalls;
    private static long _groupDedupHits;
    private static long _pathCacheHits;
    private static long _budgetThrottled;
    private static long _pathsCalculated;

    private static bool EffectiveEnabled => _enabled && !_presetBypass;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool Enabled
    {
        get => EffectiveEnabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            ClearCaches();
        }
    }

    internal static void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        if (bypass) ClearCaches();
    }

    public static int MaxPathsPerFrame
    {
        get => _maxPathsPerFrame;
        set => _maxPathsPerFrame = Math.Clamp(value, 0, 16);
    }

    public static int FrameBudgetUs
    {
        get => _frameBudgetUs;
        set
        {
            _frameBudgetUs = Math.Clamp(value, 0, 10000);
            _budgetTicks = _frameBudgetUs > 0 ? (Stopwatch.Frequency * (long)_frameBudgetUs) / 1_000_000L : 0L;
        }
    }

    public static bool IsHealthy => _isHealthy;
    public static string HealthDetail => _healthDetail;
    public static long TotalCalls => Volatile.Read(ref _totalCalls);
    public static long GroupDedupHits => Volatile.Read(ref _groupDedupHits);
    public static long PathCacheHits => Volatile.Read(ref _pathCacheHits);
    public static long BudgetThrottled => Volatile.Read(ref _budgetThrottled);
    public static long PathsCalculated => Volatile.Read(ref _pathsCalculated);

    public static void Initialize(bool initialEnabled, int maxPathsPerFrame = 12, int frameBudgetUs = 250)
    {
        MaxPathsPerFrame = maxPathsPerFrame;
        FrameBudgetUs = frameBudgetUs;
        ClearCaches();
        try
        {
            _sainLoaded = IL2CPPChainloader.Instance.Plugins.ContainsKey("me.sol.sain")
                || IL2CPPChainloader.Instance.Plugins.ContainsKey("SAIN");
        }
        catch
        {
            _sainLoaded = false;
        }

        var errors = new List<string>();
        bool addOk = PatchHelper.TryEnable(ref _addPointPatch, "bot_hearing_path", out string addErr);
        bool prevOk = PatchHelper.TryEnable(ref _checkPrevPatch, "bot_hearing_path", out string prevErr);
        if (!addOk && addErr != null) errors.Add(addErr);
        if (!prevOk && prevErr != null) errors.Add(prevErr);

        _isHealthy = addOk && prevOk;
        _healthDetail = _isHealthy ? "ok" : string.Join("; ", errors);
        _enabled = initialEnabled && _isHealthy;
    }

    internal static void RefreshPostChainloaderInterop()
    {
        _sainLoaded = Il2CppLookup.IsPluginLoaded("me.sol.sain")
            || Il2CppLookup.IsPluginLoaded("SAIN");
    }

    public static void ClearCaches()
    {
        lock (_sync)
        {
            Array.Clear(_groupDedup, 0, _groupDedup.Length);
            Array.Clear(_pathCache, 0, _pathCache.Length);
            _budgetFrame = -1;
            _framePathCount = 0;
        }
    }

    public static void OnRaidExit() => ClearCaches();

    public static void Shutdown()
    {
        _enabled = false;
        ClearCaches();
        PatchHelper.SafeDisable(ref _checkPrevPatch);
        PatchHelper.SafeDisable(ref _addPointPatch);
    }

    private static int Q(float v, float step) => (int)MathF.Floor(v / step);

    private const ulong SplitMixSeedA = 0x9E3779B97F4A7C15UL;
    private const ulong SplitMixSeedB = 0x517CC1B727220A95UL;
    private const ulong SplitMixMult1 = 0xBF58476D1CE4E5B9UL;
    private const ulong SplitMixMult2 = 0x94D049BB133111EBUL;

    private static ulong HashGroupPoint(IntPtr grpPtr, int px, int py, int pz, byte flags)
    {
        unchecked
        {
            ulong h = SplitMixSeedA ^ (ulong)grpPtr;
            h = (h * SplitMixMult1) ^ (uint)px;
            h = (h * SplitMixMult2) ^ (uint)py;
            h = (h * SplitMixMult1) ^ (uint)pz;
            h = (h * SplitMixMult2) ^ flags;
            return h == 0 ? 1UL : h;
        }
    }

    private static ulong HashVecPair(int fx, int fy, int fz, int tx, int ty, int tz)
    {
        unchecked
        {
            ulong h = SplitMixSeedB ^ (uint)fx;
            h = (h * SplitMixMult1) ^ (uint)fy;
            h = (h * SplitMixMult2) ^ (uint)fz;
            h = (h * SplitMixMult1) ^ (uint)tx;
            h = (h * SplitMixMult2) ^ (uint)ty;
            h = (h * SplitMixMult1) ^ (uint)tz;
            return h == 0 ? 1UL : h;
        }
    }

    private static float ReadMaxYDiff()
    {
        try
        {
            var core = global::BotInternalSettingsController.Core;
            if (core != null)
            {
                float v = core.MAX_Y_DIFF_TO_PROTECT;
                if (v > 0.01f && v < 100f) return v;
            }
        }
        catch { }
        return DefaultMaxYDiff;
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "bot_hearing_path";
        public bool Enabled { get => BotHearingPathOpt.Enabled; set => BotHearingPathOpt.Enabled = value; }
        public bool IsHealthy => BotHearingPathOpt.IsHealthy;
        public string HealthDetail => BotHearingPathOpt.HealthDetail;
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() => BotHearingPathOpt.OnRaidExit();
        public void Shutdown() => BotHearingPathOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:BotHearingPath.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindInt("perfopt:BotHearingPath.MaxPathsPerFrame", () => MaxPathsPerFrame, v => MaxPathsPerFrame = v);
            mutators.BindInt("perfopt:BotHearingPath.FrameBudgetUs", () => FrameBudgetUs, v => FrameBudgetUs = v);
        }

        public object CaptureSnapshot() => new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            max_paths_per_frame = MaxPathsPerFrame,
            frame_budget_us = FrameBudgetUs,
            total_calls = TotalCalls,
            group_dedup_hits = GroupDedupHits,
            path_cache_hits = PathCacheHits,
            budget_throttled = BudgetThrottled,
            paths_calculated = PathsCalculated
        };
    }

    /// <summary>Deduplicates hearing search points quantized to <c>GroupDedupCellMeters</c> within the same <c>BotsGroup</c>.</summary>
    private sealed class AddPointToSearchPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(global::BotsGroup).GetMethod(
                nameof(global::BotsGroup.AddPointToSearch),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[]
                {
                    typeof(Vector3),
                    typeof(float),
                    typeof(EFT.BotOwner),
                    typeof(bool),
                    typeof(bool)
                },
                null);

        [PatchPrefix]
        [HarmonyPriority(Priority.Last)]
        private static bool Prefix(
            global::BotsGroup __instance,
            Vector3 suspectedPoint,
            EFT.BotOwner owner,
            bool baseReacheble,
            bool canUseCovers,
            ref global::PlaceForCheck __result,
            out ulong __state)
        {
            __state = 0;
            if (!EffectiveEnabled || __instance == null || __instance.Pointer == IntPtr.Zero) return true;
            if (_sainLoaded && owner != null && owner.Memory != null && owner.Memory.HaveEnemy)
            {
                return true;
            }

            _totalCalls++;
            IntPtr grpPtr = __instance.Pointer;
            int px = Q(suspectedPoint.x, GroupDedupCellMeters);
            int py = Q(suspectedPoint.y, GroupDedupCellMeters);
            int pz = Q(suspectedPoint.z, GroupDedupCellMeters);
            byte flags = (byte)((baseReacheble ? 1 : 0) | (canUseCovers ? 2 : 0));
            ulong key = HashGroupPoint(grpPtr, px, py, pz, flags);
            int start = (int)(key ^ (key >> 32)) & GroupDedupMask;
            float now = Time.realtimeSinceStartup;

            lock (_sync)
            {
                for (int i = 0; i < GroupDedupProbe; i++)
                {
                    ref GroupDedupEntry e = ref _groupDedup[(start + i) & GroupDedupMask];
                    if (e.Key == 0) break;
                    if (e.Key == key && e.GroupPtr == grpPtr && e.Flags == flags
                        && e.Px == px && e.Py == py && e.Pz == pz)
                    {
                        if (now <= e.ExpireRealtime && e.Place != null && e.Place.Pointer != IntPtr.Zero && !e.Place.IsCome)
                        {
                            _groupDedupHits++;
                            __result = e.Place;
                            return false;
                        }
                        e.Key = 0;
                        e.Place = null;
                        break;
                    }
                }
            }

            __state = key;
            return true;
        }

        [PatchPostfix]
        private static void Postfix(
            global::BotsGroup __instance,
            Vector3 suspectedPoint,
            bool baseReacheble,
            bool canUseCovers,
            global::PlaceForCheck __result,
            ulong __state)
        {
            if (__state == 0 || !EffectiveEnabled || __instance == null || __instance.Pointer == IntPtr.Zero) return;
            if (__result == null || __result.Pointer == IntPtr.Zero) return;

            IntPtr grpPtr = __instance.Pointer;
            int px = Q(suspectedPoint.x, GroupDedupCellMeters);
            int py = Q(suspectedPoint.y, GroupDedupCellMeters);
            int pz = Q(suspectedPoint.z, GroupDedupCellMeters);
            byte flags = (byte)((baseReacheble ? 1 : 0) | (canUseCovers ? 2 : 0));
            float expire = Time.realtimeSinceStartup + GroupDedupTtlSec;
            int start = (int)(__state ^ (__state >> 32)) & GroupDedupMask;

            lock (_sync)
            {
                int dst = -1;
                int empty = -1;
                int oldest = start;
                float oldestExp = float.MaxValue;
                for (int i = 0; i < GroupDedupProbe; i++)
                {
                    int idx = (start + i) & GroupDedupMask;
                    ref GroupDedupEntry e = ref _groupDedup[idx];
                    if (e.Key == __state && e.GroupPtr == grpPtr && e.Flags == flags
                        && e.Px == px && e.Py == py && e.Pz == pz)
                    {
                        dst = idx;
                        break;
                    }
                    if (e.Key == 0)
                    {
                        if (empty < 0) empty = idx;
                    }
                    else if (e.ExpireRealtime < oldestExp)
                    {
                        oldestExp = e.ExpireRealtime;
                        oldest = idx;
                    }
                }
                if (dst < 0) dst = empty >= 0 ? empty : oldest;
                ref GroupDedupEntry target = ref _groupDedup[dst];
                target.Key = __state;
                target.GroupPtr = grpPtr;
                target.Px = px; target.Py = py; target.Pz = pz;
                target.Flags = flags;
                target.ExpireRealtime = expire;
                target.Place = __result;
            }
        }
    }

    /// <summary>Caches quantized path results and enforces a per-frame <c>_maxPathsPerFrame</c> budget on <c>BotsGroup.CheckOnDestinationsPrev</c>.</summary>
    private sealed class CheckOnDestinationsPrevPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(global::BotsGroup).GetMethod(
                nameof(global::BotsGroup.CheckOnDestinationsPrev),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[] { typeof(Vector3), typeof(global::PlaceForCheck) },
                null);

        private struct PrevCheckState
        {
            public ulong Key;
            public long QpcStart;
        }

        [PatchPrefix]
        private static bool Prefix(
            Vector3 pos,
            global::PlaceForCheck place2check,
            ref bool __result,
            out PrevCheckState __state)
        {
            __state = default;
            if (!EffectiveEnabled || place2check == null || place2check.Pointer == IntPtr.Zero) return true;

            _totalCalls++;
            Vector3 to = place2check.Position;
            int fx = Q(pos.x, PathCacheCellMeters), fy = Q(pos.y, PathCacheCellMeters), fz = Q(pos.z, PathCacheCellMeters);
            int tx = Q(to.x, PathCacheCellMeters), ty = Q(to.y, PathCacheCellMeters), tz = Q(to.z, PathCacheCellMeters);
            ulong key = HashVecPair(fx, fy, fz, tx, ty, tz);
            int start = (int)(key ^ (key >> 32)) & PathCacheMask;
            float now = Time.realtimeSinceStartup;

            lock (_sync)
            {
                for (int i = 0; i < PathCacheProbe; i++)
                {
                    ref PrevPathCacheEntry e = ref _pathCache[(start + i) & PathCacheMask];
                    if (e.Key == 0) break;
                    if (e.Key == key && e.Fx == fx && e.Fy == fy && e.Fz == fz
                        && e.Tx == tx && e.Ty == ty && e.Tz == tz)
                    {
                        if (now <= e.ExpireRealtime)
                        {
                            _pathCacheHits++;
                            bool reach = e.Reacheble != 0;
                            place2check.Reacheble = reach;
                            if (reach) place2check.ConnectionGroupId = e.ConnGroupId;
                            __result = e.Result != 0;
                            return false;
                        }
                        e.Key = 0;
                        break;
                    }
                }

                int frame = PerfOptFrameDriver.CurrentFrame != 0 ? PerfOptFrameDriver.CurrentFrame : Time.frameCount;
                if (frame != _budgetFrame)
                {
                    _budgetFrame = frame;
                    _framePathCount = 0;
                    _frameTicksSpent = 0;
                }

                bool overCount = _framePathCount >= _maxPathsPerFrame;
                bool overUs = _framePathCount >= 1 && _budgetTicks > 0 && _frameTicksSpent >= _budgetTicks;
                if (overCount || overUs)
                {
                    _budgetThrottled++;
                    place2check.Reacheble = false;
                    __result = Mathf.Abs(pos.y - place2check.BasePoint.y) <= ReadMaxYDiff();
                    return false;
                }

                _framePathCount++;
            }

            _pathsCalculated++;
            __state.Key = key;
            __state.QpcStart = Stopwatch.GetTimestamp();
            return true;
        }

        [PatchPostfix]
        private static void Postfix(
            Vector3 pos,
            global::PlaceForCheck place2check,
            bool __result,
            PrevCheckState __state)
        {
            if (__state.QpcStart > 0)
            {
                long dtTicks = Stopwatch.GetTimestamp() - __state.QpcStart;
                if (dtTicks > 0)
                {
                    lock (_sync)
                    {
                        _frameTicksSpent += dtTicks;
                    }
                }
            }
            if (__state.Key == 0 || !EffectiveEnabled || place2check == null || place2check.Pointer == IntPtr.Zero) return;

            Vector3 to = place2check.Position;
            int fx = Q(pos.x, PathCacheCellMeters), fy = Q(pos.y, PathCacheCellMeters), fz = Q(pos.z, PathCacheCellMeters);
            int tx = Q(to.x, PathCacheCellMeters), ty = Q(to.y, PathCacheCellMeters), tz = Q(to.z, PathCacheCellMeters);
            float expire = Time.realtimeSinceStartup + PathCacheTtlSec;
            int start = (int)(__state.Key ^ (__state.Key >> 32)) & PathCacheMask;

            lock (_sync)
            {
                int dst = -1;
                int empty = -1;
                int oldest = start;
                float oldestExp = float.MaxValue;
                for (int i = 0; i < PathCacheProbe; i++)
                {
                    int idx = (start + i) & PathCacheMask;
                    ref PrevPathCacheEntry e = ref _pathCache[idx];
                    if (e.Key == __state.Key && e.Fx == fx && e.Fy == fy && e.Fz == fz
                        && e.Tx == tx && e.Ty == ty && e.Tz == tz)
                    {
                        dst = idx;
                        break;
                    }
                    if (e.Key == 0)
                    {
                        if (empty < 0) empty = idx;
                    }
                    else if (e.ExpireRealtime < oldestExp)
                    {
                        oldestExp = e.ExpireRealtime;
                        oldest = idx;
                    }
                }
                if (dst < 0) dst = empty >= 0 ? empty : oldest;
                ref PrevPathCacheEntry target = ref _pathCache[dst];
                target.Key = __state.Key;
                target.Fx = fx; target.Fy = fy; target.Fz = fz;
                target.Tx = tx; target.Ty = ty; target.Tz = tz;
                target.ExpireRealtime = expire;
                target.ConnGroupId = place2check.ConnectionGroupId;
                target.Result = __result ? (byte)1 : (byte)0;
                target.Reacheble = place2check.Reacheble ? (byte)1 : (byte)0;
            }
        }
    }
}
