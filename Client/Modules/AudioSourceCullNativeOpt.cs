using System;
using System.Collections.Generic;
using SPT_Butter.Core;
using SPT_Butter.Interop;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 3B.3: Pure native x64 zero-marshaling spatial/temporal position cache for
/// <c>Audio.AudioCulling.AudioSourceCullingHandler.GetPosition</c> (<c>0x22328D0</c>, 10B prologue).
/// Eliminates mid-frame <c>Transform::SyncPositionJobWait (0x1171C30)</c> stalls across
/// culled/peripheral audio sources while preserving destroyed-object null safety.
/// </summary>
internal sealed unsafe class AudioSourceCullNativeOpt : SingleNativeHookModule
{
    private int _maxAgeFrames = 16;

    public static AudioSourceCullNativeOpt Instance { get; } = new();
    public static IPerfOptModule Module => Instance;

    public override string Id => "audio_pos_cache";
    protected override string EnabledMutatorKey => "perfopt:AudioPosCache.Enabled";
    protected override NativeHookActivationMode ActivationMode => NativeHookActivationMode.RaidScoped;
    protected override bool DisableInHeadless => true;
    protected override string CaveName => "AudioSourcePosCacheStub";
    protected override NativeHookHelper.NativeGetCaveFn GetCaveFn => NativeSimd.perfopt_audio_pos_hook_get_cave;

    protected override bool NativeIsInstalled() => NativeSimd.perfopt_audio_pos_hook_is_installed() != 0;
    protected override void NativeSetEnabled(bool enabled) => NativeSimd.perfopt_audio_pos_hook_set_enabled(enabled ? 1 : 0);
    protected override void NativeUninstall() => NativeSimd.perfopt_audio_pos_hook_uninstall();
    protected override void ResetNativeCache() => NativeSimd.perfopt_audio_pos_cache_reset();

    public int MaxAgeFrames
    {
        get => IsLocallyInstalled ? NativeSimd.perfopt_audio_pos_hook_get_max_age() : _maxAgeFrames;
        set
        {
            _maxAgeFrames = Math.Clamp(value, 1, 64);
            if (IsLocallyInstalled) NativeSimd.perfopt_audio_pos_hook_set_max_age(_maxAgeFrames);
        }
    }

    public static void Initialize(bool initialEnabled, int maxAgeFrames = 16)
        => Instance.InitializeCore(initialEnabled, maxAgeFrames);

    private void InitializeCore(bool initialEnabled, int maxAgeFrames)
    {
        _maxAgeFrames = Math.Clamp(maxAgeFrames, 1, 64);
        DeferInstall(initialEnabled, InstallDeferred);
    }

    private void InstallDeferred()
    {
        var errors = new List<string>();
        bool okPtr = Il2CppLookup.TryResolvePrologueTarget(
            typeof(global::Audio.AudioCulling.AudioSourceCullingHandler),
            nameof(global::Audio.AudioCulling.AudioSourceCullingHandler.GetPosition),
            new[] { typeof(UnityEngine.AudioSource) },
            "AudioSourceCullingHandler.GetPosition",
            out System.Reflection.MethodBase gpMethod,
            out _,
            out IntPtr fnPtr,
            out bool yielded,
            out string yieldReason,
            errors);

        if (yielded)
        {
            YieldInstall("AudioSourceCullingHandler.GetPosition", yieldReason);
            return;
        }

        if (!okPtr || fnPtr == IntPtr.Zero)
        {
            FailInstall($"Metadata lookup failed ({string.Join("; ", errors)})");
            return;
        }

        int cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;
        bool ok = NativeSimd.perfopt_audio_pos_hook_install((nuint)fnPtr, cachedPtrOff) != 0;
        if (CompleteInstall(
            UserEnabled,
            ok,
            $"AudioSourceCullingHandler.GetPosition 10B prologue mismatch at 0x{fnPtr:X}",
            applyInitialParams: () => NativeSimd.perfopt_audio_pos_hook_set_max_age(_maxAgeFrames),
            logInstalled: () =>
            {
                ulong hits = 0, misses = 0; nuint site = 0;
                NativeSimd.perfopt_audio_pos_hook_get_stats(&hits, &misses, &site);
                Plugin.Log?.LogInfo($"[AudioSourceCullNativeOpt] Installed 10B GetPosition cache at 0x{site:X} (MaxAge={_maxAgeFrames}f, Enabled={UserEnabled}).");
            }))
        {
            BindPrologueLateGuard(gpMethod, "AudioSourceCullingHandler.GetPosition");
        }
    }

    protected override void RegisterExtraMutators(PerfOptMutatorTable mutators)
    {
        mutators.BindInt("perfopt:AudioPosCache.MaxAgeFrames", () => MaxAgeFrames, v => MaxAgeFrames = v);
    }

    public override object CaptureSnapshot()
    {
        ulong hits = 0, misses = 0; nuint site = 0;
        if (IsLocallyInstalled) NativeSimd.perfopt_audio_pos_hook_get_stats(&hits, &misses, &site);
        return new
        {
            enabled = Enabled,
            healthy = IsHealthy,
            installed = Installed,
            max_age_frames = MaxAgeFrames,
            hits,
            misses,
            hit_pct = NativeHookHelper.ComputePct(hits, hits + misses),
            site = NativeHookHelper.FormatAddress(site)
        };
    }
}
