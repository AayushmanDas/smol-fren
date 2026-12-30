#pragma once

#include <stdint.h>
#include <stddef.h>

// Optional top-left name tag (ALL CAPS, up to 8 chars; set "" to disable)
#ifndef SMOL_NAME
#define SMOL_NAME "BUYU"
#endif

// ============================================================================
// Compile-Time Hardware & Debug Switches
// ============================================================================
#define OLED_DRIVER_SH1106   1        // 1 = SH1106 (standard 1.3"), 0 = SSD1306
#define OLED_I2C_ADDR        0x3C     // 7-bit I2C address
#define OLED_I2C_CLOCK_HZ    400000UL // Bench test: 400000 -> 800000 -> 1000000

#ifndef SMOL_DEBUG
#define SMOL_DEBUG 0
#endif

#ifndef SMOL_FACTORY_RESET
#define SMOL_FACTORY_RESET 0  // Set to 1 and flash once to wipe NVS back to Day 1, then set back to 0
#endif

#if SMOL_DEBUG
#define DBG_PRINTF(...) Serial.printf(__VA_ARGS__)
#else
#define DBG_PRINTF(...) ((void)0)
#endif

// ============================================================================
// Pinout (Smol_Fren Rev 1.0 — ESP32-C3 SuperMini)
// ============================================================================
constexpr uint8_t PIN_VBAT_ADC = 0;   // ADC1_CH0: 1M/1M divider + 100nF
constexpr uint8_t PIN_TOUCH_L  = 3;   // WAKE1: Left TTP223 (RTC GPIO)
constexpr uint8_t PIN_TOUCH_R  = 4;   // WAKE2: Right TTP223 (RTC GPIO)
constexpr uint8_t PIN_I2C_SDA  = 8;   // OLED SDA (strapping pin, pulled HIGH)
constexpr uint8_t PIN_I2C_SCL  = 9;   // OLED SCL (strapping pin, pulled HIGH)

constexpr uint8_t PAD_LEFT     = 0;
constexpr uint8_t PAD_RIGHT    = 1;

// ============================================================================
// Display, Frame Scheduler & Anti-Burn-In
// ============================================================================
constexpr uint8_t  SCREEN_W           = 128;
constexpr uint8_t  SCREEN_H           = 64;
constexpr uint8_t  TILE_COLS          = SCREEN_W / 8; // 16
constexpr uint8_t  TILE_PAGES         = SCREEN_H / 8; // 8

constexpr uint32_t FRAME_MS_ACTIVE    = 33;     // ~30 FPS when springs/FX move
constexpr uint32_t FRAME_MS_SETTLED   = 70;     // ~14 FPS when settled
constexpr uint32_t FRAME_MS_CHARGING  = 50;     // 20 FPS cap while charging awake
constexpr float    DT_MAX_S           = 0.085f; // Clamp frame dt <= 85 ms
constexpr uint32_t BURNIN_SHIFT_MS    = 60000;  // Shift origin +-1 px every 60 s

// ============================================================================
// Battery ADC, Calibration & Charging Detection [BENCH]
// ============================================================================
constexpr uint8_t  VBAT_SAMPLES         = 16;      // Burst count (min/max dropped)
constexpr uint32_t VBAT_POLL_MS         = 2000;    // Sample every 2 s
constexpr float    VBAT_CAL_GAIN        = 0.9935f; // R1=0.988M, R2=1.001M
constexpr float    VBAT_CAL_OFFSET_MV   = 0.0f;    // [BENCH] Two-point offset (mV)
constexpr float    VBAT_EMA_ALPHA       = 0.12f;   // Display/SoC smoothing

constexpr float    VBAT_PLUG_STEP_MV    = 40.0f;   // +40 mV rise over 2-4 s -> PLUG
constexpr float    VBAT_UNPLUG_DROP_MV  = 40.0f;   // -40 mV drop over 2-4 s -> UNPLUG
constexpr float    VBAT_HUNGRY_ENTER_MV = 3640.0f; // < 3.64 V for 10 s -> HUNGRY (~10%)
constexpr float    VBAT_HUNGRY_EXIT_MV  = 3700.0f; // > 3.70 V -> clear HUNGRY
constexpr float    VBAT_WAKE_EMPTY_MV   = 3580.0f; // < 3.58 V -> wake_empty & sleep (~4%)
constexpr float    VBAT_CRITICAL_MV     = 3520.0f; // < 3.52 V (HT7333-1 dropout margin) -> critical_droop
constexpr uint32_t VBAT_HUNGRY_HOLD_MS  = 10000;   // Sustained low-V window
constexpr uint32_t VBAT_PLUG_GUARD_MS   = 60000;   // Suppress low-V after plug step

// ============================================================================
// Sleep Timeline, Contrast & Adaptive Bag Protection
// ============================================================================
constexpr uint32_t IDLE_DIM1_MS           = 5UL  * 60UL * 1000UL; // 5 min
constexpr uint32_t IDLE_DIM2_MS           = 10UL * 60UL * 1000UL; // 10 min
constexpr uint32_t SLEEP_TIMEOUT_MS       = 15UL * 60UL * 1000UL; // 15 min
constexpr uint32_t CHARGE_SLEEP_DELAY_MS  = 12000;                // 12 s after plug

