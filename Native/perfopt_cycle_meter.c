#define PERFOPT_BUILD_DLL
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

/* Records per-tick QueryThreadCycleTime + QPC elapsed microseconds in a 32768-entry power-of-two ring buffer. */
#define PERFOPT_CYCLE_RING_CAP 32768u
#define PERFOPT_CYCLE_RING_MASK (PERFOPT_CYCLE_RING_CAP - 1u)

typedef struct CycleSample {
    int32_t frame;
    int32_t phase_tag;
    uint64_t on_cpu_cycles;
    uint32_t wall_us;
} CycleSample;

static CycleSample g_ring[PERFOPT_CYCLE_RING_CAP];
static uint32_t g_write_idx = 0u;
static uint8_t g_has_prev = 0u;
static uint64_t g_prev_cycles = 0u;
static int64_t g_prev_qpc = 0;
static int64_t g_qpc_freq = 0;

static uint64_t g_total_frames = 0u;
static uint64_t g_total_cycles = 0u;
static uint64_t g_max_cycles = 0u;
static uint64_t g_last_cycles = 0u;

PERFOPT_API void perfopt_cycle_meter_reset(void) {
    g_write_idx = 0u;
    g_has_prev = 0u;
    g_prev_cycles = 0u;
    g_prev_qpc = 0;
    g_total_frames = 0u;
    g_total_cycles = 0u;
    g_max_cycles = 0u;
    g_last_cycles = 0u;
}

PERFOPT_API void perfopt_cycle_meter_tick(int32_t frame, int32_t phase_tag) {
#ifdef _WIN32
    ULONG64 cur_cyc = 0;
    LARGE_INTEGER cur_qpc;
    cur_qpc.QuadPart = 0;
    if (g_qpc_freq <= 0) {
        LARGE_INTEGER f;
        f.QuadPart = 0;
        QueryPerformanceFrequency(&f);
        g_qpc_freq = f.QuadPart;
    }
    if (!QueryThreadCycleTime(GetCurrentThread(), &cur_cyc)) {
        return;
    }
    QueryPerformanceCounter(&cur_qpc);

    if (!g_has_prev) {
        g_prev_cycles = (uint64_t)cur_cyc;
        g_prev_qpc = cur_qpc.QuadPart;
        g_has_prev = 1u;
        return;
    }

    const uint64_t dc = ((uint64_t)cur_cyc >= g_prev_cycles) ? ((uint64_t)cur_cyc - g_prev_cycles) : 0u;
    const uint64_t dq = (cur_qpc.QuadPart >= g_prev_qpc) ? (uint64_t)(cur_qpc.QuadPart - g_prev_qpc) : 0u;
    const uint32_t wall_us = (g_qpc_freq > 0) ? (uint32_t)((dq * 1000000ULL) / (uint64_t)g_qpc_freq) : 0u;

    g_prev_cycles = (uint64_t)cur_cyc;
    g_prev_qpc = cur_qpc.QuadPart;

    CycleSample* slot = &g_ring[g_write_idx & PERFOPT_CYCLE_RING_MASK];
    slot->frame = frame;
    slot->phase_tag = phase_tag;
    slot->on_cpu_cycles = dc;
    slot->wall_us = wall_us;
    ++g_write_idx;

    ++g_total_frames;
    g_total_cycles += dc;
    g_last_cycles = dc;
    if (dc > g_max_cycles) {
        g_max_cycles = dc;
    }
#else
    (void)frame;
    (void)phase_tag;
#endif
}

PERFOPT_API void perfopt_cycle_meter_get_summary(
    uint64_t* out_frames,
    uint64_t* out_total_cycles,
    uint64_t* out_max_cycles,
    uint64_t* out_last_cycles)
{
    if (out_frames != NULL) *out_frames = g_total_frames;
    if (out_total_cycles != NULL) *out_total_cycles = g_total_cycles;
    if (out_max_cycles != NULL) *out_max_cycles = g_max_cycles;
    if (out_last_cycles != NULL) *out_last_cycles = g_last_cycles;
}

PERFOPT_API int32_t perfopt_cycle_meter_dump_csv(const char* utf8_path) {
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return -1;
    }

    FILE* fp = NULL;
#ifdef _WIN32
    wchar_t wpath[1024];
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, wpath, (int)(sizeof(wpath) / sizeof(wpath[0])));
    if (wlen > 0) {
        fp = _wfopen(wpath, L"wb");
    }
    if (fp == NULL) {
        fp = fopen(utf8_path, "wb");
    }
#else
    fp = fopen(utf8_path, "wb");
