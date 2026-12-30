using System;
using System.Collections.Generic;
using System.Reflection;
using System.Threading;
using EFT.CameraControl;
using Il2CppInterop.Runtime.InteropTypes.Arrays;
using RenderStackStructure.DistortionStructure;
using RenderStackStructure.ScopeMaskRenderingStructure;
using SPT_Butter.Core;
using SPTushonka.Reflection.Patching;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Clears empty zero-GPU Render Distort Values CommandBuffer when DrawRenderers emits zero visible
/// distortion meshes, strips dead collider/trigger layers from main camera & sun directional culling
/// masks, applies tight spherical cull distances on Shells/RainDrops, and suppresses shadow casting on
/// intensity==0 local spotlights.
/// </summary>
internal static class RenderStackPassOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    // Confirmed 0 active renderers and 0 shadow casters across EFT layers:
    // 9:DoorLowPolyCollider, 10:PlayerCollisionTest, 13:Triggers, 14:DisablerCullingObject,
    // 16:HitCollider, 27:PlayerSpiritAura, 29:LevelBorder, 30:TransparentCollider
    private const int SafeDeadLayerMask =
        (1 << 9) | (1 << 10) | (1 << 13) | (1 << 14) |
        (1 << 16) | (1 << 27) | (1 << 29) | (1 << 30);

    private const int LayerShells = 20;
    private const int LayerRainDrops = 24;
    private const float ShellsMaxDist = 35f;
    private const float RainDropsMaxDist = 45f;
    private const int HygieneCheckStride = 60;

    private struct SuppressedLightState
    {
        public Light Light;
        public LightShadows OriginalShadows;
        public bool CurrentlySuppressed;
    }

    private struct CollimatorEntry
    {
        public Renderer Renderer;
        public Transform Transform;
    }

    private static DistortionDrawRenderersPatch _distortionPatch;
    private static ScopeOverlayRenderPatch _scopeOverlayPatch;
    private static bool _distortionHealthy;
    private static bool _scopeOverlayHealthy;
    private static bool _scopeBuffersCleared;
    private static string _healthDetail = "uninitialized";

    private static Camera _trackedCam;
    private static IntPtr _trackedCamPtr;
    private static int _origCamMask;
    private static bool _origCamSpherical;
    private static float[] _origCamDistances;
    private static bool _camApplied;

    private static Light _trackedSun;
    private static IntPtr _trackedSunPtr;
    private static int _origSunMask;
    private static bool _sunApplied;

    private static readonly List<SuppressedLightState> _zeroIntensityLights = new(16);
    private static readonly HashSet<IntPtr> _trackedLightPtrs = new(16);
    private static readonly List<CollimatorEntry> _cachedCollimators = new(8);
    private static IntPtr _cachedCollimatorSetPtr;
    private static int _cachedCollimatorVersion = -1;
    private static int _cachedCollimatorCount = -1;
    private static int _suppressedLightsCount;
    private static int _lastHygieneFrame = -1000;
    private static int _raidFrames;
    private static bool _localLightsScanned;

    private static volatile bool _enabled = true;
    private static volatile bool _skipEmptyDistortion = true;
    private static volatile bool _cameraLayerHygiene = true;
    private static volatile bool _skipIdleScopeOverlay = false;
    private static volatile bool _cullDistantCollimators = true;

    private static long _distortionSkipped;
    private static long _scopeOverlaySkipped;
    private static long _collimatorCulled;

    public static bool Enabled
    {
        get => _enabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            if (!value)
            {
                _scopeBuffersCleared = false;
                ClearCollimatorCache();
                RestoreAllHygiene();
            }
            else
            {
                _lastHygieneFrame = -1000;
                ApplyHygiene(forceScanLights: false);
            }
            SyncScopeOverlayPatchState();
        }
    }

    public static bool SkipEmptyDistortion
    {
        get => _skipEmptyDistortion;
        set => _skipEmptyDistortion = value;
    }

    public static bool SkipIdleScopeOverlay
    {
        get => _skipIdleScopeOverlay;
        set
        {
            if (_skipIdleScopeOverlay == value) return;
            _skipIdleScopeOverlay = value;
            _scopeBuffersCleared = false;
            SyncScopeOverlayPatchState();
        }
    }

    public static bool CullDistantCollimators
    {
        get => _cullDistantCollimators;
        set
        {
            if (_cullDistantCollimators == value) return;
            _cullDistantCollimators = value;
            _scopeBuffersCleared = false;
            if (!value)
            {
                ClearCollimatorCache();
            }
            SyncScopeOverlayPatchState();
        }
    }

    private static void SyncScopeOverlayPatchState(out string err)
    {
        err = null;
        if (_enabled && (_skipIdleScopeOverlay || _cullDistantCollimators))
        {
            _scopeOverlayHealthy = PatchHelper.TryEnable(ref _scopeOverlayPatch, "render_stack_pass", out err);
        }
        else
        {
            _scopeBuffersCleared = false;
            PatchHelper.SafeDisable(ref _scopeOverlayPatch);
            _scopeOverlayHealthy = true;
        }
    }

    private static void SyncScopeOverlayPatchState() => SyncScopeOverlayPatchState(out _);

    public static bool CameraLayerHygiene
    {
        get => _cameraLayerHygiene;
        set
        {
            if (_cameraLayerHygiene == value) return;
            _cameraLayerHygiene = value;
            if (!value)
            {
                RestoreAllHygiene();
            }
            else if (_enabled)
            {
                _lastHygieneFrame = -1000;
                ApplyHygiene(forceScanLights: false);
            }
        }
    }

    public static void Initialize(
        bool initialEnabled,
        bool skipEmptyDistortion,
        bool cameraLayerHygiene,
        bool skipIdleScopeOverlay = false,
        bool cullDistantCollimators = true)
    {
        _skipEmptyDistortion = skipEmptyDistortion;
        _cameraLayerHygiene = cameraLayerHygiene;
        _skipIdleScopeOverlay = skipIdleScopeOverlay;
        _cullDistantCollimators = cullDistantCollimators;
        _enabled = initialEnabled;

        _distortionHealthy = PatchHelper.TryEnable(ref _distortionPatch, "render_stack_pass", out string dErr);
        SyncScopeOverlayPatchState(out string sErr);
        var errs = new List<string>(2);
        if (!string.IsNullOrEmpty(dErr)) errs.Add(dErr);
        if (!string.IsNullOrEmpty(sErr)) errs.Add(sErr);
        _healthDetail = errs.Count == 0 ? "ok" : string.Join("; ", errs);
        _enabled = initialEnabled && (_distortionHealthy || _scopeOverlayHealthy || _cameraLayerHygiene);
    }

    public static void OnRaidUpdate(int frame)
    {
        _raidFrames++;
        if (!_enabled || !_cameraLayerHygiene)
        {
            return;
        }

        if ((frame - _lastHygieneFrame) < HygieneCheckStride)
        {
            return;
        }
        _lastHygieneFrame = frame;

        bool doScan = !_localLightsScanned && _raidFrames >= 120;
        ApplyHygiene(forceScanLights: doScan);
    }

    public static void OnRaidExit()
    {
        RestoreAllHygiene();
        ClearTrackedReferences();
    }

    public static void Shutdown()
    {
        _enabled = false;
        RestoreAllHygiene();
        ClearTrackedReferences();
        PatchHelper.SafeDisable(ref _distortionPatch);
        PatchHelper.SafeDisable(ref _scopeOverlayPatch);
    }

    private static void ClearCollimatorCache()
    {
        _cachedCollimators.Clear();
        _cachedCollimatorSetPtr = IntPtr.Zero;
        _cachedCollimatorVersion = -1;
        _cachedCollimatorCount = -1;
    }

    private static void ClearTrackedReferences()
    {
        _scopeBuffersCleared = false;
        ClearCollimatorCache();
        _trackedCam = null;
        _trackedCamPtr = IntPtr.Zero;
        _origCamDistances = null;
        _camApplied = false;
        _trackedSun = null;
        _trackedSunPtr = IntPtr.Zero;
        _sunApplied = false;
        _zeroIntensityLights.Clear();
        _trackedLightPtrs.Clear();
        _suppressedLightsCount = 0;
        _localLightsScanned = false;
        _raidFrames = 0;
        _lastHygieneFrame = -1000;
    }

    private static void ApplyHygiene(bool forceScanLights)
    {
        if (!_enabled || !_cameraLayerHygiene)
        {
            return;
        }

        Camera cam = CameraManager.Exist ? CameraManager.Instance?.Camera : null;
        if (cam != null)
        {
            if (cam.Pointer != _trackedCamPtr || !_camApplied)
            {
                if (_camApplied && _trackedCam != null && _trackedCam.Pointer != cam.Pointer)
                {
                    RestoreCamera();
                }

                _trackedCam = cam;
                _trackedCamPtr = cam.Pointer;
                _origCamMask = cam.cullingMask;
                _origCamSpherical = cam.layerCullSpherical;
                Il2CppStructArray<float> curDists = cam.layerCullDistances;
                if (curDists != null && curDists.Length == 32)
                {
                    _origCamDistances = new float[32];
                    for (int i = 0; i < 32; i++) _origCamDistances[i] = curDists[i];
                }
                else
                {
                    _origCamDistances = null;
                }

                cam.cullingMask = _origCamMask & ~SafeDeadLayerMask;
                cam.layerCullSpherical = true;
                if (_origCamDistances != null)
                {
                    var nextDists = new Il2CppStructArray<float>(32);
                    for (int i = 0; i < 32; i++) nextDists[i] = _origCamDistances[i];
                    nextDists[LayerShells] = Math.Min(_origCamDistances[LayerShells], ShellsMaxDist);
                    nextDists[LayerRainDrops] = Math.Min(_origCamDistances[LayerRainDrops], RainDropsMaxDist);
                    cam.layerCullDistances = nextDists;
                }
                _camApplied = true;
            }
        }

        if (_trackedSun == null || !_trackedSun.enabled || !_trackedSun.gameObject.activeInHierarchy || _trackedSun.type != LightType.Directional)
        {
            _trackedSun = null;
            _trackedSunPtr = IntPtr.Zero;
            _sunApplied = false;

            Light[] lights = UnityEngine.Object.FindObjectsByType<Light>(FindObjectsInactive.Exclude, FindObjectsSortMode.None);
            if (lights != null)
            {
                for (int i = 0; i < lights.Length; i++)
                {
                    Light l = lights[i];
                    if (l != null && l.enabled && l.gameObject.activeInHierarchy && l.type == LightType.Directional && l.shadows != LightShadows.None)
                    {
                        _trackedSun = l;
                        _trackedSunPtr = l.Pointer;
                        _origSunMask = l.cullingMask;
                        l.cullingMask = _origSunMask & ~SafeDeadLayerMask;
                        _sunApplied = true;
                        break;
                    }
                }

                if (forceScanLights)
                {
                    ScanAndTrackZeroIntensityLights(lights);
                    _localLightsScanned = true;
                }
            }
        }
        else
        {
            if (!_sunApplied)
            {
                _origSunMask = _trackedSun.cullingMask;
                _trackedSun.cullingMask = _origSunMask & ~SafeDeadLayerMask;
                _sunApplied = true;
            }

            if (forceScanLights)
            {
                Light[] lights = UnityEngine.Object.FindObjectsByType<Light>(FindObjectsInactive.Exclude, FindObjectsSortMode.None);
                if (lights != null)
                {
                    ScanAndTrackZeroIntensityLights(lights);
                }
                _localLightsScanned = true;
            }
        }

        RefreshZeroIntensityLights();
    }

    private static void ScanAndTrackZeroIntensityLights(Light[] lights)
    {
        for (int i = 0; i < lights.Length; i++)
        {
            Light l = lights[i];
            if (l == null || !l.enabled || !l.gameObject.activeInHierarchy) continue;
            if (l.type == LightType.Directional || l.shadows == LightShadows.None || l.intensity > 0.0001f) continue;
            if (_trackedLightPtrs.Add(l.Pointer))
            {
                _zeroIntensityLights.Add(new SuppressedLightState
                {
                    Light = l,
                    OriginalShadows = l.shadows,
                    CurrentlySuppressed = false
                });
            }
        }
    }

    /// <summary>
    /// Temporarily disables shadow casting on tracked non-directional lights whose intensity dropped to zero,
    /// and restores <c>OriginalShadows</c> as soon as intensity rises above threshold.
    /// </summary>
    private static void RefreshZeroIntensityLights()
    {
        int suppressed = 0;
        for (int i = 0; i < _zeroIntensityLights.Count; i++)
        {
            SuppressedLightState st = _zeroIntensityLights[i];
            Light l = st.Light;
            if (l == null) continue;

            if (l.intensity <= 0.0001f)
            {
                if (!st.CurrentlySuppressed && l.shadows != LightShadows.None)
                {
                    st.OriginalShadows = l.shadows;
                    l.shadows = LightShadows.None;
                    st.CurrentlySuppressed = true;
                    _zeroIntensityLights[i] = st;
                }
                if (st.CurrentlySuppressed) suppressed++;
            }
            else if (st.CurrentlySuppressed)
            {
                l.shadows = st.OriginalShadows;
                st.CurrentlySuppressed = false;
                _zeroIntensityLights[i] = st;
            }
        }
        _suppressedLightsCount = suppressed;
    }

    private static void RestoreCamera()
    {
        if (_camApplied && _trackedCam != null)
        {
            try
            {
                _trackedCam.cullingMask = _origCamMask;
                _trackedCam.layerCullSpherical = _origCamSpherical;
                if (_origCamDistances != null)
                {
                    var restore = new Il2CppStructArray<float>(32);
                    for (int i = 0; i < 32; i++) restore[i] = _origCamDistances[i];
                    _trackedCam.layerCullDistances = restore;
                }
            }
            catch { }
        }
        _camApplied = false;
    }

    private static void RestoreAllHygiene()
    {
        RestoreCamera();

        if (_sunApplied && _trackedSun != null)
        {
            try { _trackedSun.cullingMask = _origSunMask; } catch { }
        }
        _sunApplied = false;

        for (int i = 0; i < _zeroIntensityLights.Count; i++)
        {
            SuppressedLightState st = _zeroIntensityLights[i];
            if (st.CurrentlySuppressed && st.Light != null)
            {
                try { st.Light.shadows = st.OriginalShadows; } catch { }
                st.CurrentlySuppressed = false;
                _zeroIntensityLights[i] = st;
            }
        }
        _suppressedLightsCount = 0;
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "render_stack_pass";
        public bool Enabled { get => RenderStackPassOpt.Enabled; set => RenderStackPassOpt.Enabled = value; }
        public bool IsHealthy => _distortionHealthy;
        public string HealthDetail => _healthDetail;
        public void OnRaidUpdate(int frame) => RenderStackPassOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => RenderStackPassOpt.OnRaidExit();
        public void Shutdown() => RenderStackPassOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:RenderStackPass.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:RenderStackPass.SkipEmptyDistortion", () => SkipEmptyDistortion, v => SkipEmptyDistortion = v);
            mutators.BindBool("perfopt:RenderStackPass.SkipIdleScopeOverlay", () => SkipIdleScopeOverlay, v => SkipIdleScopeOverlay = v);
            mutators.BindBool("perfopt:RenderStackPass.CullDistantCollimators", () => CullDistantCollimators, v => CullDistantCollimators = v);
            mutators.BindBool("perfopt:RenderStackPass.CameraLayerHygiene", () => CameraLayerHygiene, v => CameraLayerHygiene = v);
        }

        public object CaptureSnapshot() => new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            skip_idle_scope_overlay = SkipIdleScopeOverlay,
            cull_distant_collimators = CullDistantCollimators,
            scope_overlay_healthy = _scopeOverlayHealthy,
            distortion_skipped = Volatile.Read(ref _distortionSkipped),
            scope_overlay_skipped = Volatile.Read(ref _scopeOverlaySkipped),
            collimator_culled = Volatile.Read(ref _collimatorCulled),
            zero_intensity_lights_suppressed = _suppressedLightsCount,
            camera_hygiene_applied = _camApplied,
            sun_mask_cleaned = _sunApplied
        };
    }

    /// <summary>Clears <c>_renderersBuffer</c> after <c>DistortionFeatureRenderer.DrawRenderers</c> when <c>anyRenders</c> is false.</summary>
    private sealed class DistortionDrawRenderersPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(DistortionFeatureRenderer).GetMethod(
                nameof(DistortionFeatureRenderer.DrawRenderers),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);

        [PatchPostfix]
        private static void Postfix(DistortionFeatureRenderer __instance, bool anyRenders)
        {
            if (!_enabled || !_skipEmptyDistortion || __instance == null || anyRenders)
            {
                return;
            }

            try
            {
                __instance._renderersBuffer?.Clear();
                _distortionSkipped++;
            }
            catch
            {
            }
        }
    }

    /// <summary>
    /// Clears scope buffers once and early-outs <c>ScopeOverlayRenderer.Render</c> while neither an
    /// active <c>OpticSight</c> nor any active <c>CollimatorSight</c> is present.
    /// </summary>
    private sealed class ScopeOverlayRenderPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(ScopeOverlayRenderer).GetMethod(
                nameof(ScopeOverlayRenderer.Render),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);

        private static void ClearScopeBuffersOnce(ScopeOverlayRenderer instance)
        {
            if (!_scopeBuffersCleared)
            {
                instance._commandBufferBeforeGBuffer?.Clear();
                instance._lensCommandBuffer?.Clear();
                _scopeBuffersCleared = true;
            }
        }

        private static bool HasAnyNearbyVisibleCollimator(Il2CppSystem.Collections.Generic.HashSet<ICollimatorSight> collimators, int count)
        {
            IntPtr setPtr = collimators.Pointer;
            int version = collimators._version;
            if (setPtr != _cachedCollimatorSetPtr || version != _cachedCollimatorVersion || count != _cachedCollimatorCount)
            {
                _cachedCollimators.Clear();
                _cachedCollimatorSetPtr = setPtr;
                _cachedCollimatorVersion = version;
                _cachedCollimatorCount = count;

                var e = collimators.GetEnumerator();
                while (e.MoveNext())
                {
                    ICollimatorSight item = e.Current;
                    if (item == null) continue;
                    CollimatorSight cs = item.TryCast<CollimatorSight>();
                    Renderer r = cs != null ? cs._Renderer_k__BackingField : item.Renderer;
                    if (r == null) continue;
                    Transform tf = r.transform;
                    if (tf == null) continue;
                    _cachedCollimators.Add(new CollimatorEntry { Renderer = r, Transform = tf });
                }
            }

            Vector3 camPos = PerfOptFrameDriver.CameraPosition;
            float colDist = Math.Clamp(0.012f * PerfOptFrameDriver.EffectiveMaxPxScale, 6.0f, 120.0f);
            float maxDistSq = colDist * colDist;
            for (int i = 0; i < _cachedCollimators.Count; i++)
            {
                CollimatorEntry entry = _cachedCollimators[i];
                Renderer r = entry.Renderer;
                Transform tf = entry.Transform;
                if (r == null || tf == null) continue;
                if (!r.isVisible || r.forceRenderingOff) continue;
                if ((tf.position - camPos).sqrMagnitude <= maxDistSq)
                {
                    return true;
                }
            }
            return false;
        }

        [PatchPrefix]
        private static bool Prefix(ScopeOverlayRenderer __instance)
        {
            if (!_enabled || (!_skipIdleScopeOverlay && !_cullDistantCollimators) || __instance == null)
            {
                _scopeBuffersCleared = false;
                return true;
            }

            try
            {
                ScopeOverlay feature = __instance._feature;
                if (feature == null || feature.OpticSight != null)
                {
                    _scopeBuffersCleared = false;
                    return true;
                }

                var collimators = feature._collimatorSights;
                int colCount = collimators != null ? collimators.Count : 0;
                if (colCount == 0)
                {
                    if (!_skipIdleScopeOverlay)
                    {
                        _scopeBuffersCleared = false;
                        return true;
                    }
                    ClearScopeBuffersOnce(__instance);
                    _scopeOverlaySkipped++;
                    return false;
                }

                if (_cullDistantCollimators && PerfOptFrameDriver.HasCamera)
                {
                    if (!HasAnyNearbyVisibleCollimator(collimators, colCount))
                    {
                        ClearScopeBuffersOnce(__instance);
                        _collimatorCulled++;
                        return false;
                    }
                }

                _scopeBuffersCleared = false;
                return true;
            }
            catch
            {
                return true;
            }
        }
    }
}
