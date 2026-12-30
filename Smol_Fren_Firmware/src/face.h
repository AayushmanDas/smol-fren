#pragma once

#include <stdint.h>
#include <stddef.h>
#include "config.h"

class U8G2; // Forward declaration keeps face.h decoupled from display headers

// ============================================================================
// Channels, Presets, Styles & Clip Data Format (Shared with content & brain)
// ============================================================================
enum FaceChannel : uint8_t {
    CH_GAZE_X      = 0,  // -100..+100 -> -11..+11 px
    CH_GAZE_Y      = 1,  // -100..+100 -> -7..+7 px
    CH_EYE_W       = 2,  // -100..+100 -> 14..42 px (0 = 28 px)
    CH_EYE_H       = 3,  // -100..+100 -> 2..44 px  (0 = 32 px)
    CH_EYE_R       = 4,  // -100..+100 -> 2..16 px  (0 = 10 px)
    CH_ASYM        = 5,  // -100..+100 -> -25%..+25% L/R brow & scale
    CH_LID_SLANT   = 6,  // -100 (sad) .. +100 (angry V-brow)
    CH_LID_TOP     = 7,  // 0..100 -> 0..100% upper lid cover
    CH_LID_BOT     = 8,  // 0..100 -> 0..75% lower cheek squint
    CH_MOUTH_CURVE = 9,  // -100 (frown) .. +100 (smile)
    CH_MOUTH_OPEN  = 10, // 0..100 -> mouth vertical aperture
    CH_BODY_X      = 11, // -100..+100 -> -8..+8 px whole-face sway
    CH_BODY_Y      = 12, // -100..+100 -> -6..+6 px whole-face bob
    CH_BLUSH       = 13, // 0..100 -> cheek blush dither intensity
    CH_MOUTH_STYLE = 14, // Discrete: MouthStyle
    CH_EYE_STYLE   = 15, // Discrete: EyeStyle
    CH_FX          = 16, // Event: spawn particles (preset=FxType, val=count; val<0 -> confetti)
    CH_EYE_H_L     = 17, // -100..+100 -> additive left-eye height offset
    CH_EYE_H_R     = 18, // -100..+100 -> additive right-eye height offset
    CH_COUNT       = 19
};

enum SpringPreset : uint8_t {
    SP_SNAP   = 0, // w=22, zeta=0.70
    SP_SOFT   = 1, // w=12, zeta=0.90
    SP_BOUNCY = 2, // w=16, zeta=0.35
    SP_HEAVY  = 3, // w=8,  zeta=1.10
    SP_SLAM   = 4, // w=32, zeta=0.60
    SP_JITTER = 5, // w=40, zeta=0.20
    SP_LAZY   = 6, // w=5,  zeta=1.00
    SP_HOLD   = 7  // Keep current target
};

enum MouthStyle : uint8_t {
    MOUTH_ARC         = 0,
    MOUTH_CAT         = 1, // :3
    MOUTH_WAVY        = 2,
    MOUTH_ZIGZAG      = 3,
    MOUTH_SMALL_O     = 4,
    MOUTH_PUFF_CHEEKS = 5,
    MOUTH_TONGUE      = 6, // :P cheeky tongue out
    MOUTH_GRIN_D      = 7, // :D wide happy grin
    MOUTH_SMIRK       = 8, // Asymmetric side-smirk
    MOUTH_KISS        = 9  // Compact 3 pucker
};

enum EyeStyle : uint8_t {
    EYE_RBOX    = 0,
    EYE_HEART   = 1,
    EYE_STAR    = 2,
    EYE_SPIRAL  = 3,
    EYE_HAPPY   = 4, // ^ ^
    EYE_SQUEEZE = 5, // > <
    EYE_KO      = 6, // X X
    EYE_BOLT    = 7, // Charging lightning bolt
    EYE_HOLLOW  = 8, // O O shocked ring + tiny pupil
    EYE_U_COZY  = 9, // U U soft bashful/cozy smile-eyes
    EYE_FLAT    = 10,// - - thick deadpan bars
    EYE_SHINY   = 11 // Rounded box with dual glossy highlight dots
};

