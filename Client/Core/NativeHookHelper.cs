using System;
using SPT_Butter.Diagnostics;
using SPT_Butter.Interop;

namespace SPT_Butter.Core;

/// <summary>
/// Shared helper utilities for native x64 C hook wrappers, centralizing
/// TelemetryBus code-cave registration, `UnityPlayer.dll` `.text` section
/// resolution, hexadecimal address formatting, and cache/skip percentage math.
/// </summary>
internal static unsafe class NativeHookHelper
{
    internal delegate void NativeGetCaveFn(nuint* outAddr, uint* outBytes);

    /// <summary>
    /// Registers a native code-cave RX stub range with `ODT-Telemetry` so ETW
    /// stack frames inside dynamically allocated stubs resolve cleanly to
    /// `SPT_ButterNative.dll`. Idempotent via <paramref name="registeredFlag"/>.
    /// </summary>
    internal static bool TryRegisterCave(
        ref bool registeredFlag,
        bool installed,
        string caveName,
        NativeGetCaveFn getCave)
    {
        if (registeredFlag || !installed || !TelemetryBusBridge.IsAvailable || getCave == null)
        {
            return false;
        }

        nuint addr = 0;
        uint bytes = 0;
        getCave(&addr, &bytes);
        if (addr == 0 || bytes == 0)
        {
            return false;
        }

        registeredFlag = TelemetryBusBridge.RegisterCaveRange(
            caveName,
            (ulong)addr,
            (ulong)addr + bytes,
            "SPT_ButterNative.dll",
            ModInfo.Guid);
        return registeredFlag;
    }

    /// <summary>
    /// Resolves `UnityPlayer.dll`'s `.text` section bounds and logs a standardized
    /// fail-closed `[UpgradeCheck]` warning if unavailable.
    /// </summary>
    internal static bool TryGetUnityTextSection(
        string moduleId,
        out nuint textBase,
        out uint textSize,
        out string healthError)
    {
        nuint b = 0;
        uint sz = 0;
        if (NativeSimd.perfopt_unity_get_text_section(&b, &sz) == 0 || b == 0 || sz == 0)
        {
            textBase = 0;
            textSize = 0;
            healthError = "UnityPlayer.dll .text section not found";
            Plugin.Log?.LogWarning($"[UpgradeCheck] [{moduleId}] {healthError}; skipped safely.");
            return false;
        }

        textBase = b;
        textSize = sz;
        healthError = null;
        return true;
    }

    internal static string FormatAddress(nuint addr)
        => addr != 0 ? $"0x{addr:X}" : "0x0";

    internal static double ComputePct(ulong numerator, ulong denominator)
        => denominator > 0 ? Math.Round(100.0 * numerator / denominator, 2) : 0.0;
}
