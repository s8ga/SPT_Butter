using System;
using System.Collections.Generic;
using System.Reflection;
using System.Threading;
using AnimationSystem;
using Comfort.Common;
using EFT;
using FastAnimatorSystem;
using SPT_Butter.Core;
using SPT_Butter.Interop;
using SPTushonka.Reflection.Patching;
using UnityEngine;
using UnityEngine.Playables;

namespace SPT_Butter.Modules;

internal static unsafe partial class BotAnimCullOpt
{
    private sealed class BotTrackedState
    {
        public BotOwner Bot;
        public Player Player;
        public GameObject PlayerGameObject;
        public IntPtr PlayerGameObjectPtr;
        public IntPtr BotPtr;
        public IntPtr PlayerPtr;
        public Transform PlayerTransform;
        public IntPtr PlayerTransformPtr;
        public IAnimator BodyAnimator;
        public PlayableAnimator PlayableAnim;
        public PlayableAnimator ArmsPlayableAnim;
        public IPlayableAnimatorCuller PlayableCuller;
        public Animator RealUnityAnimator;
        public Animator RealArmsUnityAnimator;
        public bool HasSecondaryArmsSlot;
        public AnimatorCullingMode OriginalUnityCullMode;
        public bool HasOriginalUnityCullMode;
        public bool PlayableStrided;
        public float LastPlayableEvalTime;
        public int Bucket;
        public SkinnedMeshRenderer[] BodyRenderers;
        public MagazineInHandsVisualController[] MagVisuals;
        public bool MagVisualsDisabled;
        public Player.EAnimatorMask OriginalMask;
        public AnimatorCullingMode OriginalCullMode;
        public bool HasOriginalCullMode;
        public byte CurrentTier;
        public int LastSeenFrame;
        public int NextRendererRefreshFrame;
        public int NextMagRefreshFrame;
        public int OccludedScanStreak;
        public bool WallOccluded;
        public int LastLosFrame;
        public bool LastVisible;
        public float LastDistSq;
    }

    private static void SyncBotsFromSet(Il2CppSystem.Collections.Generic.HashSet<BotOwner> botSet, int frame)
    {
        foreach (BotOwner bot in botSet)
        {
            if (bot == null || bot.IsDead) continue;

            Player player = bot.GetPlayer;
            if (player == null) continue;
            try
            {
                if (player.IsYourPlayer || !player.IsAI) continue;
                GameObject go = player.gameObject;
                if (go == null || !go.activeInHierarchy) continue;
                var health = player.HealthController;
                if (health == null || !health.IsAlive) continue;
            }
            catch { continue; }

            IntPtr ptr = player.Pointer;
            if (!TrackedBots.TryGetValue(ptr, out var st))
            {
                st = CreateTrackedState(bot, player, ptr, frame);
                TrackedBots[ptr] = st;
                ActiveBotList.Add(st);
            }
            else
            {
                st.Bot = bot;
                st.BotPtr = bot.Pointer;
                st.LastSeenFrame = frame;
            }
        }

        PruneUnseenBots(frame);
    }

    private static void PruneUnseenBots(int currentFrame)
    {
        StaleKeysScratch.Clear();
        foreach (var kv in TrackedBots)
        {
            if (kv.Value.LastSeenFrame != currentFrame)
            {
                StaleKeysScratch.Add(kv.Key);
            }
        }

        for (int i = 0; i < StaleKeysScratch.Count; i++)
        {
            IntPtr key = StaleKeysScratch[i];
            if (TrackedBots.TryGetValue(key, out var st))
            {
                RestoreState(key, st);
                TrackedBots.Remove(key);
                ActiveBotList.Remove(st);
            }
        }
        StaleKeysScratch.Clear();
    }

    private static void RestoreAllTracked()
    {
        GlassColliderCache.Clear();
        foreach (var kv in TrackedBots)
        {
            RestoreState(kv.Key, kv.Value);
        }
    }

