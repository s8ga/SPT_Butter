namespace SPT_Butter.Core;

/// <summary>
/// Uniform lifecycle, TelemetryBus mutator/snapshot, and fail-closed health contract
/// implemented by every optimization subsystem in <c>SPT_Butter</c>.
/// </summary>
internal interface IPerfOptModule
{
    /// <summary>Stable snake_case module identifier exposed in TelemetryBus snapshots and `[UpgradeCheck]` logs.</summary>
    string Id { get; }

    /// <summary>Runtime on/off toggle used by config binding and `telem bench` interleaved A/B presets.</summary>
    bool Enabled { get; set; }

    /// <summary>True when all required IL2CPP metadata and native x64 signatures initialized cleanly.</summary>
    bool IsHealthy { get; }

    /// <summary>Human-readable diagnostic reason ("ok" when healthy) preserved across upgrades.</summary>
    string HealthDetail { get; }

    /// <summary>Number of currently installed native x64 hooks/patches owned by this module (0 for managed-only modules).</summary>
    int ActiveNativeHookCount => 0;

    /// <summary>Invoked once per frame by `PerfOptFrameDriver` while inside an active non-Hideout raid.</summary>
    void OnRaidUpdate(int frame);

    /// <summary>Invoked once when leaving an active raid (or before re-entering) to reset transient caches and restore state.</summary>
    void OnRaidExit();

    /// <summary>Permanently uninstalls Harmony/native hooks and frees unmanaged buffers during plugin unload.</summary>
    void Shutdown();

    /// <summary>Binds runtime-toggleable `perfopt:*` keys into the central `PerfOptMutatorTable`.</summary>
    void RegisterMutators(PerfOptMutatorTable mutators);

    /// <summary>Returns an anonymous telemetry diagnostics object serialized into `telem snap perfopt`.</summary>
    object CaptureSnapshot();
}

/// <summary>
/// Implemented by native hook modules that disarm outside active raids and reset transient
/// spatial/temporal caches on raid enter/exit transitions.
/// </summary>
internal interface IRaidScopedHook
{
    void SetRaidActive(bool inRaid);
}

/// <summary>
/// Implemented by native hook modules that allocate executable RX stub pages and expose
/// code-cave address ranges to `ODT-Telemetry` for ETW symbol attribution.
/// </summary>
internal interface ICodeCaveProvider
{
    void RegisterCodeCaves();
}

/// <summary>
/// Implemented by modules whose `GameAssembly.dll` native x64 hooks are deferred from `Plugin.Load()` (T0)
/// until post-chainloader frame 1 (T1) so all third-party plugins have installed their Harmony/native detours.
/// </summary>
internal interface IDeferredNativeHookModule
{
    void InstallDeferredNativeHooks();
}
