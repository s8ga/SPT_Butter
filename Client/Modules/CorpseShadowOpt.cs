using System;
using System.Collections.Generic;
using System.Reflection;
using Comfort.Common;
using EFT;
using EFT.AssetsManager;
using EFT.Interactive;
using EFT.InventoryLogic;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using SPTushonka.Reflection.Patching;
using UnityEngine;
using UnityEngine.Rendering;

namespace SPT_Butter.Modules;

/// <summary>
/// Disables dynamic shadow casting on settled corpse sub-meshes smaller than
/// <see cref="SmallPartMaxMeters"/> (e.g. triggers, loose rounds, small weapon attachments)
/// and on settled corpses beyond <see cref="MaxMeters"/>, while preserving corpse
/// visibility and restoring original shadow modes whenever looted, killed, or pooled.
/// </summary>
internal static unsafe class CorpseShadowOpt
{
    private const float HysteresisMeters = 1.5f;

    private struct RendererState
    {
        public Renderer Renderer;
        public IntPtr Ptr;
        public ShadowCastingMode OrigMode;
        public bool IsTiny;
        public bool IsOff;
    }

    private sealed class CorpseEntry
    {
        public Corpse Corpse;
        public IntPtr CorpsePtr;
        public Transform Anchor;
        public IntPtr AnchorPtr;
        public Vector3 Pos;
        public int Bucket;
        public bool HasPlatform;
        public bool FarShadowsOff;
        public bool PendingRebuild;
        public List<RendererState> Renderers;
    }

    private struct PendingCorpse
    {
        public Player Player;
        public IntPtr PlayerPtr;
        public Corpse Corpse;
        public IntPtr CorpsePtr;
        public float DiedAtTime;
    }

    private static readonly Dictionary<IntPtr, CorpseEntry> TrackedCorpses = new(64);
    private static readonly List<CorpseEntry> CorpseList = new(64);
    private static readonly Dictionary<IntPtr, (Renderer Renderer, ShadowCastingMode OrigMode)> ModifiedRenderers = new(512);
    private static readonly List<PendingCorpse> PendingCorpses = new(64);
    private static readonly HashSet<IntPtr> PendingCorpsePtrs = new(64);
    private static readonly Dictionary<IntPtr, Player> DisabledDeadPlayers = new(64);

    private static PlayerOnDeadPatch _playerOnDeadPatch;
    private static CorpseTryCreateRagdollPatch _createRagdollPatch;
    private static CorpseRemoveLootPatch _removeLootPatch;
    private static CorpseKillPatch _killPatch;
    private static PoolReturnSafetyPatch _poolReturnPatch;
    private static PlayerPoolGetPatch _playerPoolGetPatch;

    private static int _cachedPtrOff = Il2CppLookup.FallbackCachedPtrOffset;
    private static volatile bool _enabled = true;
    private static bool _isHealthy;
    private static bool _yieldedToDbbag;
    private static bool _hollywoodFxPresent;
    private static string _healthDetail = "uninitialized";
    private static float _maxMeters = 20.0f;
    private static float _smallPartMaxM = 0.15f;
    private static int _nextBucket;
    private static int _lootScanCursor;

    public static IPerfOptModule Module { get; } = new ModuleAdapter();

    public static bool Enabled
    {
        get => !_yieldedToDbbag && _enabled;
        set
        {
            if (_yieldedToDbbag)
            {
                _enabled = false;
                return;
            }
            if (_enabled == value) return;
            _enabled = value;
            if (!value)
            {
                RestoreAllTrackedShadows();
            }
            else if (PerfOptFrameDriver.IsInRaid)
            {
                ReevaluateAllCorpses(PerfOptFrameDriver.HasCamera, PerfOptFrameDriver.CameraPosition, PerfOptFrameDriver.CurrentFrame, true);
            }
        }
    }

    public static float MaxMeters
    {
        get => _maxMeters;
        set
        {
            float c = Math.Clamp(value, 5.0f, 150.0f);
            if (MathF.Abs(_maxMeters - c) < 1e-3f) return;
            _maxMeters = c;
            if (_enabled && PerfOptFrameDriver.IsInRaid)
            {
                ReevaluateAllCorpses(PerfOptFrameDriver.HasCamera, PerfOptFrameDriver.CameraPosition, PerfOptFrameDriver.CurrentFrame, false);
            }
        }
    }

