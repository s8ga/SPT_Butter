#define PERFOPT_BUILD_DLL
#include "perfopt_bot_late_internal.h"
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Wave 2B.2: Zero-Wait RaycastCommand.ScheduleBatch AI Vision Elision
 *
 * Patches the exact 14B non-RIP prologue of
 * `EnemyPartVision.DoCastAndCacheObstacles(BotOwner, LayerMask, Vector3, Vector3)`
 * (`0x1AB2C50`) via `perfopt_stub_prologue_tail`:
 *   - Strict <15m CQB invariant: always runs synchronously 100%.
 *   - Any currently obstructed / grenade / smoke state: always runs synchronously.
 *   - >=15m unobstructed AI rays: enqueues into frame-N worker batch
 *     (`RaycastCommand.ScheduleBatch`, completed frame N+1 with ~0ms wait) and
 *     elides redundant synchronous Linecast + smoke check when worker verified clear.
 * ============================================================================ */

static const PerfOptPatchDesc kVisionBatchDesc = {
    "VisionAsyncRayBatch (2B.2)",
    "EnemyPartVision.DoCastAndCacheObstacles(BotOwner, LayerMask, Vector3, Vector3)",
    "14B non-RIP prologue trampoline via perfopt_stub_prologue_tail; worker-verified clear elision >=15m.",
    14u
};

#define VISION_PROLOGUE_LEN      14u
#define VISION_MIN_DIST_SQ       225.0f   /* >= 15.0m; <15m CQB strictly synchronous */
#define VISION_MAX_ORIGIN_SQ     0.09f    /* <= 0.30m origin tolerance */
#define VISION_MAX_TARGET_SQ     0.1225f  /* <= 0.35m target tolerance */
#define VISION_MAX_AGE_FRAMES    4u
#define VISION_REQ_CAP           256u
#define VISION_SLOTS             512u
#define VISION_MASK              (VISION_SLOTS - 1u)
#define VISION_PROBE_LEN         8u

typedef void (*OrigDoCastFn)(
    uintptr_t self,
    uintptr_t bot_owner,
    int32_t mask,
    const PerfOptVec3* origin,
    const PerfOptVec3* target,
    uintptr_t method_info);

typedef struct VisionRayReq {
    uintptr_t vision_ptr;
    float ox, oy, oz;
    float tx, ty, tz;
    int32_t mask;
    uint32_t frame;
} VisionRayReq;

typedef struct VisionClearSlot {
    uintptr_t vision_ptr;
    float ox, oy, oz;
    float tx, ty, tz;
    int32_t mask;
    uint32_t verified_frame;
    uint8_t is_clear;
    uint8_t valid;
    uint8_t pad[2];
} __attribute__((aligned(64))) VisionClearSlot;

typedef struct VisionBatchHookState {
    PerfOptStubHeader hdr;      /* dispatch=vision_do_cast_dispatch, orig_target=trampoline */
    uint64_t elided;
    uint64_t sync_executed;
    uint64_t enqueued;
    uint64_t worker_clear_published;
    uint64_t worker_blocked_published;
    int32_t installed;
    int32_t off_has_los;
    int32_t off_bot_los;
    int32_t off_grenades;
    int32_t off_smoke;
    uint32_t stub_bytes;
    uintptr_t target_base;
    void* stub_page;
    uint32_t req_frame;
    uint32_t req_count;
    uint8_t orig_bytes[14];
    uint8_t pad[2];
} VisionBatchHookState;

static VisionBatchHookState g_vision_hook = {
    .req_frame = 0xFFFFFFFFu
};
static VisionRayReq g_vision_reqs[VISION_REQ_CAP];
static VisionClearSlot g_vision_slots[VISION_SLOTS];

PERFOPT_API void perfopt_vision_batch_reset(void) {
    memset(g_vision_slots, 0, sizeof(g_vision_slots));
    memset(g_vision_reqs, 0, sizeof(g_vision_reqs));
    g_vision_hook.req_frame = 0xFFFFFFFFu;
    g_vision_hook.req_count = 0u;
}

