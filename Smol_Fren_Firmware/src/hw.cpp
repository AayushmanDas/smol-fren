#include "hw.h"

#include <Arduino.h>
#include <Wire.h>
#include <string.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <esp_random.h>
#include <driver/gpio.h>

// ============================================================================
// Display Driver & Dirty-Tile Shadow Buffer
// ============================================================================
#if OLED_DRIVER_SH1106
static U8G2_SH1106_128X64_NONAME_F_HW_I2C g_u8g2(U8G2_R0, U8X8_PIN_NONE);
#else
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C g_u8g2(U8G2_R0, U8X8_PIN_NONE);
#endif

static uint8_t g_shadow_buf[SCREEN_W * TILE_PAGES]; // 1024 B shadow framebuffer
static uint8_t g_last_contrast = 0xFF;

// ============================================================================
// Lock-Free Touch ISR Ring Buffer (IRAM-safe)
// ============================================================================
static_assert((TOUCH_RING_SIZE & (TOUCH_RING_SIZE - 1)) == 0,
              "TOUCH_RING_SIZE must be a power of 2");
static constexpr uint8_t RING_MASK = TOUCH_RING_SIZE - 1;

static volatile TouchEdge g_ring[TOUCH_RING_SIZE];
static volatile uint8_t   g_ring_head = 0;
static volatile uint8_t   g_ring_tail = 0;

static inline void IRAM_ATTR push_edge_isr(uint8_t pad, gpio_num_t gpio) {
    uint8_t head = g_ring_head;
    uint8_t next = (head + 1) & RING_MASK;
    if (next == g_ring_tail) {
        return; // Buffer full, drop newest edge safely
    }
    g_ring[head].t_us  = (uint32_t)esp_timer_get_time();
    g_ring[head].pad   = pad;
    g_ring[head].level = (uint8_t)gpio_get_level(gpio);
    g_ring_head = next;
}

static void IRAM_ATTR isr_touch_left() {
    push_edge_isr(PAD_LEFT, (gpio_num_t)PIN_TOUCH_L);
}

static void IRAM_ATTR isr_touch_right() {
    push_edge_isr(PAD_RIGHT, (gpio_num_t)PIN_TOUCH_R);
}

// ============================================================================
// Battery Telemetry State & 14-Point Conservative 0.1C LiPo Curve
// ============================================================================
static BatteryState g_batt = { 3800.0f, 3800.0f, 50, false, false, false, 0 };
static bool         g_batt_inited     = false;
static uint32_t     g_last_batt_ms    = 0;
static uint32_t     g_hungry_since_ms = 0;
static float        g_raw_hist[2]     = { 3800.0f, 3800.0f }; // 2 s & 4 s raw baseline
static float        g_charge_peak_mv  = 0.0f;
static uint8_t      g_drop_confirm    = 0;

struct SocPoint {
    float   mv;
    uint8_t pct;
};

// Conservative ~0.1C pouch LiPo curve scaled for HT7333-1 (3.64 V = 10%, 3.52 V = 0%)
static constexpr SocPoint SOC_TABLE[] = {
    { 4140.0f, 100 },
    { 4080.0f,  90 },
    { 4020.0f,  80 },
    { 3960.0f,  70 },
    { 3900.0f,  60 },
    { 3855.0f,  50 },
    { 3815.0f,  40 },
    { 3785.0f,  32 },
    { 3755.0f,  25 },
    { 3715.0f,  18 },
    { 3675.0f,  13 },
    { 3640.0f,  10 },
    { 3580.0f,   4 },
    { 3520.0f,   0 }
};

static uint8_t mv_to_soc(float mv) {
    constexpr size_t N = sizeof(SOC_TABLE) / sizeof(SOC_TABLE[0]);
    if (mv >= SOC_TABLE[0].mv) return 100;
    if (mv <= SOC_TABLE[N - 1].mv) return 0;

    for (size_t i = 0; i < N - 1; ++i) {
        if (mv >= SOC_TABLE[i + 1].mv) {
            float span = SOC_TABLE[i].mv - SOC_TABLE[i + 1].mv;
            float frac = (mv - SOC_TABLE[i + 1].mv) / span;
            float pct  = SOC_TABLE[i + 1].pct +
                         frac * (SOC_TABLE[i].pct - SOC_TABLE[i + 1].pct);
            return (uint8_t)(pct + 0.5f);
        }
    }
    return 0;
}