    public static float SmallPartMaxMeters
    {
        get => _smallPartMaxM;
        set
        {
            float c = Math.Clamp(value, 0.0f, 0.50f);
            if (MathF.Abs(_smallPartMaxM - c) < 1e-4f) return;
            _smallPartMaxM = c;
            if (PerfOptFrameDriver.IsInRaid)
            {
                for (int i = 0; i < CorpseList.Count; i++)
                {
                    CorpseList[i].PendingRebuild = true;
                }
                if (_enabled)
                {
                    ReevaluateAllCorpses(PerfOptFrameDriver.HasCamera, PerfOptFrameDriver.CameraPosition, PerfOptFrameDriver.CurrentFrame, true);
                }
            }
        }
    }

    public static void Initialize(bool initialEnabled, float maxMeters = 20.0f, float smallPartMaxMeters = 0.15f)
    {
        _cachedPtrOff = Il2CppLookup.UnityObjectCachedPtrOffset;
        _maxMeters = Math.Clamp(maxMeters, 5.0f, 150.0f);
        _smallPartMaxM = Math.Clamp(smallPartMaxMeters, 0.0f, 0.50f);
        _yieldedToDbbag = false;
        _hollywoodFxPresent = Il2CppLookup.IsPluginLoaded("com.janky.hollywoodfx");

        if (Il2CppLookup.IsPluginLoaded("atsuko.bloodandgore"))
        {
            _yieldedToDbbag = true;
            _isHealthy = true;
            _enabled = false;
            _healthDetail = "yielded (atsuko.bloodandgore)";
            Il2CppLookup.RecordYieldedSubHook("CorpseShadowOpt", "atsuko.bloodandgore");
            return;
        }

        bool ok = PatchHelper.TryEnable(ref _playerOnDeadPatch, "corpse_shadow_opt", out string err1);
        ok &= PatchHelper.TryEnable(ref _createRagdollPatch, "corpse_shadow_opt", out string err2);
        ok &= PatchHelper.TryEnable(ref _removeLootPatch, "corpse_shadow_opt", out string err3);
        ok &= PatchHelper.TryEnable(ref _killPatch, "corpse_shadow_opt", out string err4);
        ok &= PatchHelper.TryEnable(ref _poolReturnPatch, "corpse_shadow_opt", out string err5);
        ok &= PatchHelper.TryEnable(ref _playerPoolGetPatch, "corpse_shadow_opt", out string err6);

        _isHealthy = ok;
        _healthDetail = ok
            ? "ok"
            : string.Join("; ", new[] { err1, err2, err3, err4, err5, err6 });
        _enabled = initialEnabled && ok;

        if (!ok)
        {
            Plugin.Log?.LogWarning($"[UpgradeCheck] [corpse_shadow_opt] Incomplete install ({_healthDetail}).");
        }
    }

    internal static void RefreshPostChainloaderInterop()
    {
        _hollywoodFxPresent = Il2CppLookup.IsPluginLoaded("com.janky.hollywoodfx");
        if (!_yieldedToDbbag && Il2CppLookup.IsPluginLoaded("atsuko.bloodandgore"))
        {
            _enabled = false;
            RestoreAllTrackedShadows();
            PatchHelper.SafeDisable(ref _playerPoolGetPatch);
            PatchHelper.SafeDisable(ref _poolReturnPatch);
            PatchHelper.SafeDisable(ref _killPatch);
            PatchHelper.SafeDisable(ref _removeLootPatch);
            PatchHelper.SafeDisable(ref _createRagdollPatch);
            PatchHelper.SafeDisable(ref _playerOnDeadPatch);
            _yieldedToDbbag = true;
            _isHealthy = true;
            _healthDetail = "yielded (atsuko.bloodandgore)";
            Il2CppLookup.RecordYieldedSubHook("CorpseShadowOpt", "atsuko.bloodandgore");
        }
    }

    public static void OnRaidExit()
    {
        RestoreAllTrackedShadows();
        TrackedCorpses.Clear();
        CorpseList.Clear();
        ModifiedRenderers.Clear();
        PendingCorpses.Clear();
        PendingCorpsePtrs.Clear();
        DisabledDeadPlayers.Clear();
        _nextBucket = 0;
        _lootScanCursor = 0;
    }

