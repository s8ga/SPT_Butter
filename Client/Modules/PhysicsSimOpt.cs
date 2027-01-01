using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.InteropServices;
using EFT.Interactive;
using EFT.Quests;
using Il2CppInterop.Runtime;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using UnityEngine;

namespace SPT_Butter.Modules;

/// <summary>
/// Wave 6 (P0): Wall-clock Hz cap + dormant all-sleeping early-out for
/// <c>PhysicsExtensions+Simulation.Update</c> (<c>UnityEngine.Physics.Simulate</c>).
/// Preserves 100% full-rate simulation whenever:
///   - Any active grenade exists (<c>GameWorld.Grenades.Count &gt; 0</c>);
///   - Any tracked Rigidbody was registered by a non-cosmetic caller
///     (vehicles, airdrops, tripwires, broken doors, unknown mod callers);
///   - Any freshly spawned cosmetic Rigidbody (&lt; FreshGraceMs) is within 18m of the camera.
/// </summary>
internal static unsafe class PhysicsSimOpt
{
    [StructLayout(LayoutKind.Sequential)]
    private struct RuntimeFunction
    {
        public uint BeginAddress;
        public uint EndAddress;
        public uint UnwindInfoAddress;
    }

    [DllImport("kernel32.dll", ExactSpelling = true)]
    private static extern IntPtr RtlLookupFunctionEntry(ulong controlPc, out ulong imageBase, IntPtr historyTable);

    private static readonly NativeHookGroup Hooks = new();
    private static readonly NativeHookSlot _simSlot = Hooks.AddSlot(
        "PhysicsExtensions.Simulation.Update",
        en => NativeSimd.perfopt_phys_sim_hook_set_enabled(en ? 1 : 0),
        NativeSimd.perfopt_phys_sim_hook_uninstall,
        resetCacheFn: () => NativeSimd.perfopt_phys_sim_set_raid_active(0),
        onLateYieldFn: () => _enabled = false,
        customHookCountFn: () => 2,
        caves: new[]
        {
            ("PhysSimGateNativeStub", (NativeHookHelper.NativeGetCaveFn)NativeSimd.perfopt_phys_sim_hook_get_cave),
            ("SupportRbTrackNativeStub", (NativeHookHelper.NativeGetCaveFn)NativeSimd.perfopt_phys_sim_supp_get_cave)
        });

    private static volatile bool _enabled = true;
    private static int _targetHz = 55;
    private static int _freshNearTargetHz = 60;
    private static int _priorityTargetHz = 65;
    private static bool _sleepSkipEnabled = true;
    private static int _freshGraceMs = 650;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();
    public static bool IsHealthy => Hooks.IsHealthy;
    public static string HealthDetail => Hooks.HealthDetail;

    public static bool Enabled
    {
        get => _enabled && !_simSlot.IsLateYielded;
        set
        {
            if (_enabled == value) return;
            _enabled = value;
            _simSlot.SetGate(_enabled && PerfOptFrameDriver.IsInRaid);
        }
    }

    public static int TargetHz
    {
        get => _simSlot.IsLocallyInstalled ? NativeSimd.perfopt_phys_sim_get_target_hz() : _targetHz;
        set
        {
            int c = Math.Clamp(value, 0, 240);
            _targetHz = c;
            if (_simSlot.IsLocallyInstalled) NativeSimd.perfopt_phys_sim_set_target_hz(c);
        }
    }

    public static int FreshNearTargetHz
    {
        get => _simSlot.IsLocallyInstalled ? NativeSimd.perfopt_phys_sim_get_fresh_near_hz() : _freshNearTargetHz;
        set
        {
            int c = Math.Clamp(value, 0, 240);
            _freshNearTargetHz = c;
            if (_simSlot.IsLocallyInstalled) NativeSimd.perfopt_phys_sim_set_fresh_near_hz(c);
        }
    }