static float sample_vbat_mv() {
    uint32_t sum  = 0;
    uint32_t vmin = 0xFFFFFFFFUL;
    uint32_t vmax = 0;

    for (uint8_t i = 0; i < VBAT_SAMPLES; ++i) {
        uint32_t mv = analogReadMilliVolts(PIN_VBAT_ADC);
        sum += mv;
        if (mv < vmin) vmin = mv;
        if (mv > vmax) vmax = mv;
    }

    // Drop min and max outliers, average remaining 14 samples
    float avg_adc_mv = (float)(sum - vmin - vmax) / (float)(VBAT_SAMPLES - 2);
    return VBAT_CAL_GAIN * (2.0f * avg_adc_mv) + VBAT_CAL_OFFSET_MV;
}

// ============================================================================
// Public Hardware API
// ============================================================================
void hw_init() {
    setCpuFrequencyMhz(80);

    Serial.begin(115200);
    Serial.setTxTimeoutMs(0); // Never stall on battery when USB-C is unplugged

    // ADC setup for 1M/1M divider on GPIO0
    analogReadResolution(12);
    analogSetPinAttenuation(PIN_VBAT_ADC, ADC_11db);

    // Touch pads: TTP223 outputs are push-pull active-HIGH
    pinMode(PIN_TOUCH_L, INPUT);
    pinMode(PIN_TOUCH_R, INPUT);
    attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_L), isr_touch_left, CHANGE);
    attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_R), isr_touch_right, CHANGE);

    // Hardware I2C & OLED init
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    Wire.setClock(OLED_I2C_CLOCK_HZ);

    g_u8g2.setI2CAddress(OLED_I2C_ADDR << 1);
    g_u8g2.begin();
    g_u8g2.setBusClock(OLED_I2C_CLOCK_HZ);
    g_u8g2.setPowerSave(0);
    hw_set_contrast(CONTRAST_HIGH);

    g_u8g2.clearBuffer();
    memset(g_shadow_buf, 0xFF, sizeof(g_shadow_buf)); // Force clean initial sync
    hw_flush_dirty_tiles(true);

    // Initial battery telemetry read so HUD is valid on frame 0
    hw_poll_battery(millis(), true);

    DBG_PRINTF("[HW] Init complete | VBAT=%.0fmV (%u%%) | I2C=%luHz\n",
               g_batt.ema_mv, g_batt.soc_pct, OLED_I2C_CLOCK_HZ);
}

U8G2& hw_u8g2() {
    return g_u8g2;
}

void hw_set_contrast(uint8_t contrast) {
    if (contrast != g_last_contrast) {
        g_u8g2.setContrast(contrast);
        g_last_contrast = contrast;
    }
}

void hw_display_power_save(bool enable) {
    g_u8g2.setPowerSave(enable ? 1 : 0);
}

void hw_flush_dirty_tiles(bool force_full) {
    uint8_t* fb = g_u8g2.getBufferPtr();

    if (force_full) {
        memcpy(g_shadow_buf, fb, sizeof(g_shadow_buf));
        g_u8g2.sendBuffer();
        return;
    }

    // Compare 8x8 tiles row-by-row (8 pages x 16 tiles) and coalesce horizontal spans
    for (uint8_t ty = 0; ty < TILE_PAGES; ++ty) {
        const uint16_t page_off = (uint16_t)ty * SCREEN_W;
        uint8_t tx = 0;

        while (tx < TILE_COLS) {
            uint16_t tile_off = page_off + (uint16_t)tx * 8;
            if (memcmp(&fb[tile_off], &g_shadow_buf[tile_off], 8) == 0) {
                ++tx;
                continue;
            }

            uint8_t span_start = tx;
            while (tx < TILE_COLS) {
                uint16_t off = page_off + (uint16_t)tx * 8;
                if (memcmp(&fb[off], &g_shadow_buf[off], 8) == 0) {
                    break;
                }
                memcpy(&g_shadow_buf[off], &fb[off], 8);
                ++tx;
            }

            uint8_t span_len = tx - span_start;
            g_u8g2.updateDisplayArea(span_start, ty, span_len, 1);
        }
    }
}

void hw_inject_wake_touch() {
    if (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_GPIO) {
        return;
    }
    uint64_t mask   = esp_sleep_get_gpio_wakeup_status();
    uint32_t now_us = (uint32_t)esp_timer_get_time();

    noInterrupts();
    g_ring_head = 0;
    g_ring_tail = 0;

    auto inject_if_still_down = [&](uint8_t pad, gpio_num_t gpio) {
        if (gpio_get_level(gpio) == 0) return; // Finger already lifted during boot
        uint8_t head = g_ring_head;
        uint8_t next = (head + 1) & RING_MASK;
        if (next != g_ring_tail) {
            g_ring[head].t_us  = now_us;
            g_ring[head].pad   = pad;
            g_ring[head].level = 1;
            g_ring_head = next;
        }
    };

    if (mask & (1ULL << PIN_TOUCH_L)) inject_if_still_down(PAD_LEFT,  (gpio_num_t)PIN_TOUCH_L);
    if (mask & (1ULL << PIN_TOUCH_R)) inject_if_still_down(PAD_RIGHT, (gpio_num_t)PIN_TOUCH_R);
    interrupts();
}

