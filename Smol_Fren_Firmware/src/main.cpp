#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_bt.h>
#include <esp_sleep.h>
#include <sys/time.h>
#include <time.h>
#include <string.h>
#include <esp_task_wdt.h>

#include "config.h"
#include "hw.h"
#include "face.h"
#include "gestures.h"
#include "content.h"
#include "brain.h"

// ============================================================================
// RTC-Retained State Across Deep Sleep (§2.7 & §2.8.3)
// ============================================================================
constexpr uint32_t RTC_STATE_MAGIC = 0x5F465255UL;

struct RtcHotState {
    uint32_t magic;
    uint32_t last_sleep_epoch;
    uint8_t  wake_strikes;
    uint32_t strike_window_epoch;
    uint32_t bag_strict_until_epoch;
    uint8_t  affection_q8;
    uint8_t  was_charging;
    uint16_t last_vbat_mv;
};

RTC_DATA_ATTR static RtcHotState g_rtc = {};

// ============================================================================
// Runtime & Persistence State
// ============================================================================
static Preferences g_prefs;
static uint16_t    g_last_nvs_crc   = 0;
static uint32_t    g_last_loop_ms   = 0;
static uint32_t    g_last_save_ms   = 0;
static uint8_t     g_last_bond_lvl  = 1;
static bool        g_woke_by_gpio   = false;

static constexpr uint32_t PERIODIC_SAVE_MS = 5UL * 60UL * 1000UL; // 5 min

// ============================================================================
// Compile-Time Fallback Clock Seeder (__DATE__ / __TIME__)
// ============================================================================
static uint32_t parse_build_epoch() {
    static const char* MONTHS = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char m_str[4] = { __DATE__[0], __DATE__[1], __DATE__[2], '\0' };
    const char* p = strstr(MONTHS, m_str);
    int month = p ? (int)((p - MONTHS) / 3) + 1 : 12;
    int day   = atoi(__DATE__ + 4);
    int year  = atoi(__DATE__ + 7);
    int hour  = atoi(__TIME__ + 0);
    int min   = atoi(__TIME__ + 3);
    int sec   = atoi(__TIME__ + 6);

    struct tm t = {};
    t.tm_year = year - 1900;
    t.tm_mon  = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min  = min;
    t.tm_sec  = sec;
    time_t ep = mktime(&t);
    return (ep > 1700000000L) ? (uint32_t)ep : 1766232000UL; // Fallback: Dec 20
}

static void set_system_epoch(uint32_t epoch) {
    struct timeval tv = { (time_t)epoch, 0 };
    settimeofday(&tv, nullptr);
}

static uint32_t get_epoch_now() {
    time_t now = time(nullptr);
    return (now > 0) ? (uint32_t)now : 0;
}

// ============================================================================
// NVS SaveBlob Load & CRC-Guarded Write (§2.7)
// ============================================================================
static bool nvs_load_blob(SaveBlob& out_blob) {
    if (!g_prefs.begin("smol_fren", true)) return false;
    size_t len = g_prefs.getBytes("blob", &out_blob, sizeof(SaveBlob));
    g_prefs.end();
    if (len != sizeof(SaveBlob)) return false;
    g_last_nvs_crc = out_blob.crc16;
    return true;
}

static void nvs_save_if_dirty(uint32_t now_epoch, uint32_t sleep_epoch, bool force = false) {
    if (!force && !brain_is_save_dirty()) return;

    SaveBlob blob = {};
    brain_export_blob(blob, now_epoch, sleep_epoch);
    if (!force && blob.crc16 == g_last_nvs_crc) {
        brain_mark_saved();
        return;
    }

    if (g_prefs.begin("smol_fren", false)) {
        g_prefs.putBytes("blob", &blob, sizeof(SaveBlob));
        g_prefs.end();
        g_last_nvs_crc = blob.crc16;
        brain_mark_saved();
        DBG_PRINTF("[NVS] Saved blob (bondXP=%lu, pets=%lu, crc=0x%04X)\n",
                   (unsigned long)blob.bondXP,
                   (unsigned long)blob.totalPets,
                   (unsigned)blob.crc16);
    }
}

