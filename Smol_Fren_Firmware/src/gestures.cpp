#include "gestures.h"
#include <string.h>

// ============================================================================
// Secret Code Table (Tokens: L, R, B, l, r; max 8 tokens)
// ============================================================================
static constexpr const char* SECRET_CODES[CODE_COUNT] = {
    "LRLRB",  // CODE_XMAS
    "LRB",    // CODE_HELLO
    "BBLL",   // CODE_HEART_RAIN
    "lrB",    // CODE_SLEEP_NOW
    "RLRLR",  // CODE_STARLIGHT
    "LLRRBB", // CODE_PARTY
    "BBRR",   // CODE_KO_FAKE
    "LLB",    // CODE_GREMLIN
    "RRB",    // CODE_KISS_STORM
    "BBB"     // CODE_ZOOMIES
};

// ============================================================================
// Internal Event Queue (Lock-free single-thread ring, no heap)
// ============================================================================
static constexpr size_t GEV_QUEUE_SIZE = 16;
static GestureEvent g_ev_q[GEV_QUEUE_SIZE];
static uint8_t      g_ev_head = 0;
static uint8_t      g_ev_tail = 0;

static void push_event(GestureType type, uint8_t side, uint16_t value, uint32_t t_ms) {
    uint8_t next = (uint8_t)((g_ev_head + 1) % GEV_QUEUE_SIZE);
    if (next == g_ev_tail) {
        return; // Queue full, drop safely
    }
    g_ev_q[g_ev_head] = { type, side, value, t_ms };
    g_ev_head = next;
}

// ============================================================================
// Internal FSM State
// ============================================================================
struct PadState {
    bool     down;
    uint32_t last_edge_us;
    uint32_t down_ms;
    uint32_t up_ms;
    bool     consumed;   // Already consumed by chord, swipe, or hold
    bool     swipe_tail; // Ended a slow swipe; release arms return stroke
};

static PadState g_pad[2];

// Touch-down anticipation flag (polled by main -> face_trigger_anticipation)
static bool    g_anticipation_pending = false;
static uint8_t g_anticipation_pad     = PAD_LEFT;

// Adaptive dual-pad chord window (median of last 5 chord skews)
static uint32_t g_skew_hist[5]  = { 100, 100, 100, 100, 100 };
static uint8_t  g_skew_idx      = 0;
static uint32_t g_chord_win_ms  = CHORD_WIN_INIT_MS;
static bool     g_chord_active  = false;
static uint32_t g_chord_down_ms = 0;

// Hold tracking
static bool     g_hold_active     = false;
static uint8_t  g_hold_side       = SIDE_LEFT;
static uint32_t g_hold_start_ms   = 0;
static uint32_t g_hold_last_tick  = 0;
static bool     g_long_hold_fired = false;
static bool     g_hold_stuck      = false;

// Pending single tap (waiting for double-tap window)
static bool     g_pend_tap        = false;
static uint8_t  g_pend_side       = SIDE_LEFT;
static uint32_t g_pend_tap_ms     = 0;

// Slow swipe & pet-combo tracking
static uint8_t  g_last_rel_pad    = 0xFF;
static uint32_t g_last_rel_ms     = 0;
static uint8_t  g_pet_combo_cnt   = 0;
static uint8_t  g_pet_last_dir    = 0xFF;
static uint32_t g_pet_last_ms     = 0;

// Spam rolling window (single-pad taps)
struct TapStamp {
    uint32_t t_ms;
    uint8_t  pad;
};
static constexpr size_t SPAM_RING_N = 12;
static TapStamp g_spam_ring[SPAM_RING_N];
static uint8_t  g_spam_cnt       = 0;
static uint8_t  g_spam_threshold = SPAM_TAPS_DEFAULT;
static bool     g_spam_deferred  = false;
static uint8_t  g_spam_def_pad   = PAD_LEFT;
static uint8_t  g_spam_def_cnt   = 0;

// Secret code buffer
static char     g_code_buf[CODE_MAX_TOKENS + 1];
static uint8_t  g_code_len       = 0;
static uint32_t g_code_last_ms   = 0;

