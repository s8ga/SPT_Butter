#pragma once
#include "perfopt_simd.h"
#include "perfopt_internal.h"
#include "perfopt_patch_util.h"

/* Shared 512-slot open-addressed bot classification table (linear probe 16) for late-tick, trigger, and motion hooks. */
#define BOT_LATE_SLOTS         512u
#define BOT_LATE_MASK          (BOT_LATE_SLOTS - 1u)
#define BOT_LATE_PROBE_LEN     16u

typedef struct PerfOptVec3 {
    float x;
    float y;
    float z;
} PerfOptVec3;

/* Slot entry updated each frame with a monotonic generation counter to reject stale lookups. */
typedef struct BotOccludedSlot {
    uintptr_t player_ptr;
    uint32_t generation;
    uint8_t flags;
    uint8_t bucket;
    uint8_t pad[2];
} BotOccludedSlot;

const BotOccludedSlot* perfopt_bot_late_find_slot(uintptr_t player_ptr);
uint32_t perfopt_bot_late_get_frame(void);
void perfopt_bot_late_trig_on_clear(void);
void perfopt_bot_late_motion_on_clear(void);