#endif
    if (fp == NULL) {
        return -1;
    }

    fprintf(fp, "frame,phase_tag,on_cpu_cycles,on_cpu_mcycles,wall_us\n");
    const uint32_t start = (g_write_idx > PERFOPT_CYCLE_RING_CAP) ? (g_write_idx - PERFOPT_CYCLE_RING_CAP) : 0u;
    int32_t written = 0;
    for (uint32_t i = start; i < g_write_idx; ++i) {
        const CycleSample* s = &g_ring[i & PERFOPT_CYCLE_RING_MASK];
        const double mcycles = (double)s->on_cpu_cycles / 1000000.0;
        fprintf(fp, "%d,%d,%llu,%.4f,%u\n",
            s->frame,
            s->phase_tag,
            (unsigned long long)s->on_cpu_cycles,
            mcycles,
            s->wall_us);
        ++written;
    }
    fclose(fp);
    return written;
}

/* Central monotonic microsecond clock + Shadow-Verify diagnostic auditor (`Track 1.2 & Track 4`). */
static uint32_t g_wall_clock_active = 0u;
static uint64_t g_clock_us = PERFOPT_CLOCK_ORIGIN_US;
static uint32_t g_dt_us = (uint32_t)PERFOPT_FRAME_REF_US;

uint32_t g_perfopt_shadow_thresh = 0u;
static uint32_t g_shadow_rng = 0x13572468u;
static uint64_t g_shadow_samples = 0u;
static uint64_t g_shadow_bool_mismatches = 0u;
static uint32_t g_shadow_max_err_um = 0u;
#define SHADOW_HIST_BINS 256u
static uint64_t g_shadow_hist_bins[SHADOW_HIST_BINS];

uint32_t perfopt_clock_is_active(void) {
    return __atomic_load_n(&g_wall_clock_active, __ATOMIC_ACQUIRE);
}

uint64_t perfopt_effective_clock_us(int32_t local_frame) {
    if (__atomic_load_n(&g_wall_clock_active, __ATOMIC_ACQUIRE) != 0u) {
        return __atomic_load_n(&g_clock_us, __ATOMIC_RELAXED);
    }
    return PERFOPT_CLOCK_ORIGIN_US + (uint64_t)(int64_t)local_frame * PERFOPT_FRAME_REF_US;
}

uint32_t perfopt_effective_dt_us(void) {
    if (__atomic_load_n(&g_wall_clock_active, __ATOMIC_ACQUIRE) != 0u) {
        return __atomic_load_n(&g_dt_us, __ATOMIC_RELAXED);
    }
    return (uint32_t)PERFOPT_FRAME_REF_US;
}

