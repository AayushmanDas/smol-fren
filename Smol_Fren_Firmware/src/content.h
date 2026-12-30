#pragma once

#include <stdint.h>
#include <stddef.h>
#include "face.h"

// ============================================================================
// Moods, Pools, Tiers, Families, Time & Season Masks
// ============================================================================
enum MoodId : uint8_t {
    MOOD_CONTENT  = 0,
    MOOD_PLAYFUL  = 1,
    MOOD_BLISSFUL = 2,
    MOOD_LONELY   = 3,
    MOOD_SLEEPY   = 4,
    MOOD_ANNOYED  = 5,
    MOOD_SULKING  = 6,
    MOOD_HUNGRY   = 7,
    MOOD_COUNT    = 8
};

enum MoodMask : uint8_t {
    MM_CONTENT  = 1 << MOOD_CONTENT,
    MM_PLAYFUL  = 1 << MOOD_PLAYFUL,
    MM_BLISSFUL = 1 << MOOD_BLISSFUL,
    MM_LONELY   = 1 << MOOD_LONELY,
    MM_SLEEPY   = 1 << MOOD_SLEEPY,
    MM_ANNOYED  = 1 << MOOD_ANNOYED,
    MM_SULKING  = 1 << MOOD_SULKING,
    MM_HUNGRY   = 1 << MOOD_HUNGRY,
    MM_ALL      = 0xFF,
    MM_CALM     = MM_CONTENT | MM_PLAYFUL | MM_BLISSFUL | MM_LONELY
};

enum PoolId : uint8_t {
    POOL_SYSTEM       = 0,
    POOL_TOUCH        = 1,
    POOL_DOUBLE       = 2,
    POOL_BOTH         = 3,
    POOL_HOLD_SINGLE  = 4,
    POOL_HOLD_BOTH    = 5,
    POOL_HOLD_RELEASE = 6,
    POOL_SWIPE_SLOW   = 7,
    POOL_SWIPE_FAST   = 8,
    POOL_ALT_TAP      = 9,
    POOL_SPAM         = 10,
    POOL_ARC          = 11,
    POOL_IDLE_AMBIENT = 12,
    POOL_IDLE_SLEEPY  = 13,
    POOL_IDLE_HUNGRY  = 14,
    POOL_IDLE_PLAYFUL = 15,
    POOL_IDLE_BLISS   = 16,
    POOL_IDLE_ANNOYED = 17,
    POOL_IDLE_LONELY  = 18
};

enum RarityTier : uint8_t {
    TIER_COMMON   = 0,
    TIER_UNCOMMON = 1,
    TIER_RARE     = 2,
    TIER_ULTRA    = 3
};

enum FamilyId : uint8_t {
    FAM_NONE    = 0,
    FAM_LOOK    = 1,
    FAM_WINK    = 2,
    FAM_GIGGLE  = 3,
    FAM_BOUNCE  = 4,
    FAM_HEART   = 5,
    FAM_YAWN    = 6,
    FAM_SNEEZE  = 7,
    FAM_HUM     = 8,
    FAM_BLINK   = 9,
    FAM_SMILE   = 10,
    FAM_GRUMPY  = 11,
    FAM_SULK    = 12,
    FAM_SLEEPY  = 13,
    FAM_SPARKLE = 14,
    FAM_XMAS    = 15
};

enum TimeMask : uint8_t {
    TM_ANY     = 0x00,
    TM_NIGHT   = 1 << 0, // 23:00 - 05:00
    TM_MORNING = 1 << 1, // 05:00 - 11:00
    TM_DAY     = 1 << 2, // 11:00 - 18:00
    TM_EVENING = 1 << 3  // 18:00 - 23:00
};

enum SeasonMask : uint8_t {
    SM_ANY     = 0x00,
    SM_XMAS    = 1 << 0, // Dec 20 - Jan 3
    SM_NEWYEAR = 1 << 1  // Dec 31 - Jan 1
};

