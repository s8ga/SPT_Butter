using System;
using System.Collections.Generic;
using EFT.InventoryLogic;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 6 (Item D): Single call-site bypass for the unconditional
/// <c>UnityEngine.Debug.Log("&gt;&gt;&gt; Shot blocked by armor piece")</c>
/// inside <c>ArmorComponent.SetPenetrationStatus(Shot)</c>.
/// Preserves all other Unity logs, warnings, errors, mod logs, and armor damage math.
/// </summary>
internal static class ArmorLogOpt
{
    private static readonly NativeHookGroup Hooks = new();
    private static readonly NativeHookSlot _armorSlot = Hooks.AddSlot(
        "ArmorComponent.SetPenetrationStatus",
        en => NativeSimd.perfopt_armor_log_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_armor_log_hook_uninstall);

    private static volatile bool _enabled = true;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();
    public static bool IsHealthy => Hooks.IsHealthy;
    public static string HealthDetail => Hooks.HealthDetail;

    public static bool Enabled
    {
        get => _armorSlot.IsLocallyInstalled && _enabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            _armorSlot.SetGate(_enabled && PerfOptFrameDriver.IsInRaid);
        }
    }

    public static void Initialize(bool initialEnabled)
    {
        _enabled = initialEnabled;
        Hooks.PrepareDeferred();
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!Hooks.TryBeginDeferredInstall())
        {
            return;
        }

        var errors = new List<string>();
        bool ok = _armorSlot.InstallMidFunction(
            typeof(ArmorComponent),
            "SetPenetrationStatus",
            new[] { typeof(EFT.Ballistics.Shot) },
            (fnPen, _, errs) =>
            {
                if (!Il2CppLookup.TryGetDirectMethod(
                        typeof(Debug), "Log", new[] { typeof(Il2CppSystem.Object) }, out _, out IntPtr fnLog, errs)
                    || fnLog == IntPtr.Zero)
                {
                    return false;
                }
                return NativeSimd.perfopt_armor_log_hook_install((nuint)fnPen, (nuint)fnLog) != 0;
            },
            "ArmorComponent.SetPenetrationStatus literal/E8 signature mismatch",
            errors);

        if (!ok)
        {
            _enabled = false;
        }
        else
        {
            _armorSlot.SetGate(_enabled && PerfOptFrameDriver.IsInRaid);
        }

        Hooks.FinalizeInstall(errors);
        if (ok)
        {
            Plugin.Log?.LogInfo($"[ArmorLogOpt] Installed single call-site armor-block log bypass at 0x{NativeSimd.perfopt_armor_log_hook_get_site():X} (Enabled={_enabled}).");
        }
        else if (!_armorSlot.IsYielded)
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [armor_log_opt] {Hooks.HealthDetail}.");
        }
    }

    internal static void SetRaidActive(bool inRaid)
    {
        _armorSlot.SetGate(_enabled && inRaid);
    }

    public static void Shutdown()
    {
        _enabled = false;
        Hooks.ShutdownAll();
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, IDeferredNativeHookModule
    {
        public string Id => "armor_log_opt";
        public bool Enabled { get => ArmorLogOpt.Enabled; set => ArmorLogOpt.Enabled = value; }
        public bool IsHealthy => ArmorLogOpt.IsHealthy;
        public string HealthDetail => ArmorLogOpt.HealthDetail;
        public int ActiveNativeHookCount => Hooks.ActiveNativeHookCount;
        public void SetRaidActive(bool inRaid) => ArmorLogOpt.SetRaidActive(inRaid);
        public void InstallDeferredNativeHooks() => ArmorLogOpt.InstallDeferredNativeHooks();
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() { }
        public void Shutdown() => ArmorLogOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:ArmorLogOpt.Enabled", () => Enabled, v => Enabled = v);
        }

        public object CaptureSnapshot()
        {
            nuint site = _armorSlot.IsLocallyInstalled ? NativeSimd.perfopt_armor_log_hook_get_site() : 0;
            return new
            {
                enabled = ArmorLogOpt.Enabled,
                healthy = IsHealthy,
                patch_site = NativeHookHelper.FormatAddress(site)
            };
        }
    }
}
