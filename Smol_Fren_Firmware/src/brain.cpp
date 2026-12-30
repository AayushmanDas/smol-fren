#include "brain.h"

#include <math.h>
#include <string.h>

// ============================================================================
// Internal Enums & Constants
// ============================================================================
enum ArcId : uint8_t {
    ARC_NONE      = 0,
    ARC_ANNOYANCE = 1,
    ARC_BLISS     = 2,
    ARC_NEGLECT   = 3
};

enum AnnoyState : uint8_t {
    ANN_WARY      = 0,
    ANN_GRUMPY    = 1,
    ANN_DIZZY     = 2,
    ANN_TURN_AWAY = 3,
    ANN_SULK      = 4,
    ANN_PEEK      = 5,
    ANN_FORGIVE   = 6
};

enum BlissState : uint8_t {
    BLISS_PLEASED   = 0,
    BLISS_PEAK      = 1,
    BLISS_AFTERGLOW = 2
};

enum NeglectState : uint8_t {
    NEG_NONE      = 0,
    NEG_LOOK      = 1,
    NEG_SIGH      = 2,
    NEG_SULK_LITE = 3
};

// Local mirrors of hw.h BatteryEventMask bits (keeps brain.cpp free of hw.h)
static constexpr uint8_t BATT_BIT_PLUG     = 1 << 0;
static constexpr uint8_t BATT_BIT_UNPLUG   = 1 << 1;
static constexpr uint8_t BATT_BIT_LOW      = 1 << 2;
static constexpr uint8_t BATT_BIT_CRITICAL = 1 << 3;

struct HistEntry {
    uint8_t  id;
    uint8_t  family;
    uint32_t t_sec;
};

// ============================================================================
// Internal Brain State
// ============================================================================
static uint32_t g_rng = 0x12345678UL;

// 5 Continuous Mood Axes [0.0, 1.0]
static float g_A = 0.70f; // Affection (persisted)
static float g_N = 0.00f; // Annoyance
static float g_R = 0.20f; // Arousal
static float g_E = 1.00f; // Energy
static float g_C = 0.00f; // Boredom

// Discrete Mood + 3 s Hysteresis
static MoodId g_mood          = MOOD_CONTENT;
static MoodId g_cand_mood     = MOOD_CONTENT;
static float  g_cand_hold_s   = 0.0f;
static float  g_mood_eval_acc = 0.0f;

// Bond, Traits & Persistent Counters
static uint8_t  g_save_flags     = 0;
static uint32_t g_bond_xp        = 0;
static uint32_t g_total_pets     = 0;
static uint32_t g_total_wakeups  = 0;
static uint32_t g_last_sleep_ep  = 0;
static uint32_t g_last_known_ep  = 0;
static uint16_t g_xp_today       = 0;
static uint32_t g_xp_day_index   = 0;
static uint8_t  g_trait_cuddly   = TRAIT_DEFAULT;
static uint8_t  g_trait_playful  = TRAIT_DEFAULT;
static uint8_t  g_trait_sassy    = TRAIT_DEFAULT;
static int8_t   g_trait_delta_day[3] = { 0, 0, 0 };
static uint8_t  g_seen[32]       = {};
static uint16_t g_last_saved_crc = 0;
static bool     g_save_dirty     = false;

// Context Memory (§2.6.2)
static float    g_sec_since_touch   = 0.0f;
static float    g_sec_awake         = 0.0f;
static uint8_t  g_tap_streak[2]     = { 0, 0 };
static uint8_t  g_tap_streak_any    = 0;
static uint32_t g_last_tap_ms       = 0;
static uint8_t  g_chord_streak      = 0;
static uint32_t g_last_chord_ms     = 0;
static uint8_t  g_last_side         = SIDE_LEFT;
static float    g_aff_session_gain  = 0.0f;
static uint8_t  g_taps_this_min     = 0;
static float    g_energy_gain_min   = 0.0f;
static float    g_min_window_s      = 0.0f;
static uint8_t  g_slow_swipe_cnt    = 0;
static float    g_hold_acc_s        = 0.0f;
static uint8_t  g_alt_tap_cnt       = 0;
static uint8_t  g_alt_last_pad      = 0xFF;

// Anti-Repetition History Ring & Cooldowns
static HistEntry g_hist[16];
static uint8_t   g_hist_head = 0;
static uint8_t   g_hist_cnt  = 0;
static uint32_t  g_last_played_sec[BHV_COUNT];

// Rarity Clocks & Lockouts (§2.6.8)
static float g_tier_clock[3]     = { 0.0f, 0.0f, 0.0f }; // U, R, X
static float g_last_special_s    = 999.0f;
static float g_last_ultra_s      = 9999.0f;
static float g_last_roll_awake_s = 0.0f;

// Emotional Arcs (§2.6.10)
static ArcId   g_arc_id          = ARC_NONE;
static uint8_t g_arc_state       = 0;
static float   g_arc_state_s     = 0.0f;
static float   g_sulk_timer_s    = 0.0f;
static float   g_bliss_meter     = 0.0f;
static float   g_afterglow_s     = 0.0f;
static uint8_t g_neglect_stage   = NEG_NONE;
static bool    g_holding_both    = false;
static float   g_hold_both_s     = 0.0f;
static bool    g_pet_to_sleep    = false;

// Active Playback, Queue & Idle Scheduler
static BehaviorId  g_cur_bhv        = (BehaviorId)BHV_NONE;
static uint8_t     g_cur_prio       = 0;
static bool        g_cur_non_int    = false;
static bool        g_cur_mirror     = false;
static bool        g_req_pending    = false;
static ClipRequest g_req            = {};

static bool         g_queued_ev_valid   = false;
static GestureEvent g_queued_ev         = {};
static uint32_t     g_queued_ev_ms      = 0;
static bool         g_queued_echo_valid = false;
static EchoPattern  g_queued_echo       = {};

static float g_idle_timer_s = 5.0f;

// Echo Replay Queue (plays back user tap rhythm via winks)
static EchoPattern g_echo_play      = {};
static uint8_t     g_echo_idx       = 0;
static uint32_t    g_echo_next_ms   = 0;
static bool        g_echo_active    = false;

// Time, Season, Battery & Lifecycle Flags
static uint8_t g_time_bucket      = TM_DAY;
static uint8_t g_season_mask      = SM_ANY;
static bool    g_is_hungry        = false;
static bool    g_is_charging      = false;
static bool    g_wants_sleep      = false;
static bool    g_sleep_after_clip = false;
static bool    g_belly_pending    = false;
static bool    g_had_gesture      = false;
static float   g_charge_sleep_s   = -1.0f;
static GazeMode g_gaze_mode       = GAZE_WANDER;
static int8_t  g_swipe_gaze_x     = 0;

