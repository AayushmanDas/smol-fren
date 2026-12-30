#pragma once

#include <stdint.h>
#include <stddef.h>
#include <U8g2lib.h>
#include "config.h"

struct TouchEdge {
    uint32_t t_us;
    uint8_t  pad;   // PAD_LEFT (0) or PAD_RIGHT (1)
    uint8_t  level; // 1 = pressed (HIGH), 0 = released (LOW)
};

// Bitmask returned by hw_poll_battery()
enum BatteryEventMask : uint8_t {
    BATT_EV_NONE     = 0,
    BATT_EV_PLUG     = 1 << 0,
    BATT_EV_UNPLUG   = 1 << 1,
    BATT_EV_LOW      = 1 << 2,
    BATT_EV_CRITICAL = 1 << 3
};

struct BatteryState {
    float    raw_mv;
    float    ema_mv;
    uint8_t  soc_pct;
    bool     is_charging;
    bool     is_hungry;
    bool     is_critical;
    uint32_t last_plug_ms;
};

// Lifecycle & Display
void        hw_init();
U8G2&       hw_u8g2();
void        hw_flush_dirty_tiles(bool force_full = false);
void        hw_set_contrast(uint8_t contrast);
void        hw_display_power_save(bool enable);

// Touch ISR Ring Buffer & Wake Synthesis
void        hw_inject_wake_touch();
size_t      hw_drain_touch_edges(TouchEdge* out_buf, size_t max_edges);
bool        hw_read_pad_raw(uint8_t pad);
bool        hw_wait_pads_released(uint32_t timeout_ms);

// Battery Telemetry & Charge Detection
void        hw_restore_charge_state(bool was_charging, float prev_vbat_mv, uint32_t sleep_s);
uint8_t     hw_poll_battery(uint32_t now_ms, bool force = false);
const BatteryState& hw_battery();
uint8_t     hw_get_soc_percent();
bool        hw_is_charging();
bool        hw_is_hungry();
bool        hw_is_critical();

// Timing & RNG
void        hw_yield_until_next_frame(uint32_t frame_start_ms, uint32_t period_ms);
uint32_t    hw_random32();