// ============================================================================
// Behavior Catalog IDs (Order Matches BEHAVIOR_TABLE for O(1) Lookup)
// ============================================================================
enum BehaviorId : uint8_t {
    // Wake & System (P5 - P4)
    BHV_FIRST_BOOT = 0,
    BHV_WAKE_NORMAL,
    BHV_WAKE_QUICK,
    BHV_WAKE_MORNING,
    BHV_WAKE_NIGHT,
    BHV_WAKE_POUT,
    BHV_WAKE_JOY,
    BHV_WAKE_SHY,
    BHV_WAKE_GROGGY,
    BHV_WAKE_EMPTY,
    BHV_CHARGE_ENERGIZED,
    BHV_CRITICAL_DROOP,
    BHV_SLEEP_SEQUENCE,
    BHV_BELLY_CHECK,

    // Single Tap (P2: POOL_TOUCH)
    BHV_TAP_GLANCE,
    BHV_TAP_WINK,
    BHV_TAP_GIGGLE,
    BHV_TAP_BOOP,
    BHV_TAP_FLINCH,
    BHV_TAP_SLEEPY_BLINK,
    BHV_TAP_GRUMPY_SQUINT,
    BHV_TAP_CAT,
    BHV_TAP_DOUBLE_TAKE,
    BHV_TAP_HEART_POP,
    BHV_TAP_TICKLISH_FIT,

    // Double Tap (P2: POOL_DOUBLE)
    BHV_DTAP_SPIN,
    BHV_DTAP_BOING,
    BHV_DTAP_PEEKABOO,
    BHV_DTAP_STARRY,

    // Dual-Pad Chord (P2: POOL_BOTH)
    BHV_BOTH_HEARTS,
    BHV_BOTH_HOP,
    BHV_BOTH_SQUEEZE,
    BHV_BOTH_SHY_BLUSH,
    BHV_BOTH_DOUBLE_BOING,

    // Hold & Swipe (P2: POOL_HOLD_* / POOL_SWIPE_*)
    BHV_HOLD_LEAN_SQUINT,
    BHV_HOLD_PURR,
    BHV_HOLD_MELT,
    BHV_HOLD_ASLEEP,
    BHV_HOLD_RELEASE_SIGH,
    BHV_HOLD_RELEASE_HOP,
    BHV_PET_FOLLOW,
    BHV_PET_MELT,
    BHV_PET_CHASE,
    BHV_FLICK_DIZZY,
    BHV_STROKE_COMBO_BLISS,

    // Arcs, Echo & Secret Codes (P3 / P2)
    BHV_WARY_SQUINT,
    BHV_HUFF,
    BHV_SPAM_GRUMPY,
    BHV_SPAM_DIZZY,
    BHV_TURN_AWAY,
    BHV_SULK_A,
    BHV_SULK_B,
    BHV_SULK_TWITCH,
    BHV_SULK_PEEK,
    BHV_FORGIVE_RELUCTANT,
    BHV_FORGIVE_MELT,
    BHV_LOOK_FOR_YOU,
    BHV_LONELY_SIGH,
    BHV_SULK_LITE,
    BHV_REUNION_RELIEF,
    BHV_REUNION_BURST,
    BHV_ECHO_PROUD,
    BHV_CODE_XMAS,
    BHV_CODE_HELLO,
    BHV_CODE_HEART_RAIN,
    BHV_CODE_STARLIGHT,
    BHV_CODE_PARTY,

    // Ambient Idle: Common (P0)
    BHV_IDLE_LOOK_AROUND,
    BHV_IDLE_LOOK_UP,
    BHV_IDLE_QUICK_SCAN,
    BHV_IDLE_EYE_STRETCH,
    BHV_IDLE_HUM_BOB,
    BHV_IDLE_SMILE_SMALL,
    BHV_IDLE_CAT_SMILE,
    BHV_IDLE_SLOW_BLINK,
    BHV_IDLE_SKEPTICAL,
    BHV_IDLE_WHISTLE,
    BHV_IDLE_DAYDREAM,
    BHV_IDLE_CONTENT_SWAY,

