#pragma once

#include <stdint.h>
#include <stddef.h>
#include "config.h"
#include "content.h"
#include "gestures.h"

// ============================================================================
// Versioned CRC16 Persistence Blob (Stored in NVS by main.cpp, §2.7)
// ============================================================================
constexpr uint16_t SAVE_MAGIC   = 0x5F46; // "_F"
constexpr uint8_t  SAVE_VERSION = 2;

enum SaveFlags : uint8_t {
    SAVE_FLAG_NONE            = 0,
    SAVE_FLAG_FIRST_BOOT_DONE = 1 << 0,
    SAVE_FLAG_BAG_STRICT_MODE = 1 << 1
};

struct __attribute__((packed)) SaveBlob {
    uint16_t magic;
    uint8_t  ver;
    uint8_t  flags;
    uint32_t bondXP;
    uint32_t totalPets;
    uint32_t totalWakeups;
    uint32_t lastKnownEpoch;
    uint32_t lastSleepEpoch;
    uint16_t xpToday;
    uint32_t xpDayIndex;
    uint8_t  affection_q8;   // 0..255 -> 0.0..1.0
    uint8_t  traitCuddly;    // 0..255 (default 128)
    uint8_t  traitPlayful;   // 0..255 (default 128)
    uint8_t  traitSassy;     // 0..255 (default 128)
    uint16_t tierClock[3];   // Awake seconds since last U / R / X
    uint8_t  seen[32];       // 256 behavior-seen bits (0..254 active, 255 = BHV_NONE)
    uint16_t crc16;
};

// ============================================================================
// Clip Request & Telemetry Snapshot (Used by main.cpp and native simulator)
// ============================================================================
struct ClipRequest {
    const Clip* clip;
    BehaviorId  id;
    bool        mirror;
    uint8_t     prio;
    bool        non_int;
};

struct BrainSnapshot {
    float   affection;
    float   annoyance;
    float   arousal;
    float   energy;
    float   boredom;
    MoodId  mood;
    uint8_t bond_level;
    uint32_t bond_xp;
    uint8_t trait_cuddly;
    uint8_t trait_playful;
    uint8_t trait_sassy;
    uint8_t arc_id;
    uint8_t arc_state;
    float   sulk_timer_s;
    uint32_t sec_since_touch;
    uint32_t sec_awake;
};

// ============================================================================
// Brain Public API (100% Hardware-Independent for Native Simulation)
// ============================================================================
void     brain_init(uint32_t rng_seed);
uint16_t brain_crc16(const uint8_t* data, size_t len);
bool     brain_load_blob(const SaveBlob* blob, uint32_t now_epoch);
void     brain_export_blob(SaveBlob& out_blob, uint32_t now_epoch, uint32_t sleep_epoch);
bool     brain_is_save_dirty();
void     brain_mark_saved();

// Lifecycle & Event Inputs
void brain_on_wake(uint8_t wake_pad, float vbat_mv, bool is_charging,
                   uint32_t now_epoch, uint32_t now_ms);
void brain_on_gesture(const GestureEvent& ev, const EchoPattern* echo_pat, uint32_t now_ms);
void brain_on_battery(uint8_t batt_ev_mask, float vbat_mv,
                      bool is_charging, bool is_hungry, uint32_t now_ms);
void brain_on_clip_end(uint32_t now_ms);
void brain_tick(float dt_s, uint32_t now_ms, uint32_t now_epoch);

// Outputs to Face & Main Loop
bool        brain_has_clip_request();
ClipRequest brain_take_clip_request();
BasePose    brain_current_base_pose();
GazeMode    brain_gaze_mode(int8_t& out_swipe_x);

MoodId      brain_mood();
uint8_t     brain_bond_level();
float       brain_energy();
bool        brain_is_xmas_season();
bool        brain_is_playful_spam();
bool        brain_wants_sleep();
bool        brain_wants_belly_overlay(uint8_t& out_bond_level);
uint8_t     brain_target_contrast(bool is_charging);
bool        brain_had_valid_gesture();

// Simulator & Debug Introspection
BrainSnapshot brain_snapshot();
uint32_t      brain_seen_count();