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
    private static bool _deferPending;
    private static bool _installed;
    private static bool _yielded;
    private static volatile bool _enabled = true;
    private static string _healthDetail = "uninitialized";

    public static IPerfOptModule Module { get; } = new ModuleAdapter();
    public static bool IsHealthy => _deferPending || _installed || _yielded;
    public static string HealthDetail => _healthDetail;

    public static bool Enabled
    {
        get => _installed && _enabled;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            if (_installed)
            {
                NativeSimd.perfopt_armor_log_hook_set_enabled((_enabled && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
            }
        }
    }

    public static void Initialize(bool initialEnabled)
    {
        _installed = false;
        _yielded = false;
        _enabled = initialEnabled;
        _deferPending = true;
        _healthDetail = "deferred_post_chainloader";
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!_deferPending)
        {
            return;
        }
        _deferPending = false;

        var errors = new List<string>();
        bool okPen = Il2CppLookup.TryResolveMidFunctionTarget(
            typeof(ArmorComponent),
            "SetPenetrationStatus",
            new[] { typeof(EFT.Ballistics.Shot) },
            "ArmorComponent.SetPenetrationStatus",
            out _,
            out IntPtr fnPen,
            out _yielded,
            out string yieldReason,
            errors);

        if (_yielded)
        {
            _installed = false;
            _enabled = false;
            _healthDetail = $"yielded ({yieldReason})";
            return;
        }

        bool okLog = Il2CppLookup.TryGetDirectMethod(
            typeof(Debug), "Log", new[] { typeof(Il2CppSystem.Object) }, out _, out IntPtr fnLog, errors);

        if (!okPen || !okLog || fnPen == IntPtr.Zero || fnLog == IntPtr.Zero)
        {
            _installed = false;
            _enabled = false;
            _healthDetail = string.Join("; ", errors);
            Plugin.Log?.LogWarning($"[UpgradeCheck] [armor_log_opt] Missing targets ({_healthDetail}).");
            return;
        }

        _installed = NativeSimd.perfopt_armor_log_hook_install((nuint)fnPen, (nuint)fnLog) != 0;
        if (!_installed)
        {
            _enabled = false;
            _healthDetail = "ArmorComponent.SetPenetrationStatus literal/E8 signature mismatch";
            Plugin.Log?.LogWarning($"[UpgradeCheck] [armor_log_opt] {_healthDetail}.");
            return;
        }

        NativeSimd.perfopt_armor_log_hook_set_enabled((_enabled && PerfOptFrameDriver.IsInRaid) ? 1 : 0);
        _healthDetail = "ok";
        Plugin.Log?.LogInfo($"[ArmorLogOpt] Installed single call-site armor-block log bypass at 0x{NativeSimd.perfopt_armor_log_hook_get_site():X} (Enabled={_enabled}).");
    }

    internal static void SetRaidActive(bool inRaid)
    {
        if (_installed)
        {
            NativeSimd.perfopt_armor_log_hook_set_enabled((_enabled && inRaid) ? 1 : 0);
        }
    }

    public static void Shutdown()
    {
        _deferPending = false;
        _enabled = false;
        if (_installed)
        {
            NativeSimd.perfopt_armor_log_hook_uninstall();
            _installed = false;
        }
    }

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, IDeferredNativeHookModule
    {
        public string Id => "armor_log_opt";
        public bool Enabled { get => ArmorLogOpt.Enabled; set => ArmorLogOpt.Enabled = value; }
        public bool IsHealthy => ArmorLogOpt.IsHealthy;
        public string HealthDetail => ArmorLogOpt.HealthDetail;
        public int ActiveNativeHookCount => _installed ? 1 : 0;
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
            nuint site = _installed ? NativeSimd.perfopt_armor_log_hook_get_site() : 0;
            return new
            {
                enabled = ArmorLogOpt.Enabled,
                healthy = IsHealthy,
                patch_site = NativeHookHelper.FormatAddress(site)
            };
        }
    }
}
