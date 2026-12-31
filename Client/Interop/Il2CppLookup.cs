using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.InteropServices;
using BepInEx.Unity.IL2CPP;
using HarmonyLib;
using Il2CppInterop.Common;
using Il2CppInterop.Runtime;
using Il2CppInterop.Runtime.InteropTypes.Arrays;

namespace SPT_Butter.Interop;

/// <summary>
/// Centralized, upgrade-resilient IL2CPP metadata & native layout lookup helpers.
/// Eliminates hardcoded field/header offsets and supports automatic fallback between
/// plain fields (`Foo`) and C# auto-property backing fields (`<Foo>k__BackingField`)
/// across SPT 5.x / EFT version upgrades.
/// </summary>
internal static unsafe class Il2CppLookup
{
    internal const int FallbackArrayDataOffset = 0x20;
    internal const int FallbackCachedPtrOffset = 0x10;

    private const int ArrayProbeSentinel = 0x5A5A3C3C;
    private const int ArrayDataProbeMinOffset = 0x10;
    private const int ArrayDataProbeMaxOffset = 0x40;
    private const int CachedPtrMinValidOffset = 0x08;
    private const int CachedPtrMaxValidOffset = 0x30;

    private static bool _runtimeLayoutsInitialized;
    private static int _arrayDataOffset = FallbackArrayDataOffset;
    private static int _unityCachedPtrOffset = FallbackCachedPtrOffset;

    public static int ArrayDataOffset
    {
        get
        {
            EnsureRuntimeLayouts();
            return _arrayDataOffset;
        }
    }

    public static int UnityObjectCachedPtrOffset
    {
        get
        {
            EnsureRuntimeLayouts();
            return _unityCachedPtrOffset;
        }
    }

    private static void EnsureRuntimeLayouts()
    {
        if (_runtimeLayoutsInitialized) return;
        _runtimeLayoutsInitialized = true;

        try
        {
            var probe = new Il2CppStructArray<int>(1);
            probe[0] = ArrayProbeSentinel;
            IntPtr arrPtr = probe.Pointer;
            if (arrPtr != IntPtr.Zero)
            {
                for (int off = ArrayDataProbeMinOffset; off <= ArrayDataProbeMaxOffset; off += sizeof(int))
                {
                    if (*(int*)((byte*)arrPtr + off) == ArrayProbeSentinel)
                    {
                        _arrayDataOffset = off;
                        break;
                    }
                }
            }
        }
        catch
        {
            _arrayDataOffset = FallbackArrayDataOffset;
        }

        try
        {
            IntPtr uoClass = Il2CppClassPointerStore<UnityEngine.Object>.NativeClassPtr;
            if (uoClass != IntPtr.Zero)
            {
                IntPtr fp = IL2CPP.GetIl2CppField(uoClass, "m_CachedPtr");
                if (fp != IntPtr.Zero)
                {
                    int off = (int)IL2CPP.il2cpp_field_get_offset(fp);
                    if (off >= CachedPtrMinValidOffset && off <= CachedPtrMaxValidOffset)
                    {
                        _unityCachedPtrOffset = off;
                    }
                }
            }
        }
        catch
        {
            _unityCachedPtrOffset = FallbackCachedPtrOffset;
        }
    }

    /// <summary>
    /// Resolves an IL2CPP field offset by name, automatically probing `<name>k__BackingField`
    /// (and `<PascalName>k__BackingField`) if BSG converts a field into an auto-property in a patch.
    /// </summary>
    public static bool TryGetFieldOffset<T>(string fieldName, out int offset, List<string> errors = null)
    {
        IntPtr cls = Il2CppClassPointerStore<T>.NativeClassPtr;
        return TryGetFieldOffset(cls, typeof(T).FullName ?? typeof(T).Name, fieldName, out offset, errors);
    }