// Rhythmic echo recorder
static EchoPattern g_echo_rec    = {};
static EchoPattern g_echo_last   = {};
static uint32_t    g_echo_last_ms= 0;

// ============================================================================
// Helper Functions
// ============================================================================
static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void update_adaptive_chord_window(uint32_t skew_ms) {
    g_skew_hist[g_skew_idx] = skew_ms;
    g_skew_idx = (uint8_t)((g_skew_idx + 1) % 5);

    // Insertion sort 5 elements to get median
    uint32_t tmp[5];
    memcpy(tmp, g_skew_hist, sizeof(tmp));
    for (int i = 1; i < 5; ++i) {
        uint32_t key = tmp[i];
        int j = i - 1;
        while (j >= 0 && tmp[j] > key) {
            tmp[j + 1] = tmp[j];
            --j;
        }
        tmp[j + 1] = key;
    }
    uint32_t median = tmp[2];
    g_chord_win_ms = clamp_u32((median * 3) / 2, CHORD_WIN_MIN_MS, CHORD_WIN_MAX_MS);
}

static bool is_code_prefix(const char* buf, uint8_t len) {
    if (len == 0) return false;
    for (uint8_t i = 0; i < CODE_COUNT; ++i) {
        if (strncmp(SECRET_CODES[i], buf, len) == 0) {
            return true;
        }
    }
    return false;
}

static int8_t match_exact_code(const char* buf, uint8_t len) {
    for (uint8_t i = 0; i < CODE_COUNT; ++i) {
        if (strlen(SECRET_CODES[i]) == len && strncmp(SECRET_CODES[i], buf, len) == 0) {
            return (int8_t)i;
        }
    }
    return -1;
}

static bool has_longer_code_extension(const char* buf, uint8_t len) {
    for (uint8_t i = 0; i < CODE_COUNT; ++i) {
        if (strlen(SECRET_CODES[i]) > len && strncmp(SECRET_CODES[i], buf, len) == 0) {
            return true;
        }
    }
    return false;
}

static void reset_code_and_echo() {
    g_code_len       = 0;
    g_code_buf[0]    = '\0';
    g_spam_deferred  = false;
    g_echo_rec.count = 0;
}

static void record_code_token(char tok, uint32_t t_ms) {
    if (g_code_len > 0 && (t_ms - g_code_last_ms) > CODE_TIMEOUT_MS) {
        g_code_len = 0;
    }
    if (g_code_len < CODE_MAX_TOKENS) {
        g_code_buf[g_code_len++] = tok;
        g_code_buf[g_code_len]   = '\0';
    } else {
        // Shift left by 1
        memmove(g_code_buf, g_code_buf + 1, CODE_MAX_TOKENS - 1);
        g_code_buf[CODE_MAX_TOKENS - 1] = tok;
        g_code_buf[CODE_MAX_TOKENS]     = '\0';
    }
    g_code_last_ms = t_ms;

    // Immediate emit if exact match with no longer extension
    int8_t cid = match_exact_code(g_code_buf, g_code_len);
    if (cid >= 0 && !has_longer_code_extension(g_code_buf, g_code_len)) {
        g_pend_tap = false; // Suppress trailing tap
        g_spam_cnt = 0;
        push_event(GEV_CODE, SIDE_BOTH, (uint16_t)cid, t_ms);
        reset_code_and_echo();
    }
}

static void record_echo_tap(uint8_t pad, uint32_t t_ms) {
    if (g_echo_rec.count == 0) {
        g_echo_rec.pads[0]         = pad;
        g_echo_rec.intervals_ms[0] = 0;
        g_echo_rec.count           = 1;
        g_echo_last_ms             = t_ms;
        return;
    }

    uint32_t gap = t_ms - g_echo_last_ms;
    if (gap > ECHO_SILENCE_MS) {
        g_echo_rec.pads[0]         = pad;
        g_echo_rec.intervals_ms[0] = 0;
        g_echo_rec.count           = 1;
    } else if (g_echo_rec.count < 8) {
        g_echo_rec.pads[g_echo_rec.count]         = pad;
        g_echo_rec.intervals_ms[g_echo_rec.count] = (uint16_t)gap;
        ++g_echo_rec.count;
    }
    g_echo_last_ms = t_ms;
}