    private static void RestoreState(IntPtr playerPtr, BotTrackedState st)
    {
        if (st == null || st.Player == null) return;
        try
        {
            RestoreMagVisuals(st);
            var uo = st.Player.TryCast<UnityEngine.Object>();
            if (uo != null && !uo) return;

            bool isDead = (_nativeStateOffsetsValid && playerPtr != IntPtr.Zero && *(byte*)((byte*)playerPtr + _offPlayerIsDead) != 0)
                || (_nativeStateOffsetsValid && st.BotPtr != IntPtr.Zero && *(byte*)((byte*)st.BotPtr + _offBotIsDead) != 0);
            if (!isDead)
            {
                try
                {
                    var hc = st.Player.HealthController;
                    if (hc != null && !hc.IsAlive) isDead = true;
                }
                catch { }
            }
            if (isDead)
            {
                // Preserve Player.OnDead's EnabledAnimators = 0 and stopped PlayableAnimator on dead corpses.
                st.PlayableStrided = false;
                st.CurrentTier = NativeSimd.TierFull;
                return;
            }

            st.Player.EnabledAnimators = st.OriginalMask;
            if (st.HasOriginalCullMode && st.BodyAnimator != null)
            {
                st.BodyAnimator.cullingMode = st.OriginalCullMode;
            }
            if (st.HasOriginalUnityCullMode && st.RealUnityAnimator != null)
            {
                st.RealUnityAnimator.cullingMode = st.OriginalUnityCullMode;
            }
            if (st.PlayableStrided && st.PlayableAnim != null)
            {
                PlayableGraph g = st.PlayableAnim.Graph;
                if (g.IsValid() && !g.IsPlaying())
                {
                    g.Play();
                }
                st.PlayableStrided = false;
            }
            st.CurrentTier = NativeSimd.TierFull;
        }
        catch { }
    }

    private static void SuppressMagVisuals(BotTrackedState st)
    {
        var mags = st.MagVisuals;
        Transform pTf = st.PlayerTransform;
        if (mags == null || mags.Length == 0 || pTf == null)
        {
            st.MagVisualsDisabled = false;
            return;
        }

        bool anyDisabled = false;
        for (int i = 0; i < mags.Length; i++)
        {
            var mag = mags[i];
            if (mag == null || mag.Pointer == IntPtr.Zero) continue;
            if (*(IntPtr*)((byte*)mag.Pointer + _cachedPtrOff) == IntPtr.Zero) continue;
            try
            {
                if (mag.transform.IsChildOf(pTf))
                {
                    if (mag.enabled) mag.enabled = false;
                    anyDisabled = true;
                }
            }
            catch { }
        }
        st.MagVisualsDisabled = anyDisabled;
    }

    private static void RestoreMagVisuals(BotTrackedState st)
    {
        if (!st.MagVisualsDisabled) return;
        st.MagVisualsDisabled = false;

        var mags = st.MagVisuals;
        Transform pTf = st.PlayerTransform;
        if (mags == null || mags.Length == 0) return;

        for (int i = 0; i < mags.Length; i++)
        {
            var mag = mags[i];
            if (mag == null || mag.Pointer == IntPtr.Zero) continue;
            if (*(IntPtr*)((byte*)mag.Pointer + _cachedPtrOff) == IntPtr.Zero) continue;
            try
            {
                if (pTf != null && *(IntPtr*)((byte*)pTf.Pointer + _cachedPtrOff) != IntPtr.Zero && !mag.transform.IsChildOf(pTf))
                    continue;
                if (!mag.enabled) mag.enabled = true;
            }
            catch { }
        }
    }

    private static MagazineInHandsVisualController[] CollectMagVisuals(Player player)
    {
        try
        {
            var arr = player.GetComponentsInChildren<MagazineInHandsVisualController>(true);
            if (arr == null || arr.Length == 0) return Array.Empty<MagazineInHandsVisualController>();
            var list = new List<MagazineInHandsVisualController>(arr.Length);
            for (int i = 0; i < arr.Length; i++)
            {
                if (arr[i] != null) list.Add(arr[i]);
            }
            return list.Count > 0 ? list.ToArray() : Array.Empty<MagazineInHandsVisualController>();
        }
        catch
        {
            return Array.Empty<MagazineInHandsVisualController>();
        }
    }