size_t hw_drain_touch_edges(TouchEdge* out_buf, size_t max_edges) {
    size_t count = 0;
    while (count < max_edges && g_ring_tail != g_ring_head) {
        uint8_t tail = g_ring_tail;
        out_buf[count].t_us  = g_ring[tail].t_us;
        out_buf[count].pad   = g_ring[tail].pad;
        out_buf[count].level = g_ring[tail].level;
        g_ring_tail = (tail + 1) & RING_MASK;
        ++count;
    }
    return count;
}

bool hw_read_pad_raw(uint8_t pad) {
    gpio_num_t pin = (pad == PAD_LEFT) ? (gpio_num_t)PIN_TOUCH_L
                                       : (gpio_num_t)PIN_TOUCH_R;
    return gpio_get_level(pin) != 0;
}

bool hw_wait_pads_released(uint32_t timeout_ms) {
    uint32_t start = millis();
    while (hw_read_pad_raw(PAD_LEFT) || hw_read_pad_raw(PAD_RIGHT)) {
        if (millis() - start >= timeout_ms) {
            return false; // Pad appears stuck or pressed inside pocket
        }
        delay(10);
    }
    return true;
}

void hw_restore_charge_state(bool was_charging, float prev_vbat_mv, uint32_t sleep_s) {
    if (prev_vbat_mv <= 0.0f) return;

    float now_mv   = g_batt.raw_mv;
    bool  charging = false;

    if (was_charging) {
        bool dropped     = (now_mv <= prev_vbat_mv - VBAT_UNPLUG_DROP_MV);
        bool likely_done = (sleep_s >= 5400UL && now_mv < 4135.0f);
        charging = !(dropped || likely_done);
    } else if ((now_mv - prev_vbat_mv) >= VBAT_PLUG_STEP_MV) {
        // Catch charger plugged in while the device was already asleep
        charging = true;
    }

    g_batt.is_charging = charging;
    if (charging) {
        uint32_t now_ms     = millis();
        g_batt.last_plug_ms = now_ms ? now_ms : 1;
        g_batt.is_hungry    = false;
        g_batt.is_critical  = false;
        g_hungry_since_ms   = 0;
        g_charge_peak_mv    = g_batt.ema_mv;
        DBG_PRINTF("[HW] Restored CHARGING (prev=%.0fmV -> now=%.0fmV, sleep=%lus)\n",
                   prev_vbat_mv, now_mv, (unsigned long)sleep_s);
    } else {
        g_charge_peak_mv = 0.0f;
    }
}