static inline float dist3_sq(float ax, float ay, float az, float bx, float by, float bz) {
    const float dx = ax - bx;
    const float dy = ay - by;
    const float dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

static VisionClearSlot* find_vision_slot(uintptr_t vision_ptr, int create, uint32_t frame) {
    const uint32_t start = perfopt_hash_key_u64((uint64_t)vision_ptr, VISION_MASK);
    VisionClearSlot* empty_slot = NULL;
    VisionClearSlot* oldest_slot = NULL;
    uint32_t oldest_age = 0u;
    for (uint32_t p = 0; p < VISION_PROBE_LEN; ++p) {
        VisionClearSlot* s = &g_vision_slots[(start + p) & VISION_MASK];
        if (s->valid && s->vision_ptr == vision_ptr) {
            return s;
        }
        if (!s->valid || s->vision_ptr == 0) {
            if (empty_slot == NULL) empty_slot = s;
        } else {
            const uint32_t age = frame - s->verified_frame;
            if (oldest_slot == NULL || age > oldest_age) {
                oldest_slot = s;
                oldest_age = age;
            }
        }
    }
    if (!create) return NULL;
    VisionClearSlot* dst = (empty_slot != NULL) ? empty_slot : oldest_slot;
    if (dst != NULL) {
        dst->valid = 0u;
        dst->vision_ptr = vision_ptr;
    }
    return dst;
}

static void enqueue_vision_req(
    uintptr_t vision_ptr,
    const PerfOptVec3* o,
    const PerfOptVec3* t,
    int32_t mask,
    uint32_t frame)
{
    if (frame != g_vision_hook.req_frame) {
        g_vision_hook.req_frame = frame;
        g_vision_hook.req_count = 0u;
    }
    if (g_vision_hook.req_count >= VISION_REQ_CAP) {
        return;
    }
    /* Deduplicate multiple checks for the same EnemyPartVision in the same frame. */
    for (uint32_t i = 0; i < g_vision_hook.req_count; ++i) {
        if (g_vision_reqs[i].vision_ptr == vision_ptr) {
            g_vision_reqs[i].ox = o->x; g_vision_reqs[i].oy = o->y; g_vision_reqs[i].oz = o->z;
            g_vision_reqs[i].tx = t->x; g_vision_reqs[i].ty = t->y; g_vision_reqs[i].tz = t->z;
            g_vision_reqs[i].mask = mask;
            return;
        }
    }
    VisionRayReq* dst = &g_vision_reqs[g_vision_hook.req_count++];
    dst->vision_ptr = vision_ptr;
    dst->ox = o->x; dst->oy = o->y; dst->oz = o->z;
    dst->tx = t->x; dst->ty = t->y; dst->tz = t->z;
    dst->mask = mask;
    dst->frame = frame;
    ++g_vision_hook.enqueued;
}

static void vision_do_cast_dispatch(
    uintptr_t self,
    uintptr_t bot_owner,
    int32_t mask,
    const PerfOptVec3* origin,
    const PerfOptVec3* target,
    uintptr_t method_info)
{
    OrigDoCastFn orig = (OrigDoCastFn)g_vision_hook.hdr.orig_target;
    if (self == 0 || bot_owner == 0 || origin == NULL || target == NULL) {
        ++g_vision_hook.sync_executed;
        orig(self, bot_owner, mask, origin, target, method_info);
        return;
    }

    const float d2 = dist3_sq(origin->x, origin->y, origin->z, target->x, target->y, target->z);
    if (d2 < VISION_MIN_DIST_SQ) {
        ++g_vision_hook.sync_executed;
        orig(self, bot_owner, mask, origin, target, method_info);
        return;
    }

    const uint8_t has_los = *(const uint8_t*)(self + (uintptr_t)g_vision_hook.off_has_los);
    const uint8_t bot_los = *(const uint8_t*)(self + (uintptr_t)g_vision_hook.off_bot_los);
    const int32_t grenades = *(const int32_t*)(self + (uintptr_t)g_vision_hook.off_grenades);
    const uintptr_t smoke = *(const uintptr_t*)(self + (uintptr_t)g_vision_hook.off_smoke);

    if (has_los == 0 || bot_los == 0 || grenades != 0 || smoke != 0) {
        /* Currently obstructed/smoke/grenade: always run full penetration/foliage logic synchronously. */
        ++g_vision_hook.sync_executed;
        orig(self, bot_owner, mask, origin, target, method_info);
        return;
    }

    const uint32_t frame = perfopt_bot_late_get_frame();
    enqueue_vision_req(self, origin, target, mask, frame);

    const VisionClearSlot* slot = find_vision_slot(self, 0, frame);
    if (slot != NULL && slot->valid && slot->is_clear != 0 && slot->mask == mask) {
        const uint32_t age = frame - slot->verified_frame;
        if (age <= VISION_MAX_AGE_FRAMES
            && dist3_sq(origin->x, origin->y, origin->z, slot->ox, slot->oy, slot->oz) <= VISION_MAX_ORIGIN_SQ
            && dist3_sq(target->x, target->y, target->z, slot->tx, slot->ty, slot->tz) <= VISION_MAX_TARGET_SQ)
        {
            ++g_vision_hook.elided;
            return;
        }
    }

    ++g_vision_hook.sync_executed;
    orig(self, bot_owner, mask, origin, target, method_info);
}

PERFOPT_API int32_t perfopt_vision_batch_drain_requests(
    uint32_t expected_frame,
    int32_t max_out,
    uintptr_t* out_ptrs,
    float* out_ox, float* out_oy, float* out_oz,
    float* out_tx, float* out_ty, float* out_tz,
    int32_t* out_masks)
{
    if (g_vision_hook.req_frame != expected_frame || g_vision_hook.req_count == 0u || max_out <= 0) {
        return 0;
    }
    int32_t n = (int32_t)g_vision_hook.req_count;
    if (n > max_out) n = max_out;
    for (int32_t i = 0; i < n; ++i) {
        const VisionRayReq* r = &g_vision_reqs[i];
        out_ptrs[i] = r->vision_ptr;
        out_ox[i] = r->ox; out_oy[i] = r->oy; out_oz[i] = r->oz;
        out_tx[i] = r->tx; out_ty[i] = r->ty; out_tz[i] = r->tz;
        out_masks[i] = r->mask;
    }
    g_vision_hook.req_count = 0u;
    return n;
}

PERFOPT_API void perfopt_vision_batch_publish_results(
    uint32_t verified_frame,
    int32_t count,
    const uintptr_t* vision_ptrs,
    const float* ox, const float* oy, const float* oz,
    const float* tx, const float* ty, const float* tz,
    const int32_t* masks,
    const uint8_t* is_clear)
{
    if (count <= 0 || vision_ptrs == NULL || is_clear == NULL) return;
    if (count > (int32_t)VISION_REQ_CAP) count = (int32_t)VISION_REQ_CAP;
    for (int32_t i = 0; i < count; ++i) {
        const uintptr_t vp = vision_ptrs[i];
        if (vp == 0) continue;
        VisionClearSlot* s = find_vision_slot(vp, 1, verified_frame);
        if (s == NULL) continue;
        s->vision_ptr = vp;
        s->ox = ox[i]; s->oy = oy[i]; s->oz = oz[i];
        s->tx = tx[i]; s->ty = ty[i]; s->tz = tz[i];
        s->mask = masks[i];
        s->verified_frame = verified_frame;
        s->is_clear = is_clear[i] ? 1u : 0u;
        s->valid = 1u;
        if (s->is_clear) ++g_vision_hook.worker_clear_published;
        else ++g_vision_hook.worker_blocked_published;
    }
}

PERFOPT_API void perfopt_vision_hook_uninstall(void);

PERFOPT_API int32_t perfopt_vision_hook_install(
    uintptr_t do_cast_base,
    int32_t off_has_los,
    int32_t off_bot_los,
    int32_t off_grenades,
    int32_t off_smoke)
{
#ifndef _WIN32
    (void)do_cast_base; (void)off_has_los; (void)off_bot_los; (void)off_grenades; (void)off_smoke;
    return 0;
#else
    (void)kVisionBatchDesc;
    if (do_cast_base == 0 || off_has_los <= 0 || off_bot_los <= 0 || off_grenades <= 0 || off_smoke <= 0) {
        return 0;
    }
    if (g_vision_hook.installed) {
        if (g_vision_hook.target_base == do_cast_base) {
            return 1;
        }
        perfopt_vision_hook_uninstall();
    }

    static const uint8_t kSig[VISION_PROLOGUE_LEN] = {
        0x40u, 0x55u, 0x53u, 0x56u, 0x57u, 0x41u, 0x54u, 0x41u, 0x55u, 0x41u, 0x56u, 0x48u, 0x8Bu, 0xECu
    };
    const uint8_t* fn = (const uint8_t*)do_cast_base;
    if (memcmp(fn, kSig, VISION_PROLOGUE_LEN) != 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(do_cast_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        0x40u,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_vision_hook.hdr);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        VISION_PROLOGUE_LEN,
        do_cast_base + VISION_PROLOGUE_LEN);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_vision_hook.hdr, 0, sizeof(g_vision_hook.hdr));
    g_vision_hook.hdr.enabled = 1;
    g_vision_hook.hdr.dispatch_fn = (uintptr_t)&vision_do_cast_dispatch;
    g_vision_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_vision_hook.off_has_los = off_has_los;
    g_vision_hook.off_bot_los = off_bot_los;
    g_vision_hook.off_grenades = off_grenades;
    g_vision_hook.off_smoke = off_smoke;
    g_vision_hook.elided = 0;
    g_vision_hook.sync_executed = 0;
    g_vision_hook.enqueued = 0;
    g_vision_hook.worker_clear_published = 0;
    g_vision_hook.worker_blocked_published = 0;
    g_vision_hook.target_base = do_cast_base;
    g_vision_hook.stub_page = stub_page;
    g_vision_hook.stub_bytes = tramp_off + tramp_len;
    perfopt_vision_batch_reset();

    if (!perfopt_stub_finalize_rx(stub_page, g_vision_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(do_cast_base, stub_page, VISION_PROLOGUE_LEN, g_vision_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_vision_hook.stub_page = NULL;
        g_vision_hook.stub_bytes = 0;
        g_vision_hook.hdr.orig_target = 0;
        return 0;
    }

    g_vision_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_vision_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_vision_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_vision_hook_is_installed(void) { return g_vision_hook.installed; }
PERFOPT_API int32_t perfopt_vision_hook_is_enabled(void) { return __atomic_load_n(&g_vision_hook.hdr.enabled, __ATOMIC_ACQUIRE); }

PERFOPT_API void perfopt_vision_hook_get_stats(
    uint64_t* out_elided,
    uint64_t* out_sync_exec,
    uint64_t* out_enqueued,
    uint64_t* out_worker_clear,
    uint64_t* out_worker_blocked,
    uintptr_t* out_site)
{
    if (out_elided != NULL) *out_elided = g_vision_hook.elided;
    if (out_sync_exec != NULL) *out_sync_exec = g_vision_hook.sync_executed;
    if (out_enqueued != NULL) *out_enqueued = g_vision_hook.enqueued;
    if (out_worker_clear != NULL) *out_worker_clear = g_vision_hook.worker_clear_published;
    if (out_worker_blocked != NULL) *out_worker_blocked = g_vision_hook.worker_blocked_published;
    if (out_site != NULL) *out_site = g_vision_hook.target_base;
}

PERFOPT_API void perfopt_vision_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_vision_hook.installed ? (uintptr_t)g_vision_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_vision_hook.installed ? g_vision_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_vision_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_vision_hook.installed) return;
    __atomic_store_n(&g_vision_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_vision_hook.target_base, g_vision_hook.orig_bytes, VISION_PROLOGUE_LEN);
    g_vision_hook.target_base = 0;
    g_vision_hook.installed = 0;
    g_vision_hook.stub_bytes = 0;
    perfopt_vision_batch_reset();
    if (g_vision_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_vision_hook.stub_page);
        g_vision_hook.stub_page = NULL;
    }
#endif
}
