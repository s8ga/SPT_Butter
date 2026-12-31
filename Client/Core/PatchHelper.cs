using System;
using System.Threading;
using SPTushonka.Reflection.Patching;

namespace SPT_Butter.Core;

/// <summary>
/// Fail-closed Harmony `ModulePatch` lifecycle helpers. Any target signature or
/// reflection mismatch degrades only the owning module with an `[UpgradeCheck]` warning
/// rather than aborting plugin startup.
/// </summary>
internal static class PatchHelper
{
    private static int _activePatchCount;

    public static int ActivePatchCount => Math.Max(0, Volatile.Read(ref _activePatchCount));

    public static bool TryEnable<TPatch>(ref TPatch slot, string moduleId, out string error)
        where TPatch : ModulePatch, new()
    {
        error = null;
        if (slot != null) return true;
        try
        {
            var p = new TPatch();
            p.Enable();
            slot = p;
            Interlocked.Increment(ref _activePatchCount);
            return true;
        }
        catch (Exception ex)
        {
            error = $"{typeof(TPatch).Name}: {ex.Message}";
            Plugin.Log?.LogWarning($"[UpgradeCheck] [{moduleId}] Patch enable failed ({error}); degrading safely.");
            slot = null;
            return false;
        }
    }

    public static void SafeDisable<TPatch>(ref TPatch slot)
        where TPatch : ModulePatch
    {
        if (slot == null) return;
        try
        {
            slot.Disable();
        }
        catch
        {
        }
        slot = null;
        Interlocked.Decrement(ref _activePatchCount);
    }
}