    public static bool TryGetFieldOffset(
        IntPtr classPtr,
        string typeLabel,
        string fieldName,
        out int offset,
        List<string> errors = null)
    {
        offset = -1;
        if (classPtr == IntPtr.Zero || string.IsNullOrEmpty(fieldName))
        {
            errors?.Add($"{typeLabel}: NativeClassPtr is zero");
            return false;
        }

        IntPtr fieldPtr = IL2CPP.il2cpp_class_get_field_from_name(classPtr, fieldName);
        if (fieldPtr == IntPtr.Zero && fieldName[0] != '<')
        {
            const string backingSuffix = "_k__BackingField";
            if (fieldName.Length > backingSuffix.Length + 1
                && fieldName[0] == '_'
                && fieldName.EndsWith(backingSuffix, StringComparison.Ordinal))
            {
                string inner = fieldName.Substring(1, fieldName.Length - 1 - backingSuffix.Length);
                fieldPtr = IL2CPP.il2cpp_class_get_field_from_name(classPtr, $"<{inner}>k__BackingField");
                if (fieldPtr == IntPtr.Zero)
                {
                    fieldPtr = IL2CPP.il2cpp_class_get_field_from_name(classPtr, inner);
                }
            }
            if (fieldPtr == IntPtr.Zero)
            {
                fieldPtr = IL2CPP.il2cpp_class_get_field_from_name(classPtr, $"<{fieldName}>k__BackingField");
            }
            if (fieldPtr == IntPtr.Zero && fieldName.Length > 1 && fieldName[0] == '_')
            {
                string trimmed = fieldName.Substring(1);
                string pascal = char.ToUpperInvariant(trimmed[0]) + trimmed.Substring(1);
                fieldPtr = IL2CPP.il2cpp_class_get_field_from_name(classPtr, $"<{pascal}>k__BackingField");
            }
        }

        if (fieldPtr == IntPtr.Zero)
        {
            errors?.Add($"{typeLabel}.{fieldName} missing");
            return false;
        }

        offset = (int)IL2CPP.il2cpp_field_get_offset(fieldPtr);
        if (offset <= 0)
        {
            errors?.Add($"{typeLabel}.{fieldName} invalid offset {offset}");
            return false;
        }
        return true;
    }