static void record_spam_tap(uint8_t pad, uint32_t t_ms) {
    // Prune entries older than SPAM_WIN_MS
    uint8_t write_i = 0;
    for (uint8_t i = 0; i < g_spam_cnt; ++i) {
        if ((t_ms - g_spam_ring[i].t_ms) <= SPAM_WIN_MS) {
            g_spam_ring[write_i++] = g_spam_ring[i];
        }
    }
    g_spam_cnt = write_i;

    if (g_spam_cnt < SPAM_RING_N) {
        g_spam_ring[g_spam_cnt++] = { t_ms, pad };
    } else {
        memmove(&g_spam_ring[0], &g_spam_ring[1], (SPAM_RING_N - 1) * sizeof(TapStamp));
        g_spam_ring[SPAM_RING_N - 1] = { t_ms, pad };
    }

    uint8_t pad_count = 0;
    for (uint8_t i = 0; i < g_spam_cnt; ++i) {
        if (g_spam_ring[i].pad == pad) ++pad_count;
    }

    if (pad_count > g_spam_threshold) {
        // Defer spam if current sequence is an active secret-code prefix
        if (g_code_len >= 2 && is_code_prefix(g_code_buf, g_code_len)) {
            g_spam_deferred = true;
            g_spam_def_pad  = pad;
            g_spam_def_cnt  = pad_count;
        } else {
            g_pend_tap       = false;
            g_echo_rec.count = 0;
            g_spam_cnt       = 0;
            push_event(GEV_SPAM, pad, pad_count, t_ms);
        }
    }
}

static void register_slow_swipe(uint8_t dir, uint32_t t_ms) {
    g_pend_tap       = false;
    g_echo_rec.count = 0;
    push_event(GEV_SWIPE_SLOW, dir, 0, t_ms);

    if (g_pet_combo_cnt == 0 || (t_ms - g_pet_last_ms) > PET_COMBO_WIN_MS) {
        g_pet_combo_cnt = 1;
        g_pet_last_dir  = dir;
    } else if (dir != g_pet_last_dir) {
        ++g_pet_combo_cnt;
        g_pet_last_dir = dir;
        if (g_pet_combo_cnt >= PET_COMBO_COUNT) {
            push_event(GEV_PET_COMBO, dir, g_pet_combo_cnt, t_ms);
            g_pet_combo_cnt = 0;
        }
    }
    g_pet_last_ms = t_ms;
}

static void submit_completed_tap(uint8_t side, uint32_t t_ms) {
    // Check double-tap against pending tap on same side
    uint32_t win = (side == SIDE_BOTH) ? DTAP_BOTH_WIN_MS : DTAP_WIN_MS;
    if (g_pend_tap && g_pend_side == side && (t_ms - g_pend_tap_ms) <= win) {
        g_pend_tap = false;
        push_event((side == SIDE_BOTH) ? GEV_DOUBLE_TAP_BOTH : GEV_DOUBLE_TAP,
                   side, 0, t_ms);
    } else {
        // Flush any different-side pending tap first
        if (g_pend_tap) {
            push_event((g_pend_side == SIDE_BOTH) ? GEV_TAP_BOTH : GEV_TAP,
                       g_pend_side, 0, g_pend_tap_ms);
        }
        g_pend_tap    = true;
        g_pend_side   = side;
        g_pend_tap_ms = t_ms;
    }

    // Feed secret code, echo recorder, and spam detector
    char tok = (side == SIDE_BOTH) ? 'B' : (side == SIDE_LEFT ? 'L' : 'R');
    record_code_token(tok, t_ms);

    if (side != SIDE_BOTH) {
        record_echo_tap(side, t_ms);
        record_spam_tap(side, t_ms);
    }
}

// ============================================================================
// Public API Implementation
// ============================================================================
void gestures_init() {
    memset(g_pad, 0, sizeof(g_pad));
    g_ev_head = g_ev_tail   = 0;
    g_anticipation_pending  = false;
    g_chord_win_ms          = CHORD_WIN_INIT_MS;
    g_chord_active          = false;
    g_hold_active           = false;
    g_long_hold_fired       = false;
    g_hold_stuck            = false;
    g_pend_tap              = false;
    g_last_rel_pad          = 0xFF;
    g_pet_combo_cnt         = 0;
    g_spam_cnt              = 0;
    g_spam_threshold        = SPAM_TAPS_DEFAULT;
    g_spam_deferred         = false;
    reset_code_and_echo();
}