    public static int PriorityTargetHz
    {
        get => _simSlot.IsLocallyInstalled ? NativeSimd.perfopt_phys_sim_get_priority_hz() : _priorityTargetHz;
        set
        {
            int c = Math.Clamp(value, 0, 240);
            _priorityTargetHz = c;
            if (_simSlot.IsLocallyInstalled) NativeSimd.perfopt_phys_sim_set_priority_hz(c);
        }
    }

    public static bool SleepSkipEnabled
    {
        get => _simSlot.IsLocallyInstalled ? NativeSimd.perfopt_phys_sim_get_sleep_skip() != 0 : _sleepSkipEnabled;
        set
        {
            _sleepSkipEnabled = value;
            if (_simSlot.IsLocallyInstalled) NativeSimd.perfopt_phys_sim_set_sleep_skip(value ? 1 : 0);
        }
    }

    public static int FreshGraceMs
    {
        get => _simSlot.IsLocallyInstalled ? NativeSimd.perfopt_phys_sim_get_fresh_grace_ms() : _freshGraceMs;
        set
        {
            int c = Math.Clamp(value, 0, 5000);
            _freshGraceMs = c;
            if (_simSlot.IsLocallyInstalled) NativeSimd.perfopt_phys_sim_set_fresh_grace_ms(c);
        }
    }

    private static uint GetChainRootBegin(ulong imgBase, RuntimeFunction rf)
    {
        RuntimeFunction cur = rf;
        for (int depth = 0; depth < 16; depth++)
        {
            uint uRva = cur.UnwindInfoAddress;
            if ((uRva & 1u) != 0u)
            {
                cur = *(RuntimeFunction*)(imgBase + (uRva & ~1u));
                continue;
            }
            byte* ui = (byte*)(imgBase + uRva);
            byte flags = (byte)(ui[0] >> 3);
            if ((flags & 0x4) == 0)
            {
                break;
            }
            int alignedCodes = (ui[2] + 1) & ~1;
            cur = *(RuntimeFunction*)(ui + 4 + alignedCodes * 2);
        }
        return cur.BeginAddress;
    }

    private static void TryAddRange(List<nuint> begins, List<nuint> ends, Type t, string methodName, Type[] args, List<string> errors)
    {
        bool ok = args == null
            ? Il2CppLookup.TryGetUniqueDirectMethodByName(t, methodName, out _, out IntPtr fnPtr, errors)
            : Il2CppLookup.TryGetDirectMethod(t, methodName, args, out _, out fnPtr, errors);
        if (!ok || fnPtr == IntPtr.Zero)
        {
            return;
        }
        IntPtr pRf = RtlLookupFunctionEntry((ulong)fnPtr, out ulong imgBase, IntPtr.Zero);
        if (pRf == IntPtr.Zero || imgBase == 0)
        {
            errors?.Add($"{t.Name}.{methodName}: RtlLookupFunctionEntry failed");
            return;
        }
        RuntimeFunction rf = *(RuntimeFunction*)pRf;
        uint endRva = rf.EndAddress;
        RuntimeFunction* next = ((RuntimeFunction*)pRf) + 1;
        for (int j = 0; j < 16; j++, next++)
        {
            if (next->BeginAddress < rf.BeginAddress
                || next->EndAddress <= next->BeginAddress
                || (next->BeginAddress - rf.BeginAddress) >= 0x10000u)
            {
                break;
            }
            if (GetChainRootBegin(imgBase, *next) != rf.BeginAddress)
            {
                break;
            }
            if (next->EndAddress > endRva)
            {
                endRva = next->EndAddress;
            }
        }
        nuint b = (nuint)(imgBase + rf.BeginAddress);
        nuint e = (nuint)(imgBase + endRva);
        if (e > b)
        {
            begins.Add(b);
            ends.Add(e);
        }
    }

    public static void Initialize(bool initialEnabled, int targetHz, bool sleepSkipEnabled, int freshGraceMs, int freshNearTargetHz = 60, int priorityTargetHz = 65)
    {
        _enabled = initialEnabled;
        _targetHz = Math.Clamp(targetHz, 0, 240);
        _freshNearTargetHz = Math.Clamp(freshNearTargetHz, 0, 240);
        _priorityTargetHz = Math.Clamp(priorityTargetHz, 0, 240);
        _sleepSkipEnabled = sleepSkipEnabled;
        _freshGraceMs = Math.Clamp(freshGraceMs, 0, 5000);
        Hooks.PrepareDeferred();
    }

