using System.Reflection;
using System.Threading;
using EFT.Hideout;
using SPT_Butter.Core;
using SPTushonka.Reflection.Patching;

namespace SPT_Butter.Modules;

/// <summary>
/// Disables Hideout render-stack update components and clears <c>_renderStack</c> when <c>HideoutRenderStackController.Deinitialize</c> runs.
/// </summary>
internal static class HideoutLeakFix
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();
    private static HideoutDeinitPatch _patch;
    private static bool _isHealthy;
    private static string _healthDetail = "uninitialized";
    private static volatile bool _enabled = true;
    private static int _fixedDeinitCount;

    public static bool Enabled
    {
        get => _enabled;
        set => _enabled = value;
    }

    public static int FixedDeinitCount => _fixedDeinitCount;

    public static void Initialize(bool initialEnabled)
    {
        _isHealthy = PatchHelper.TryEnable(ref _patch, "hideout_fix", out string err);
        _healthDetail = _isHealthy ? "ok" : err;
        _enabled = initialEnabled && _isHealthy;
    }

    public static void Shutdown()
    {
        _enabled = false;
        PatchHelper.SafeDisable(ref _patch);
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "hideout_fix";
        public bool Enabled { get => HideoutLeakFix.Enabled; set => HideoutLeakFix.Enabled = value; }
        public bool IsHealthy => _isHealthy;
        public string HealthDetail => _healthDetail;
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() { }
        public void Shutdown() => HideoutLeakFix.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:HideoutFix.Enabled", () => Enabled, v => Enabled = v);
        }

        public object CaptureSnapshot() => new
        {
            enabled = Enabled,
            healthy = _isHealthy,
            fixed_deinit_count = FixedDeinitCount
        };
    }

    /// <summary>Disables <c>_earlyUpdate</c>/<c>_lateUpdate</c> and clears <c>_hideoutEntered</c> and <c>_renderStack</c> on deinitialization.</summary>
    private sealed class HideoutDeinitPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(HideoutRenderStackController).GetMethod(
                nameof(HideoutRenderStackController.Deinitialize),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);

        [PatchPostfix]
        private static void Postfix(HideoutRenderStackController __instance)
        {
            if (!_enabled || __instance == null)
            {
                return;
            }

            try
            {
                if (__instance._earlyUpdate != null)
                {
                    __instance._earlyUpdate.enabled = false;
                }
                if (__instance._lateUpdate != null)
                {
                    __instance._lateUpdate.enabled = false;
                }
                __instance._hideoutEntered = false;
                __instance._renderStack = null;
                Interlocked.Increment(ref _fixedDeinitCount);
            }
            catch { }
        }
    }
}