// ============================================================================
// Silent Adaptive Bag-Wake Confirmation Gate (§2.8.3)
// Only runs if >= 5 empty wakes occurred within 10 min; otherwise instant wake.
// ============================================================================
static bool confirm_strict_bag_wake() {
    pinMode(PIN_TOUCH_L, INPUT);
    pinMode(PIN_TOUCH_R, INPUT);

    uint32_t start = millis();
    uint32_t held_since = start;
    bool prev_any = (digitalRead(PIN_TOUCH_L) || digitalRead(PIN_TOUCH_R));
    uint8_t rises = prev_any ? 1 : 0;

    while ((millis() - start) < BAG_STRICT_DTAP_MS) {
        bool any = (digitalRead(PIN_TOUCH_L) || digitalRead(PIN_TOUCH_R));
        uint32_t now = millis();

        if (any && !prev_any) {
            held_since = now;
            if (++rises >= 2) return true; // Confirmed double-tap
        }
        if (any && (now - held_since) >= BAG_STRICT_HOLD_MS) {
            return true; // Confirmed >= 250 ms hold
        }
        prev_any = any;
        delay(5);
    }
    return false;
}

static void sleep_immediately_raw() {
    bool stuck = !hw_wait_pads_released(PAD_RELEASE_TIMEOUT_MS);
    if (stuck) {
        esp_sleep_enable_timer_wakeup(STUCK_PAD_SLEEP_US);
    } else {
        esp_deep_sleep_enable_gpio_wakeup((1ULL << PIN_TOUCH_L) | (1ULL << PIN_TOUCH_R),
                                          ESP_GPIO_WAKEUP_GPIO_HIGH);
    }
    esp_deep_sleep_start();
}

// ============================================================================
// Graceful Deep Sleep Entry (§2.8.2)
// ============================================================================
static void enter_deep_sleep() {
    uint32_t now_epoch = get_epoch_now();

    // Update adaptive bag-protection strike counter
    if (g_woke_by_gpio && !hw_is_charging() && !hw_is_critical() &&
        hw_battery().ema_mv >= VBAT_WAKE_EMPTY_MV) {
        if (brain_had_valid_gesture()) {
            g_rtc.wake_strikes = 0;
        } else {
            if (g_rtc.strike_window_epoch == 0 ||
                (now_epoch > g_rtc.strike_window_epoch &&
                 (now_epoch - g_rtc.strike_window_epoch) > WAKE_STRIKE_WINDOW_S)) {
                g_rtc.strike_window_epoch = now_epoch;
                g_rtc.wake_strikes        = 1;
            } else {
                ++g_rtc.wake_strikes;
            }
            if (g_rtc.wake_strikes >= WAKE_STRIKE_LIMIT) {
                g_rtc.bag_strict_until_epoch = now_epoch + BAG_STRICT_DURATION_S;
                g_rtc.wake_strikes           = 0;
                DBG_PRINTF("[PWR] Bag strict mode armed for 30 min\n");
            }
        }
    }

    // Mirror hot fields to RTC and flush NVS if changed
    g_rtc.magic            = RTC_STATE_MAGIC;
    g_rtc.last_sleep_epoch = now_epoch;
    g_rtc.affection_q8     = (uint8_t)(brain_snapshot().affection * 255.0f + 0.5f);
    g_rtc.was_charging     = hw_is_charging() ? 1 : 0;
    g_rtc.last_vbat_mv     = (uint16_t)(hw_battery().raw_mv + 0.5f);
    nvs_save_if_dirty(now_epoch, now_epoch, false);

    // Put OLED into ~10 uA sleep mode
    hw_display_power_save(true);

    esp_task_wdt_delete(nullptr);

    // Wait for pads to go LOW so active-HIGH wake doesn't re-trigger immediately
    bool stuck = !hw_wait_pads_released(PAD_RELEASE_TIMEOUT_MS);
    if (stuck) {
        DBG_PRINTF("[PWR] Pad stuck HIGH -> 10 min timer sleep\n");
        esp_sleep_enable_timer_wakeup(STUCK_PAD_SLEEP_US);
    } else {
        esp_deep_sleep_enable_gpio_wakeup((1ULL << PIN_TOUCH_L) | (1ULL << PIN_TOUCH_R),
                                          ESP_GPIO_WAKEUP_GPIO_HIGH);
    }

    DBG_PRINTF("[PWR] Entering deep sleep\n");
    esp_deep_sleep_start();
}