    public static void Shutdown()
    {
        _enabled = false;
        OnRaidExit();
        PatchHelper.SafeDisable(ref _playerPoolGetPatch);
        PatchHelper.SafeDisable(ref _poolReturnPatch);
        PatchHelper.SafeDisable(ref _killPatch);
        PatchHelper.SafeDisable(ref _removeLootPatch);
        PatchHelper.SafeDisable(ref _createRagdollPatch);
        PatchHelper.SafeDisable(ref _playerOnDeadPatch);
    }

    private static bool IsUnityObjAlive(IntPtr ptr)
        => ptr != IntPtr.Zero && *(IntPtr*)((byte*)ptr + _cachedPtrOff) != IntPtr.Zero;

    private static void SetRendererShadowOff(ref RendererState rs, bool off)
    {
        if (!IsUnityObjAlive(rs.Ptr))
        {
            ModifiedRenderers.Remove(rs.Ptr);
            rs.IsOff = false;
            return;
        }
        if (off)
        {
            if (!rs.IsOff)
            {
                rs.Renderer.shadowCastingMode = ShadowCastingMode.Off;
                rs.IsOff = true;
                ModifiedRenderers[rs.Ptr] = (rs.Renderer, rs.OrigMode);
            }
        }
        else if (rs.IsOff)
        {
            rs.Renderer.shadowCastingMode = rs.OrigMode;
            rs.IsOff = false;
            ModifiedRenderers.Remove(rs.Ptr);
        }
    }

    private static void RestoreEntryShadows(CorpseEntry entry)
    {
        if (entry?.Renderers == null) return;
        for (int i = 0; i < entry.Renderers.Count; i++)
        {
            RendererState rs = entry.Renderers[i];
            if (rs.IsOff)
            {
                SetRendererShadowOff(ref rs, false);
                entry.Renderers[i] = rs;
            }
        }
        entry.FarShadowsOff = false;
    }

    private static void RestoreAllTrackedShadows()
    {
        for (int i = 0; i < CorpseList.Count; i++)
        {
            RestoreEntryShadows(CorpseList[i]);
        }
        if (ModifiedRenderers.Count > 0)
        {
            foreach (var kv in ModifiedRenderers)
            {
                try
                {
                    if (IsUnityObjAlive(kv.Key) && kv.Value.Renderer != null)
                    {
                        kv.Value.Renderer.shadowCastingMode = kv.Value.OrigMode;
                    }
                }
                catch { }
            }
            ModifiedRenderers.Clear();
        }
        if (DisabledDeadPlayers.Count > 0)
        {
            foreach (var kv in DisabledDeadPlayers)
            {
                try
                {
                    if (IsUnityObjAlive(kv.Key) && kv.Value != null && !kv.Value.enabled)
                    {
                        kv.Value.enabled = true;
                    }
                }
                catch { }
            }
            DisabledDeadPlayers.Clear();
        }
    }

    private static bool IsCorpseSettled(Corpse corpse, float ageSec)
    {
        if (!corpse.HasRagdoll) return true;
        CorpseRagdoll rag = corpse.Ragdoll;
        if (rag == null) return true;

        if (_hollywoodFxPresent)
        {
            if (ageSec >= 16.0f) return true;
            if (rag._isPhysicsDone) return true;
            return AreRagdollRigidbodiesSleeping(rag);
        }

        if (ageSec >= 4.5f) return true;
        return rag._isPhysicsDone;
    }

    private static bool AreRagdollRigidbodiesSleeping(CorpseRagdoll rag)
    {
        try
        {
            var spawners = rag._rigidbodySpawners;
            if (spawners != null)
            {
                for (int i = 0; i < spawners.Length; i++)
                {
                    var sp = spawners[i];
                    if (sp == null || !IsUnityObjAlive(sp.Pointer)) continue;
                    Rigidbody rb = sp.Rigidbody;
                    if (rb != null && IsUnityObjAlive(rb.Pointer) && !rb.isKinematic && !rb.IsSleeping())
                    {
                        return false;
                    }
                }
            }

            Rigidbody wrb = rag._weaponRigidbody;
            if (wrb != null && IsUnityObjAlive(wrb.Pointer) && !wrb.isKinematic && !wrb.IsSleeping())
            {
                return false;
            }
        }
        catch { }
        return true;
    }

