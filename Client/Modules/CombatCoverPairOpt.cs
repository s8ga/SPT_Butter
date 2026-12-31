using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using Comfort.Common;
using EFT;
using Il2CppInterop.Runtime;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 2B.3:
/// 1) Native 10B <c>CoverFindGraphSearchData.GetCover</c> per-bot cache &amp; synchronized-burst frame capper
///    (spreads 4.0s synchronized combat cover storms across frames while preserving &lt;8m CQB 100%).
/// 2) Dedicated E-core .NET 10 DOD worker pool + triple-buffered native 6B <c>BotsPairData.UpdateDist</c>
///    lookup eliminating O(N^2) MainThread <c>IPlayer.Position</c> interface dispatches &amp; Transform syncs.
/// </summary>
internal static unsafe class CombatCoverPairOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    private const int MaxPlayers = 128;

    private static readonly NativeHookGroup Hooks = new();
    private static readonly NativeHookSlot _coverSlot = Hooks.AddSlot(
        "CoverFindGraphSearchData.GetCover",
        en => NativeSimd.perfopt_cover_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_cover_hook_uninstall,
        resetCacheFn: NativeSimd.perfopt_cover_cache_reset,
        caves: ("CoverGetBurstStub", NativeSimd.perfopt_cover_hook_get_cave));
    private static readonly NativeHookSlot _pairSlot = Hooks.AddSlot(
        "BotsPairData.UpdateDist",
        en => NativeSimd.perfopt_pair_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_pair_hook_uninstall,
        resetCacheFn: NativeSimd.perfopt_pair_table_reset,
        caves: ("PairUpdateDistStub", NativeSimd.perfopt_pair_hook_get_cave));

    private static bool _raidActive;

    private static volatile bool _userEnabled = true;
    private static volatile bool _presetBypass;
    private static volatile bool _coverBurstEnabled = true;
    private static volatile bool _ecorePairEnabled = true;
    private static int _coverMaxPerFrame = 12;
    private static int _coverFrameBudgetUs = 250;

    private static bool EffectiveEnabled => _userEnabled && !_presetBypass;

    // Native offsets for main-thread O(N) position gather into unmanaged staging buffers.
    private static int _cachedPtrOff = Il2CppLookup.FallbackCachedPtrOffset;
    private static int _offPlayerMc = -1;
    private static int _offMcPrevPos = -1;
    private static int _offPlayerIsDead = -1;
    private static bool _posGatherReady;

    // Unmanaged staging buffers owned by the dedicated E-core worker (single producer / single consumer).
    private static nuint* _stagePlayers;
    private static float* _stagePx;
    private static float* _stagePy;
    private static float* _stagePz;
    private static bool _buffersAllocated;

    private static Thread _workerThread;
    private static AutoResetEvent _wakeEvent;
    private static volatile bool _workerStop;
    private static int _workerBusy;
    private static int _pendingCount;
    private static uint _pendingFrame;
    private static long _ecoreBatches;

    public static bool Enabled
    {
        get => EffectiveEnabled;
        set
        {
            if (_userEnabled == value) return;
            _userEnabled = value;
            ApplyRuntimeState();
        }
    }

    internal static void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        if (bypass)
        {
            if (_coverSlot.IsLocallyInstalled) NativeSimd.perfopt_cover_cache_reset();
            if (_pairSlot.IsLocallyInstalled) NativeSimd.perfopt_pair_table_reset();
        }
        ApplyRuntimeState();
    }

    public static bool CoverBurstEnabled
    {
        get => _coverBurstEnabled;
        set
        {
            if (_coverBurstEnabled == value) return;
            _coverBurstEnabled = value;
            ApplyRuntimeState();
        }
    }

    public static bool EcorePairEnabled
    {
        get => _ecorePairEnabled;
        set
        {
            if (_ecorePairEnabled == value) return;
            _ecorePairEnabled = value;
            if (value && _pairSlot.IsLocallyInstalled) StartWorker();
            ApplyRuntimeState();
        }
    }

    public static int CoverMaxPerFrame
    {
        get => _coverSlot.IsLocallyInstalled ? NativeSimd.perfopt_cover_hook_get_max_per_frame() : _coverMaxPerFrame;
        set
        {
            _coverMaxPerFrame = Math.Clamp(value, 0, 16);
            if (_coverSlot.IsLocallyInstalled) NativeSimd.perfopt_cover_hook_set_max_per_frame(_coverMaxPerFrame);
        }
    }

    public static int CoverFrameBudgetUs
    {
        get => _coverSlot.IsLocallyInstalled ? NativeSimd.perfopt_cover_hook_get_budget_us() : _coverFrameBudgetUs;
        set
        {
            _coverFrameBudgetUs = Math.Clamp(value, 0, 10000);
            if (_coverSlot.IsLocallyInstalled) NativeSimd.perfopt_cover_hook_set_budget_us(_coverFrameBudgetUs);
        }
    }

    public static bool IsHealthy => Hooks.IsHealthy;
    public static string HealthDetail => Hooks.HealthDetail;

    public static void Initialize(bool initialEnabled, bool coverBurstEnabled, bool ecorePairEnabled, int coverMaxPerFrame = 12, int coverFrameBudgetUs = 250)
    {
        _posGatherReady = false;
        _userEnabled = initialEnabled;
        _coverBurstEnabled = coverBurstEnabled;
        _ecorePairEnabled = ecorePairEnabled;
        _coverMaxPerFrame = Math.Clamp(coverMaxPerFrame, 0, 16);
        _coverFrameBudgetUs = Math.Clamp(coverFrameBudgetUs, 0, 10000);
        _cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;
        Hooks.PrepareDeferred();
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!Hooks.TryBeginDeferredInstall())
        {
            return;
        }

        var errors = new List<string>();

        // 1) Install 2B.3a CoverFindGraphSearchData.GetCover 10B hook
        _coverSlot.InstallPrologue(
            typeof(global::CoverFindGraphSearchData),
            nameof(global::CoverFindGraphSearchData.GetCover),
            new[] { typeof(global::CoverSearchData) },
            (fnGetCover, _, errs) =>
            {
                IntPtr klassBotCoverInfo = Il2CppClassPointerStore<global::BotCoverSearchInfo>.NativeClassPtr;
                if (klassBotCoverInfo == IntPtr.Zero)
                {
                    errs.Add("BotCoverSearchInfo NativeClassPtr == Zero");
                    return false;
                }

                int[] offs = new int[13];
                bool covOffOk =
                    Il2CppLookup.TryGetFieldOffset<global::CoverSearchData>("Bot", out offs[0], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::CoverSearchData>("CenterPos", out offs[1], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::CoverSearchData>("SearchType", out offs[2], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::CoverSearchData>("CheckShootHide", out offs[3], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::CoverSearchData>("ArrayType", out offs[4], errs)
                    & Il2CppLookup.TryGetFieldOffset<BotOwner>("Id", out offs[5], errs)
                    & Il2CppLookup.TryGetFieldOffset<BotOwner>("GetPlayer", out offs[6], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::BotData>("_owner", out offs[7], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::CustomNavigationPoint>("_groupPoint", out offs[8], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::GroupPoint>("_inGame", out offs[9], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::GroupPointInaGame>("_ownerId", out offs[10], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::GroupPointInaGame>("_isSpotted", out offs[11], errs)
                    & Il2CppLookup.TryGetFieldOffset<global::GroupPointInaGame>("_block", out offs[12], errs);
                if (!covOffOk) return false;

                bool installed;
                fixed (int* pOffs = offs)
                {
                    installed = NativeSimd.perfopt_cover_hook_install((nuint)fnGetCover, (nuint)klassBotCoverInfo, pOffs) != 0;
                }
                if (installed)
                {
                    NativeSimd.perfopt_cover_hook_set_max_per_frame(_coverMaxPerFrame);
                    NativeSimd.perfopt_cover_hook_set_budget_us(_coverFrameBudgetUs);
                }
                return installed;
            },
            "CoverFindGraphSearchData.GetCover 10B prologue signature mismatch",
            errors);

        // 2) Install 2B.3b BotsPairData.UpdateDist 6B hook + E-core DOD worker
        _pairSlot.InstallPrologue(
            typeof(global::BotsPairData),
            nameof(global::BotsPairData.UpdateDist),
            Type.EmptyTypes,
            (fnUpdateDist, _, errs) =>
            {
                bool pairOffOk =
                    Il2CppLookup.TryGetFieldOffset<global::BotsPairData>("Person1", out int offP1, errs)
                    & Il2CppLookup.TryGetFieldOffset<global::BotsPairData>("Person2", out int offP2, errs)
                    & Il2CppLookup.TryGetFieldOffset<global::BotsPairData>("Dist", out int offDist, errs)
                    & Il2CppLookup.TryGetFieldOffset<global::BotsPairData>("Dir", out int offDir, errs);

                bool mcOk = BotLateTickNativeOpt.TryResolvePlayerMovementContextOffset(out _offPlayerMc, errs);
                bool prevOk = Il2CppLookup.TryGetFieldOffset<MovementContext>("PreviousPosition", out _offMcPrevPos, errs);
                bool deadOk = Il2CppLookup.TryGetFieldOffset<Player>("_isDeadAlready", out _offPlayerIsDead, errs);
                _posGatherReady = mcOk && prevOk && deadOk && _offPlayerMc > 0 && _offMcPrevPos > 0;
                if (!pairOffOk || !_posGatherReady) return false;

                bool installed = NativeSimd.perfopt_pair_hook_install((nuint)fnUpdateDist, offP1, offP2, offDist, offDir) != 0;
                if (installed && _ecorePairEnabled)
                {
                    StartWorker();
                }
                return installed;
            },
            "BotsPairData.UpdateDist 6B prologue signature mismatch",
            errors);

        ApplyRuntimeState();
        Hooks.FinalizeInstall(errors);
        if (errors.Count == 0)
        {
            nuint cSite = 0, pSite = 0;
            if (_coverSlot.IsLocallyInstalled) NativeSimd.perfopt_cover_hook_get_stats(null, null, null, &cSite);
            if (_pairSlot.IsLocallyInstalled) NativeSimd.perfopt_pair_hook_get_stats(null, null, &pSite);
            Plugin.Log?.LogInfo($"[CombatCoverPairOpt] Installed (GetCover=0x{cSite:X} MaxBurst={_coverMaxPerFrame}, PairUpdateDist=0x{pSite:X} ECoreMask=0x{CpuAffinityOpt.ECoreMask:X}, Enabled={_userEnabled}).");
        }
        else
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [cover_pair_opt] Partial init: {string.Join("; ", errors)}");
        }
    }

    public static void SetRaidActive(bool active)
    {
        _raidActive = active;
        if (active)
        {
            Hooks.CheckRaidEnterLateYields();
        }
        else
        {
            if (_coverSlot.IsLocallyInstalled) NativeSimd.perfopt_cover_cache_reset();
            if (_pairSlot.IsLocallyInstalled) NativeSimd.perfopt_pair_table_reset();
        }
        ApplyRuntimeState();
    }

    public static void OnRaidUpdate(int frame)
    {
        if (!_raidActive || !EffectiveEnabled || !_ecorePairEnabled || !_pairSlot.IsActiveInstalled || !_posGatherReady)
        {
            return;
        }
        if (Volatile.Read(ref _workerBusy) != 0 || !_buffersAllocated || _wakeEvent == null)
        {
            return;
        }

        GameWorld gw = Singleton<GameWorld>.Instantiated ? Singleton<GameWorld>.Instance : null;
        var reg = gw?.RegisteredPlayers;
        if (reg == null) return;

        int n = reg.Count;
        if (n <= 1) return;

        int gatherCount = 0;
        for (int i = 0; i < n && gatherCount < MaxPlayers; i++)
        {
            IPlayer ip = reg[i];
            if (ip == null) continue;
            Player p = ip.TryCast<Player>();
            if (p == null) continue;
            IntPtr pPtr = p.Pointer;
            if (pPtr == IntPtr.Zero) continue;
            if (*(IntPtr*)((byte*)pPtr + _cachedPtrOff) == IntPtr.Zero) continue;
            if (*(byte*)((byte*)pPtr + _offPlayerIsDead) != 0) continue;

            IntPtr mcPtr = *(IntPtr*)((byte*)pPtr + _offPlayerMc);
            if (mcPtr == IntPtr.Zero) continue;
            Vector3 pos = *(Vector3*)((byte*)mcPtr + _offMcPrevPos);

            _stagePlayers[gatherCount] = (nuint)pPtr;
            _stagePx[gatherCount] = pos.x;
            _stagePy[gatherCount] = pos.y;
            _stagePz[gatherCount] = pos.z;
            gatherCount++;
        }

        if (gatherCount <= 1) return;

        _pendingCount = gatherCount;
        _pendingFrame = (uint)frame;
        Volatile.Write(ref _workerBusy, 1);
        _wakeEvent.Set();
    }

    public static void OnRaidExit()
    {
        SetRaidActive(false);
    }

    public static void Shutdown()
    {
        _userEnabled = false;
        _raidActive = false;
        ApplyRuntimeState();
        StopWorker();
        Hooks.ShutdownAll();
        FreeBuffers();
    }

    private static void ApplyRuntimeState()
    {
        bool active = _raidActive && EffectiveEnabled;
        if (_coverSlot.IsLocallyInstalled)
        {
            NativeSimd.perfopt_cover_hook_set_headless_mode(PerfOptFrameDriver.IsHeadless ? 1 : 0);
            _coverSlot.SetGate(active && _coverBurstEnabled);
        }
        _pairSlot.SetGate(active && _ecorePairEnabled);
    }

    private static void StartWorker()
    {
        if (!_buffersAllocated)
        {
            _stagePlayers = (nuint*)NativeMemory.AllocZeroed((nuint)(MaxPlayers * sizeof(nuint)));
            _stagePx = (float*)NativeMemory.AllocZeroed((nuint)(MaxPlayers * sizeof(float)));
            _stagePy = (float*)NativeMemory.AllocZeroed((nuint)(MaxPlayers * sizeof(float)));
            _stagePz = (float*)NativeMemory.AllocZeroed((nuint)(MaxPlayers * sizeof(float)));
            _buffersAllocated = true;
        }
        if (_workerThread != null) return;

        _workerStop = false;
        _wakeEvent = new AutoResetEvent(false);
        _workerThread = new Thread(WorkerLoop)
        {
            IsBackground = true,
            Name = "SPT_Butter_PairDOD",
            Priority = System.Threading.ThreadPriority.Normal
        };
        _workerThread.Start();
    }

    private static void StopWorker()
    {
        if (_workerThread != null)
        {
            _workerStop = true;
            _wakeEvent?.Set();
            try { _workerThread.Join(500); } catch { }
            _workerThread = null;
        }
        _wakeEvent?.Dispose();
        _wakeEvent = null;
        Volatile.Write(ref _workerBusy, 0);
    }

    private static void FreeBuffers()
    {
        if (!_buffersAllocated) return;
        _buffersAllocated = false;
        NativeMemory.Free(_stagePlayers); _stagePlayers = null;
        NativeMemory.Free(_stagePx); _stagePx = null;
        NativeMemory.Free(_stagePy); _stagePy = null;
        NativeMemory.Free(_stagePz); _stagePz = null;
    }

    private static void WorkerLoop()
    {
        while (!_workerStop)
        {
            try
            {
                _wakeEvent.WaitOne(250);
            }
            catch
            {
                if (_workerStop) break;
            }
            if (_workerStop) break;
            if (Volatile.Read(ref _workerBusy) == 0) continue;
            try
            {
                NativeSimd.perfopt_pair_build_and_publish(
                    _pendingFrame,
                    _pendingCount,
                    _stagePlayers,
                    _stagePx,
                    _stagePy,
                    _stagePz);
                Interlocked.Increment(ref _ecoreBatches);
            }
            catch { }
            finally
            {
                Volatile.Write(ref _workerBusy, 0);
            }
        }
    }

    private static void TryRegisterCodeCavesWithTelemetry() => Hooks.RegisterAllCaves();

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "cover_pair_opt";
        public bool Enabled { get => CombatCoverPairOpt.Enabled; set => CombatCoverPairOpt.Enabled = value; }
        public bool IsHealthy => CombatCoverPairOpt.IsHealthy;
        public string HealthDetail => CombatCoverPairOpt.HealthDetail;
        public int ActiveNativeHookCount => Hooks.ActiveNativeHookCount;
        public void SetRaidActive(bool inRaid) => CombatCoverPairOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => CombatCoverPairOpt.TryRegisterCodeCavesWithTelemetry();
        public void InstallDeferredNativeHooks() => CombatCoverPairOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) => CombatCoverPairOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => CombatCoverPairOpt.OnRaidExit();
        public void Shutdown() => CombatCoverPairOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:CoverPairOpt.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:CoverPairOpt.CoverBurstEnabled", () => CoverBurstEnabled, v => CoverBurstEnabled = v);
            mutators.BindInt("perfopt:CoverPairOpt.CoverMaxPerFrame", () => CoverMaxPerFrame, v => CoverMaxPerFrame = v);
            mutators.BindInt("perfopt:CoverPairOpt.CoverFrameBudgetUs", () => CoverFrameBudgetUs, v => CoverFrameBudgetUs = v);
            mutators.BindBool("perfopt:CoverPairOpt.EcorePairEnabled", () => EcorePairEnabled, v => EcorePairEnabled = v);
        }

        public object CaptureSnapshot()
        {
            ulong cRapid = 0, cBurst = 0, cExec = 0, pHits = 0, pMiss = 0;
            nuint cSite = 0, pSite = 0;
            if (_coverSlot.IsLocallyInstalled) NativeSimd.perfopt_cover_hook_get_stats(&cRapid, &cBurst, &cExec, &cSite);
            if (_pairSlot.IsLocallyInstalled) NativeSimd.perfopt_pair_hook_get_stats(&pHits, &pMiss, &pSite);
            return new
            {
                enabled = CombatCoverPairOpt.Enabled,
                healthy = IsHealthy,
                cover_burst_enabled = CoverBurstEnabled,
                cover_max_per_frame = CoverMaxPerFrame,
                cover_frame_budget_us = CoverFrameBudgetUs,
                cover_site = NativeHookHelper.FormatAddress(cSite),
                cover_rapid_hits = cRapid,
                cover_burst_hits = cBurst,
                cover_executed = cExec,
                cover_skip_pct = NativeHookHelper.ComputePct(cRapid + cBurst, cRapid + cBurst + cExec),
                ecore_pair_enabled = EcorePairEnabled,
                os_scheduled_worker = true,
                worker_batches = Interlocked.Read(ref _ecoreBatches),
                pair_site = NativeHookHelper.FormatAddress(pSite),
                pair_hits = pHits,
                pair_misses = pMiss,
                pair_hit_pct = NativeHookHelper.ComputePct(pHits, pHits + pMiss)
            };
        }
    }
}
