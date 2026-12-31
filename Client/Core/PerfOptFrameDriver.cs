using System;
using System.Collections.Generic;
using System.Reflection;
using Comfort.Common;
using EFT;
using EFT.CameraControl;
using HarmonyLib;
using Il2CppInterop.Runtime.Injection;
using SPT_Butter.Interop;
using SPT_Butter.Modules;
using UnityEngine;

namespace SPT_Butter.Core;

internal enum RaidTopology
{
    SinglePlayer = 0,
    FikaHost = 1,
    FikaClient = 2,
    FikaHeadless = 3
}

/// <summary>
/// Single persistent IL2CPP MonoBehaviour frame driver decoupling Unity raid lifecycle
/// (`inRaid` / `HideoutGameWorld` detection, main-thread capture, and `OnRaidExit` dispatch),
/// shared per-frame camera pose, and `inRaid` native x64 passthrough guarding from individual modules.
/// </summary>
internal static unsafe class PerfOptFrameDriver
{
    private static readonly List<IPerfOptModule> _modules = new(16);
    private static DriverBehaviour _driver;
    private static LateDriverBehaviour _lateDriver;
    private static int _cachedPtrOff = Il2CppLookup.FallbackCachedPtrOffset;
    private static GameWorld _cachedGw;
    private static IntPtr _lastGameWorldPtr;
    private static bool _lastGameWorldIsNonRaid;
    private static Player _cachedMainPlayer;
    private static IntPtr _cachedMainPlayerPtr;
    private static Camera _cachedCam;
    private static IntPtr _cachedCamPtr;
    private static Transform _cachedCamTf;
    private static IntPtr _cachedCamTfPtr;
    private static OpticCameraManagerRs _cachedOpticMgr;
    private static IntPtr _cachedOpticMgrPtr;
    private static int _offOpticCurSight = -1;
    private static Camera _cachedOpticCam;
    private static IntPtr _cachedOpticCamPtr;
    private static Transform _cachedOpticCamTf;
    private static IntPtr _cachedOpticCamTfPtr;
    private static nuint _publishedGwPtr;
    private static int _nextRefRefreshFrame = -1000;
    private static bool _wasInRaid;

    private static bool _fikaReflectionChecked;
    private static bool _fikaTypeFound;
    private static Func<bool> _fikaGetIsHeadless;
    private static Func<bool> _fikaGetIsServer;
    private static Func<bool> _fikaGetIsClient;
    private static bool _postChainloaderHooksInstalled;

    public static IReadOnlyList<IPerfOptModule> Modules => _modules;
    public static int CurrentFrame { get; private set; }
    public static bool IsInRaid { get; private set; }
    public static bool IsHeadless { get; private set; }
    public static bool IsFikaLoaded { get; private set; }
    public static RaidTopology Topology { get; private set; } = RaidTopology.SinglePlayer;
    public static bool HasRemoteHumanPeers { get; internal set; }
    public static nuint LocalPlayerPtr { get; private set; }
    public static IntPtr GameWorldPtr => _lastGameWorldPtr;
    public static Camera MainCamera { get; private set; }
    public static Vector3 CameraPosition { get; private set; }
    public static Vector3 CameraForward { get; private set; }
    public static bool HasCamera { get; private set; }
    public static Camera OpticCamera { get; private set; }
    public static Vector3 OpticCameraForward { get; private set; }
    public static bool HasOpticCamera { get; private set; }
    public static float MainPxScale { get; private set; } = 684.0f;
    public static float OpticPxScale { get; private set; }
    public static float EffectiveMaxPxScale => MathF.Max(MainPxScale, OpticPxScale);

