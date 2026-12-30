#include "face.h"

#include <U8g2lib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <Arduino.h>

// ============================================================================
// Integer Math & 256-Step Sine LUT (Quarter-Wave in PROGMEM, Q8.8: -256..+256)
// ============================================================================
static const int16_t SIN_Q8_QUAD[65] PROGMEM = {
      0,   6,  13,  19,  25,  31,  38,  44,
     50,  56,  62,  68,  74,  80,  86,  92,
     98, 104, 109, 115, 121, 126, 132, 137,
    142, 147, 152, 157, 162, 167, 172, 177,
    181, 185, 190, 194, 198, 202, 206, 209,
    213, 216, 220, 223, 226, 229, 231, 234,
    237, 239, 241, 243, 245, 247, 248, 250,
    251, 252, 253, 254, 255, 255, 256, 256, 256
};

static inline int16_t sin_q8(uint8_t phase) {
    uint8_t quad = phase >> 6;
    uint8_t idx  = phase & 0x3F;
    switch (quad) {
        case 0: return  (int16_t)pgm_read_word(&SIN_Q8_QUAD[idx]);
        case 1: return  (int16_t)pgm_read_word(&SIN_Q8_QUAD[64 - idx]);
        case 2: return -(int16_t)pgm_read_word(&SIN_Q8_QUAD[idx]);
        default:return -(int16_t)pgm_read_word(&SIN_Q8_QUAD[64 - idx]);
    }
}

static inline int16_t cos_q8(uint8_t phase) {
    return sin_q8((uint8_t)(phase + 64));
}