// ============================================================================
// Arduino setup() — Wake Router & Initialization
// ============================================================================
void setup() {
    // Permanently disable radios before anything else to cap peak current < 55 mA
    WiFi.mode(WIFI_OFF);
    btStop();

    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    g_woke_by_gpio = (cause == ESP_SLEEP_WAKEUP_GPIO);

    if (g_rtc.magic != RTC_STATE_MAGIC) {
        memset(&g_rtc, 0, sizeof(g_rtc));
        g_rtc.magic = RTC_STATE_MAGIC;
    }

    // If adaptive bag-strict mode is active, verify touch BEFORE waking OLED
    uint32_t rtc_now = get_epoch_now();
    if (g_woke_by_gpio && g_rtc.bag_strict_until_epoch > 0 &&
        rtc_now < g_rtc.bag_strict_until_epoch) {
        if (!confirm_strict_bag_wake()) {
            sleep_immediately_raw();
        }
    }

    // Determine waking pad before attaching interrupts
    uint8_t wake_pad = PAD_LEFT;
    if (g_woke_by_gpio) {
        uint64_t mask = esp_sleep_get_gpio_wakeup_status();
        if (mask & (1ULL << PIN_TOUCH_R)) wake_pad = PAD_RIGHT;
    }

    #if SMOL_FACTORY_RESET
    memset(&g_rtc, 0, sizeof(g_rtc));
    g_rtc.magic = RTC_STATE_MAGIC;
    if (g_prefs.begin("smol_fren", false)) {
        g_prefs.clear();
        g_prefs.end();
    }
    #endif

    // Bring up display, ADC, and touch ISRs
    hw_init();
    face_init();
    gestures_init();
    brain_init(hw_random32());

    // Restore NVS blob and repair clock after full power loss
    SaveBlob blob = {};
    bool has_blob = nvs_load_blob(blob);
    uint32_t now_epoch = get_epoch_now();
    if (now_epoch < 1700000000UL) {
        if (has_blob && blob.lastKnownEpoch >= 1700000000UL) {
            now_epoch = blob.lastKnownEpoch;
        } else {
            now_epoch = parse_build_epoch();
        }
        set_system_epoch(now_epoch);
    }

    if (has_blob) {
        uint16_t calc_crc = brain_crc16((const uint8_t*)&blob, sizeof(SaveBlob) - sizeof(uint16_t));
        if (blob.magic == SAVE_MAGIC && blob.ver == SAVE_VERSION && calc_crc == blob.crc16) {
            if (g_rtc.last_sleep_epoch > blob.lastSleepEpoch) {
                blob.lastSleepEpoch = g_rtc.last_sleep_epoch;
                blob.crc16 = brain_crc16((const uint8_t*)&blob, sizeof(SaveBlob) - sizeof(uint16_t));
            }
            brain_load_blob(&blob, now_epoch);
        }
    }

    g_last_bond_lvl = brain_bond_level();

    // Synthesize the waking press edge so the initial touch isn't lost (§2.4.1)
    if (g_woke_by_gpio) {
        hw_inject_wake_touch();
        face_trigger_anticipation(wake_pad);
    }

    // Restore charging state across deep sleep before wake cascade runs
    if ((cause == ESP_SLEEP_WAKEUP_GPIO || cause == ESP_SLEEP_WAKEUP_TIMER) &&
        g_rtc.last_vbat_mv > 0) {
        uint32_t sleep_s = (g_rtc.last_sleep_epoch > 0 && now_epoch > g_rtc.last_sleep_epoch)
                               ? (now_epoch - g_rtc.last_sleep_epoch)
                               : 0;
        hw_restore_charge_state(g_rtc.was_charging != 0, (float)g_rtc.last_vbat_mv, sleep_s);
    }

    // Fire context-aware Wake Cascade (§2.6.11)
    const BatteryState& bs = hw_battery();
    brain_on_wake(wake_pad, bs.ema_mv, bs.is_charging, now_epoch, millis());

    if (brain_has_clip_request()) {
        ClipRequest req = brain_take_clip_request();
        face_play_clip(req.clip, req.mirror);
    }

    g_last_loop_ms = millis();
    g_last_save_ms = g_last_loop_ms;

    // Arm 5-second hardware Task Watchdog for automatic recovery if loop() ever stalls
#if ESP_IDF_VERSION_MAJOR >= 5
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms     = 5000,
        .idle_core_mask = 0,
        .trigger_panic  = true
    };
    if (esp_task_wdt_reconfigure(&wdt_cfg) == ESP_ERR_INVALID_STATE) {
        esp_task_wdt_init(&wdt_cfg);
    }
#else
    esp_task_wdt_init(5, true);
#endif
    esp_task_wdt_add(nullptr);
}

