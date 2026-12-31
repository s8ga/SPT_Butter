using System;
using System.Collections.Generic;
using System.Reflection;
using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Iteration 16C: Elides two redundant x86-64 `lock or dword [rsp], 0` Volatile.Read fences
/// inside `PerfectCullingCrossSceneGroup.UpdateSwitchQueuesMT` (`0x49D1080`).
/// x86-64 TSO already provides acquire semantics for plain 32-bit aligned loads.
/// </summary>
internal sealed unsafe class PerfectCullingFenceOpt : SingleNativeHookModule
{
    private const string TargetTypeName = "Koenigz.PerfectCulling.EFT.PerfectCullingCrossSceneGroup";
    private const string TargetMethodName = "UpdateSwitchQueuesMT";

    public static PerfectCullingFenceOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "perfect_culling_fence";
    protected override string EnabledMutatorKey => "perfopt:PerfectCullingFence.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.AlwaysArmed;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_culling_fence_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_culling_fence_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_culling_fence_uninstall();

    private static Type FindTargetType()
    {
        Assembly[] assemblies = AppDomain.CurrentDomain.GetAssemblies();
        for (int i = 0; i < assemblies.Length; i++)
        {
            Type t = assemblies[i].GetType(TargetTypeName, throwOnError: false);
            if (t != null) return t;
        }
        return null;
    }

    public static void Initialize(bool initialEnabled) => Instance.InitializeCore(initialEnabled);

    private void InitializeCore(bool initialEnabled) => DeferInstall(initialEnabled, InstallDeferred);

    private void InstallDeferred()
    {
        Type targetType = FindTargetType();
        if (targetType == null)
        {
            FailInstall($"{TargetTypeName} not found in loaded assemblies");
            return;
        }

        var errors = new List<string>();
        bool ok = Il2CppLookup.TryResolveMidFunctionTarget(
            targetType,
            TargetMethodName,
            Type.EmptyTypes,
            "PerfectCullingCrossSceneGroup.UpdateSwitchQueuesMT",
            out _,
            out IntPtr fnPtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            YieldInstall("PerfectCullingCrossSceneGroup.UpdateSwitchQueuesMT", yieldReason);
            return;
        }

        if (!ok || fnPtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        bool installedOk = NativeSimd.perfopt_culling_fence_install((nuint)fnPtr) != 0;
        CompleteInstall(
            UserEnabled,
            installedOk,
            $"UpdateSwitchQueuesMT expected 2x lock-or-rsp fences not matched at 0x{fnPtr:X}",
            logInstalled: () =>
            {
                nuint s0 = 0, s1 = 0;
                NativeSimd.perfopt_culling_fence_get_sites(&s0, &s1);
                Plugin.Log?.LogInfo($"[PerfectCullingFenceOpt] Installed x86-64 TSO fence elision (site0=0x{s0:X}, site1=0x{s1:X}, Enabled={UserEnabled}).");
            });
    }

    public override object CaptureSnapshot()
    {
        nuint s0 = 0, s1 = 0;
        if (IsLocallyInstalled) NativeSimd.perfopt_culling_fence_get_sites(&s0, &s1);
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            patched = IsLocallyInstalled && NativeSimd.perfopt_culling_fence_is_enabled() != 0,
            site0 = NativeHookHelper.FormatAddress(s0),
            site1 = NativeHookHelper.FormatAddress(s1)
        };
    }
}
