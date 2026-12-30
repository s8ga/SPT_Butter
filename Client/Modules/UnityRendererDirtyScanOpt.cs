using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 21B: Replaces the scalar per-byte flag loop inside `UnityPlayer.dll`
/// `RendererScene::UpdateDirty` (`+0x1470370`) with an AVX2 32-byte vector scanner
/// via `.S` trampoline while maintaining exact sequential callback semantics.
/// </summary>
internal sealed unsafe class UnityRendererDirtyScanOpt : SingleNativeHookModule
{
    public static UnityRendererDirtyScanOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "unity_renderer_dirty_scan";
    protected override string EnabledMutatorKey => "perfopt:UnityRendererDirtyScan.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override string CaveName => "UnityRendererDirtyScanStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_unity_renderer_dirty_scan_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_unity_renderer_dirty_scan_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_unity_renderer_dirty_scan_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_unity_renderer_dirty_scan_uninstall();

    public static void Initialize(bool initialEnabled) => Instance.InitializeCore(initialEnabled);

    private void InitializeCore(bool initialEnabled)
    {
        if (!TryGetUnityTextSection(out nuint textBase, out uint textSize)) return;

        bool ok = NativeSimd.perfopt_unity_renderer_dirty_scan_install(textBase, textSize) != 0;
        CompleteInstall(
            initialEnabled,
            ok,
            $"RendererScene::UpdateDirty unique 34B anchor/loop not matched in UnityPlayer .text (0x{textBase:X}+0x{textSize:X})",
            logInstalled: () =>
            {
                ulong calls = 0, scanned = 0, dirty = 0;
                nuint site = 0;
                NativeSimd.perfopt_unity_renderer_dirty_scan_get_stats(&calls, &scanned, &dirty, &site);
                Plugin.Log?.LogInfo($"[UnityRendererDirtyScanOpt] Installed AVX2 RendererScene dirty flag scanner (site=0x{site:X}, Enabled={initialEnabled}).");
            });
    }

    public override object CaptureSnapshot()
    {
        ulong calls = 0, scanned = 0, dirty = 0;
        nuint site = 0;
        if (IsLocallyInstalled)
        {
            NativeSimd.perfopt_unity_renderer_dirty_scan_get_stats(&calls, &scanned, &dirty, &site);
        }
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            patched = IsLocallyInstalled && NativeSimd.perfopt_unity_renderer_dirty_scan_is_patched() != 0,
            calls,
            scanned,
            dirty_hits = dirty,
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