    private static void DisableDeadPlayer(Player player)
    {
        if (PerfOptFrameDriver.IsFikaLoaded || PerfOptFrameDriver.IsHeadless) return;
        if (player == null || !IsUnityObjAlive(player.Pointer)) return;
        try
        {
            if (player.IsYourPlayer || !player.IsAI) return;
            var hc = player.HealthController;
            if (hc != null && hc.IsAlive) return;
            if (player.enabled)
            {
                player.enabled = false;
            }
            DisabledDeadPlayers[player.Pointer] = player;
        }
        catch { }
    }

    private static void EnqueuePending(Player player, Corpse corpse)
    {
        if (!_enabled || !PerfOptFrameDriver.IsInRaid || PerfOptFrameDriver.IsHeadless) return;
        IntPtr pPtr = (player != null && IsUnityObjAlive(player.Pointer)) ? player.Pointer : IntPtr.Zero;
        IntPtr cPtr = (corpse != null && IsUnityObjAlive(corpse.Pointer)) ? corpse.Pointer : IntPtr.Zero;
        if (pPtr == IntPtr.Zero && cPtr == IntPtr.Zero) return;

        if (cPtr != IntPtr.Zero && TrackedCorpses.ContainsKey(cPtr)
            && (pPtr == IntPtr.Zero || DisabledDeadPlayers.ContainsKey(pPtr)))
        {
            return;
        }
        if (cPtr != IntPtr.Zero && !PendingCorpsePtrs.Add(cPtr))
        {
            return;
        }
        if (cPtr == IntPtr.Zero)
        {
            for (int i = 0; i < PendingCorpses.Count; i++)
            {
                if (PendingCorpses[i].PlayerPtr == pPtr) return;
            }
        }

        PendingCorpses.Add(new PendingCorpse
        {
            Player = player,
            PlayerPtr = pPtr,
            Corpse = corpse,
            CorpsePtr = cPtr,
            DiedAtTime = Time.time
        });
    }

    private static void DiscoverCorpsesFromLootList()
    {
        if (!_enabled || !PerfOptFrameDriver.IsInRaid) return;
        GameWorld gw = Singleton<GameWorld>.Instantiated ? Singleton<GameWorld>.Instance : null;
        var lootList = gw?.LootList;
        if (lootList == null) return;
        int total = lootList.Count;
        if (total <= 0) return;

        if ((uint)_lootScanCursor >= (uint)total) _lootScanCursor = 0;
        int limit = Math.Min(64, total);
        for (int s = 0; s < limit; s++)
        {
            int idx = _lootScanCursor++;
            if (_lootScanCursor >= total) _lootScanCursor = 0;

            IKillable item;
            try { item = lootList[idx]; }
            catch { continue; }
            if (item == null) continue;

            Corpse c = item.TryCast<Corpse>();
            if (c == null || !IsUnityObjAlive(c.Pointer)) continue;
            IntPtr cPtr = c.Pointer;
            if (PendingCorpsePtrs.Contains(cPtr)) continue;

            bool tracked = TrackedCorpses.ContainsKey(cPtr);
            Player p = null;
            try { p = c.GetComponent<Player>(); } catch { }
            IntPtr pPtr = (p != null && IsUnityObjAlive(p.Pointer)) ? p.Pointer : IntPtr.Zero;
            if (tracked && (pPtr == IntPtr.Zero || DisabledDeadPlayers.ContainsKey(pPtr))) continue;

            if (IsCorpseSettled(c, 10.0f))
            {
                if (pPtr != IntPtr.Zero) DisableDeadPlayer(p);
                if (!tracked) RegisterSettledCorpse(c);
            }
            else
            {
                EnqueuePending(p, c);
            }
        }
    }