    public static void Initialize(IEnumerable<IPerfOptModule> modules)
    {
        _modules.Clear();
        _modules.AddRange(modules);
        _postChainloaderHooksInstalled = false;
        if (!_fikaTypeFound) _fikaReflectionChecked = false;
        _cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;
        Il2CppLookup.TryGetFieldOffset<OpticCameraManagerRs>("_CurrentOpticSight_k__BackingField", out _offOpticCurSight, null);
        RefreshFikaTopology();
        try { NativeSimd.perfopt_driver_reset_clock(); } catch { }

        if (!ClassInjector.IsTypeRegisteredInIl2Cpp<DriverBehaviour>())
        {
            ClassInjector.RegisterTypeInIl2Cpp<DriverBehaviour>();
        }
        if (!ClassInjector.IsTypeRegisteredInIl2Cpp<LateDriverBehaviour>())
        {
            ClassInjector.RegisterTypeInIl2Cpp<LateDriverBehaviour>();
        }

        if (_driver == null)
        {
            var go = new GameObject("SPT_Butter_Driver");
            UnityEngine.Object.DontDestroyOnLoad(go);
            go.hideFlags = HideFlags.HideAndDontSave;
            _driver = go.AddComponent<DriverBehaviour>();
        }
    }

    public static void EnsureLateDriverAttached()
    {
        if (_driver == null || _lateDriver != null) return;
        try
        {
            _lateDriver = _driver.gameObject.AddComponent<LateDriverBehaviour>();
        }
        catch { }
    }

    public static void Shutdown()
    {
        IsInRaid = false;
        HasRemoteHumanPeers = false;
        BotLateTickNativeOpt.SetRemotePeersActive(false);
        LocalPlayerPtr = 0;
        MainCamera = null;
        HasCamera = false;
        OpticCamera = null;
        HasOpticCamera = false;
        ClearCachedPointers();
        try
        {
            NativeSimd.perfopt_trig_budget_hook_set_local_player(0);
            NativeSimd.perfopt_bots_ctrl_set_gameworld(0);
            NativeSimd.perfopt_phys_sim_set_gameworld(0);
        }
        catch { }
        SetNativeHooksRaidActive(false);

        if (_driver != null)
        {
            try { UnityEngine.Object.Destroy(_driver.gameObject); } catch { }
            _driver = null;
            _lateDriver = null;
        }
        _wasInRaid = false;
        _postChainloaderHooksInstalled = false;
        if (!_fikaTypeFound) _fikaReflectionChecked = false;
        _modules.Clear();
    }

    private static void EnsureFikaReflection()
    {
        if (_fikaReflectionChecked) return;
        _fikaReflectionChecked = true;
        try
        {
            Type utilsType = AccessTools.TypeByName("Fika.Core.Main.Utils.FikaBackendUtils");
            if (utilsType == null)
            {
                var asms = AppDomain.CurrentDomain.GetAssemblies();
                for (int i = 0; i < asms.Length; i++)
                {
                    if (string.Equals(asms[i].GetName().Name, "Fika.Core", StringComparison.OrdinalIgnoreCase))
                    {
                        utilsType = asms[i].GetType("Fika.Core.Main.Utils.FikaBackendUtils", false);
                        break;
                    }
                }
            }
            if (utilsType == null) return;

            _fikaTypeFound = true;
            _fikaGetIsHeadless = BindStaticBoolGetter(utilsType, "IsHeadless");
            _fikaGetIsServer = BindStaticBoolGetter(utilsType, "IsServer");
            _fikaGetIsClient = BindStaticBoolGetter(utilsType, "IsClient");
        }
        catch { }
    }

