using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 21A: In-place 15-byte instruction reorder in `UnityPlayer.dll`
/// `TransformChangeDispatch` (`+0x117C012`) that checks `test rsi, r8; je`
/// before writing `(r8 & ~rsi)` back to the transform mask array, preventing
/// redundant dirty-cacheline writebacks on unchanged transforms.
/// </summary>
internal sealed unsafe class UnityTransformDispatchOpt : SingleNativeHookModule
{
    public static UnityTransformDispatchOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "unity_transform_dispatch";
    protected override string EnabledMutatorKey => "perfopt:UnityTransformDispatch.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.LoadTimeOnly;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_unity_transform_dispatch_is_installed() != 0;
    protected override bool NativeIsPatched() => NativeSimd.perfopt_unity_transform_dispatch_is_patched() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_unity_transform_dispatch_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_unity_transform_dispatch_uninstall();

    public static void Initialize(bool initialEnabled) => Instance.InitializeCore(initialEnabled);

    private void InitializeCore(bool initialEnabled)
    {
        if (!TryGetUnityTextSection(out nuint textBase, out uint textSize)) return;

        bool ok = NativeSimd.perfopt_unity_transform_dispatch_install(textBase, textSize) != 0;
        CompleteInstall(
            initialEnabled,
            ok,
            $"TransformChangeDispatch unique 23B anchor not matched in UnityPlayer .text (0x{textBase:X}+0x{textSize:X})",
            logInstalled: () =>
            {
                nuint site = NativeSimd.perfopt_unity_transform_dispatch_get_site();
                Plugin.Log?.LogInfo($"[UnityTransformDispatchOpt] Installed clean-line store elision (site=0x{site:X}, Enabled={initialEnabled}).");
            });
    }

    public override object CaptureSnapshot()
    {
        nuint site = IsLocallyInstalled ? NativeSimd.perfopt_unity_transform_dispatch_get_site() : 0;
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            patched = IsLocallyInstalled && NativeSimd.perfopt_unity_transform_dispatch_is_patched() != 0,
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