    private static void ProcessPendingCorpses()
    {
        if (!_enabled || !PerfOptFrameDriver.IsInRaid || PendingCorpses.Count == 0) return;
        float now = Time.time;
        int i = 0;
        while (i < PendingCorpses.Count)
        {
            PendingCorpse pc = PendingCorpses[i];
            float ageSec = now - pc.DiedAtTime;
            bool corpseAlive = pc.CorpsePtr != IntPtr.Zero && IsUnityObjAlive(pc.CorpsePtr);
            if (!corpseAlive)
            {
                if (ageSec >= 1.0f)
                {
                    if (pc.PlayerPtr != IntPtr.Zero) DisableDeadPlayer(pc.Player);
                    if (pc.CorpsePtr != IntPtr.Zero) PendingCorpsePtrs.Remove(pc.CorpsePtr);
                    int last = PendingCorpses.Count - 1;
                    if (i < last) PendingCorpses[i] = PendingCorpses[last];
                    PendingCorpses.RemoveAt(last);
                    continue;
                }
                i++;
                continue;
            }

            if (IsCorpseSettled(pc.Corpse, ageSec) && (pc.PlayerPtr == IntPtr.Zero || ageSec >= 0.85f))
            {
                if (pc.PlayerPtr != IntPtr.Zero) DisableDeadPlayer(pc.Player);
                RegisterSettledCorpse(pc.Corpse);
                PendingCorpsePtrs.Remove(pc.CorpsePtr);
                int last = PendingCorpses.Count - 1;
                if (i < last) PendingCorpses[i] = PendingCorpses[last];
                PendingCorpses.RemoveAt(last);
                continue;
            }
            i++;
        }
    }

    private static void BuildEntryRenderers(CorpseEntry entry)
    {
        entry.PendingRebuild = false;
        RestoreEntryShadows(entry);
        if (entry.Renderers == null)
        {
            entry.Renderers = new List<RendererState>(32);
        }
        else
        {
            entry.Renderers.Clear();
        }

        if (!IsUnityObjAlive(entry.CorpsePtr)) return;

        try
        {
            var renderers = entry.Corpse.GetComponentsInChildren<Renderer>(true);
            if (renderers == null) return;
            float smallMax = _smallPartMaxM;
            for (int i = 0; i < renderers.Length; i++)
            {
                Renderer r = renderers[i];
                if (r == null || !IsUnityObjAlive(r.Pointer)) continue;
                if (r.TryCast<ParticleSystemRenderer>() != null) continue;

                ShadowCastingMode mode = r.shadowCastingMode;
                if (mode != ShadowCastingMode.On && mode != ShadowCastingMode.TwoSided) continue;

                Bounds b = r.bounds;
                Vector3 sz = b.size;
                float maxDim = MathF.Max(sz.x, MathF.Max(sz.y, sz.z));
                bool isTiny = smallMax > 0.0f && maxDim > 1e-4f && maxDim < smallMax;

                entry.Renderers.Add(new RendererState
                {
                    Renderer = r,
                    Ptr = r.Pointer,
                    OrigMode = mode,
                    IsTiny = isTiny,
                    IsOff = false
                });
            }
        }
        catch { }
    }

    private static void RegisterSettledCorpse(Corpse corpse)
    {
        if (!_enabled || !PerfOptFrameDriver.IsInRaid || corpse == null || !IsUnityObjAlive(corpse.Pointer))
        {
            return;
        }

        IntPtr cPtr = corpse.Pointer;
        if (TrackedCorpses.TryGetValue(cPtr, out CorpseEntry existing))
        {
            existing.PendingRebuild = true;
            EvaluateCorpse(existing, PerfOptFrameDriver.HasCamera, PerfOptFrameDriver.CameraPosition, true);
            return;
        }

        Transform anchor = corpse._pelvis != null ? corpse._pelvis : corpse.transform;
        if (anchor == null || !IsUnityObjAlive(anchor.Pointer)) return;

        var entry = new CorpseEntry
        {
            Corpse = corpse,
            CorpsePtr = cPtr,
            Anchor = anchor,
            AnchorPtr = anchor.Pointer,
            Pos = anchor.position,
            Bucket = _nextBucket++,
            HasPlatform = corpse.Platform != null,
            FarShadowsOff = false,
            PendingRebuild = true
        };
        TrackedCorpses[cPtr] = entry;
        CorpseList.Add(entry);
        EvaluateCorpse(entry, PerfOptFrameDriver.HasCamera, PerfOptFrameDriver.CameraPosition, true);
    }