// ============================================================================
// Arduino loop() — Deterministic 30 FPS / 14 FPS Adaptive Pipeline (§2.8.6)
// ============================================================================
void loop() {
    esp_task_wdt_reset();
    uint32_t frame_start = millis();
    float dt_s = (float)(frame_start - g_last_loop_ms) * 0.001f;
    if (dt_s < 0.001f) dt_s = 0.001f;
    if (dt_s > DT_MAX_S) dt_s = DT_MAX_S;
    g_last_loop_ms = frame_start;

    uint32_t now_epoch = get_epoch_now();

    // 1. Battery polling & charge-step detection
    uint8_t batt_ev = hw_poll_battery(frame_start, false);
    const BatteryState& bs = hw_battery();
    if (batt_ev != BATT_EV_NONE) {
        brain_on_battery(batt_ev, bs.ema_mv, bs.is_charging, bs.is_hungry, frame_start);
    }

    // 2. Drain hardware ISR touch edges into gesture FSM
    TouchEdge edges[16];
    size_t n_edges = hw_drain_touch_edges(edges, 16);
    uint32_t now_us = micros();
    uint32_t now_ms = millis();
    static bool     s_has_edge     = false;
    static uint32_t s_last_edge_ms = 0;
    for (size_t i = 0; i < n_edges; ++i) {
        int32_t  diff_us = (int32_t)(now_us - edges[i].t_us);
        uint32_t age_ms  = (diff_us > 0) ? ((uint32_t)diff_us / 1000UL) : 0;
        uint32_t edge_ms = now_ms - age_ms;
        if (s_has_edge && (int32_t)(edge_ms - s_last_edge_ms) < 0) {
            edge_ms = s_last_edge_ms;
        }
        s_has_edge     = true;
        s_last_edge_ms = edge_ms;
        gestures_feed_edge(edges[i].t_us, edge_ms, edges[i].pad, edges[i].level);
    }

    gestures_set_playful_spam_threshold(brain_is_playful_spam());
    gestures_tick(now_ms);

    // 3. Instant touch-down anticipation reflex (§2.4.3)
    uint8_t ant_pad = PAD_LEFT;
    if (gestures_consume_anticipation(ant_pad) && !face_is_clip_noninterruptible()) {
        face_trigger_anticipation(ant_pad);
    }

    // 4. Route classified gestures into brain
    GestureEvent gevs[8];
    size_t n_gevs = gestures_drain_events(gevs, 8);
    for (size_t i = 0; i < n_gevs; ++i) {
        const EchoPattern* ep = (gevs[i].type == GEV_ECHO) ? &gestures_last_echo() : nullptr;
        brain_on_gesture(gevs[i], ep, frame_start);
    }

    // 5. Notify brain when active clip finishes
    if (face_consume_clip_finished()) {
        brain_on_clip_end(frame_start);
    }

    // 6. Tick behavior engine (axes, arcs, neglect/sleep timers, idle rolls)
    brain_tick(dt_s, frame_start, now_epoch);

    // Enter deep sleep immediately on the closed-eye frame once sleep_sequence finishes
    if (brain_wants_sleep()) {
        enter_deep_sleep();
    }

    // 7. Apply any pending belly-check overlay or clip request to face
    uint8_t belly_bond = 1;
    if (brain_wants_belly_overlay(belly_bond)) {
        face_show_belly_overlay(bs.ema_mv * 0.001f, belly_bond, 2000);
    }
    if (brain_has_clip_request()) {
        ClipRequest req = brain_take_clip_request();
        face_play_clip(req.clip, req.mirror);
    }

    int8_t swipe_x = 0;
    face_set_base_pose(brain_current_base_pose(), brain_energy());
    face_set_gaze_mode(brain_gaze_mode(swipe_x), swipe_x);

    // 8. Step spring physics, render Layers 0..5, and flush only dirty 8x8 tiles
    face_step(dt_s, frame_start);
    hw_set_contrast(brain_target_contrast(bs.is_charging));
    face_render(hw_u8g2(), bs.soc_pct, bs.is_charging, bs.is_hungry,
                brain_is_xmas_season(), frame_start);
    hw_flush_dirty_tiles(false);

    // 9. Periodic NVS checkpoint (every 5 min or on Bond Level-up)
    uint8_t cur_bond = brain_bond_level();
    if (cur_bond != g_last_bond_lvl) {
        g_last_bond_lvl = cur_bond;
        nvs_save_if_dirty(now_epoch, 0, true);
        g_last_save_ms = frame_start;
    } else if ((frame_start - g_last_save_ms) >= PERIODIC_SAVE_MS) {
        nvs_save_if_dirty(now_epoch, 0, false);
        g_last_save_ms = frame_start;
    }

    // 10. Adaptive frame-rate sleep (20 FPS charging / 14 FPS settled / 30 FPS active)
    uint32_t period = bs.is_charging ? FRAME_MS_CHARGING
                                     : (face_is_settled() ? FRAME_MS_SETTLED : FRAME_MS_ACTIVE);
    hw_yield_until_next_frame(frame_start, period);
}