PERFOPT_API void perfopt_driver_begin_frame_ex(int32_t frame, uint32_t dt_us) {
    if (dt_us == 0u) {
        __atomic_store_n(&g_dt_us, 0u, __ATOMIC_RELAXED);
    } else {
        if (dt_us < 250u) dt_us = 250u;
        if (dt_us > 100000u) dt_us = 100000u;
        __atomic_store_n(&g_dt_us, dt_us, __ATOMIC_RELAXED);
        __atomic_add_fetch(&g_clock_us, (uint64_t)dt_us, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&g_wall_clock_active, 1u, __ATOMIC_RELEASE);

    perfopt_scc_ground_set_frame(frame);
    perfopt_bot_ray_set_frame(frame);
    perfopt_overlap_set_frame(frame);
    perfopt_ground_ray_set_frame(frame);
    perfopt_ff_hook_set_frame(frame);
    perfopt_ovln_hook_set_frame(frame);
    perfopt_audio_hook_set_frame((uint32_t)frame);
    perfopt_audio_pos_hook_set_frame((uint32_t)frame);
    perfopt_bot_late_set_frame((uint32_t)frame);
    perfopt_unity_anim_filter_set_frame((uint32_t)frame);
}

PERFOPT_API void perfopt_driver_begin_frame(int32_t frame) {
    perfopt_driver_begin_frame_ex(frame, (uint32_t)PERFOPT_FRAME_REF_US);
}

PERFOPT_API void perfopt_driver_reset_clock(void) {
    __atomic_store_n(&g_wall_clock_active, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_clock_us, PERFOPT_CLOCK_ORIGIN_US, __ATOMIC_RELAXED);
    __atomic_store_n(&g_dt_us, (uint32_t)PERFOPT_FRAME_REF_US, __ATOMIC_RELAXED);
}

PERFOPT_API uint64_t perfopt_driver_get_clock_us(void) {
    return __atomic_load_n(&g_clock_us, __ATOMIC_RELAXED);
}

int perfopt_shadow_should_sample_slow(void) {
    const uint32_t th = __atomic_load_n(&g_perfopt_shadow_thresh, __ATOMIC_RELAXED);
    if (th == 0u) return 0;
    if (th >= 65536u) return 1;
    uint32_t x = g_shadow_rng;
    if (x == 0u) x = 0x13572468u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_shadow_rng = x;
    return ((x & 0xFFFFu) < th) ? 1 : 0;
}

void perfopt_shadow_record_ray(int bool_mismatch, float err_mm) {
    __atomic_add_fetch(&g_shadow_samples, 1u, __ATOMIC_RELAXED);
    if (bool_mismatch) {
        __atomic_add_fetch(&g_shadow_bool_mismatches, 1u, __ATOMIC_RELAXED);
    }
    if (err_mm >= 0.0f) {
        uint32_t um = (err_mm >= 4000000.0f) ? 4000000000u : (uint32_t)(err_mm * 1000.0f + 0.5f);
        uint32_t prev = __atomic_load_n(&g_shadow_max_err_um, __ATOMIC_RELAXED);
        while (um > prev) {
            if (__atomic_compare_exchange_n(&g_shadow_max_err_um, &prev, um, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                break;
            }
        }
        uint32_t bin = (uint32_t)(err_mm * 0.5f); /* 2 mm bins covering 0..510 mm */
        if (bin >= SHADOW_HIST_BINS) bin = SHADOW_HIST_BINS - 1u;
        __atomic_add_fetch(&g_shadow_hist_bins[bin], 1u, __ATOMIC_RELAXED);
    }
}

void perfopt_shadow_record_overlap(int mismatch) {
    __atomic_add_fetch(&g_shadow_samples, 1u, __ATOMIC_RELAXED);
    if (mismatch) {
        __atomic_add_fetch(&g_shadow_bool_mismatches, 1u, __ATOMIC_RELAXED);
    }
    __atomic_add_fetch(&g_shadow_hist_bins[0], 1u, __ATOMIC_RELAXED);
}

PERFOPT_API void perfopt_shadow_verify_set_rate(float rate) {
    if (!(rate > 0.0f)) {
        __atomic_store_n(&g_perfopt_shadow_thresh, 0u, __ATOMIC_RELEASE);
        return;
    }
    if (rate >= 1.0f) {
        __atomic_store_n(&g_perfopt_shadow_thresh, 65536u, __ATOMIC_RELEASE);
        return;
    }
    uint32_t th = (uint32_t)(rate * 65536.0f + 0.5f);
    if (th < 1u) th = 1u;
    if (th > 65536u) th = 65536u;
    __atomic_store_n(&g_perfopt_shadow_thresh, th, __ATOMIC_RELEASE);
}

PERFOPT_API float perfopt_shadow_verify_get_rate(void) {
    return (float)__atomic_load_n(&g_perfopt_shadow_thresh, __ATOMIC_ACQUIRE) / 65536.0f;
}

PERFOPT_API void perfopt_shadow_verify_reset(void) {
    __atomic_store_n(&g_shadow_samples, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_shadow_bool_mismatches, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_shadow_max_err_um, 0u, __ATOMIC_RELAXED);
    memset(g_shadow_hist_bins, 0, sizeof(g_shadow_hist_bins));
}

PERFOPT_API void perfopt_shadow_verify_get_stats(
    uint64_t* out_samples,
    uint64_t* out_bool_mismatches,
    float* out_max_err_mm,
    float* out_p99_err_mm)
{
    const uint64_t samples = __atomic_load_n(&g_shadow_samples, __ATOMIC_RELAXED);
    const uint64_t mm = __atomic_load_n(&g_shadow_bool_mismatches, __ATOMIC_RELAXED);
    const uint32_t max_um = __atomic_load_n(&g_shadow_max_err_um, __ATOMIC_RELAXED);
    if (out_samples != NULL) *out_samples = samples;
    if (out_bool_mismatches != NULL) *out_bool_mismatches = mm;
    if (out_max_err_mm != NULL) *out_max_err_mm = (float)max_um / 1000.0f;
    if (out_p99_err_mm != NULL) {
        if (samples == 0u) {
            *out_p99_err_mm = 0.0f;
        } else {
            uint64_t target = (samples * 99u + 99u) / 100u;
            if (target < 1u) target = 1u;
            uint64_t cum = 0u;
            uint32_t p99_bin = 0u;
            for (uint32_t b = 0u; b < SHADOW_HIST_BINS; ++b) {
                cum += __atomic_load_n(&g_shadow_hist_bins[b], __ATOMIC_RELAXED);
                if (cum >= target) {
                    p99_bin = b;
                    break;
                }
            }
            *out_p99_err_mm = (float)(p99_bin * 2u);
        }
    }
}