    private static void EvaluateCorpse(CorpseEntry entry, bool hasCam, Vector3 camPos, bool forceEval)
    {
        if (entry == null || !IsUnityObjAlive(entry.CorpsePtr)) return;
        if (entry.PendingRebuild)
        {
            BuildEntryRenderers(entry);
        }

        if (entry.Renderers == null || entry.Renderers.Count == 0) return;

        bool wantFarOff = false;
        if (hasCam)
        {
            Vector3 dx = entry.Pos - camPos;
            float distSq = dx.sqrMagnitude;
            float offDist = _maxMeters;
            float onDist = MathF.Max(2.0f, _maxMeters - HysteresisMeters);
            wantFarOff = entry.FarShadowsOff ? (distSq >= onDist * onDist) : (distSq > offDist * offDist);
        }

        if (!forceEval && wantFarOff == entry.FarShadowsOff) return;
        entry.FarShadowsOff = wantFarOff;

        for (int i = 0; i < entry.Renderers.Count; i++)
        {
            RendererState rs = entry.Renderers[i];
            bool off = rs.IsTiny || wantFarOff;
            if (off != rs.IsOff)
            {
                SetRendererShadowOff(ref rs, off);
                entry.Renderers[i] = rs;
            }
        }
    }

    private static void ReevaluateAllCorpses(bool hasCam, Vector3 camPos, int frame, bool forceEval)
    {
        int i = 0;
        while (i < CorpseList.Count)
        {
            CorpseEntry entry = CorpseList[i];
            if (entry == null || !IsUnityObjAlive(entry.CorpsePtr))
            {
                RemoveEntryAt(i);
                continue;
            }

            if (entry.HasPlatform || ((frame >> 3) & 7) == (entry.Bucket & 7))
            {
                if (IsUnityObjAlive(entry.AnchorPtr))
                {
                    entry.Pos = entry.Anchor.position;
                }
            }

            EvaluateCorpse(entry, hasCam, camPos, forceEval || entry.PendingRebuild);
            i++;
        }
    }

    private static void RemoveEntryAt(int index)
    {
        CorpseEntry entry = CorpseList[index];
        if (entry != null)
        {
            RestoreEntryShadows(entry);
            TrackedCorpses.Remove(entry.CorpsePtr);
        }
        int last = CorpseList.Count - 1;
        if (index < last)
        {
            CorpseList[index] = CorpseList[last];
        }
        CorpseList.RemoveAt(last);
    }

    private static void UnregisterCorpse(IntPtr corpsePtr)
    {
        if (corpsePtr == IntPtr.Zero || !TrackedCorpses.TryGetValue(corpsePtr, out CorpseEntry entry))
        {
            return;
        }
        RestoreEntryShadows(entry);
        TrackedCorpses.Remove(corpsePtr);
        CorpseList.Remove(entry);
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "corpse_shadow_opt";
        public bool Enabled { get => CorpseShadowOpt.Enabled; set => CorpseShadowOpt.Enabled = value; }
        public bool IsHealthy => _isHealthy;
        public string HealthDetail => _healthDetail;

        public void OnRaidUpdate(int frame)
        {
            if (!_enabled || !_isHealthy || PerfOptFrameDriver.IsHeadless) return;
            if ((frame & 31) == 0)
            {
                DiscoverCorpsesFromLootList();
            }
            if ((frame & 7) != 0)
            {
                return;
            }
            ProcessPendingCorpses();
            if (CorpseList.Count > 0)
            {
                ReevaluateAllCorpses(PerfOptFrameDriver.HasCamera, PerfOptFrameDriver.CameraPosition, frame, false);
            }
        }

        public void OnRaidExit() => CorpseShadowOpt.OnRaidExit();
        public void Shutdown() => CorpseShadowOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:CorpseShadowOpt.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindFloat("perfopt:CorpseShadowOpt.MaxMeters", () => MaxMeters, v => MaxMeters = v);
            mutators.BindFloat("perfopt:CorpseShadowOpt.SmallPartMaxMeters", () => SmallPartMaxMeters, v => SmallPartMaxMeters = v);
        }

