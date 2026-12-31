using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.InteropServices;
using Il2CppInterop.Runtime;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using Unity.Collections;
using Unity.Jobs;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 2B.2 + 2B.4:
/// - 2B.2: Zero-wait persistent double-buffered <c>RaycastCommand.ScheduleBatch</c> pipeline
///   backing <c>EnemyPartVision.DoCastAndCacheObstacles</c> for &gt;=15m unobstructed AI rays
///   (&lt;15m CQB and obstructed/foliage/smoke rays always run 100% synchronously).
/// - 2B.4: Fail-closed startup verification probe for <c>UnityEngine.Experimental.AI.NavMeshQuery</c>
///   hashed ICalls in EFT 5.0 / Unity 6.
/// </summary>
internal static unsafe class VisionAsyncRayBatchOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    private const int BatchCapacity = 256;

    private static bool _deferPending;
    private static bool _installed;
    private static bool _yielded;
    private static bool _lateYielded;
    private static MethodBase _doCastMethod;
    private static bool _caveRegistered;
    private static bool _raidActive;
    private static volatile bool _userEnabled = true;
    private static volatile bool _presetBypass;
    private static string _healthDetail = "uninitialized";
    private static string _navProbeResult = "not_probed";

    private static bool EffectiveEnabled => _userEnabled && !_presetBypass && !_lateYielded;

    // Persistent double-buffered NativeArrays (never reallocated per frame) with cached raw pointers (zero IL2CPP interop per ray)
    private static bool _nativeArraysAllocated;
    private static readonly NativeArray<RaycastCommand>[] _cmds = new NativeArray<RaycastCommand>[2];
    private static readonly NativeArray<RaycastHit>[] _hits = new NativeArray<RaycastHit>[2];
    private static readonly RaycastCommand*[] _cmdPtrs = new RaycastCommand*[2];
    private static readonly RaycastHit*[] _hitPtrs = new RaycastHit*[2];
    private static int _writeBank;

    // In-flight batch metadata (scheduled in LateUpdate of frame N, completed in Update of frame N+1)
    private static bool _hasPending;
    private static int _pendingBank;
    private static int _pendingCount;
    private static uint _pendingFrame;
    private static JobHandle _pendingHandle;
    private static long _batchesScheduled;

    // Parallel unmanaged scratch buffers for C <-> C# marshaling (256 max)
    private static readonly nuint[][] _reqPtrs = { new nuint[BatchCapacity], new nuint[BatchCapacity] };
    private static readonly float[][] _reqOx = { new float[BatchCapacity], new float[BatchCapacity] };
    private static readonly float[][] _reqOy = { new float[BatchCapacity], new float[BatchCapacity] };
    private static readonly float[][] _reqOz = { new float[BatchCapacity], new float[BatchCapacity] };
    private static readonly float[][] _reqTx = { new float[BatchCapacity], new float[BatchCapacity] };
    private static readonly float[][] _reqTy = { new float[BatchCapacity], new float[BatchCapacity] };
    private static readonly float[][] _reqTz = { new float[BatchCapacity], new float[BatchCapacity] };
    private static readonly int[][] _reqMask = { new int[BatchCapacity], new int[BatchCapacity] };
    private static readonly byte[] _clearOut = new byte[BatchCapacity];

    public static bool Enabled
    {
        get => EffectiveEnabled;
        set
        {
            if (_userEnabled == value) return;
            _userEnabled = value;
            if (value && _installed)
            {
                EnsureNativeArrays();
                PerfOptFrameDriver.EnsureLateDriverAttached();
            }
            ApplyRuntimeState();
        }
    }

    internal static void SetPresetBypass(bool bypass)
    {
        if (_presetBypass == bypass) return;
        _presetBypass = bypass;
        if (bypass)
        {
            CompletePendingWithoutPublish();
            if (_installed) NativeSimd.perfopt_vision_batch_reset();
        }
        ApplyRuntimeState();
    }

    public static bool IsHealthy => _deferPending || _installed || _yielded;
    public static string HealthDetail => _healthDetail;
    public static string NavProbeResult => _navProbeResult;

    public static void Initialize(bool initialEnabled)
    {
        _installed = false;
        _yielded = false;
        _lateYielded = false;
        _doCastMethod = null;
        _userEnabled = initialEnabled;
        ProbeNavMeshQueryFailClosed();
        _deferPending = true;
        _healthDetail = "deferred_post_chainloader";
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!_deferPending)
        {
            return;
        }
        _deferPending = false;

        var errors = new List<string>();
        bool fnOk = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::EnemyPartVision),
            nameof(global::EnemyPartVision.DoCastAndCacheObstacles),
            new[] { typeof(EFT.BotOwner), typeof(LayerMask), typeof(Vector3), typeof(Vector3) },
            "EnemyPartVision.DoCastAndCacheObstacles",
            out MethodBase doCastMethod,
            out _,
            out IntPtr fnDoCast,
            out _yielded,
            out string yieldReason,
            errors);

        if (_yielded)
        {
            _installed = false;
            _userEnabled = false;
            _healthDetail = $"yielded ({yieldReason})";
            return;
        }

        bool offsOk =
            Il2CppLookup.TryGetFieldOffset<global::EnemyPartVision>("HasLineOfSight", out int offHasLos, errors)
            & Il2CppLookup.TryGetFieldOffset<global::EnemyPartVision>("_botToTargetLineOfSight", out int offBotLos, errors)
            & Il2CppLookup.TryGetFieldOffset<global::EnemyPartVision>("_grenadesCountAlongLine", out int offGrenades, errors)
            & Il2CppLookup.TryGetFieldOffset<global::EnemyPartVision>("_smokeCollider", out int offSmoke, errors);

        if (fnOk && offsOk && fnDoCast != IntPtr.Zero)
        {
            _installed = NativeSimd.perfopt_vision_hook_install(
                (nuint)fnDoCast, offHasLos, offBotLos, offGrenades, offSmoke) != 0;
            if (_installed)
            {
                _doCastMethod = doCastMethod;
            }
            else
            {
                errors.Add("EnemyPartVision.DoCastAndCacheObstacles 14B prologue mismatch");
            }
        }

        if (_installed && _userEnabled)
        {
            EnsureNativeArrays();
            PerfOptFrameDriver.EnsureLateDriverAttached();
        }

        ApplyRuntimeState();
        TryRegisterCodeCavesWithTelemetry();
        _healthDetail = _installed ? "ok" : string.Join("; ", errors);
        if (_installed)
        {
            nuint site = 0;
            NativeSimd.perfopt_vision_hook_get_stats(null, null, null, null, null, &site);
            Plugin.Log?.LogInfo($"[VisionAsyncRayBatchOpt] Installed (DoCastAndCacheObstacles=0x{site:X}, Cap={BatchCapacity}, Enabled={_userEnabled}, {_navProbeResult}).");
        }
        else
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [vision_async_batch] Failed init: {_healthDetail}");
        }
    }

    private static void ProbeNavMeshQueryFailClosed()
    {
        try
        {
            IntPtr pWorld = IL2CPP.il2cpp_resolve_icall("UnityEngine.Experimental.AI.NavMeshWorld::GetDefaultWorld_Injected");
            IntPtr pCreate = IL2CPP.il2cpp_resolve_icall("UnityEngine.Experimental.AI.NavMeshQuery::CreateExp");
            _navProbeResult = (pWorld == IntPtr.Zero && pCreate == IntPtr.Zero)
                ? "nav_icall_stripped_fail_closed"
                : $"nav_icall_unexpected(w=0x{pWorld:X},c=0x{pCreate:X})";
            Plugin.Log?.LogInfo($"[Wave2B.4-PoC] NavMeshQuery probe: {_navProbeResult} (0/56 native AOT methods; keeping synchronous NavMesh path safe).");
        }
        catch (Exception ex)
        {
            _navProbeResult = $"nav_probe_ex:{ex.GetType().Name}";
        }
    }

    public static void SetRaidActive(bool active)
    {
        if (active && _installed && !_lateYielded && _doCastMethod != null
            && Il2CppLookup.IsHarmonyPatched(_doCastMethod, out string lateOwners))
        {
            _lateYielded = true;
            _yielded = true;
            _userEnabled = false;
            _raidActive = false;
            _healthDetail = $"late-yielded ({lateOwners})";
            CompletePendingWithoutPublish();
            NativeSimd.perfopt_vision_batch_reset();
            NativeSimd.perfopt_vision_hook_set_enabled(0);
            Il2CppLookup.RecordYieldedSubHook("EnemyPartVision.DoCastAndCacheObstacles", $"late:{lateOwners}");
            return;
        }
        _raidActive = active;
        if (!active)
        {
            CompletePendingWithoutPublish();
            if (_installed) NativeSimd.perfopt_vision_batch_reset();
        }
        ApplyRuntimeState();
    }

    public static void OnRaidUpdate(int frame)
    {
        if (!_hasPending) return;
        CompleteAndPublishPending();
    }

    internal static void OnRaidLateUpdate(int frame)
    {
        if (!_raidActive || !EffectiveEnabled || !_installed || !_nativeArraysAllocated || _hasPending || PerfOptFrameDriver.IsHeadless)
        {
            return;
        }

        int bank = _writeBank;
        int n;
        fixed (nuint* pPtrs = _reqPtrs[bank])
        fixed (float* pOx = _reqOx[bank])
        fixed (float* pOy = _reqOy[bank])
        fixed (float* pOz = _reqOz[bank])
        fixed (float* pTx = _reqTx[bank])
        fixed (float* pTy = _reqTy[bank])
        fixed (float* pTz = _reqTz[bank])
        fixed (int* pMask = _reqMask[bank])
        {
            n = NativeSimd.perfopt_vision_batch_drain_requests(
                (uint)frame, BatchCapacity, pPtrs, pOx, pOy, pOz, pTx, pTy, pTz, pMask);
        }
        if (n <= 0) return;

        var cmds = _cmds[bank];
        var hits = _hits[bank];
        RaycastCommand* pCmds = _cmdPtrs[bank];
        if (cmds == null || hits == null || pCmds == null) return;
        var rOx = _reqOx[bank]; var rOy = _reqOy[bank]; var rOz = _reqOz[bank];
        var rTx = _reqTx[bank]; var rTy = _reqTy[bank]; var rTz = _reqTz[bank];
        var rMask = _reqMask[bank];

        for (int i = 0; i < n; i++)
        {
            Vector3 orig = new Vector3(rOx[i], rOy[i], rOz[i]);
            Vector3 delta = new Vector3(rTx[i] - rOx[i], rTy[i] - rOy[i], rTz[i] - rOz[i]);
            float dist = delta.magnitude;
            if (dist < 0.01f) dist = 0.01f;
            Vector3 dir = delta * (1.0f / dist);
            QueryParameters qp = new QueryParameters(rMask[i], false, QueryTriggerInteraction.Ignore, false);
            pCmds[i] = new RaycastCommand(orig, dir, qp, dist);
        }

        try
        {
            _pendingHandle = RaycastCommand.ScheduleBatch(
                cmds.GetSubArray(0, n),
                hits.GetSubArray(0, n),
                16,
                1,
                default);
            _pendingBank = bank;
            _pendingCount = n;
            _pendingFrame = (uint)frame;
            _hasPending = true;
            _writeBank = bank ^ 1;
            _batchesScheduled++;
        }
        catch
        {
            _hasPending = false;
            _pendingCount = 0;
        }
    }

    public static void OnRaidExit() => SetRaidActive(false);

    public static void Shutdown()
    {
        _deferPending = false;
        _userEnabled = false;
        _raidActive = false;
        CompletePendingWithoutPublish();
        ApplyRuntimeState();
        if (_installed)
        {
            if (_lateYielded)
            {
                NativeSimd.perfopt_vision_hook_set_enabled(0);
            }
            else
            {
                NativeSimd.perfopt_vision_hook_uninstall();
            }
            _installed = false;
        }
        DisposeNativeArrays();
    }

    private static void CompletePendingWithoutPublish()
    {
        if (!_hasPending) return;
        try { _pendingHandle.Complete(); } catch { }
        _hasPending = false;
        _pendingCount = 0;
    }

    private static void CompleteAndPublishPending()
    {
        if (!_hasPending) return;
        try { _pendingHandle.Complete(); }
        catch
        {
            _hasPending = false;
            _pendingCount = 0;
            return;
        }

        int bank = _pendingBank;
        int n = _pendingCount;
        uint frame = _pendingFrame;
        _hasPending = false;
        _pendingCount = 0;
        if (!_raidActive || !EffectiveEnabled || n <= 0) return;

        RaycastHit* pHits = _hitPtrs[bank];
        if (pHits == null) return;
        for (int i = 0; i < n; i++)
        {
            _clearOut[i] = (*(int*)&pHits[i].m_Collider == 0 && pHits[i].m_Distance == 0f) ? (byte)1 : (byte)0;
        }

        fixed (nuint* pPtrs = _reqPtrs[bank])
        fixed (float* pOx = _reqOx[bank])
        fixed (float* pOy = _reqOy[bank])
        fixed (float* pOz = _reqOz[bank])
        fixed (float* pTx = _reqTx[bank])
        fixed (float* pTy = _reqTy[bank])
        fixed (float* pTz = _reqTz[bank])
        fixed (int* pMask = _reqMask[bank])
        fixed (byte* pClear = _clearOut)
        {
            NativeSimd.perfopt_vision_batch_publish_results(
                frame, n, pPtrs, pOx, pOy, pOz, pTx, pTy, pTz, pMask, pClear);
        }
    }

    private static void ApplyRuntimeState()
    {
        if (_installed)
        {
            NativeSimd.perfopt_vision_hook_set_enabled(
                (_raidActive && EffectiveEnabled && !PerfOptFrameDriver.IsHeadless) ? 1 : 0);
        }
    }

    private static void EnsureNativeArrays()
    {
        if (_nativeArraysAllocated) return;
        for (int b = 0; b < 2; b++)
        {
            _cmds[b] = new NativeArray<RaycastCommand>(BatchCapacity, Allocator.Persistent, NativeArrayOptions.ClearMemory);
            _hits[b] = new NativeArray<RaycastHit>(BatchCapacity, Allocator.Persistent, NativeArrayOptions.ClearMemory);
            _cmdPtrs[b] = (RaycastCommand*)_cmds[b].m_Buffer;
            _hitPtrs[b] = (RaycastHit*)_hits[b].m_Buffer;
        }
        _nativeArraysAllocated = true;
    }

    private static void DisposeNativeArrays()
    {
        if (!_nativeArraysAllocated) return;
        _nativeArraysAllocated = false;
        for (int b = 0; b < 2; b++)
        {
            try { if (_cmds[b] != null && _cmds[b].IsCreated) _cmds[b].Dispose(); } catch { }
            try { if (_hits[b] != null && _hits[b].IsCreated) _hits[b].Dispose(); } catch { }
            _cmds[b] = null;
            _hits[b] = null;
            _cmdPtrs[b] = null;
            _hitPtrs[b] = null;
        }
    }

    public static void TryRegisterCodeCavesWithTelemetry()
    {
        NativeHookHelper.TryRegisterCave(
            ref _caveRegistered,
            _installed,
            "VisionDoCastBatchStub",
            NativeSimd.perfopt_vision_hook_get_cave);
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "vision_async_batch";
        public bool Enabled { get => VisionAsyncRayBatchOpt.Enabled; set => VisionAsyncRayBatchOpt.Enabled = value; }
        public bool IsHealthy => VisionAsyncRayBatchOpt.IsHealthy;
        public string HealthDetail => VisionAsyncRayBatchOpt.HealthDetail;
        public int ActiveNativeHookCount => (_installed && !_lateYielded) ? 1 : 0;
        public void SetRaidActive(bool inRaid) => VisionAsyncRayBatchOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => VisionAsyncRayBatchOpt.TryRegisterCodeCavesWithTelemetry();
        public void InstallDeferredNativeHooks() => VisionAsyncRayBatchOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) => VisionAsyncRayBatchOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => VisionAsyncRayBatchOpt.OnRaidExit();
        public void Shutdown() => VisionAsyncRayBatchOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:VisionAsyncBatch.Enabled", () => Enabled, v => Enabled = v);
        }

        public object CaptureSnapshot()
        {
            ulong elided = 0, syncExec = 0, enq = 0, wClear = 0, wBlk = 0;
            nuint site = 0;
            if (_installed) NativeSimd.perfopt_vision_hook_get_stats(&elided, &syncExec, &enq, &wClear, &wBlk, &site);
            return new
            {
                enabled = Enabled,
                healthy = IsHealthy,
                site = NativeHookHelper.FormatAddress(site),
                elided = elided,
                sync_executed = syncExec,
                elide_pct = NativeHookHelper.ComputePct(elided, elided + syncExec),
                enqueued = enq,
                batches_scheduled = _batchesScheduled,
                worker_clear = wClear,
                worker_blocked = wBlk,
                nav_async_poc = _navProbeResult
            };
        }
    }
}
