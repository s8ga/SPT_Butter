using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
using AnimationSystem;
using EFT;
using EFT.Ballistics;
using FastAnimatorSystem;
using Il2CppInterop.Runtime.InteropTypes.Arrays;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;
using UnityEngine.Playables;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 1–7 (Pillar 4): Three-tier AI bot animator/IK/magazine culling and occlusion classifier
/// backed by 32-byte aligned unmanaged SoA buffers and explicit AVX2+FMA3 SIMD (`perfopt_classify_bots_avx2`).
///
/// Classification tiers:
/// - `TierFull (0)`: Visible renderers, within 12m, or unoccluded inside camera frustum -> full mask.
/// - `TierOffFrustumMid (1)`: Off-frustum/occluded within 28m or in combat -> strips FBBIK/IK/Procedural.
/// - `TierOffFrustumFar (2)`: Off-frustum/occluded &gt;28m &amp; non-combat -> strips Arms + IK/Procedural.
///
/// Safety &amp; compatibility invariants:
/// - Visible bots wake up with 0-frame delay whenever any `SkinnedMeshRenderer.isVisible` turns true.
/// - Occluded demotion requires <see cref="OcclusionConfirmScans"/> consecutive invisible scans (hysteresis).
/// - Never alters `StandartBotBrain`, `BotOwner`, or `Player` logic (100% compatible with `custom AI brain layers`).
/// </summary>
internal static unsafe partial class BotAnimCullOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    private const byte BotLateFlagOccluded = 1 << 0;
    private const byte BotLateFlagCombat = 1 << 1;
    private const byte BotLateFlagDistGt8m = 1 << 2;
    private const byte BotLateFlagAi = 1 << 3;
    private const byte BotLateFlagDistGe15m = 1 << 4;
    private const byte BotLateFlagDistGe30m = 1 << 5;
    private const byte BotLateFlagInOptic = 1 << 6;
    private const byte BotLateFlagSubpixelFarVis = 1 << 7;

    private const int Capacity = 512;
    private const float NearDistSq = 12f * 12f;
    private const float FarDistSq = 28f * 28f;
    private const float SafetyRadiusMeters = 2.2f;
    private const float WallLosBypassDistSq = 10f * 10f;
    private const int WallLosBudgetPerFrame = 14;
    private const int ScanFrameStride = 4;
    private const float CosThreeDeg = 0.9986295f;

    private static readonly Dictionary<IntPtr, BotTrackedState> TrackedBots = new(64);
    private static readonly List<BotTrackedState> ActiveBotList = new(64);
    private static readonly List<IntPtr> StaleKeysScratch = new(64);
    private static readonly Dictionary<int, bool> GlassColliderCache = new(256);
    private static readonly Vector3[] RemotePeerPositions = new Vector3[32];
    private const float RemotePeerProtectDistSq = 120.0f * 120.0f;

    private static int _lastBotSetCount = -1;
    private static int _lastSyncFrame = -1000;
    private static int _lastScanFrame = -1000;
    private static int _losCursor;
    private static int _wallLosMask;
    private static int _highPolyLayer = -2;
    private static long _wallLosChecks;
    private static long _wallLosRays;
    private static int _lastWallLosOccluded;
    private static Vector3 _lastCamForward;
    private static Vector3 _lastOpticForward;
    private static bool _lastHadOptic;
    private static bool _forceRescan = true;

    private static BotTrackedState[] _scratchStates;

    // 32-byte aligned unmanaged SoA buffers (zero GC allocation per frame)
    private static bool _buffersAllocated;
    private static int _cachedPtrOff = Il2CppLookup.FallbackCachedPtrOffset;
    private static int _offBotIsDead = -1;
    private static int _offBotMemory = -1;
    private static int _offMemGoalEnemy = -1;
    private static int _offPlayerIsDead = -1;
    private static int _offBotShootData = -1;
    private static int _offShootDataShooting = -1;
    private static int _offShootDataLastTrigger = -1;
    private static bool _nativeStateOffsetsValid;
    private static bool _shootingOffsetsValid;
    private static delegate* unmanaged[Cdecl]<Vector3*, IntPtr, IntPtr, Vector3*> _fnTransformGetPos;
    private static IntPtr _miTransformGetPos;
    private static MagReturnToPoolPatch _magReturnPatch;

    private static float* _px;
    private static float* _py;
    private static float* _pz;
    private static float* _radius;
    private static byte* _flags;
    private static byte* _outTier;
    private static byte* _outVisMask;
    private static float* _planeNx;
    private static float* _planeNy;
    private static float* _planeNz;
    private static float* _planeDist;
    private static float* _opticNx;
    private static float* _opticNy;
    private static float* _opticNz;
    private static float* _opticDist;
    private static nuint* _syncPlayers;
    private static byte* _syncFlags;
    private static nuint* _syncShootDatas;
    private static byte* _syncShootingWarm;
    private static nuint* _shootDataScratch;
    private static byte* _shootingWarmScratch;
    private static nuint* _animBodyPtrs;
    private static nuint* _animArmsPtrs;
    private static nuint* _animBodyGraphPtrs;
    private static nuint* _animArmsGraphPtrs;
    private static nuint* _animPhaseKeys;
    private static byte* _animTiers;
    private static byte* _animBuckets;

    private static volatile bool _enabled = true;
    private static volatile bool _presetBypass;
    private static volatile bool _farCullCompletely;
    private static volatile bool _enableOcclusionCull = true;
    private static volatile bool _cullMagVisuals = true;
    private static volatile bool _animStrideEnabled;
    private static int _occlusionConfirmScans = 3;
    private static int _visibleExemptionMode = 0; // 1 = AngularAdaptive, 0 = Strict100Pct
    private static float _unscopedIkMinPixels = 1.0f;
    private static string _activePresetName = "Fidelity";
    private static volatile int _visibleAiTargetHz = 0;
    private static volatile float _visibleAiFullRateMeters = 18.0f;

    private static int _lastTier0;
    private static int _lastTier1;
    private static int _lastTier2;
    private static int _lastOccludedDemoted;
    private static int _lastMagDisabled;
    private static int _lastInOpticBots;
    private static int _lastSubpixelFarVisBots;
    private static int _lastVisCappedBots;
    private static int _lastShootingWarmBots;
    private static float _lastUnscopedIkCutoffM = 18.0f;
    private static long _scanCount;
    private static long _skippedScanFrames;
    private static long _playableEvalCount;

    public static bool Enabled
    {
        get => _enabled && !_presetBypass;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            if (value && !_presetBypass)
            {
                _forceRescan = true;
            }
            else if (!value)
            {
                RestoreAllTracked();
            }
        }
    }

    public static bool EngineAndPhysicsOnly => _presetBypass;

    public static bool FarCullCompletely
    {
        get => _farCullCompletely;
        set
        {
            if (_farCullCompletely == value) return;
            _farCullCompletely = value;
            _forceRescan = true;
            // Force re-application of Tier 2 cullingMode cleanly
            foreach (var kv in TrackedBots)
            {
                if (kv.Value.CurrentTier == NativeSimd.TierOffFrustumFar)
                {
                    kv.Value.CurrentTier = byte.MaxValue;
                }
            }
        }
    }

    public static bool EnableOcclusionCull
    {
        get => _enableOcclusionCull;
        set
        {
            if (_enableOcclusionCull == value) return;
            _enableOcclusionCull = value;
            _forceRescan = true;
        }
    }

    public static int OcclusionConfirmScans
    {
        get => _occlusionConfirmScans;
        set
        {
            int clamped = Math.Clamp(value, 1, 12);
            if (_occlusionConfirmScans == clamped) return;
            _occlusionConfirmScans = clamped;
            _forceRescan = true;
        }
    }

    public static bool CullMagVisuals
    {
        get => _cullMagVisuals;
        set
        {
            if (_cullMagVisuals == value) return;
            _cullMagVisuals = value;
            _forceRescan = true;
            if (!value)
            {
                for (int i = 0; i < ActiveBotList.Count; i++)
                {
                    RestoreMagVisuals(ActiveBotList[i]);
                }
                _lastMagDisabled = 0;
            }
        }
    }

    public static bool AnimStrideEnabled
    {
        get => _animStrideEnabled;
        set
        {
            if (_animStrideEnabled == value) return;
            _animStrideEnabled = value;
            if (!value)
            {
                RestoreAllPlayableGraphs();
            }
        }
    }

    public static int VisibleExemptionMode
    {
        get => _visibleExemptionMode;
        set
        {
            int clamped = Math.Clamp(value, 0, 1);
            if (_visibleExemptionMode == clamped) return;
            _visibleExemptionMode = clamped;
            _forceRescan = true;
        }
    }

    public static float UnscopedIkMinPixels
    {
        get => _unscopedIkMinPixels;
        set
        {
            float clamped = Math.Clamp(value, 0.25f, 4.0f);
            if (Math.Abs(_unscopedIkMinPixels - clamped) < 1e-4f) return;
            _unscopedIkMinPixels = clamped;
            _forceRescan = true;
        }
    }

    public static int LastInOpticBots => _lastInOpticBots;
    public static int LastSubpixelFarVisBots => _lastSubpixelFarVisBots;
    public static int LastVisCappedBots => _lastVisCappedBots;
    public static float LastUnscopedIkCutoffMeters => _lastUnscopedIkCutoffM;

    public static string ActivePresetName
    {
        get => _activePresetName;
        set => ApplyPreset(value, _visibleAiTargetHz, _visibleAiFullRateMeters);
    }

    public static int VisibleAiTargetHz
    {
        get => _visibleAiTargetHz;
        set
        {
            int clamped = value <= 0 ? 0 : Math.Clamp(value, 30, 240);
            if (_visibleAiTargetHz == clamped) return;
            _visibleAiTargetHz = clamped;
            ApplyVisibleCapPeriod();
            _forceRescan = true;
        }
    }

    public static float VisibleAiFullRateMeters
    {
        get => _visibleAiFullRateMeters;
        set
        {
            float clamped = Math.Clamp(value, 0.0f, 30.0f);
            if (MathF.Abs(_visibleAiFullRateMeters - clamped) < 1e-4f) return;
            _visibleAiFullRateMeters = clamped;
            _forceRescan = true;
        }
    }

    public static void ApplyPreset(string presetName, int customHz = 0, float customFullRateMeters = 18.0f)
    {
        bool engineOnly = string.Equals(presetName, "EngineAndPhysicsOnly", StringComparison.OrdinalIgnoreCase);
        if (engineOnly)
        {
            _activePresetName = "EngineAndPhysicsOnly";
            _visibleAiTargetHz = 0;
            _visibleAiFullRateMeters = Math.Clamp(customFullRateMeters, 0.0f, 30.0f);
        }
        else if (string.Equals(presetName, "Fidelity", StringComparison.OrdinalIgnoreCase)
            || string.IsNullOrWhiteSpace(presetName))
        {
            _activePresetName = "Fidelity";
            _visibleAiTargetHz = 0;
            _visibleAiFullRateMeters = Math.Clamp(customFullRateMeters, 0.0f, 30.0f);
        }
        else if (string.Equals(presetName, "Balanced60Hz", StringComparison.OrdinalIgnoreCase))
        {
            _activePresetName = "Balanced60Hz";
            _visibleAiTargetHz = 60;
            _visibleAiFullRateMeters = 18.0f;
        }
        else
        {
            _activePresetName = "Custom";
            _visibleAiTargetHz = customHz <= 0 ? 0 : Math.Clamp(customHz, 30, 240);
            _visibleAiFullRateMeters = Math.Clamp(customFullRateMeters, 0.0f, 30.0f);
        }

        SetAiPresetBypass(engineOnly);
        ApplyVisibleCapPeriod();
        _forceRescan = true;
    }

    internal static void SyncPresetBypassToModules()
    {
        SetAiPresetBypass(_presetBypass, forcePropagate: true);
    }

    private static void SetAiPresetBypass(bool bypass, bool forcePropagate = false)
    {
        bool changed = _presetBypass != bypass;
        _presetBypass = bypass;
        if (changed || forcePropagate)
        {
            if (bypass)
            {
                RestoreAllTracked();
                NativeSimd.perfopt_bot_late_clear_bots();
                UnityAnimFilterOpt.ClearBots();
                _lastTier0 = 0;
                _lastTier1 = 0;
                _lastTier2 = 0;
                _lastOccludedDemoted = 0;
                _lastMagDisabled = 0;
                _lastWallLosOccluded = 0;
            }
            else if (changed)
            {
                _forceRescan = true;
            }

            BotLateTickNativeOpt.SetPresetBypass(bypass);
            UnityAnimFilterOpt.Instance.SetPresetBypass(bypass);
            BotCombatRayNativeOpt.Instance.SetPresetBypass(bypass);
            BotCastNativeOpt.Instance.SetPresetBypass(bypass);
            BotsControllerOpt.SetPresetBypass(bypass);
            BotHearingPathOpt.SetPresetBypass(bypass);
            CombatCoverPairOpt.SetPresetBypass(bypass);
            VisionAsyncRayBatchOpt.SetPresetBypass(bypass);
        }
    }

    private static void ApplyVisibleCapPeriod()
    {
        int hz = _visibleAiTargetHz;
        uint periodUs = hz > 0 ? (uint)Math.Clamp((int)MathF.Round(1_000_000f / hz), 4166, 50000) : 0u;
        NativeSimd.perfopt_bot_late_set_visible_period_us(periodUs);
        UnityAnimFilterOpt.Instance.VisiblePeriodUs = periodUs;
    }

    public static int TrackedBotCount => TrackedBots.Count;
    public static int LastTier0 => _lastTier0;
    public static int LastTier1 => _lastTier1;
    public static int LastTier2 => _lastTier2;
    public static int LastOccludedDemoted => _lastOccludedDemoted;
    public static int LastMagVisualsDisabled => _lastMagDisabled;
    public static long ScanCount => Volatile.Read(ref _scanCount);
    public static long SkippedScanFrames => Volatile.Read(ref _skippedScanFrames);
    public static long PlayableEvalCount => Volatile.Read(ref _playableEvalCount);

    internal static bool IsPlayerVisible(IntPtr playerPtr)
        => playerPtr != IntPtr.Zero && TrackedBots.TryGetValue(playerPtr, out var st) && st.LastVisible;

    internal static bool TryGetCachedCullInfo(IntPtr playerPtr, out bool isVisible, out float distSq)
    {
        if (playerPtr != IntPtr.Zero && TrackedBots.TryGetValue(playerPtr, out var st))
        {
            isVisible = st.LastVisible;
            distSq = st.LastDistSq;
            return true;
        }
        isVisible = false;
        distSq = 0f;
        return false;
    }

    public static void Initialize(
        bool initialEnabled,
        bool farCullCompletely,
        bool enableOcclusionCull = true,
        int occlusionConfirmScans = 3,
        string visibleExemptionMode = "Strict100Pct",
        float unscopedIkMinPixels = 1.0f,
        string presetName = "Fidelity",
        int visibleAiTargetHz = 0,
        float visibleAiFullRateMeters = 18.0f)
    {
        EnsureBuffersAllocated();
        _cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;
        var offsetErrors = new List<string>();
        _nativeStateOffsetsValid =
            Il2CppLookup.TryGetFieldOffset<BotOwner>("IsDead", out _offBotIsDead, offsetErrors)
            & Il2CppLookup.TryGetFieldOffset<BotOwner>("Memory", out _offBotMemory, offsetErrors)
            & Il2CppLookup.TryGetFieldOffset<EFT.BotMemory>("_goalEnemy", out _offMemGoalEnemy, offsetErrors)
            & Il2CppLookup.TryGetFieldOffset<Player>("_isDeadAlready", out _offPlayerIsDead, offsetErrors);

        _shootingOffsetsValid =
            Il2CppLookup.TryGetFieldOffset<BotOwner>("ShootData", out _offBotShootData, null)
            & Il2CppLookup.TryGetFieldOffset<global::ShootData>("Shooting", out _offShootDataShooting, null)
            & Il2CppLookup.TryGetFieldOffset<global::ShootData>("LastTriggerPressd", out _offShootDataLastTrigger, null);
        NativeSimd.perfopt_bot_late_set_shoot_offset(_shootingOffsetsValid ? _offShootDataShooting : -1);

        bool tfGetPosOk = Il2CppLookup.TryGetDirectMethod(
            typeof(Transform),
            "get_position",
            Type.EmptyTypes,
            out _miTransformGetPos,
            out IntPtr fnTransformGetPos,
            offsetErrors);
        _fnTransformGetPos = tfGetPosOk && fnTransformGetPos != IntPtr.Zero
            ? (delegate* unmanaged[Cdecl]<Vector3*, IntPtr, IntPtr, Vector3*>)fnTransformGetPos
            : null;

        PatchHelper.TryEnable(ref _magReturnPatch, "bot_cull", out _);

        _enabled = initialEnabled;
        _farCullCompletely = farCullCompletely;
        _enableOcclusionCull = enableOcclusionCull;
        _occlusionConfirmScans = Math.Clamp(occlusionConfirmScans, 1, 12);
        _visibleExemptionMode = string.Equals(visibleExemptionMode, "Strict100Pct", StringComparison.OrdinalIgnoreCase) ? 0 : 1;
        _unscopedIkMinPixels = Math.Clamp(unscopedIkMinPixels, 0.25f, 4.0f);
        ApplyPreset(presetName, visibleAiTargetHz, visibleAiFullRateMeters);
        _forceRescan = true;
    }

    public static void OnRaidExit()
    {
        RestoreAllTracked();
        TrackedBots.Clear();
        ActiveBotList.Clear();
        GlassColliderCache.Clear();
        NativeSimd.perfopt_bot_late_clear_bots();
        UnityAnimFilterOpt.ClearBots();
        _lastBotSetCount = -1;
        _lastSyncFrame = -1000;
        _lastScanFrame = -1000;
        _lastHadOptic = false;
        _forceRescan = true;
        _lastTier0 = 0;
        _lastTier1 = 0;
        _lastTier2 = 0;
        _lastOccludedDemoted = 0;
        _lastWallLosOccluded = 0;
        _losCursor = 0;
        _lastMagDisabled = 0;
        _lastInOpticBots = 0;
        _lastSubpixelFarVisBots = 0;
        _lastVisCappedBots = 0;
        _lastShootingWarmBots = 0;
    }

    public static void Shutdown()
    {
        _enabled = false;
        OnRaidExit();
        PatchHelper.SafeDisable(ref _magReturnPatch);
        FreeBuffers();
    }

    private static void EnsureBuffersAllocated()
    {
        if (_buffersAllocated) return;
        _buffersAllocated = true;
        _scratchStates = new BotTrackedState[Capacity];

        _px = (float*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(float)), 32);
        _py = (float*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(float)), 32);
        _pz = (float*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(float)), 32);
        _radius = (float*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(float)), 32);
        _flags = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);
        _outTier = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);
        _outVisMask = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);

        _planeNx = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);
        _planeNy = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);
        _planeNz = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);
        _planeDist = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);
        _opticNx = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);
        _opticNy = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);
        _opticNz = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);
        _opticDist = (float*)NativeMemory.AlignedAlloc((nuint)(8 * sizeof(float)), 32);

        _syncPlayers = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _syncFlags = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);
        _syncShootDatas = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _syncShootingWarm = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);
        _shootDataScratch = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _shootingWarmScratch = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);
        _animBodyPtrs = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _animArmsPtrs = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _animBodyGraphPtrs = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _animArmsGraphPtrs = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _animPhaseKeys = (nuint*)NativeMemory.AlignedAlloc((nuint)(Capacity * sizeof(nuint)), 32);
        _animTiers = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);
        _animBuckets = (byte*)NativeMemory.AlignedAlloc((nuint)Capacity, 32);
    }

    private static void FreeBuffers()
    {
        if (!_buffersAllocated) return;
        _buffersAllocated = false;
        NativeMemory.AlignedFree(_px); _px = null;
        NativeMemory.AlignedFree(_py); _py = null;
        NativeMemory.AlignedFree(_pz); _pz = null;
        NativeMemory.AlignedFree(_radius); _radius = null;
        NativeMemory.AlignedFree(_flags); _flags = null;
        NativeMemory.AlignedFree(_outTier); _outTier = null;
        NativeMemory.AlignedFree(_outVisMask); _outVisMask = null;
        NativeMemory.AlignedFree(_planeNx); _planeNx = null;
        NativeMemory.AlignedFree(_planeNy); _planeNy = null;
        NativeMemory.AlignedFree(_planeNz); _planeNz = null;
        NativeMemory.AlignedFree(_planeDist); _planeDist = null;
        NativeMemory.AlignedFree(_opticNx); _opticNx = null;
        NativeMemory.AlignedFree(_opticNy); _opticNy = null;
        NativeMemory.AlignedFree(_opticNz); _opticNz = null;
        NativeMemory.AlignedFree(_opticDist); _opticDist = null;
        NativeMemory.AlignedFree(_syncPlayers); _syncPlayers = null;
        NativeMemory.AlignedFree(_syncFlags); _syncFlags = null;
        NativeMemory.AlignedFree(_syncShootDatas); _syncShootDatas = null;
        NativeMemory.AlignedFree(_syncShootingWarm); _syncShootingWarm = null;
        NativeMemory.AlignedFree(_shootDataScratch); _shootDataScratch = null;
        NativeMemory.AlignedFree(_shootingWarmScratch); _shootingWarmScratch = null;
        NativeMemory.AlignedFree(_animBodyPtrs); _animBodyPtrs = null;
        NativeMemory.AlignedFree(_animArmsPtrs); _animArmsPtrs = null;
        NativeMemory.AlignedFree(_animBodyGraphPtrs); _animBodyGraphPtrs = null;
        NativeMemory.AlignedFree(_animArmsGraphPtrs); _animArmsGraphPtrs = null;
        NativeMemory.AlignedFree(_animPhaseKeys); _animPhaseKeys = null;
        NativeMemory.AlignedFree(_animTiers); _animTiers = null;
        NativeMemory.AlignedFree(_animBuckets); _animBuckets = null;
        _scratchStates = null;
    }

    private static void NormalizeFrustumPlane(float a, float b, float c, float d, float* nx, float* ny, float* nz, float* dist, int idx)
    {
        float lenSq = a * a + b * b + c * c;
        if (lenSq > 1e-12f)
        {
            float inv = 1f / MathF.Sqrt(lenSq);
            nx[idx] = a * inv;
            ny[idx] = b * inv;
            nz[idx] = c * inv;
            dist[idx] = d * inv;
        }
        else
        {
            nx[idx] = 0f;
            ny[idx] = 1f;
            nz[idx] = 0f;
            dist[idx] = 1e6f;
        }
    }

    private static void ExtractFrustumPlanes(Camera cam, float* nx, float* ny, float* nz, float* dist)
    {
        Matrix4x4 m = cam.cullingMatrix;
        NormalizeFrustumPlane(m.m30 + m.m00, m.m31 + m.m01, m.m32 + m.m02, m.m33 + m.m03, nx, ny, nz, dist, 0);
        NormalizeFrustumPlane(m.m30 - m.m00, m.m31 - m.m01, m.m32 - m.m02, m.m33 - m.m03, nx, ny, nz, dist, 1);
        NormalizeFrustumPlane(m.m30 + m.m10, m.m31 + m.m11, m.m32 + m.m12, m.m33 + m.m13, nx, ny, nz, dist, 2);
        NormalizeFrustumPlane(m.m30 - m.m10, m.m31 - m.m11, m.m32 - m.m12, m.m33 - m.m13, nx, ny, nz, dist, 3);
        NormalizeFrustumPlane(m.m30 + m.m20, m.m31 + m.m21, m.m32 + m.m22, m.m33 + m.m23, nx, ny, nz, dist, 4);
        NormalizeFrustumPlane(m.m30 - m.m20, m.m31 - m.m21, m.m32 - m.m22, m.m33 - m.m23, nx, ny, nz, dist, 5);
    }

    private static int GetWallLosMask()
    {
        if (_wallLosMask != 0) return _wallLosMask;
        try
        {
            int mask = global::LayersMaskController.HighPolyWithTerrainMask.value;
            if (mask == 0)
            {
                int terr = LayerMask.NameToLayer("Terrain");
                int hp = LayerMask.NameToLayer("HighPolyCollider");
                if (terr >= 0) mask |= 1 << terr;
                if (hp >= 0) mask |= 1 << hp;
            }
            int door = LayerMask.NameToLayer("DoorLowPolyCollider");
            if (door >= 0) mask |= 1 << door;
            _wallLosMask = mask;
        }
        catch { }
        return _wallLosMask;
    }

    private static bool IsSphereInPlanes(float x, float y, float z, float r, float* nx, float* ny, float* nz, float* dist)
    {
        float negR = -r;
        for (int p = 0; p < 6; p++)
        {
            if ((nx[p] * x + ny[p] * y + nz[p] * z + dist[p]) < negR) return false;
        }
        return true;
    }

    private static bool TryGetBotPosition(BotTrackedState st, out Vector3 pos)
    {
        pos = default;
        if (st == null || st.BotPtr == IntPtr.Zero || st.PlayerPtr == IntPtr.Zero) return false;

        if (_nativeStateOffsetsValid)
        {
            if (*(IntPtr*)((byte*)st.PlayerPtr + _cachedPtrOff) == IntPtr.Zero) return false;
            if (*(byte*)((byte*)st.BotPtr + _offBotIsDead) != 0) return false;
            if (*(byte*)((byte*)st.PlayerPtr + _offPlayerIsDead) != 0) return false;
        }
        else
        {
            try
            {
                if (st.Bot == null || st.Player == null || st.Bot.IsDead) return false;
                var health = st.Player.HealthController;
                if (health == null || !health.IsAlive) return false;
            }
            catch { return false; }
        }

        // Skip dormant/ghost-mode bots (e.g. ORBIT DormancySystem calling SetActive(false)).
        if (st.PlayerGameObject != null && st.PlayerGameObjectPtr != IntPtr.Zero)
        {
            if (*(IntPtr*)((byte*)st.PlayerGameObjectPtr + _cachedPtrOff) == IntPtr.Zero) return false;
            if (!st.PlayerGameObject.activeInHierarchy) return false;
        }

        if (_fnTransformGetPos != null && st.PlayerTransformPtr != IntPtr.Zero)
        {
            IntPtr tfNative = *(IntPtr*)((byte*)st.PlayerTransformPtr + _cachedPtrOff);
            if (tfNative != IntPtr.Zero)
            {
                Vector3 tmp = default;
                _fnTransformGetPos(&tmp, st.PlayerTransformPtr, _miTransformGetPos);
                pos = tmp;
                return true;
            }
        }
        try
        {
            pos = st.PlayerTransform != null ? st.PlayerTransform.position : st.Player.Position;
            return true;
        }
        catch { return false; }
    }

    private static bool IsGlassHit(Collider col)
    {
        if (col == null) return false;
        int instanceId = col.GetInstanceID();
        if (GlassColliderCache.TryGetValue(instanceId, out bool cached)) return cached;

        int hp = _highPolyLayer;
        if (hp == -2)
        {
            hp = LayerMask.NameToLayer("HighPolyCollider");
            _highPolyLayer = hp;
        }

        bool isGlass = false;
        if (hp < 0 || col.gameObject.layer == hp)
        {
            BallisticCollider bc = col.GetComponent<BallisticCollider>();
            if (bc != null)
            {
                MaterialType mt = bc.TypeOfMaterial;
                isGlass = mt == MaterialType.Glass
                    || mt == MaterialType.GlassShattered
                    || mt == MaterialType.GlassVisor
                    || mt == MaterialType.Grate;
            }
            else
            {
                string colName = col.name;
                isGlass = colName != null && colName.IndexOf("glass", StringComparison.OrdinalIgnoreCase) >= 0;
            }
        }

        if (GlassColliderCache.Count < 4096)
        {
            GlassColliderCache[instanceId] = isGlass;
        }
        return isGlass;
    }

    private static bool TestLosSegment(Vector3 camOrigin, Vector3 pt, int mask)
    {
        Vector3 dir = pt - camOrigin;
        float lenSq = dir.sqrMagnitude;
        if (lenSq <= 0.45f * 0.45f) return true;
        float len = MathF.Sqrt(lenSq);
        if (len <= 0.45f) return true;
        Vector3 inv = dir / len;
        Vector3 start = camOrigin + inv * 0.15f;
        float remaining = len - 0.43f;
        if (remaining <= 0.02f) return true;

        for (int step = 0; step < 3; step++)
        {
            Interlocked.Increment(ref _wallLosRays);
            if (!Physics.Raycast(start, inv, out RaycastHit hit, remaining, mask, QueryTriggerInteraction.Ignore))
            {
                return true;
            }
            if (step >= 2 || !IsGlassHit(hit.collider))
            {
                return false;
            }
            float advance = hit.distance + 0.08f;
            if (advance >= remaining) return true;
            start = hit.point + inv * 0.08f;
            remaining -= advance;
        }
        return false;
    }

    private static bool HasClearStaticLosFrom(Vector3 camOrigin, Vector3 footPos, int mask)
    {
        // Short-circuit 5-point silhouette probe: chest, head, low/prone, left/right shoulder.
        if (TestLosSegment(camOrigin, new Vector3(footPos.x, footPos.y + 1.25f, footPos.z), mask)) return true;
        if (TestLosSegment(camOrigin, new Vector3(footPos.x, footPos.y + 1.65f, footPos.z), mask)) return true;
        if (TestLosSegment(camOrigin, new Vector3(footPos.x, footPos.y + 0.55f, footPos.z), mask)) return true;

        float sx = footPos.x - camOrigin.x;
        float sz = footPos.z - camOrigin.z;
        float horizSq = sx * sx + sz * sz;
        if (horizSq > 1e-4f)
        {
            float invH = 1.0f / MathF.Sqrt(horizSq);
            float rx = -sz * invH * 0.42f;
            float rz = sx * invH * 0.42f;
            if (TestLosSegment(camOrigin, new Vector3(footPos.x + rx, footPos.y + 1.15f, footPos.z + rz), mask)) return true;
            if (TestLosSegment(camOrigin, new Vector3(footPos.x - rx, footPos.y + 1.15f, footPos.z - rz), mask)) return true;
        }
        return false;
    }

    private static void TickInFrustumWallLos(int frame, Vector3 camPos, bool hasOptic, Camera opticCam)
    {
        int mask = GetWallLosMask();
        int total = ActiveBotList.Count;
        if (mask == 0 || total == 0) return;
        _ = opticCam;

        int cursor = _losCursor;
        if ((uint)cursor >= (uint)total) cursor = 0;

        int tested = 0;
        for (int visited = 0; visited < total && tested < WallLosBudgetPerFrame; visited++)
        {
            int idx = cursor++;
            if (cursor >= total) cursor = 0;

            BotTrackedState st = ActiveBotList[idx];
            if (!TryGetBotPosition(st, out Vector3 pos)) continue;

            float cy = pos.y + 0.95f;
            float dx = pos.x - camPos.x;
            float dy = cy - camPos.y;
            float dz = pos.z - camPos.z;
            float distSq = dx * dx + dy * dy + dz * dz;
            if (distSq <= WallLosBypassDistSq) continue;

            bool inMain = IsSphereInPlanes(pos.x, cy, pos.z, SafetyRadiusMeters, _planeNx, _planeNy, _planeNz, _planeDist);
            bool inOptic = hasOptic && IsSphereInPlanes(pos.x, cy, pos.z, SafetyRadiusMeters, _opticNx, _opticNy, _opticNz, _opticDist);
            if (inOptic)
            {
                st.WallOccluded = false;
                st.OccludedScanStreak = 0;
                continue;
            }
            if (!inMain) continue;

            if (!IsAnyCachedRendererVisible(st.BodyRenderers)) continue;

            tested++;
            st.LastLosFrame = frame;
            Interlocked.Increment(ref _wallLosChecks);

            bool clear = HasClearStaticLosFrom(camPos, pos, mask);

            if (clear)
            {
                st.OccludedScanStreak = 0;
                st.LastVisible = true;
                if (st.WallOccluded)
                {
                    st.WallOccluded = false;
                    ApplyTier(st.PlayerPtr, st, NativeSimd.TierFull);
                    _forceRescan = true;
                }
            }
            else
            {
                if (st.OccludedScanStreak < 1000) st.OccludedScanStreak++;
                if (!st.WallOccluded && st.OccludedScanStreak >= _occlusionConfirmScans)
                {
                    st.WallOccluded = true;
                    _forceRescan = true;
                }
            }
        }
        _losCursor = cursor;
    }

    private static int CollectRemoteHumanPeers()
    {
        if (!PerfOptFrameDriver.IsFikaLoaded || PerfOptFrameDriver.IsHeadless)
        {
            return 0;
        }
        try
        {
            GameWorld gw = Comfort.Common.Singleton<GameWorld>.Instantiated ? Comfort.Common.Singleton<GameWorld>.Instance : null;
            var aliveList = gw?.AllAlivePlayersList;
            if (aliveList == null) return 0;
            int total = aliveList.Count;
            int found = 0;
            for (int i = 0; i < total && found < RemotePeerPositions.Length; i++)
            {
                Player p = aliveList[i];
                if (p == null || p.Pointer == IntPtr.Zero) continue;
                if (*(IntPtr*)((byte*)p.Pointer + _cachedPtrOff) == IntPtr.Zero) continue;
                if (p.IsYourPlayer || p.IsAI) continue;
                if (_nativeStateOffsetsValid && *(byte*)((byte*)p.Pointer + _offPlayerIsDead) != 0) continue;
                RemotePeerPositions[found++] = p.Position;
            }
            return found;
        }
        catch
        {
            return 0;
        }
    }

    private static bool IsWithinRemotePeerRange(float x, float y, float z, int peerCount)
    {
        for (int p = 0; p < peerCount; p++)
        {
            Vector3 rp = RemotePeerPositions[p];
            float dx = x - rp.x;
            float dy = y - rp.y;
            float dz = z - rp.z;
            if ((dx * dx + dy * dy + dz * dz) <= RemotePeerProtectDistSq)
            {
                return true;
            }
        }
        return false;
    }

    internal static void OnRaidUpdate(int frame)
    {
        if (PerfOptFrameDriver.IsHeadless)
        {
            if (TrackedBots.Count > 0) OnRaidExit();
            return;
        }

        // Even when animator culling is disabled, keep feeding the native AI late-tick / anim-filter tables
        // whenever BotLateTickNativeOpt, tier-aware GroundCollisionRaycast, or UnityAnimFilterOpt need per-bot flags.
        bool effectiveEnabled = _enabled && !_presetBypass;
        bool syncAnimFilter = UnityAnimFilterOpt.IsActiveForSync;
        bool syncOnly = !effectiveEnabled && (BotLateTickNativeOpt.NeedsBotSync || syncAnimFilter);
        if ((!effectiveEnabled && !syncOnly) || !_buffersAllocated)
        {
            return;
        }

        BotsController botsController = GetBotsController();
        var botSet = botsController?.Bots?._internalStorage;
        if (botSet == null || botSet.Count == 0)
        {
            _lastTier0 = 0;
            _lastTier1 = 0;
            _lastTier2 = 0;
            return;
        }

        if (!PerfOptFrameDriver.HasCamera || PerfOptFrameDriver.MainCamera == null)
        {
            return;
        }
        Camera cam = PerfOptFrameDriver.MainCamera;

        int botSetCount = botSet.Count;
        if (botSetCount != _lastBotSetCount || (frame - _lastSyncFrame) >= 30)
        {
            if (botSetCount != _lastBotSetCount)
            {
                _forceRescan = true;
            }
            SyncBotsFromSet(botSet, frame);
            _lastBotSetCount = botSetCount;
            _lastSyncFrame = frame;
        }

        if (ActiveBotList.Count == 0)
        {
            _lastTier0 = 0;
            _lastTier1 = 0;
            _lastTier2 = 0;
            _lastMagDisabled = 0;
            return;
        }

        Vector3 camPos = PerfOptFrameDriver.CameraPosition;
        Vector3 camFwd = PerfOptFrameDriver.CameraForward;
        bool hasOptic = PerfOptFrameDriver.HasOpticCamera && PerfOptFrameDriver.OpticCamera != null;
        Vector3 opticFwd = hasOptic ? PerfOptFrameDriver.OpticCameraForward : default;

        bool extractPlanesNeeded = _forceRescan
            || (frame - _lastScanFrame) >= ScanFrameStride
            || Vector3.Dot(camFwd, _lastCamForward) < CosThreeDeg
            || hasOptic != _lastHadOptic
            || (hasOptic && Vector3.Dot(opticFwd, _lastOpticForward) < CosThreeDeg)
            || (effectiveEnabled && _enableOcclusionCull && ActiveBotList.Count > 0);

        if (extractPlanesNeeded)
        {
            ExtractFrustumPlanes(cam, _planeNx, _planeNy, _planeNz, _planeDist);
            if (hasOptic)
            {
                ExtractFrustumPlanes(PerfOptFrameDriver.OpticCamera, _opticNx, _opticNy, _opticNz, _opticDist);
            }
        }

        if (effectiveEnabled && _enableOcclusionCull && ActiveBotList.Count > 0)
        {
            TickInFrustumWallLos(frame, camPos, hasOptic, PerfOptFrameDriver.OpticCamera);
        }

        bool shouldScan = _forceRescan
            || (frame - _lastScanFrame) >= ScanFrameStride
            || Vector3.Dot(camFwd, _lastCamForward) < CosThreeDeg
            || hasOptic != _lastHadOptic
            || (hasOptic && Vector3.Dot(opticFwd, _lastOpticForward) < CosThreeDeg);

        if (!shouldScan)
        {
            _skippedScanFrames++;
            if (effectiveEnabled && _animStrideEnabled)
            {
                TickPlayableAnimatorCadence(frame);
            }
            return;
        }

        _lastScanFrame = frame;
        _lastCamForward = camFwd;
        _lastHadOptic = hasOptic;
        _lastOpticForward = opticFwd;
        _forceRescan = false;
        _scanCount++;

        float mainPx = PerfOptFrameDriver.MainPxScale;
        float closeDist = Math.Clamp(0.0117f * mainPx, 6.0f, 32.0f);
        float midDist = Math.Clamp(0.0220f * mainPx, 12.0f, 60.0f);
        float offFrustumFarDist = Math.Clamp((0.0420f / Math.Max(0.25f, _unscopedIkMinPixels)) * mainPx, 18.0f, 140.0f);
        float closeSq = closeDist * closeDist;
        float nearSq = midDist * midDist;
        float offFrustumFarSq = offFrustumFarDist * offFrustumFarDist;

        int wallLosOccCount = 0;
        int count = 0;
        float nowTime = Time.time;

        for (int i = 0; i < ActiveBotList.Count && count < Capacity; i++)
        {
            BotTrackedState st = ActiveBotList[i];
            if (!TryGetBotPosition(st, out Vector3 pos)) continue;
            Player player = st.Player;
            BotOwner bot = st.Bot;
            IntPtr botPtr = st.BotPtr;
            IntPtr playerPtr = st.PlayerPtr;

            if ((st.BodyRenderers == null || st.BodyRenderers.Length == 0) && frame >= st.NextRendererRefreshFrame)
            {
                st.BodyRenderers = CollectBodyRenderers(player);
                st.NextRendererRefreshFrame = frame + 120;
            }

            if (frame >= st.NextMagRefreshFrame)
            {
                st.MagVisuals = CollectMagVisuals(player);
                RefreshTrackedAnimators(st);
                // Stagger magazine refreshes across bots using pointer entropy so 32 bots don't scan children on one frame.
                st.NextMagRefreshFrame = frame + 180 + (int)(((ulong)playerPtr >> 4) & 63UL);
            }

            byte flag = 0;
            IntPtr sdPtr = IntPtr.Zero;
            bool shootingWarm = false;
            bool botNativeAlive = botPtr != IntPtr.Zero && *(IntPtr*)((byte*)botPtr + _cachedPtrOff) != IntPtr.Zero;
            if (_nativeStateOffsetsValid && botNativeAlive)
            {
                IntPtr memPtr = *(IntPtr*)((byte*)botPtr + _offBotMemory);
                if (memPtr != IntPtr.Zero && *(IntPtr*)((byte*)memPtr + _offMemGoalEnemy) != IntPtr.Zero)
                {
                    flag |= NativeSimd.FlagInCombat;
                }
            }
            else if (!_nativeStateOffsetsValid)
            {
                try
                {
                    if (bot.Memory != null && bot.Memory.HaveEnemy)
                        flag |= NativeSimd.FlagInCombat;
                }
                catch { }
            }

            if (_shootingOffsetsValid && botNativeAlive)
            {
                sdPtr = *(IntPtr*)((byte*)botPtr + _offBotShootData);
                if (sdPtr != IntPtr.Zero)
                {
                    bool isShooting = *(byte*)((byte*)sdPtr + _offShootDataShooting) != 0;
                    float lastTrig = *(float*)((byte*)sdPtr + _offShootDataLastTrigger);
                    shootingWarm = isShooting || (nowTime >= lastTrig && (nowTime - lastTrig) <= 0.35f);
                }
            }
            else if (!_shootingOffsetsValid)
            {
                try
                {
                    var sd = bot.ShootData;
                    if (sd != null)
                    {
                        sdPtr = sd.Pointer;
                        shootingWarm = sd.Shooting || (nowTime >= sd.LastTriggerPressd && (nowTime - sd.LastTriggerPressd) <= 0.35f);
                    }
                }
                catch { }
            }

            float cy = pos.y + 0.95f;
            float dx = pos.x - camPos.x;
            float dy = cy - camPos.y;
            float dz = pos.z - camPos.z;
            float distSq = dx * dx + dy * dy + dz * dz;
            st.LastDistSq = distSq;

            bool inMain = IsSphereInPlanes(pos.x, cy, pos.z, SafetyRadiusMeters, _planeNx, _planeNy, _planeNz, _planeDist);
            bool inOptic = hasOptic && IsSphereInPlanes(pos.x, cy, pos.z, SafetyRadiusMeters, _opticNx, _opticNy, _opticNz, _opticDist);
            bool smrVis = IsAnyCachedRendererVisible(st.BodyRenderers);

            if (!inMain && !inOptic)
            {
                if (distSq <= nearSq)
                {
                    st.WallOccluded = false;
                    st.OccludedScanStreak = 0;
                    st.LastVisible = smrVis;
                }
                else
                {
                    // Ignore directional sun shadow / offscreen spotlight isVisible pollution outside frustums.
                    st.LastVisible = false;
                }
            }
            else
            {
                if (inOptic)
                {
                    st.WallOccluded = false;
                    st.OccludedScanStreak = 0;
                    st.LastVisible = true;
                    flag |= NativeSimd.FlagRendererVisible;
                }
                else if (!smrVis && st.BodyRenderers != null && st.BodyRenderers.Length > 0)
                {
                    st.LastVisible = false;
                    if (st.OccludedScanStreak < 1000) st.OccludedScanStreak++;
                    if (_enableOcclusionCull && (st.WallOccluded || st.OccludedScanStreak >= _occlusionConfirmScans))
                    {
                        flag |= NativeSimd.FlagOccludedConfirmed;
                    }
                }
                else if (!_enableOcclusionCull || distSq <= WallLosBypassDistSq)
                {
                    st.WallOccluded = false;
                    st.OccludedScanStreak = 0;
                    st.LastVisible = true;
                    flag |= NativeSimd.FlagRendererVisible;
                }
                else if (_enableOcclusionCull && st.WallOccluded)
                {
                    st.LastVisible = false;
                    flag |= NativeSimd.FlagOccludedConfirmed;
                    wallLosOccCount++;
                }
                else
                {
                    st.LastVisible = true;
                    flag |= NativeSimd.FlagRendererVisible;
                }
            }

            if (st.LastVisible && (st.RealArmsUnityAnimator == null || ((frame + st.Bucket) & 15) == 0))
            {
                RefreshTrackedAnimators(st);
            }

            _px[count] = pos.x;
            _py[count] = cy;
            _pz[count] = pos.z;
            _radius[count] = SafetyRadiusMeters;
            _flags[count] = flag;
            _shootDataScratch[count] = (nuint)sdPtr;
            _shootingWarmScratch[count] = shootingWarm ? (byte)1 : (byte)0;
            _scratchStates[count] = st;
            count++;
        }

        _lastWallLosOccluded = wallLosOccCount;

        if (count == 0)
        {
            _lastTier0 = 0;
            _lastTier1 = 0;
            _lastTier2 = 0;
            NativeSimd.perfopt_bot_late_clear_bots();
            return;
        }

        int visCapHz = _visibleAiTargetHz;
        float visCutoffDist = visCapHz > 0 ? _visibleAiFullRateMeters : offFrustumFarDist;
        float visCutoffSq = visCutoffDist * visCutoffDist;
        _lastUnscopedIkCutoffM = visCutoffDist;

        // Batch Dual-Frustum AVX2 + FMA3 SIMD classification (MainCamera union active PiP OpticCamera)
        NativeSimd.perfopt_classify_bots_dual_v2_avx2(
            count,
            _px, _py, _pz, _radius, _flags,
            camPos.x, camPos.y, camPos.z,
            _planeNx, _planeNy, _planeNz, _planeDist,
            hasOptic ? 1 : 0,
            _opticNx, _opticNy, _opticNz, _opticDist,
            nearSq, offFrustumFarSq,
            _outTier,
            _outVisMask);

        int remotePeerCount = CollectRemoteHumanPeers();
        bool hasRemotePeers = remotePeerCount > 0;
        PerfOptFrameDriver.HasRemoteHumanPeers = hasRemotePeers;
        BotLateTickNativeOpt.SetRemotePeersActive(hasRemotePeers);

        int t0 = 0, t1 = 0, t2 = 0, occDemoted = 0, magDisabled = 0, inOpticCount = 0, subpixelVisCount = 0, visCappedCount = 0, shootingWarmCount = 0;
        int syncCount = 0;
        int animSyncCount = 0;
        bool needLateSync = BotLateTickNativeOpt.NeedsBotSync;
        for (int i = 0; i < count; i++)
        {
            BotTrackedState st = _scratchStates[i];
            _scratchStates[i] = null;
            if (st == null) continue;

            byte tier = _outTier[i];
            bool shootingWarm = _shootingWarmScratch[i] != 0;
            bool protectedByRemotePeer = hasRemotePeers
                && (((_flags[i] & NativeSimd.FlagInCombat) != 0)
                    || IsWithinRemotePeerRange(_px[i], _py[i], _pz[i], remotePeerCount));
            if (shootingWarm || protectedByRemotePeer)
            {
                tier = NativeSimd.TierFull;
                if (shootingWarm) shootingWarmCount++;
            }
            bool inOptic = (_outVisMask[i] & NativeSimd.VisInOptic) != 0;
            bool confirmedOccluded = _enableOcclusionCull && !inOptic && !protectedByRemotePeer && !st.LastVisible && (st.WallOccluded || st.OccludedScanStreak >= _occlusionConfirmScans);
            if (inOptic) inOpticCount++;
            if (!syncOnly)
            {
                if (tier == NativeSimd.TierFull) t0++;
                else if (tier == NativeSimd.TierOffFrustumMid) t1++;
                else t2++;

                if ((_flags[i] & NativeSimd.FlagOccludedConfirmed) != 0 && tier != NativeSimd.TierFull)
                {
                    occDemoted++;
                }

                if (st.CurrentTier != tier)
                {
                    ApplyTier(st.PlayerPtr, st, tier);
                }

                bool wantMagDisabled = _cullMagVisuals && !protectedByRemotePeer && !st.LastVisible && tier != NativeSimd.TierFull;
                if (wantMagDisabled != st.MagVisualsDisabled)
                {
                    if (wantMagDisabled) SuppressMagVisuals(st);
                    else RestoreMagVisuals(st);
                }
                if (st.MagVisualsDisabled) magDisabled++;
            }

            nuint bodyNative = 0;
            nuint armsNative = 0;
            nuint bodyGraphNative = 0;
            nuint armsGraphNative = 0;
            if (st.RealUnityAnimator != null && st.RealUnityAnimator.Pointer != IntPtr.Zero)
            {
                bodyNative = *(nuint*)((byte*)st.RealUnityAnimator.Pointer + _cachedPtrOff);
            }
            if (st.RealArmsUnityAnimator != null && st.RealArmsUnityAnimator.Pointer != IntPtr.Zero)
            {
                armsNative = *(nuint*)((byte*)st.RealArmsUnityAnimator.Pointer + _cachedPtrOff);
            }
            if (syncAnimFilter)
            {
                bodyGraphNative = ExtractValidPlayableGraphPtr(st.PlayableAnim);
                armsGraphNative = ExtractValidPlayableGraphPtr(st.ArmsPlayableAnim);
            }

            bool canCapVisiblePose = visCapHz > 0
                && !protectedByRemotePeer
                && UnityAnimFilterOpt.Instance.Enabled
                && UnityAnimFilterOpt.Instance.IsHealthy
                && bodyNative != 0
                && (!st.HasSecondaryArmsSlot || armsNative != 0);

            if (needLateSync)
            {
                byte lateFl = BotLateFlagAi;
                if (!protectedByRemotePeer && (confirmedOccluded || (!st.LastVisible && tier != NativeSimd.TierFull)))
                {
                    lateFl |= BotLateFlagOccluded;
                }
                if ((_flags[i] & NativeSimd.FlagInCombat) != 0)
                {
                    lateFl |= BotLateFlagCombat;
                }
                if (inOptic)
                {
                    lateFl |= BotLateFlagInOptic;
                }
                else if (!protectedByRemotePeer && (lateFl & BotLateFlagOccluded) == 0 && st.LastDistSq > visCutoffSq)
                {
                    if (canCapVisiblePose || (visCapHz == 0 && _visibleExemptionMode == 1))
                    {
                        lateFl |= BotLateFlagSubpixelFarVis;
                        subpixelVisCount++;
                    }
                }
                if (st.LastDistSq > closeSq)
                {
                    lateFl |= BotLateFlagDistGt8m;
                    if (st.LastDistSq >= nearSq)
                    {
                        lateFl |= BotLateFlagDistGe15m;
                        if (st.LastDistSq >= offFrustumFarSq)
                        {
                            lateFl |= BotLateFlagDistGe30m;
                        }
                    }
                }
                _syncPlayers[syncCount] = (nuint)st.PlayerPtr;
                _syncFlags[syncCount] = lateFl;
                _syncShootDatas[syncCount] = _shootDataScratch[i];
                _syncShootingWarm[syncCount] = _shootingWarmScratch[i];
                syncCount++;
            }

            if (syncAnimFilter)
            {
                if (bodyNative != 0 || armsNative != 0 || bodyGraphNative != 0 || armsGraphNative != 0)
                {
                    byte effectiveTier = tier;
                    if (!shootingWarm
                        && !protectedByRemotePeer
                        && effectiveTier == NativeSimd.TierFull
                        && !inOptic
                        && !st.LastVisible
                        && (_flags[i] & NativeSimd.FlagOccludedConfirmed) != 0
                        && st.LastDistSq > 64.0f)
                    {
                        effectiveTier = (st.LastDistSq >= offFrustumFarSq && (_flags[i] & NativeSimd.FlagInCombat) == 0)
                            ? NativeSimd.TierOffFrustumFar
                            : NativeSimd.TierOffFrustumMid;
                    }
                    else if (!shootingWarm
                        && !protectedByRemotePeer
                        && canCapVisiblePose
                        && effectiveTier == NativeSimd.TierFull
                        && !inOptic
                        && !confirmedOccluded
                        && st.LastDistSq > visCutoffSq)
                    {
                        effectiveTier = NativeSimd.TierVisibleCapped;
                        visCappedCount++;
                    }
                    _animBodyPtrs[animSyncCount] = bodyNative;
                    _animArmsPtrs[animSyncCount] = armsNative;
                    _animBodyGraphPtrs[animSyncCount] = bodyGraphNative;
                    _animArmsGraphPtrs[animSyncCount] = armsGraphNative;
                    _animPhaseKeys[animSyncCount] = (nuint)st.PlayerPtr;
                    _animTiers[animSyncCount] = effectiveTier;
                    _animBuckets[animSyncCount] = (byte)st.Bucket;
                    animSyncCount++;
                }
            }
        }

        if (needLateSync)
        {
            NativeSimd.perfopt_bot_late_sync_bots_ex(syncCount, _syncPlayers, _syncFlags, _syncShootDatas, _syncShootingWarm);
        }
        if (syncAnimFilter)
        {
            UnityAnimFilterOpt.SyncBots(animSyncCount, _animBodyPtrs, _animArmsPtrs, _animBodyGraphPtrs, _animArmsGraphPtrs, _animPhaseKeys, _animTiers, _animBuckets);
        }

        _lastInOpticBots = inOpticCount;
        _lastSubpixelFarVisBots = subpixelVisCount;
        _lastVisCappedBots = visCappedCount;
        _lastShootingWarmBots = shootingWarmCount;
        if (!syncOnly)
        {
            _lastTier0 = t0;
            _lastTier1 = t1;
            _lastTier2 = t2;
            _lastOccludedDemoted = occDemoted;
            _lastMagDisabled = magDisabled;
            if (effectiveEnabled && _animStrideEnabled)
            {
                TickPlayableAnimatorCadence(frame);
            }
        }
    }

    private static nuint ExtractValidPlayableGraphPtr(PlayableAnimator pa)
    {
        if (pa == null || pa.Pointer == IntPtr.Zero || *(IntPtr*)((byte*)pa.Pointer + _cachedPtrOff) == IntPtr.Zero)
        {
            return 0;
        }
        PlayableGraph pg = pa._playableGraph;
        nuint h = (nuint)pg.m_Handle;
        if (h >= 0x10000u && *(uint*)(h + 0x20u) == (pg.m_Version & 0xFFFFFFFEu))
        {
            nuint g = *(nuint*)(h + 0x28u);
            if (g >= 0x10000u && (*(uint*)(g + 0x38u) & 2u) == 0u)
            {
                return g;
            }
        }
        return 0;
    }

    private static void TickPlayableAnimatorCadence(int frame)
    {
        float now = Time.time;
        for (int i = 0; i < ActiveBotList.Count; i++)
        {
            BotTrackedState st = ActiveBotList[i];
            if (st == null || st.BotPtr == IntPtr.Zero || st.PlayerPtr == IntPtr.Zero) continue;

            if (_nativeStateOffsetsValid)
            {
                if (*(IntPtr*)((byte*)st.PlayerPtr + _cachedPtrOff) == IntPtr.Zero) continue;
                if (*(byte*)((byte*)st.BotPtr + _offBotIsDead) != 0) continue;
                if (*(byte*)((byte*)st.PlayerPtr + _offPlayerIsDead) != 0) continue;
            }

            if (st.PlayableAnim == null)
            {
                if (((frame + st.Bucket) & 31) != 0 || st.Player == null) continue;
                ResolveAnimators(st.Player, st.BodyAnimator, out st.PlayableAnim, out st.ArmsPlayableAnim, out st.PlayableCuller, out Animator uAnim, out Animator uArmsAnim, out st.HasSecondaryArmsSlot, out AnimatorCullingMode uCull, out bool hasUCull);
                if (st.RealUnityAnimator == null && uAnim != null)
                {
                    st.RealUnityAnimator = uAnim;
                    st.OriginalUnityCullMode = uCull;
                    st.HasOriginalUnityCullMode = hasUCull;
                }
                if (st.RealArmsUnityAnimator == null && uArmsAnim != null)
                {
                    st.RealArmsUnityAnimator = uArmsAnim;
                }
                if (st.PlayableAnim == null) continue;
            }

            bool fullRate = (st.CurrentTier == NativeSimd.TierFull) || (st.LastDistSq <= NearDistSq);
            if (!fullRate && !st.WallOccluded && st.LastVisible)
            {
                st.OccludedScanStreak = 0;
                ApplyTier(st.PlayerPtr, st, NativeSimd.TierFull);
                fullRate = true;
            }

            try
            {
                if (fullRate)
                {
                    if (st.PlayableStrided)
                    {
                        PlayableGraph g = st.PlayableAnim.Graph;
                        if (g.IsValid())
                        {
                            float catchUp = Mathf.Clamp(now - st.LastPlayableEvalTime, 0f, 0.15f);
                            if (catchUp > 0.0001f) g.Evaluate(catchUp);
                            if (!g.IsPlaying()) g.Play();
                        }
                        st.PlayableStrided = false;
                        st.LastPlayableEvalTime = now;
                    }
                    continue;
                }

                PlayableGraph graph = st.PlayableAnim.Graph;
                if (!graph.IsValid()) continue;

                if (!st.PlayableStrided)
                {
                    st.PlayableStrided = true;
                    st.LastPlayableEvalTime = now;
                }
                if (graph.IsPlaying())
                {
                    graph.Stop();
                }

                int mask = (st.CurrentTier == NativeSimd.TierOffFrustumMid || st.LastVisible) ? 3 : 7;
                if (((frame + st.Bucket) & mask) == 0)
                {
                    float dt = Mathf.Clamp(now - st.LastPlayableEvalTime, 0.001f, 0.25f);
                    st.LastPlayableEvalTime = now;
                    graph.Evaluate(dt);
                    _playableEvalCount++;
                }
                else if (st.PlayableCuller != null)
                {
                    st.PlayableCuller.IsImportantParameterChanged = false;
                }
            }
            catch { }
        }
    }

    private static void ApplyTier(IntPtr playerPtr, BotTrackedState st, byte tier)
    {
        st.CurrentTier = tier;
        Player player = st.Player;
        if (player == null) return;

        try
        {
            if (tier == NativeSimd.TierFull)
            {
                player.EnabledAnimators = st.OriginalMask;
                if (st.HasOriginalCullMode && st.BodyAnimator != null)
                {
                    st.BodyAnimator.cullingMode = st.OriginalCullMode;
                }
                if (st.HasOriginalUnityCullMode && st.RealUnityAnimator != null)
                {
                    st.RealUnityAnimator.cullingMode = st.OriginalUnityCullMode;
                }
            }
            else if (tier == NativeSimd.TierOffFrustumMid)
            {
                // Strip expensive IK/FBBIK/Procedural chains while preserving Thirdperson + Arms skeleton
                player.EnabledAnimators = st.OriginalMask
                    & ~(Player.EAnimatorMask.FBBIK | Player.EAnimatorMask.IK | Player.EAnimatorMask.Procedural);
                if (st.BodyAnimator != null)
                {
                    st.BodyAnimator.cullingMode = AnimatorCullingMode.CullUpdateTransforms;
                }
                if (st.RealUnityAnimator != null)
                {
                    st.RealUnityAnimator.cullingMode = AnimatorCullingMode.CullUpdateTransforms;
                }
            }
            else
            {
                // Tier 2 Far non-combat off-frustum: retain Thirdperson only
                player.EnabledAnimators = st.OriginalMask
                    & ~(Player.EAnimatorMask.FBBIK | Player.EAnimatorMask.IK | Player.EAnimatorMask.Procedural | Player.EAnimatorMask.Arms);
                if (st.BodyAnimator != null)
                {
                    st.BodyAnimator.cullingMode = _farCullCompletely
                        ? AnimatorCullingMode.CullCompletely
                        : AnimatorCullingMode.CullUpdateTransforms;
                }
                if (st.RealUnityAnimator != null)
                {
                    st.RealUnityAnimator.cullingMode = _farCullCompletely
                        ? AnimatorCullingMode.CullCompletely
                        : AnimatorCullingMode.CullUpdateTransforms;
                }
            }
        }
        catch { }
    }
}