    private static BotsController GetBotsController()
    {
        if (!Singleton<IBotGame>.Instantiated) return null;
        IBotGame botGame = Singleton<IBotGame>.Instance;
        if (botGame == null) return null;
        var uo = botGame.TryCast<UnityEngine.Object>();
        if (uo != null && !uo) return null;
        return botGame.BotsController;
    }

    private static BotTrackedState CreateTrackedState(BotOwner bot, Player player, IntPtr playerPtr, int frame)
    {
        IAnimator bodyAnim = GetSafeBodyAnimator(player);
        bool hasOrigCull = false;
        AnimatorCullingMode origCull = AnimatorCullingMode.AlwaysAnimate;
        if (bodyAnim != null)
        {
            try
            {
                origCull = bodyAnim.cullingMode;
                hasOrigCull = true;
            }
            catch { }
        }

        Transform pTf = null;
        GameObject pGo = null;
        try
        {
            pTf = player.transform;
            pGo = player.gameObject;
        }
        catch { }

        ResolveAnimators(
            player,
            bodyAnim,
            out PlayableAnimator playableAnim,
            out PlayableAnimator armsPlayableAnim,
            out IPlayableAnimatorCuller playableCuller,
            out Animator realUnityAnim,
            out Animator realArmsUnityAnim,
            out bool hasSecondaryArmsSlot,
            out AnimatorCullingMode origUnityCull,
            out bool hasOrigUnityCull);

        return new BotTrackedState
        {
            Bot = bot,
            Player = player,
            PlayerGameObject = pGo,
            PlayerGameObjectPtr = pGo != null ? pGo.Pointer : IntPtr.Zero,
            BotPtr = bot.Pointer,
            PlayerPtr = playerPtr,
            PlayerTransform = pTf,
            PlayerTransformPtr = pTf != null ? pTf.Pointer : IntPtr.Zero,
            BodyAnimator = bodyAnim,
            PlayableAnim = playableAnim,
            ArmsPlayableAnim = armsPlayableAnim,
            PlayableCuller = playableCuller,
            RealUnityAnimator = realUnityAnim,
            RealArmsUnityAnimator = realArmsUnityAnim,
            HasSecondaryArmsSlot = hasSecondaryArmsSlot,
            OriginalUnityCullMode = origUnityCull,
            HasOriginalUnityCullMode = hasOrigUnityCull,
            Bucket = (int)(((ulong)playerPtr >> 4) & 7UL),
            BodyRenderers = CollectBodyRenderers(player),
            MagVisuals = CollectMagVisuals(player),
            OriginalMask = player.EnabledAnimators,
            OriginalCullMode = origCull,
            HasOriginalCullMode = hasOrigCull,
            CurrentTier = NativeSimd.TierFull,
            LastSeenFrame = frame,
            NextRendererRefreshFrame = frame + 120,
            NextMagRefreshFrame = frame + 180 + (int)(((ulong)playerPtr >> 4) & 63UL)
        };
    }

    private static void UnwrapAnimatorSlot(IAnimator slotAnim, out PlayableAnimator playable, out Animator unityAnim)
    {
        playable = null;
        unityAnim = null;
        if (slotAnim == null) return;

        try
        {
            var fap = slotAnim.TryCast<FastAnimatorProcessor>();
            if (fap != null)
            {
                playable = fap._playableAnimator?.TryCast<PlayableAnimator>();
                if (playable != null)
                {
                    unityAnim = playable.outputAnimator;
                    if (unityAnim == null)
                    {
                        unityAnim = playable._animator?.TryCast<UnityAnimatorWrapper>()?.Animator;
                    }
                }
            }
            if (unityAnim == null)
            {
                unityAnim = slotAnim.TryCast<UnityAnimatorWrapper>()?.Animator;
            }
        }
        catch { }
    }