    // Ambient Idle: Uncommon (P0)
    BHV_IDLE_YAWN,
    BHV_IDLE_SNEEZE,
    BHV_IDLE_EMBARRASSED,
    BHV_IDLE_HICCUP,
    BHV_IDLE_SPARKLE_EYES,
    BHV_IDLE_PUFF_CHEEKS,

    // Ambient Idle: Rare (P0)
    BHV_IDLE_SLEEP_MID_BLINK,
    BHV_IDLE_BLOW_HEART,
    BHV_IDLE_TINY_DANCE,
    BHV_IDLE_SHOOTING_STAR,

    // Ambient Idle: Ultra (P0)
    BHV_IDLE_GHOST_BLINK,
    BHV_IDLE_STARRY_NIGHT,
    BHV_IDLE_HEARTBEAT,

    // Mood-Idle Pools (P1)
    BHV_SLEEPY_SLOW_NOD,
    BHV_SLEEPY_NOD_JERK,
    BHV_SLEEPY_YAWN_BIG,
    BHV_HUNGRY_RUMBLE,
    BHV_HUNGRY_SIGH,
    BHV_PLAYFUL_BOUNCE,
    BHV_PLAYFUL_WIGGLE_WINK,
    BHV_BLISS_SWAY,
    BHV_BLISS_HUM_NOTES,
    BHV_ANNOYED_HUFF,
    BHV_ANNOYED_GLARE,
    BHV_LONELY_POUT,
    BHV_LONELY_ATTN_BLINK,

    // Seasonal (Dec 20 - Jan 3)
    BHV_XMAS_SNOW_CATCH,
    BHV_XMAS_SPARKLE_LIGHTS,
    BHV_NEWYEAR_POP,

    // Expanded Idle & Mood-Idle Variety (108..127)
    BHV_IDLE_CURIOUS_TILT,
    BHV_IDLE_SHY_PEEK,
    BHV_IDLE_SIDE_EYE,
    BHV_IDLE_CHEEKY_WINK,
    BHV_IDLE_HAPPY_WIGGLE,
    BHV_IDLE_STARTLE_BUG,
    BHV_IDLE_PROUD_BEAM,
    BHV_IDLE_DIZZY_SHAKE,
    BHV_IDLE_LOVE_SIGH,
    BHV_LONELY_SIDE_PEEK,
    BHV_LONELY_BIG_EYES,
    BHV_LONELY_SHIVER,
    BHV_LONELY_HOPE_HOP,
    BHV_SLEEPY_HALF_YAWN,
    BHV_SLEEPY_BLINK_FIGHT,
    BHV_SLEEPY_SIDE_SLUMP,
    BHV_SLEEPY_EYE_RUB,
    BHV_ANNOYED_EYE_ROLL,
    BHV_ANNOYED_GRUMBLE,
    BHV_ANNOYED_PUFF_POUT,

    // ========================================================================
    // Wave 1 Active Expansion (128..185 — 58 Behaviors, Taper 36/10/6/3/3)
    // ========================================================================
    // Single Tap Expansion (+12)
    BHV_TAP_TONGUE_BOOP,
    BHV_TAP_SHINY_TILT,
    BHV_TAP_SMIRK_WINK,
    BHV_TAP_COZY_BLUSH,
    BHV_TAP_SHOCK_GASP,
    BHV_TAP_DEADPAN,
    BHV_TAP_GRIN_POP,
    BHV_TAP_CHEEKY_TEASE,
    BHV_TAP_PUPPY_PLEAD,
    BHV_TAP_KISS_BLOW,
    BHV_TAP_ULTRA_DISCO,
    BHV_TAP_ULTRA_SWOON,