    internal static void InstallDeferredNativeHooks()
    {
        if (!Hooks.TryBeginDeferredInstall())
        {
            return;
        }

        var errors = new List<string>();
        bool okSimUpd = Il2CppLookup.TryResolvePrologueTarget(
            typeof(PhysicsExtensions.Simulation),
            "Update",
            Type.EmptyTypes,
            "PhysicsExtensions.Simulation.Update",
            out MethodBase simMethod,
            out _,
            out IntPtr fnSimUpdate,
            out bool simYielded,
            out string simReason,
            errors);

        bool okSupp = Il2CppLookup.TryResolvePrologueTarget(
            typeof(PhysicsExtensions.UpdateController),
            "SupportRigidbody",
            new[] { typeof(Rigidbody), typeof(float), typeof(ObjectVisibility) },
            "PhysicsExtensions.UpdateController.SupportRigidbody",
            out MethodBase suppMethod,
            out _,
            out IntPtr fnSuppRb,
            out bool suppYielded,
            out string suppReason,
            errors);

        if (simYielded || suppYielded)
        {
            _simSlot.MarkYielded(simYielded ? simReason : suppReason);
            _enabled = false;
            Hooks.FinalizeInstall(errors);
            return;
        }

        bool okPhysSim = Il2CppLookup.TryGetDirectMethod(typeof(Physics), "Simulate", new[] { typeof(float) }, out _, out IntPtr fnPhysSim, errors);

        if (!okSimUpd || !okPhysSim || !okSupp || fnSimUpdate == IntPtr.Zero || fnPhysSim == IntPtr.Zero || fnSuppRb == IntPtr.Zero)
        {
            _enabled = false;
            Hooks.FinalizeInstall(errors);
            Plugin.Log?.LogWarning($"[UpgradeCheck] [physics_sim_opt] Missing targets ({Hooks.HealthDetail}).");
            return;
        }

        // Resolve UpdateController._rigidbodies static field slot pointer (static classes -> GetIl2CppClass + GetIl2CppNestedType).
        IntPtr peClass = IL2CPP.GetIl2CppClass("Assembly-CSharp.dll", "", "PhysicsExtensions");
        IntPtr ucClass = peClass != IntPtr.Zero ? IL2CPP.GetIl2CppNestedType(peClass, "UpdateController") : IntPtr.Zero;
        IntPtr fldRbList = ucClass != IntPtr.Zero ? IL2CPP.GetIl2CppField(ucClass, "_rigidbodies") : IntPtr.Zero;
        nuint rbListStaticSlot = 0;
        if (ucClass != IntPtr.Zero && fldRbList != IntPtr.Zero)
        {
            IL2CPP.il2cpp_runtime_class_init(ucClass);
            int fldOff = (int)IL2CPP.il2cpp_field_get_offset(fldRbList);
            IntPtr expectedListPtr = IntPtr.Zero;
            IL2CPP.il2cpp_field_static_get_value(fldRbList, &expectedListPtr);
            byte* supp = (byte*)fnSuppRb;
            int staticFieldsOff = 0;
            if (supp[0x77] == 0x48 && supp[0x78] == 0x8B && supp[0x79] == 0x88)
            {
                staticFieldsOff = *(int*)(supp + 0x7A);
            }
            if (staticFieldsOff > 0 && fldOff >= 0)
            {
                IntPtr statics = *(IntPtr*)((byte*)ucClass + staticFieldsOff);
                if (statics != IntPtr.Zero && *(IntPtr*)((byte*)statics + fldOff) == expectedListPtr)
                {
                    rbListStaticSlot = (nuint)((byte*)statics + fldOff);
                }
            }
        }
        if (rbListStaticSlot == 0)
        {
            errors.Add("UpdateController._rigidbodies static slot unresolved");
        }

        int cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;
        int offListItems = 0x10;
        int offListSize = 0x18;
        int offArrayFirst = Il2CppLookup.ArrayDataOffset;
        Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<PhysicsExtensions.UpdateController.RigidbodyData>>("_items", out offListItems, null);
        Il2CppLookup.TryGetFieldOffset<Il2CppSystem.Collections.Generic.List<PhysicsExtensions.UpdateController.RigidbodyData>>("_size", out offListSize, null);

        IntPtr rbDataClass = Il2CppClassPointerStore<PhysicsExtensions.UpdateController.RigidbodyData>.NativeClassPtr;
        uint rbAlign = 0;
        int valSz = rbDataClass != IntPtr.Zero ? (int)IL2CPP.il2cpp_class_value_size(rbDataClass, ref rbAlign) : 16;
        int rbDataStride = valSz >= 16 ? valSz : 16;
        int offRbDataRb = 0;
        if (Il2CppLookup.TryGetFieldOffset<PhysicsExtensions.UpdateController.RigidbodyData>("rigidbody", out int rawRbOff, null))
        {
            bool isVal = rbDataClass != IntPtr.Zero && IL2CPP.il2cpp_class_is_valuetype(rbDataClass);
            offRbDataRb = (isVal && rawRbOff >= 0x10) ? (rawRbOff - 0x10) : rawRbOff;
        }

        int offGwGrenades = -1;
        Il2CppLookup.TryGetFieldOffset<EFT.GameWorld>("Grenades", out offGwGrenades, null);
        int offHydraList = -1;
        Il2CppLookup.TryGetFieldOffset<DictionaryListHydra<int, Throwable>>("_iteration", out offHydraList, null);
        int offThrowableRb = -1;
        Il2CppLookup.TryGetFieldOffset<Throwable>("Rigidbody", out offThrowableRb, null);
        NativeSimd.perfopt_phys_sim_set_throwable_rb_off(offThrowableRb);

        Il2CppLookup.TryGetDirectMethod(typeof(Rigidbody), "IsSleeping", Type.EmptyTypes, out IntPtr miSleep, out IntPtr fnSleep, errors);
        Il2CppLookup.TryGetDirectMethod(typeof(Rigidbody), "get_position", Type.EmptyTypes, out IntPtr miPos, out IntPtr fnPos, null);

        // Fail-safe cosmetic caller whitelist: ANY other caller (vehicles, airdrops, tripwires,
        // broken doors, flares, mod callers) stays RB_FLAG_EXEMPT (100% full-rate).
        var begins = new List<nuint>(8);
        var ends = new List<nuint>(8);
        var wlErrs = new List<string>();
        TryAddRange(begins, ends, typeof(CorpseRagdoll), "Start", Type.EmptyTypes, wlErrs);
        TryAddRange(begins, ends, typeof(CorpseRagdoll), "AttachWeapon", null, wlErrs);
        TryAddRange(begins, ends, typeof(LootItem), "StartPhysics", Type.EmptyTypes, wlErrs);
        TryAddRange(begins, ends, typeof(SmallPhysicsObject), "PlayCollision", null, wlErrs);
        TryAddRange(begins, ends, typeof(ShootableQuestLocationObject), "PlayBreakPhysics", null, wlErrs);
        TryAddRange(begins, ends, typeof(MgBelt), "SetPhysicsPartsEnabled", new[] { typeof(bool) }, wlErrs);
        TryAddRange(begins, ends, typeof(EFT.BeltDetachablePart), "Spawn", null, wlErrs);
        TryAddRange(begins, ends, typeof(global::BrokenDoor), "Breach", null, wlErrs);

        if (begins.Count > 0)
        {
            fixed (nuint* pB = begins.ToArray())
            fixed (nuint* pE = ends.ToArray())
            {
                NativeSimd.perfopt_phys_sim_set_cosmetic_ranges(pB, pE, begins.Count);
            }
        }

        // Vehicle callers (BTR wheels / suspension): bounded high-priority 65 Hz <=45m, normal 55 Hz >45m.
        var vehBegins = new List<nuint>(4);
        var vehEnds = new List<nuint>(4);
        TryAddRange(vehBegins, vehEnds, typeof(global::WheelDrive), "OnEnable", Type.EmptyTypes, wlErrs);
        TryAddRange(vehBegins, vehEnds, typeof(global::VehicleSuspension), "SuspensionOn", Type.EmptyTypes, wlErrs);
        if (vehBegins.Count > 0)
        {
            fixed (nuint* pVB = vehBegins.ToArray())
            fixed (nuint* pVE = vehEnds.ToArray())
            {
                NativeSimd.perfopt_phys_sim_set_vehicle_ranges(pVB, pVE, vehBegins.Count);
            }
        }

        NativeSimd.perfopt_phys_sim_set_layout(
            rbListStaticSlot,
            cachedPtrOff,
            offListItems,
            offListSize,
            offArrayFirst,
            rbDataStride,
            offRbDataRb,
            offGwGrenades,
            offHydraList,
            (nuint)fnSleep,
            (nuint)miSleep,
            (nuint)fnPos,
            (nuint)miPos);

        bool installed = NativeSimd.perfopt_phys_sim_hook_install((nuint)fnSimUpdate, (nuint)fnPhysSim, (nuint)fnSuppRb) != 0;
        if (!installed)
        {
            errors.Add("Simulation.Update SmoothSimulate tail-jmp or SupportRigidbody 10B prologue signature mismatch");
            _enabled = false;
            Hooks.FinalizeInstall(errors);
            Plugin.Log?.LogWarning($"[UpgradeCheck] [physics_sim_opt] Native install failed ({Hooks.HealthDetail}).");
            return;
        }

        _simSlot.MarkInstalled();
        _simSlot.AddLateGuard(simMethod, "PhysicsExtensions.Simulation.Update");
        _simSlot.AddLateGuard(suppMethod, "PhysicsExtensions.UpdateController.SupportRigidbody");
        NativeSimd.perfopt_phys_sim_set_target_hz(_targetHz);
        NativeSimd.perfopt_phys_sim_set_fresh_near_hz(_freshNearTargetHz);
        NativeSimd.perfopt_phys_sim_set_priority_hz(_priorityTargetHz);
        NativeSimd.perfopt_phys_sim_set_sleep_skip(_sleepSkipEnabled ? 1 : 0);
        NativeSimd.perfopt_phys_sim_set_fresh_grace_ms(_freshGraceMs);
        _simSlot.SetGate(_enabled && PerfOptFrameDriver.IsInRaid);

        Hooks.FinalizeInstall(errors, okDetail: $"ok (cosmetic_ranges={begins.Count}, vehicle_ranges={vehBegins.Count})");
        nuint simSite = 0, suppSite = 0;
        NativeSimd.perfopt_phys_sim_hook_get_stats(null, null, null, null, null, null, null, null, &simSite, &suppSite);
        Plugin.Log?.LogInfo($"[PhysicsSimOpt] Installed P0 native hooks (SimTail=0x{simSite:X}, SupportRb=0x{suppSite:X}, Hz={_targetHz}, PriorityHz={_priorityTargetHz}, RagdollHz={_freshNearTargetHz}, SleepSkip={_sleepSkipEnabled}, GraceMs={_freshGraceMs}, CosmeticRanges={begins.Count}, VehicleRanges={vehBegins.Count}, Enabled={_enabled}).");
    }