constexpr uint8_t  CONTRAST_HIGH          = 180;
constexpr uint8_t  CONTRAST_MID           = 90;
constexpr uint8_t  CONTRAST_LOW           = 25;
constexpr uint8_t  CONTRAST_CHARGING      = 60;

constexpr uint32_t PAD_RELEASE_TIMEOUT_MS = 10000;                // Wait before sleep
constexpr uint64_t STUCK_PAD_SLEEP_US     = 600ULL * 1000000ULL;  // 10 min timer wake

constexpr uint8_t  WAKE_STRIKE_LIMIT      = 5;     // False wakes in 10 min
constexpr uint32_t WAKE_STRIKE_WINDOW_S   = 600;   // 10 min
constexpr uint32_t BAG_STRICT_DURATION_S  = 1800;  // 30 min strict fallback
constexpr uint32_t BAG_STRICT_HOLD_MS     = 250;
constexpr uint32_t BAG_STRICT_DTAP_MS     = 600;

// ============================================================================
// Touch Capture & Gesture Timing Windows
// ============================================================================
constexpr size_t   TOUCH_RING_SIZE        = 32;    // Power of 2
constexpr uint32_t TOUCH_DEBOUNCE_US      = 12000; // 12 ms ESD/charger filter

constexpr uint32_t TAP_MIN_MS             = 25;
constexpr uint32_t TAP_MAX_MS             = 350;
constexpr uint32_t CHORD_WIN_INIT_MS      = 150;
constexpr uint32_t CHORD_WIN_MIN_MS       = 120;
constexpr uint32_t CHORD_WIN_MAX_MS       = 220;
constexpr uint32_t DTAP_WIN_MS            = 350;
constexpr uint32_t DTAP_BOTH_WIN_MS       = 450;
constexpr uint32_t HOLD_SINGLE_MS         = 550;
constexpr uint32_t HOLD_BOTH_MS           = 650;
constexpr uint32_t SWIPE_FAST_MAX_MS      = 140;
constexpr uint32_t SWIPE_SLOW_MAX_MS      = 450;
constexpr uint32_t PET_COMBO_WIN_MS       = 3500;
constexpr uint8_t  PET_COMBO_COUNT        = 3;
constexpr uint32_t SPAM_WIN_MS            = 2200;
constexpr uint8_t  SPAM_TAPS_DEFAULT      = 5;
constexpr uint8_t  SPAM_TAPS_PLAYFUL      = 7;
constexpr uint32_t ECHO_SILENCE_MS        = 700;
constexpr uint8_t  ECHO_MIN_TAPS          = 3;
constexpr uint32_t CODE_TIMEOUT_MS        = 900;
constexpr uint8_t  CODE_MAX_TOKENS        = 8;
constexpr uint32_t LONG_HOLD_MS           = 5500;
constexpr uint32_t STUCK_HOLD_MS          = 10000;

// ============================================================================
// Brain: Mood Axes, Bond, Traits, Rarity & Seasonal Window
// ============================================================================
constexpr float    MOOD_HYSTERESIS_S      = 3.0f;
constexpr float    AFF_DECAY_PER_HR       = 0.02f;
constexpr float    AFF_SESSION_CAP        = 0.20f;
constexpr float    ANNOY_DECAY_PER_S      = 0.04f;
constexpr float    AROUSAL_TAU_S          = 30.0f;
constexpr float    ENERGY_DRAIN_PER_S     = 0.0012f;
constexpr float    BOREDOM_RISE_PER_S     = 0.004f;
constexpr float    SULK_MAX_DURATION_S    = 45.0f;
constexpr float    AFTERGLOW_DURATION_S   = 12.0f;

constexpr uint16_t BOND_DAILY_XP_CAP      = 200;
constexpr uint32_t BOND_THRESHOLDS[5]     = { 0, 150, 600, 1800, 4000 };
constexpr uint8_t  TRAIT_DEFAULT          = 128;
constexpr uint8_t  TRAIT_DAILY_MAX_DELTA  = 8;

constexpr float    TIER_MEAN_UNCOMMON_S   = 300.0f;   // 5 min
constexpr float    TIER_MEAN_RARE_S       = 2700.0f;  // 45 min
constexpr float    TIER_MEAN_ULTRA_S      = 18000.0f; // 5 hr
constexpr float    TIER_LOCKOUT_S         = 20.0f;
constexpr float    ULTRA_LOCKOUT_S        = 1800.0f;  // 30 min

constexpr uint8_t  XMAS_START_MONTH       = 12;
constexpr uint8_t  XMAS_START_DAY         = 20;
constexpr uint8_t  XMAS_END_MONTH         = 1;
constexpr uint8_t  XMAS_END_DAY           = 3;