void gestures_set_playful_spam_threshold(bool playful) {
    g_spam_threshold = playful ? SPAM_TAPS_PLAYFUL : SPAM_TAPS_DEFAULT;
}

void gestures_feed_edge(uint32_t t_us, uint32_t t_ms, uint8_t pad, uint8_t level) {
    if (pad > PAD_RIGHT) return;
    PadState& p = g_pad[pad];
    const bool pressed = (level != 0);

    // Hardware debounce (12 ms) & duplicate-level filter
    if (p.last_edge_us != 0 && (uint32_t)(t_us - p.last_edge_us) < TOUCH_DEBOUNCE_US) {
        return;
    }
    if (p.down == pressed) {
        return;
    }

    p.last_edge_us = t_us;
    p.down         = pressed;
    uint8_t  other = (pad == PAD_LEFT) ? PAD_RIGHT : PAD_LEFT;

    if (pressed) {
        p.down_ms    = t_ms;
        p.consumed   = false;
        p.swipe_tail = false;

        // Fire touch-down anticipation reflex immediately (§2.4.3)
        g_anticipation_pending = true;
        g_anticipation_pad     = pad;

        // Case 1: Other pad is already held down
        if (g_pad[other].down) {
            uint32_t skew = t_ms - g_pad[other].down_ms;
            if (skew <= g_chord_win_ms && !g_hold_active) {
                // Dual-pad chord press
                g_chord_active  = true;
                g_chord_down_ms = g_pad[other].down_ms;
                update_adaptive_chord_window(skew);
            } else if (!g_hold_active && skew <= SWIPE_SLOW_MAX_MS) {
                // Bridging slide across both pads = affectionate slow stroke
                uint8_t dir = (other == PAD_LEFT) ? DIR_L_TO_R : DIR_R_TO_L;
                g_pad[other].consumed = true;
                p.consumed            = true;
                p.swipe_tail          = true;
                g_last_rel_pad        = 0xFF;
                register_slow_swipe(dir, t_ms);
            } else if (!g_hold_active) {
                // Late roll off a held pad = fast flick
                uint8_t dir = (other == PAD_LEFT) ? DIR_L_TO_R : DIR_R_TO_L;
                g_pad[other].consumed = true;
                p.consumed            = true;
                g_pend_tap            = false;
                push_event(GEV_SWIPE_FAST, dir, 0, t_ms);
            }
            return;
        }

        // Case 2: Other pad was recently released -> check slow/fast swipe across gap
        if (g_last_rel_pad == other) {
            uint32_t gap = t_ms - g_last_rel_ms;
            if (gap < 45) {
                uint8_t dir = (other == PAD_LEFT) ? DIR_L_TO_R : DIR_R_TO_L;
                p.consumed     = true;
                g_last_rel_pad = 0xFF;
                g_pend_tap     = false;
                reset_code_and_echo();
                push_event(GEV_SWIPE_FAST, dir, 0, t_ms);
            } else if (gap <= 500) {
                uint8_t dir = (other == PAD_LEFT) ? DIR_L_TO_R : DIR_R_TO_L;
                p.consumed     = true;
                p.swipe_tail   = true;
                g_last_rel_pad = 0xFF;
                reset_code_and_echo();
                register_slow_swipe(dir, t_ms);
            }
        }
    } else {
        // RELEASE edge
        p.up_ms = t_ms;
        uint32_t dur = t_ms - p.down_ms;

        // If an active hold was running
        if (g_hold_active) {
            bool release_hold = (g_hold_side == pad) || (g_hold_side == SIDE_BOTH);
            if (release_hold) {
                uint32_t total = t_ms - g_hold_start_ms;
                push_event(GEV_HOLD_RELEASE, g_hold_side,
                           (uint16_t)(total > 60000 ? 60000 : total), t_ms);
                g_hold_active     = false;
                g_long_hold_fired = false;
                g_hold_stuck      = false;
                g_chord_active    = false;
                g_pad[0].consumed = true;
                g_pad[1].consumed = true;
            }
            return;
        }

        // If a chord was active, emit TAP_BOTH on simultaneous lift or SLOW_SWIPE on staggered roll
        if (g_chord_active) {
            if (!g_pad[other].down) {
                uint32_t chord_dur = t_ms - g_chord_down_ms;
                uint32_t rel_skew = ((int32_t)(t_ms - g_pad[other].up_ms) >= 0) ? (t_ms - g_pad[other].up_ms) : 0;
                g_chord_active     = false;
                g_last_rel_pad     = 0xFF;
                g_pad[0].consumed  = true;
                g_pad[1].consumed  = true;
                if (rel_skew >= 60 && chord_dur <= SWIPE_SLOW_MAX_MS + 200) {
                    uint8_t dir = (other == PAD_LEFT) ? DIR_L_TO_R : DIR_R_TO_L;
                    reset_code_and_echo();
                    register_slow_swipe(dir, t_ms);
                } else if (chord_dur >= TAP_MIN_MS && chord_dur <= TAP_MAX_MS + 100) {
                    submit_completed_tap(SIDE_BOTH, t_ms);
                }
            }
            return;
        }

        if (p.consumed) {
            if (p.swipe_tail && dur <= TAP_MAX_MS + 150) {
                g_last_rel_pad = pad;
                g_last_rel_ms  = t_ms;
            }
            p.swipe_tail = false;
            return;
        }

        // Valid single-pad tap (25..350 ms)
        if (dur >= TAP_MIN_MS && dur <= TAP_MAX_MS) {
            g_last_rel_pad = pad;
            g_last_rel_ms  = t_ms;
            submit_completed_tap(pad, t_ms);
        } else if (dur > TAP_MAX_MS && dur <= HOLD_SINGLE_MS) {
            // Medium-long press token ('l' / 'r') for secret codes (e.g. CODE_SLEEP_NOW)
            record_code_token((pad == PAD_LEFT) ? 'l' : 'r', t_ms);
        }
    }
}

