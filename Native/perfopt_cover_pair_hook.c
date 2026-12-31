#define PERFOPT_BUILD_DLL
#include "perfopt_bot_late_internal.h"
#include <math.h>
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ============================================================================
 * Wave 2B.3:
 *  (a) CoverFindGraphSearchData.GetCover(CoverSearchData) (0x1B50CA0, 10B prologue)
 *      Per-bot rapid cache + synchronized-burst frame capper (<=N searches/frame
 *      with strict <8m CQB full-rate preservation and ownership/spotted validation).
 *  (b) BotsPairData.UpdateDist() (0x22BD9D0, 6B prologue)
 *      Wait-free triple-buffered open-addressed pairwise distance lookup fed by
 *      the dedicated E-core .NET 10 DOD worker thread.
 * ============================================================================ */

static const PerfOptPatchDesc kCoverGetDesc = {
    "CoverBurstDeSpiker (2B.3a)",
    "CoverFindGraphSearchData.GetCover(CoverSearchData)",
    "10B non-RIP prologue trampoline via perfopt_stub_prologue_tail; per-bot cache & burst capper.",
    10u
};

static const PerfOptPatchDesc kPairDistDesc = {
    "ECorePairDistLookup (2B.3b)",
    "BotsPairData.UpdateDist()",
    "6B non-RIP prologue trampoline via perfopt_stub_prologue_tail; triple-buffered E-core DOD lookup.",
    6u
};

#define COVER_PROLOGUE_LEN       10u
#define COVER_CACHE_SLOTS        128u
#define COVER_CACHE_MASK         (COVER_CACHE_SLOTS - 1u)
#define COVER_PROBE_LEN          4u
#define COVER_RAPID_MAX_AGE      12u
#define COVER_BURST_MAX_AGE      90u
#define COVER_RAPID_DIST_SQ      1.0f
#define COVER_BURST_DIST_SQ      36.0f

#define PAIR_PROLOGUE_LEN        6u
#define PAIR_BANKS               3u
#define PAIR_SLOTS               2048u
#define PAIR_MASK                (PAIR_SLOTS - 1u)
#define PAIR_PROBE_LEN           8u
#define PAIR_MAX_STALE_FRAMES    3u
#define PAIR_HASH_MULT           0x9E3779B97F4A7C15ULL

typedef uintptr_t (*OrigGetCoverFn)(uintptr_t self, uintptr_t data, uintptr_t mi);
typedef void (*OrigPairUpdateDistFn)(uintptr_t self, uintptr_t mi);

typedef struct CoverBotCacheSlot {
    uintptr_t bot_owner;
    uintptr_t cached_cnp;
    uint64_t stamp_us;
    float cx, cy, cz;
    int32_t search_type;
    int32_t shoot_hide;
    int32_t array_type;
    uint8_t valid;
    uint8_t pad[3];
} __attribute__((aligned(64))) CoverBotCacheSlot;

typedef struct CoverHookState {
    PerfOptStubHeader hdr;      /* dispatch=cover_get_dispatch, orig_target=trampoline */
    uint64_t rapid_hits;
    uint64_t burst_hits;
    uint64_t executed;
    int32_t installed;
    int32_t headless_mode;
    int32_t max_searches_per_frame;
    int32_t frame_budget_us;
    int32_t off_data_bot;
    int32_t off_data_center;
    int32_t off_data_search_type;
    int32_t off_data_shoot_hide;
    int32_t off_data_array_type;
    int32_t off_botdata_owner;
    int32_t off_bot_id;
    int32_t off_bot_player;
    int32_t off_cnp_gp;
    int32_t off_gp_ingame;
    int32_t off_ig_owner_id;
    int32_t off_ig_spotted;
    int32_t off_ig_block;
    uint32_t stub_bytes;
    uintptr_t klass_bot_cover_info;
    uintptr_t target_base;
    void* stub_page;
    uint32_t frame_epoch;
    int32_t searches_in_frame;
    int64_t qpc_freq;
    int64_t budget_qpc_ticks;
    int64_t qpc_spent_in_frame;
    uint8_t orig_bytes[10];
    uint8_t pad[6];
} CoverHookState;

