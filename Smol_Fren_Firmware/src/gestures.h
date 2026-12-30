#pragma once

#include <stdint.h>
#include <stddef.h>
#include "config.h"

// ============================================================================
// Gesture Event Types & Side Encoding
// ============================================================================
constexpr uint8_t SIDE_LEFT  = PAD_LEFT;  // 0
constexpr uint8_t SIDE_RIGHT = PAD_RIGHT; // 1
constexpr uint8_t SIDE_BOTH  = 2;

constexpr uint8_t DIR_L_TO_R = 0;
constexpr uint8_t DIR_R_TO_L = 1;

enum GestureType : uint8_t {
    GEV_NONE = 0,
    GEV_TAP,             // side: LEFT/RIGHT
    GEV_DOUBLE_TAP,      // side: LEFT/RIGHT
    GEV_TAP_BOTH,        // side: BOTH
    GEV_DOUBLE_TAP_BOTH, // side: BOTH
    GEV_HOLD_START,      // side: LEFT/RIGHT/BOTH
    GEV_HOLD_TICK,       // side: LEFT/RIGHT/BOTH, value: elapsed hold_ms
    GEV_HOLD_RELEASE,    // side: LEFT/RIGHT/BOTH, value: total hold_ms
    GEV_SWIPE_SLOW,      // side: DIR_L_TO_R or DIR_R_TO_L
    GEV_SWIPE_FAST,      // side: DIR_L_TO_R or DIR_R_TO_L
    GEV_PET_COMBO,       // side: last dir, value: alternating stroke count
    GEV_SPAM,            // side: dominant pad, value: tap count in window
    GEV_ECHO,            // side: last pad, value: tap count (see gestures_last_echo())
    GEV_CODE,            // side: BOTH, value: SecretCodeId
    GEV_LONG_HOLD        // side: BOTH, value: hold_ms (>= 8000 ms -> belly_check)
};

enum SecretCodeId : uint8_t {
    CODE_XMAS       = 0, // L R L R B   -> Christmas sparkle dance
    CODE_HELLO      = 1, // L R B       -> Friendly wave / hello
    CODE_HEART_RAIN = 2, // B B L L     -> Heart storm
    CODE_SLEEP_NOW  = 3, // l r B       -> Instant naptime (l/r = 350..550 ms press)
    CODE_STARLIGHT  = 4, // R L R L R   -> Starry night
    CODE_PARTY      = 5, // L L R R B B -> Confetti celebration
    CODE_KO_FAKE    = 6, // B B R R     -> Dramatic KO fake-out
    CODE_GREMLIN    = 7, // L L B       -> Cheeky :P mischief mode
    CODE_KISS_STORM = 8, // R R B       -> Affectionate kiss & heart storm
    CODE_ZOOMIES    = 9, // B B B       -> Hyper :D zoomies burst
    CODE_COUNT      = 10
};

struct GestureEvent {
    GestureType type;
    uint8_t     side;
    uint16_t    value;
    uint32_t    t_ms;
};

struct EchoPattern {
    uint8_t  count;           // Number of recorded taps (3..8)
    uint8_t  pads[8];         // PAD_LEFT or PAD_RIGHT per tap
    uint16_t intervals_ms[8]; // Gap before tap i (intervals_ms[0] = 0)
};

// ============================================================================
// Gesture Engine Public API
// ============================================================================
void   gestures_init();
void   gestures_set_playful_spam_threshold(bool playful);

// Feed raw hardware ISR edge timestamps (t_us for debounce, t_ms on millis() clock)
void   gestures_feed_edge(uint32_t t_us, uint32_t t_ms, uint8_t pad, uint8_t level);

// Advance timers (double-tap, holds, echo silence, code timeout) once per frame
void   gestures_tick(uint32_t now_ms);

// Immediate touch-down anticipation reflex for face_trigger_anticipation()
bool   gestures_consume_anticipation(uint8_t& out_pad);

// Drain emitted high-level GestureEvents for brain.on_event()
size_t gestures_drain_events(GestureEvent* out_buf, size_t max_events);

// Retrieve the most recent rhythmic echo pattern when GEV_ECHO fires
const EchoPattern& gestures_last_echo();

// Diagnostics / current adaptive chord window
uint32_t gestures_chord_window_ms();
bool     gestures_is_any_pad_down();