    // Double Tap Expansion (+8)
    BHV_DTAP_GOOFY_TONGUE,
    BHV_DTAP_GRIN_ZOOM,
    BHV_DTAP_SHINY_WONDER,
    BHV_DTAP_SMIRK_DASH,
    BHV_DTAP_HOLLOW_GASP,
    BHV_DTAP_FAKE_KO,
    BHV_DTAP_CHEEKY_PEEK,
    BHV_DTAP_ULTRA_SHOWTIME,

    // Dual-Pad Chord Expansion (+8)
    BHV_BOTH_CHEER_GRIN,
    BHV_BOTH_COZY_SQUISH,
    BHV_BOTH_GASP_SPARKLE,
    BHV_BOTH_VIBRATE_JOY,
    BHV_BOTH_SMUG_GRIN,
    BHV_BOTH_KISS_POP,
    BHV_BOTH_SHINY_ADORE,
    BHV_BOTH_ULTRA_FIREWORKS,

    // Hold Single / Hold Both / Hold Release Expansion (+9)
    BHV_HOLD_SNUGGLE_COZY,
    BHV_HOLD_SHINY_CLING,
    BHV_HOLD_SMIRK_LEAN,
    BHV_HOLD_COZY_BASK,
    BHV_HOLD_PURR_WIGGLE,
    BHV_HOLD_KISS_MELT,
    BHV_HOLD_REL_TONGUE_POP,
    BHV_HOLD_REL_GRIN_BOUNCE,
    BHV_HOLD_REL_SHINY_MISS,

    // Swipe Slow & Swipe Fast Expansion (+7)
    BHV_SWIPE_COZY_SWAY,
    BHV_SWIPE_SHINY_BEAM,
    BHV_SWIPE_PURR_BLUSH,
    BHV_SWIPE_KISS_BLISS,
    BHV_FLICK_DODGE_DUCK,
    BHV_FLICK_DEADPAN,
    BHV_FLICK_KO_SPIN,

    // Alternating L-R-L-R Tap Expansion (+5)
    BHV_ALT_GROOVE_SWAY,
    BHV_ALT_TICKLE_GRIN,
    BHV_ALT_DRUMROLL_BOUNCE,
    BHV_ALT_TONGUE_BOOGIE,
    BHV_ALT_STAR_PARTY,

    // Spam, Annoyance & Reunion Variants (+5)
    BHV_SPAM_DEADPAN,
    BHV_SPAM_KO_OVERLOAD,
    BHV_HUFF_SASSY,
    BHV_WARY_FLAT,
    BHV_REUNION_SHINY_HOP,

    // New Secret Codes (+4)
    BHV_CODE_KO_FAKE,
    BHV_CODE_GREMLIN,
    BHV_CODE_KISS_STORM,
    BHV_CODE_ZOOMIES,

    BHV_COUNT
};

constexpr uint8_t BHV_NONE = 0xFF;

// ============================================================================
// Behavior Record (PROGMEM)
// ============================================================================
struct Behavior {
    uint8_t     id;
    uint8_t     pool;
    uint8_t     family;
    uint8_t     weight;
    uint8_t     tier:2;
    uint8_t     prio:3;
    uint8_t     nonInt:1;
    uint8_t     mirror:1;
    uint8_t     once:1;
    uint8_t     bondMin;
    uint8_t     bondMax;
    uint8_t     moodMask;
    uint8_t     timeMask;
    uint8_t     seasonMask;
    uint8_t     maxEnergyPct; // 100 = no upper energy limit (e.g. yawn = 70)
    int8_t      aff[5];       // Axis affinities: {A, N, R, E, C}
    int8_t      traitW[3];    // Trait weights:   {cuddly, playful, sassy}
    uint16_t    cooldown_s;
    uint8_t     next1;
    uint8_t     next2;
    uint8_t     p1;
    uint8_t     p2;
    const Clip* clip;
};

// ============================================================================
// Content Accessor API
// ============================================================================
const BasePose& content_base_pose(MoodId mood);
const Behavior* content_behavior(BehaviorId id);
const Behavior* content_behavior_at(size_t index);
size_t          content_behavior_count();