    internal static void SetRaidActive(bool inRaid)
    {
        if (!_simSlot.IsLocallyInstalled) return;
        if (inRaid && Hooks.CheckRaidEnterLateYields()) return;
        if (_simSlot.IsLateYielded) return;
        NativeSimd.perfopt_phys_sim_set_raid_active(inRaid ? 1 : 0);
        _simSlot.SetGate(_enabled && inRaid);
    }

    public static void Shutdown()
    {
        _enabled = false;
        Hooks.ShutdownAll();
        NativeSimd.perfopt_phys_sim_set_gameworld(0);
    }

    private static void TryRegisterCodeCavesWithTelemetry() => Hooks.RegisterAllCaves();

    private sealed class ModuleAdapter : IPerfOptModule, IRaidScopedHook, ICodeCaveProvider, IDeferredNativeHookModule
    {
        public string Id => "physics_sim_opt";
        public bool Enabled { get => PhysicsSimOpt.Enabled; set => PhysicsSimOpt.Enabled = value; }
        public bool IsHealthy => PhysicsSimOpt.IsHealthy;
        public string HealthDetail => PhysicsSimOpt.HealthDetail;
        public int ActiveNativeHookCount => Hooks.ActiveNativeHookCount;
        public void SetRaidActive(bool inRaid) => PhysicsSimOpt.SetRaidActive(inRaid);
        public void RegisterCodeCaves() => PhysicsSimOpt.TryRegisterCodeCavesWithTelemetry();
        public void InstallDeferredNativeHooks() => PhysicsSimOpt.InstallDeferredNativeHooks();
        public void OnRaidExit() { }
        public void Shutdown() => PhysicsSimOpt.Shutdown();