    private static void ResolveAnimators(
        Player player,
        IAnimator bodyAnim,
        out PlayableAnimator playableAnim,
        out PlayableAnimator armsPlayableAnim,
        out IPlayableAnimatorCuller playableCuller,
        out Animator realUnityAnim,
        out Animator realArmsUnityAnim,
        out bool hasSecondaryArmsSlot,
        out AnimatorCullingMode origUnityCull,
        out bool hasOrigUnityCull)
    {
        playableAnim = null;
        armsPlayableAnim = null;
        playableCuller = null;
        realUnityAnim = null;
        realArmsUnityAnim = null;
        hasSecondaryArmsSlot = false;
        origUnityCull = AnimatorCullingMode.AlwaysAnimate;
        hasOrigUnityCull = false;

        try
        {
            UnwrapAnimatorSlot(bodyAnim, out playableAnim, out realUnityAnim);
            if (playableAnim == null && player != null)
            {
                playableAnim = player.GetComponentInChildren<PlayableAnimator>();
                if (playableAnim != null && realUnityAnim == null)
                {
                    realUnityAnim = playableAnim.outputAnimator
                        ?? playableAnim._animator?.TryCast<UnityAnimatorWrapper>()?.Animator;
                }
            }
            if (playableAnim != null)
            {
                playableCuller = playableAnim._culler;
            }
        }
        catch { }

        try
        {
            if (player != null)
            {
                var anims = player._animators;
                if (anims != null && anims.Length > 1 && anims[1] != null)
                {
                    hasSecondaryArmsSlot = true;
                    UnwrapAnimatorSlot(anims[1], out PlayableAnimator armsPa, out Animator armsCandidate);
                    if (armsCandidate != null && (realUnityAnim == null || armsCandidate.Pointer != realUnityAnim.Pointer))
                    {
                        realArmsUnityAnim = armsCandidate;
                        armsPlayableAnim = armsPa;
                    }
                }
            }
            if (realUnityAnim != null)
            {
                origUnityCull = realUnityAnim.cullingMode;
                hasOrigUnityCull = true;
            }
        }
        catch { }
    }

    private static void RefreshTrackedAnimators(BotTrackedState st)
    {
        Player player = st.Player;
        if (player == null) return;

        bool needsRefresh = st.RealUnityAnimator == null
            || st.RealUnityAnimator.Pointer == IntPtr.Zero
            || *(IntPtr*)((byte*)st.RealUnityAnimator.Pointer + _cachedPtrOff) == IntPtr.Zero
            || st.PlayableAnim == null
            || st.PlayableAnim.Pointer == IntPtr.Zero
            || *(IntPtr*)((byte*)st.PlayableAnim.Pointer + _cachedPtrOff) == IntPtr.Zero;

        if (!needsRefresh)
        {
            bool curHasArms = false;
            IAnimator curArmsSlot = null;
            try
            {
                var anims = player._animators;
                if (anims != null && anims.Length > 1 && anims[1] != null)
                {
                    curHasArms = true;
                    curArmsSlot = anims[1];
                }
            }
            catch { }

            if (curHasArms != st.HasSecondaryArmsSlot)
            {
                needsRefresh = true;
            }
            else if (curHasArms)
            {
                if (st.RealArmsUnityAnimator == null
                    || st.RealArmsUnityAnimator.Pointer == IntPtr.Zero
                    || *(IntPtr*)((byte*)st.RealArmsUnityAnimator.Pointer + _cachedPtrOff) == IntPtr.Zero)
                {
                    needsRefresh = true;
                }
                else
                {
                    UnwrapAnimatorSlot(curArmsSlot, out _, out Animator curArmsUnity);
                    if (curArmsUnity == null || curArmsUnity.Pointer != st.RealArmsUnityAnimator.Pointer)
                    {
                        needsRefresh = true;
                    }
                }
            }
        }

        if (!needsRefresh) return;

        IAnimator latestBody = GetSafeBodyAnimator(player) ?? st.BodyAnimator;
        st.BodyAnimator = latestBody;
        ResolveAnimators(
            player,
            latestBody,
            out PlayableAnimator pa,
            out PlayableAnimator armsPa,
            out IPlayableAnimatorCuller culler,
            out Animator uAnim,
            out Animator uArmsAnim,
            out bool hasSecArms,
            out AnimatorCullingMode uCull,
            out bool hasUCull);

        if (pa != null) st.PlayableAnim = pa;
        if (culler != null) st.PlayableCuller = culler;
        if (uAnim != null) st.RealUnityAnimator = uAnim;
        st.ArmsPlayableAnim = armsPa;
        st.RealArmsUnityAnimator = uArmsAnim;
        st.HasSecondaryArmsSlot = hasSecArms;
        if (!st.HasOriginalUnityCullMode && hasUCull)
        {
            st.OriginalUnityCullMode = uCull;
            st.HasOriginalUnityCullMode = true;
        }
    }