typedef struct PairDistSlot {
    uintptr_t p_lo;
    uintptr_t p_hi;
    float dx;
    float dy;
    float dz;
    float dist;
} __attribute__((aligned(32))) PairDistSlot;

typedef struct PairBank {
    uint32_t frame;
    uint32_t valid;
    PairDistSlot slots[PAIR_SLOTS];
} PairBank;

typedef struct PairHookState {
    PerfOptStubHeader hdr;      /* dispatch=pair_update_dist_dispatch, orig_target=trampoline */
    uint64_t hits;
    uint64_t misses;
    int32_t installed;
    int32_t active_bank;
    int32_t off_p1;
    int32_t off_p2;
    int32_t off_dist;
    int32_t off_dir;
    uint32_t stub_bytes;
    uint32_t pad0;
    uintptr_t target_base;
    void* stub_page;
    uint8_t orig_bytes[8];
} PairHookState;

static CoverBotCacheSlot g_cover_cache[COVER_CACHE_SLOTS];
static CoverHookState g_cover_hook = {
    .max_searches_per_frame = 2,
    .frame_budget_us = 250,
    .frame_epoch = 0xFFFFFFFFu
};

static PairBank g_pair_banks[PAIR_BANKS];
static PairHookState g_pair_hook = { 0 };

PERFOPT_API void perfopt_cover_cache_reset(void) {
    memset(g_cover_cache, 0, sizeof(g_cover_cache));
    g_cover_hook.frame_epoch = 0xFFFFFFFFu;
    g_cover_hook.searches_in_frame = 0;
    g_cover_hook.qpc_spent_in_frame = 0;
}

PERFOPT_API void perfopt_pair_table_reset(void) {
    for (uint32_t b = 0; b < PAIR_BANKS; ++b) {
        g_pair_banks[b].valid = 0u;
        g_pair_banks[b].frame = 0u;
        memset(g_pair_banks[b].slots, 0, sizeof(g_pair_banks[b].slots));
    }
    __atomic_store_n(&g_pair_hook.active_bank, 0, __ATOMIC_RELEASE);
}