        public void OnRaidUpdate(int frame)
        {
            if (!_simSlot.IsActiveInstalled) return;
            if (PerfOptFrameDriver.HasCamera)
            {
                Vector3 p = PerfOptFrameDriver.CameraPosition;
                NativeSimd.perfopt_phys_sim_set_camera(p.x, p.y, p.z, 1);
            }
            else
            {
                NativeSimd.perfopt_phys_sim_set_camera(0f, 0f, 0f, 0);
            }
        }

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:PhysicsSimOpt.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindInt("perfopt:PhysicsSimOpt.TargetHz", () => TargetHz, v => TargetHz = v);
            mutators.BindInt("perfopt:PhysicsSimOpt.FreshNearTargetHz", () => FreshNearTargetHz, v => FreshNearTargetHz = v);
            mutators.BindInt("perfopt:PhysicsSimOpt.PriorityTargetHz", () => PriorityTargetHz, v => PriorityTargetHz = v);
            mutators.BindBool("perfopt:PhysicsSimOpt.SleepSkipEnabled", () => SleepSkipEnabled, v => SleepSkipEnabled = v);
            mutators.BindInt("perfopt:PhysicsSimOpt.FreshGraceMs", () => FreshGraceMs, v => FreshGraceMs = v);
        }

        public object CaptureSnapshot()
        {
            ulong exec = 0, hzSk = 0, slpSk = 0, exF = 0, grF = 0, fnF = 0, supEv = 0, supEx = 0, vehF = 0, supVeh = 0;
            nuint simSite = 0, suppSite = 0;
            if (_simSlot.IsLocallyInstalled)
            {
                NativeSimd.perfopt_phys_sim_hook_get_stats(&exec, &hzSk, &slpSk, &exF, &grF, &fnF, &supEv, &supEx, &simSite, &suppSite);
                NativeSimd.perfopt_phys_sim_get_priority_stats(&vehF, &supVeh);
            }
            return new
            {
                enabled = PhysicsSimOpt.Enabled,
                healthy = IsHealthy,
                target_hz = TargetHz,
                priority_target_hz = PriorityTargetHz,
                fresh_near_hz = FreshNearTargetHz,
                sleep_skip_enabled = SleepSkipEnabled,
                fresh_grace_ms = FreshGraceMs,
                sim_site = NativeHookHelper.FormatAddress(simSite),
                support_site = NativeHookHelper.FormatAddress(suppSite),
                executed = exec,
                hz_skipped = hzSk,
                sleeping_skipped = slpSk,
                exempt_forced = exF,
                vehicle_near_forced = vehF,
                grenade_forced = grF,
                fresh_near_forced = fnF,
                support_events = supEv,
                support_exempt = supEx,
                support_vehicle = supVeh,
                skip_pct = NativeHookHelper.ComputePct(hzSk + slpSk, exec + hzSk + slpSk)
            };
        }
    }
}
