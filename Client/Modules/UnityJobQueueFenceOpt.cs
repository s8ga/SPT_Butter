using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 18B: Elides 3 redundant x86-64 TSO Load-Load `lock or dword [rsp], 0` fences
/// inside `UnityPlayer.dll` Chase-Lev `JobQueue::Steal` loops (between `top` and `bottom` loads),
/// using atomic 8B/16B instruction replacement so worker threads are never interrupted mid-instruction.
/// </summary>
internal sealed unsafe class UnityJobQueueFenceOpt : SingleNativeHookModule
{
    public static UnityJobQueueFenceOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "unity_job_queue_fence";
    protected override string EnabledMutatorKey => "perfopt:UnityJobQueueFence.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.AlwaysArmed;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_unity_job_fence_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_unity_job_fence_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_unity_job_fence_uninstall();

    public static void Initialize(bool initialEnabled) => Instance.InitializeCore(initialEnabled);

    private void InitializeCore(bool initialEnabled)
    {
        if (!TryGetUnityTextSection(out nuint textBase, out uint textSize)) return;

        bool ok = NativeSimd.perfopt_unity_job_fence_install(textBase, textSize) != 0;
        CompleteInstall(
            initialEnabled,
            ok,
            $"JobQueue::Steal unique 3x 21B fence patterns not matched in UnityPlayer .text (0x{textBase:X}+0x{textSize:X})",
            logInstalled: () =>
            {
                nuint s0 = 0, s1 = 0, s2 = 0;
                NativeSimd.perfopt_unity_job_fence_get_sites(&s0, &s1, &s2);
                Plugin.Log?.LogInfo($"[UnityJobQueueFenceOpt] Installed x86-64 TSO steal-fence elision (sites=0x{s0:X}/0x{s1:X}/0x{s2:X}, Enabled={initialEnabled}).");
            });
    }

    public override object CaptureSnapshot()
    {
        nuint s0 = 0, s1 = 0, s2 = 0;
        if (IsLocallyInstalled) NativeSimd.perfopt_unity_job_fence_get_sites(&s0, &s1, &s2);
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            patched = IsLocallyInstalled && NativeSimd.perfopt_unity_job_fence_is_patched() != 0,
            site0 = NativeHookHelper.FormatAddress(s0),
            site1 = NativeHookHelper.FormatAddress(s1),
            site2 = NativeHookHelper.FormatAddress(s2)
        };
    }
}