    private static void RestoreAllPlayableGraphs()
    {
        for (int i = 0; i < ActiveBotList.Count; i++)
        {
            BotTrackedState st = ActiveBotList[i];
            if (st == null || !st.PlayableStrided || st.PlayableAnim == null) continue;
            try
            {
                PlayableGraph g = st.PlayableAnim.Graph;
                if (g.IsValid() && !g.IsPlaying())
                {
                    g.Play();
                }
                st.PlayableStrided = false;
            }
            catch { }
        }
    }

    private static SkinnedMeshRenderer[] CollectBodyRenderers(Player player)
    {
        try
        {
            PlayerBody body = player.PlayerBody;
            var skins = body?.BodySkins;
            if (skins == null) return Array.Empty<SkinnedMeshRenderer>();

            var list = new List<SkinnedMeshRenderer>(8);
            foreach (var kv in skins)
            {
                if (kv.Key != EBodyModelPart.Body && kv.Key != EBodyModelPart.Head) continue;
                var lods = kv.Value?._lods;
                if (lods == null) continue;
                for (int i = 0; i < lods.Length; i++)
                {
                    var smr = lods[i]?.SkinnedMeshRenderer;
                    if (smr != null) list.Add(smr);
                }
            }
            if (list.Count == 0)
            {
                foreach (var kv in skins)
                {
                    var lods = kv.Value?._lods;
                    if (lods == null) continue;
                    for (int i = 0; i < lods.Length; i++)
                    {
                        var smr = lods[i]?.SkinnedMeshRenderer;
                        if (smr != null) list.Add(smr);
                    }
                }
            }
            return list.Count > 0 ? list.ToArray() : Array.Empty<SkinnedMeshRenderer>();
        }
        catch
        {
            return Array.Empty<SkinnedMeshRenderer>();
        }
    }

    private static bool IsAnyCachedRendererVisible(SkinnedMeshRenderer[] renderers)
    {
        if (renderers == null) return false;
        for (int i = 0; i < renderers.Length; i++)
        {
            var smr = renderers[i];
            if (smr != null && smr.isVisible)
            {
                return true;
            }
        }
        return false;
    }