enum FxType : uint8_t {
    FX_HEART      = 0,
    FX_ZZZ        = 1,
    FX_SWEAT      = 2,
    FX_SPARKLE    = 3,
    FX_ANGER_VEIN = 4,
    FX_SNOWFLAKE  = 5,
    FX_MUSIC_NOTE = 6,
    FX_PUFF       = 7,
    FX_CONFETTI   = 8  // Encoded in Key via val = -count (1..6)
};

enum ClipFlags : uint8_t {
    CLIP_NONE           = 0,
    CLIP_MIRROR         = 1 << 0,
    CLIP_NONINT         = 1 << 1,
    CLIP_SUPPRESS_BLINK = 1 << 2,
    CLIP_SUPPRESS_GAZE  = 1 << 3,
    CLIP_SUPPRESS_BREATH= 1 << 4
};

enum GazeMode : uint8_t {
    GAZE_WANDER       = 0,
    GAZE_TRACK_LEFT   = 1,
    GAZE_TRACK_RIGHT  = 2,
    GAZE_FOLLOW_SWIPE = 3,
    GAZE_AVERT_LEFT   = 4,
    GAZE_AVERT_RIGHT  = 5,
    GAZE_FIXED        = 6
};

// 4-byte compact keyframe
struct Key {
    uint16_t t_ms;
    uint8_t  ch_preset; // Bits [7:3] = FaceChannel, Bits [2:0] = SpringPreset or FxType
    int8_t   val;
};

struct Clip {
    uint16_t   dur_ms;
    uint8_t    nKeys;
    uint8_t    flags;
    const Key* keys;
};

// Authoring macros for PROGMEM clip tables
#define K(t_ms, ch, val, preset) \
    { (uint16_t)(t_ms), (uint8_t)((((uint8_t)(ch)) << 3) | ((uint8_t)(preset) & 0x07)), (int8_t)(val) }
#define K_DISC(t_ms, ch, style) K((t_ms), (ch), (style), SP_SNAP)
#define K_FX(t_ms, fx, count) \
    { (uint16_t)(t_ms), (uint8_t)((CH_FX << 3) | (((fx) == FX_CONFETTI ? 0 : (uint8_t)(fx)) & 0x07)), \
      (int8_t)((fx) == FX_CONFETTI ? -(int8_t)(count) : (int8_t)(count)) }

// Mood-driven resting face parameters
struct BasePose {
    int8_t  lid_top;
    int8_t  lid_bot;
    int8_t  lid_slant;
    int8_t  mouth_curve;
    int8_t  eye_h;
    int8_t  gaze_x;
    uint8_t mouth_style;
    float   blink_scale;  // Multiplier on blink interval
    float   omega_scale;  // Multiplier on spring natural frequency
};

// ============================================================================
// Face Engine Public API
// ============================================================================
void face_init();
void face_set_base_pose(const BasePose& pose, float energy_01);
void face_set_gaze_mode(GazeMode mode, int8_t swipe_x = 0);
void face_trigger_anticipation(uint8_t pad);

// Clip Playback
void face_play_clip(const Clip* clip, bool mirror = false);
bool face_is_clip_active();
bool face_is_clip_noninterruptible();
bool face_consume_clip_finished(); // Returns true once when a clip completes

// Particles & Overlays
void face_spawn_fx(FxType type, uint8_t count, bool mirror = false);
void face_show_belly_overlay(float vbat_v, uint8_t bond_level, uint32_t dur_ms);

// Simulation & Rendering
void face_step(float dt_s, uint32_t now_ms);
void face_render(U8G2& u8g2, uint8_t soc_pct, bool is_charging,
                 bool is_hungry, bool xmas_season, uint32_t now_ms);
bool face_is_settled();