static inline int16_t clamp_i16(int16_t v, int16_t lo, int16_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float clamp_f(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// Fast deterministic PRNG for visual randomness (snow, blink, particles)
static uint32_t g_vis_rng = 0x5F461337UL;
static inline uint32_t vis_rand() {
    uint32_t x = g_vis_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_vis_rng = x;
    return x;
}

static inline int16_t vis_rand_range(int16_t lo, int16_t hi) {
    if (hi <= lo) return lo;
    return lo + (int16_t)(vis_rand() % (uint32_t)(hi - lo + 1));
}

// ============================================================================
// 2nd-Order Spring-Damper Solver
// ============================================================================
struct Spring {
    float val;
    float vel;
    float target;
    float w;
    float zeta;
};

struct PresetParams {
    float w;
    float zeta;
};

static constexpr PresetParams SPRING_PRESETS[8] = {
    { 22.0f, 0.70f }, // SP_SNAP
    { 12.0f, 0.90f }, // SP_SOFT
    { 16.0f, 0.35f }, // SP_BOUNCY
    {  8.0f, 1.10f }, // SP_HEAVY
    { 32.0f, 0.60f }, // SP_SLAM
    { 40.0f, 0.20f }, // SP_JITTER
    {  5.0f, 1.00f }, // SP_LAZY
    { 12.0f, 0.90f }  // SP_HOLD (unused when holding)
};

static inline void spring_step(Spring& s, float dt, float omega_scale) {
    float w = s.w * omega_scale;
    float a = w * w * (s.target - s.val) - 2.0f * s.zeta * w * s.vel;
    s.vel += a * dt;
    s.val += s.vel * dt;
}

static inline bool is_spring_channel(uint8_t ch) {
    return (ch < CH_COUNT) &&
           (ch != CH_MOUTH_STYLE) && (ch != CH_EYE_STYLE) && (ch != CH_FX);
}

// ============================================================================
// Particles & Seasonal Snow (Q8.8 Fixed-Point)
// ============================================================================
struct Particle {
    int16_t x_q8;
    int16_t y_q8;
    int16_t vx_q8;
    int16_t vy_q8;
    uint8_t type;
    uint8_t life;      // Remaining frames
    uint8_t phase;     // Wobble phase
    bool    active;
};

struct SnowFlake {
    int16_t x_q8;
    int16_t y_q8;
    int16_t vy_q8;     // Downward speed in px/frame (Q8.8)
    uint8_t phase;
    uint8_t size;      // 1 or 2 px
};

static constexpr uint8_t MAX_PARTICLES = 8;
static constexpr uint8_t MAX_SNOW      = 6;

static Particle  g_particles[MAX_PARTICLES];
static SnowFlake g_snow[MAX_SNOW];

// ============================================================================
// Internal Face Engine State
// ============================================================================
static Spring   g_springs[CH_COUNT];
static uint8_t  g_mouth_style    = MOUTH_ARC;
static uint8_t  g_eye_style      = EYE_RBOX;

static BasePose g_base = { 0, 0, 0, 20, 0, 0, MOUTH_ARC, 1.0f, 1.0f };
static float    g_energy         = 1.0f;
static GazeMode g_gaze_mode      = GAZE_WANDER;
static int8_t   g_swipe_gaze_x   = 0;

// Active Clip Playback
static const Clip* g_clip        = nullptr;
static bool        g_clip_mirror = false;
static uint32_t    g_clip_t_ms   = 0;
static uint8_t     g_clip_k_idx  = 0;
static bool        g_clip_done   = false;
static uint32_t    g_clip_ch_mask= 0; // Bitmask of channels overridden by current clip

// Autonomous Daemons
static uint32_t g_next_blink_ms  = 2800;
static uint32_t g_blink_end_ms   = 0;
static bool     g_blink_active   = false;
static bool     g_blink_double   = false;
static uint32_t g_morph_end_ms   = 0;
static bool     g_morph_active   = false;
static bool     g_morph_reset_pending = false;

static uint32_t g_next_wander_ms = 3500;
static float    g_wander_x       = 0.0f;
static float    g_wander_y       = 0.0f;
static float    g_breath_phase   = 0.0f;
static uint8_t  g_spiral_phase   = 0;

// Anti-Burn-In 60s Pixel Shift
static uint32_t g_last_shift_ms  = 0;
static uint8_t  g_shift_idx      = 0;
static int8_t   g_shift_x        = 0;
static int8_t   g_shift_y        = 0;

// Belly Check Overlay (2s exact VBAT + Bond Level on 5.5s LONG_HOLD)
static bool     g_belly_active   = false;
static uint32_t g_belly_until_ms = 0;
#if SMOL_DEBUG
static float    g_belly_vbat_v   = 0.0f;
static uint8_t  g_belly_bond     = 1;
#endif

// ============================================================================
// Internal Helpers
// ============================================================================
static void set_spring_target(uint8_t ch, float target, SpringPreset preset) {
    if (!is_spring_channel(ch) || preset == SP_HOLD) return;
    g_springs[ch].target = clamp_f(target, -100.0f, 100.0f);
    g_springs[ch].w      = SPRING_PRESETS[preset].w;
    g_springs[ch].zeta   = SPRING_PRESETS[preset].zeta;
}

static void apply_base_to_unmasked_channels(SpringPreset preset) {
    auto apply_if = [&](uint8_t ch, float val) {
        if ((g_clip_ch_mask & (1UL << ch)) == 0) {
            set_spring_target(ch, val, preset);
        }
    };

    float base_slant = (g_clip == nullptr) ? (float)g_base.lid_slant : 0.0f;
    float base_top   = (g_clip == nullptr) ? (float)g_base.lid_top   : 0.0f;
    float base_bot   = (g_clip == nullptr) ? (float)g_base.lid_bot   : 0.0f;

    apply_if(CH_EYE_W,       0.0f);
    apply_if(CH_EYE_H,       (float)g_base.eye_h);
    apply_if(CH_EYE_R,       0.0f);
    apply_if(CH_ASYM,        0.0f);
    apply_if(CH_LID_SLANT,   base_slant);
    apply_if(CH_LID_TOP,     base_top);
    apply_if(CH_LID_BOT,     base_bot);
    apply_if(CH_MOUTH_CURVE, (float)g_base.mouth_curve);
    apply_if(CH_MOUTH_OPEN,  0.0f);
    apply_if(CH_BODY_X,      0.0f);
    apply_if(CH_BODY_Y,      0.0f);
    apply_if(CH_BLUSH,       0.0f);
    apply_if(CH_EYE_H_L,     0.0f);
    apply_if(CH_EYE_H_R,     0.0f);

    if ((g_clip_ch_mask & (1UL << CH_MOUTH_STYLE)) == 0) {
        g_mouth_style = g_base.mouth_style;
    }
    if ((g_clip_ch_mask & (1UL << CH_EYE_STYLE)) == 0) {
        if (g_eye_style != EYE_RBOX) {
            g_eye_style    = EYE_RBOX;
            g_morph_end_ms = millis() + 80;
            g_morph_active = true;
        }
    }
}

static void init_snow() {
    for (uint8_t i = 0; i < MAX_SNOW; ++i) {
        g_snow[i].x_q8  = vis_rand_range(4, SCREEN_W - 4) << 8;
        g_snow[i].y_q8  = vis_rand_range(0, SCREEN_H - 1) << 8;
        g_snow[i].vy_q8 = vis_rand_range(50, 95); // ~6..11 px/s at 30 FPS
        g_snow[i].phase = (uint8_t)vis_rand();
        g_snow[i].size  = (i & 1) ? 2 : 1;
    }
}

static void execute_keyframe(const Key& k, bool mirror) {
    uint8_t ch     = k.ch_preset >> 3;
    uint8_t preset = k.ch_preset & 0x07;
    int8_t  val    = k.val;

    if (ch >= CH_COUNT) return;

    if (ch == CH_FX) {
        if (val < 0) {
            face_spawn_fx(FX_CONFETTI, (uint8_t)(-val), mirror);
        } else if (val > 0) {
            face_spawn_fx((FxType)preset, (uint8_t)val, mirror);
        }
        return;
    }

    if (mirror) {
        if (ch == CH_GAZE_X || ch == CH_BODY_X || ch == CH_ASYM) {
            val = (int8_t)(-val);
        } else if (ch == CH_EYE_H_L) {
            ch = CH_EYE_H_R;
        } else if (ch == CH_EYE_H_R) {
            ch = CH_EYE_H_L;
        }
    }

    g_clip_ch_mask |= (1UL << ch);

    if (ch == CH_MOUTH_STYLE) {
        g_mouth_style = (uint8_t)val;
    } else if (ch == CH_EYE_STYLE) {
        if (g_eye_style != (uint8_t)val) {
            g_eye_style    = (uint8_t)val;
            g_morph_end_ms = millis() + 80;
            g_morph_active = true;
        }
    } else {
        set_spring_target(ch, (float)val, (SpringPreset)preset);
    }
}

// ============================================================================
// Public Lifecycle & Control API
// ============================================================================
void face_init() {
    memset(g_springs, 0, sizeof(g_springs));
    for (uint8_t i = 0; i < CH_COUNT; ++i) {
        g_springs[i].w    = SPRING_PRESETS[SP_SOFT].w;
        g_springs[i].zeta = SPRING_PRESETS[SP_SOFT].zeta;
    }
    memset(g_particles, 0, sizeof(g_particles));
    init_snow();

    g_clip         = nullptr;
    g_clip_ch_mask = 0;
    g_clip_done    = false;
    g_morph_active = false;
    g_morph_reset_pending = false;
    g_mouth_style  = MOUTH_ARC;
    g_eye_style    = EYE_RBOX;
    apply_base_to_unmasked_channels(SP_SOFT);
}

void face_set_base_pose(const BasePose& pose, float energy_01) {
    g_base   = pose;
    g_energy = clamp_f(energy_01, 0.0f, 1.0f);
    if (!g_clip) {
        apply_base_to_unmasked_channels(SP_SOFT);
    }
}

void face_set_gaze_mode(GazeMode mode, int8_t swipe_x) {
    g_gaze_mode    = mode;
    g_swipe_gaze_x = swipe_x;
}

void face_trigger_anticipation(uint8_t pad) {
    // Instant touch-down reflex (§2.4.3): slight turn toward pad + 6% widen
    float gx = (pad == PAD_LEFT) ? -25.0f : 25.0f;
    set_spring_target(CH_GAZE_X, gx, SP_SNAP);
    set_spring_target(CH_EYE_W,  12.0f, SP_SNAP);
    set_spring_target(CH_EYE_H,  g_base.eye_h + 10.0f, SP_SNAP);
}

void face_play_clip(const Clip* clip, bool mirror) {
    bool interrupting = (g_clip != nullptr);

    g_clip         = clip;
    g_clip_mirror  = mirror;
    g_clip_t_ms    = 0;
    g_clip_k_idx   = 0;
    g_clip_done    = false;
    g_clip_ch_mask = 0;

    if (!clip) {
        apply_base_to_unmasked_channels(SP_SOFT);
        return;
    }

    if (interrupting) {
        // Bleed off high-energy velocity (SP_SLAM / SP_JITTER) so it doesn't fight the new pose
        for (uint8_t i = 0; i < CH_COUNT; ++i) {
            if (is_spring_channel(i)) {
                g_springs[i].vel *= 0.35f;
            }
        }
        g_morph_end_ms        = millis() + 90;
        g_morph_active        = true;
        g_morph_reset_pending = true;
    }

    // Fire any t=0 keyframes immediately so frame 0 starts moving right away
    while (g_clip_k_idx < clip->nKeys) {
        Key k;
        memcpy(&k, &clip->keys[g_clip_k_idx], sizeof(Key));
        if (k.t_ms > 0) break;
        execute_keyframe(k, g_clip_mirror);
        ++g_clip_k_idx;
    }
    apply_base_to_unmasked_channels(SP_SOFT);

    if (interrupting) {
        // Soften t=0 spring stiffness so interrupted transitions glide over ~100 ms
        for (uint8_t i = 0; i < CH_COUNT; ++i) {
            if (!is_spring_channel(i)) continue;
            if (g_springs[i].w > 18.0f)    g_springs[i].w    = 18.0f;
            if (g_springs[i].zeta < 0.65f) g_springs[i].zeta = 0.65f;
        }
    }
}

bool face_is_clip_active() {
    return g_clip != nullptr;
}

bool face_is_clip_noninterruptible() {
    return (g_clip != nullptr) && ((g_clip->flags & CLIP_NONINT) != 0);
}

bool face_consume_clip_finished() {
    if (g_clip_done) {
        g_clip_done = false;
        return true;
    }
    return false;
}

void face_spawn_fx(FxType type, uint8_t count, bool mirror) {
    if (count > 6) count = 6;
    for (uint8_t n = 0; n < count; ++n) {
        int slot = -1;
        for (int i = 0; i < MAX_PARTICLES; ++i) {
            if (!g_particles[i].active) { slot = i; break; }
        }
        if (slot < 0) slot = (int)(vis_rand() % MAX_PARTICLES);

        Particle& p = g_particles[slot];
        p.active = true;
        p.type   = (uint8_t)type;
        p.phase  = (uint8_t)vis_rand();

        int16_t sx = vis_rand_range(26, 98);
        int16_t sy = vis_rand_range(16, 44);
        int16_t vx = vis_rand_range(-90, 90);
        int16_t vy = vis_rand_range(-170, -80);
        uint8_t lf = (uint8_t)vis_rand_range(24, 42);

        switch (type) {
            case FX_HEART:
                sx = mirror ? vis_rand_range(70, 108) : vis_rand_range(20, 58);
                sy = vis_rand_range(26, 46);
                vy = vis_rand_range(-160, -100);
                break;
            case FX_ZZZ:
                sx = vis_rand_range(86, 104);
                sy = vis_rand_range(20, 32);
                vx = vis_rand_range(20, 50);
                vy = vis_rand_range(-120, -70);
                lf = 40;
                break;
            case FX_SWEAT:
                sx = mirror ? 24 : 102;
                sy = 16;
                vx = 0;
                vy = vis_rand_range(80, 130);
                lf = 24;
                break;
            case FX_ANGER_VEIN:
                sx = mirror ? 20 : 104;
                sy = 16;
                vx = 0;
                vy = 0;
                lf = 36;
                break;
            case FX_PUFF:
                sx = 64 + (mirror ? -14 : 14);
                sy = 48;
                vx = mirror ? vis_rand_range(-200, -100) : vis_rand_range(100, 200);
                vy = vis_rand_range(-50, 30);
                lf = 18;
                break;
            case FX_CONFETTI:
                sx = vis_rand_range(12, 116);
                sy = vis_rand_range(4, 18);
                vx = vis_rand_range(-80, 80);
                vy = vis_rand_range(70, 150);
                lf = 45;
                break;
            default:
                break;
        }

        p.x_q8  = sx << 8;
        p.y_q8  = sy << 8;
        p.vx_q8 = vx;
        p.vy_q8 = vy;
        p.life  = lf;
    }
}

void face_show_belly_overlay(float vbat_v, uint8_t bond_level, uint32_t dur_ms) {
#if SMOL_DEBUG
    g_belly_active   = true;
    g_belly_vbat_v   = vbat_v;
    g_belly_bond     = bond_level;
    g_belly_until_ms = millis() + dur_ms;
#else
    (void)vbat_v;
    (void)bond_level;
    (void)dur_ms;
#endif
}

// ============================================================================
// Physics Step, Clip Advancement & Daemons
// ============================================================================
void face_step(float dt_s, uint32_t now_ms) {
    dt_s = clamp_f(dt_s, 0.001f, DT_MAX_S);

    // 1. Anti-burn-in 60 s pixel shift pattern
    if (now_ms - g_last_shift_ms >= BURNIN_SHIFT_MS) {
        static constexpr int8_t SHIFT_DX[9] = { 0, 1, 1, 0, -1, -1, -1, 0, 1 };
        static constexpr int8_t SHIFT_DY[9] = { 0, 0, 1, 1,  1,  0, -1,-1,-1 };
        g_last_shift_ms = now_ms;
        g_shift_idx = (g_shift_idx + 1) % 9;
        g_shift_x   = SHIFT_DX[g_shift_idx];
        g_shift_y   = SHIFT_DY[g_shift_idx];
    }

    if (g_belly_active && (int32_t)(now_ms - g_belly_until_ms) >= 0) {
        g_belly_active = false;
    }

    // 2. Advance active clip keyframes
    uint8_t suppress = 0;
    if (g_clip) {
        suppress = g_clip->flags;
        g_clip_t_ms += (uint32_t)(dt_s * 1000.0f);

        while (g_clip_k_idx < g_clip->nKeys) {
            Key k;
            memcpy(&k, &g_clip->keys[g_clip_k_idx], sizeof(Key));
            if (k.t_ms > g_clip_t_ms) break;
            execute_keyframe(k, g_clip_mirror);
            ++g_clip_k_idx;
        }

        if (g_clip_t_ms >= g_clip->dur_ms) {
            g_clip         = nullptr;
            g_clip_ch_mask = 0;
            g_clip_done    = true;
            apply_base_to_unmasked_channels(SP_SOFT);
        }
    }

    // 3. Autonomous Gaze Daemon (when not driven by clip)
    if (!(suppress & CLIP_SUPPRESS_GAZE) && ((g_clip_ch_mask & (1UL << CH_GAZE_X)) == 0)) {
        switch (g_gaze_mode) {
            case GAZE_TRACK_LEFT:
                set_spring_target(CH_GAZE_X, -65.0f, SP_SOFT);
                set_spring_target(CH_GAZE_Y,  25.0f, SP_SOFT);
                break;
            case GAZE_TRACK_RIGHT:
                set_spring_target(CH_GAZE_X,  65.0f, SP_SOFT);
                set_spring_target(CH_GAZE_Y,  25.0f, SP_SOFT);
                break;
            case GAZE_FOLLOW_SWIPE:
                set_spring_target(CH_GAZE_X, (float)g_swipe_gaze_x, SP_SNAP);
                break;
            case GAZE_AVERT_LEFT:
                set_spring_target(CH_GAZE_X, -80.0f, SP_HEAVY);
                break;
            case GAZE_AVERT_RIGHT:
                set_spring_target(CH_GAZE_X,  80.0f, SP_HEAVY);
                break;
            case GAZE_WANDER:
                if ((int32_t)(now_ms - g_next_wander_ms) >= 0) {
                    if ((vis_rand() & 3) == 0) {
                        // Occasional edge glance
                        g_wander_x = (float)vis_rand_range(-65, 65);
                        g_wander_y = (float)vis_rand_range(-35, 35);
                        g_next_wander_ms = now_ms + (uint32_t)vis_rand_range(1200, 2600);
                    } else {
                        // Subtle micro-saccade around base gaze
                        g_wander_x = (float)g_base.gaze_x + (float)vis_rand_range(-16, 16);
                        g_wander_y = (float)vis_rand_range(-12, 12);
                        g_next_wander_ms = now_ms + (uint32_t)vis_rand_range(2200, 5200);
                    }
                }
                set_spring_target(CH_GAZE_X, g_wander_x, SP_LAZY);
                set_spring_target(CH_GAZE_Y, g_wander_y, SP_LAZY);
                break;
            case GAZE_FIXED:
            default:
                break;
        }
    }

    // 4. Autonomous Blink Daemon
    bool blink_allowed = !(suppress & CLIP_SUPPRESS_BLINK) &&
                         (g_eye_style == EYE_RBOX || g_eye_style == EYE_HEART ||
                          g_eye_style == EYE_STAR || g_eye_style == EYE_SHINY) &&
                         (g_springs[CH_LID_TOP].val < 60.0f);

    if (g_blink_active) {
        if ((int32_t)(now_ms - g_blink_end_ms) >= 0) {
            g_blink_active = false;
            if (g_blink_double) {
                g_blink_double  = false;
                g_next_blink_ms = now_ms + 130;
            } else {
                uint32_t base_wait = (uint32_t)vis_rand_range(2200, 5500);
                g_next_blink_ms = now_ms + (uint32_t)(base_wait * g_base.blink_scale);
            }
        }
    } else if (blink_allowed && (int32_t)(now_ms - g_next_blink_ms) >= 0) {
        g_blink_active = true;
        uint32_t dur   = (g_base.blink_scale > 1.4f) ? 320 : 105; // Slower sleepy blink
        g_blink_end_ms = now_ms + dur;
        g_blink_double = ((vis_rand() % 100) < 15);
    }

    // 5. Breathing & Spiral Animation Clocks
    if (!(suppress & CLIP_SUPPRESS_BREATH)) {
        g_breath_phase += dt_s * 64.0f; // ~0.25 Hz in 0..256 LUT space
        if (g_breath_phase >= 256.0f) g_breath_phase -= 256.0f;
    }
    g_spiral_phase += 10;

    // 5b. Universal Interruption Reset-Blink midpoint snap (hidden while eyes are shut)
    if (g_morph_reset_pending && (int32_t)(g_morph_end_ms - now_ms) <= 45) {
        g_morph_reset_pending = false;
        static constexpr uint8_t RESET_CHS[6] = {
            CH_LID_TOP, CH_LID_BOT, CH_LID_SLANT,
            CH_EYE_H_L, CH_EYE_H_R, CH_ASYM
        };
        for (uint8_t i = 0; i < 6; ++i) {
            uint8_t ch = RESET_CHS[i];
            if ((g_clip_ch_mask & (1UL << ch)) == 0) {
                g_springs[ch].val = g_springs[ch].target;
                g_springs[ch].vel = 0.0f;
            }
        }
    }
    if (g_morph_active && (int32_t)(now_ms - g_morph_end_ms) >= 0) {
        g_morph_active = false;
    }

    // 6. Integrate Springs (4 sub-steps per frame for numerical stability up to 85 ms)
    float sub_dt = dt_s * 0.25f;
    for (uint8_t i = 0; i < CH_COUNT; ++i) {
        if (!is_spring_channel(i)) continue;
        for (uint8_t s = 0; s < 4; ++s) {
            spring_step(g_springs[i], sub_dt, g_base.omega_scale);
        }
    }

    // 7. Update Foreground Particles (Integer Q8.8)
    for (uint8_t i = 0; i < MAX_PARTICLES; ++i) {
        Particle& p = g_particles[i];
        if (!p.active) continue;
        if (p.life == 0) {
            p.active = false;
            continue;
        }
        --p.life;
        p.phase += 12;
        p.x_q8 += p.vx_q8;
        p.y_q8 += p.vy_q8;
        if (p.type == FX_HEART || p.type == FX_ZZZ || p.type == FX_MUSIC_NOTE) {
            p.x_q8 += (sin_q8(p.phase) >> 3); // Gentle sinusoidal float
        }
    }

    // 8. Update Seasonal Background Snow
    for (uint8_t i = 0; i < MAX_SNOW; ++i) {
        g_snow[i].phase += 3;
        g_snow[i].y_q8  += g_snow[i].vy_q8;
        g_snow[i].x_q8  += (sin_q8(g_snow[i].phase) >> 4);
        if ((g_snow[i].y_q8 >> 8) >= SCREEN_H) {
            g_snow[i].y_q8 = 0;
            g_snow[i].x_q8 = vis_rand_range(4, SCREEN_W - 4) << 8;
        }
    }
}

bool face_is_settled() {
    if (g_clip != nullptr || g_blink_active || g_belly_active ||
        (g_morph_active && (int32_t)(g_morph_end_ms - millis()) > 0)) {
        return false;
    }
    for (uint8_t i = 0; i < MAX_PARTICLES; ++i) {
        if (g_particles[i].active) return false;
    }
    for (uint8_t i = 0; i < CH_COUNT; ++i) {
        if (!is_spring_channel(i)) continue;
        if (fabsf(g_springs[i].target - g_springs[i].val) > 0.6f ||
            fabsf(g_springs[i].vel) > 1.2f) {
            return false;
        }
    }
    return true;
}

// ============================================================================
// Integer-Only Procedural Drawing Primitives
// ============================================================================
static constexpr int16_t NAME_KEEPOUT_X = 44; // 8 chars * 5px + 4px margin

static void draw_xmas_background(U8G2& u8g2, int16_t ox, int16_t oy, uint32_t now_ms) {
    u8g2.setDrawColor(1);

    // Gentle drifting snowflakes (Layer 0, occluded by face)
    for (uint8_t i = 0; i < MAX_SNOW; ++i) {
        int16_t sx = (g_snow[i].x_q8 >> 8) + ox;
        int16_t sy = (g_snow[i].y_q8 >> 8) + oy;
        if (sy <= 11 && (sx >= 95 || (SMOL_NAME[0] != '\0' && sx <= NAME_KEEPOUT_X))) continue; // Keep top-right battery HUD clean
        if (g_snow[i].size == 2) {
            u8g2.drawBox(sx, sy, 2, 2);
        } else {
            u8g2.drawPixel(sx, sy);
        }
    }

    // Minimalist 11x15 px Christmas tree in bottom-left margin (x:2..12, y:48..62)
    int16_t tx = 7 + ox;
    int16_t ty = 48 + oy;

    // Alternating 2-pixel twinkle star at apex
    if ((now_ms / 450) & 1) {
        u8g2.drawPixel(tx, ty);
        u8g2.drawPixel(tx - 1, ty + 1);
        u8g2.drawPixel(tx + 1, ty + 1);
    } else {
        u8g2.drawPixel(tx, ty + 1);
    }

    // Three evergreen tiers + trunk
    u8g2.drawTriangle(tx, ty + 2, tx - 3, ty + 6,  tx + 3, ty + 6);
    u8g2.drawTriangle(tx, ty + 5, tx - 4, ty + 9,  tx + 4, ty + 9);
    u8g2.drawTriangle(tx, ty + 8, tx - 5, ty + 12, tx + 5, ty + 12);
    u8g2.drawBox(tx - 1, ty + 13, 3, 2);
}

static void draw_single_eye(U8G2& u8g2, int16_t cx, int16_t cy,
                            int16_t w, int16_t h, int16_t r,
                            bool is_right, uint8_t style) {
    u8g2.setDrawColor(1);

    if (h <= 3) {
        // Closed eye horizontal bar
        u8g2.drawBox(cx - w / 2, cy - 1, w, 2);
        return;
    }

    switch (style) {
        case EYE_HEART: {
            int16_t rad = clamp_i16(w / 4, 3, 9);
            u8g2.drawDisc(cx - rad + 1, cy - rad / 2, rad);
            u8g2.drawDisc(cx + rad - 1, cy - rad / 2, rad);
            u8g2.drawTriangle(cx - rad * 2 + 1, cy - rad / 3,
                              cx + rad * 2 - 1, cy - rad / 3,
                              cx,               cy + h / 2 - 1);
            break;
        }
        case EYE_STAR: {
            int16_t hw = w / 2;
            int16_t hh = h / 2;
            int16_t mw = w / 5;
            int16_t mh = h / 5;
            u8g2.drawTriangle(cx, cy - hh, cx - mw, cy, cx + mw, cy);
            u8g2.drawTriangle(cx, cy + hh, cx - mw, cy, cx + mw, cy);
            u8g2.drawTriangle(cx - hw, cy, cx, cy - mh, cx, cy + mh);
            u8g2.drawTriangle(cx + hw, cy, cx, cy - mh, cx, cy + mh);
            break;
        }
        case EYE_SPIRAL: {
            int16_t max_r = (w < h ? w : h) / 2;
            int16_t px = cx, py = cy;
            for (uint8_t step = 2; step <= 26; ++step) {
                uint8_t ang = (uint8_t)(g_spiral_phase + step * 24);
                int16_t rr  = (max_r * step) / 26;
                int16_t nx  = cx + ((cos_q8(ang) * rr) >> 8);
                int16_t ny  = cy + ((sin_q8(ang) * rr) >> 8);
                u8g2.drawLine(px, py, nx, ny);
                px = nx; py = ny;
            }
            break;
        }
        case EYE_HAPPY: { // ^ ^ thick arc
            int16_t hw = w / 2;
            int16_t hh = h / 3;
            for (int8_t t = 0; t < 3; ++t) {
                u8g2.drawLine(cx - hw, cy + hh - t, cx,      cy - hh - t);
                u8g2.drawLine(cx,      cy - hh - t, cx + hw, cy + hh - t);
            }
            break;
        }
        case EYE_SQUEEZE: { // > <
            int16_t hw = w / 2 - 2;
            int16_t hh = h / 3;
            for (int8_t t = -1; t <= 1; ++t) {
                if (!is_right) {
                    u8g2.drawLine(cx - hw, cy - hh + t, cx + hw, cy + t);
                    u8g2.drawLine(cx - hw, cy + hh + t, cx + hw, cy + t);
                } else {
                    u8g2.drawLine(cx + hw, cy - hh + t, cx - hw, cy + t);
                    u8g2.drawLine(cx + hw, cy + hh + t, cx - hw, cy + t);
                }
            }
            break;
        }
        case EYE_KO: { // X X
            int16_t hw = w / 2 - 3;
            int16_t hh = h / 2 - 3;
            for (int8_t t = -1; t <= 1; ++t) {
                u8g2.drawLine(cx - hw + t, cy - hh, cx + hw + t, cy + hh);
                u8g2.drawLine(cx + hw + t, cy - hh, cx - hw + t, cy + hh);
            }
            break;
        }
        case EYE_BOLT: {
            int16_t hw = w / 3;
            int16_t hh = h / 2;
            u8g2.drawTriangle(cx + 2, cy - hh, cx - hw, cy + 2, cx + 1, cy + 2);
            u8g2.drawTriangle(cx - 2, cy + hh, cx + hw, cy - 2, cx - 1, cy - 2);
            break;
        }
        case EYE_HOLLOW: { // O O shocked ring with tiny center pupil
            int16_t max_r = (w < h ? w : h) / 2;
            int16_t rr    = clamp_i16(r, 1, max_r);
            u8g2.drawRBox(cx - w / 2, cy - h / 2, w, h, rr);
            if (w >= 10 && h >= 10) {
                int16_t iw     = w - 6;
                int16_t ih     = h - 6;
                int16_t i_maxr = (iw < ih ? iw : ih) / 2 - 1;
                int16_t ir     = clamp_i16(rr - 2, 1, i_maxr > 1 ? i_maxr : 1);
                u8g2.setDrawColor(0);
                u8g2.drawRBox(cx - iw / 2, cy - ih / 2, iw, ih, ir);
                u8g2.setDrawColor(1);
                u8g2.drawDisc(cx, cy, 2);
            }
            break;
        }
        case EYE_U_COZY: { // U U soft downward smile-curve
            int16_t hw  = w / 2 - 1;
            int16_t hh  = clamp_i16(h / 4, 3, 7);
            int16_t top = cy - hh / 2;
            int16_t xs[5] = { (int16_t)-hw, (int16_t)(-hw / 2), 0, (int16_t)(hw / 2), hw };
            int16_t ys[5] = {
                top,
                (int16_t)(top + (hh * 3) / 4),
                (int16_t)(top + hh),
                (int16_t)(top + (hh * 3) / 4),
                top
            };
            for (int8_t t = -1; t <= 1; ++t) {
                for (uint8_t i = 0; i < 4; ++i) {
                    u8g2.drawLine(cx + xs[i], ys[i] + t, cx + xs[i + 1], ys[i + 1] + t);
                }
            }
            break;
        }
        case EYE_FLAT: { // - - thick deadpan bars
            u8g2.drawBox(cx - w / 2, cy - 2, w, 4);
            break;
        }
        case EYE_SHINY: { // Glossy rounded box with dual specular glints
            int16_t max_r = (w < h ? w : h) / 2;
            int16_t rr    = clamp_i16(r, 1, max_r);
            u8g2.drawRBox(cx - w / 2, cy - h / 2, w, h, rr);
            if (w >= 16 && h >= 14) {
                u8g2.setDrawColor(0);
                int16_t glint_r = clamp_i16(w / 8, 2, 4);
                u8g2.drawDisc(cx - w / 5, cy - h / 5, glint_r);
                u8g2.drawBox(cx + w / 6, cy + h / 6, 2, 2);
                u8g2.setDrawColor(1);
            }
            break;
        }
        case EYE_RBOX:
        default: {
            int16_t max_r = (w < h ? w : h) / 2;
            int16_t rr    = clamp_i16(r, 1, max_r);
            u8g2.drawRBox(cx - w / 2, cy - h / 2, w, h, rr);
            break;
        }
    }

    // Layer 2: Eyelid Masking (applied only to box-based eyes)
    if (style == EYE_RBOX || style == EYE_SHINY) {
        u8g2.setDrawColor(0);
        int16_t x0 = cx - w / 2 - 1;
        int16_t x1 = cx + w / 2 + 1;
        int16_t y0 = cy - h / 2 - 1;
        int16_t y1 = cy + h / 2 + 1;

        // Upper lid cover
        int16_t top_pct = clamp_i16((int16_t)g_springs[CH_LID_TOP].val, 0, 100);
        int16_t top_h   = (h * top_pct) / 100;
        if (top_h > 0) {
            u8g2.drawBox(x0, y0, w + 3, top_h + 1);
        }

        // Slanted top brow triangle (-100 sad droop, +100 angry V-brow)
        int16_t slant = clamp_i16((int16_t)g_springs[CH_LID_SLANT].val, -100, 100);
        if (slant > 8 || slant < -8) {
            int16_t eff_h  = (h < 24) ? 24 : h;
            int16_t drop   = clamp_i16((eff_h * (slant > 0 ? slant : -slant)) / 180, 1, h - 2);
            int16_t base_y = y0 + top_h;
            bool drop_inner = (slant > 0);
            int16_t inner_x = is_right ? x0 : x1;
            int16_t outer_x = is_right ? x1 : x0;

            if (drop_inner) {
                u8g2.drawTriangle(outer_x, base_y, inner_x, base_y, inner_x, base_y + drop);
            } else {
                u8g2.drawTriangle(inner_x, base_y, outer_x, base_y, outer_x, base_y + drop);
            }
        }

        // Lower cheek-squint mask (0..75%)
        int16_t bot_pct = clamp_i16((int16_t)g_springs[CH_LID_BOT].val, 0, 100);
        int16_t bot_h   = (h * bot_pct * 3) / 400;
        if (bot_h > 0) {
            int16_t bh = bot_h + 4;
            int16_t br = clamp_i16(bh / 2, 1, 4);
            u8g2.drawRBox(x0, y1 - bot_h, w + 3, bh, br);
        }
        u8g2.setDrawColor(1);
    }
}

static void draw_mouth_and_blush(U8G2& u8g2, int16_t mx, int16_t my,
                                 int16_t lex, int16_t rex, int16_t ey) {
    u8g2.setDrawColor(1);
    my = clamp_i16(my, 40, SCREEN_H - 7); // Keep tall mouths inside 64 px height

    int16_t curve = clamp_i16((int16_t)g_springs[CH_MOUTH_CURVE].val, -100, 100);
    int16_t open  = clamp_i16((int16_t)g_springs[CH_MOUTH_OPEN].val, 0, 100);

    switch (g_mouth_style) {
        case MOUTH_CAT: { // :3
            u8g2.drawLine(mx - 8, my - 1, mx - 4, my + 2);
            u8g2.drawLine(mx - 4, my + 2, mx,     my - 1);
            u8g2.drawLine(mx,     my - 1, mx + 4, my + 2);
            u8g2.drawLine(mx + 4, my + 2, mx + 8, my - 1);
            break;
        }
        case MOUTH_WAVY: {
            for (int16_t dx = -9; dx < 9; dx += 3) {
                int16_t y1 = my + ((dx & 1) ? -1 : 1);
                int16_t y2 = my + ((dx & 1) ? 1 : -1);
                u8g2.drawLine(mx + dx, y1, mx + dx + 3, y2);
            }
            break;
        }
        case MOUTH_ZIGZAG: {
            u8g2.drawLine(mx - 9, my + 1, mx - 5, my - 2);
            u8g2.drawLine(mx - 5, my - 2, mx,     my + 2);
            u8g2.drawLine(mx,     my + 2, mx + 5, my - 2);
            u8g2.drawLine(mx + 5, my - 2, mx + 9, my + 1);
            break;
        }
        case MOUTH_SMALL_O: {
            int16_t r = clamp_i16(2 + open / 25, 2, 5);
            u8g2.drawCircle(mx, my, r);
            break;
        }
        case MOUTH_PUFF_CHEEKS: {
            u8g2.drawLine(mx - 6, my, mx + 6, my);
            u8g2.drawCircle(mx - 10, my, 3);
            u8g2.drawCircle(mx + 10, my, 3);
            break;
        }
        case MOUTH_TONGUE: { // :P cheeky tongue out (mirrors with clip)
            u8g2.drawHLine(mx - 8, my - 1, 17);
            u8g2.drawHLine(mx - 7, my,     15);
            int16_t tx = g_clip_mirror ? (mx - 5) : (mx + 1);
            u8g2.drawRBox(tx, my, 5, 5, 2);
            u8g2.setDrawColor(0);
            u8g2.drawVLine(tx + 2, my + 1, 2);
            u8g2.setDrawColor(1);
            break;
        }
        case MOUTH_GRIN_D: { // :D wide happy D-grin
            u8g2.drawRBox(mx - 8, my - 2, 17, 7, 3);
            u8g2.drawBox(mx - 8, my - 2, 17, 2);
            break;
        }
        case MOUTH_SMIRK: { // Asymmetric side-smirk (mirrors with clip)
            for (int8_t t = 0; t < 2; ++t) {
                if (!g_clip_mirror) {
                    u8g2.drawLine(mx - 7, my + 1 + t, mx + 2, my + 1 + t);
                    u8g2.drawLine(mx + 2, my + 1 + t, mx + 8, my - 2 + t);
                } else {
                    u8g2.drawLine(mx + 7, my + 1 + t, mx - 2, my + 1 + t);
                    u8g2.drawLine(mx - 2, my + 1 + t, mx - 8, my - 2 + t);
                }
            }
            break;
        }
        case MOUTH_KISS: { // Compact 3 pucker
            for (int8_t t = 0; t < 2; ++t) {
                u8g2.drawLine(mx - 2 + t, my - 3, mx + 2 + t, my - 2);
                u8g2.drawLine(mx + 2 + t, my - 2, mx - 1 + t, my);
                u8g2.drawLine(mx - 1 + t, my,     mx + 2 + t, my + 2);
                u8g2.drawLine(mx + 2 + t, my + 2, mx - 2 + t, my + 3);
            }
            break;
        }
        case MOUTH_ARC:
        default: {
            int16_t half_w = 9;
            int16_t sag    = (curve * 5) / 100; // +5 smile, -5 frown
            if (open > 25) {
                int16_t oh = clamp_i16((open * 8) / 100, 2, 8);
                int16_t r  = clamp_i16(oh / 2, 1, 3);
                u8g2.drawRBox(mx - half_w + 2, my - oh / 2, (half_w - 2) * 2, oh, r);
            } else {
                // 3-segment integer quadratic smile/frown arc
                int16_t px = mx - half_w;
                int16_t py = my;
                for (int16_t x = -half_w + 3; x <= half_w; x += 3) {
                    int16_t nx = mx + x;
                    int16_t ny = my + sag - (sag * x * x) / (half_w * half_w);
                    u8g2.drawLine(px, py, nx, ny);
                    u8g2.drawLine(px, py + 1, nx, ny + 1);
                    px = nx; py = ny;
                }
            }
            break;
        }
    }

    // Cheek blush diagonal ticks (/// below outer eye corners)
    int16_t blush = clamp_i16((int16_t)g_springs[CH_BLUSH].val, 0, 100);
    if (blush > 15) {
        uint8_t ticks = (blush > 65) ? 3 : 2;
        int16_t by    = ey + 15;
        for (uint8_t i = 0; i < ticks; ++i) {
            int16_t lx = lex - 14 + i * 4;
            int16_t rx = rex + 8  + i * 4;
            u8g2.drawLine(lx, by + 3, lx + 2, by);
            u8g2.drawLine(rx, by + 3, rx + 2, by);
        }
    }
}

static void draw_particles(U8G2& u8g2, int16_t ox, int16_t oy) {
    u8g2.setDrawColor(1);
    for (uint8_t i = 0; i < MAX_PARTICLES; ++i) {
        const Particle& p = g_particles[i];
        if (!p.active) continue;
        int16_t x = (p.x_q8 >> 8) + ox;
        int16_t y = (p.y_q8 >> 8) + oy;
        if (x < 3 || x >= SCREEN_W - 3 || y < 3 || y >= SCREEN_H - 3) continue;
        if (y <= 11 && (x >= 95 || (SMOL_NAME[0] != '\0' && x <= NAME_KEEPOUT_X))) continue; // Keep top-right battery HUD clean

        switch (p.type) {
            case FX_HEART:
                u8g2.drawPixel(x - 1, y);     u8g2.drawPixel(x + 1, y);
                u8g2.drawHLine(x - 2, y + 1, 5);
                u8g2.drawHLine(x - 1, y + 2, 3);
                u8g2.drawPixel(x, y + 3);
                break;
            case FX_ZZZ:
                u8g2.drawHLine(x, y, 4);
                u8g2.drawLine(x + 3, y, x, y + 3);
                u8g2.drawHLine(x, y + 3, 4);
                break;
            case FX_SWEAT:
                u8g2.drawPixel(x, y);
                u8g2.drawHLine(x - 1, y + 1, 3);
                u8g2.drawHLine(x - 1, y + 2, 3);
                u8g2.drawPixel(x, y + 3);
                break;
            case FX_SPARKLE:
                u8g2.drawHLine(x - 2, y, 5);
                u8g2.drawVLine(x, y - 2, 5);
                break;
            case FX_ANGER_VEIN:
                u8g2.drawLine(x - 2, y - 3, x - 1, y - 1);
                u8g2.drawLine(x - 3, y - 1, x - 1, y - 1);
                u8g2.drawLine(x + 2, y - 3, x + 1, y - 1);
                u8g2.drawLine(x + 3, y - 1, x + 1, y - 1);
                u8g2.drawLine(x - 2, y + 3, x - 1, y + 1);
                u8g2.drawLine(x + 2, y + 3, x + 1, y + 1);
                break;
            case FX_MUSIC_NOTE:
                u8g2.drawBox(x, y + 2, 2, 2);
                u8g2.drawVLine(x + 1, y - 2, 5);
                u8g2.drawHLine(x + 1, y - 2, 3);
                break;
            case FX_PUFF:
                u8g2.drawCircle(x, y, 2);
                break;
            case FX_SNOWFLAKE:
            case FX_CONFETTI:
            default:
                u8g2.drawBox(x, y, 2, 2);
                break;
        }
    }
}

static void draw_name_hud(U8G2& u8g2, int16_t ox, int16_t oy) {
    if (SMOL_NAME[0] == '\0') return;
    u8g2.setDrawColor(1);
    u8g2.setFont(u8g2_font_5x8_tr);
    u8g2.drawStr(2 + ox, 8 + oy, SMOL_NAME);
}

static void draw_battery_hud(U8G2& u8g2, uint8_t soc_pct, bool is_charging,
                             bool is_hungry, int16_t ox, int16_t oy, uint32_t now_ms) {
    // Blink at 1 Hz when battery is hungry (< 3.64 V)
    if (is_hungry && !is_charging && ((now_ms / 500) & 1)) {
        return;
    }

    u8g2.setDrawColor(1);
    int16_t rx = SCREEN_W - 2 + ox;

    // While charging, show only the lightning bolt (hides CC voltage-step jump)
    if (is_charging) {
        int16_t bx = rx - 4;
        int16_t by = 2 + oy;
        u8g2.drawLine(bx + 2, by,     bx,     by + 3);
        u8g2.drawHLine(bx,    by + 3, 4);
        u8g2.drawLine(bx + 3, by + 3, bx + 1, by + 5);
        return;
    }

    char buf[8];
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)soc_pct);

    u8g2.setFont(u8g2_font_5x8_tr);
    int16_t text_w = u8g2.getStrWidth(buf);
    int16_t ty     = 8 + oy; // Baseline y=8 keeps 5x8 HUD cleanly inside y:1..9

    u8g2.drawStr(rx - text_w, ty, buf);
}