uint8_t hw_poll_battery(uint32_t now_ms, bool force) {
    if (!force && g_batt_inited && (now_ms - g_last_batt_ms < VBAT_POLL_MS)) {
        return BATT_EV_NONE;
    }
    g_last_batt_ms = now_ms;

    float   raw_mv = sample_vbat_mv();
    uint8_t events = BATT_EV_NONE;

    if (!g_batt_inited) {
        g_batt.raw_mv  = raw_mv;
        g_batt.ema_mv  = raw_mv;
        g_batt.soc_pct = mv_to_soc(raw_mv);
        g_raw_hist[0]  = raw_mv;
        g_raw_hist[1]  = raw_mv;
        g_drop_confirm = 0;
        g_batt_inited  = true;
    } else {
        // Detect plug/unplug strictly from 2-4 s raw voltage window (decoupled from EMA)
        float ref_low  = (g_raw_hist[0] < g_raw_hist[1]) ? g_raw_hist[0] : g_raw_hist[1];
        float ref_high = (g_raw_hist[0] > g_raw_hist[1]) ? g_raw_hist[0] : g_raw_hist[1];
        float rise_mv  = raw_mv - ref_low;
        float drop_mv  = ref_high - raw_mv;

        bool state_changed = false;

        if (!g_batt.is_charging && rise_mv >= VBAT_PLUG_STEP_MV) {
            g_batt.is_charging  = true;
            g_batt.last_plug_ms = now_ms ? now_ms : 1;
            g_batt.ema_mv       = raw_mv;
            g_charge_peak_mv    = raw_mv;
            g_raw_hist[0]       = raw_mv;
            g_raw_hist[1]       = raw_mv;
            g_drop_confirm      = 0;
            state_changed       = true;
            events |= BATT_EV_PLUG;
            DBG_PRINTF("[HW] Charger PLUG (+%.0fmV -> %.0fmV)\n", rise_mv, raw_mv);
        } else if (g_batt.is_charging && drop_mv >= VBAT_UNPLUG_DROP_MV) {
            g_batt.is_charging  = false;
            g_charge_peak_mv    = 0.0f;
            g_batt.ema_mv       = raw_mv;
            g_batt.soc_pct      = mv_to_soc(raw_mv);
            g_raw_hist[0]       = raw_mv;
            g_raw_hist[1]       = raw_mv;
            g_drop_confirm      = 0;
            state_changed       = true;
            events |= BATT_EV_UNPLUG;
            DBG_PRINTF("[HW] Charger UNPLUG (-%.0fmV -> %.0fmV)\n", drop_mv, raw_mv);
        }

        if (!state_changed) {
            g_raw_hist[1] = g_raw_hist[0];
            g_raw_hist[0] = raw_mv;
            g_batt.ema_mv += VBAT_EMA_ALPHA * (raw_mv - g_batt.ema_mv);

            // Long-sleep unplug fallback (armed only 10 s after plug/restore)
            if (g_batt.is_charging) {
                if (g_batt.ema_mv > g_charge_peak_mv) {
                    g_charge_peak_mv = g_batt.ema_mv;
                } else if (g_charge_peak_mv > 0.0f &&
                           (now_ms - g_batt.last_plug_ms) >= 10000UL &&
                           g_batt.ema_mv <= g_charge_peak_mv - 35.0f) {
                    DBG_PRINTF("[HW] Charge drift-unplug (peak=%.0fmV -> %.0fmV)\n",
                               g_charge_peak_mv, g_batt.ema_mv);
                    g_batt.is_charging = false;
                    g_charge_peak_mv   = 0.0f;
                    g_batt.ema_mv      = raw_mv;
                    g_batt.soc_pct     = mv_to_soc(raw_mv);
                    g_raw_hist[0]      = raw_mv;
                    g_raw_hist[1]      = raw_mv;
                    g_drop_confirm     = 0;
                    events |= BATT_EV_UNPLUG;
                }
            }
        }

        g_batt.raw_mv = raw_mv;

        // Monotonic-downward display SoC while discharging (zero 1% flicker)
        if (!g_batt.is_charging) {
            uint8_t calc_pct = mv_to_soc(g_batt.ema_mv);
            if (calc_pct == 0) {
                g_batt.soc_pct = 0;
                g_drop_confirm = 0;
            } else if (calc_pct < g_batt.soc_pct) {
                if (++g_drop_confirm >= 2) {
                    uint8_t step = (uint8_t)((g_batt.soc_pct - calc_pct >= 5) ? 2 : 1);
                    g_batt.soc_pct = (uint8_t)(g_batt.soc_pct - step);
                    g_drop_confirm = 0;
                }
            } else {
                g_drop_confirm = 0;
            }
        } else {
            g_batt.soc_pct = mv_to_soc(g_batt.ema_mv);
        }
    }

    bool plug_guard = (g_batt.last_plug_ms != 0) &&
                      (now_ms - g_batt.last_plug_ms < VBAT_PLUG_GUARD_MS);

    // Hungry hysteresis (< 3.64 V sustained 10 s, clear > 3.70 V or charging)
    if (g_batt.is_charging || g_batt.ema_mv > VBAT_HUNGRY_EXIT_MV) {
        g_batt.is_hungry  = false;
        g_hungry_since_ms = 0;
    } else if (!plug_guard && g_batt.ema_mv < VBAT_HUNGRY_ENTER_MV) {
        if (g_hungry_since_ms == 0) {
            g_hungry_since_ms = now_ms;
        } else if (!g_batt.is_hungry &&
                   (now_ms - g_hungry_since_ms >= VBAT_HUNGRY_HOLD_MS)) {
            g_batt.is_hungry = true;
            events |= BATT_EV_LOW;
        }
    } else if (!g_batt.is_hungry) {
        g_hungry_since_ms = 0;
    }

    // Critical low-voltage cutoff (< 3.52 V unplugged)
    bool crit = (!g_batt.is_charging && !plug_guard &&
                 g_batt.ema_mv < VBAT_CRITICAL_MV);
    if (crit && !g_batt.is_critical) {
        events |= BATT_EV_CRITICAL;
    }
    g_batt.is_critical = crit;

    return events;
}

const BatteryState& hw_battery()  { return g_batt; }
uint8_t hw_get_soc_percent()      { return g_batt.soc_pct; }
bool    hw_is_charging()          { return g_batt.is_charging; }
bool    hw_is_hungry()            { return g_batt.is_hungry; }
bool    hw_is_critical()          { return g_batt.is_critical; }

void hw_yield_until_next_frame(uint32_t frame_start_ms, uint32_t period_ms) {
    uint32_t elapsed = millis() - frame_start_ms;
    if (elapsed < period_ms) {
        delay(period_ms - elapsed);
    } else {
        yield();
    }
}

uint32_t hw_random32() {
    return esp_random();
}