    private static Func<bool> BindStaticBoolGetter(Type type, string propertyName)
    {
        try
        {
            PropertyInfo prop = type.GetProperty(propertyName, BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
            MethodInfo getter = prop?.GetGetMethod(true);
            if (getter != null && getter.ReturnType == typeof(bool) && getter.GetParameters().Length == 0)
            {
                return (Func<bool>)Delegate.CreateDelegate(typeof(Func<bool>), getter);
            }
        }
        catch { }
        return null;
    }

    private static bool SafeInvokeBool(Func<bool> fn)
    {
        if (fn == null) return false;
        try { return fn(); }
        catch { return false; }
    }

    internal static void RefreshFikaTopology()
    {
        EnsureFikaReflection();
        bool fikaHeadless = SafeInvokeBool(_fikaGetIsHeadless);
        bool fikaServer = SafeInvokeBool(_fikaGetIsServer);
        bool fikaClient = SafeInvokeBool(_fikaGetIsClient);

        bool prevHeadless = IsHeadless;
        IsFikaLoaded = Il2CppLookup.IsPluginLoaded("com.fika.core") || _fikaTypeFound;
        bool headless = Application.isBatchMode
            || SystemInfo.graphicsDeviceType == UnityEngine.Rendering.GraphicsDeviceType.Null
            || Il2CppLookup.IsPluginLoaded("com.fika.headless")
            || fikaHeadless;
        IsHeadless = headless;

        if (headless)
        {
            Topology = RaidTopology.FikaHeadless;
        }
        else if (fikaServer)
        {
            Topology = RaidTopology.FikaHost;
        }
        else if (fikaClient)
        {
            Topology = RaidTopology.FikaClient;
        }
        else
        {
            Topology = RaidTopology.SinglePlayer;
        }

        if (IsHeadless != prevHeadless)
        {
            CpuAffinityOpt.ReapplyPolicy();
            FpsCounterLowFixOpt.RefreshTopology();
        }
    }

    private static void LogRaidEnterBanner()
    {
        Plugin.GetPatchCounts(out int activeModules, out _, out int nativeHooks, out int harmonyPatches);
        string[] yieldedDetails = Il2CppLookup.GetYieldedSubHookDetails();
        string yieldedStr = yieldedDetails.Length == 0 ? "none" : string.Join("; ", yieldedDetails);
        string[] detectedMods = Il2CppLookup.GetDetectedInteropMods();
        string detectedStr = detectedMods.Length == 0 ? "none" : string.Join("; ", detectedMods);
        Plugin.Log?.LogInfo(
            $"[SPT_Butter] Topology={Topology} | Preset={BotAnimCullOpt.ActivePresetName} | ActiveModules={activeModules}/{_modules.Count} | AppliedPatches={nativeHooks + harmonyPatches} (Native={nativeHooks}, Harmony={harmonyPatches}) | DetectedMods=[{detectedStr}] | YieldedSubHooks=[{yieldedStr}]");
    }

    private static void ClearCachedPointers()
    {
        _cachedGw = null;
        _lastGameWorldPtr = IntPtr.Zero;
        _lastGameWorldIsNonRaid = false;
        _cachedMainPlayer = null;
        _cachedMainPlayerPtr = IntPtr.Zero;
        _cachedCam = null;
        _cachedCamPtr = IntPtr.Zero;
        _cachedCamTf = null;
        _cachedCamTfPtr = IntPtr.Zero;
        _cachedOpticMgr = null;
        _cachedOpticMgrPtr = IntPtr.Zero;
        _cachedOpticCam = null;
        _cachedOpticCamPtr = IntPtr.Zero;
        _cachedOpticCamTf = null;
        _cachedOpticCamTfPtr = IntPtr.Zero;
        _publishedGwPtr = 0;
        _nextRefRefreshFrame = -1000;
    }

    private static void SetNativeHooksRaidActive(bool active)
    {
        // Native hooks disarm outside active raids (menus, loading screens, Hideout)
        // so spatial caches stay clean and non-raid UI threads incur zero hook overhead.
        for (int i = 0; i < _modules.Count; i++)
        {
            if (_modules[i] is IRaidScopedHook hook)
            {
                hook.SetRaidActive(active);
            }
        }
    }

    private static bool IsUnityObjAlive(Il2CppInterop.Runtime.InteropTypes.Il2CppObjectBase obj, IntPtr expectedPtr)
    {
        if (obj == null || expectedPtr == IntPtr.Zero || obj.Pointer != expectedPtr) return false;
        return *(IntPtr*)((byte*)expectedPtr + _cachedPtrOff) != IntPtr.Zero;
    }

    private static void EnsurePostChainloaderHooksInstalled()
    {
        if (_postChainloaderHooksInstalled)
        {
            return;
        }
        _postChainloaderHooksInstalled = true;

        if (!_fikaTypeFound)
        {
            _fikaReflectionChecked = false;
        }
        RefreshFikaTopology();
        CorpseShadowOpt.RefreshPostChainloaderInterop();
        BotHearingPathOpt.RefreshPostChainloaderInterop();

        for (int i = 0; i < _modules.Count; i++)
        {
            if (_modules[i] is IDeferredNativeHookModule deferred)
            {
                try
                {
                    deferred.InstallDeferredNativeHooks();
                }
                catch (Exception ex)
                {
                    Plugin.Log?.LogError($"[{ModInfo.Name}] Deferred install exception in {_modules[i].Id}: {ex}");
                }
            }
        }

        BotAnimCullOpt.SyncPresetBypassToModules();
        Plugin.OnPostChainloaderHooksReady();
    }

    private static void Tick()
    {
        CpuAffinityOpt.CaptureMainThreadOnUpdate();
        EnsurePostChainloaderHooksInstalled();

        int frame = Time.frameCount;
        CurrentFrame = frame;

        bool refreshRefs = (frame - _nextRefRefreshFrame) >= 16 || !IsUnityObjAlive(_cachedGw, _lastGameWorldPtr);
        GameWorld gw = _cachedGw;
        if (refreshRefs)
        {
            gw = Singleton<GameWorld>.Instantiated ? Singleton<GameWorld>.Instance : null;
            if (gw == null || gw.Pointer == IntPtr.Zero)
            {
                ClearCachedPointers();
            }
            else if (gw.Pointer != _lastGameWorldPtr)
            {
                _cachedGw = gw;
                _lastGameWorldPtr = gw.Pointer;
                _lastGameWorldIsNonRaid = gw.TryCast<HideoutGameWorld>() != null
                    || gw.TryCast<global::NarrateGameWorld>() != null;
                _cachedMainPlayer = null;
                _cachedMainPlayerPtr = IntPtr.Zero;
            }
            _nextRefRefreshFrame = frame;
        }

        bool inRaid = false;
        if (gw != null && _lastGameWorldPtr != IntPtr.Zero && !_lastGameWorldIsNonRaid)
        {
            if (!IsUnityObjAlive(_cachedMainPlayer, _cachedMainPlayerPtr))
            {
                Player mp = gw.MainPlayer;
                if (mp != null && (mp.TryCast<HideoutPlayer>() != null || mp.TryCast<NarratePlayer>() != null))
                {
                    mp = null;
                }
                _cachedMainPlayer = mp;
                _cachedMainPlayerPtr = mp != null ? mp.Pointer : IntPtr.Zero;
            }
            inRaid = _cachedMainPlayerPtr != IntPtr.Zero
                || Singleton<IBotGame>.Instantiated
                || (gw.RegisteredPlayers != null && gw.RegisteredPlayers.Count > 0);
        }

        if (_wasInRaid && !inRaid)
        {
            IsInRaid = false;
            HasRemoteHumanPeers = false;
            BotLateTickNativeOpt.SetRemotePeersActive(false);
            LocalPlayerPtr = 0;
            MainCamera = null;
            HasCamera = false;
            OpticCamera = null;
            HasOpticCamera = false;
            MainPxScale = 684.0f;
            OpticPxScale = 0.0f;
            ClearCachedPointers();
            NativeSimd.perfopt_trig_budget_hook_set_local_player(0);
            NativeSimd.perfopt_bots_ctrl_set_gameworld(0);
            NativeSimd.perfopt_phys_sim_set_gameworld(0);
            NativeSimd.perfopt_driver_reset_clock();
            SetNativeHooksRaidActive(false);
            for (int i = 0; i < _modules.Count; i++)
            {
                try { _modules[i].OnRaidExit(); } catch { }
            }
        }

        if (!inRaid)
        {
            _wasInRaid = false;
            IsInRaid = false;
            LocalPlayerPtr = 0;
            MainCamera = null;
            HasCamera = false;
            OpticCamera = null;
            HasOpticCamera = false;
            MainPxScale = 684.0f;
            OpticPxScale = 0.0f;
            return;
        }

        nuint gwNative = (nuint)_lastGameWorldPtr;
        if (gwNative != _publishedGwPtr)
        {
            _publishedGwPtr = gwNative;
            NativeSimd.perfopt_bots_ctrl_set_gameworld(gwNative);
            NativeSimd.perfopt_phys_sim_set_gameworld(gwNative);
        }

        if (!_wasInRaid)
        {
            _wasInRaid = true;
            IsInRaid = true;
            RefreshFikaTopology();
            NativeSimd.perfopt_driver_reset_clock();
            SetNativeHooksRaidActive(true);
            CycleMeterOpt.OnRaidEnter();
            LogRaidEnterBanner();
        }

        nuint lp = (nuint)_cachedMainPlayerPtr;
        if (lp != LocalPlayerPtr)
        {
            LocalPlayerPtr = lp;
            NativeSimd.perfopt_trig_budget_hook_set_local_player(lp);
        }

        if (refreshRefs || !IsUnityObjAlive(_cachedCam, _cachedCamPtr) || !IsUnityObjAlive(_cachedCamTf, _cachedCamTfPtr))
        {
            ICameraManager cm = CameraManager.Exist ? CameraManager.Instance : null;
            Camera cam = cm?.Camera;
            if (cam != null && cam.Pointer != IntPtr.Zero && *(IntPtr*)((byte*)cam.Pointer + _cachedPtrOff) != IntPtr.Zero)
            {
                _cachedCam = cam;
                _cachedCamPtr = cam.Pointer;
                _cachedCamTf = cam.transform;
                _cachedCamTfPtr = _cachedCamTf != null ? _cachedCamTf.Pointer : IntPtr.Zero;
            }
            else
            {
                _cachedCam = null;
                _cachedCamPtr = IntPtr.Zero;
                _cachedCamTf = null;
                _cachedCamTfPtr = IntPtr.Zero;
            }

            IOpticCameraManager opticMgr = cm?.OpticCameraManager;
            OpticCameraManagerRs opticRs = opticMgr?.TryCast<OpticCameraManagerRs>();
            if (opticRs != null && opticRs.Pointer != IntPtr.Zero)
            {
                _cachedOpticMgr = opticRs;
                _cachedOpticMgrPtr = opticRs.Pointer;
                Camera oCam = opticRs.Camera;
                if (oCam != null && oCam.Pointer != IntPtr.Zero && *(IntPtr*)((byte*)oCam.Pointer + _cachedPtrOff) != IntPtr.Zero)
                {
                    if (oCam.Pointer != _cachedOpticCamPtr || !IsUnityObjAlive(_cachedOpticCamTf, _cachedOpticCamTfPtr))
                    {
                        _cachedOpticCam = oCam;
                        _cachedOpticCamPtr = oCam.Pointer;
                        _cachedOpticCamTf = oCam.transform;
                        _cachedOpticCamTfPtr = _cachedOpticCamTf != null ? _cachedOpticCamTf.Pointer : IntPtr.Zero;
                    }
                }
                else
                {
                    _cachedOpticCam = null;
                    _cachedOpticCamPtr = IntPtr.Zero;
                    _cachedOpticCamTf = null;
                    _cachedOpticCamTfPtr = IntPtr.Zero;
                }
            }
            else
            {
                _cachedOpticMgr = null;
                _cachedOpticMgrPtr = IntPtr.Zero;
                _cachedOpticCam = null;
                _cachedOpticCamPtr = IntPtr.Zero;
                _cachedOpticCamTf = null;
                _cachedOpticCamTfPtr = IntPtr.Zero;
            }
        }

        if (_cachedCam != null && _cachedCamTf != null)
        {
            MainCamera = _cachedCam;
            CameraPosition = _cachedCamTf.position;
            CameraForward = _cachedCamTf.forward;
            HasCamera = true;
            float p11 = MathF.Abs(_cachedCam.projectionMatrix.m11);
            int camH = _cachedCam.pixelHeight > 0 ? _cachedCam.pixelHeight : Screen.height;
            MainPxScale = (p11 > 0.05f && camH > 0) ? (0.5f * camH * p11) : 684.0f;
        }
        else
        {
            MainCamera = null;
            HasCamera = false;
            MainPxScale = 684.0f;
        }

        bool opticReady = false;
        if (_cachedOpticMgrPtr != IntPtr.Zero && _offOpticCurSight > 0
            && *(IntPtr*)((byte*)_cachedOpticMgrPtr + _offOpticCurSight) != IntPtr.Zero
            && IsUnityObjAlive(_cachedOpticCam, _cachedOpticCamPtr)
            && IsUnityObjAlive(_cachedOpticCamTf, _cachedOpticCamTfPtr))
        {
            if (_cachedOpticCam.enabled && _cachedOpticCam.gameObject.activeInHierarchy)
            {
                OpticCamera = _cachedOpticCam;
                OpticCameraForward = _cachedOpticCamTf.forward;
                HasOpticCamera = true;
                float op11 = MathF.Abs(_cachedOpticCam.projectionMatrix.m11);
                int baseH = _cachedCam != null && _cachedCam.pixelHeight > 0 ? _cachedCam.pixelHeight : Screen.height;
                int oh = Math.Max(_cachedOpticCam.pixelHeight, baseH);
                OpticPxScale = (op11 > 0.05f && oh > 0) ? (0.5f * oh * op11) : MainPxScale;
                opticReady = true;
            }
        }
        if (!opticReady)
        {
            OpticCamera = null;
            HasOpticCamera = false;
            OpticPxScale = 0.0f;
        }

        uint dtUs = Time.timeScale <= 1e-4f
            ? 0u
            : (uint)Math.Clamp((int)(Time.deltaTime * 1_000_000.0f + 0.5f), 250, 100_000);
        // Single [SuppressGCTransition] native transition publishing the frame epoch & monotonic wall-clock delta.
        NativeSimd.perfopt_driver_begin_frame_ex(frame, dtUs);
        for (int i = 0; i < _modules.Count; i++)
        {
            _modules[i].OnRaidUpdate(frame);
        }
    }

    internal static void OnFixedUpdate()
    {
        if (IsInRaid)
        {
            NativeSimd.perfopt_notify_fixed_update_step();
        }
    }

    internal sealed class DriverBehaviour : MonoBehaviour
    {
        public DriverBehaviour(IntPtr ptr) : base(ptr) { }

        public void FixedUpdate()
        {
            OnFixedUpdate();
        }

        public void Update()
        {
            Tick();
        }

        public void OnDestroy()
        {
            if (ReferenceEquals(_driver, this))
            {
                _driver = null;
                _lateDriver = null;
            }
        }
    }

    internal sealed class LateDriverBehaviour : MonoBehaviour
    {
        public LateDriverBehaviour(IntPtr ptr) : base(ptr) { }

        public void LateUpdate()
        {
            if (IsInRaid)
            {
                VisionAsyncRayBatchOpt.OnRaidLateUpdate(CurrentFrame);
            }
        }

        public void OnDestroy()
        {
            if (ReferenceEquals(_lateDriver, this))
            {
                _lateDriver = null;
            }
        }
    }
}
