using System;
using System.Collections.Generic;

namespace SPT_Butter.Core;

/// <summary>
/// Declarative O(1) dictionary-backed registry for `perfopt:*` TelemetryBus mutators,
/// eliminating triple-duplicated if/else chains across get, set, and restore callbacks.
/// </summary>
internal sealed class PerfOptMutatorTable
{
    private readonly struct Entry
    {
        public readonly Func<object> Getter;
        public readonly Action<object> Setter;

        public Entry(Func<object> getter, Action<object> setter)
        {
            Getter = getter;
            Setter = setter;
        }
    }

    private readonly Dictionary<string, Entry> _entries = new(24, StringComparer.OrdinalIgnoreCase);

    public void BindBool(string key, Func<bool> getter, Action<bool> setter)
    {
        _entries[key] = new Entry(
            () => getter(),
            val => setter(Convert.ToBoolean(val)));
    }

    public void BindInt(string key, Func<int> getter, Action<int> setter)
    {
        _entries[key] = new Entry(
            () => getter(),
            val => setter(Convert.ToInt32(val)));
    }

    public void BindFloat(string key, Func<float> getter, Action<float> setter)
    {
        _entries[key] = new Entry(
            () => getter(),
            val => setter(Convert.ToSingle(val)));
    }

    public void BindString(string key, Func<string> getter, Action<string> setter)
    {
        _entries[key] = new Entry(
            () => getter(),
            val => setter(Convert.ToString(val) ?? string.Empty));
    }

    public object Get(string target)
    {
        if (_entries.TryGetValue(target, out Entry entry))
        {
            return entry.Getter();
        }
        throw new ArgumentException($"Unsupported PerfOpt mutator '{target}'.");
    }

    public void Set(string target, object value)
    {
        if (_entries.TryGetValue(target, out Entry entry))
        {
            entry.Setter(value);
            return;
        }
        throw new ArgumentException($"Unsupported PerfOpt mutator '{target}'.");
    }

    public void Restore(string target, object saved)
    {
        if (_entries.TryGetValue(target, out Entry entry))
        {
            entry.Setter(saved);
        }
    }
}