static inline float vec3_dist_sq(float ax, float ay, float az, float bx, float by, float bz) {
    const float dx = ax - bx;
    const float dy = ay - by;
    const float dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

static int cnp_is_valid_for_bot(uintptr_t cnp, int32_t bot_id) {
    if (cnp == 0) return 0;
    const uintptr_t gp = *(const uintptr_t*)(cnp + (uintptr_t)g_cover_hook.off_cnp_gp);
    if (gp == 0) return 0;
    const uintptr_t ig = *(const uintptr_t*)(gp + (uintptr_t)g_cover_hook.off_gp_ingame);
    if (ig == 0) return 0;
    const int32_t owner_id = *(const int32_t*)(ig + (uintptr_t)g_cover_hook.off_ig_owner_id);
    if (owner_id > 0 && owner_id != bot_id) return 0;
    if (*(const uint8_t*)(ig + (uintptr_t)g_cover_hook.off_ig_spotted) != 0) return 0;
    if (*(const uint8_t*)(ig + (uintptr_t)g_cover_hook.off_ig_block) != 0) return 0;
    return 1;
}

static CoverBotCacheSlot* find_cover_slot(uintptr_t bot_owner, int create, uint64_t now_us) {
    const uint32_t start = perfopt_hash_key_u64((uint64_t)bot_owner, COVER_CACHE_MASK);
    CoverBotCacheSlot* empty_slot = NULL;
    CoverBotCacheSlot* oldest_slot = NULL;
    uint64_t oldest_age_us = 0u;
    for (uint32_t p = 0; p < COVER_PROBE_LEN; ++p) {
        CoverBotCacheSlot* s = &g_cover_cache[(start + p) & COVER_CACHE_MASK];
        if (s->valid && s->bot_owner == bot_owner) {
            return s;
        }
        if (!s->valid || s->bot_owner == 0) {
            if (empty_slot == NULL) empty_slot = s;
        } else {
            const uint64_t age_us = now_us - s->stamp_us;
            if (oldest_slot == NULL || age_us > oldest_age_us) {
                oldest_slot = s;
                oldest_age_us = age_us;
            }
        }
    }
    if (!create) return NULL;
    CoverBotCacheSlot* dst = (empty_slot != NULL) ? empty_slot : oldest_slot;
    if (dst != NULL) {
        dst->valid = 0u;
        dst->bot_owner = bot_owner;
    }
    return dst;
}

static void cover_ensure_qpc_freq(void) {
#ifdef _WIN32
    if (g_cover_hook.qpc_freq <= 0) {
        LARGE_INTEGER f;
        f.QuadPart = 0;
        QueryPerformanceFrequency(&f);
        g_cover_hook.qpc_freq = (f.QuadPart > 0) ? f.QuadPart : 10000000LL;
        const int32_t bus = __atomic_load_n(&g_cover_hook.frame_budget_us, __ATOMIC_RELAXED);
        g_cover_hook.budget_qpc_ticks = (bus > 0) ? ((g_cover_hook.qpc_freq * (int64_t)bus) / 1000000LL) : 0LL;
    }
#endif
}

static uintptr_t cover_get_dispatch(uintptr_t self, uintptr_t data, uintptr_t method_info) {
    OrigGetCoverFn orig = (OrigGetCoverFn)g_cover_hook.hdr.orig_target;
    if (data == 0 || g_cover_hook.klass_bot_cover_info == 0) {
        ++g_cover_hook.executed;
        return orig(self, data, method_info);
    }

    const uintptr_t bot_iface = *(const uintptr_t*)(data + (uintptr_t)g_cover_hook.off_data_bot);
    if (bot_iface == 0 || *(const uintptr_t*)bot_iface != g_cover_hook.klass_bot_cover_info) {
        ++g_cover_hook.executed;
        return orig(self, data, method_info);
    }

    const uintptr_t bot_owner = *(const uintptr_t*)(bot_iface + (uintptr_t)g_cover_hook.off_botdata_owner);
    if (bot_owner == 0) {
        ++g_cover_hook.executed;
        return orig(self, data, method_info);
    }

    const int32_t bot_id = *(const int32_t*)(bot_owner + (uintptr_t)g_cover_hook.off_bot_id);
    const uintptr_t bot_player = (g_cover_hook.off_bot_player > 0)
        ? *(const uintptr_t*)(bot_owner + (uintptr_t)g_cover_hook.off_bot_player)
        : 0u;

    const float* center = (const float*)(data + (uintptr_t)g_cover_hook.off_data_center);
    const float cx = center[0], cy = center[1], cz = center[2];
    const int32_t search_type = *(const int32_t*)(data + (uintptr_t)g_cover_hook.off_data_search_type);
    const int32_t shoot_hide = *(const int32_t*)(data + (uintptr_t)g_cover_hook.off_data_shoot_hide);
    const int32_t array_type = *(const int32_t*)(data + (uintptr_t)g_cover_hook.off_data_array_type);

    const uint32_t frame = perfopt_bot_late_get_frame();
    const uint64_t now_us = perfopt_effective_clock_us((int32_t)frame);
    if (frame != g_cover_hook.frame_epoch) {
        g_cover_hook.frame_epoch = frame;
        g_cover_hook.searches_in_frame = 0;
        g_cover_hook.qpc_spent_in_frame = 0;
    }

    CoverBotCacheSlot* slot = find_cover_slot(bot_owner, 0, now_us);
    if (slot != NULL && slot->valid && slot->cached_cnp != 0
        && now_us >= slot->stamp_us
        && slot->search_type == search_type
        && slot->shoot_hide == shoot_hide
        && slot->array_type == array_type)
    {
        const uint64_t age_us = now_us - slot->stamp_us;
        const float d2 = vec3_dist_sq(cx, cy, cz, slot->cx, slot->cy, slot->cz);

        if (age_us <= (uint64_t)COVER_RAPID_MAX_AGE * PERFOPT_FRAME_REF_US && d2 <= COVER_RAPID_DIST_SQ
            && cnp_is_valid_for_bot(slot->cached_cnp, bot_id))
        {
            ++g_cover_hook.rapid_hits;
            return slot->cached_cnp;
        }

        const int32_t max_burst = __atomic_load_n(&g_cover_hook.max_searches_per_frame, __ATOMIC_RELAXED);
        const int64_t budget_ticks = __atomic_load_n(&g_cover_hook.budget_qpc_ticks, __ATOMIC_RELAXED);
        const int over_count = (max_burst > 0 && g_cover_hook.searches_in_frame >= max_burst);
        const int over_us = (budget_ticks > 0 && g_cover_hook.searches_in_frame >= 1 && g_cover_hook.qpc_spent_in_frame >= budget_ticks);
        if ((over_count || over_us)
            && age_us <= (uint64_t)COVER_BURST_MAX_AGE * PERFOPT_FRAME_REF_US && d2 <= COVER_BURST_DIST_SQ)
        {
            /* Strict <8m CQB invariant when camera-tracked; on Fika Headless (no camera), allow burst deferral once valid cached cover exists. */
            const int32_t is_headless = __atomic_load_n(&g_cover_hook.headless_mode, __ATOMIC_RELAXED);
            const uint8_t fl = (!is_headless && bot_player != 0) ? perfopt_bot_late_lookup_flags(bot_player) : 0u;
            if ((is_headless != 0 || (fl & BOT_LATE_FLAG_DIST_GT_8M) != 0) && cnp_is_valid_for_bot(slot->cached_cnp, bot_id)) {
                ++g_cover_hook.burst_hits;
                return slot->cached_cnp;
            }
        }
    }

    ++g_cover_hook.searches_in_frame;
    ++g_cover_hook.executed;
#ifdef _WIN32
    cover_ensure_qpc_freq();
    LARGE_INTEGER qt0, qt1;
    QueryPerformanceCounter(&qt0);
    const uintptr_t res = orig(self, data, method_info);
    QueryPerformanceCounter(&qt1);
    if (qt1.QuadPart > qt0.QuadPart) {
        g_cover_hook.qpc_spent_in_frame += (qt1.QuadPart - qt0.QuadPart);
    }
#else
    const uintptr_t res = orig(self, data, method_info);
#endif
    if (res != 0) {
        CoverBotCacheSlot* dst = (slot != NULL) ? slot : find_cover_slot(bot_owner, 1, now_us);
        if (dst != NULL) {
            dst->bot_owner = bot_owner;
            dst->cached_cnp = res;
            dst->cx = cx; dst->cy = cy; dst->cz = cz;
            dst->search_type = search_type;
            dst->shoot_hide = shoot_hide;
            dst->array_type = array_type;
            dst->stamp_us = now_us;
            dst->valid = 1u;
        }
    }
    return res;
}

PERFOPT_API void perfopt_cover_hook_uninstall(void);

PERFOPT_API int32_t perfopt_cover_hook_install(
    uintptr_t get_cover_base,
    uintptr_t klass_bot_cover_info,
    const int32_t* offs13)
{
#ifndef _WIN32
    (void)get_cover_base; (void)klass_bot_cover_info; (void)offs13;
    return 0;
#else
    (void)kCoverGetDesc;
    if (get_cover_base == 0 || klass_bot_cover_info == 0 || offs13 == NULL) {
        return 0;
    }
    for (int i = 0; i < 13; ++i) {
        if (offs13[i] < 0) return 0;
    }
    if (offs13[7] <= 0) { /* off_botdata_owner */
        return 0;
    }

    if (g_cover_hook.installed) {
        if (g_cover_hook.target_base == get_cover_base) {
            return 1;
        }
        perfopt_cover_hook_uninstall();
    }

    static const uint8_t kSig[COVER_PROLOGUE_LEN] = {
        0x40u, 0x53u, 0x56u, 0x57u, 0x41u, 0x57u, 0x48u, 0x83u, 0xECu, 0x58u
    };
    const uint8_t* fn = (const uint8_t*)get_cover_base;
    if (memcmp(fn, kSig, COVER_PROLOGUE_LEN) != 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(get_cover_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        0x40u,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_cover_hook.hdr);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        COVER_PROLOGUE_LEN,
        get_cover_base + COVER_PROLOGUE_LEN);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_cover_hook.hdr, 0, sizeof(g_cover_hook.hdr));
    g_cover_hook.hdr.enabled = 1;
    g_cover_hook.hdr.dispatch_fn = (uintptr_t)&cover_get_dispatch;
    g_cover_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_cover_hook.off_data_bot = offs13[0];
    g_cover_hook.off_data_center = offs13[1];
    g_cover_hook.off_data_search_type = offs13[2];
    g_cover_hook.off_data_shoot_hide = offs13[3];
    g_cover_hook.off_data_array_type = offs13[4];
    g_cover_hook.off_bot_id = offs13[5];
    g_cover_hook.off_bot_player = offs13[6];
    g_cover_hook.off_botdata_owner = offs13[7];
    g_cover_hook.off_cnp_gp = offs13[8];
    g_cover_hook.off_gp_ingame = offs13[9];
    g_cover_hook.off_ig_owner_id = offs13[10];
    g_cover_hook.off_ig_spotted = offs13[11];
    g_cover_hook.off_ig_block = offs13[12];
    g_cover_hook.klass_bot_cover_info = klass_bot_cover_info;

    g_cover_hook.rapid_hits = 0;
    g_cover_hook.burst_hits = 0;
    g_cover_hook.executed = 0;
    g_cover_hook.target_base = get_cover_base;
    g_cover_hook.stub_page = stub_page;
    g_cover_hook.stub_bytes = tramp_off + tramp_len;
    perfopt_cover_cache_reset();

    if (!perfopt_stub_finalize_rx(stub_page, g_cover_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(get_cover_base, stub_page, COVER_PROLOGUE_LEN, g_cover_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_cover_hook.stub_page = NULL;
        g_cover_hook.stub_bytes = 0;
        g_cover_hook.hdr.orig_target = 0;
        return 0;
    }

    g_cover_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_cover_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_cover_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API void perfopt_cover_hook_set_headless_mode(int32_t headless) {
    __atomic_store_n(&g_cover_hook.headless_mode, headless ? 1 : 0, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_cover_hook_set_max_per_frame(int32_t max_per_frame) {
    if (max_per_frame < 0) max_per_frame = 0;
    if (max_per_frame > 16) max_per_frame = 16;
    __atomic_store_n(&g_cover_hook.max_searches_per_frame, max_per_frame, __ATOMIC_RELAXED);
}

PERFOPT_API int32_t perfopt_cover_hook_get_max_per_frame(void) {
    return __atomic_load_n(&g_cover_hook.max_searches_per_frame, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_cover_hook_set_budget_us(int32_t budget_us) {
    if (budget_us < 0) budget_us = 0;
    if (budget_us > 10000) budget_us = 10000;
    __atomic_store_n(&g_cover_hook.frame_budget_us, budget_us, __ATOMIC_RELAXED);
#ifdef _WIN32
    cover_ensure_qpc_freq();
    const int64_t ticks = (budget_us > 0 && g_cover_hook.qpc_freq > 0)
        ? ((g_cover_hook.qpc_freq * (int64_t)budget_us) / 1000000LL)
        : 0LL;
    __atomic_store_n(&g_cover_hook.budget_qpc_ticks, ticks, __ATOMIC_RELAXED);
#endif
}

PERFOPT_API int32_t perfopt_cover_hook_get_budget_us(void) {
    return __atomic_load_n(&g_cover_hook.frame_budget_us, __ATOMIC_RELAXED);
}

PERFOPT_API int32_t perfopt_cover_hook_is_installed(void) { return g_cover_hook.installed; }
PERFOPT_API int32_t perfopt_cover_hook_is_enabled(void) { return __atomic_load_n(&g_cover_hook.hdr.enabled, __ATOMIC_ACQUIRE); }

PERFOPT_API void perfopt_cover_hook_get_stats(
    uint64_t* out_rapid_hits,
    uint64_t* out_burst_hits,
    uint64_t* out_executed,
    uintptr_t* out_site)
{
    if (out_rapid_hits != NULL) *out_rapid_hits = g_cover_hook.rapid_hits;
    if (out_burst_hits != NULL) *out_burst_hits = g_cover_hook.burst_hits;
    if (out_executed != NULL) *out_executed = g_cover_hook.executed;
    if (out_site != NULL) *out_site = g_cover_hook.target_base;
}

PERFOPT_API void perfopt_cover_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_cover_hook.installed ? (uintptr_t)g_cover_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_cover_hook.installed ? g_cover_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_cover_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_cover_hook.installed) return;
    __atomic_store_n(&g_cover_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_cover_hook.target_base, g_cover_hook.orig_bytes, COVER_PROLOGUE_LEN);
    g_cover_hook.target_base = 0;
    g_cover_hook.installed = 0;
    g_cover_hook.stub_bytes = 0;
    if (g_cover_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_cover_hook.stub_page);
        g_cover_hook.stub_page = NULL;
    }
#endif
}

/* ----------------------------------------------------------------------------
 * Sub-Feature 2B.3b: E-Core Pairwise Distance Pool + BotsPairData.UpdateDist Hook
 * ---------------------------------------------------------------------------- */

static inline uint32_t pair_hash(uintptr_t lo, uintptr_t hi) {
    const uint64_t mix = ((uint64_t)lo ^ ((uint64_t)hi * PAIR_HASH_MULT)) * PAIR_HASH_MULT;
    return (uint32_t)(mix >> 53) & PAIR_MASK;
}

PERFOPT_API void perfopt_pair_build_and_publish(
    uint32_t frame,
    int32_t count,
    const uintptr_t* players,
    const float* px,
    const float* py,
    const float* pz)
{
    if (count <= 1 || players == NULL || px == NULL || py == NULL || pz == NULL) {
        return;
    }
    if (count > 128) count = 128;

    const int32_t cur = __atomic_load_n(&g_pair_hook.active_bank, __ATOMIC_RELAXED);
    const int32_t next = (cur + 1) % (int32_t)PAIR_BANKS;
    PairBank* bank = &g_pair_banks[next];
    memset(bank->slots, 0, sizeof(bank->slots));

    for (int32_t i = 0; i < count; ++i) {
        const uintptr_t pi = players[i];
        if (pi == 0) continue;
        const float xi = px[i], yi = py[i], zi = pz[i];
        for (int32_t j = i + 1; j < count; ++j) {
            const uintptr_t pj = players[j];
            if (pj == 0 || pj == pi) continue;

            uintptr_t lo, hi;
            float dx, dy, dz;
            if (pi < pj) {
                lo = pi; hi = pj;
                dx = xi - px[j];
                dy = yi - py[j];
                dz = zi - pz[j];
            } else {
                lo = pj; hi = pi;
                dx = px[j] - xi;
                dy = py[j] - yi;
                dz = pz[j] - zi;
            }
            const float dist = sqrtf(dx * dx + dy * dy + dz * dz);
            const uint32_t start = pair_hash(lo, hi);
            for (uint32_t p = 0; p < PAIR_PROBE_LEN; ++p) {
                PairDistSlot* s = &bank->slots[(start + p) & PAIR_MASK];
                if (s->p_lo == 0 || (s->p_lo == lo && s->p_hi == hi)) {
                    s->p_lo = lo;
                    s->p_hi = hi;
                    s->dx = dx;
                    s->dy = dy;
                    s->dz = dz;
                    s->dist = dist;
                    break;
                }
            }
        }
    }

    bank->frame = frame;
    bank->valid = 1u;
    __atomic_store_n(&g_pair_hook.active_bank, next, __ATOMIC_RELEASE);
}

static void pair_update_dist_dispatch(uintptr_t pair_ptr, uintptr_t method_info) {
    OrigPairUpdateDistFn orig = (OrigPairUpdateDistFn)g_pair_hook.hdr.orig_target;
    if (pair_ptr != 0) {
        const uintptr_t p1 = *(const uintptr_t*)(pair_ptr + (uintptr_t)g_pair_hook.off_p1);
        const uintptr_t p2 = *(const uintptr_t*)(pair_ptr + (uintptr_t)g_pair_hook.off_p2);
        if (p1 != 0 && p2 != 0 && p1 != p2) {
            const int32_t bi = __atomic_load_n(&g_pair_hook.active_bank, __ATOMIC_ACQUIRE);
            if ((uint32_t)bi < PAIR_BANKS) {
                const PairBank* bank = &g_pair_banks[bi];
                if (bank->valid != 0u) {
                    const uint32_t cur_frame = perfopt_bot_late_get_frame();
                    const uint32_t age = cur_frame - bank->frame;
                    if (age <= PAIR_MAX_STALE_FRAMES) {
                        const uintptr_t lo = (p1 < p2) ? p1 : p2;
                        const uintptr_t hi = (p1 < p2) ? p2 : p1;
                        const float sign = (p1 < p2) ? 1.0f : -1.0f;
                        const uint32_t start = pair_hash(lo, hi);
                        for (uint32_t p = 0; p < PAIR_PROBE_LEN; ++p) {
                            const PairDistSlot* s = &bank->slots[(start + p) & PAIR_MASK];
                            if (s->p_lo == 0) {
                                break;
                            }
                            if (s->p_lo == lo && s->p_hi == hi) {
                                *(float*)(pair_ptr + (uintptr_t)g_pair_hook.off_dist) = s->dist;
                                float* dir = (float*)(pair_ptr + (uintptr_t)g_pair_hook.off_dir);
                                dir[0] = s->dx * sign;
                                dir[1] = s->dy * sign;
                                dir[2] = s->dz * sign;
                                ++g_pair_hook.hits;
                                return;
                            }
                        }
                    }
                }
            }
        }
    }

    ++g_pair_hook.misses;
    orig(pair_ptr, method_info);
}

PERFOPT_API void perfopt_pair_hook_uninstall(void);

PERFOPT_API int32_t perfopt_pair_hook_install(
    uintptr_t update_dist_base,
    int32_t off_p1,
    int32_t off_p2,
    int32_t off_dist,
    int32_t off_dir)
{
#ifndef _WIN32
    (void)update_dist_base; (void)off_p1; (void)off_p2; (void)off_dist; (void)off_dir;
    return 0;
#else
    (void)kPairDistDesc;
    if (update_dist_base == 0 || off_p1 <= 0 || off_p2 <= 0 || off_dist <= 0 || off_dir <= 0) {
        return 0;
    }
    if (g_pair_hook.installed) {
        if (g_pair_hook.target_base == update_dist_base) {
            return 1;
        }
        perfopt_pair_hook_uninstall();
    }

    static const uint8_t kSig[PAIR_PROLOGUE_LEN] = {
        0x40u, 0x53u, 0x48u, 0x83u, 0xECu, 0x70u
    };
    const uint8_t* fn = (const uint8_t*)update_dist_base;
    if (memcmp(fn, kSig, PAIR_PROLOGUE_LEN) != 0) {
        return 0;
    }

    void* stub_page = perfopt_alloc_near_executable_page(update_dist_base + 5u);
    if (stub_page == NULL) {
        return 0;
    }

    memset(stub_page, 0xCC, 256u);
    const uint32_t s = perfopt_stub_copy_and_bind(
        (uint8_t*)stub_page,
        0x40u,
        perfopt_stub_prologue_tail_start,
        perfopt_stub_prologue_tail_end,
        (uint64_t)(uintptr_t)&g_pair_hook.hdr);
    const uint32_t tramp_off = (s + 15u) & ~15u;
    const uint32_t tramp_len = perfopt_stub_emit_orig_trampoline(
        (uint8_t*)stub_page + tramp_off,
        256u - tramp_off,
        fn,
        PAIR_PROLOGUE_LEN,
        update_dist_base + PAIR_PROLOGUE_LEN);
    if (s == 0 || tramp_len == 0) {
        perfopt_free_executable_page(stub_page);
        return 0;
    }

    memset(&g_pair_hook.hdr, 0, sizeof(g_pair_hook.hdr));
    g_pair_hook.hdr.enabled = 1;
    g_pair_hook.hdr.dispatch_fn = (uintptr_t)&pair_update_dist_dispatch;
    g_pair_hook.hdr.orig_target = (uintptr_t)((uint8_t*)stub_page + tramp_off);

    g_pair_hook.off_p1 = off_p1;
    g_pair_hook.off_p2 = off_p2;
    g_pair_hook.off_dist = off_dist;
    g_pair_hook.off_dir = off_dir;
    g_pair_hook.hits = 0;
    g_pair_hook.misses = 0;
    g_pair_hook.target_base = update_dist_base;
    g_pair_hook.stub_page = stub_page;
    g_pair_hook.stub_bytes = tramp_off + tramp_len;
    perfopt_pair_table_reset();

    if (!perfopt_stub_finalize_rx(stub_page, g_pair_hook.stub_bytes)
        || !perfopt_patch_jmp_prologue(update_dist_base, stub_page, PAIR_PROLOGUE_LEN, g_pair_hook.orig_bytes))
    {
        perfopt_free_executable_page(stub_page);
        g_pair_hook.stub_page = NULL;
        g_pair_hook.stub_bytes = 0;
        g_pair_hook.hdr.orig_target = 0;
        return 0;
    }

    g_pair_hook.installed = 1;
    return 1;
#endif
}

PERFOPT_API void perfopt_pair_hook_set_enabled(int32_t enabled) {
    __atomic_store_n(&g_pair_hook.hdr.enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

PERFOPT_API int32_t perfopt_pair_hook_is_installed(void) { return g_pair_hook.installed; }
PERFOPT_API int32_t perfopt_pair_hook_is_enabled(void) { return __atomic_load_n(&g_pair_hook.hdr.enabled, __ATOMIC_ACQUIRE); }

PERFOPT_API void perfopt_pair_hook_get_stats(uint64_t* out_hits, uint64_t* out_misses, uintptr_t* out_site) {
    if (out_hits != NULL) *out_hits = g_pair_hook.hits;
    if (out_misses != NULL) *out_misses = g_pair_hook.misses;
    if (out_site != NULL) *out_site = g_pair_hook.target_base;
}

PERFOPT_API void perfopt_pair_hook_get_cave(uintptr_t* out_stub_addr, uint32_t* out_stub_bytes) {
    if (out_stub_addr != NULL) *out_stub_addr = g_pair_hook.installed ? (uintptr_t)g_pair_hook.stub_page : 0u;
    if (out_stub_bytes != NULL) *out_stub_bytes = g_pair_hook.installed ? g_pair_hook.stub_bytes : 0u;
}

PERFOPT_API void perfopt_pair_hook_uninstall(void) {
#ifdef _WIN32
    if (!g_pair_hook.installed) return;
    __atomic_store_n(&g_pair_hook.hdr.enabled, 0, __ATOMIC_RELEASE);
    perfopt_unpatch_bytes_rw(g_pair_hook.target_base, g_pair_hook.orig_bytes, PAIR_PROLOGUE_LEN);
    g_pair_hook.target_base = 0;
    g_pair_hook.installed = 0;
    g_pair_hook.stub_bytes = 0;
    if (g_pair_hook.stub_page != NULL) {
        perfopt_free_executable_page(g_pair_hook.stub_page);
        g_pair_hook.stub_page = NULL;
    }
#endif
}
