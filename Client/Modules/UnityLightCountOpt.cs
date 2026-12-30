using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 18A: Replaces the O(N_all_lights) `m_AllLights` linked-list length walk
/// inside `UnityPlayer.dll` (`LightManager::PrepareLightCulling`, `0x143AEA0`) with an
/// O(1) read of `m_ActiveRealtimeLights` count (`dword [rax + 0x1C]`).
/// Zero visual change: `GatherLightsForCulling` only iterates `m_ActiveRealtimeLights`.
/// </summary>
internal sealed unsafe class UnityLightCountOpt : SingleNativeHookModule
{
    public static UnityLightCountOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "unity_light_count";
    protected override string EnabledMutatorKey => "perfopt:UnityLightCount.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.AlwaysArmed;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_unity_light_count_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_unity_light_count_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_unity_light_count_uninstall();

    public static void Initialize(bool initialEnabled) => Instance.InitializeCore(initialEnabled);

    private void InitializeCore(bool initialEnabled)
    {
        if (!TryGetUnityTextSection(out nuint textBase, out uint textSize)) return;

        bool ok = NativeSimd.perfopt_unity_light_count_install(textBase, textSize) != 0;
        CompleteInstall(
            initialEnabled,
            ok,
            $"LightManager::PrepareLightCulling unique 38B pattern not matched in UnityPlayer .text (0x{textBase:X}+0x{textSize:X})",
            logInstalled: () =>
            {
                nuint site = NativeSimd.perfopt_unity_light_count_get_site();
                Plugin.Log?.LogInfo($"[UnityLightCountOpt] Installed O(1) active light count (site=0x{site:X}, Enabled={initialEnabled}).");
            });
    }

    public override object CaptureSnapshot()
    {
        nuint site = IsLocallyInstalled ? NativeSimd.perfopt_unity_light_count_get_site() : 0;
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            patched = IsLocallyInstalled && NativeSimd.perfopt_unity_light_count_is_patched() != 0,
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
