using System;
using System.IO;
using System.Runtime.InteropServices;

namespace SPT_Butter.Interop;

/// <summary>
/// P/Invoke bindings to the native MinGW-LLVM AVX2+FMA3 &amp; x64 hook library (`SPT_ButterNative.dll`).
/// Split into domain partial files (`NativeSimd.cs`, `NativeSimd.Physics.cs`,
/// `NativeSimd.AiAndAudio.cs`, `NativeSimd.UnityEngine.cs`) with zero behavioral changes.
/// </summary>
internal static unsafe partial class NativeSimd
{
    private const string NativeDllName = "SPT_ButterNative";

    // Input bitmask flags consumed by `perfopt_classify_bots_avx2` (32B-aligned SoA buffers).
    public const byte FlagInCombat = 1 << 0;
    public const byte FlagRendererVisible = 1 << 1;
    public const byte FlagOccludedConfirmed = 1 << 2;

    // Classification output tiers emitted by `perfopt_classify_bots_avx2` and `UnityAnimFilterOpt`.
    public const byte TierFull = 0;
    public const byte TierOffFrustumMid = 1;
    public const byte TierOffFrustumFar = 2;
    public const byte TierVisibleCapped = 3;

    // Visibility bitmask emitted by `perfopt_classify_bots_dual_v2_avx2`.
    public const byte VisNone = 0;
    public const byte VisInMain = 1 << 0;
    public const byte VisInOptic = 1 << 1;

    private static bool _resolverInitialized;

    /// <summary>
    /// Registers an explicit CoreCLR `DllImportResolver` locating `SPT_ButterNative.dll` next to
    /// `SPT_Butter.Client.dll` so BepInEx plugin subfolders resolve without modifying `PATH`.
    /// </summary>
    internal static void InitializeResolver()
    {
        if (_resolverInitialized) return;
        _resolverInitialized = true;

        NativeLibrary.SetDllImportResolver(typeof(NativeSimd).Assembly, (libraryName, assembly, searchPath) =>
        {
            if (string.Equals(libraryName, NativeDllName, StringComparison.OrdinalIgnoreCase))
            {
                string dir = Path.GetDirectoryName(assembly.Location) ?? AppContext.BaseDirectory;
                string fullPath = Path.Combine(dir, "SPT_ButterNative.dll");
                if (File.Exists(fullPath) && NativeLibrary.TryLoad(fullPath, out IntPtr handle))
                {
                    return handle;
                }
            }
            return IntPtr.Zero;
        });
    }

    // -------------------------------------------------------------------------
    // AVX2 + FMA3 Bot Frustum / Distance / Occlusion Classifier (`perfopt_bot_simd.c`)
    // Caller must ensure `px`, `py`, `pz`, `radius`, `flags`, `plane*`, and `outTier`
    // point to 32B-aligned unmanaged buffers of sufficient capacity.
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_classify_bots_avx2(
        int count,
        float* px,
        float* py,
        float* pz,
        float* radius,
        byte* flags,
        float camX,
        float camY,
        float camZ,
        float* planeNx,
        float* planeNy,
        float* planeNz,
        float* planeDist,
        float nearSq,
        float farSq,
        byte* outTier);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_classify_bots_dual_avx2(
        int count,
        float* px,
        float* py,
        float* pz,
        float* radius,
        byte* flags,
        float camX,
        float camY,
        float camZ,
        float* planeNx,
        float* planeNy,
        float* planeNz,
        float* planeDist,
        int hasOptic,
        float* opticNx,
        float* opticNy,
        float* opticNz,
        float* opticDist,
        float nearSq,
        float farSq,
        byte* outTier);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_classify_bots_dual_v2_avx2(
        int count,
        float* px,
        float* py,
        float* pz,
        float* radius,
        byte* flags,
        float camX,
        float camY,
        float camZ,
        float* planeNx,
        float* planeNy,
        float* planeNz,
        float* planeDist,
        int hasOptic,
        float* opticNx,
        float* opticNy,
        float* opticNz,
        float* opticDist,
        float nearSq,
        float farSq,
        byte* outTier,
        byte* outVisMask);

    // -------------------------------------------------------------------------
    // Non-Privileged MainThread On-CPU Cycle Meter (`perfopt_cycle_meter.c`)
    // Uses Win32 `QueryThreadCycleTime` + QPC `wall_us` inside a 32,768-slot ring buffer.
    // -------------------------------------------------------------------------

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    [SuppressGCTransition]
    public static extern void perfopt_driver_begin_frame(int frame);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    [SuppressGCTransition]
    public static extern void perfopt_driver_begin_frame_ex(int frame, uint dtUs);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_driver_reset_clock();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern ulong perfopt_driver_get_clock_us();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_shadow_verify_set_rate(float rate);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern float perfopt_shadow_verify_get_rate();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_shadow_verify_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_shadow_verify_get_stats(
        ulong* outSamples,
        ulong* outBoolMismatches,
        float* outMaxErrMm,
        float* outP99ErrMm);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cycle_meter_reset();

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cycle_meter_tick(int frame, int phaseTag);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern void perfopt_cycle_meter_get_summary(
        ulong* outFrames,
        ulong* outTotalCycles,
        ulong* outMaxCycles,
        ulong* outLastCycles);

    [DllImport(NativeDllName, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    public static extern int perfopt_cycle_meter_dump_csv(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string utf8Path);
}