        public object CaptureSnapshot()
        {
            int farCulled = 0;
            int tinyOff = 0;
            for (int i = 0; i < CorpseList.Count; i++)
            {
                CorpseEntry e = CorpseList[i];
                if (e.FarShadowsOff) farCulled++;
                if (e.Renderers != null)
                {
                    for (int j = 0; j < e.Renderers.Count; j++)
                    {
                        if (e.Renderers[j].IsTiny && e.Renderers[j].IsOff) tinyOff++;
                    }
                }
            }
            return new
            {
                enabled = Enabled,
                healthy = IsHealthy,
                tracked_corpses = CorpseList.Count,
                far_culled_corpses = farCulled,
                tiny_parts_suppressed = tinyOff,
                active_suppressed_renderers = ModifiedRenderers.Count,
                pending_corpses = PendingCorpses.Count,
                disabled_dead_players = DisabledDeadPlayers.Count,
                max_meters = Math.Round(_maxMeters, 1),
                small_part_max_m = Math.Round(_smallPartMaxM, 3)
            };
        }
    }

    private sealed class PlayerOnDeadPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(Player).GetMethod(
                nameof(Player.OnDead),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[] { typeof(EDamageType) },
                null);

        [PatchPostfix]
        private static void Postfix(Player __instance)
        {
            if (!_enabled || PerfOptFrameDriver.IsHeadless || __instance == null) return;
            try
            {
                if (__instance.IsYourPlayer) return;
                EnqueuePending(__instance, __instance.Corpse);
            }
            catch { }
        }
    }

    private sealed class CorpseTryCreateRagdollPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(Corpse).GetMethod(
                nameof(Corpse.TryToCreateRagdoll),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[] { typeof(bool) },
                null);

        [PatchPostfix]
        private static void Postfix(Corpse __instance)
        {
            if (!_enabled || PerfOptFrameDriver.IsHeadless || __instance == null) return;
            try
            {
                if (!__instance.HasRagdoll)
                {
                    RegisterSettledCorpse(__instance);
                }
            }
            catch { }
        }
    }

    private sealed class CorpseRemoveLootPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(Corpse).GetMethod(
                nameof(Corpse.RemoveLootItem),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                new[] { typeof(RemoveItemEventArgs) },
                null);

        [PatchPrefix]
        private static void Prefix(Corpse __instance)
        {
            if (__instance == null || __instance.Pointer == IntPtr.Zero) return;
            if (TrackedCorpses.TryGetValue(__instance.Pointer, out CorpseEntry entry))
            {
                RestoreEntryShadows(entry);
                entry.PendingRebuild = true;
            }
        }
    }

    private sealed class CorpseKillPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(Corpse).GetMethod(
                nameof(Corpse.Kill),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                Type.EmptyTypes,
                null);

        [PatchPrefix]
        private static void Prefix(Corpse __instance)
        {
            if (__instance == null || __instance.Pointer == IntPtr.Zero) return;
            UnregisterCorpse(__instance.Pointer);
        }
    }

    private sealed class PoolReturnSafetyPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(AssetPoolObject).GetMethod(
                nameof(AssetPoolObject.ReturnToPool),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                Type.EmptyTypes,
                null);

        [PatchPrefix]
        private static void Prefix(AssetPoolObject __instance)
        {
            if (__instance == null || !IsUnityObjAlive(__instance.Pointer))
            {
                return;
            }
            if (DisabledDeadPlayers.Count > 0)
            {
                try
                {
                    Player p = __instance.GetComponent<Player>();
                    if (p != null && DisabledDeadPlayers.Remove(p.Pointer) && IsUnityObjAlive(p.Pointer) && !p.enabled)
                    {
                        p.enabled = true;
                    }
                }
                catch { }
            }
            if (ModifiedRenderers.Count == 0)
            {
                return;
            }
            try
            {
                var renderers = __instance.Renderers;
                if (renderers == null) return;
                for (int i = 0; i < renderers.Count; i++)
                {
                    Renderer r = renderers[i];
                    if (r == null) continue;
                    IntPtr ptr = r.Pointer;
                    if (ModifiedRenderers.TryGetValue(ptr, out var saved))
                    {
                        if (IsUnityObjAlive(ptr))
                        {
                            r.shadowCastingMode = saved.OrigMode;
                        }
                        ModifiedRenderers.Remove(ptr);
                    }
                }
            }
            catch { }
        }
    }

    private sealed class PlayerPoolGetPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(PlayerPoolObject).GetMethod(
                nameof(PlayerPoolObject.OnGetFromPool),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                Type.EmptyTypes,
                null);

        [PatchPostfix]
        private static void Postfix(PlayerPoolObject __instance)
        {
            if (__instance == null || !IsUnityObjAlive(__instance.Pointer)) return;
            try
            {
                Player p = __instance.GetComponent<Player>();
                if (p != null && IsUnityObjAlive(p.Pointer))
                {
                    DisabledDeadPlayers.Remove(p.Pointer);
                    if (!p.enabled)
                    {
                        p.enabled = true;
                    }
                }
            }
            catch { }
        }
    }
}