// ============================================================================
// Master Compositor (Layers 0 through 5)
// ============================================================================
void face_render(U8G2& u8g2, uint8_t soc_pct, bool is_charging,
                 bool is_hungry, bool xmas_season, uint32_t now_ms) {
    u8g2.clearBuffer();

    const int16_t ox = g_shift_x;
    const int16_t oy = g_shift_y;

    // Layer 0: Dec 20 - Jan 3 Seasonal Background
    if (xmas_season) {
        draw_xmas_background(u8g2, ox, oy, now_ms);
    }

    // Compute whole-face kinematic offsets + subtle breathing bob
    int16_t breath_px = (int16_t)((sin_q8((uint8_t)g_breath_phase) * 3) >> 9); // +-1.5 px
    breath_px = (int16_t)(breath_px * (0.4f + 0.6f * g_energy));

    int16_t body_x = (int16_t)((g_springs[CH_BODY_X].val * 8.0f) / 100.0f) + ox;
    int16_t body_y = (int16_t)((g_springs[CH_BODY_Y].val * 6.0f) / 100.0f) + breath_px + oy;

    int16_t gaze_x = (int16_t)((g_springs[CH_GAZE_X].val * 11.0f) / 100.0f);
    int16_t gaze_y = (int16_t)((g_springs[CH_GAZE_Y].val * 7.0f)  / 100.0f);

    int16_t base_w = clamp_i16(28 + (int16_t)((g_springs[CH_EYE_W].val * 14.0f) / 100.0f), 12, 42);
    int16_t base_h = clamp_i16(32 + (int16_t)((g_springs[CH_EYE_H].val * 16.0f) / 100.0f), 2,  44);
    int16_t base_r = clamp_i16(10 + (int16_t)((g_springs[CH_EYE_R].val * 6.0f)  / 100.0f), 2,  16);

    int16_t asym   = (int16_t)((g_springs[CH_ASYM].val * 6.0f) / 100.0f);
    int16_t h_l    = clamp_i16(base_h + (int16_t)((g_springs[CH_EYE_H_L].val * 30.0f) / 100.0f) - asym, 2, 44);
    int16_t h_r    = clamp_i16(base_h + (int16_t)((g_springs[CH_EYE_H_R].val * 30.0f) / 100.0f) + asym, 2, 44);

    if (g_blink_active) {
        h_l = 2;
        h_r = 2;
    } else if (g_morph_active && (int32_t)(g_morph_end_ms - now_ms) > 0) {
        // 90 ms procedural reset-blink / EyeStyle morph bridge
        int32_t rem = (int32_t)(g_morph_end_ms - now_ms);
        if (rem > 90) rem = 90;
        int32_t dist_from_mid = rem > 45 ? (rem - 45) : (45 - rem);
        if (dist_from_mid <= 10) {
            h_l = 2;
            h_r = 2;
        } else {
            int16_t scale_q8 = (int16_t)(30 + (dist_from_mid * 226) / 45);
            h_l = (int16_t)((h_l * scale_q8) >> 8);
            h_r = (int16_t)((h_r * scale_q8) >> 8);
        }
    }

    int16_t lex = 40 + body_x + gaze_x;
    int16_t rex = 88 + body_x + gaze_x;
    int16_t ley = 31 + body_y + gaze_y;
    int16_t rey = 31 + body_y + gaze_y;

    // Top-left Name & Top-right Battery HUD clearance guard (keeps both eyes level)
    int16_t hud_push = 0;
    if ((rex + base_w / 2) >= 96 && (rey - h_r / 2) < 12) {
        int16_t need = 12 - (rey - h_r / 2);
        if (need > hud_push) hud_push = need;
    }
    if (SMOL_NAME[0] != '\0' && (lex - base_w / 2) <= NAME_KEEPOUT_X && (ley - h_l / 2) < 12) {
        int16_t need = 12 - (ley - h_l / 2);
        if (need > hud_push) hud_push = need;
    }
    if (hud_push > 0) {
        ley += hud_push;
        rey += hud_push;
    }
    
    // Layer 1 & 2: Eyes + Eyelid Masks
    draw_single_eye(u8g2, lex, ley, base_w, h_l, base_r, false, g_eye_style);
    draw_single_eye(u8g2, rex, rey, base_w, h_r, base_r, true,  g_eye_style);

    // Layer 3: Mouth & Cheek Blush
    int16_t mx = 64 + body_x + (gaze_x / 3);
    int16_t my = 52 + body_y + (gaze_y / 3);
    draw_mouth_and_blush(u8g2, mx, my, lex, rex, (ley + rey) / 2);

    // Layer 4: Foreground Particles
    draw_particles(u8g2, ox, oy);

    // Layer 5: Persistent Top-Left Name & Top-Right Battery HUD
    draw_name_hud(u8g2, ox, oy);
    draw_battery_hud(u8g2, soc_pct, is_charging, is_hungry, ox, oy, now_ms);

    #if SMOL_DEBUG
    // Optional 2s Belly-Check Overlay (triggered by 5.5s LONG_HOLD)
    if (g_belly_active) {
        char info[24];
        snprintf(info, sizeof(info), "%.2fV  BOND L%u", g_belly_vbat_v, (unsigned)g_belly_bond);
        u8g2.setDrawColor(0);
        u8g2.drawBox(18, 24, 92, 16);
        u8g2.setDrawColor(1);
        u8g2.drawFrame(18, 24, 92, 16);
        u8g2.setFont(u8g2_font_6x10_tr);
        int16_t tw = u8g2.getStrWidth(info);
        u8g2.drawStr(64 - tw / 2, 35, info);
    }
    #endif
}