    public static bool TryGetBaseMethodInfo(
        Type interopType,
        string methodName,
        Type[] parameterTypes,
        out IntPtr methodInfoPtr,
        List<string> errors = null)
    {
        methodInfoPtr = IntPtr.Zero;
        string label = $"{interopType?.FullName ?? "?"}.{methodName}";

        try
        {
            MethodInfo mi = interopType?.GetMethod(
                methodName,
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static,
                null,
                parameterTypes ?? Type.EmptyTypes,
                null);
            FieldInfo field = mi != null
                ? Il2CppInteropUtils.GetIl2CppMethodInfoPointerFieldForGeneratedMethod(mi)
                : null;
            if (field == null)
            {
                errors?.Add($"{label} MethodInfoPtr field not found");
                return false;
            }

            methodInfoPtr = (IntPtr)field.GetValue(null);
            if (methodInfoPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} MethodInfoPtr is zero");
                return false;
            }

            return true;
        }
        catch (Exception ex)
        {
            errors?.Add($"{label} exception: {ex.Message}");
            return false;
        }
    }

    /// <summary>
    /// Resolves both `Il2CppMethodInfo*` and the direct native function pointer in `GameAssembly.dll`
    /// using official `Il2CppInteropUtils` metadata (zero mangled field names, zero Roslyn SPT0008 warnings).
    /// </summary>
    public static bool TryGetDirectMethod(
        Type interopType,
        string methodName,
        Type[] parameterTypes,
        out IntPtr methodInfoPtr,
        out IntPtr nativeFnPtr,
        List<string> errors = null)
    {
        nativeFnPtr = IntPtr.Zero;
        if (!TryGetBaseMethodInfo(interopType, methodName, parameterTypes, out methodInfoPtr, errors))
        {
            return false;
        }

        string label = $"{interopType?.FullName ?? "?"}.{methodName}";
        try
        {
            nativeFnPtr = IL2CPP.GetDirectCallPointer(methodInfoPtr);
            if (nativeFnPtr == IntPtr.Zero)
            {
                nativeFnPtr = *(IntPtr*)methodInfoPtr;
            }

            if (nativeFnPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} native methodPointer is zero");
                return false;
            }

            return true;
        }
        catch (Exception ex)
        {
            errors?.Add($"{label} exception: {ex.Message}");
            return false;
        }
    }

    public static bool TryGetUniqueDirectMethodByName(
        Type interopType,
        string methodName,
        out IntPtr methodInfoPtr,
        out IntPtr nativeFnPtr,
        List<string> errors = null)
    {
        methodInfoPtr = IntPtr.Zero;
        nativeFnPtr = IntPtr.Zero;
        string label = $"{interopType?.FullName ?? "?"}.{methodName}";

        try
        {
            MethodInfo[] candidates = interopType?.GetMethods(
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly);
            if (candidates == null)
            {
                errors?.Add($"{label} type or methods null");
                return false;
            }

            MethodInfo matched = null;
            FieldInfo matchedField = null;
            int matchCount = 0;
            for (int i = 0; i < candidates.Length; i++)
            {
                MethodInfo m = candidates[i];
                if (!string.Equals(m.Name, methodName, StringComparison.Ordinal))
                {
                    continue;
                }
                FieldInfo field = Il2CppInteropUtils.GetIl2CppMethodInfoPointerFieldForGeneratedMethod(m);
                if (field == null)
                {
                    continue;
                }
                matched = m;
                matchedField = field;
                matchCount++;
            }

            if (matchCount != 1 || matched == null || matchedField == null)
            {
                errors?.Add($"{label} expected 1 declared IL2CPP method, found {matchCount}");
                return false;
            }

            methodInfoPtr = (IntPtr)matchedField.GetValue(null);
            if (methodInfoPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} MethodInfoPtr is zero");
                return false;
            }

            nativeFnPtr = IL2CPP.GetDirectCallPointer(methodInfoPtr);
            if (nativeFnPtr == IntPtr.Zero)
            {
                nativeFnPtr = *(IntPtr*)methodInfoPtr;
            }
            if (nativeFnPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} native methodPointer is zero");
                return false;
            }

            return true;
        }
        catch (Exception ex)
        {
            errors?.Add($"{label} exception: {ex.Message}");
            return false;
        }
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern IntPtr GetModuleHandleW(string lpModuleName);

    private static bool _gameAssemblyRangeResolved;
    private static ulong _gameAssemblyBase;
    private static ulong _gameAssemblyEnd;

    private static readonly object _yieldedLock = new();
    private static readonly List<string> _yieldedSubHooks = new(16);
    private static readonly List<string> _yieldedSubHookDetails = new(16);
    private static readonly Dictionary<string, string> _detectedInteropMods = new(16, StringComparer.OrdinalIgnoreCase);

    private static readonly (string Guid, string Adaptation)[] KnownInteropMods =
    {
        ("com.fika.core", "Fika topology + DisableDeadPlayer/120m peer guard"),
        ("com.fika.headless", "Headless render/audio dormancy + CoverBurst/PhysSync"),
        ("atsuko.bloodandgore", "yield CorpseShadowOpt"),
        ("com.janky.hollywoodfx", "CorpseShadowOpt ragdoll rigidbody sleep wait"),
        ("me.sol.sain", "AI/combat sub-hook coexistence"),
        ("xyz.drakia.bigbrain", "custom AI brain layer scheduling intact"),
        ("com.janky.hollywoodcam", "VisualPass/IK sub-hook coexistence"),
        ("com.sledge.pause", "Simulation.Update/pause clock freeze"),
        ("com.chazut.orbit", "orbit/combat sub-hook coexistence"),
        ("com.cj.skillsextended", "skills/GC coexistence"),
        ("com.cj.useFromAnywhere", "hands/animation coexistence"),
        ("com.odt.telemetry", "TelemetryBus live metrics & mutators")
    };

    public static bool IsPluginLoaded(string guid)
    {
        if (string.IsNullOrEmpty(guid)) return false;
        try
        {
            var chainloader = IL2CPPChainloader.Instance;
            return chainloader?.Plugins != null && chainloader.Plugins.ContainsKey(guid);
        }
        catch
        {
            return false;
        }
    }

    private static void AddOwnersFromPatchList(IList<Patch> list, List<string> owners)
    {
        if (list == null) return;
        for (int i = 0; i < list.Count; i++)
        {
            string owner = list[i]?.owner;
            if (string.IsNullOrEmpty(owner) || string.Equals(owner, ModInfo.Guid, StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }
            if (!owners.Contains(owner))
            {
                owners.Add(owner);
            }
        }
    }

    private static string CollectExternalHarmonyOwners(MethodBase method)
    {
        if (method == null) return string.Empty;
        try
        {
            Patches info = Harmony.GetPatchInfo(method);
            if (info == null) return string.Empty;
            var owners = new List<string>(4);
            AddOwnersFromPatchList(info.Prefixes, owners);
            AddOwnersFromPatchList(info.Postfixes, owners);
            AddOwnersFromPatchList(info.Finalizers, owners);
            AddOwnersFromPatchList(info.Transpilers, owners);
            AddOwnersFromPatchList(info.ILManipulators, owners);
            if (owners.Count > 0)
            {
                return string.Join(", ", owners);
            }
            bool hasAny = (info.Prefixes != null && info.Prefixes.Count > 0)
                || (info.Postfixes != null && info.Postfixes.Count > 0)
                || (info.Finalizers != null && info.Finalizers.Count > 0)
                || (info.Transpilers != null && info.Transpilers.Count > 0)
                || (info.ILManipulators != null && info.ILManipulators.Count > 0);
            return hasAny ? "external Harmony patch" : string.Empty;
        }
        catch
        {
            return string.Empty;
        }
    }

    public static bool IsHarmonyPatched(MethodBase method)
        => IsHarmonyPatched(method, out _);

    public static bool IsHarmonyPatched(MethodBase method, out string externalOwners)
    {
        externalOwners = CollectExternalHarmonyOwners(method);
        return !string.IsNullOrEmpty(externalOwners);
    }

    public static bool IsHarmonyPatched(Type type, string methodName, Type[] parameterTypes = null)
        => IsHarmonyPatched(type, methodName, parameterTypes, out _);

    public static bool IsHarmonyPatched(Type type, string methodName, Type[] parameterTypes, out string externalOwners)
    {
        externalOwners = string.Empty;
        if (type == null || string.IsNullOrEmpty(methodName)) return false;
        try
        {
            const BindingFlags flags = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
            MethodInfo mi;
            if (parameterTypes != null)
            {
                mi = type.GetMethod(methodName, flags, null, parameterTypes, null);
                return IsHarmonyPatched(mi, out externalOwners);
            }

            MethodInfo[] all = type.GetMethods(flags | BindingFlags.DeclaredOnly);
            var combinedOwners = new List<string>(4);
            for (int i = 0; i < all.Length; i++)
            {
                if (string.Equals(all[i].Name, methodName, StringComparison.Ordinal) && IsHarmonyPatched(all[i], out string owners))
                {
                    if (!combinedOwners.Contains(owners)) combinedOwners.Add(owners);
                }
            }
            if (combinedOwners.Count > 0)
            {
                externalOwners = string.Join(", ", combinedOwners);
                return true;
            }
            return false;
        }
        catch
        {
            return false;
        }
    }

    public static bool IsAddressInGameAssembly(IntPtr addr)
    {
        if (addr == IntPtr.Zero) return false;
        EnsureGameAssemblyRange();
        if (_gameAssemblyBase == 0 || _gameAssemblyEnd <= _gameAssemblyBase)
        {
            return true;
        }
        ulong a = (ulong)addr;
        return a >= _gameAssemblyBase && a < _gameAssemblyEnd;
    }

    public static bool IsNativeEntryDetoured(IntPtr nativeFnPtr, out string detourReason)
    {
        detourReason = string.Empty;
        if (nativeFnPtr == IntPtr.Zero)
        {
            return false;
        }

        if (!IsAddressInGameAssembly(nativeFnPtr))
        {
            detourReason = "external MethodInfo redirect outside GameAssembly.dll";
            return true;
        }

        EnsureGameAssemblyRange();
        ulong a = (ulong)nativeFnPtr;
        if (_gameAssemblyEnd > _gameAssemblyBase && (a + 13u) > _gameAssemblyEnd)
        {
            return false;
        }

        try
        {
            byte* p = (byte*)nativeFnPtr;
            if (p[0] == 0xE9)
            {
                detourReason = "external native E9 prologue detour";
                return true;
            }
            if (p[0] == 0xFF && p[1] == 0x25)
            {
                detourReason = "external native FF25 indirect detour";
                return true;
            }
            if (p[0] == 0x48 && p[1] == 0xB8 && p[10] == 0xFF && p[11] == 0xE0)
            {
                detourReason = "external native mov-rax-jmp detour";
                return true;
            }
            if (p[0] == 0x49 && (p[1] == 0xBA || p[1] == 0xBB) && p[10] == 0x41 && p[11] == 0xFF && (p[12] == 0xE2 || p[12] == 0xE3))
            {
                detourReason = "external native mov-r10/r11-jmp detour";
                return true;
            }
        }
        catch { }

        return false;
    }

    public static bool TryResolvePrologueTarget(
        Type interopType,
        string methodName,
        Type[] parameterTypes,
        string hookLabel,
        out MethodBase resolvedMethod,
        out IntPtr methodInfoPtr,
        out IntPtr nativeFnPtr,
        out bool yielded,
        out string yieldReason,
        List<string> errors = null)
    {
        resolvedMethod = null;
        methodInfoPtr = IntPtr.Zero;
        nativeFnPtr = IntPtr.Zero;
        yielded = false;
        yieldReason = string.Empty;
        string label = $"{interopType?.FullName ?? "?"}.{methodName}";

        try
        {
            MethodInfo mi = interopType?.GetMethod(
                methodName,
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static,
                null,
                parameterTypes ?? Type.EmptyTypes,
                null);
            if (mi == null)
            {
                errors?.Add($"{label} MethodInfo not found");
                return false;
            }

            resolvedMethod = mi;
            if (IsHarmonyPatched(mi, out string owners))
            {
                yielded = true;
                yieldReason = owners;
                RecordYieldedSubHook(hookLabel ?? label, owners);
                return false;
            }

            FieldInfo field = Il2CppInteropUtils.GetIl2CppMethodInfoPointerFieldForGeneratedMethod(mi);
            if (field == null)
            {
                errors?.Add($"{label} MethodInfoPtr field not found");
                return false;
            }

            methodInfoPtr = (IntPtr)field.GetValue(null);
            if (methodInfoPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} MethodInfoPtr is zero");
                return false;
            }

            nativeFnPtr = IL2CPP.GetDirectCallPointer(methodInfoPtr);
            if (nativeFnPtr == IntPtr.Zero)
            {
                nativeFnPtr = *(IntPtr*)methodInfoPtr;
            }
            if (nativeFnPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} native methodPointer is zero");
                return false;
            }

            if (IsNativeEntryDetoured(nativeFnPtr, out string detourReason))
            {
                yielded = true;
                yieldReason = detourReason;
                RecordYieldedSubHook(hookLabel ?? label, detourReason);
                return false;
            }

            return true;
        }
        catch (Exception ex)
        {
            errors?.Add($"{label} exception: {ex.Message}");
            return false;
        }
    }

    public static bool TryResolveUniquePrologueTargetByName(
        Type interopType,
        string methodName,
        string hookLabel,
        out MethodBase resolvedMethod,
        out IntPtr methodInfoPtr,
        out IntPtr nativeFnPtr,
        out bool yielded,
        out string yieldReason,
        List<string> errors = null)
    {
        resolvedMethod = null;
        methodInfoPtr = IntPtr.Zero;
        nativeFnPtr = IntPtr.Zero;
        yielded = false;
        yieldReason = string.Empty;
        string label = $"{interopType?.FullName ?? "?"}.{methodName}";

        try
        {
            MethodInfo[] candidates = interopType?.GetMethods(
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly);
            if (candidates == null)
            {
                errors?.Add($"{label} type or methods null");
                return false;
            }

            MethodInfo matched = null;
            FieldInfo matchedField = null;
            int matchCount = 0;
            for (int i = 0; i < candidates.Length; i++)
            {
                MethodInfo m = candidates[i];
                if (!string.Equals(m.Name, methodName, StringComparison.Ordinal))
                {
                    continue;
                }
                FieldInfo field = Il2CppInteropUtils.GetIl2CppMethodInfoPointerFieldForGeneratedMethod(m);
                if (field == null)
                {
                    continue;
                }
                matched = m;
                matchedField = field;
                matchCount++;
            }

            if (matchCount != 1 || matched == null || matchedField == null)
            {
                errors?.Add($"{label} expected 1 declared IL2CPP method, found {matchCount}");
                return false;
            }

            resolvedMethod = matched;
            if (IsHarmonyPatched(matched, out string owners))
            {
                yielded = true;
                yieldReason = owners;
                RecordYieldedSubHook(hookLabel ?? label, owners);
                return false;
            }

            methodInfoPtr = (IntPtr)matchedField.GetValue(null);
            if (methodInfoPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} MethodInfoPtr is zero");
                return false;
            }

            nativeFnPtr = IL2CPP.GetDirectCallPointer(methodInfoPtr);
            if (nativeFnPtr == IntPtr.Zero)
            {
                nativeFnPtr = *(IntPtr*)methodInfoPtr;
            }
            if (nativeFnPtr == IntPtr.Zero)
            {
                errors?.Add($"{label} native methodPointer is zero");
                return false;
            }

            if (IsNativeEntryDetoured(nativeFnPtr, out string detourReason))
            {
                yielded = true;
                yieldReason = detourReason;
                RecordYieldedSubHook(hookLabel ?? label, detourReason);
                return false;
            }

            return true;
        }
        catch (Exception ex)
        {
            errors?.Add($"{label} exception: {ex.Message}");
            return false;
        }
    }

    public static bool TryResolveMidFunctionTarget(
        Type interopType,
        string methodName,
        Type[] parameterTypes,
        string hookLabel,
        out IntPtr methodInfoPtr,
        out IntPtr nativeFnPtr,
        out bool yielded,
        out string yieldReason,
        List<string> errors = null)
    {
        yielded = false;
        yieldReason = string.Empty;
        if (!TryGetDirectMethod(interopType, methodName, parameterTypes, out methodInfoPtr, out nativeFnPtr, errors))
        {
            return false;
        }

        if (!IsAddressInGameAssembly(nativeFnPtr))
        {
            const string reason = "external MethodInfo redirect outside GameAssembly.dll";
            yielded = true;
            yieldReason = reason;
            RecordYieldedSubHook(hookLabel ?? $"{interopType?.FullName ?? "?"}.{methodName}", reason);
            return false;
        }

        return true;
    }

    private static void EnsureGameAssemblyRange()
    {
        if (_gameAssemblyRangeResolved) return;
        _gameAssemblyRangeResolved = true;
        try
        {
            IntPtr hMod = GetModuleHandleW("GameAssembly.dll");
            if (hMod == IntPtr.Zero) return;
            byte* basePtr = (byte*)hMod;
            if (*(ushort*)basePtr != 0x5A4D) return;
            int eLfanew = *(int*)(basePtr + 0x3C);
            if (eLfanew <= 0 || eLfanew > 0x10000) return;
            byte* nt = basePtr + eLfanew;
            if (*(uint*)nt != 0x00004550u) return;
            if (*(ushort*)(nt + 0x18) != 0x020B) return;
            uint sizeOfImage = *(uint*)(nt + 0x50);
            if (sizeOfImage < 0x10000u) return;
            _gameAssemblyBase = (ulong)hMod;
            _gameAssemblyEnd = _gameAssemblyBase + sizeOfImage;
        }
        catch
        {
            _gameAssemblyBase = 0;
            _gameAssemblyEnd = 0;
        }
    }

    public static void RecordDetectedMod(string modId, string adaptation)
    {
        if (string.IsNullOrEmpty(modId)) return;
        string cleanId = modId.Trim();
        lock (_yieldedLock)
        {
            if (_detectedInteropMods.TryGetValue(cleanId, out string existing))
            {
                if (!string.IsNullOrEmpty(adaptation) && !existing.Contains(adaptation, StringComparison.Ordinal))
                {
                    _detectedInteropMods[cleanId] = string.IsNullOrEmpty(existing)
                        ? adaptation
                        : $"{existing}; {adaptation}";
                }
            }
            else
            {
                _detectedInteropMods[cleanId] = adaptation ?? string.Empty;
            }
        }
    }

    public static void ScanLoadedInteropMods()
    {
        try
        {
            var plugins = IL2CPPChainloader.Instance?.Plugins;
            if (plugins == null) return;
            for (int i = 0; i < KnownInteropMods.Length; i++)
            {
                if (plugins.ContainsKey(KnownInteropMods[i].Guid))
                {
                    RecordDetectedMod(KnownInteropMods[i].Guid, KnownInteropMods[i].Adaptation);
                }
            }
        }
        catch { }
    }

    public static string[] GetDetectedInteropMods()
    {
        ScanLoadedInteropMods();
        lock (_yieldedLock)
        {
            if (_detectedInteropMods.Count == 0) return Array.Empty<string>();
            var res = new string[_detectedInteropMods.Count];
            int idx = 0;
            foreach (var kv in _detectedInteropMods)
            {
                res[idx++] = string.IsNullOrEmpty(kv.Value) ? kv.Key : $"{kv.Key} ({kv.Value})";
            }
            Array.Sort(res, StringComparer.OrdinalIgnoreCase);
            return res;
        }
    }

    public static void RecordYieldedSubHook(string hookName, string reason = "external Harmony patch")
    {
        if (string.IsNullOrEmpty(hookName)) return;
        string cleanReason = string.IsNullOrEmpty(reason) ? "external Harmony patch" : reason;
        bool added = false;
        lock (_yieldedLock)
        {
            if (!_yieldedSubHooks.Contains(hookName))
            {
                _yieldedSubHooks.Add(hookName);
                _yieldedSubHookDetails.Add($"{hookName} -> {cleanReason}");
                added = true;
            }
            else if (cleanReason.StartsWith("late:", StringComparison.Ordinal))
            {
                int idx = _yieldedSubHooks.IndexOf(hookName);
                if (idx >= 0 && idx < _yieldedSubHookDetails.Count)
                {
                    _yieldedSubHookDetails[idx] = $"{hookName} -> {cleanReason}";
                }
            }
        }
        if (!cleanReason.StartsWith("external ", StringComparison.OrdinalIgnoreCase))
        {
            bool isLate = cleanReason.StartsWith("late:", StringComparison.Ordinal);
            string ownerSpan = isLate ? cleanReason.Substring(5) : cleanReason;
            string prefix = isLate ? "late-yield:" : "yield:";
            string[] parts = ownerSpan.Split(',');
            for (int i = 0; i < parts.Length; i++)
            {
                string owner = parts[i].Trim();
                if (!string.IsNullOrEmpty(owner) && !owner.StartsWith("external ", StringComparison.OrdinalIgnoreCase))
                {
                    RecordDetectedMod(owner, $"{prefix}{hookName}");
                }
            }
        }
        if (added)
        {
            Plugin.Log?.LogInfo($"[Interop] Yielding {hookName} to {cleanReason}.");
        }
    }

    public static string[] GetYieldedSubHooks()
    {
        lock (_yieldedLock)
        {
            return _yieldedSubHooks.Count == 0 ? Array.Empty<string>() : _yieldedSubHooks.ToArray();
        }
    }

    public static string[] GetYieldedSubHookDetails()
    {
        lock (_yieldedLock)
        {
            return _yieldedSubHookDetails.Count == 0 ? Array.Empty<string>() : _yieldedSubHookDetails.ToArray();
        }
    }

    public static void ClearYieldedSubHooks()
    {
        lock (_yieldedLock)
        {
            _yieldedSubHooks.Clear();
            _yieldedSubHookDetails.Clear();
            _detectedInteropMods.Clear();
        }
    }
}