    private static IAnimator GetSafeBodyAnimator(Player player)
    {
        if (player == null) return null;
        try
        {
            if (AppEnvironment.Config.UseSpiritPlayer && player.Spirit != null && player.Spirit.IsActive)
            {
                return player.Spirit.BodyAnimatorWrapper;
            }
            var anims = player._animators;
            if (anims != null && anims.Length > 0) return anims[0];
        }
        catch { }
        return null;
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "bot_cull";
        public bool Enabled { get => BotAnimCullOpt.Enabled; set => BotAnimCullOpt.Enabled = value; }
        public bool IsHealthy => _buffersAllocated;
        public string HealthDetail => _buffersAllocated ? "ok" : "unmanaged SoA buffers unallocated";
        public void OnRaidUpdate(int frame) => BotAnimCullOpt.OnRaidUpdate(frame);
        public void OnRaidExit() => BotAnimCullOpt.OnRaidExit();
        public void Shutdown() => BotAnimCullOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindString("perfopt:Preset", () => ActivePresetName, v => ActivePresetName = v);
            mutators.BindBool("perfopt:BotCull.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindBool("perfopt:BotCull.FarCullCompletely", () => FarCullCompletely, v => FarCullCompletely = v);
            mutators.BindBool("perfopt:BotCull.EnableOcclusionCull", () => EnableOcclusionCull, v => EnableOcclusionCull = v);
            mutators.BindBool("perfopt:BotCull.CullMagVisuals", () => CullMagVisuals, v => CullMagVisuals = v);
            mutators.BindBool("perfopt:BotCull.AnimStrideEnabled", () => AnimStrideEnabled, v => AnimStrideEnabled = v);
            mutators.BindInt("perfopt:BotCull.OcclusionConfirmScans", () => OcclusionConfirmScans, v => OcclusionConfirmScans = v);
            mutators.BindInt("perfopt:BotCull.VisibleExemptionMode", () => VisibleExemptionMode, v => VisibleExemptionMode = v);
            mutators.BindFloat("perfopt:BotCull.UnscopedIkMinPixels", () => UnscopedIkMinPixels, v => UnscopedIkMinPixels = v);
            mutators.BindInt("perfopt:BotCull.VisibleAiTargetHz", () => VisibleAiTargetHz, v => VisibleAiTargetHz = v);
            mutators.BindFloat("perfopt:BotCull.VisibleAiFullRateMeters", () => VisibleAiFullRateMeters, v => VisibleAiFullRateMeters = v);
        }

        public object CaptureSnapshot()
        {
            int stridedCount = 0;
            for (int i = 0; i < ActiveBotList.Count; i++)
            {
                if (ActiveBotList[i].PlayableStrided) stridedCount++;
            }
            return new
            {
                enabled = Enabled,
                healthy = IsHealthy,
                preset = ActivePresetName,
                visible_ai_target_hz = VisibleAiTargetHz,
                visible_ai_full_rate_m = Math.Round(VisibleAiFullRateMeters, 1),
                far_cull_completely = FarCullCompletely,
                occlusion_cull = EnableOcclusionCull,
                cull_mag_visuals = CullMagVisuals,
                anim_stride_enabled = AnimStrideEnabled,
                occlusion_confirm_scans = OcclusionConfirmScans,
                visible_exemption_mode = VisibleExemptionMode == 1 ? "AngularAdaptive" : "Strict100Pct",
                unscoped_ik_min_px = UnscopedIkMinPixels,
                main_px_scale = Math.Round(PerfOptFrameDriver.MainPxScale, 1),
                optic_px_scale = Math.Round(PerfOptFrameDriver.OpticPxScale, 1),
                unscoped_ik_cutoff_m = Math.Round(LastUnscopedIkCutoffMeters, 1),
                in_optic_bots = LastInOpticBots,
                subpixel_far_vis_bots = LastSubpixelFarVisBots,
                vis_capped_bots = LastVisCappedBots,
                shooting_warm_bots = _lastShootingWarmBots,
                native_state_offsets = _nativeStateOffsetsValid,
                simd_backend = "SPT_ButterNative.perfopt_classify_bots_dual_v2_avx2",
                tracked_bots = TrackedBotCount,
                tier0_full = LastTier0,
                tier1_mid = LastTier1,
                tier2_far = LastTier2,
                occluded_demoted = LastOccludedDemoted,
                wall_los_occluded = _lastWallLosOccluded,
                wall_los_checks = Volatile.Read(ref _wallLosChecks),
                wall_los_rays = Volatile.Read(ref _wallLosRays),
                mag_visuals_disabled = LastMagVisualsDisabled,
                playable_strided = stridedCount,
                playable_evals = PlayableEvalCount,
                scan_count = ScanCount,
                skipped_scan_frames = SkippedScanFrames
            };
        }
    }

    /// <summary>
    /// Ensures suppressed magazine components are re-enabled before returning to EFT's object pool,
    /// so later weapon draws from the pool never spawn invisible magazines.
    /// </summary>
    private sealed class MagReturnToPoolPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(MagazineInHandsVisualController).GetMethod(
                nameof(MagazineInHandsVisualController.ReturnToPool),
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance,
                null,
                Type.EmptyTypes,
                null);

        [PatchPrefix]
        private static void Prefix(MagazineInHandsVisualController __instance)
        {
            if (__instance == null || __instance.Pointer == IntPtr.Zero) return;
            if (*(IntPtr*)((byte*)__instance.Pointer + _cachedPtrOff) == IntPtr.Zero) return;
            if (!__instance.enabled)
            {
                __instance.enabled = true;
            }
        }
    }
}