// ============================================================================
// Pure Utility Helpers (RNG, Clamp, Civil Calendar, CRC16)
// ============================================================================
static inline float clamp_f(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static uint32_t rng_next() {
    uint32_t x = g_rng;
    if (x == 0) x = 0x5F46A1B2UL;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static float rng_01() {
    return (float)(rng_next() & 0x00FFFFFFUL) / 16777216.0f;
}

uint16_t brain_crc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t b = 0; b < 8; ++b) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

// Civil calendar conversion from Unix epoch (Howard Hinnant algorithm, TZ-free)
static void epoch_to_mdh(uint32_t epoch, uint8_t& out_month, uint8_t& out_day, uint8_t& out_hour) {
    uint32_t days = epoch / 86400UL;
    out_hour = (uint8_t)((epoch % 86400UL) / 3600UL);

    int32_t z   = (int32_t)days + 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp  = (5 * doy + 2) / 153;
    out_day   = (uint8_t)(doy - (153 * mp + 2) / 5 + 1);
    out_month = (uint8_t)(mp + (mp < 10 ? 3 : -9));
}

static void update_time_and_season(uint32_t now_epoch) {
    if (now_epoch < 1700000000UL) {
        g_time_bucket = TM_DAY;
        g_season_mask = SM_ANY;
        return;
    }
    uint8_t month = 1, day = 1, hour = 12;
    epoch_to_mdh(now_epoch, month, day, hour);

    if (hour >= 23 || hour < 5)       g_time_bucket = TM_NIGHT;
    else if (hour >= 5 && hour < 11)  g_time_bucket = TM_MORNING;
    else if (hour >= 11 && hour < 18) g_time_bucket = TM_DAY;
    else                              g_time_bucket = TM_EVENING;

    uint8_t sm = SM_ANY;
    if ((month == XMAS_START_MONTH && day >= XMAS_START_DAY) ||
        (month == XMAS_END_MONTH   && day <= XMAS_END_DAY)) {
        sm |= SM_XMAS;
    }
    if ((month == 12 && day == 31) || (month == 1 && day == 1)) {
        sm |= SM_NEWYEAR;
    }
    g_season_mask = sm;
}

static uint8_t compute_bond_level(uint32_t xp) {
    for (int i = 4; i >= 0; --i) {
        if (xp >= BOND_THRESHOLDS[i]) return (uint8_t)(i + 1);
    }
    return 1;
}

static void add_bond_xp(uint16_t delta) {
    if (delta == 0 || g_xp_today >= BOND_DAILY_XP_CAP) return;
    uint16_t room = BOND_DAILY_XP_CAP - g_xp_today;
    uint16_t add  = (delta > room) ? room : delta;
    uint8_t  old_lvl = compute_bond_level(g_bond_xp);
    g_bond_xp  += add;
    g_xp_today += add;
    g_save_dirty = true;
    (void)old_lvl;
}

static void nudge_trait(uint8_t idx, int8_t delta) {
    if (idx > 2 || delta == 0) return;
    int16_t next_day = (int16_t)g_trait_delta_day[idx] + delta;
    if (next_day > (int16_t)TRAIT_DAILY_MAX_DELTA)  delta = (int8_t)(TRAIT_DAILY_MAX_DELTA - g_trait_delta_day[idx]);
    if (next_day < -(int16_t)TRAIT_DAILY_MAX_DELTA) delta = (int8_t)(-(int16_t)TRAIT_DAILY_MAX_DELTA - g_trait_delta_day[idx]);
    if (delta == 0) return;

    g_trait_delta_day[idx] = (int8_t)(g_trait_delta_day[idx] + delta);
    uint8_t* ptr = (idx == 0) ? &g_trait_cuddly : (idx == 1 ? &g_trait_playful : &g_trait_sassy);
    int16_t val  = (int16_t)(*ptr) + delta;
    *ptr = (uint8_t)(val < 0 ? 0 : (val > 255 ? 255 : val));
    g_save_dirty = true;
}

static void add_affection(float raw_delta) {
    if (raw_delta <= 0.0f) return;
    float cuddly_mult = 1.0f + 0.5f * ((float)g_trait_cuddly - 128.0f) / 128.0f;
    float delta = raw_delta * cuddly_mult;
    if (g_aff_session_gain + delta > AFF_SESSION_CAP) {
        delta = AFF_SESSION_CAP - g_aff_session_gain;
    }
    if (delta <= 0.0f) return;
    g_aff_session_gain += delta;
    g_A = clamp_f(g_A + delta, 0.0f, 1.0f);
    g_save_dirty = true;
}

static void add_annoyance(float raw_delta) {
    if (raw_delta <= 0.0f) return;
    float sassy_mult = (g_trait_sassy > 150) ? 1.3f : 1.0f;
    g_N = clamp_f(g_N + raw_delta * sassy_mult, 0.0f, 1.0f);
}

static bool is_seen(uint8_t id) {
    if (id >= 255) return true;
    return (g_seen[id >> 3] & (1u << (id & 7))) != 0;
}

static void mark_seen(uint8_t id) {
    if (id >= 255) return;
    uint8_t bit = (uint8_t)(1u << (id & 7));
    if ((g_seen[id >> 3] & bit) == 0) {
        g_seen[id >> 3] |= bit;
        g_save_dirty = true;
    }
}

static void record_history(const Behavior* b) {
    g_hist[g_hist_head] = { b->id, b->family, (uint32_t)g_sec_awake };
    g_hist_head = (uint8_t)((g_hist_head + 1) & 15);
    if (g_hist_cnt < 16) ++g_hist_cnt;
    if (b->id < BHV_COUNT) {
        g_last_played_sec[b->id] = (uint32_t)g_sec_awake;
    }
    mark_seen(b->id);

    // Only ambient idle specials reset idle rarity pity/lockout clocks
    if (b->pool == POOL_IDLE_AMBIENT && b->tier >= TIER_UNCOMMON) {
        g_tier_clock[b->tier - 1] = 0.0f;
        g_last_special_s = 0.0f;
        if (b->tier == TIER_ULTRA) {
            g_last_ultra_s = 0.0f;
        }
    }
}

// ============================================================================
// Behavior Dispatch, Utility Scoring & Rarity Rolls (§2.6.6 - §2.6.8)
// ============================================================================
static bool dispatch_behavior(BehaviorId id, bool mirror, bool force = false) {
    const Behavior* b = content_behavior(id);
    if (!b || !b->clip) return false;

    if (!force && g_cur_bhv != (BehaviorId)BHV_NONE) {
        if (b->prio < g_cur_prio) return false;
        if (g_cur_non_int && b->prio < 5) return false;
    }

    g_cur_bhv     = id;
    g_cur_prio    = b->prio;
    g_cur_non_int = (b->nonInt != 0);
    g_cur_mirror  = (b->mirror != 0) ? mirror : false;

    g_req.clip    = b->clip;
    g_req.id      = id;
    g_req.mirror  = g_cur_mirror;
    g_req.prio    = b->prio;
    g_req.non_int = g_cur_non_int;
    g_req_pending = true;

    record_history(b);
    return true;
}

static float novelty_factor(const Behavior* b) {
    float f = 1.0f;
    for (uint8_t age = 0; age < g_hist_cnt; ++age) {
        uint8_t idx = (uint8_t)((g_hist_head + 16 - 1 - age) & 15);
        const HistEntry& h = g_hist[idx];
        if (h.id == b->id) {
            if (age < 4)       f *= 0.05f;
            else if (age < 8)  f *= 0.25f;
            else               f *= 0.60f;
            break;
        }
    }
    if (b->family != FAM_NONE) {
        uint8_t check = g_hist_cnt < 2 ? g_hist_cnt : 2;
        for (uint8_t age = 0; age < check; ++age) {
            uint8_t idx = (uint8_t)((g_hist_head + 16 - 1 - age) & 15);
            if (g_hist[idx].family == b->family) {
                f *= 0.50f;
                break;
            }
        }
    }
    return f;
}

static float score_behavior(const Behavior* b, uint8_t ladder_step) {
    float axes[5] = { g_A, g_N, g_R, g_E, g_C };
    float mood_fit = 1.0f;
    for (int i = 0; i < 5; ++i) {
        mood_fit += ((float)b->aff[i] * 0.25f) * (axes[i] - 0.5f) * 2.0f;
    }
    mood_fit = clamp_f(mood_fit, 0.05f, 3.0f);

    float traits[3] = {
        ((float)g_trait_cuddly  - 128.0f) / 128.0f,
        ((float)g_trait_playful - 128.0f) / 128.0f,
        ((float)g_trait_sassy   - 128.0f) / 128.0f
    };
    float trait_fit = 1.0f;
    for (int i = 0; i < 3; ++i) {
        trait_fit += ((float)b->traitW[i] * 0.25f) * traits[i];
    }
    trait_fit = clamp_f(trait_fit, 0.30f, 2.0f);

    float time_fit = 1.0f;
    if (b->timeMask != TM_ANY) {
        time_fit = (b->timeMask & g_time_bucket) ? 1.5f : 0.8f;
    }

    float nov   = novelty_factor(b);
    float fresh = is_seen(b->id) ? 1.0f : 1.5f;

    // Escalation ladder boosts for consecutive same-pad taps (§2.6.9)
    float ladder = 1.0f;
    if (ladder_step == 2 && (b->id == BHV_TAP_WINK || b->id == BHV_TAP_GIGGLE ||
                             b->id == BHV_TAP_TONGUE_BOOP || b->id == BHV_TAP_SMIRK_WINK)) {
        ladder = 2.0f;
    } else if (ladder_step == 3 && (b->id == BHV_TAP_DOUBLE_TAKE || b->id == BHV_TAP_TICKLISH_FIT ||
                                    b->id == BHV_TAP_CHEEKY_TEASE || b->id == BHV_TAP_GRIN_POP)) {
        ladder = 2.5f;
    }

    return (float)b->weight * mood_fit * trait_fit * time_fit * nov * fresh * ladder;
}

static BehaviorId pick_from_pool(PoolId pool, RarityTier max_tier, uint8_t ladder_step = 0) {
    uint8_t bond     = compute_bond_level(g_bond_xp);
    uint8_t mood_bit = (uint8_t)(1u << (uint8_t)g_mood);
    uint8_t e_pct    = (uint8_t)(g_E * 100.0f);
    uint32_t now_s   = (uint32_t)g_sec_awake;

    // Pass 0: strict cooldown & non-repeat; Pass 1: relax cooldown/repeat so touches never fall back to idle blink
    for (int pass = 0; pass < 2; ++pass) {
        for (int tier = (int)max_tier; tier >= (int)TIER_COMMON; --tier) {
            BehaviorId cands[48];
            float      scores[48];
            size_t     n = 0;
            float      total = 0.0f;

            for (size_t i = 0; i < content_behavior_count(); ++i) {
                const Behavior* b = content_behavior_at(i);
                if (!b || b->pool != (uint8_t)pool || b->tier != (uint8_t)tier) continue;
                if (bond < b->bondMin || bond > b->bondMax) continue;
                if ((b->moodMask & mood_bit) == 0) continue;
                if (e_pct > b->maxEnergyPct) continue;
                if (b->seasonMask != SM_ANY && (b->seasonMask & g_season_mask) == 0) continue;
                if (pass == 0) {
                    if (b->id == (uint8_t)g_cur_bhv) continue;
                    if (b->cooldown_s > 0 && g_last_played_sec[b->id] > 0 &&
                        (now_s - g_last_played_sec[b->id]) < b->cooldown_s) {
                        continue;
                    }
                }
                if (n < 48) {
                    float s = score_behavior(b, ladder_step);
                    if (s > 0.001f) {
                        cands[n]  = (BehaviorId)b->id;
                        scores[n] = s;
                        total    += s;
                        ++n;
                    }
                }
            }

            if (n > 0 && total > 0.0f) {
                float r   = rng_01() * total;
                float acc = 0.0f;
                for (size_t i = 0; i < n; ++i) {
                    acc += scores[i];
                    if (r <= acc) return cands[i];
                }
                return cands[n - 1];
            }
        }
    }
    return BHV_IDLE_SLOW_BLINK;
}

static RarityTier roll_idle_tier() {
    float dt = g_sec_awake - g_last_roll_awake_s;
    g_last_roll_awake_s = g_sec_awake;
    if (dt <= 0.0f || g_last_special_s < TIER_LOCKOUT_S) {
        return TIER_COMMON;
    }

    auto roll_one = [&](float mean_s, float since_s) -> bool {
        float base_p = 1.0f - expf(-dt / mean_s);
        float pity   = 1.0f + clamp_f(since_s / (2.0f * mean_s), 0.0f, 1.0f);
        return rng_01() < clamp_f(base_p * pity, 0.0f, 0.95f);
    };

    if (g_last_ultra_s >= ULTRA_LOCKOUT_S && roll_one(TIER_MEAN_ULTRA_S, g_tier_clock[2])) {
        return TIER_ULTRA;
    }
    if (roll_one(TIER_MEAN_RARE_S, g_tier_clock[1])) {
        return TIER_RARE;
    }
    if (roll_one(TIER_MEAN_UNCOMMON_S, g_tier_clock[0])) {
        return TIER_UNCOMMON;
    }
    return TIER_COMMON;
}

static RarityTier roll_reaction_tier() {
    float r = rng_01();
    if (r < 0.015f) return TIER_ULTRA;    // 1.5%
    if (r < 0.070f) return TIER_RARE;     // 5.5%
    if (r < 0.250f) return TIER_UNCOMMON; // 18.0%
    return TIER_COMMON;                   // 75.0%
}

static void schedule_next_idle() {
    float base   = 4.0f + rng_01() * 6.0f; // uniform(4, 10) s
    float e_mult = 1.0f + (1.0f - g_E);    // 1.0..2.0 as E falls
    float c_mult = 1.0f - 0.3f * g_C;      // 1.0..0.7 as boredom rises
    g_idle_timer_s = base * e_mult * c_mult;
}

// ============================================================================
// Discrete Mood Evaluation with 3-Second Hysteresis (§2.6.5)
// ============================================================================
static MoodId evaluate_raw_mood() {
    if (g_is_hungry)           return MOOD_HUNGRY;
    if (g_N >= 0.75f)          return MOOD_SULKING;
    if (g_N >= 0.60f)          return MOOD_ANNOYED;
    if (g_mood == MOOD_SULKING && g_N >= 0.30f) return MOOD_SULKING;
    if (g_mood == MOOD_ANNOYED && g_N >= 0.30f) return MOOD_ANNOYED;
    if (g_afterglow_s > 0.0f)  return MOOD_BLISSFUL;
    if ((g_R >= 0.60f && g_N < 0.30f) || (g_mood == MOOD_PLAYFUL && g_R >= 0.35f && g_N < 0.30f)) {
        return MOOD_PLAYFUL;
    }
    if (g_E < 0.30f || (g_mood == MOOD_SLEEPY && g_E <= 0.38f)) return MOOD_SLEEPY;
    if (g_C >= 0.60f)          return MOOD_LONELY;
    return MOOD_CONTENT;
}

static void update_mood(float dt_s) {
    MoodId raw = evaluate_raw_mood();
    if (raw == g_mood) {
        g_cand_mood   = g_mood;
        g_cand_hold_s = 0.0f;
        return;
    }
    // Immediate drop out of LONELY on touch or into HUNGRY/SULKING
    if (g_mood == MOOD_LONELY && g_C < 0.30f) {
        g_mood = raw;
        return;
    }
    if (raw == g_cand_mood) {
        g_cand_hold_s += dt_s;
        if (g_cand_hold_s >= MOOD_HYSTERESIS_S) {
            g_mood        = raw;
            g_cand_hold_s = 0.0f;
        }
    } else {
        g_cand_mood   = raw;
        g_cand_hold_s = 0.0f;
    }
}

static PoolId mood_idle_pool(MoodId m) {
    switch (m) {
        case MOOD_SLEEPY:   return POOL_IDLE_SLEEPY;
        case MOOD_HUNGRY:   return POOL_IDLE_HUNGRY;
        case MOOD_PLAYFUL:  return POOL_IDLE_PLAYFUL;
        case MOOD_BLISSFUL: return POOL_IDLE_BLISS;
        case MOOD_ANNOYED:  return POOL_IDLE_ANNOYED;
        case MOOD_LONELY:   return POOL_IDLE_LONELY;
        default:            return POOL_IDLE_AMBIENT;
    }
}

// ============================================================================
// Multi-Stage Emotional Arc Handlers (§2.6.10)
// ============================================================================
static void enter_arc(ArcId id, uint8_t state) {
    g_arc_id      = id;
    g_arc_state   = state;
    g_arc_state_s = 0.0f;
    if (id == ARC_ANNOYANCE && (state == ANN_TURN_AWAY || state == ANN_SULK)) {
        g_gaze_mode = (g_last_side == SIDE_LEFT) ? GAZE_AVERT_RIGHT : GAZE_AVERT_LEFT;
    }
}

static void exit_arc() {
    g_arc_id      = ARC_NONE;
    g_arc_state   = 0;
    g_arc_state_s = 0.0f;
    g_sulk_timer_s = 0.0f;
    g_gaze_mode   = GAZE_WANDER;
}

static bool arc_intercept_gesture(const GestureEvent& ev) {
    if (g_arc_id == ARC_ANNOYANCE) {
        bool mir = (g_last_side == SIDE_RIGHT);

        if (g_arc_state == ANN_SULK || g_arc_state == ANN_TURN_AWAY) {
            if (ev.type == GEV_HOLD_START && ev.side == SIDE_BOTH) {
                enter_arc(ARC_ANNOYANCE, ANN_PEEK);
                dispatch_behavior(BHV_SULK_PEEK, mir, true);
                return true;
            }
            if (ev.type == GEV_HOLD_TICK && ev.side == SIDE_BOTH) {
                return true; // Let soothing tick progress
            }
            if (ev.type == GEV_TAP || ev.type == GEV_DOUBLE_TAP || ev.type == GEV_TAP_BOTH) {
                add_annoyance(0.03f); // 0.3x normal so sulk cannot deadlock
                dispatch_behavior(BHV_SULK_TWITCH, mir, true);
                return true;
            }
        } else if (g_arc_state == ANN_PEEK) {
            if (ev.type == GEV_HOLD_TICK && ev.side == SIDE_BOTH && g_arc_state_s >= 1.2f) {
                // Sassy trait reward: melt out of sulk
                add_affection(0.05f);
                nudge_trait(2, 2); // +2 sassy
                g_N = 0.0f;
                exit_arc();
                dispatch_behavior(BHV_FORGIVE_MELT, false, true);
                return true;
            }
        }
    }
    return false;
}

static void advance_arc_on_clip_end() {
    bool mir = (g_last_side == SIDE_RIGHT);

    if (g_arc_id == ARC_ANNOYANCE) {
        switch (g_arc_state) {
            case ANN_GRUMPY:
            case ANN_DIZZY:
                if (g_N >= 0.75f) {
                    enter_arc(ARC_ANNOYANCE, ANN_TURN_AWAY);
                    g_sulk_timer_s = 0.0f;
                    dispatch_behavior(BHV_TURN_AWAY, mir, true);
                } else {
                    exit_arc();
                }
                break;
            case ANN_TURN_AWAY:
                enter_arc(ARC_ANNOYANCE, ANN_SULK);
                dispatch_behavior(BHV_SULK_A, mir, true);
                break;
            case ANN_SULK:
                if (g_N < 0.30f || g_sulk_timer_s >= SULK_MAX_DURATION_S) {
                    g_N = 0.15f;
                    exit_arc();
                    dispatch_behavior(BHV_FORGIVE_RELUCTANT, mir, true);
                } else {
                    BehaviorId sulk_clip = (rng_01() < 0.5f) ? BHV_SULK_A : BHV_SULK_B;
                    dispatch_behavior(sulk_clip, mir, true);
                }
                break;
            case ANN_PEEK:
                if (g_holding_both) {
                    add_affection(0.05f);
                    nudge_trait(2, 2);
                    g_N = 0.0f;
                    exit_arc();
                    dispatch_behavior(BHV_FORGIVE_MELT, false, true);
                } else {
                    enter_arc(ARC_ANNOYANCE, ANN_SULK);
                    dispatch_behavior(BHV_SULK_A, mir, true);
                }
                break;
            default:
                exit_arc();
                break;
        }
    } else if (g_arc_id == ARC_BLISS) {
        if (g_arc_state == BLISS_PEAK) {
            g_afterglow_s = AFTERGLOW_DURATION_S *
                            (1.0f + 0.35f * ((float)g_trait_cuddly - 128.0f) / 128.0f);
            g_mood = MOOD_BLISSFUL;
            exit_arc();
        }
    }
}

// ============================================================================
// Public Persistence & Init API
// ============================================================================
void brain_init(uint32_t rng_seed) {
    g_rng = (rng_seed != 0) ? rng_seed : 0x5F461337UL;

    g_A = 0.70f; g_N = 0.0f; g_R = 0.20f; g_E = 1.0f; g_C = 0.0f;
    g_mood = MOOD_CONTENT; g_cand_mood = MOOD_CONTENT; g_cand_hold_s = 0.0f;

    g_save_flags    = 0;
    g_bond_xp       = 0;
    g_total_pets    = 0;
    g_total_wakeups = 0;
    g_last_sleep_ep = 0;
    g_last_known_ep = 0;
    g_xp_today      = 0;
    g_xp_day_index  = 0;
    g_trait_cuddly  = TRAIT_DEFAULT;
    g_trait_playful = TRAIT_DEFAULT;
    g_trait_sassy   = TRAIT_DEFAULT;
    memset(g_trait_delta_day, 0, sizeof(g_trait_delta_day));
    memset(g_seen, 0, sizeof(g_seen));
    memset(g_hist, 0, sizeof(g_hist));
    memset(g_last_played_sec, 0, sizeof(g_last_played_sec));

    g_hist_head = 0; g_hist_cnt = 0;
    g_sec_since_touch = 0.0f; g_sec_awake = 0.0f;
    g_tap_streak[0] = g_tap_streak[1] = 0; g_tap_streak_any = 0;
    g_aff_session_gain = 0.0f;
    g_arc_id = ARC_NONE; g_arc_state = 0; g_sulk_timer_s = 0.0f;
    g_bliss_meter = 0.0f; g_afterglow_s = 0.0f; g_neglect_stage = NEG_NONE;
    g_holding_both = false; g_hold_both_s = 0.0f; g_pet_to_sleep = false;

    g_cur_bhv = (BehaviorId)BHV_NONE; g_cur_prio = 0; g_cur_non_int = false;
    g_req_pending = false; g_queued_ev_valid = false; g_queued_echo_valid = false;
    g_echo_active = false;
    g_wants_sleep = false; g_sleep_after_clip = false;
    g_belly_pending = false; g_had_gesture = false; g_charge_sleep_s = -1.0f;
    g_gaze_mode = GAZE_WANDER;
    g_save_dirty = false;
    schedule_next_idle();
}

bool brain_load_blob(const SaveBlob* blob, uint32_t now_epoch) {
    if (!blob || blob->magic != SAVE_MAGIC || blob->ver != SAVE_VERSION) {
        return false;
    }
    uint16_t calc = brain_crc16((const uint8_t*)blob, sizeof(SaveBlob) - sizeof(uint16_t));
    if (calc != blob->crc16) {
        return false;
    }

    // Migrate cleanly by version (ver == 1 currently)
    g_save_flags    = blob->flags;
    g_bond_xp       = blob->bondXP;
    g_total_pets    = blob->totalPets;
    g_total_wakeups = blob->totalWakeups;
    g_last_known_ep = blob->lastKnownEpoch;
    g_last_sleep_ep = blob->lastSleepEpoch;
    g_xp_today      = blob->xpToday;
    g_xp_day_index  = blob->xpDayIndex;
    g_A             = clamp_f((float)blob->affection_q8 / 255.0f, 0.0f, 1.0f);
    g_trait_cuddly  = blob->traitCuddly;
    g_trait_playful = blob->traitPlayful;
    g_trait_sassy   = blob->traitSassy;
    for (int i = 0; i < 3; ++i) g_tier_clock[i] = (float)blob->tierClock[i];
    memcpy(g_seen, blob->seen, sizeof(g_seen));

    // Roll daily XP cap & trait mean-reversion (1 per 3 days toward 128)
    uint32_t cur_day = now_epoch / 86400UL;
    if (now_epoch >= 1700000000UL && g_xp_day_index > 0 && cur_day > g_xp_day_index) {
        uint32_t days_passed = cur_day - g_xp_day_index;
        g_xp_today     = 0;
        g_xp_day_index = cur_day;
        memset(g_trait_delta_day, 0, sizeof(g_trait_delta_day));

        uint32_t revert = days_passed / 3;
        if (revert > 0) {
            auto pull = [&](uint8_t& t) {
                if (t > TRAIT_DEFAULT)      t = (t - TRAIT_DEFAULT > revert) ? (uint8_t)(t - revert) : TRAIT_DEFAULT;
                else if (t < TRAIT_DEFAULT) t = (TRAIT_DEFAULT - t > revert) ? (uint8_t)(t + revert) : TRAIT_DEFAULT;
            };
            pull(g_trait_cuddly);
            pull(g_trait_playful);
            pull(g_trait_sassy);
        }
    } else if (now_epoch >= 1700000000UL && g_xp_day_index == 0) {
        g_xp_day_index = cur_day;
    }

    g_last_saved_crc = blob->crc16;
    g_save_dirty     = false;
    return true;
}

void brain_export_blob(SaveBlob& out_blob, uint32_t now_epoch, uint32_t sleep_epoch) {
    memset(&out_blob, 0, sizeof(SaveBlob));
    out_blob.magic          = SAVE_MAGIC;
    out_blob.ver            = SAVE_VERSION;
    out_blob.flags          = g_save_flags;
    out_blob.bondXP         = g_bond_xp;
    out_blob.totalPets      = g_total_pets;
    out_blob.totalWakeups   = g_total_wakeups;
    out_blob.lastKnownEpoch = now_epoch;
    out_blob.lastSleepEpoch = (sleep_epoch != 0) ? sleep_epoch : g_last_sleep_ep;
    out_blob.xpToday        = g_xp_today;
    out_blob.xpDayIndex     = g_xp_day_index;
    out_blob.affection_q8   = (uint8_t)(clamp_f(g_A, 0.0f, 1.0f) * 255.0f + 0.5f);
    out_blob.traitCuddly    = g_trait_cuddly;
    out_blob.traitPlayful   = g_trait_playful;
    out_blob.traitSassy     = g_trait_sassy;
    for (int i = 0; i < 3; ++i) {
        float c = g_tier_clock[i];
        out_blob.tierClock[i] = (uint16_t)(c > 65535.0f ? 65535.0f : c);
    }
    memcpy(out_blob.seen, g_seen, sizeof(g_seen));
    out_blob.crc16 = brain_crc16((const uint8_t*)&out_blob, sizeof(SaveBlob) - sizeof(uint16_t));
}

bool brain_is_save_dirty() {
    return g_save_dirty;
}

void brain_mark_saved() {
    g_save_dirty = false;
}

// ============================================================================
// Wake Cascade (§2.6.11)
// ============================================================================
void brain_on_wake(uint8_t wake_pad, float vbat_mv, bool is_charging,
                   uint32_t now_epoch, uint32_t now_ms) {
    (void)now_ms;
    update_time_and_season(now_epoch);
    if (g_xp_day_index == 0 && now_epoch >= 1700000000UL) {
        g_xp_day_index = now_epoch / 86400UL;
    }

    ++g_total_wakeups;
    g_save_dirty   = true;
    g_last_side    = (wake_pad <= PAD_RIGHT) ? wake_pad : SIDE_LEFT;
    g_is_charging  = is_charging;
    g_sec_awake    = 0.0f;
    g_sec_since_touch = 0.0f;
    g_N            = 0.0f;
    g_R            = 0.25f;
    g_C            = 0.0f;
    g_had_gesture  = false;
    g_wants_sleep  = false;
    g_sleep_after_clip = false;

    uint32_t absence_s = 0;
    if (g_last_sleep_ep > 0 && now_epoch > g_last_sleep_ep) {
        absence_s = now_epoch - g_last_sleep_ep;
    }

    // Apply absence affection decay & energy restoration (§2.6.3)
    uint8_t bond = compute_bond_level(g_bond_xp);
    float abs_hr = (float)absence_s / 3600.0f;
    float aff_floor = 0.20f + 0.04f * (float)(bond - 1);
    if (abs_hr > 0.0f && g_A > aff_floor) {
        g_A = clamp_f(g_A - AFF_DECAY_PER_HR * abs_hr, aff_floor, 1.0f);
    }
    g_E = clamp_f(0.40f + ((float)absence_s / 1800.0f), 0.40f, 1.0f); // Full after 30 min

    bool mir = (g_last_side == SIDE_RIGHT);

    // 10-step Wake Cascade (First Match Wins)
    if ((g_save_flags & SAVE_FLAG_FIRST_BOOT_DONE) == 0) {
        g_save_flags |= SAVE_FLAG_FIRST_BOOT_DONE;
        g_E = 1.0f;
        dispatch_behavior(BHV_FIRST_BOOT, false, true);
    } else if (!is_charging && vbat_mv < VBAT_WAKE_EMPTY_MV) {
        g_sleep_after_clip = true;
        dispatch_behavior(BHV_WAKE_EMPTY, false, true);
    } else if (!is_charging && vbat_mv < VBAT_HUNGRY_ENTER_MV) {
        g_is_hungry = true;
        g_mood = MOOD_HUNGRY;
        dispatch_behavior(BHV_WAKE_GROGGY, false, true);
    } else if (absence_s >= 8UL * 3600UL && g_A < 0.45f) {
        dispatch_behavior(BHV_WAKE_POUT, mir, true);
    } else if (bond >= 4 && absence_s >= 3UL * 3600UL && g_A >= 0.60f) {
        dispatch_behavior(BHV_WAKE_JOY, false, true);
    } else if (g_time_bucket == TM_MORNING && absence_s >= 6UL * 3600UL) {
        dispatch_behavior(BHV_WAKE_MORNING, false, true);
    } else if (g_time_bucket == TM_NIGHT) {
        dispatch_behavior(BHV_WAKE_NIGHT, false, true);
    } else if (bond <= 2) {
        dispatch_behavior(BHV_WAKE_SHY, mir, true);
    } else if (absence_s > 0 && absence_s < 300UL) {
        dispatch_behavior(BHV_WAKE_QUICK, mir, true);
    } else {
        dispatch_behavior(BHV_WAKE_NORMAL, mir, true);
    }

    schedule_next_idle();
}

// ============================================================================
// Gesture & System Event Processing (§2.6.6 - §2.6.9)
// ============================================================================
static void process_gesture_now(const GestureEvent& ev, const EchoPattern* echo_pat, uint32_t now_ms) {
    if (g_sleep_after_clip || g_wants_sleep) {
        return;
    }
    
    // Mix touch timestamp into PRNG entropy
    g_rng ^= (now_ms * 2654435761UL) ^ ((uint32_t)ev.type << 16);

    g_had_gesture     = true;
    g_charge_sleep_s  = -1.0f; // User interacted while charging -> cancel 12s auto-sleep
    float prev_idle_s = g_sec_since_touch;
    g_sec_since_touch = 0.0f;
    g_C              *= 0.30f;

    // Energy bump on touch (capped at +0.15/min so active play can perk up out of SLEEPY)
    if (g_energy_gain_min < 0.15f) {
        float eg = (0.15f - g_energy_gain_min < 0.03f) ? (0.15f - g_energy_gain_min) : 0.03f;
        g_E = clamp_f(g_E + eg, 0.0f, 1.0f);
        g_energy_gain_min += eg;
    }

    if (ev.side <= SIDE_RIGHT) g_last_side = ev.side;
    bool mir = (g_last_side == SIDE_RIGHT);

    // P4: LONG_HOLD -> force-override any active animation with Zzz sleep sequence
    if (ev.type == GEV_LONG_HOLD) {
        exit_arc();
        g_cur_bhv           = (BehaviorId)BHV_NONE;
        g_cur_prio          = 0;
        g_cur_non_int       = false;
        g_queued_ev_valid   = false;
        g_queued_echo_valid = false;
        g_sleep_after_clip  = true;
        dispatch_behavior(BHV_SLEEP_SEQUENCE, false, true);
        return;
    }

    // Reunion reaction if returning from Neglect Arc
    if (g_neglect_stage >= NEG_LOOK) {
        bool big = (prev_idle_s >= 120.0f);
        g_neglect_stage = NEG_NONE;
        if (g_arc_id == ARC_NEGLECT) exit_arc();
        add_affection(0.02f);
        BehaviorId reunion = big
            ? ((rng_01() < 0.50f) ? BHV_REUNION_BURST : BHV_REUNION_SHINY_HOP)
            : ((rng_01() < 0.65f) ? BHV_REUNION_RELIEF : BHV_REUNION_SHINY_HOP);
        dispatch_behavior(reunion, false, true);
        return;
    }

    // Track holding-both state BEFORE arc intercept so sulk forgiveness sees it
    if (ev.type == GEV_HOLD_START && ev.side == SIDE_BOTH) {
        g_holding_both = true;
        g_hold_both_s  = 0.0f;
    } else if (ev.type == GEV_HOLD_RELEASE) {
        g_holding_both = false;
        g_hold_both_s  = 0.0f;
        if (g_arc_id != ARC_ANNOYANCE) {
            g_gaze_mode = GAZE_WANDER;
        }
    }

    // P3: Active Arc Intercept
    if (g_arc_id != ARC_NONE && arc_intercept_gesture(ev)) {
        return;
    }

    // P2: Gesture-specific axis updates & pool routing
    RarityTier rtier = roll_reaction_tier();

    switch (ev.type) {
        case GEV_TAP: {
            if (g_taps_this_min < 6) {
                add_affection(0.010f * (1.0f - g_A));
                ++g_taps_this_min;
            }
            g_R = clamp_f(g_R + 0.20f, 0.0f, 1.0f);
            add_bond_xp(1);
            ++g_total_pets;

            // Alternating L-R-L-R detection (+playful, triggers POOL_ALT_TAP groove)
            bool alt_groove = false;
            if (g_alt_last_pad != 0xFF && g_alt_last_pad != ev.side && (now_ms - g_last_tap_ms) <= 2000) {
                ++g_alt_tap_cnt;
                g_tap_streak[0] = g_tap_streak[1] = 0;
                if (g_alt_tap_cnt >= 3) {
                    nudge_trait(1, 1); // +playful
                    add_bond_xp(1);
                    g_alt_tap_cnt = 0;
                    alt_groove = true;
                }
            } else if (g_alt_last_pad == ev.side && (now_ms - g_last_tap_ms) <= 2200) {
                ++g_tap_streak[ev.side];
                g_alt_tap_cnt = 0;
            } else {
                g_tap_streak[0] = g_tap_streak[1] = 0;
                g_tap_streak[ev.side] = 1;
                g_alt_tap_cnt = 0;
            }
            g_alt_last_pad = ev.side;
            g_last_tap_ms  = now_ms;

            uint8_t step = g_tap_streak[ev.side];
            if (alt_groove) {
                BehaviorId b = pick_from_pool(POOL_ALT_TAP, rtier);
                dispatch_behavior(b, false);
            } else if (step == 4) {
                add_annoyance(0.10f);
                enter_arc(ARC_ANNOYANCE, ANN_WARY);
                dispatch_behavior((rng_01() < 0.50f) ? BHV_WARY_SQUINT : BHV_WARY_FLAT, mir);
            } else if (step >= 5) {
                add_annoyance(0.15f);
                enter_arc(ARC_ANNOYANCE, ANN_WARY);
                dispatch_behavior((rng_01() < 0.50f) ? BHV_HUFF : BHV_HUFF_SASSY, mir);
            } else {
                BehaviorId b = pick_from_pool(POOL_TOUCH, rtier, step);
                dispatch_behavior(b, mir);
            }
            break;
        }

        case GEV_DOUBLE_TAP: {
            g_R = clamp_f(g_R + 0.35f, 0.0f, 1.0f);
            add_bond_xp(2);
            nudge_trait(1, 1); // +playful
            BehaviorId b = pick_from_pool(POOL_DOUBLE, rtier);
            dispatch_behavior(b, mir);
            break;
        }

        case GEV_TAP_BOTH: {
            g_R = clamp_f(g_R + 0.35f, 0.0f, 1.0f);
            add_bond_xp(2);
            if (g_N > 0.50f) add_annoyance(0.15f);

            if ((now_ms - g_last_chord_ms) <= 2500) ++g_chord_streak;
            else g_chord_streak = 1;
            g_last_chord_ms = now_ms;

            if (g_chord_streak == 2) {
                dispatch_behavior((rng_01() < 0.50f) ? BHV_BOTH_SQUEEZE : BHV_BOTH_COZY_SQUISH, false);
            } else if (g_chord_streak >= 4 && compute_bond_level(g_bond_xp) <= 2) {
                dispatch_behavior(BHV_BOTH_SHY_BLUSH, false);
                g_chord_streak = 0;
            } else {
                BehaviorId b = pick_from_pool(POOL_BOTH, rtier);
                dispatch_behavior(b, false);
            }
            break;
        }

        case GEV_DOUBLE_TAP_BOTH: {
            g_R = clamp_f(g_R + 0.40f, 0.0f, 1.0f);
            add_bond_xp(3);
            RarityTier boost = (rtier == TIER_COMMON && rng_01() < 0.50f) ? TIER_UNCOMMON : rtier;
            BehaviorId b = pick_from_pool(POOL_BOTH, boost);
            dispatch_behavior(b, false);
            break;
        }

        case GEV_HOLD_START: {
            g_R = clamp_f(g_R + 0.10f, 0.0f, 1.0f);
            if (ev.side == SIDE_BOTH) {
                g_gaze_mode = GAZE_WANDER;
                BehaviorId b = pick_from_pool(POOL_HOLD_BOTH, rtier);
                dispatch_behavior(b, false);
            } else {
                g_gaze_mode = (ev.side == SIDE_LEFT) ? GAZE_TRACK_LEFT : GAZE_TRACK_RIGHT;
                BehaviorId b = pick_from_pool(POOL_HOLD_SINGLE, rtier);
                dispatch_behavior(b, ev.side == SIDE_RIGHT);
            }
            break;
        }

        case GEV_HOLD_TICK: {
            // 250 ms tick
            g_hold_acc_s += 0.25f;
            if (g_hold_acc_s >= 1.0f) {
                g_hold_acc_s -= 1.0f;
                add_bond_xp(1);
                static uint8_t hold_5s = 0;
                if (++hold_5s >= 5) { hold_5s = 0; nudge_trait(0, 1); } // +cuddly
            }
            if (ev.side == SIDE_BOTH) {
                g_hold_both_s += 0.25f;
                add_affection(0.005f); // +0.02/s
                g_N = clamp_f(g_N - 0.02f, 0.0f, 1.0f);
                g_bliss_meter = clamp_f(g_bliss_meter + 0.0625f, 0.0f, 4.0f); // +0.5 per 2s

                // Pet-to-sleep (§2.6.10): HOLD_BOTH >= 8s while E < 0.35
                if (g_E < 0.35f && g_hold_both_s >= 8.0f && !g_pet_to_sleep) {
                    g_pet_to_sleep     = true;
                    g_sleep_after_clip = true;
                    dispatch_behavior(BHV_HOLD_ASLEEP, false, true);
                } else if (g_bliss_meter >= 3.0f && g_arc_id != ARC_BLISS) {
                    enter_arc(ARC_BLISS, BLISS_PEAK);
                    dispatch_behavior(BHV_STROKE_COMBO_BLISS, false, true);
                }
            }
            break;
        }

        case GEV_HOLD_RELEASE: {
            if (ev.value >= 1200) {
                RarityTier boost = (ev.value >= 3500 && rtier == TIER_COMMON) ? TIER_UNCOMMON : rtier;
                BehaviorId b = pick_from_pool(POOL_HOLD_RELEASE, boost);
                dispatch_behavior(b, false);
            }
            break;
        }

        case GEV_SWIPE_SLOW: {
            add_affection(0.03f);
            g_N = clamp_f(g_N - 0.08f, 0.0f, 1.0f);
            g_R = clamp_f(g_R + 0.15f, 0.0f, 1.0f);
            add_bond_xp(2);
            ++g_total_pets;
            if (++g_slow_swipe_cnt >= 3) {
                g_slow_swipe_cnt = 0;
                nudge_trait(0, 1); // +cuddly
            }
            g_bliss_meter = clamp_f(g_bliss_meter + 1.0f, 0.0f, 4.0f);
            bool swipe_mir = (ev.side == DIR_R_TO_L);
            if (g_bliss_meter >= 3.0f) {
                enter_arc(ARC_BLISS, BLISS_PEAK);
                dispatch_behavior(BHV_STROKE_COMBO_BLISS, false, true);
            } else {
                BehaviorId b = pick_from_pool(POOL_SWIPE_SLOW, rtier);
                dispatch_behavior(b, swipe_mir);
            }
            break;
        }

        case GEV_SWIPE_FAST: {
            add_annoyance(0.08f);
            g_R = clamp_f(g_R + 0.25f, 0.0f, 1.0f);
            bool swipe_mir = (ev.side == DIR_R_TO_L);
            RarityTier flick_tier = (g_N >= 0.30f) ? TIER_UNCOMMON : TIER_COMMON;
            BehaviorId b = pick_from_pool(POOL_SWIPE_FAST, flick_tier);
            dispatch_behavior(b, swipe_mir);
            break;
        }

        case GEV_PET_COMBO: {
            add_affection(0.05f);
            add_bond_xp(5);
            nudge_trait(0, 2); // +cuddly
            g_bliss_meter = 4.0f;
            enter_arc(ARC_BLISS, BLISS_PEAK);
            dispatch_behavior(BHV_STROKE_COMBO_BLISS, false, true);
            break;
        }

        case GEV_SPAM: {
            add_annoyance(0.35f);
            nudge_trait(2, 1); // +sassy
            if (ev.value >= 8) {
                enter_arc(ARC_ANNOYANCE, ANN_DIZZY);
                dispatch_behavior((rng_01() < 0.50f) ? BHV_SPAM_DIZZY : BHV_SPAM_KO_OVERLOAD, false, true);
            } else {
                enter_arc(ARC_ANNOYANCE, ANN_GRUMPY);
                BehaviorId b = pick_from_pool(POOL_SPAM, rtier);
                dispatch_behavior(b, false, true);
            }
            break;
        }

        case GEV_ECHO: {
            nudge_trait(1, 2); // +playful
            add_bond_xp(3);
            if (echo_pat && echo_pat->count >= ECHO_MIN_TAPS) {
                g_echo_play    = *echo_pat;
                g_echo_idx     = 0;
                g_echo_active  = true;
                g_echo_next_ms = now_ms + 120;
            }
            break;
        }

        case GEV_CODE: {
            add_bond_xp(4);
            switch ((SecretCodeId)ev.value) {
                case CODE_XMAS:       dispatch_behavior(BHV_CODE_XMAS, false, true); break;
                case CODE_HELLO:      dispatch_behavior(BHV_CODE_HELLO, false, true); break;
                case CODE_HEART_RAIN: dispatch_behavior(BHV_CODE_HEART_RAIN, false, true); break;
                case CODE_STARLIGHT:  dispatch_behavior(BHV_CODE_STARLIGHT, false, true); break;
                case CODE_PARTY:      dispatch_behavior(BHV_CODE_PARTY, false, true); break;
                case CODE_KO_FAKE:    dispatch_behavior(BHV_CODE_KO_FAKE, false, true); break;
                case CODE_GREMLIN:    dispatch_behavior(BHV_CODE_GREMLIN, false, true); break;
                case CODE_KISS_STORM: dispatch_behavior(BHV_CODE_KISS_STORM, false, true); break;
                case CODE_ZOOMIES:    dispatch_behavior(BHV_CODE_ZOOMIES, false, true); break;
                case CODE_SLEEP_NOW:
                    g_sleep_after_clip = true;
                    dispatch_behavior(BHV_SLEEP_SEQUENCE, false, true);
                    break;
                default: break;
            }
            break;
        }

        default:
            break;
    }
}

void brain_on_gesture(const GestureEvent& ev, const EchoPattern* echo_pat, uint32_t now_ms) {
    // Secret codes, long-hold, and hold-release bypass non-interruptible queueing
    bool bypass_queue = (ev.type == GEV_LONG_HOLD) ||
                        (ev.type == GEV_HOLD_RELEASE) ||
                        (ev.type == GEV_CODE && !g_sleep_after_clip);
    if (g_cur_non_int && !bypass_queue) {
        g_queued_ev         = ev;
        g_queued_ev_ms      = now_ms;
        g_queued_ev_valid   = true;
        g_queued_echo_valid = (echo_pat != nullptr);
        if (echo_pat) g_queued_echo = *echo_pat;
        return;
    }
    process_gesture_now(ev, echo_pat, now_ms);
}

void brain_on_battery(uint8_t batt_ev_mask, float vbat_mv,
                      bool is_charging, bool is_hungry, uint32_t now_ms) {
    (void)vbat_mv;
    (void)now_ms;
    g_is_charging = is_charging;
    g_is_hungry   = is_hungry;

    if (batt_ev_mask & BATT_BIT_CRITICAL) {
        g_sleep_after_clip = true;
        dispatch_behavior(BHV_CRITICAL_DROOP, false, true);
        return;
    }
    if (batt_ev_mask & BATT_BIT_PLUG) {
        g_charge_sleep_s  = (float)CHARGE_SLEEP_DELAY_MS * 0.001f;
        g_sec_since_touch = 0.0f;
        dispatch_behavior(BHV_CHARGE_ENERGIZED, false, true);
    } else if (batt_ev_mask & BATT_BIT_UNPLUG) {
        g_charge_sleep_s = -1.0f;
    }
}

void brain_on_clip_end(uint32_t now_ms) {
    BehaviorId finished = g_cur_bhv;
    g_cur_bhv     = (BehaviorId)BHV_NONE;
    g_cur_prio    = 0;
    g_cur_non_int = false;

    if (g_sleep_after_clip) {
        g_sleep_after_clip = false;
        g_wants_sleep      = true;
        return;
    }

    // 1. Always advance active arc first so ARC_BLISS / ARC_ANNOYANCE never strand
    if (g_arc_id != ARC_NONE) {
        advance_arc_on_clip_end();
        if (g_cur_bhv != (BehaviorId)BHV_NONE) {
            g_queued_ev_valid   = false;
            g_queued_echo_valid = false;
            return;
        }
    }

    // 2. Flush queued touch event if still fresh (< 600 ms)
    if (g_queued_ev_valid) {
        bool has_echo       = g_queued_echo_valid;
        g_queued_ev_valid   = false;
        g_queued_echo_valid = false;
        if ((now_ms - g_queued_ev_ms) <= 600) {
            process_gesture_now(g_queued_ev, has_echo ? &g_queued_echo : nullptr, now_ms);
            return;
        }
    }

    // 3. Follow-up behavior chain (§2.6.14)
    if (finished < BHV_COUNT) {
        const Behavior* b = content_behavior(finished);
        if (b->next1 != BHV_NONE && (uint8_t)(rng_01() * 100.0f) < b->p1) {
            dispatch_behavior((BehaviorId)b->next1, g_cur_mirror, true);
            return;
        }
        if (b->next2 != BHV_NONE && (uint8_t)(rng_01() * 100.0f) < b->p2) {
            dispatch_behavior((BehaviorId)b->next2, g_cur_mirror, true);
            return;
        }
    }

    schedule_next_idle();
}

// ============================================================================
// Continuous Per-Frame Tick (Axes, Neglect/Sleep Timers, Echo Replay)
// ============================================================================
void brain_tick(float dt_s, uint32_t now_ms, uint32_t now_epoch) {
    g_sec_awake       += dt_s;
    g_sec_since_touch += dt_s;
    g_last_special_s  += dt_s;
    g_last_ultra_s    += dt_s;
    for (int i = 0; i < 3; ++i) g_tier_clock[i] += dt_s;

    // 1-minute rolling caps reset
    g_min_window_s += dt_s;
    if (g_min_window_s >= 60.0f) {
        g_min_window_s    -= 60.0f;
        g_taps_this_min    = 0;
        g_energy_gain_min  = 0.0f;
        update_time_and_season(now_epoch);
    }

    // Axis decays (§2.6.3)
    float n_decay = ANNOY_DECAY_PER_S * (g_holding_both ? 3.0f : 1.0f);
    g_N = clamp_f(g_N - n_decay * dt_s, 0.0f, 1.0f);

    float r_tau = (g_trait_playful > 150) ? (AROUSAL_TAU_S * 1.4f) : AROUSAL_TAU_S;
    g_R *= expf(-dt_s / r_tau);
    if (g_R < 0.005f) g_R = 0.0f;

    g_E = clamp_f(g_E - ENERGY_DRAIN_PER_S * dt_s, 0.0f, 1.0f);
    g_C = clamp_f(g_C + BOREDOM_RISE_PER_S * dt_s, 0.0f, 1.0f);

    if (g_bliss_meter > 0.0f) {
        g_bliss_meter = clamp_f(g_bliss_meter - 0.10f * dt_s, 0.0f, 4.0f);
    }
    if (g_afterglow_s > 0.0f) {
        g_afterglow_s = (g_afterglow_s > dt_s) ? (g_afterglow_s - dt_s) : 0.0f;
        if (g_afterglow_s == 0.0f && g_N < 0.30f) {
            g_R = clamp_f(g_R, 0.72f, 1.0f);
        }
    }

    // Mood evaluation once per second (with 3s hysteresis)
    g_mood_eval_acc += dt_s;
    if (g_mood_eval_acc >= 1.0f) {
        update_mood(g_mood_eval_acc);
        g_mood_eval_acc = 0.0f;
    }

    // Active arc timers
    if (g_arc_id != ARC_NONE) {
        g_arc_state_s += dt_s;
        if (g_arc_id == ARC_ANNOYANCE && (g_arc_state == ANN_SULK || g_arc_state == ANN_TURN_AWAY)) {
            g_sulk_timer_s += dt_s;
            if (g_sulk_timer_s >= SULK_MAX_DURATION_S) {
                g_N = 0.15f;
                exit_arc();
                dispatch_behavior(BHV_FORGIVE_RELUCTANT, g_last_side == SIDE_RIGHT, true);
            }
        }
    }

    // Echo rhythm replay scheduler
    if (g_echo_active && (int32_t)(now_ms - g_echo_next_ms) >= 0) {
        if (g_echo_idx < g_echo_play.count) {
            bool mir = (g_echo_play.pads[g_echo_idx] == PAD_RIGHT);
            dispatch_behavior(BHV_TAP_WINK, mir, true);
            ++g_echo_idx;
            uint16_t gap = (g_echo_idx < g_echo_play.count) ? g_echo_play.intervals_ms[g_echo_idx] : 320;
            if (gap < 220) gap = 220;
            g_echo_next_ms = now_ms + gap;
        } else {
            g_echo_active = false;
            if (g_echo_play.count >= 5) {
                dispatch_behavior(BHV_ECHO_PROUD, false, true);
            }
        }
    }

    // 12-second post-plug auto-sleep so TP4056 reaches clean termination (§2.8.4)
    if (g_charge_sleep_s > 0.0f) {
        g_charge_sleep_s -= dt_s;
        if (g_charge_sleep_s <= 0.0f) {
            g_charge_sleep_s   = -1.0f;
            g_sleep_after_clip = true;
            dispatch_behavior(BHV_SLEEP_SEQUENCE, false, true);
            return;
        }
    }

    // Auto-sleep 12 s after last touch if woken/interacted with while charging
    if (g_is_charging && g_charge_sleep_s < 0.0f &&
        g_sec_since_touch >= ((float)CHARGE_SLEEP_DELAY_MS * 0.001f) &&
        !g_sleep_after_clip && !g_wants_sleep) {
        g_sleep_after_clip = true;
        dispatch_behavior(BHV_SLEEP_SEQUENCE, false, true);
        return;
    }
    
    // 15-minute session idle timeout (§2.8.1)
    if (g_sec_since_touch >= ((float)SLEEP_TIMEOUT_MS * 0.001f) &&
        !g_sleep_after_clip && !g_wants_sleep) {
        g_sleep_after_clip = true;
        dispatch_behavior(BHV_SLEEP_SEQUENCE, false, true);
        return;
    }

    // Neglect Arc progression (yields when sleepy, E < 0.38)
    if (g_arc_id == ARC_NONE && g_E >= 0.38f && g_cur_bhv == (BehaviorId)BHV_NONE) {
        float look_t = (compute_bond_level(g_bond_xp) >= 4) ? 90.0f : 120.0f;
        if (g_neglect_stage == NEG_NONE && g_sec_since_touch >= look_t) {
            g_neglect_stage = NEG_LOOK;
            dispatch_behavior(BHV_LOOK_FOR_YOU, false);
            return;
        } else if (g_neglect_stage == NEG_LOOK && g_sec_since_touch >= 210.0f) {
            g_neglect_stage = NEG_SIGH;
            dispatch_behavior(BHV_LONELY_SIGH, false);
            return;
        } else if (g_neglect_stage == NEG_SIGH && g_sec_since_touch >= 330.0f) {
            g_neglect_stage = NEG_SULK_LITE;
            dispatch_behavior(BHV_SULK_LITE, false);
            return;
        }
    }

    // P1 / P0 Idle Decision Point
    if (g_cur_bhv == (BehaviorId)BHV_NONE && !g_echo_active) {
        g_idle_timer_s -= dt_s;
        if (g_idle_timer_s <= 0.0f) {
            PoolId pool = POOL_IDLE_AMBIENT;
            if (g_mood != MOOD_CONTENT && rng_01() < 0.60f) {
                pool = mood_idle_pool(g_mood);
            }
            RarityTier tier = (pool == POOL_IDLE_AMBIENT) ? roll_idle_tier() : TIER_COMMON;
            BehaviorId pick = pick_from_pool(pool, tier);
            dispatch_behavior(pick, rng_01() < 0.5f);
            schedule_next_idle();
        }
    }
}

// ============================================================================
// Output Queries for Face, Main Loop & Simulator
// ============================================================================
bool brain_has_clip_request() {
    return g_req_pending;
}

ClipRequest brain_take_clip_request() {
    g_req_pending = false;
    return g_req;
}

BasePose brain_current_base_pose() {
    BasePose p = content_base_pose(g_mood);
    // Progressive drowsiness droop as Energy falls in SLEEPY / Sleepy Arc
    if (g_mood == MOOD_SLEEPY) {
        float t = clamp_f((0.30f - g_E) / 0.30f, 0.0f, 1.0f);
        p.lid_top = (int8_t)(30.0f + 30.0f * t);
    } else if (g_E < 0.55f && g_mood != MOOD_PLAYFUL && g_mood != MOOD_BLISSFUL) {
        p.blink_scale *= 1.5f;
        p.omega_scale *= 0.85f;
        if (g_E < 0.38f) p.lid_top = (int8_t)(p.lid_top + 15);
    }
    return p;
}

GazeMode brain_gaze_mode(int8_t& out_swipe_x) {
    out_swipe_x = g_swipe_gaze_x;
    return g_gaze_mode;
}

MoodId  brain_mood()            { return g_mood; }
uint8_t brain_bond_level()      { return compute_bond_level(g_bond_xp); }
float   brain_energy()          { return g_E; }
bool    brain_is_xmas_season()  { return (g_season_mask & SM_XMAS) != 0; }
bool    brain_is_playful_spam() { return g_trait_playful >= 165; }
bool    brain_wants_sleep()     { return g_wants_sleep; }
bool    brain_had_valid_gesture(){ return g_had_gesture; }

bool brain_wants_belly_overlay(uint8_t& out_bond_level) {
    if (g_belly_pending) {
        g_belly_pending = false;
        out_bond_level  = compute_bond_level(g_bond_xp);
        return true;
    }
    return false;
}

uint8_t brain_target_contrast(bool is_charging) {
    if (is_charging) return CONTRAST_CHARGING;
    uint32_t idle_ms = (uint32_t)(g_sec_since_touch * 1000.0f);
    if (idle_ms >= IDLE_DIM2_MS) return CONTRAST_LOW;
    if (idle_ms >= IDLE_DIM1_MS) return CONTRAST_MID;
    return CONTRAST_HIGH;
}

BrainSnapshot brain_snapshot() {
    return {
        g_A, g_N, g_R, g_E, g_C,
        g_mood, compute_bond_level(g_bond_xp), g_bond_xp,
        g_trait_cuddly, g_trait_playful, g_trait_sassy,
        (uint8_t)g_arc_id, g_arc_state, g_sulk_timer_s,
        (uint32_t)g_sec_since_touch, (uint32_t)g_sec_awake
    };
}

uint32_t brain_seen_count() {
    uint32_t cnt = 0;
    for (uint8_t i = 0; i < BHV_COUNT; ++i) {
        if (is_seen(i)) ++cnt;
    }
    return cnt;
}