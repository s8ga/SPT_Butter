using System;
using System.Collections.Generic;
using System.Reflection;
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
}