void gestures_tick(uint32_t now_ms) {
    // 1. Hold detection & periodic HOLD_TICK / 8s LONG_HOLD / 10s stuck guard
    if (g_pad[PAD_LEFT].down || g_pad[PAD_RIGHT].down) {
        bool both = g_pad[PAD_LEFT].down && g_pad[PAD_RIGHT].down;

        if (!g_hold_active) {
            if (both) {
                uint32_t start = g_chord_active ? g_chord_down_ms
                                : ((int32_t)(g_pad[PAD_LEFT].down_ms - g_pad[PAD_RIGHT].down_ms) < 0
                                   ? g_pad[PAD_LEFT].down_ms : g_pad[PAD_RIGHT].down_ms);
                if ((now_ms - start) >= HOLD_BOTH_MS) {
                    g_hold_active     = true;
                    g_hold_side       = SIDE_BOTH;
                    g_hold_start_ms   = start;
                    g_hold_last_tick  = now_ms;
                    g_long_hold_fired = false;
                    g_hold_stuck      = false;
                    g_pend_tap        = false;
                    push_event(GEV_HOLD_START, SIDE_BOTH, 0, now_ms);
                }
            } else {
                uint8_t active_pad = g_pad[PAD_LEFT].down ? PAD_LEFT : PAD_RIGHT;
                if (!g_pad[active_pad].consumed &&
                    (now_ms - g_pad[active_pad].down_ms) >= HOLD_SINGLE_MS) {
                    g_hold_active     = true;
                    g_hold_side       = active_pad;
                    g_hold_start_ms   = g_pad[active_pad].down_ms;
                    g_hold_last_tick  = now_ms;
                    g_long_hold_fired = false;
                    g_hold_stuck      = false;
                    g_pend_tap        = false;
                    push_event(GEV_HOLD_START, active_pad, 0, now_ms);
                }
            }
        } else if (!g_hold_stuck) {
            // Upgrade single hold -> dual hold if second pad joins
            if (both && g_hold_side != SIDE_BOTH &&
                (now_ms - g_pad[g_hold_side == PAD_LEFT ? PAD_RIGHT : PAD_LEFT].down_ms) >= 150) {
                g_hold_side = SIDE_BOTH;
                push_event(GEV_HOLD_START, SIDE_BOTH, 0, now_ms);
            }

            uint32_t elapsed = now_ms - g_hold_start_ms;

            // 8 s dual-pad LONG_HOLD -> belly_check
            if (g_hold_side == SIDE_BOTH && !g_long_hold_fired && elapsed >= LONG_HOLD_MS) {
                g_long_hold_fired = true;
                push_event(GEV_LONG_HOLD, SIDE_BOTH, (uint16_t)elapsed, now_ms);
            }

            // 10 s stuck-pad guard (stops resetting idle timer)
            if (elapsed >= STUCK_HOLD_MS) {
                g_hold_stuck = true;
            } else if ((now_ms - g_hold_last_tick) >= 250) {
                g_hold_last_tick = now_ms;
                push_event(GEV_HOLD_TICK, g_hold_side, (uint16_t)elapsed, now_ms);
            }
        }
    }

    // 2. Pending single-tap timeout (double-tap window expired)
    if (g_pend_tap) {
        uint32_t win = (g_pend_side == SIDE_BOTH) ? DTAP_BOTH_WIN_MS : DTAP_WIN_MS;
        if ((now_ms - g_pend_tap_ms) > win) {
            g_pend_tap = false;
            push_event((g_pend_side == SIDE_BOTH) ? GEV_TAP_BOTH : GEV_TAP,
                       g_pend_side, 0, g_pend_tap_ms);
        }
    }

    // 3. Secret code timeout & prefix-deferred spam resolution
    if (g_code_len > 0 && (now_ms - g_code_last_ms) > CODE_TIMEOUT_MS) {
        int8_t cid = match_exact_code(g_code_buf, g_code_len);
        if (cid >= 0) {
            push_event(GEV_CODE, SIDE_BOTH, (uint16_t)cid, now_ms);
            g_spam_cnt = 0;
        } else if (g_spam_deferred) {
            push_event(GEV_SPAM, g_spam_def_pad, g_spam_def_cnt, now_ms);
            g_spam_cnt = 0;
        }
        g_code_len      = 0;
        g_code_buf[0]   = '\0';
        g_spam_deferred = false;
    }

    // 4. Rhythmic ECHO silence trigger (700 ms after >= 3 taps)
    if (g_echo_rec.count >= ECHO_MIN_TAPS && (now_ms - g_echo_last_ms) > ECHO_SILENCE_MS) {
        // Only trigger ECHO if not identical to a single-pad spam burst
        bool mixed = false;
        for (uint8_t i = 1; i < g_echo_rec.count; ++i) {
            if (g_echo_rec.pads[i] != g_echo_rec.pads[0]) {
                mixed = true;
                break;
            }
        }
        if (mixed || g_echo_rec.count <= 4) {
            g_echo_last = g_echo_rec;
            push_event(GEV_ECHO, g_echo_rec.pads[g_echo_rec.count - 1],
                       g_echo_rec.count, now_ms);
        }
        g_echo_rec.count = 0;
    }
}

bool gestures_consume_anticipation(uint8_t& out_pad) {
    if (g_anticipation_pending) {
        g_anticipation_pending = false;
        out_pad = g_anticipation_pad;
        return true;
    }
    return false;
}

size_t gestures_drain_events(GestureEvent* out_buf, size_t max_events) {
    size_t count = 0;
    while (count < max_events && g_ev_tail != g_ev_head) {
        out_buf[count++] = g_ev_q[g_ev_tail];
        g_ev_tail = (uint8_t)((g_ev_tail + 1) % GEV_QUEUE_SIZE);
    }
    return count;
}

const EchoPattern& gestures_last_echo() {
    return g_echo_last;
}

uint32_t gestures_chord_window_ms() {
    return g_chord_win_ms;
}

bool gestures_is_any_pad_down() {
    return g_pad[PAD_LEFT].down || g_pad[PAD_RIGHT].down;
}