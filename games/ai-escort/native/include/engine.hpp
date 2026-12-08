#pragma once
// Deterministic 20-tick/s simulation engine for AI Escort v0.2 (Monster-Hunter Slide-Bow 4v4v4).

#include "json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace escort {

// Coatings: 0=None (bare arrow), 1=Power (Lv1 1-shot), 2=Blast (AoE+FF), 3=Para (AoE stun+FF), 4=Close (5-arrow fan, Lv2 1-shot)
enum class Coating : int { None = 0, Power = 1, Blast = 2, Para = 3, Close = 4 };
// Map supply types: 1..4 match Coating, 5=Medkit, 6=Molotov (wall-arcing fire), 7=Grenade (wall-arcing explosive)
enum class SupplyKind : int { Power = 1, Blast = 2, Para = 3, Close = 4, Medkit = 5, Molotov = 6, Grenade = 7 };
// Hidden only appears in a fog-scrubbed team view (make_team_view): a moved ground battery your team cannot see.
enum class BatLoc : int { Ground = 0, Carried = 1, OnCart = 2, OnCharger = 3, Hidden = 4 };

inline const char* coating_name(Coating c) {
    switch (c) {
        case Coating::None:  return "bare";
        case Coating::Power: return "power";
        case Coating::Blast: return "blast";
        case Coating::Para:  return "para";
        case Coating::Close: return "close";
    }
    return "bare";
}
inline const char* supply_name(SupplyKind s) {
    switch (s) {
        case SupplyKind::Power:   return "power";
        case SupplyKind::Blast:   return "blast";
        case SupplyKind::Para:    return "para";
        case SupplyKind::Close:   return "close";
        case SupplyKind::Medkit:  return "medkit";
        case SupplyKind::Molotov: return "molotov";
        case SupplyKind::Grenade: return "grenade";
    }
    return "medkit";
}

constexpr double coordinate_scale = 10000.0;
inline double quantize(double v) {
    return std::round(v * coordinate_scale) / coordinate_scale;
}

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

inline double dist2(double x0, double y0, double x1, double y1) {
    double dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}
inline double dist(double x0, double y0, double x1, double y1) {
    return std::sqrt(dist2(x0, y0, x1, y1));
}
inline Vec2 norm_vec(double dx, double dy) {
    double len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-9) return {0.0, 0.0};
    return {quantize(dx / len), quantize(dy / len)};
}

// Fixed precomputed unit rotation offsets for 5 close-range fan arrows across 28 degrees (-14, -7, 0, +7, +14).
constexpr std::array<std::pair<double, double>, 5> FAN5_ROT = {{
    {0.970295726, -0.241921896},
    {0.992546152, -0.121869343},
    {1.0, 0.0},
    {0.992546152, 0.121869343},
    {0.970295726, 0.241921896},
}};

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ULL) {}
    uint64_t next_u64() {
        uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    int next_int(int hi) { return hi > 0 ? static_cast<int>(next_u64() % static_cast<uint64_t>(hi)) : 0; }
};

struct Rules {
    std::string version = "escort-0.2";
    int tick_rate = 20;
    int decision_ticks = 4;
    int max_ticks = 3600;
    double max_hp = 100.0;
    double move_speed = 4.2;
    double carry_speed_mult = 0.80;
    double player_radius = 0.38;
    int respawn_ticks = 120;
    double swap_range = 2.2;
    double max_stamina = 100.0;
    double stamina_regen_per_sec = 18.0;
    double charge_stamina_per_sec = 15.0;
    int stamina_regen_delay_ticks = 8;
    double exhaust_recover = 35.0;
    int assist_window_ticks = 100;
    double assist_min_damage = 15.0;
    // Largest per-match shift of the spawn points, in cells along and across the base-to-centre line (0 = none).
    double spawn_jitter = 0.3;

    // MH Slide-Bow (defaults kept strictly in sync with game/rules.json)
    double bow_charge_speed_mult = 0.55;
    int bow_lv2_ticks = 24;
    int bow_lv3_ticks = 48;
    int bow_cancel_stun = 4;          // stagger after putting the bow away (cancel, or a Power draw held too long)
    double bow_release_cost = 6.0;    // stamina spent by every arrow release
    int bow_cd = 8;
    double bow_sound = 7.0;
    double lv1_dmg = 28.0, lv1_range = 8.0, lv1_speed = 18.0;
    double lv2_dmg = 62.0, lv2_range = 11.5, lv2_speed = 23.0;
    double lv3_dmg = 105.0, lv3_range = 15.0, lv3_speed = 30.0;

    double dash_cost = 38.0, dash_dist = 2.8, dash_sound = 6.5;
    int dash_ticks = 4, dash_cd = 10;
    // Every arrow (bow, coatings, close pellets, Dragon Piercer) spawns muzzle_offset ahead of the shooter's centre
    // and its range is measured from that centre. A non-dragon arrow hits a player within player_radius +
    // arrow_hit_radius of its centre.
    double bow_muzzle_offset = 0.45, bow_arrow_hit_radius = 0.14;
    double bow_arrow_substep_max = 0.25;  // longest arrow sub-step within one tick

    // Dragon Piercer (distance damage: one-shot only in the sweet zone; pierces all walls up to dp_max_range;
    // starts on cooldown at tick 0)
    int dp_cd = 520, dp_windup = 28, dp_redline = 9;
    bool dp_start_on_cd = true;
    double dp_width = 0.85, dp_speed = 44.0;
    double dp_sweet_min = 9.0, dp_sweet_max = 17.0;
    double dp_sweet_dmg = 108.0, dp_near_dmg = 45.0, dp_edge_dmg = 80.0, dp_far_dmg = 45.0;
    double dp_falloff_end = 24.0, dp_max_range = 95.0;
    double dp_windup_sound = 18.0;

    // Coatings: base slot (1, auto-regens per-coating CD) + bonus slot (max 1, supply-only, never auto-regens)
    int coat_base_max = 1, coat_bonus_max = 1, coat_init_max = 2, coat_init_ammo = 1, coat_cap_max = 2;
    std::array<int, 5> coat_regen_ticks = {0, 700, 480, 560, 360}; // [None, Power=35s, Blast=24s, Para=28s, Close=18s]
    double power_dmg = 105.0, power_range = 12.5, power_speed = 27.0, power_sound = 10.5;
    int power_overcharge_ticks = 24;
    double blast_direct = 28.0, blast_dmg = 64.0, blast_radius = 2.5, blast_kb = 2.4, blast_range = 11.0, blast_speed = 23.0, blast_sound = 14.0;
    double para_direct = 15.0, para_radius = 2.1, para_range = 10.5, para_speed = 23.0, para_sound = 11.0;
    int para_stun = 28;
    double close_range = 5.8, close_speed = 22.0, close_lv1_dmg = 12.0, close_lv2_dmg = 21.0, close_sound = 11.0;

    // Medkit & Molotov & Supplies
    int medkit_start_count = 1;
    double medkit_heal_frac = 0.50;
    int medkit_use_ticks = 8;

    // Melee stab (every player): a slow finisher, not a damage source. Windup, then one strike at the
    // nearest enemy in front within reach; melee_cd runs from the start of the windup.
    double melee_dmg = 20.0, melee_range = 1.5, melee_cone_cos = 0.5, melee_move_mult = 0.55, melee_sound = 6.0;
    int melee_windup = 8, melee_cd = 40;
    int molotov_start_count = 1, molotov_max_count = 1;
    double molotov_range = 10.5, molotov_flight_speed = 15.0, molotov_radius = 2.6, molotov_dps = 24.0;
    double molotov_throw_sound = 9.0, molotov_land_sound = 13.0;
    int molotov_min_flight_ticks = 8, molotov_dur_ticks = 110;
    int grenade_start_count = 1, grenade_max_count = 1;
    double grenade_range = 10.5, grenade_flight_speed = 16.0, grenade_radius = 2.8, grenade_dmg = 78.0, grenade_kb = 2.6;
    double grenade_throw_sound = 9.0, grenade_explode_sound = 15.0;
    int grenade_min_flight_ticks = 8, grenade_fuse_ticks = 9;
    int supply_respawn = 240;
    double supply_pickup_r = 1.15;

    // Item switches ("enabled" in game/rules.json). A switched-off item keeps its code and numbers but cannot be
    // used: nobody holds it, its action fields do nothing, and (for supplies) the map has no pads.
    bool coat_enabled = false;     // the 4 coatings (power / blast / para / close)
    bool dp_enabled = false;       // Dragon Piercer
    bool medkit_enabled = false;
    bool grenade_enabled = false;
    bool supply_enabled = false;   // map supply pads
    // Molotov refill: one bottle back every molotov_regen_ticks ticks while below molotov_max_count (0 = never).
    int molotov_regen_ticks = 400;
    bool molotov_handoff = false;  // handing a molotov to a teammate (give_molotov_to); off: the field does nothing

    // Drone
    double drone_hp = 70.0, drone_speed = 5.2, drone_vision = 7.5, drone_radius = 0.35;
    // A drone in the air is always heard, flying or hovering: a "drone" sound of this radius at its position every
    // drone_sound_interval ticks, counted from the tick after it is put out. (0 = silent.)
    double drone_sound = 9.0;
    int drone_sound_interval = 12;
    int drone_cd = 200, drone_wall_hover_max = 10;  // drone stays until destroyed; drone_cd = repair time after that

    // Cart & Battery
    double progress_per_sec = 1.50, drain_per_sec = 5.0, cart_interact_r = 1.6;
    // A cart stands still (and drains nothing) for this many ticks after a battery is put on it (insert or swap).
    int cart_start_delay = 20;
    int pull_enemy_ticks = 16;
    double pull_speed_mult = 0.55, pull_interrupt_dmg = 20.0;

    double bat_max = 100.0, bat_pickup_r = 1.2, bat_throw_range = 3.5, bat_charge_per_sec = 7.0, station_r = 1.8;
    int bat_debounce_ticks = 12;
    int bat_throw_check_steps = 14;               // throw path samples (throw_range / steps apart)
    double bat_throw_check_radius = 0.28;         // a sample touching a wall within this radius stops the throw

    // Official NavGrid helper (native/bots/nav.hpp): straight-line shortcuts and the walkable-line test
    double nav_direct_near = 1.1, nav_direct_max = 24.0, nav_line_step = 0.35, nav_line_clearance = 0.32;
    int carry_pulse_interval = 30;
    double carry_sound_r = 9.5;
    // Taking ANOTHER team's battery off a charger: channel like a cart steal, and never during the
    // owner's protection window right after they put it on (both values confirmed by the user, 2026-12-02)
    int charger_steal_ticks = 16;
    int charger_protect_ticks = 40;

    // Team messages: one message per seat, readable by the whole team (user decision 2026-12-03: 24 bits)
    int team_board_bits = 24;  // bits in each seat's team message

    // Intel
    int fp_ttl = 90, fp_interval = 8, move_sound_interval = 12, sound_ttl = 16;
    double move_sound_r = 7.5;

    std::array<double, 3> rank_points = {30.0, 15.0, 0.0};

    // Internal read-only runtime invariant thresholds (kept strictly in sync with game/rules.json;
    // never read by simulation logic and never affects determinism).
    bool inv_enabled = true;
    int inv_max_overlap_ticks = 20;
    double inv_overlap_radius_mult = 1.0;
    bool inv_overlap_require_blocked_move = true;
    int inv_max_stuck_ticks = 20;
    double inv_stuck_move_eps = 0.0001;
    int inv_max_recorded_violations = 64;

    static Rules load(const std::string& path) {
        std::ifstream f(path);
        if (!f) throw std::runtime_error("cannot open rules file: " + path);
        std::stringstream ss; ss << f.rdbuf();
        auto root = json::parse(ss.str());
        Rules r;
        r.version = root.str("version", r.version);
        r.tick_rate = root.integer("tick_rate", r.tick_rate);
        r.decision_ticks = root.integer("decision_ticks", r.decision_ticks);
        r.max_ticks = root.integer("max_ticks", r.max_ticks);
        if (root.has("player")) {
            const auto& p = root.at("player");
            r.max_hp = p.num("max_hp", r.max_hp);
            r.move_speed = p.num("move_speed", r.move_speed);
            r.carry_speed_mult = p.num("carry_speed_mult", r.carry_speed_mult);
            r.player_radius = p.num("radius", r.player_radius);
            r.respawn_ticks = p.integer("respawn_ticks", r.respawn_ticks);
            r.swap_range = p.num("swap_range", r.swap_range);
            r.max_stamina = p.num("max_stamina", r.max_stamina);
            r.stamina_regen_per_sec = p.num("stamina_regen_per_sec", r.stamina_regen_per_sec);
            r.charge_stamina_per_sec = p.num("charge_stamina_per_sec", r.charge_stamina_per_sec);
            r.stamina_regen_delay_ticks = p.integer("stamina_regen_delay_ticks", r.stamina_regen_delay_ticks);
            r.exhaust_recover = p.num("exhaust_recover_threshold", r.exhaust_recover);
            r.assist_window_ticks = p.integer("assist_window_ticks", r.assist_window_ticks);
            r.assist_min_damage = p.num("assist_min_damage", r.assist_min_damage);
            r.spawn_jitter = p.num("spawn_jitter", r.spawn_jitter);
        }
        if (root.has("bow")) {
            const auto& b = root.at("bow");
            r.bow_charge_speed_mult = b.num("charge_speed_mult", r.bow_charge_speed_mult);
            r.bow_lv2_ticks = b.integer("lv2_ticks", r.bow_lv2_ticks);
            r.bow_lv3_ticks = b.integer("lv3_ticks", r.bow_lv3_ticks);
            r.bow_cancel_stun = b.integer("cancel_stun_ticks", r.bow_cancel_stun);
            r.bow_release_cost = b.num("release_stamina_cost", r.bow_release_cost);
            r.bow_cd = b.integer("cooldown_ticks", r.bow_cd);
            r.bow_muzzle_offset = b.num("muzzle_offset", r.bow_muzzle_offset);
            r.bow_arrow_hit_radius = b.num("arrow_hit_radius", r.bow_arrow_hit_radius);
            r.bow_arrow_substep_max = b.num("arrow_substep_max", r.bow_arrow_substep_max);
            r.bow_sound = b.num("sound_radius", r.bow_sound);
            r.lv1_dmg = b.num("lv1_damage", r.lv1_dmg);
            r.lv1_range = b.num("lv1_range", r.lv1_range);
            r.lv1_speed = b.num("lv1_speed", r.lv1_speed);
            r.lv2_dmg = b.num("lv2_damage", r.lv2_dmg);
            r.lv2_range = b.num("lv2_range", r.lv2_range);
            r.lv2_speed = b.num("lv2_speed", r.lv2_speed);
            r.lv3_dmg = b.num("lv3_damage", r.lv3_dmg);
            r.lv3_range = b.num("lv3_range", r.lv3_range);
            r.lv3_speed = b.num("lv3_speed", r.lv3_speed);
            r.dash_cost = b.num("dash_stamina_cost", r.dash_cost);
            r.dash_dist = b.num("dash_distance", r.dash_dist);
            r.dash_ticks = b.integer("dash_ticks", r.dash_ticks);
            r.dash_cd = b.integer("dash_cooldown_ticks", r.dash_cd);
            r.dash_sound = b.num("dash_sound_radius", r.dash_sound);
        }
        if (root.has("dragon_piercer")) {
            const auto& dp = root.at("dragon_piercer");
            r.dp_enabled = dp.boolean("enabled", r.dp_enabled);
            r.dp_cd = dp.integer("cooldown_ticks", r.dp_cd);
            r.dp_start_on_cd = dp.boolean("start_on_cooldown", r.dp_start_on_cd);
            r.dp_windup = dp.integer("windup_ticks", r.dp_windup);
            r.dp_redline = dp.integer("redline_ticks", r.dp_redline);
            r.dp_width = dp.num("width", r.dp_width);
            r.dp_speed = dp.num("speed", r.dp_speed);
            r.dp_sweet_min = dp.num("sweet_min_dist", r.dp_sweet_min);
            r.dp_sweet_max = dp.num("sweet_max_dist", r.dp_sweet_max);
            r.dp_sweet_dmg = dp.num("sweet_damage", r.dp_sweet_dmg);
            r.dp_near_dmg = dp.num("near_damage", r.dp_near_dmg);
            r.dp_edge_dmg = dp.num("edge_damage", r.dp_edge_dmg);
            r.dp_far_dmg = dp.num("far_damage", r.dp_far_dmg);
            r.dp_falloff_end = dp.num("falloff_end_dist", r.dp_falloff_end);
            r.dp_max_range = dp.num("max_range", r.dp_max_range);
            r.dp_windup_sound = dp.num("windup_sound_radius", r.dp_windup_sound);
        }
        if (root.has("coatings")) {
            const auto& co = root.at("coatings");
            r.coat_enabled = co.boolean("enabled", r.coat_enabled);
            r.coat_base_max = co.integer("base_max", r.coat_base_max);
            r.coat_bonus_max = co.integer("bonus_max", r.coat_bonus_max);
            r.coat_init_max = co.integer("initial_max", r.coat_base_max + r.coat_bonus_max);
            r.coat_init_ammo = co.integer("initial_ammo", r.coat_init_ammo);
            r.coat_cap_max = co.integer("cap_max", r.coat_base_max + r.coat_bonus_max);
            if (co.has("regen_ticks")) {
                int def_rg = co.integer("regen_ticks", 700);
                for (int c = 1; c <= 4; ++c) r.coat_regen_ticks[c] = def_rg;
            }
            if (co.has("power")) {
                const auto& x = co.at("power");
                r.power_dmg = x.num("damage", r.power_dmg);
                r.power_range = x.num("range", r.power_range);
                r.power_speed = x.num("speed", r.power_speed);
                r.power_overcharge_ticks = x.integer("overcharge_ticks", r.power_overcharge_ticks);
                r.coat_regen_ticks[static_cast<int>(Coating::Power)] = x.integer("regen_ticks", r.coat_regen_ticks[static_cast<int>(Coating::Power)]);
                r.power_sound = x.num("sound_radius", r.power_sound);
            }
            if (co.has("blast")) {
                const auto& x = co.at("blast");
                r.blast_direct = x.num("direct_damage", r.blast_direct);
                r.blast_dmg = x.num("blast_damage", r.blast_dmg);
                r.blast_radius = x.num("radius", r.blast_radius);
                r.blast_kb = x.num("knockback", r.blast_kb);
                r.blast_range = x.num("range", r.blast_range);
                r.blast_speed = x.num("speed", r.blast_speed);
                r.coat_regen_ticks[static_cast<int>(Coating::Blast)] = x.integer("regen_ticks", r.coat_regen_ticks[static_cast<int>(Coating::Blast)]);
                r.blast_sound = x.num("sound_radius", r.blast_sound);
            }
            if (co.has("para")) {
                const auto& x = co.at("para");
                r.para_direct = x.num("direct_damage", r.para_direct);
                r.para_radius = x.num("radius", r.para_radius);
                r.para_stun = x.integer("stun_ticks", r.para_stun);
                r.para_range = x.num("range", r.para_range);
                r.para_speed = x.num("speed", r.para_speed);
                r.coat_regen_ticks[static_cast<int>(Coating::Para)] = x.integer("regen_ticks", r.coat_regen_ticks[static_cast<int>(Coating::Para)]);
                r.para_sound = x.num("sound_radius", r.para_sound);
            }
            if (co.has("close")) {
                const auto& x = co.at("close");
                r.close_range = x.num("range", r.close_range);
                r.close_speed = x.num("speed", r.close_speed);
                r.close_lv1_dmg = x.num("lv1_damage_per_pellet", r.close_lv1_dmg);
                r.close_lv2_dmg = x.num("lv2_damage_per_pellet", r.close_lv2_dmg);
                r.coat_regen_ticks[static_cast<int>(Coating::Close)] = x.integer("regen_ticks", r.coat_regen_ticks[static_cast<int>(Coating::Close)]);
                r.close_sound = x.num("sound_radius", r.close_sound);
            }
        }
        if (root.has("medkit")) {
            const auto& m = root.at("medkit");
            r.medkit_enabled = m.boolean("enabled", r.medkit_enabled);
            r.medkit_start_count = m.integer("start_count", r.medkit_start_count);
            r.medkit_heal_frac = m.num("heal_fraction", r.medkit_heal_frac);
            r.medkit_use_ticks = m.integer("use_ticks", r.medkit_use_ticks);
        }
        if (root.has("melee")) {
            const auto& m = root.at("melee");
            r.melee_dmg = m.num("damage", r.melee_dmg);
            r.melee_windup = m.integer("windup_ticks", r.melee_windup);
            r.melee_cd = m.integer("cooldown_ticks", r.melee_cd);
            r.melee_range = m.num("range", r.melee_range);
            r.melee_cone_cos = m.num("cone_cos", r.melee_cone_cos);
            r.melee_move_mult = m.num("move_speed_mult", r.melee_move_mult);
            r.melee_sound = m.num("sound_radius", r.melee_sound);
        }
        if (root.has("molotov")) {
            const auto& mv = root.at("molotov");
            r.molotov_start_count = mv.integer("start_count", r.molotov_start_count);
            r.molotov_max_count = mv.integer("max_count", r.molotov_max_count);
            r.molotov_regen_ticks = mv.integer("regen_ticks", r.molotov_regen_ticks);
            r.molotov_handoff = mv.boolean("handoff", r.molotov_handoff);
            r.molotov_range = mv.num("range", r.molotov_range);
            r.molotov_flight_speed = mv.num("flight_speed", r.molotov_flight_speed);
            r.molotov_min_flight_ticks = mv.integer("min_flight_ticks", r.molotov_min_flight_ticks);
            r.molotov_radius = mv.num("radius", r.molotov_radius);
            r.molotov_dur_ticks = mv.integer("duration_ticks", r.molotov_dur_ticks);
            r.molotov_dps = mv.num("damage_per_sec", r.molotov_dps);
            r.molotov_throw_sound = mv.num("throw_sound_radius", r.molotov_throw_sound);
            r.molotov_land_sound = mv.num("land_sound_radius", r.molotov_land_sound);
        }
        if (root.has("grenade")) {
            const auto& gr = root.at("grenade");
            r.grenade_enabled = gr.boolean("enabled", r.grenade_enabled);
            r.grenade_start_count = gr.integer("start_count", r.grenade_start_count);
            r.grenade_max_count = gr.integer("max_count", r.grenade_max_count);
            r.grenade_range = gr.num("range", r.grenade_range);
            r.grenade_flight_speed = gr.num("flight_speed", r.grenade_flight_speed);
            r.grenade_min_flight_ticks = gr.integer("min_flight_ticks", r.grenade_min_flight_ticks);
            r.grenade_fuse_ticks = gr.integer("fuse_ticks", r.grenade_fuse_ticks);
            r.grenade_radius = gr.num("radius", r.grenade_radius);
            r.grenade_dmg = gr.num("damage", r.grenade_dmg);
            r.grenade_kb = gr.num("knockback", r.grenade_kb);
            r.grenade_throw_sound = gr.num("throw_sound_radius", r.grenade_throw_sound);
            r.grenade_explode_sound = gr.num("explode_sound_radius", r.grenade_explode_sound);
        }
        if (root.has("supplies")) {
            const auto& s = root.at("supplies");
            r.supply_enabled = s.boolean("enabled", r.supply_enabled);
            r.supply_respawn = s.integer("respawn_ticks", r.supply_respawn);
            r.supply_pickup_r = s.num("pickup_radius", r.supply_pickup_r);
        }
        if (root.has("drone")) {
            const auto& d = root.at("drone");
            r.drone_hp = d.num("max_hp", r.drone_hp);
            r.drone_speed = d.num("move_speed", r.drone_speed);
            r.drone_vision = d.num("vision_radius", r.drone_vision);
            r.drone_cd = d.integer("cooldown_ticks", r.drone_cd);
            r.drone_sound = d.num("sound_radius", r.drone_sound);
            r.drone_sound_interval = d.integer("sound_interval_ticks", r.drone_sound_interval);
            r.drone_radius = d.num("radius", r.drone_radius);
            r.drone_wall_hover_max = d.integer("wall_hover_max_ticks", r.drone_wall_hover_max);
        }
        if (root.has("cart")) {
            const auto& c = root.at("cart");
            r.progress_per_sec = c.num("progress_per_sec", r.progress_per_sec);
            r.drain_per_sec = c.num("drain_per_sec", r.drain_per_sec);
            r.pull_enemy_ticks = c.integer("pull_enemy_ticks", r.pull_enemy_ticks);
            r.pull_speed_mult = c.num("pull_speed_mult", r.pull_speed_mult);
            r.pull_interrupt_dmg = c.num("pull_interrupt_damage", r.pull_interrupt_dmg);
            r.cart_interact_r = c.num("interact_radius", r.cart_interact_r);
            r.cart_start_delay = c.integer("start_delay_ticks", r.cart_start_delay);
        }
        if (root.has("battery")) {
            const auto& b = root.at("battery");
            r.bat_max = b.num("max_charge", r.bat_max);
            r.bat_pickup_r = b.num("pickup_radius", r.bat_pickup_r);
            r.bat_throw_range = b.num("throw_range", r.bat_throw_range);
            r.bat_charge_per_sec = b.num("charge_per_sec", r.bat_charge_per_sec);
            r.station_r = b.num("station_radius", r.station_r);
            r.bat_debounce_ticks = b.integer("interact_debounce_ticks", r.bat_debounce_ticks);
            r.bat_throw_check_steps = b.integer("throw_check_steps", r.bat_throw_check_steps);
            r.bat_throw_check_radius = b.num("throw_check_radius", r.bat_throw_check_radius);
            r.carry_pulse_interval = b.integer("carry_pulse_interval", r.carry_pulse_interval);
            r.carry_sound_r = b.num("carry_sound_radius", r.carry_sound_r);
            r.charger_steal_ticks = b.integer("charger_steal_ticks", r.charger_steal_ticks);
            r.charger_protect_ticks = b.integer("charger_protect_ticks", r.charger_protect_ticks);
        }
        if (root.has("nav")) {
            const auto& n = root.at("nav");
            r.nav_direct_near = n.num("direct_near_dist", r.nav_direct_near);
            r.nav_direct_max = n.num("direct_max_dist", r.nav_direct_max);
            r.nav_line_step = n.num("line_sample_step", r.nav_line_step);
            r.nav_line_clearance = n.num("line_clearance", r.nav_line_clearance);
        }
        if (root.has("team_board")) {
            r.team_board_bits = root.at("team_board").integer("bits_per_seat", r.team_board_bits);
        }
        if (root.has("intel")) {
            const auto& n = root.at("intel");
            r.fp_ttl = n.integer("footprint_ttl_ticks", r.fp_ttl);
            r.fp_interval = n.integer("footprint_interval_ticks", r.fp_interval);
            r.move_sound_r = n.num("move_sound_radius", r.move_sound_r);
            r.move_sound_interval = n.integer("move_sound_interval_ticks", r.move_sound_interval);
            r.sound_ttl = n.integer("sound_ttl_ticks", r.sound_ttl);
        }
        if (root.has("invariants")) {
            const auto& iv = root.at("invariants");
            r.inv_enabled = iv.boolean("enabled", r.inv_enabled);
            r.inv_max_overlap_ticks = iv.integer("max_overlap_ticks", r.inv_max_overlap_ticks);
            r.inv_overlap_radius_mult = iv.num("overlap_radius_mult", r.inv_overlap_radius_mult);
            r.inv_overlap_require_blocked_move = iv.boolean("overlap_require_blocked_move", r.inv_overlap_require_blocked_move);
            r.inv_max_stuck_ticks = iv.integer("max_stuck_ticks", r.inv_max_stuck_ticks);
            r.inv_stuck_move_eps = iv.num("stuck_move_eps", r.inv_stuck_move_eps);
            r.inv_max_recorded_violations = iv.integer("max_recorded_violations", r.inv_max_recorded_violations);
        }
        return r;
    }

    // Dragon Piercer damage by travel distance: near_damage rising to edge_damage just short of the sweet zone,
    // sweet_damage only inside [sweet_min, sweet_max] (step up / down at both edges), then edge_damage falling
    // to far_damage at falloff_end_dist, and far_damage beyond that.
    double dragon_piercer_damage(double travel_dist) const {
        if (travel_dist < dp_sweet_min) {
            return near_lerp(dp_near_dmg, dp_edge_dmg, travel_dist / dp_sweet_min);
        }
        if (travel_dist <= dp_sweet_max) {
            return dp_sweet_dmg;
        }
        if (travel_dist < dp_falloff_end) {
            return near_lerp(dp_edge_dmg, dp_far_dmg, (travel_dist - dp_sweet_max) / (dp_falloff_end - dp_sweet_max));
        }
        return dp_far_dmg;
    }

private:
    static double near_lerp(double a, double b, double t) {
        t = std::clamp(t, 0.0, 1.0);
        return quantize(a + (b - a) * t);
    }
};

struct MapData {
    std::string id;
    std::string name;
    int width = 42;
    int height = 42;
    std::vector<std::string> rows;
    std::array<Vec2, 3> bases;
    std::vector<Vec2> chargers;
    Vec2 center_battery;
    std::vector<Vec2> supply_spawns;
    std::array<std::vector<Vec2>, 3> tracks;

    char tile(int x, int y) const {
        if (x < 0 || y < 0 || x >= width || y >= height) return '#';
        return rows[y][x];
    }
    bool is_solid(int x, int y) const { return tile(x, y) == '#'; }
    bool is_blocked(int x, int y) const { char c = tile(x, y); return c == '#' || c == 'G'; }

    Vec2 cart_pos(int slot, double progress_pct) const {
        const auto& pts = tracks[slot];
        if (pts.empty()) return {21.0, 21.0};
        double total = 0.0;
        for (size_t i = 0; i + 1 < pts.size(); ++i)
            total += dist(pts[i].x, pts[i].y, pts[i + 1].x, pts[i + 1].y);
        double target = total * std::clamp(progress_pct, 0.0, 100.0) / 100.0;
        double acc = 0.0;
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            double seg = dist(pts[i].x, pts[i].y, pts[i + 1].x, pts[i + 1].y);
            if (acc + seg >= target || i + 2 == pts.size()) {
                double f = seg > 1e-9 ? std::clamp((target - acc) / seg, 0.0, 1.0) : 0.0;
                return {quantize(pts[i].x + (pts[i + 1].x - pts[i].x) * f),
                        quantize(pts[i].y + (pts[i + 1].y - pts[i].y) * f)};
            }
            acc += seg;
        }
        return pts.back();
    }

    static MapData load(const std::string& path, const std::string& map_id) {
        std::ifstream f(path);
        if (!f) throw std::runtime_error("cannot open maps file: " + path);
        std::stringstream ss; ss << f.rdbuf();
        auto root = json::parse(ss.str());
        const auto& m = root.at("maps").at(map_id);
        MapData d;
        d.id = m.str("id", map_id);
        d.name = m.str("name", map_id);
        d.width = m.integer("width", 42);
        d.height = m.integer("height", 42);
        for (const auto& row : m.at("rows").a) d.rows.push_back(row.s);
        for (int i = 0; i < 3; ++i)
            d.bases[i] = {m.at("bases").a[i].a[0].n, m.at("bases").a[i].a[1].n};
        d.chargers.clear();
        for (const auto& c : m.at("chargers").a) d.chargers.push_back({c.a[0].n, c.a[1].n});
        d.center_battery = {m.at("center_battery").a[0].n, m.at("center_battery").a[1].n};
        for (const auto& p : m.at("supply_spawns").a) d.supply_spawns.push_back({p.a[0].n, p.a[1].n});
        for (int i = 0; i < 3; ++i) {
            for (const auto& p : m.at("tracks").a[i].a)
                d.tracks[i].push_back({p.a[0].n, p.a[1].n});
        }
        return d;
    }
};

struct Action {
    double move_x = 0.0, move_y = 0.0;
    double aim_x = 1.0, aim_y = 0.0;
    bool charge = false;           // hold to charge bow; release (false) while charging to fire
    bool cancel_charge = false;    // while charging: put the bow away without shooting (short stagger)
    bool dash = false;             // MH slide-step (costs stamina; +1 charge level if charging!)
    Coating coating = Coating::None;
    bool dragon_piercer = false;   // start Dragon Piercer windup
    bool melee = false;            // start a melee stab (slow finisher: windup, then one strike in front)
    bool use_medkit = false;
    bool throw_molotov = false;    // lob wall-arcing Molotov toward (molotov_tx, molotov_ty)
    double molotov_tx = 0.0, molotov_ty = 0.0;
    bool throw_grenade = false;    // lob wall-arcing Grenade toward (grenade_tx, grenade_ty)
    double grenade_tx = 0.0, grenade_ty = 0.0;
    // Battery actions, one verb each. pick_battery names the battery (0..3) to take into empty hands: off the
    // ground, off the own cart, off a charger (another team's: a channel), or off an enemy cart (a channel);
    // -1 takes nothing. put_battery puts the carried battery onto the own empty cart, else onto an empty charger
    // in reach; it never takes one off. swap_battery exchanges the carried battery with the one on the own cart.
    int pick_battery = -1;
    bool put_battery = false;
    bool swap_battery = false;
    bool drop_battery = false;
    bool throw_battery = false;
    int give_medkit_to = -1;       // teammate seat id (0..11)
    int give_molotov_to = -1;      // teammate seat id (0..11)
    int give_grenade_to = -1;      // teammate seat id (0..11)
    int give_coating_to = -1;      // teammate seat id (0..11)
    Coating give_coating_kind = Coating::None;
    // Captain drone controls (slot 0 of each team)
    bool drone_deploy = false;
    double drone_mx = 0.0, drone_my = 0.0;
};

struct Player {
    int id = 0;
    int team = 0;
    int slot = 0;
    double x = 0.0, y = 0.0;
    double aim_x = 1.0, aim_y = 0.0;
    double hp = 100.0;
    double stamina = 100.0;
    bool exhausted = false;
    bool alive = true;
    int respawn_cd = 0;

    int fire_cd = 0;
    int bow_charge = 0;            // 0 = idle, 1..23 Lv1, 24..47 Lv2, 48 = Lv3 (held there); Power overcharges at 24
    Coating active_coating = Coating::None;
    std::array<int, 5> coat_base  = {0, 1, 1, 1, 1}; // 0..1 auto-regens on per-coating CD
    std::array<int, 5> coat_bonus = {0, 0, 0, 0, 0}; // 0..1 from supply pickups / handoff, NEVER auto-regens
    std::array<int, 5> coat_ammo  = {0, 1, 1, 1, 1}; // always equals coat_base + coat_bonus
    std::array<int, 5> coat_max   = {0, 2, 2, 2, 2}; // coat_base_max + coat_bonus_max
    std::array<int, 5> coat_regen_cd = {0, 0, 0, 0, 0};

    // Slide-step state
    int dash_ticks_left = 0;
    int dash_cd = 0;
    int stamina_regen_delay = 0;
    double dash_vx = 0.0, dash_vy = 0.0;

    // Dragon Piercer state
    int dp_cd = 0;
    int dp_windup_left = 0;
    double dp_aim_x = 1.0, dp_aim_y = 0.0;

    // Melee stab state
    int melee_cd = 0;              // ticks until the next stab may start (counted from the windup start)
    int melee_windup_left = 0;     // > 0 while winding up; the strike lands on the tick it reaches 0

    int stun_ticks = 0;            // paralysis, bow-cancel or Power overcharge stagger
    bool has_medkit = true;
    int medkit_cd = 0;
    int molotov_ammo = 1;          // starts at 1, max 1; refilled by its cooldown (rules.molotov_regen_ticks), supply or handoff
    int molotov_regen_cd = 0;      // ticks until the next bottle comes back (0 while full or when there is no refill)
    int grenade_ammo = 1;          // starts at 1, max 1, never auto-regens (refilled by supply/handoff)

    int carrying_battery = -1;
    int bat_debounce_cd = 0;
    int pull_target_cart = -1;     // enemy cart (team id) being channel-stolen, or -1
    int pull_target_charger = -1;  // charger id whose foreign battery is being channel-stolen, or -1
    int pull_ticks = 0;            // channel progress of either kind of steal

    int fp_cd = 0;
    int sound_cd = 0;
    int carry_pulse_cd = 0;

    // Stats
    int kills = 0;
    int assists = 0;
    int deaths = 0;
    int suicides = 0;
    int ff_kills = 0;
    int ff_paras = 0;
    int overcharges = 0;
    int dashes = 0;
    int dp_kills = 0;
    double dmg_dealt = 0.0;
    double ff_dmg = 0.0;
    int batteries_stolen = 0;

    Coating nocked_coating() const {
        int c = static_cast<int>(active_coating);
        return bow_charge > 0 && c > 0 && c < static_cast<int>(coat_ammo.size()) && coat_ammo[c] > 0
            ? active_coating : Coating::None;
    }

    int charge_level(const Rules& r) const {
        if (bow_charge <= 0) return 0;
        if (bow_charge >= r.bow_lv3_ticks) return 3;
        if (bow_charge >= r.bow_lv2_ticks) return 2;
        return 1;
    }
};

struct Drone {
    int team = 0;
    bool active = false;
    double x = 0.0, y = 0.0;
    double hp = 70.0;
    int cd = 0;
    int wall_hover_ticks = 0;
    int sound_cd = 0;  // ticks until the drone is heard again (it hums whenever it is out, flying or hovering)

    bool grants_vision(const Rules& r) const { return active && wall_hover_ticks <= r.drone_wall_hover_max; }
};

struct Cart {
    int team = 0;
    int map_slot = 0;
    double progress = 0.0;
    double x = 0.0, y = 0.0;
    int battery_id = -1;
    bool moving = false;
    int start_delay = 0;  // ticks the cart still stands still after a battery was put on it
};

constexpr int kBatteryCount = 4;  // batteries 0..2 start on the carts, 3 in the centre

struct Battery {
    int id = 0;
    BatLoc loc = BatLoc::Ground;
    int owner_id = -1;  // Carried: player id; OnCart: team; OnCharger: charger id; Ground: -1
    double x = 0.0, y = 0.0;
    double charge = 100.0;
    // Battery 3 only: it has been somewhere other than lying on its starting centre spot (picked up, or moved).
    // From then on it is no longer the public "untouched centre battery", even when dropped back on that exact spot.
    bool left_center = false;
};

struct Charger {
    int id = 0;
    double x = 0.0, y = 0.0;
    int battery_id = -1;
    int last_team = -1;      // team that put the current battery on (its owner)
    int protect_ticks = 0;   // > 0: other teams can neither take nor start channeling this battery
};

struct SupplyPad {
    int id = 0;
    double x = 0.0, y = 0.0;
    bool available = true;
    SupplyKind kind = SupplyKind::Power;
    int seq_idx = 0;
    int respawn_cd = 0;
};

struct Arrow {
    int id = 0;
    int owner = 0;
    int team = 0;
    Coating coating = Coating::None;
    bool is_dragon = false;
    int level = 1;
    double sx = 0.0, sy = 0.0; // origin for Dragon Piercer distance curve
    double x = 0.0, y = 0.0;
    double vx = 0.0, vy = 0.0;
    double damage = 28.0;
    double dist_left = 10.0;
    uint16_t hit_mask = 0; // bitmask of already-hit players for piercing Dragon Piercer
};

struct Afterimage {
    int team = 0;
    double x = 0.0, y = 0.0;
    int ttl = 10;
};

struct BurstFx {
    int team = 0;
    int kind = 0; // 1=blast, 2=para, 3=overcharge
    double x = 0.0, y = 0.0;
    double radius = 2.0;
    int ttl = 10;
};

struct MolotovFlight {
    int id = 0;
    int owner = 0;
    int team = 0;
    double sx = 0.0, sy = 0.0;
    double tx = 0.0, ty = 0.0;
    int elapsed = 0;
    int total_ticks = 12;
};

struct FirePool {
    int id = 0;
    int owner = 0;
    int team = 0;
    double x = 0.0, y = 0.0;
    double radius = 2.6;
    int ttl = 110;
    int max_ttl = 110;
};

struct GrenadeFlight {
    int id = 0;
    int owner = 0;
    int team = 0;
    double sx = 0.0, sy = 0.0;
    double tx = 0.0, ty = 0.0;
    int elapsed = 0;
    int flight_ticks = 10;
    int fuse_left = 9;
};

struct Footprint {
    int team = 0;
    double x = 0.0, y = 0.0;
    bool carrying = false;
    int ttl = 90;
};

struct SoundRipple {
    int team = 0;
    double x = 0.0, y = 0.0;
    double radius = 8.0;
    std::string kind;
    int ttl = 16;
};

struct BoardSignal {
    int tick, pid;
    uint32_t word;
};

struct ReplayEvent {
    int tick = 0;
    std::string kind;
    double x = 0.0, y = 0.0;
    int team = -1;
    std::string text;
};

// Public kill feed entry (no coordinates). Recorded for every death whether or not a replay is kept.
struct KillEvent {
    int tick = 0;
    int victim = -1;
    int killer = -1;    // attacker pid (== victim for a suicide), -1 if none
    int assist = -1;    // teammate of the killer credited with the assist, or -1
    std::string cause;  // "bare" / "power" / "blast" / "para" / "close" / "dragon_piercer" / "molotov" / "grenade"
};

struct TeamLoadout {
    std::string name = "team";
};

struct MatchMetrics {
    int kills_bare = 0;
    int kills_power = 0;
    int kills_blast = 0;
    int kills_para = 0;
    int kills_close = 0;
    int kills_dp = 0;
    int kills_molotov = 0;
    int kills_grenade = 0;
    int kills_melee = 0;
    int melee_stabs = 0;
    int melee_hits = 0;
    int melee_cancels = 0;
    int bow_cancels = 0;           // draws put away with Action::cancel_charge
    int stab_draw_cancels = 0;     // draws dropped by starting a stab
    int shots_bare = 0;
    int shots_power = 0;
    int shots_blast = 0;
    int shots_para = 0;
    int shots_close = 0;
    int dp_fired = 0;
    int molotovs_thrown = 0;
    int grenades_thrown = 0;
    int para_stuns = 0;
    int supply_pickups = 0;
    int exhaustions = 0;
    int drone_kills = 0;
};

struct InvariantViolation {
    int tick = 0;
    std::string kind;
    std::vector<int> units;
    std::string detail;
};

struct InvariantPreTick {
    std::array<double, 12> x{};
    std::array<double, 12> y{};
    std::array<int16_t, 12> fire_cd{};
    std::array<int16_t, 12> dashes{};
    std::array<int16_t, 12> medkit_cd{};
    uint16_t alive_mask = 0;
    uint16_t move_intent_mask = 0;
    uint16_t carrying_mask = 0;
    uint16_t dashing_mask = 0;
    uint16_t pulling_mask = 0;
    uint16_t bow_charge_mask = 0;
    uint16_t dash_cd_ge2_mask = 0;
    uint16_t dp_cd_ge2_mask = 0;
    uint16_t dp_windup_mask = 0;
    uint16_t fire_cd_ge2_mask = 0;
    uint16_t medkit_cd_ge2_mask = 0;
    uint16_t melee_cd_ge2_mask = 0;
    uint16_t melee_windup_mask = 0;
    uint8_t drone_active_mask = 0;
    uint8_t drone_cd_ge2_mask = 0;
    int next_ent_id = 1;
};

struct InvariantTracker {
    std::array<std::array<int, 12>, 12> overlap_ticks{};
    std::array<int, 12> stuck_ticks{};
    std::array<bool, 12> oob_active{};
    std::array<bool, 12> res_active{};
    std::array<bool, 12> nan_active{};
    std::array<bool, 12> cd_state_active{};
    bool any_overlap_active = false;
    bool non_player_oob_active = false;
    bool non_player_res_active = false;
    bool non_player_nan_active = false;
    InvariantPreTick pre{};

    void reset() {
        for (auto& row : overlap_ticks) row.fill(0);
        stuck_ticks.fill(0);
        oob_active.fill(false);
        res_active.fill(false);
        nan_active.fill(false);
        cd_state_active.fill(false);
        any_overlap_active = false;
        non_player_oob_active = false;
        non_player_res_active = false;
        non_player_nan_active = false;
    }
};

// Team messages ("team board"): each of a team's 4 seats owns ONE message of rules.team_board_bits bits (24) that
// all 4 seats of that team can read. A seat can change only its own message; messages start at 0 when the match
// starts, stay until their owner changes them, and are never visible to other teams. Seats are called in slot
// order 0..3 every decision tick, so a later seat already sees what earlier seats wrote this tick.
class TeamBoard {
public:
    explicit TeamBoard(int bits_per_seat = 24) : bits_(std::clamp(bits_per_seat, 1, 32)) {}
    // A worker gets a local snapshot. Its reply contains only its own message;
    // the referee retains exclusive ownership of the live board.
    static TeamBoard for_worker(int bits, int slot, const std::array<uint32_t, 4>& messages) {
        TeamBoard board(bits);
        for (int i = 0; i < 4; ++i) {
            if (!board.put(i, messages[i])) throw std::runtime_error("invalid worker board snapshot");
        }
        board.bind(slot);
        return board;
    }
    TeamBoard(const TeamBoard&) = default;
    TeamBoard(TeamBoard&&) = default;
    TeamBoard& operator=(const TeamBoard&) = delete;  // fixed for the whole match
    TeamBoard& operator=(TeamBoard&&) = delete;

    int bits() const { return bits_; }
    uint32_t max_value() const { return bits_ >= 32 ? 0xFFFFFFFFu : ((1u << bits_) - 1u); }
    // Message of the teammate in `slot` (0..3, your own included); 0 for any other slot.
    uint32_t get(int slot) const { return (slot >= 0 && slot < 4) ? msg_[static_cast<size_t>(slot)] : 0u; }
    // Your own slot while your decide_self runs (-1 outside a call), and your own message.
    int my_slot() const { return self_; }
    uint32_t mine() const { return get(self_); }
    // Replace your own message. Returns false and changes nothing if value > max_value().
    bool set(uint32_t value) {
        if (self_ < 0 || value > max_value()) return false;
        msg_[static_cast<size_t>(self_)] = value;
        return true;
    }
    const std::array<uint32_t, 4>& messages() const { return msg_; }

private:
    friend class SeatHost;  // only the host decides whose turn it is and may pre-fill messages (tests)
    void bind(int slot) { self_ = (slot >= 0 && slot < 4) ? slot : -1; }
    bool put(int slot, uint32_t value) {
        if (slot < 0 || slot >= 4 || value > max_value()) return false;
        msg_[static_cast<size_t>(slot)] = value;
        return true;
    }
    int bits_;
    int self_ = -1;
    std::array<uint32_t, 4> msg_{{0u, 0u, 0u, 0u}};
};

class Engine {
public:
    Rules rules;
    MapData map;
    Rng rng{1};
    int tick = 0;
    bool finished = false;
    // Kept for replay/console compatibility: the first team of rankings(). When several teams share first place
    // it is the lowest team index among them, so it must not decide anything; places() is authoritative.
    int winner_team = -1;
    std::array<int, 3> seat_map = {0, 1, 2};
    std::array<TeamLoadout, 3> loadouts;
    // Public per-match values derived from the seed (the same for all three teams):
    //   match_random  a 32-bit number a program may use as its own source of randomness;
    //   spawn_jit_f/r this match's shift of every spawn point, in cells along (f) and across (r) the line from a
    //                 team's base to the centre battery. It is the same shift in each team's own frame, so the three
    //                 teams start in the same layout.
    uint32_t match_random = 0;
    double spawn_jit_f = 0.0, spawn_jit_r = 0.0;
    std::array<SupplyKind, 7> supply_cycle = {
        SupplyKind::Power, SupplyKind::Blast, SupplyKind::Para, SupplyKind::Close,
        SupplyKind::Medkit, SupplyKind::Molotov, SupplyKind::Grenade
    };

    std::array<Player, 12> players;
    std::array<Drone, 3> drones;
    std::array<Cart, 3> carts;
    std::array<Battery, kBatteryCount> batteries;
    std::vector<Charger> chargers;
    std::vector<SupplyPad> supplies;
    std::vector<Arrow> arrows;
    std::vector<MolotovFlight> molotovs;
    std::vector<FirePool> fire_pools;
    std::vector<GrenadeFlight> grenades;
    std::vector<Afterimage> afterimages;
    std::vector<BurstFx> bursts;
    std::vector<Footprint> footprints;
    std::vector<SoundRipple> sounds;
    std::vector<ReplayEvent> events;
    std::vector<KillEvent> kill_feed;  // public: every death of the match, in order

    int next_ent_id = 1;
    bool record_replay = false;
    std::vector<std::string> replay_frames;
    MatchMetrics metrics;
    std::vector<InvariantViolation> invariant_violations;
    InvariantTracker inv_tracker;

    struct HitEntry {
        int tick = -10000;
        int attacker = -1;
        double dmg = 0.0;
        bool is_cc_or_blast = false; // para / blast / grenade
    };
    std::array<std::vector<HitEntry>, 12> recent_hits;

    // Fog-of-war team view markers (see make_team_view below). On the real simulation fog_team == -1.
    // In a view built for team T: fog_team == T and bit i of fog_visible is exactly what the real engine
    // answered for can_team_see_player(T, i) when the view was built.
    int fog_team = -1;
    uint32_t fog_visible = 0;
    bool is_team_view() const { return fog_team >= 0; }

    // The spawn point of a slot before any wall check: the 2x2 spawn grid is laid out relative to the line from
    // the base to center_battery, so all 3 seats have identical arrival distances for every slot; this match's
    // shift (spawn_jit_f, spawn_jit_r) moves the whole grid, the same way in every team's frame.
    Vec2 spawn_point_raw(int ms, int slot) const {
        Vec2 base = map.bases[ms];
        Vec2 fwd = norm_vec(map.center_battery.x - base.x, map.center_battery.y - base.y);
        if (fwd.x == 0.0 && fwd.y == 0.0) fwd = {0.0, 1.0};
        Vec2 right{-fwd.y, fwd.x};
        static const double F_OFF[4] = {-0.75, 0.75, 0.75, -0.75}; // slots 1,2 front; 0,3 back
        static const double R_OFF[4] = {-0.85, -0.85, 0.85, 0.85};
        const double f = F_OFF[slot] + spawn_jit_f, r = R_OFF[slot] + spawn_jit_r;
        return {quantize(base.x + fwd.x * f + right.x * r), quantize(base.y + fwd.y * f + right.y * r)};
    }

    Vec2 spawn_pos_for(int ms, int slot) const {
        Vec2 sp = spawn_point_raw(ms, slot);
        if (circle_hits_wall(sp.x, sp.y, rules.player_radius)) return map.bases[ms];
        return sp;
    }

    // Per-match values from the seed, drawn from a stream of their own so the engine's rng sequence is untouched.
    // The spawn shift is tried on a 0.01 grid within +-rules.spawn_jitter; a shift that would put any of the 12
    // spawn points into a wall is dropped for the next one (16 tries, then no shift).
    void init_match_random(uint64_t seed) {
        Rng aux(seed ^ 0x5eed0fa11c0ffeeULL);
        match_random = static_cast<uint32_t>(aux.next_u64() >> 32);
        spawn_jit_f = 0.0; spawn_jit_r = 0.0;
        const int steps = static_cast<int>(std::floor(rules.spawn_jitter * 100.0 + 1e-9));
        if (steps <= 0) return;
        for (int attempt = 0; attempt < 16; ++attempt) {
            spawn_jit_f = (aux.next_int(2 * steps + 1) - steps) / 100.0;
            spawn_jit_r = (aux.next_int(2 * steps + 1) - steps) / 100.0;
            bool clear = true;
            for (int ms = 0; ms < 3 && clear; ++ms) {
                for (int s = 0; s < 4 && clear; ++s) {
                    Vec2 sp = spawn_point_raw(ms, s);
                    clear = !circle_hits_wall(sp.x, sp.y, rules.player_radius);
                }
            }
            if (clear) return;
        }
        spawn_jit_f = 0.0; spawn_jit_r = 0.0;
    }

    void init(const Rules& r, const MapData& m, uint64_t seed,
              std::array<int, 3> team_to_slot,
              const std::array<TeamLoadout, 3>& team_loadouts,
              bool keep_replay = false) {
        rules = r;
        map = m;
        rng = Rng(seed);
        init_match_random(seed);
        tick = 0;
        finished = false;
        winner_team = -1;
        seat_map = team_to_slot;
        loadouts = team_loadouts;
        record_replay = keep_replay;
        fog_team = -1;
        fog_visible = 0;
        next_ent_id = 1;
        arrows.clear(); molotovs.clear(); fire_pools.clear(); grenades.clear();
        afterimages.clear(); bursts.clear();
        footprints.clear(); sounds.clear(); events.clear(); kill_feed.clear();
        replay_frames.clear();
        for (auto& rh : recent_hits) rh.clear();
        metrics = MatchMetrics{};
        invariant_violations.clear();
        inv_tracker.reset();

        // Deterministic fixed 7-item supply rotation sequence per seed (fair across all 3 pads!)
        supply_cycle = {
            SupplyKind::Power, SupplyKind::Blast, SupplyKind::Para, SupplyKind::Close,
            SupplyKind::Medkit, SupplyKind::Molotov, SupplyKind::Grenade
        };
        for (int i = 6; i > 0; --i) {
            int j = rng.next_int(i + 1);
            std::swap(supply_cycle[i], supply_cycle[j]);
        }

        chargers.clear();
        for (size_t i = 0; i < map.chargers.size(); ++i) {
            chargers.push_back(Charger{static_cast<int>(i), map.chargers[i].x, map.chargers[i].y, -1, -1});
        }

        for (int t = 0; t < 3; ++t) {
            int ms = seat_map[t];
            Vec2 cp = map.cart_pos(ms, 0.0);
            carts[t] = Cart{t, ms, 0.0, cp.x, cp.y, t, true, 0};  // starts with a full battery, already rolling
            drones[t] = Drone{t, false, map.bases[ms].x, map.bases[ms].y, rules.drone_hp, 0, 0};
            batteries[t] = Battery{t, BatLoc::OnCart, t, cp.x, cp.y, rules.bat_max};

            for (int s = 0; s < 4; ++s) {
                int pid = t * 4 + s;
                Player p;
                p.id = pid; p.team = t; p.slot = s;
                Vec2 sp = spawn_pos_for(ms, s);
                p.x = sp.x;
                p.y = sp.y;
                p.hp = rules.max_hp;
                p.stamina = rules.max_stamina;
                p.alive = true;
                p.dp_cd = (rules.dp_enabled && rules.dp_start_on_cd) ? rules.dp_cd : 0;
                p.has_medkit = rules.medkit_enabled && (rules.medkit_start_count > 0);
                p.molotov_ammo = std::min(rules.molotov_max_count, std::max(0, rules.molotov_start_count));
                p.molotov_regen_cd = 0;
                p.grenade_ammo = rules.grenade_enabled ? std::min(rules.grenade_max_count, std::max(0, rules.grenade_start_count)) : 0;
                for (int c = 1; c <= 4; ++c) {
                    // Coatings switched off: nobody holds any and the capacity reads 0.
                    p.coat_base[c] = rules.coat_enabled ? std::min(rules.coat_base_max, std::max(0, rules.coat_init_ammo)) : 0;
                    p.coat_bonus[c] = 0;
                    p.coat_max[c] = rules.coat_enabled ? rules.coat_base_max + rules.coat_bonus_max : 0;
                    p.coat_ammo[c] = p.coat_base[c] + p.coat_bonus[c];
                    p.coat_regen_cd[c] = 0;
                }
                players[pid] = p;
            }
        }

        batteries[3] = Battery{3, BatLoc::Ground, -1, map.center_battery.x, map.center_battery.y, rules.bat_max};

        supplies.clear();
        for (size_t i = 0; rules.supply_enabled && i < map.supply_spawns.size(); ++i) {
            supplies.push_back(SupplyPad{
                static_cast<int>(i), map.supply_spawns[i].x, map.supply_spawns[i].y,
                true, supply_cycle[0], 0, 0
            });
        }

        if (record_replay) record_frame();
    }

    bool has_los(double x0, double y0, double x1, double y1) const {
        double d = dist(x0, y0, x1, y1);
        int steps = std::max(1, static_cast<int>(std::ceil(d / 0.25)));
        for (int i = 1; i < steps; ++i) {
            double f = static_cast<double>(i) / static_cast<double>(steps);
            if (map.is_solid(static_cast<int>(x0 + (x1 - x0) * f), static_cast<int>(y0 + (y1 - y0) * f))) return false;
        }
        return true;
    }

    bool has_clear_shot(double x0, double y0, double x1, double y1) const {
        double d = dist(x0, y0, x1, y1);
        int steps = std::max(1, static_cast<int>(std::ceil(d / 0.25)));
        for (int i = 1; i <= steps; ++i) {
            double f = static_cast<double>(i) / static_cast<double>(steps);
            if (map.is_blocked(static_cast<int>(x0 + (x1 - x0) * f), static_cast<int>(y0 + (y1 - y0) * f))) return false;
        }
        return true;
    }

    // A player's sight has no range limit: it reaches any point with no solid wall on the straight line to it.
    // Only the drone's sight has a radius (and passes through walls).
    bool can_team_see(int team, double x, double y) const {
        for (int s = 0; s < 4; ++s) {
            const auto& p = players[team * 4 + s];
            if (!p.alive) continue;
            if (has_los(p.x, p.y, x, y)) return true;
        }
        const auto& dr = drones[team];
        if (dr.grants_vision(rules) &&
            dist2(dr.x, dr.y, x, y) <= rules.drone_vision * rules.drone_vision) return true;
        return false;
    }

    bool can_team_see_player(int team, int target_pid) const {
        if (fog_team >= 0 && team == fog_team) {
            // Team view: answer from the mask computed on the real engine (scrubbed enemies keep no position).
            return target_pid >= 0 && target_pid < 12 && ((fog_visible >> target_pid) & 1u) != 0;
        }
        const auto& t = players[target_pid];
        if (!t.alive) return false;
        if (t.team == team) return true;
        return can_team_see(team, t.x, t.y);
    }

    // Dragon Piercer redline of `caster` (in its final dp_redline ticks) is visible to `team` if the caster
    // is visible or any point of the red line lies inside the team's vision. The line is sampled every 0.25
    // from the caster to the map edge, plus the exact nearest point to each alive member of `team`.
    bool dp_redline_visible_to(int team, int caster) const {
        const auto& e = players[caster];
        if (!e.alive || e.dp_windup_left <= 0 || e.dp_windup_left > rules.dp_redline) return false;
        if (can_team_see_player(team, caster)) return true;
        Vec2 dir = norm_vec(e.dp_aim_x, e.dp_aim_y);
        if (dir.x == 0.0 && dir.y == 0.0) return false;
        for (int s = 0; s < 4; ++s) {
            const auto& m = players[team * 4 + s];
            if (!m.alive) continue;
            double rx = m.x - e.x, ry = m.y - e.y;
            double along = rx * dir.x + ry * dir.y;
            if (along < 0.0) continue;
            double proj_x = e.x + dir.x * along, proj_y = e.y + dir.y * along;
            if (can_team_see(team, proj_x, proj_y)) return true;
        }
        for (int i = 1; i < 4 * (map.width + map.height); ++i) {
            double px = e.x + dir.x * (0.25 * i), py = e.y + dir.y * (0.25 * i);
            if (px < 0.0 || py < 0.0 || px > map.width || py > map.height) break;
            if (can_team_see(team, px, py)) return true;
        }
        return false;
    }

    // Public per-team battery count: on the team's cart + carried by its members + charging on a charger
    // the team put it on. Works identically on a team view.
    int team_battery_count(int team) const {
        int n = 0;
        for (const auto& b : batteries) {
            if (b.loc == BatLoc::OnCart && carts[team].battery_id == b.id) n++;
            else if (b.loc == BatLoc::Carried && b.owner_id >= 0 && b.owner_id < 12 && players[b.owner_id].team == team) n++;
            else if (b.loc == BatLoc::OnCharger) {
                for (const auto& ch : chargers) {
                    if (ch.battery_id == b.id && ch.last_team == team) { n++; break; }
                }
            }
        }
        return n;
    }

    // Whether p could start or continue a steal channel on battery bid right now: it sits on an enemy cart within
    // cart_interact_r, or on another team's charger within station_r whose protection has run out.
    bool can_pull_battery(const Player& p, int bid) const {
        if (bid < 0 || bid >= kBatteryCount) return false;
        const auto& b = batteries[bid];
        if (b.loc == BatLoc::OnCart) {
            const int ct = b.owner_id;
            return ct >= 0 && ct < 3 && ct != p.team && carts[ct].battery_id == bid &&
                   dist(p.x, p.y, carts[ct].x, carts[ct].y) <= rules.cart_interact_r;
        }
        if (b.loc == BatLoc::OnCharger) {
            for (const auto& ch : chargers)
                if (ch.battery_id == bid)
                    return ch.last_team >= 0 && ch.last_team != p.team && ch.protect_ticks <= 0 &&
                           dist(p.x, p.y, ch.x, ch.y) <= rules.station_r;
        }
        return false;
    }

    void add_sound(int team, double x, double y, double radius, const std::string& kind) {
        sounds.push_back(SoundRipple{team, quantize(x), quantize(y), radius, kind, rules.sound_ttl});
    }

    void add_event(const std::string& kind, double x, double y, int team, const std::string& text) {
        if (record_replay) {
            events.push_back(ReplayEvent{tick, kind, quantize(x), quantize(y), team, text});
        }
    }

    bool circle_hits_wall(double x, double y, double r) const {
        int x0 = static_cast<int>(std::floor(x - r)), x1 = static_cast<int>(std::floor(x + r));
        int y0 = static_cast<int>(std::floor(y - r)), y1 = static_cast<int>(std::floor(y + r));
        for (int iy = y0; iy <= y1; ++iy) {
            for (int ix = x0; ix <= x1; ++ix) {
                if (!map.is_blocked(ix, iy)) continue;
                double cx = std::clamp(x, static_cast<double>(ix), static_cast<double>(ix + 1));
                double cy = std::clamp(y, static_cast<double>(iy), static_cast<double>(iy + 1));
                if (dist2(x, y, cx, cy) < r * r) return true;
            }
        }
        return false;
    }

    // Longest step s in [0, d] along one axis whose quantized end keeps the circle off every wall (# and G).
    // d itself when that is free; otherwise bisection down to the quantum, so a mover stops flush with the wall
    // (centre r from the face, or touching a corner) instead of a whole step short. Deterministic: fixed iteration
    // count, every tested position quantized, and the returned step is one that was tested free.
    double free_axis_step(double x, double y, double d, double r, bool along_x) const {
        auto free_at = [&](double s) {
            return along_x ? !circle_hits_wall(quantize(x + s), y, r) : !circle_hits_wall(x, quantize(y + s), r);
        };
        if (free_at(d)) return d;
        double lo = 0.0, hi = d;
        for (int k = 0; k < 24; ++k) {
            const double mid = 0.5 * (lo + hi);
            if (free_at(mid)) lo = mid; else hi = mid;
        }
        return lo;
    }

    // Axis-separated sliding: x first, then y; each axis moves as far as it can before touching a wall.
    void move_with_slide(double& x, double& y, double dx, double dy, double r) const {
        x = quantize(x + free_axis_step(x, y, dx, r, true));
        y = quantize(y + free_axis_step(x, y, dy, r, false));
    }

    void drop_player_battery(int pid, bool throw_fwd = false) {
        auto& p = players[pid];
        if (p.carrying_battery < 0) return;
        int bid = p.carrying_battery;
        p.carrying_battery = -1;
        auto& b = batteries[bid];
        b.loc = BatLoc::Ground;
        b.owner_id = -1;
        double tx = p.x, ty = p.y;
        if (throw_fwd) {
            Vec2 dir = norm_vec(p.aim_x, p.aim_y);
            const int steps = std::max(1, rules.bat_throw_check_steps);
            for (int i = 1; i <= steps; ++i) {
                double cx = p.x + dir.x * (rules.bat_throw_range * i / static_cast<double>(steps));
                double cy = p.y + dir.y * (rules.bat_throw_range * i / static_cast<double>(steps));
                if (circle_hits_wall(cx, cy, rules.bat_throw_check_radius)) break;
                tx = cx; ty = cy;
            }
        }
        b.x = quantize(tx); b.y = quantize(ty);
    }

    // `paused` is whether the regen pause was still running at the start of this tick (read before it ticked down),
    // so stamina_regen_delay_ticks blocks exactly that many ticks after the last dash/charge/release tick.
    void regen_stamina(Player& p, double dt, bool paused) {
        if (paused || p.stamina_regen_delay > 0) return;
        p.stamina = std::min(rules.max_stamina, quantize(p.stamina + rules.stamina_regen_per_sec * dt));
        if (p.exhausted && p.stamina >= rules.exhaust_recover) p.exhausted = false;
    }

    int resolve_assist_for_kill(int target_pid, int killer_pid) const {
        if (killer_pid < 0) return -1;
        int kteam = players[killer_pid].team;
        // Priority 1: most recent teammate (not killer) who landed CC/explosive (para/blast/grenade) within window
        int best_cc_pid = -1;
        int best_cc_tick = -1;
        double best_cc_dmg = -1.0;
        // Priority 2: highest total recent damage teammate (>= assist_min_damage) within window
        std::array<double, 12> dmg_sum{};
        std::array<int, 12> last_tick{};
        last_tick.fill(-1);
        for (const auto& h : recent_hits[target_pid]) {
            if (tick - h.tick > rules.assist_window_ticks) continue;
            if (h.attacker < 0 || h.attacker == killer_pid) continue;
            if (players[h.attacker].team != kteam) continue;
            dmg_sum[h.attacker] += h.dmg;
            if (h.tick > last_tick[h.attacker]) last_tick[h.attacker] = h.tick;
            if (h.is_cc_or_blast) {
                if (h.tick > best_cc_tick || (h.tick == best_cc_tick && h.dmg > best_cc_dmg)) {
                    best_cc_tick = h.tick;
                    best_cc_dmg = h.dmg;
                    best_cc_pid = h.attacker;
                }
            }
        }
        if (best_cc_pid >= 0) return best_cc_pid;
        int best_dmg_pid = -1;
        double best_dmg = rules.assist_min_damage - 1e-6;
        int best_dmg_tick = -1;
        for (int s = 0; s < 4; ++s) {
            int pid = kteam * 4 + s;
            if (pid == killer_pid) continue;
            if (dmg_sum[pid] > best_dmg || (std::fabs(dmg_sum[pid] - best_dmg) < 1e-6 && dmg_sum[pid] >= rules.assist_min_damage && last_tick[pid] > best_dmg_tick)) {
                best_dmg = dmg_sum[pid];
                best_dmg_tick = last_tick[pid];
                best_dmg_pid = pid;
            }
        }
        return best_dmg_pid;
    }

    void apply_damage(int target_pid, int attacker_pid, double dmg, bool allow_ff, const std::string& cause, bool is_dp = false) {
        auto& t = players[target_pid];
        if (!t.alive || dmg <= 0.0) return;
        bool is_self = (attacker_pid == target_pid);
        bool is_ally_ff = (attacker_pid >= 0 && !is_self && players[attacker_pid].team == t.team);
        if ((is_self || is_ally_ff) && !allow_ff) return;
        t.hp = quantize(t.hp - dmg);
        if (t.pull_ticks > 0 && dmg >= rules.pull_interrupt_dmg) {
            t.pull_ticks = 0;
            t.pull_target_cart = -1;
            t.pull_target_charger = -1;
        }
        if (attacker_pid >= 0 && !is_self) {
            if (is_ally_ff) players[attacker_pid].ff_dmg += dmg;
            else {
                players[attacker_pid].dmg_dealt += dmg;
                bool is_cc_blast = (cause == "para" || cause == "blast" || cause == "grenade");
                auto& rh = recent_hits[target_pid];
                rh.push_back(HitEntry{tick, attacker_pid, dmg, is_cc_blast});
                if (rh.size() > 16) {
                    int cutoff = tick - rules.assist_window_ticks;
                    rh.erase(std::remove_if(rh.begin(), rh.end(), [cutoff](const HitEntry& e) { return e.tick < cutoff; }), rh.end());
                }
            }
        }
        if (t.hp <= 0.0) {
            t.hp = 0.0;
            t.alive = false;
            t.respawn_cd = rules.respawn_ticks;
            t.bow_charge = 0;
            t.dash_ticks_left = 0;
            t.dp_windup_left = 0;
            t.melee_windup_left = 0;
            t.medkit_cd = 0;
            t.pull_target_cart = -1;
            t.pull_target_charger = -1;
            t.pull_ticks = 0;
            t.stun_ticks = 0;
            t.deaths++;
            drop_player_battery(target_pid, false);
            int feed_assist = -1;
            if (is_self) {
                t.suicides++;
                add_event("suicide", t.x, t.y, t.team,
                          "T" + std::to_string(t.team) + "P" + std::to_string(t.slot) + " self(" + cause + ")");
            } else if (attacker_pid >= 0) {
                if (is_ally_ff) {
                    players[attacker_pid].ff_kills++;
                    add_event("ff_kill", t.x, t.y, t.team,
                              "T" + std::to_string(players[attacker_pid].team) + "P" + std::to_string(players[attacker_pid].slot) +
                              " FF(" + cause + ") T" + std::to_string(t.team) + "P" + std::to_string(t.slot));
                } else {
                    players[attacker_pid].kills++;
                    int assist_pid = resolve_assist_for_kill(target_pid, attacker_pid);
                    std::string assist_tag;
                    if (assist_pid >= 0) {
                        players[assist_pid].assists++;
                        assist_tag = " +A(P" + std::to_string(players[assist_pid].slot) + ")";
                    }
                    feed_assist = assist_pid;
                    if (is_dp) { players[attacker_pid].dp_kills++; metrics.kills_dp++; }
                    else if (cause == "power") metrics.kills_power++;
                    else if (cause == "blast") metrics.kills_blast++;
                    else if (cause == "para") metrics.kills_para++;
                    else if (cause == "close") metrics.kills_close++;
                    else if (cause == "molotov") metrics.kills_molotov++;
                    else if (cause == "grenade") metrics.kills_grenade++;
                    else if (cause == "melee") metrics.kills_melee++;
                    else metrics.kills_bare++;
                    add_event("kill", t.x, t.y, players[attacker_pid].team,
                              "T" + std::to_string(players[attacker_pid].team) + "P" + std::to_string(players[attacker_pid].slot) +
                              assist_tag + " [" + cause + "] T" + std::to_string(t.team) + "P" + std::to_string(t.slot));
                }
            }
            kill_feed.push_back(KillEvent{tick, target_pid, attacker_pid, feed_assist, cause});
            recent_hits[target_pid].clear();
        }
    }

    void apply_knockback(int target_pid, double cx, double cy, double kb) {
        auto& t = players[target_pid];
        if (!t.alive || kb <= 0.0) return;
        Vec2 d = norm_vec(t.x - cx, t.y - cy);
        if (d.x == 0.0 && d.y == 0.0) d = {1.0, 0.0};
        for (int i = 0; i < 6; ++i) move_with_slide(t.x, t.y, d.x * (kb / 6.0), d.y * (kb / 6.0), rules.player_radius);
    }

    void trigger_grenade(double x, double y, int owner_pid) {
        int team = owner_pid >= 0 ? players[owner_pid].team : -1;
        bursts.push_back(BurstFx{team, 4, quantize(x), quantize(y), rules.grenade_radius, 14});
        add_sound(team, x, y, rules.grenade_explode_sound, "grenade_explode");
        add_event("grenade", x, y, team, "T" + std::to_string(team) + " grenade boom!");
        for (int i = 0; i < 12; ++i) {
            auto& p = players[i];
            if (!p.alive) continue;
            double d = dist(x, y, p.x, p.y);
            if (d <= rules.grenade_radius && has_clear_shot(x, y, p.x, p.y)) {
                double falloff = 1.0 - 0.35 * (d / rules.grenade_radius);
                apply_damage(i, owner_pid, rules.grenade_dmg * falloff, true, "grenade");
                if (p.alive) {
                    apply_knockback(i, x, y, rules.grenade_kb * falloff);
                    if (p.carrying_battery >= 0) drop_player_battery(i, false);
                }
            }
        }
        for (int t = 0; t < 3; ++t) {
            if (!drones[t].active) continue;
            if (dist(x, y, drones[t].x, drones[t].y) <= rules.grenade_radius) {
                drones[t].hp -= rules.grenade_dmg;
                if (drones[t].hp <= 0.0) {
                    drones[t].active = false;
                    drones[t].cd = rules.drone_cd;
                    metrics.drone_kills++;
                    add_event("drone_down", drones[t].x, drones[t].y, t, "T" + std::to_string(t) + " drone blasted");
                }
            }
        }
    }

    void trigger_blast(double x, double y, int owner_pid) {
        int team = owner_pid >= 0 ? players[owner_pid].team : -1;
        bursts.push_back(BurstFx{team, 1, quantize(x), quantize(y), rules.blast_radius, 12});
        add_sound(team, x, y, rules.blast_sound, "blast");
        for (int i = 0; i < 12; ++i) {
            auto& p = players[i];
            if (!p.alive) continue;
            double d = dist(x, y, p.x, p.y);
            if (d <= rules.blast_radius && has_clear_shot(x, y, p.x, p.y)) {
                double falloff = 1.0 - 0.35 * (d / rules.blast_radius);
                apply_damage(i, owner_pid, rules.blast_dmg * falloff, true, "blast");
                if (p.alive) {
                    apply_knockback(i, x, y, rules.blast_kb * falloff);
                    if (p.carrying_battery >= 0) drop_player_battery(i, false);
                }
            }
        }
        for (int t = 0; t < 3; ++t) {
            if (!drones[t].active) continue;
            if (dist(x, y, drones[t].x, drones[t].y) <= rules.blast_radius) {
                drones[t].hp -= rules.blast_dmg;
                if (drones[t].hp <= 0.0) {
                    drones[t].active = false;
                    drones[t].cd = rules.drone_cd;
                    metrics.drone_kills++;
                    add_event("drone_down", drones[t].x, drones[t].y, t, "T" + std::to_string(t) + " drone blasted");
                }
            }
        }
    }

    void trigger_para(double x, double y, int owner_pid) {
        int team = owner_pid >= 0 ? players[owner_pid].team : -1;
        bursts.push_back(BurstFx{team, 2, quantize(x), quantize(y), rules.para_radius, 14});
        add_sound(team, x, y, rules.para_sound, "para");
        for (int i = 0; i < 12; ++i) {
            auto& p = players[i];
            if (!p.alive) continue;
            if (dist(x, y, p.x, p.y) <= rules.para_radius && has_clear_shot(x, y, p.x, p.y)) {
                bool is_ff = (owner_pid >= 0 && players[owner_pid].team == p.team && i != owner_pid);
                apply_damage(i, owner_pid, rules.para_direct, true, "para");
                if (p.alive) {
                    p.stun_ticks = std::max(p.stun_ticks, rules.para_stun);
                    metrics.para_stuns++;
                    p.bow_charge = 0;
                    p.dp_windup_left = 0;
                    p.pull_target_cart = -1;
                    p.pull_target_charger = -1;
                    p.pull_ticks = 0;
                    if (p.carrying_battery >= 0) drop_player_battery(i, false);
                    if (is_ff) {
                        players[owner_pid].ff_paras++;
                        add_event("ff_para", p.x, p.y, p.team,
                                  "T" + std::to_string(team) + "P" + std::to_string(players[owner_pid].slot) +
                                  " paralyzed ally P" + std::to_string(p.slot) + "!");
                    }
                }
            }
        }
    }

    // Stabs whose windup ended this tick, resolved after every player has moved. Each striker hits the nearest
    // living enemy within melee_range (centre to centre) whose direction is within the front cone
    // (dot(aim, dir) >= melee_cone_cos) and not behind a wall; ties in distance go to the lower id. No friendly
    // fire, no drones. Several stabs on one target land nearest attacker first (then lower id), so the kill goes
    // to the closest stabber, not to whoever has the lower seat.
    void resolve_melee_strikes(const std::vector<int>& strikers) {
        struct Hit { int attacker, target; double d2; };
        std::vector<Hit> hits;
        const double r2 = rules.melee_range * rules.melee_range;
        for (int i : strikers) {
            const auto& p = players[i];
            if (!p.alive) continue;
            metrics.melee_stabs++;
            int best = -1;
            double best_d2 = 0.0;
            for (int j = 0; j < 12; ++j) {
                const auto& q = players[j];
                if (!q.alive || q.team == p.team) continue;
                const double dx = q.x - p.x, dy = q.y - p.y, d2 = dx * dx + dy * dy;
                if (d2 > r2) continue;
                if (dx * p.aim_x + dy * p.aim_y < rules.melee_cone_cos * std::sqrt(d2)) continue;
                if (!has_clear_shot(p.x, p.y, q.x, q.y)) continue;
                if (best < 0 || d2 < best_d2) { best = j; best_d2 = d2; }
            }
            bursts.push_back(BurstFx{p.team, 5, quantize(p.x + p.aim_x * rules.melee_range),
                                     quantize(p.y + p.aim_y * rules.melee_range), 0.5, 8});
            add_sound(p.team, p.x, p.y, rules.melee_sound, "melee");
            if (best >= 0) hits.push_back(Hit{i, best, best_d2});
        }
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.d2 < b.d2; });
        for (const auto& h : hits) {
            if (!players[h.target].alive) continue;
            metrics.melee_hits++;
            apply_damage(h.target, h.attacker, rules.melee_dmg, false, "melee");
        }
    }

    void spawn_arrow(int owner, Coating coat, bool is_dp, int lv, double x, double y,
                     double dx, double dy, double speed, double dmg, double range) {
        Vec2 n = norm_vec(dx, dy);
        if (n.x == 0.0 && n.y == 0.0) n = {1.0, 0.0};
        double step_v = speed / static_cast<double>(rules.tick_rate);
        arrows.push_back(Arrow{
            next_ent_id++, owner, players[owner].team, coat, is_dp, lv,
            quantize(x), quantize(y),
            quantize(x + n.x * rules.bow_muzzle_offset), quantize(y + n.y * rules.bow_muzzle_offset),
            quantize(n.x * step_v), quantize(n.y * step_v),
            dmg, std::max(0.0, range - rules.bow_muzzle_offset), 0  // range counts from the shooter's centre
        });
    }

    void fire_bow_release(Player& p) {
        int lv = p.charge_level(rules);
        if (lv <= 0) return;
        Coating coat = p.active_coating;
        if (coat != Coating::None && p.coat_ammo[static_cast<int>(coat)] <= 0) {
            coat = Coating::None;
        }
        // Power has a single charge stage: releasing past power_overcharge_ticks puts the bow away instead of
        // firing (the same stagger as a cancel). Checked BEFORE any ammo is spent, like the overcharge while still
        // drawing, so the Power round and its CD are kept.
        // (Reachable when the round arrives on the release tick after drawing with no Power ammo.)
        if (coat == Coating::Power && p.bow_charge >= rules.power_overcharge_ticks) {
            p.bow_charge = 0;
            p.stun_ticks = rules.bow_cancel_stun;
            p.overcharges++;
            bursts.push_back(BurstFx{p.team, 3, p.x, p.y, 1.1, 12});
            add_event("overcharge", p.x, p.y, p.team,
                      "T" + std::to_string(p.team) + "P" + std::to_string(p.slot) + " overcharged!");
            return;
        }
        if (coat != Coating::None) {
            int ci = static_cast<int>(coat);
            // Consume base slot first so its per-coating CD starts immediately while bonus slot stays intact!
            if (p.coat_base[ci] > 0) {
                p.coat_base[ci]--;
                if (rules.coat_regen_ticks[ci] > 0 && p.coat_regen_cd[ci] == 0) {
                    p.coat_regen_cd[ci] = rules.coat_regen_ticks[ci];
                }
            } else if (p.coat_bonus[ci] > 0) {
                p.coat_bonus[ci]--;
            }
            p.coat_ammo[ci] = p.coat_base[ci] + p.coat_bonus[ci];
        }

        if (coat == Coating::Power) {
            // Lv1 instant 1-shot!
            metrics.shots_power++;
            spawn_arrow(p.id, coat, false, lv, p.x, p.y, p.aim_x, p.aim_y, rules.power_speed, rules.power_dmg, rules.power_range);
            add_sound(p.team, p.x, p.y, rules.power_sound, "power");
        } else if (coat == Coating::Close) {
            // 5-arrow fan; Lv2+ all 5 hits = 105 (1-shot!)
            metrics.shots_close++;
            double dmg = (lv >= 2) ? rules.close_lv2_dmg : rules.close_lv1_dmg;
            for (const auto& rot : FAN5_ROT) {
                double rx = p.aim_x * rot.first - p.aim_y * rot.second;
                double ry = p.aim_x * rot.second + p.aim_y * rot.first;
                spawn_arrow(p.id, coat, false, lv, p.x, p.y, rx, ry, rules.close_speed, dmg, rules.close_range);
            }
            add_sound(p.team, p.x, p.y, rules.close_sound, "close");
        } else {
            if (coat == Coating::Blast) metrics.shots_blast++;
            else if (coat == Coating::Para) metrics.shots_para++;
            else metrics.shots_bare++;
            double dmg = (lv == 3) ? rules.lv3_dmg : (lv == 2 ? rules.lv2_dmg : rules.lv1_dmg);
            double rng_d = (lv == 3) ? rules.lv3_range : (lv == 2 ? rules.lv2_range : rules.lv1_range);
            double spd_d = (lv == 3) ? rules.lv3_speed : (lv == 2 ? rules.lv2_speed : rules.lv1_speed);
            if (coat == Coating::Blast) {
                dmg = rules.blast_direct;
                rng_d = rules.blast_range;
                spd_d = rules.blast_speed;
            } else if (coat == Coating::Para) {
                dmg = 0.0; // para damage handled in AoE burst
                rng_d = rules.para_range;
                spd_d = rules.para_speed;
            }
            spawn_arrow(p.id, coat, false, lv, p.x, p.y, p.aim_x, p.aim_y, spd_d, dmg, rng_d);
            add_sound(p.team, p.x, p.y, rules.bow_sound, coating_name(coat));
        }

        p.bow_charge = 0;
        p.fire_cd = rules.bow_cd;
        p.stamina_regen_delay = rules.stamina_regen_delay_ticks;
        // Every release costs stamina; a release that empties it winds the player, like a dash that does.
        p.stamina = std::max(0.0, quantize(p.stamina - rules.bow_release_cost));
        if (p.stamina <= 0.01 && !p.exhausted) {
            p.exhausted = true;
            metrics.exhaustions++;
        }
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline))
#endif
    void capture_invariant_pre_tick_into(const std::array<Action, 12>& actions, InvariantPreTick& pre) const {
        pre.next_ent_id = next_ent_id;
        uint8_t d_act = 0, d_cd2 = 0;
        for (int t = 0; t < 3; ++t) {
            if (drones[t].active) d_act |= static_cast<uint8_t>(1u << t);
            if (drones[t].cd >= 2) d_cd2 |= static_cast<uint8_t>(1u << t);
        }
        pre.drone_active_mask = d_act;
        pre.drone_cd_ge2_mask = d_cd2;

        uint16_t alive_m = 0, mv_m = 0, carry_m = 0, dash_m = 0, pull_m = 0, bc_m = 0;
        uint16_t dcd_m = 0, dpcd_m = 0, dpw_m = 0, fcd_m = 0, mcd_m = 0, mlcd_m = 0, mlw_m = 0;
        for (int i = 0; i < 12; ++i) {
            const auto& p = players[i];
            const auto& a = actions[i];
            const uint16_t bit = static_cast<uint16_t>(1u << i);
            pre.x[i] = p.x;
            pre.y[i] = p.y;
            pre.fire_cd[i] = static_cast<int16_t>(p.fire_cd);
            pre.dashes[i] = static_cast<int16_t>(p.dashes);
            pre.medkit_cd[i] = static_cast<int16_t>(p.medkit_cd);
            if (p.alive) {
                alive_m |= bit;
                if (p.carrying_battery >= 0) carry_m |= bit;
                if (p.dash_ticks_left > 0) dash_m |= bit;
                if (p.pull_ticks > 0) pull_m |= bit;
                if (p.bow_charge > 0) bc_m |= bit;
                if (p.dash_cd >= 2) dcd_m |= bit;
                if (p.dp_cd >= 2) dpcd_m |= bit;
                if (p.dp_windup_left > 0) dpw_m |= bit;
                if (p.fire_cd >= 2) fcd_m |= bit;
                if (p.medkit_cd >= 2) mcd_m |= bit;
                if (p.melee_cd >= 2) mlcd_m |= bit;
                if (p.melee_windup_left > 0) mlw_m |= bit;
                if (p.stun_ticks <= 1 && p.dp_windup_left == 0 &&
                    (std::fabs(a.move_x) > 1e-6 || std::fabs(a.move_y) > 1e-6) &&
                    std::isfinite(a.move_x + a.move_y)) {
                    mv_m |= bit;
                }
            }
        }
        pre.alive_mask = alive_m;
        pre.move_intent_mask = mv_m;
        pre.carrying_mask = carry_m;
        pre.dashing_mask = dash_m;
        pre.pulling_mask = pull_m;
        pre.bow_charge_mask = bc_m;
        pre.dash_cd_ge2_mask = dcd_m;
        pre.dp_cd_ge2_mask = dpcd_m;
        pre.dp_windup_mask = dpw_m;
        pre.fire_cd_ge2_mask = fcd_m;
        pre.medkit_cd_ge2_mask = mcd_m;
        pre.melee_cd_ge2_mask = mlcd_m;
        pre.melee_windup_mask = mlw_m;
    }

    InvariantPreTick capture_invariant_pre_tick(const std::array<Action, 12>& actions) const {
        InvariantPreTick pre;
        capture_invariant_pre_tick_into(actions, pre);
        return pre;
    }

    // Strictly read-only post-tick invariant check (takes `const Engine&` so simulation state cannot be mutated).
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline))
#endif
    static void check_tick_invariants(const Engine& eng,
                                      const InvariantPreTick& pre,
                                      const std::array<Action, 12>& actions,
                                      InvariantTracker& tracker,
                                      std::vector<InvariantViolation>& out) {
        const Rules& r = eng.rules;
        if (!r.inv_enabled || eng.is_team_view()) return;

        auto record = [&](const char* kind, std::vector<int> units, std::string detail) {
            if (static_cast<int>(out.size()) < r.inv_max_recorded_violations) {
                out.push_back(InvariantViolation{eng.tick, kind, std::move(units), std::move(detail)});
            }
        };

        const double max_x = static_cast<double>(eng.map.width);
        const double max_y = static_cast<double>(eng.map.height);
        const double eps2 = r.inv_stuck_move_eps * r.inv_stuck_move_eps;

        // Pre-scan spawned projectiles ONLY when at least one player had fire_cd >= 2
        uint16_t spawned_bow_arrow = 0;
        uint16_t spawned_molotov = 0;
        uint16_t spawned_grenade = 0;
        if (pre.fire_cd_ge2_mask != 0) {
            for (const auto& ar : eng.arrows) {
                if (!ar.is_dragon && ar.id >= pre.next_ent_id && ar.owner >= 0 && ar.owner < 12) {
                    spawned_bow_arrow |= static_cast<uint16_t>(1u << ar.owner);
                }
            }
            for (const auto& mf : eng.molotovs) {
                if (mf.id >= pre.next_ent_id && mf.owner >= 0 && mf.owner < 12) {
                    spawned_molotov |= static_cast<uint16_t>(1u << mf.owner);
                }
            }
            for (const auto& gr : eng.grenades) {
                if (gr.id >= pre.next_ent_id && gr.owner >= 0 && gr.owner < 12) {
                    spawned_grenade |= static_cast<uint16_t>(1u << gr.owner);
                }
            }
        }

        // Single fused pass over all 12 players: NaN/Inf, OOB, resources, cooldowns, and lazy wall-blocked stuck check
        uint16_t unblocked_stall_mask = 0;
        for (int i = 0; i < 12; ++i) {
            const auto& p = eng.players[i];
            const uint16_t bit = static_cast<uint16_t>(1u << i);

            // 1. NaN / Inf (single IEEE-754 sum check; inspects individual fields only on failure)
            const double sum = p.x + p.y + p.aim_x + p.aim_y + p.hp + p.stamina +
                               p.dash_vx + p.dash_vy + p.dp_aim_x + p.dp_aim_y + p.dmg_dealt + p.ff_dmg;
            if (!std::isfinite(sum)) {
                const char* bad_field = nullptr;
                if (!std::isfinite(p.x)) bad_field = "x";
                else if (!std::isfinite(p.y)) bad_field = "y";
                else if (!std::isfinite(p.aim_x)) bad_field = "aim_x";
                else if (!std::isfinite(p.aim_y)) bad_field = "aim_y";
                else if (!std::isfinite(p.hp)) bad_field = "hp";
                else if (!std::isfinite(p.stamina)) bad_field = "stamina";
                else if (!std::isfinite(p.dash_vx)) bad_field = "dash_vx";
                else if (!std::isfinite(p.dash_vy)) bad_field = "dash_vy";
                else if (!std::isfinite(p.dp_aim_x)) bad_field = "dp_aim_x";
                else if (!std::isfinite(p.dp_aim_y)) bad_field = "dp_aim_y";
                else if (!std::isfinite(p.dmg_dealt)) bad_field = "dmg_dealt";
                else if (!std::isfinite(p.ff_dmg)) bad_field = "ff_dmg";
                if (bad_field != nullptr) {
                    if (!tracker.nan_active[i]) {
                        record("nan_or_inf", {i}, "player " + std::to_string(i) + " non-finite " + bad_field);
                        tracker.nan_active[i] = true;
                    }
                } else {
                    tracker.nan_active[i] = false;
                }
            } else if (tracker.nan_active[i]) {
                tracker.nan_active[i] = false;
            }

            // 2. Out of bounds
            if (p.alive && (p.x < 0.0 || p.y < 0.0 || p.x > max_x || p.y > max_y) &&
                std::isfinite(p.x) && std::isfinite(p.y)) {
                if (!tracker.oob_active[i]) {
                    record("out_of_bounds", {i},
                           "player " + std::to_string(i) + " at (" + json::fmt_num(p.x) + "," + json::fmt_num(p.y) +
                           ") outside [0," + std::to_string(eng.map.width) + "]x[0," + std::to_string(eng.map.height) + "]");
                    tracker.oob_active[i] = true;
                }
            } else if (tracker.oob_active[i]) {
                tracker.oob_active[i] = false;
            }

            // 3. Invalid HP or resource values
            const bool bad_hp = (p.hp < -1e-6 || p.hp > r.max_hp + 1e-6 || (p.alive && p.hp <= 0.0)) && std::isfinite(p.hp);
            const bool bad_stam = (p.stamina < -1e-6 || p.stamina > r.max_stamina + 1e-6) && std::isfinite(p.stamina);
            const bool bad_ammo = (p.molotov_ammo < 0 || p.molotov_ammo > r.molotov_max_count ||
                                   p.grenade_ammo < 0 || p.grenade_ammo > r.grenade_max_count);
            const int min_timer = p.fire_cd | p.dash_cd | p.dp_cd | p.respawn_cd | p.stun_ticks |
                                  p.medkit_cd | p.bat_debounce_cd | p.bow_charge | p.dash_ticks_left |
                                  p.dp_windup_left | p.pull_ticks;
            int bad_coat = 0;
            for (int c = 1; c <= 4; ++c) {
                if ((p.coat_base[c] | p.coat_bonus[c] | p.coat_ammo[c] | p.coat_regen_cd[c]) < 0 ||
                    p.coat_base[c] > r.coat_base_max ||
                    p.coat_bonus[c] > r.coat_bonus_max ||
                    p.coat_ammo[c] != p.coat_base[c] + p.coat_bonus[c] ||
                    p.coat_ammo[c] > r.coat_cap_max) {
                    bad_coat = c;
                    break;
                }
            }
            if (bad_hp || bad_stam || bad_ammo || min_timer < 0 || bad_coat > 0) {
                if (!tracker.res_active[i]) {
                    std::string bad;
                    if (bad_hp) bad = "hp=" + json::fmt_num(p.hp) + " alive=" + std::to_string(p.alive ? 1 : 0);
                    else if (bad_stam) bad = "stamina=" + json::fmt_num(p.stamina);
                    else if (p.molotov_ammo < 0 || p.molotov_ammo > r.molotov_max_count) bad = "molotov_ammo=" + std::to_string(p.molotov_ammo);
                    else if (p.grenade_ammo < 0 || p.grenade_ammo > r.grenade_max_count) bad = "grenade_ammo=" + std::to_string(p.grenade_ammo);
                    else if (min_timer < 0) bad = "negative timer/counter";
                    else {
                        bad = "coating[" + std::to_string(bad_coat) + "] base=" + std::to_string(p.coat_base[bad_coat]) +
                              " bonus=" + std::to_string(p.coat_bonus[bad_coat]) + " ammo=" + std::to_string(p.coat_ammo[bad_coat]) +
                              " cd=" + std::to_string(p.coat_regen_cd[bad_coat]);
                    }
                    record("invalid_resource", {i}, "player " + std::to_string(i) + " invalid " + bad);
                    tracker.res_active[i] = true;
                }
            } else if (tracker.res_active[i]) {
                tracker.res_active[i] = false;
            }

            // 4. Skill executed while cooldown not finished
            if (pre.alive_mask & bit) {
                if (pre.fire_cd_ge2_mask & bit) {
                    if (!(pre.bow_charge_mask & bit) && p.bow_charge > 0) {
                        record("skill_on_cooldown", {i}, "bow charge started while fire_cd=" + std::to_string(pre.fire_cd[i]));
                    }
                    // Detect bow/ranged fire during cooldown via fire_cd reset/increase (catches point-blank arrows
                    // that hit and despawn within the same tick), plus fallback projectile scan for direct spawns.
                    if (p.fire_cd > pre.fire_cd[i] - 1) {
                        record("skill_on_cooldown", {i},
                               "ranged/bow attack executed while fire_cd=" + std::to_string(pre.fire_cd[i]) +
                               " (curr fire_cd=" + std::to_string(p.fire_cd) + ")");
                    } else if (spawned_bow_arrow & bit) {
                        record("skill_on_cooldown", {i}, "bow fired while fire_cd=" + std::to_string(pre.fire_cd[i]));
                    } else if (spawned_molotov & bit) {
                        record("skill_on_cooldown", {i}, "molotov thrown while fire_cd=" + std::to_string(pre.fire_cd[i]));
                    } else if (spawned_grenade & bit) {
                        record("skill_on_cooldown", {i}, "grenade thrown while fire_cd=" + std::to_string(pre.fire_cd[i]));
                    }
                }
                if ((pre.dash_cd_ge2_mask & bit) && p.dashes > pre.dashes[i]) {
                    record("skill_on_cooldown", {i}, "dash executed while dash_cd>=2");
                }
                if ((pre.dp_cd_ge2_mask & bit) && !(pre.dp_windup_mask & bit) && p.dp_windup_left > 0) {
                    record("skill_on_cooldown", {i}, "dragon_piercer started while dp_cd>=2");
                }
                if ((pre.medkit_cd_ge2_mask & bit) && p.medkit_cd > pre.medkit_cd[i]) {
                    record("skill_on_cooldown", {i}, "medkit started while medkit_cd=" + std::to_string(pre.medkit_cd[i]));
                }
                if ((pre.melee_cd_ge2_mask & bit) && !(pre.melee_windup_mask & bit) && p.melee_windup_left > 0) {
                    record("skill_on_cooldown", {i}, "melee stab started while melee_cd>=2");
                }
            }
            if (p.alive && p.bow_charge > 0 && p.fire_cd > 0) {
                if (!tracker.cd_state_active[i]) {
                    record("skill_on_cooldown", {i}, "bow_charge=" + std::to_string(p.bow_charge) + " active while fire_cd=" + std::to_string(p.fire_cd));
                    tracker.cd_state_active[i] = true;
                }
            } else if (tracker.cd_state_active[i]) {
                tracker.cd_state_active[i] = false;
            }

            // 5. Stuck unit: unblocked move intent yet unchanged position for > inv_max_stuck_ticks.
            // wall_blocked is evaluated LAZILY only on the rare ticks where move_intent && !did_move.
            if (p.alive && (pre.move_intent_mask & bit)) {
                const double dx = p.x - pre.x[i], dy = p.y - pre.y[i];
                const double d2 = dx * dx + dy * dy;
                if (!(d2 > eps2) && std::isfinite(pre.x[i] + pre.y[i] + p.x + p.y)) {
                    bool wall_blocked = false;
                    if (!eng.circle_hits_wall(pre.x[i], pre.y[i], r.player_radius)) {
                        double step_x = 0.0, step_y = 0.0;
                        if ((pre.dashing_mask & bit) || p.dashes > pre.dashes[i]) {
                            step_x = p.dash_vx;
                            step_y = p.dash_vy;
                        } else {
                            const double dt = 1.0 / static_cast<double>(std::max(1, r.tick_rate));
                            Vec2 mv = norm_vec(actions[i].move_x, actions[i].move_y);
                            double spd = r.move_speed;
                            if (pre.carrying_mask & bit) spd *= r.carry_speed_mult;
                            if ((pre.pulling_mask & bit) || p.pull_ticks > 0) spd *= r.pull_speed_mult;
                            if (pre.bow_charge_mask & bit) spd *= r.bow_charge_speed_mult;
                            step_x = mv.x * spd * dt;
                            step_y = mv.y * spd * dt;
                        }
                        double nx = quantize(pre.x[i] + step_x);
                        double ny = quantize(pre.y[i] + step_y);
                        bool can_x = (std::fabs(nx - pre.x[i]) > r.inv_stuck_move_eps) &&
                                     !eng.circle_hits_wall(nx, pre.y[i], r.player_radius);
                        bool can_y = (std::fabs(ny - pre.y[i]) > r.inv_stuck_move_eps) &&
                                     !eng.circle_hits_wall(pre.x[i], ny, r.player_radius);
                        wall_blocked = (!can_x && !can_y);
                    }
                    if (!wall_blocked) {
                        unblocked_stall_mask |= bit;
                        tracker.stuck_ticks[i]++;
                        if (tracker.stuck_ticks[i] == r.inv_max_stuck_ticks + 1) {
                            record("stuck_unit", {i},
                                   "player " + std::to_string(i) + " had move intent without moving for " +
                                   std::to_string(tracker.stuck_ticks[i]) + " ticks at (" +
                                   json::fmt_num(p.x) + "," + json::fmt_num(p.y) + ")");
                        }
                    } else {
                        tracker.stuck_ticks[i] = 0;
                    }
                } else {
                    tracker.stuck_ticks[i] = 0;
                }
            } else if (tracker.stuck_ticks[i] != 0) {
                tracker.stuck_ticks[i] = 0;
            }
        }

        // Non-player entities: drones, carts, batteries, projectiles (fused NaN / OOB / resource checks)
        int np_nan_kind = 0, np_nan_id = 0;
        int np_oob_kind = 0, np_oob_id = 0;
        double np_oob_x = 0.0, np_oob_y = 0.0;
        int np_res_kind = 0, np_res_id = 0;
        for (int t = 0; t < 3; ++t) {
            const auto& d = eng.drones[t];
            if (!(pre.drone_active_mask & (1u << t)) && (pre.drone_cd_ge2_mask & (1u << t)) && d.active) {
                record("skill_on_cooldown", {t * 4}, "drone deployed while drone_cd>=2");
            }
            if (!np_nan_kind && !std::isfinite(d.x + d.y + d.hp)) {
                np_nan_kind = 1; np_nan_id = t;
            }
            if (!np_oob_kind && d.active && (d.x < 0.0 || d.y < 0.0 || d.x > max_x || d.y > max_y) &&
                std::isfinite(d.x) && std::isfinite(d.y)) {
                np_oob_kind = 1; np_oob_id = t; np_oob_x = d.x; np_oob_y = d.y;
            }
            if (!np_res_kind && (((d.active && (d.hp <= 0.0 || d.hp > r.drone_hp + 1e-6) && std::isfinite(d.hp)) ||
                d.cd < 0))) {
                np_res_kind = 1; np_res_id = t;
            }
            const auto& c = eng.carts[t];
            if (!np_nan_kind && !std::isfinite(c.x + c.y + c.progress)) {
                np_nan_kind = 2; np_nan_id = t;
            }
            if (!np_oob_kind && (c.x < 0.0 || c.y < 0.0 || c.x > max_x || c.y > max_y) &&
                std::isfinite(c.x) && std::isfinite(c.y)) {
                np_oob_kind = 2; np_oob_id = t; np_oob_x = c.x; np_oob_y = c.y;
            }
            if (!np_res_kind && (c.progress < -1e-6 || c.progress > 100.0 + 1e-6) && std::isfinite(c.progress)) {
                np_res_kind = 2; np_res_id = t;
            }
        }
        for (int b = 0; b < 4; ++b) {
            const auto& bat = eng.batteries[b];
            if (!np_nan_kind && !std::isfinite(bat.x + bat.y + bat.charge)) {
                np_nan_kind = 3; np_nan_id = b;
            }
            if (!np_oob_kind && (bat.x < 0.0 || bat.y < 0.0 || bat.x > max_x || bat.y > max_y) &&
                std::isfinite(bat.x) && std::isfinite(bat.y)) {
                np_oob_kind = 3; np_oob_id = b; np_oob_x = bat.x; np_oob_y = bat.y;
            }
            if (!np_res_kind && (bat.charge < -1e-6 || bat.charge > r.bat_max + 1e-6) && std::isfinite(bat.charge)) {
                np_res_kind = 3; np_res_id = b;
            }
        }
        if (!np_nan_kind) {
            for (const auto& ar : eng.arrows) {
                if (!std::isfinite(ar.x + ar.y + ar.vx + ar.vy + ar.sx + ar.sy + ar.damage + ar.dist_left)) {
                    np_nan_kind = 4; np_nan_id = ar.id; break;
                }
            }
        }
        if (!np_nan_kind) {
            for (const auto& mf : eng.molotovs) {
                if (!std::isfinite(mf.sx + mf.sy + mf.tx + mf.ty)) {
                    np_nan_kind = 5; np_nan_id = mf.id; break;
                }
            }
        }
        if (!np_nan_kind) {
            for (const auto& fp : eng.fire_pools) {
                if (!std::isfinite(fp.x + fp.y + fp.radius)) {
                    np_nan_kind = 6; np_nan_id = fp.id; break;
                }
            }
        }
        if (!np_nan_kind) {
            for (const auto& gr : eng.grenades) {
                if (!std::isfinite(gr.sx + gr.sy + gr.tx + gr.ty)) {
                    np_nan_kind = 7; np_nan_id = gr.id; break;
                }
            }
        }
        if (np_nan_kind) {
            if (!tracker.non_player_nan_active) {
                static const char* kNanNames[] = {"", "drone", "cart", "battery", "arrow", "molotov", "fire_pool", "grenade"};
                record("nan_or_inf", {}, std::string(kNanNames[np_nan_kind]) + " " + std::to_string(np_nan_id) + " has non-finite field");
                tracker.non_player_nan_active = true;
            }
        } else if (tracker.non_player_nan_active) {
            tracker.non_player_nan_active = false;
        }
        if (np_oob_kind) {
            if (!tracker.non_player_oob_active) {
                static const char* kOobNames[] = {"", "drone", "cart", "battery"};
                record("out_of_bounds", {},
                       std::string(kOobNames[np_oob_kind]) + " " + std::to_string(np_oob_id) + " at (" +
                       json::fmt_num(np_oob_x) + "," + json::fmt_num(np_oob_y) + ") out of bounds");
                tracker.non_player_oob_active = true;
            }
        } else if (tracker.non_player_oob_active) {
            tracker.non_player_oob_active = false;
        }
        if (np_res_kind) {
            if (!tracker.non_player_res_active) {
                std::string detail;
                if (np_res_kind == 1) {
                    const auto& d = eng.drones[np_res_id];
                    detail = "drone " + std::to_string(np_res_id) + " invalid hp=" + json::fmt_num(d.hp) +
                             " cd=" + std::to_string(d.cd);
                } else if (np_res_kind == 2) {
                    detail = "cart " + std::to_string(np_res_id) + " invalid progress=" + json::fmt_num(eng.carts[np_res_id].progress);
                } else {
                    detail = "battery " + std::to_string(np_res_id) + " invalid charge=" + json::fmt_num(eng.batteries[np_res_id].charge);
                }
                record("invalid_resource", {}, std::move(detail));
                tracker.non_player_res_active = true;
            }
        } else if (tracker.non_player_res_active) {
            tracker.non_player_res_active = false;
        }

        // 6. Unit overlap lasting > inv_max_overlap_ticks (fixed 12 players -> 66 bounded pairs).
        // Uses the same !wall_blocked exemption (unblocked_stall_mask) so teammates pushing the same wall
        // corner do not false-positive, while embedded-wall or open-space overlap freezes still trigger.
        if (r.inv_overlap_require_blocked_move && unblocked_stall_mask == 0) {
            if (tracker.any_overlap_active) {
                for (auto& row : tracker.overlap_ticks) row.fill(0);
                tracker.any_overlap_active = false;
            }
        } else {
            const double ov_r = 2.0 * r.player_radius * r.inv_overlap_radius_mult;
            const double ov_r2 = ov_r * ov_r;
            bool next_any_overlap = false;
            for (int i = 0; i < 12; ++i) {
                const auto& pi = eng.players[i];
                const bool i_stalled = (unblocked_stall_mask & (1u << i)) != 0;
                for (int j = i + 1; j < 12; ++j) {
                    const auto& pj = eng.players[j];
                    if (!pi.alive || !pj.alive || !std::isfinite(pi.x + pi.y + pj.x + pj.y)) {
                        tracker.overlap_ticks[i][j] = 0;
                        continue;
                    }
                    bool blocked_pair = i_stalled || ((unblocked_stall_mask & (1u << j)) != 0);
                    if (r.inv_overlap_require_blocked_move && !blocked_pair) {
                        tracker.overlap_ticks[i][j] = 0;
                        continue;
                    }
                    double d2 = dist2(pi.x, pi.y, pj.x, pj.y);
                    if (d2 < ov_r2) {
                        tracker.overlap_ticks[i][j]++;
                        next_any_overlap = true;
                        if (tracker.overlap_ticks[i][j] == r.inv_max_overlap_ticks + 1) {
                            record("unit_overlap", {i, j},
                                   "players " + std::to_string(i) + " and " + std::to_string(j) +
                                   " overlapped (dist=" + json::fmt_num(std::sqrt(d2)) +
                                   " < " + json::fmt_num(ov_r) + ") for " +
                                   std::to_string(tracker.overlap_ticks[i][j]) + " consecutive ticks");
                        }
                    } else {
                        tracker.overlap_ticks[i][j] = 0;
                    }
                }
            }
            tracker.any_overlap_active = next_any_overlap;
        }
    }

    void run_invariant_check(const InvariantPreTick& pre, const std::array<Action, 12>& actions) {
        check_tick_invariants(static_cast<const Engine&>(*this), pre, actions, inv_tracker, invariant_violations);
    }

    std::string invariant_violations_json() const {
        std::ostringstream o;
        o << "[";
        for (size_t i = 0; i < invariant_violations.size(); ++i) {
            if (i) o << ',';
            const auto& v = invariant_violations[i];
            o << "{\"tick\":" << v.tick
              << ",\"kind\":" << json::escape_str(v.kind)
              << ",\"units\":[";
            for (size_t u = 0; u < v.units.size(); ++u) {
                if (u) o << ',';
                o << v.units[u];
            }
            o << "],\"detail\":" << json::escape_str(v.detail) << "}";
        }
        o << "]";
        return o.str();
    }

    // A ground battery goes to the closest empty-handed seat that names it in pick_battery. Resolve after everyone
    // has moved and dropped/thrown, so a later seat gets the same chance at a new loose battery. A seat that loses
    // the claim gets nothing this tick: its pick named a battery that is now in someone's hands.
    void resolve_ground_pickups(std::array<int, 12>& pick) {
        const auto radius = std::llround(rules.bat_pickup_r * coordinate_scale);
        for (auto& b : batteries) {
            if (b.loc != BatLoc::Ground) continue;
            auto closest = radius * radius;
            std::array<int, 12> tied;
            int count = 0;
            for (const auto& p : players) {
                if (pick[p.id] != b.id || p.carrying_battery >= 0) continue;
                // Compare exact squared distances on the engine's position grid, including the boundary.
                const auto dx = std::llround((p.x - b.x) * coordinate_scale);
                const auto dy = std::llround((p.y - b.y) * coordinate_scale);
                const auto d2 = dx * dx + dy * dy;
                if (d2 > closest) continue;
                if (d2 < closest) {
                    closest = d2;
                    count = 0;
                }
                tied[count++] = p.id;
            }
            if (!count) continue;
            int winner = tied[0];
            if (count > 1) {
                // The same seed picks the same physical seat when team labels rotate.
                auto spawn_order = [&](int id) { return seat_map[players[id].team] * 4 + players[id].slot; };
                std::sort(tied.begin(), tied.begin() + count, [&](int a, int c) { return spawn_order(a) < spawn_order(c); });
                winner = tied[rng.next_int(count)];
            }
            b.loc = BatLoc::Carried;
            b.owner_id = winner;
            players[winner].carrying_battery = b.id;
            players[winner].bat_debounce_cd = rules.bat_debounce_ticks;
            pick[winner] = -1;
        }
    }

    void step_tick(const std::array<Action, 12>& actions) {
        if (finished) return;
        const bool run_inv = rules.inv_enabled && !is_team_view();
        if (run_inv) capture_invariant_pre_tick_into(actions, inv_tracker.pre);
        const double dt = 1.0 / static_cast<double>(rules.tick_rate);

        // 1. Decay transient visual/intel effects
        for (auto& fp : footprints) fp.ttl--;
        footprints.erase(std::remove_if(footprints.begin(), footprints.end(), [](const Footprint& f) { return f.ttl <= 0; }), footprints.end());
        for (auto& sr : sounds) sr.ttl--;
        sounds.erase(std::remove_if(sounds.begin(), sounds.end(), [](const SoundRipple& s) { return s.ttl <= 0; }), sounds.end());
        for (auto& af : afterimages) af.ttl--;
        afterimages.erase(std::remove_if(afterimages.begin(), afterimages.end(), [](const Afterimage& a) { return a.ttl <= 0; }), afterimages.end());
        for (auto& bf : bursts) bf.ttl--;
        bursts.erase(std::remove_if(bursts.begin(), bursts.end(), [](const BurstFx& b) { return b.ttl <= 0; }), bursts.end());

        // 2. Movement, then simultaneous ground battery claims, then the remaining actions in seat order.
        struct PlayerTurn {
            bool active = false;
            bool regen_paused = false;
            bool meleeing = false;
            bool fire_dragon = false;
        };
        std::array<PlayerTurn, 12> turns{};
        std::array<int, 12> pick_req;   // battery each seat may take this tick (-1: none)
        pick_req.fill(-1);
        std::array<bool, 12> put_req{}, swap_req{};
        std::vector<int> melee_strikes;  // stabs whose windup ends this tick (resolved in 2b)
        for (int i = 0; i < 12; ++i) {
            auto& p = players[i];
            const auto& a = actions[i];
            if (!p.alive) {
                if (--p.respawn_cd <= 0) {
                    int ms = seat_map[p.team];
                    Vec2 sp = spawn_pos_for(ms, p.slot);
                    p.alive = true;
                    p.hp = rules.max_hp;
                    p.stamina = rules.max_stamina;
                    p.exhausted = false;
                    p.x = sp.x;
                    p.y = sp.y;
                    p.fire_cd = 0; p.bow_charge = 0; p.dash_ticks_left = 0; p.dash_cd = 0;
                    p.stamina_regen_delay = 0;
                    p.dp_windup_left = 0; p.stun_ticks = 0; p.medkit_cd = 0;
                    p.melee_cd = 0; p.melee_windup_left = 0;
                    p.bat_debounce_cd = 0; p.pull_target_cart = -1; p.pull_target_charger = -1; p.pull_ticks = 0;
                    recent_hits[i].clear();
                }
                continue;
            }

            if (p.fire_cd > 0) p.fire_cd--;
            if (p.dash_cd > 0) p.dash_cd--;
            const bool regen_paused = p.stamina_regen_delay > 0;  // ticks still paused, read before it ticks down
            if (p.stamina_regen_delay > 0) p.stamina_regen_delay--;
            if (p.dp_cd > 0) p.dp_cd--;
            if (p.melee_cd > 0) p.melee_cd--;
            if (p.stun_ticks > 0) p.stun_ticks--;
            // bat_debounce_cd counts the ticks still blocked, so it is read before it ticks down: set to N on tick T,
            // battery interactions are refused on T+1..T+N and allowed again on T+N+1.
            bool bat_ready = (p.bat_debounce_cd == 0);  // also cleared by a drop/throw earlier this tick
            if (p.bat_debounce_cd > 0) p.bat_debounce_cd--;
            if (p.fp_cd > 0) p.fp_cd--;
            if (p.sound_cd > 0) p.sound_cd--;
            if (p.carry_pulse_cd > 0) p.carry_pulse_cd--;

            // Per-coating independent passive refill ONLY for the base slot (0 -> coat_base_max).
            // Bonus bottles picked up from supplies NEVER auto-refill and NEVER reset/stall base CD!
            for (int c = 1; c <= 4; ++c) {
                int rg = rules.coat_enabled ? rules.coat_regen_ticks[c] : 0;
                if (rg > 0 && p.coat_base[c] < rules.coat_base_max) {
                    if (p.coat_regen_cd[c] <= 0) p.coat_regen_cd[c] = rg;
                    else if (--p.coat_regen_cd[c] == 0) {
                        p.coat_base[c]++;
                        if (p.coat_base[c] < rules.coat_base_max) p.coat_regen_cd[c] = rg;
                    }
                } else {
                    p.coat_regen_cd[c] = 0;
                }
                p.coat_ammo[c] = p.coat_base[c] + p.coat_bonus[c];
            }

            // Molotov refill on its own cooldown: the count starts on the throw (or, after a handoff, on the next
            // tick) and one bottle comes back when it reaches 0. Like the other cooldowns it stands still while dead.
            if (rules.molotov_regen_ticks > 0 && p.molotov_ammo < rules.molotov_max_count) {
                if (p.molotov_regen_cd <= 0) p.molotov_regen_cd = rules.molotov_regen_ticks;
                else if (--p.molotov_regen_cd == 0) {
                    p.molotov_ammo++;
                    if (p.molotov_ammo < rules.molotov_max_count) p.molotov_regen_cd = rules.molotov_regen_ticks;
                }
            } else {
                p.molotov_regen_cd = 0;
            }

            if (p.medkit_cd > 0) {
                if (p.stun_ticks > 0) p.medkit_cd = 0;
                else if (--p.medkit_cd == 0 && p.has_medkit) {
                    p.has_medkit = false;
                    p.hp = std::min(rules.max_hp, quantize(p.hp + rules.max_hp * rules.medkit_heal_frac));
                }
            }

            // Aim update (locked during final redline phase of Dragon Piercer)
            bool dp_locked = (p.dp_windup_left > 0 && p.dp_windup_left <= rules.dp_redline);
            if (!dp_locked && (std::fabs(a.aim_x) > 1e-6 || std::fabs(a.aim_y) > 1e-6)) {
                Vec2 am = norm_vec(a.aim_x, a.aim_y);
                p.aim_x = am.x; p.aim_y = am.y;
                if (p.dp_windup_left > 0) { p.dp_aim_x = am.x; p.dp_aim_y = am.y; }
            }

            // Stunned / staggered
            if (p.stun_ticks > 0) {
                p.bow_charge = 0;
                p.dash_ticks_left = 0;
                p.dp_windup_left = 0;
                p.melee_windup_left = 0;
                p.pull_target_cart = -1;
                p.pull_target_charger = -1;
                p.pull_ticks = 0;
                regen_stamina(p, dt, regen_paused);
                continue;
            }

            // Active Dragon Piercer windup (stationary, 2-stage warning)
            if (p.dp_windup_left > 0) {
                if (p.dp_windup_left == rules.dp_redline) {
                    // Direction locks here and redline turns on!
                    p.dp_aim_x = p.aim_x; p.dp_aim_y = p.aim_y;
                }
                turns[i].fire_dragon = (--p.dp_windup_left == 0);
                continue;
            }

            // Melee windup: the player can walk (slowed) and turn, and may dash to cancel the stab (see the dash
            // below); nothing else. It ticks down after movement; the strike lands on the tick it reaches 0
            // (resolved in 2b after everyone has moved).
            bool meleeing = p.melee_windup_left > 0;

            // pick_battery out of range (only possible outside a seat host) counts as -1.
            const int want_bat = (a.pick_battery >= 0 && a.pick_battery < kBatteryCount) ? a.pick_battery : -1;
            // Letting go of pick_battery aborts a steal channel at once, so the seat can dash or shoot this tick.
            if (want_bat < 0 && p.pull_ticks > 0) {
                p.pull_ticks = 0;
                p.pull_target_cart = -1;
                p.pull_target_charger = -1;
            }
            const bool want_pull_now =
                want_bat >= 0 && p.carrying_battery < 0 && bat_ready && !meleeing && can_pull_battery(p, want_bat);

            // Lock active_coating once charging begins (only switch coatings when bow_charge == 0)
            if (p.bow_charge == 0) {
                p.active_coating = rules.coat_enabled ? a.coating : Coating::None;
            }

            // Active slide-step dash movement
            if (p.dash_ticks_left > 0) {
                bat_ready = false;  // includes the final movement tick that takes dash_ticks_left to zero
                move_with_slide(p.x, p.y, p.dash_vx, p.dash_vy, rules.player_radius);
                afterimages.push_back(Afterimage{p.team, p.x, p.y, 10});
                p.stamina_regen_delay = rules.stamina_regen_delay_ticks;
                p.dash_ticks_left--;
            } else {
                // Start slide-step dash? (Disabled while carrying battery or actively stealing enemy cart battery)
                if (a.dash && p.dash_cd == 0 && p.carrying_battery < 0 && !want_pull_now && !p.exhausted &&
                    p.stamina >= rules.dash_cost) {
                    // A dash during a stab windup cancels the stab (no strike; melee_cd keeps running, no refund).
                    // From here on this tick the player is an ordinary dashing player.
                    if (meleeing) {
                        p.melee_windup_left = 0;
                        meleeing = false;
                        metrics.melee_cancels++;
                    }
                    Vec2 ddir = (std::fabs(a.move_x) > 1e-6 || std::fabs(a.move_y) > 1e-6)
                                    ? norm_vec(a.move_x, a.move_y)
                                    : Vec2{p.aim_x, p.aim_y};
                    p.stamina = std::max(0.0, quantize(p.stamina - rules.dash_cost));
                    p.stamina_regen_delay = rules.stamina_regen_delay_ticks;
                    // A dash that empties stamina exhausts the player and silently cancels any charge, exactly like
                    // running dry while drawing: nothing is released later this tick, no stagger.
                    const bool dash_exhausts = p.stamina <= 0.01;
                    if (dash_exhausts) { p.exhausted = true; metrics.exhaustions++; p.bow_charge = 0; }
                    p.dash_ticks_left = rules.dash_ticks;
                    bat_ready = false;
                    p.dash_cd = rules.dash_cd + rules.dash_ticks;
                    p.dash_vx = quantize(ddir.x * (rules.dash_dist / rules.dash_ticks));
                    p.dash_vy = quantize(ddir.y * (rules.dash_dist / rules.dash_ticks));
                    p.dashes++;
                    add_sound(p.team, p.x, p.y, rules.dash_sound, "dash");
                    // Allow same-tick draw start + dash (bow_charge==0 && a.charge && fire_cd==0) to immediately upgrade Lv1->Lv2!
                    if (!dash_exhausts && p.bow_charge == 0 && a.charge && p.fire_cd == 0) {
                        p.bow_charge = 1;
                    }
                    // MH Charge Step: dashing while charging upgrades +1 charge level.
                    // Power coating only has Lv1, so dashing restarts its overcharge count.
                    if (p.bow_charge > 0) {
                        bool using_power = (p.active_coating == Coating::Power && p.coat_ammo[static_cast<int>(Coating::Power)] > 0);
                        if (using_power) p.bow_charge = 1;
                        else if (p.bow_charge < rules.bow_lv2_ticks) p.bow_charge = rules.bow_lv2_ticks;
                        else p.bow_charge = rules.bow_lv3_ticks; // Lv2->Lv3 (Lv3 stays Lv3)
                    }
                    move_with_slide(p.x, p.y, p.dash_vx, p.dash_vy, rules.player_radius);
                    afterimages.push_back(Afterimage{p.team, p.x, p.y, 10});
                    p.dash_ticks_left--;
                } else {
                    // Normal walking
                    double spd = rules.move_speed;
                    if (p.carrying_battery >= 0) spd *= rules.carry_speed_mult;
                    if (want_pull_now || p.pull_ticks > 0) spd *= rules.pull_speed_mult;
                    if (p.bow_charge > 0) spd *= rules.bow_charge_speed_mult;
                    if (meleeing) spd *= rules.melee_move_mult;
                    if (std::fabs(a.move_x) > 1e-6 || std::fabs(a.move_y) > 1e-6) {
                        Vec2 mv = norm_vec(a.move_x, a.move_y);
                        double ox = p.x, oy = p.y;
                        move_with_slide(p.x, p.y, mv.x * spd * dt, mv.y * spd * dt, rules.player_radius);
                        if (dist2(ox, oy, p.x, p.y) > 1e-6) {
                            if (p.fp_cd == 0) {
                                footprints.push_back(Footprint{p.team, p.x, p.y, p.carrying_battery >= 0, rules.fp_ttl});
                                p.fp_cd = rules.fp_interval;
                            }
                            if (p.sound_cd == 0) {
                                add_sound(p.team, p.x, p.y, rules.move_sound_r, "move");
                                p.sound_cd = rules.move_sound_interval;
                            }
                        }
                    }
                }
            }

            if (meleeing && --p.melee_windup_left == 0) melee_strikes.push_back(i);

            if (p.carrying_battery >= 0 && p.carry_pulse_cd == 0) {
                add_sound(p.team, p.x, p.y, rules.carry_sound_r, "battery");
                p.carry_pulse_cd = rules.carry_pulse_interval;
            }

            if (bat_ready && p.carrying_battery >= 0 && (a.throw_battery || a.drop_battery)) {
                drop_player_battery(i, a.throw_battery);
                p.bat_debounce_cd = rules.bat_debounce_ticks;
                bat_ready = false;
            }
            const bool bat_free = bat_ready && !meleeing;
            pick_req[i] = (bat_free && p.carrying_battery < 0) ? want_bat : -1;
            put_req[i] = bat_free && p.carrying_battery >= 0 && a.put_battery;
            swap_req[i] = bat_free && p.carrying_battery >= 0 && a.swap_battery;
            turns[i] = {true, regen_paused, meleeing, false};
        }

        resolve_ground_pickups(pick_req);
        for (int i = 0; i < 12; ++i) {
            auto& p = players[i];
            const auto& a = actions[i];
            const auto& turn = turns[i];
            if (turn.fire_dragon) {
                metrics.dp_fired++;
                spawn_arrow(i, Coating::None, true, 3, p.x, p.y, p.dp_aim_x, p.dp_aim_y, rules.dp_speed, rules.dp_sweet_dmg, rules.dp_max_range);
                add_sound(p.team, p.x, p.y, rules.dp_windup_sound, "dragon_fire");
            }
            if (!turn.active) continue;
            const bool regen_paused = turn.regen_paused;
            const bool meleeing = turn.meleeing;

            // Share medkit, molotov, or coating with nearby teammate
            if (rules.medkit_enabled && a.give_medkit_to >= 0 && a.give_medkit_to < 12 && a.give_medkit_to != i && p.has_medkit && p.medkit_cd == 0) {
                auto& mate = players[a.give_medkit_to];
                if (mate.alive && mate.team == p.team && !mate.has_medkit && dist(p.x, p.y, mate.x, mate.y) <= rules.swap_range) {
                    p.has_medkit = false;
                    mate.has_medkit = true;
                }
            }
            if (rules.molotov_handoff && a.give_molotov_to >= 0 && a.give_molotov_to < 12 && a.give_molotov_to != i && p.molotov_ammo > 0) {
                auto& mate = players[a.give_molotov_to];
                if (mate.alive && mate.team == p.team && mate.molotov_ammo < rules.molotov_max_count &&
                    dist(p.x, p.y, mate.x, mate.y) <= rules.swap_range) {
                    p.molotov_ammo--;
                    if (rules.molotov_regen_ticks > 0 && p.molotov_regen_cd == 0) p.molotov_regen_cd = rules.molotov_regen_ticks;
                    mate.molotov_ammo++;
                }
            }
            if (rules.grenade_enabled && a.give_grenade_to >= 0 && a.give_grenade_to < 12 && a.give_grenade_to != i && p.grenade_ammo > 0) {
                auto& mate = players[a.give_grenade_to];
                if (mate.alive && mate.team == p.team && mate.grenade_ammo < rules.grenade_max_count &&
                    dist(p.x, p.y, mate.x, mate.y) <= rules.swap_range) {
                    p.grenade_ammo--;
                    mate.grenade_ammo++;
                }
            }
            // Share bonus coating only (never base auto-regen slot, preventing spawn-point CD farming)
            if (rules.coat_enabled && a.give_coating_to >= 0 && a.give_coating_to < 12 && a.give_coating_to != i && a.give_coating_kind != Coating::None) {
                int ck = static_cast<int>(a.give_coating_kind);
                auto& mate = players[a.give_coating_to];
                if (mate.alive && mate.team == p.team && p.coat_bonus[ck] > 0 && mate.coat_bonus[ck] < rules.coat_bonus_max &&
                    dist(p.x, p.y, mate.x, mate.y) <= rules.swap_range) {
                    p.coat_bonus[ck]--;
                    p.coat_ammo[ck] = p.coat_base[ck] + p.coat_bonus[ck];
                    mate.coat_bonus[ck]++;
                    mate.coat_ammo[ck] = mate.coat_base[ck] + mate.coat_bonus[ck];
                }
            }

            // Medkit
            if (rules.medkit_enabled && a.use_medkit && p.has_medkit && p.medkit_cd == 0 && p.hp < rules.max_hp - 0.5) {
                p.medkit_cd = rules.medkit_use_ticks;
            }

            // Cart and charger battery actions, in seat order (a ground pick was settled above).
            bool did_pull = false;
            if (p.carrying_battery >= 0 && (put_req[i] || swap_req[i])) {
                int bid = p.carrying_battery;
                auto& b = batteries[bid];
                auto& my_cart = carts[p.team];
                const bool at_cart = dist(p.x, p.y, my_cart.x, my_cart.y) <= rules.cart_interact_r;
                if (at_cart && ((put_req[i] && my_cart.battery_id < 0) || (swap_req[i] && my_cart.battery_id >= 0))) {
                    // put: onto the empty own cart. swap: in exchange for the battery on it, which comes into the
                    // hands whatever either charge is. Every battery put on restarts the cart's start delay.
                    if (my_cart.battery_id < 0) {
                        p.carrying_battery = -1;
                    } else {
                        int old_bid = my_cart.battery_id;
                        p.carrying_battery = old_bid;
                        batteries[old_bid].loc = BatLoc::Carried; batteries[old_bid].owner_id = i;
                    }
                    my_cart.battery_id = bid;
                    my_cart.start_delay = rules.cart_start_delay;
                    b.loc = BatLoc::OnCart; b.owner_id = p.team; b.x = my_cart.x; b.y = my_cart.y;
                    p.bat_debounce_cd = rules.bat_debounce_ticks;
                    // Another battery is on this cart now: a steal of it starts again from the first tick, also
                    // for a thief who acted earlier this tick and names the new battery from the next tick on.
                    for (auto& q : players)
                        if (q.pull_target_cart == p.team) { q.pull_target_cart = -1; q.pull_ticks = 0; }
                } else if (put_req[i]) {
                    // put, not onto the cart: onto an empty charger in reach.
                    for (auto& ch : chargers) {
                        if (ch.battery_id < 0 && b.charge < rules.bat_max - 1.0 &&
                            dist(p.x, p.y, ch.x, ch.y) <= rules.station_r) {
                            p.carrying_battery = -1;
                            ch.battery_id = bid; ch.last_team = p.team;
                            // protect_ticks counts the ticks other teams are still blocked. The charger step at the
                            // end of this tick takes one off, so +1 blocks exactly charger_protect_ticks ticks
                            // (T+1..T+N) and shows N between ticks.
                            ch.protect_ticks = rules.charger_protect_ticks + 1;
                            b.loc = BatLoc::OnCharger; b.owner_id = ch.id; b.x = ch.x; b.y = ch.y;
                            p.bat_debounce_cd = rules.bat_debounce_ticks;
                            add_event("charge_start", ch.x, ch.y, p.team, "T" + std::to_string(p.team) + " charging");
                            break;
                        }
                    }
                }
            } else if (p.carrying_battery < 0 && pick_req[i] >= 0) {
                // pick: take the named battery from wherever it sits, if it is in reach.
                const int bid = pick_req[i];
                auto& b = batteries[bid];
                if (b.loc == BatLoc::OnCart && b.owner_id == p.team) {
                    // Off the own cart, whatever its charge; the cart stops at once.
                    auto& my_cart = carts[p.team];
                    if (my_cart.battery_id == bid && dist(p.x, p.y, my_cart.x, my_cart.y) <= rules.cart_interact_r) {
                        my_cart.battery_id = -1;
                        my_cart.start_delay = 0;
                        b.loc = BatLoc::Carried; b.owner_id = i; p.carrying_battery = bid;
                        p.bat_debounce_cd = rules.bat_debounce_ticks;
                    }
                } else if (b.loc == BatLoc::OnCharger) {
                    // Own team's charging battery: instant take. Another team's: channel like a cart steal
                    // (slowed, no combat/dash, interrupted by a big hit, cancelled out of range), and not
                    // at all while the owner's protection window (protect_ticks) is still running.
                    for (auto& ch : chargers) {
                        if (ch.battery_id != bid) continue;
                        if (dist(p.x, p.y, ch.x, ch.y) > rules.station_r) break;
                        bool foreign = (ch.last_team >= 0 && ch.last_team != p.team);
                        if (!foreign) {
                            ch.battery_id = -1; ch.protect_ticks = 0;
                            b.loc = BatLoc::Carried; b.owner_id = i; p.carrying_battery = bid;
                            p.bat_debounce_cd = rules.bat_debounce_ticks;
                            break;
                        }
                        if (ch.protect_ticks > 0) break;
                        did_pull = true;
                        if (p.pull_target_charger != ch.id) {
                            p.pull_target_charger = ch.id; p.pull_target_cart = -1; p.pull_ticks = 1;
                        } else {
                            p.pull_ticks++;
                        }
                        if (p.pull_ticks >= rules.charger_steal_ticks) {
                            int victim = ch.last_team;
                            ch.battery_id = -1; ch.protect_ticks = 0;
                            b.loc = BatLoc::Carried; b.owner_id = i; p.carrying_battery = bid;
                            p.pull_target_charger = -1; p.pull_ticks = 0;
                            p.bat_debounce_cd = rules.bat_debounce_ticks;
                            p.batteries_stolen++;
                            add_event("battery_steal", ch.x, ch.y, p.team,
                                      "T" + std::to_string(p.team) + " stole T" + std::to_string(victim) + " charging battery");
                        }
                        break;
                    }
                } else if (b.loc == BatLoc::OnCart && b.owner_id >= 0 && b.owner_id < 3) {
                    // Off an enemy cart: a channel.
                    const int ct = b.owner_id;
                    auto& ec = carts[ct];
                    if (ec.battery_id == bid && dist(p.x, p.y, ec.x, ec.y) <= rules.cart_interact_r) {
                        did_pull = true;
                        if (p.pull_target_cart != ct) { p.pull_target_cart = ct; p.pull_target_charger = -1; p.pull_ticks = 1; }
                        else p.pull_ticks++;
                        if (p.pull_ticks >= rules.pull_enemy_ticks) {
                            ec.battery_id = -1;
                            ec.start_delay = 0;
                            b.loc = BatLoc::Carried; b.owner_id = i; p.carrying_battery = bid;
                            p.pull_target_cart = -1; p.pull_ticks = 0;
                            p.bat_debounce_cd = rules.bat_debounce_ticks;
                            p.batteries_stolen++;
                            add_event("battery_steal", ec.x, ec.y, p.team,
                                      "T" + std::to_string(p.team) + " stole T" + std::to_string(ct) + " cart battery!");
                        }
                    }
                }
            }
            if (!did_pull) { p.pull_target_cart = -1; p.pull_target_charger = -1; p.pull_ticks = 0; }

            // Fair rotating 7-item supply pickups:
            //   Coatings add +1 into the extra bonus slot (max 1 extra per kind, never resets base CD, never auto-regens!)
            //   Medkit, Molotov & Grenade refill up to max 1 (never auto-regen!)
            for (auto& sp : supplies) {
                if (!sp.available || dist(p.x, p.y, sp.x, sp.y) > rules.supply_pickup_r) continue;
                bool took = false;
                if (sp.kind == SupplyKind::Medkit) {
                    if (!p.has_medkit) { p.has_medkit = true; took = true; }
                } else if (sp.kind == SupplyKind::Molotov) {
                    if (p.molotov_ammo < rules.molotov_max_count) { p.molotov_ammo++; took = true; }
                } else if (sp.kind == SupplyKind::Grenade) {
                    if (p.grenade_ammo < rules.grenade_max_count) { p.grenade_ammo++; took = true; }
                } else {
                    int ck = static_cast<int>(sp.kind);
                    if (p.coat_bonus[ck] < rules.coat_bonus_max) {
                        p.coat_bonus[ck]++;
                        p.coat_ammo[ck] = p.coat_base[ck] + p.coat_bonus[ck];
                        took = true;
                    }
                }
                if (took) {
                    metrics.supply_pickups++;
                    sp.available = false;
                    sp.respawn_cd = rules.supply_respawn;
                    sp.seq_idx = (sp.seq_idx + 1) % 7;
                    sp.kind = supply_cycle[sp.seq_idx];
                }
            }

            // Helper lambda to clamp a wall-arcing throw landing point out of solid/glass walls
            auto resolve_lob_target = [&](double rx, double ry, double max_r) -> Vec2 {
                double tx = rx, ty = ry;
                if (std::fabs(tx) < 1e-6 && std::fabs(ty) < 1e-6) {
                    tx = p.x + p.aim_x * 6.5;
                    ty = p.y + p.aim_y * 6.5;
                }
                double dx = tx - p.x, dy = ty - p.y;
                double d = std::sqrt(dx * dx + dy * dy);
                if (d > max_r && d > 1e-6) {
                    tx = p.x + dx * (max_r / d);
                    ty = p.y + dy * (max_r / d);
                    d = max_r;
                }
                tx = std::clamp(tx, 1.0, static_cast<double>(map.width) - 1.0);
                ty = std::clamp(ty, 1.0, static_cast<double>(map.height) - 1.0);
                if (map.is_blocked(static_cast<int>(tx), static_cast<int>(ty))) {
                    Vec2 n = norm_vec(tx - p.x, ty - p.y);
                    double back = d;
                    while (back > 0.4) {
                        back -= 0.35;
                        double cx = std::clamp(p.x + n.x * back, 1.0, static_cast<double>(map.width) - 1.0);
                        double cy = std::clamp(p.y + n.y * back, 1.0, static_cast<double>(map.height) - 1.0);
                        if (!map.is_blocked(static_cast<int>(cx), static_cast<int>(cy))) { tx = cx; ty = cy; break; }
                    }
                }
                return {quantize(tx), quantize(ty)};
            };

            // Combat: Bow charge / release / cancel / Dragon Piercer / stab / Wall-Arcing Molotov & Grenade
            // Disabled while carrying battery OR actively pulling an enemy cart battery (did_pull)!
            if (p.carrying_battery >= 0 || did_pull) {
                p.bow_charge = 0;
                regen_stamina(p, dt, regen_paused);
            } else if (meleeing) {
                regen_stamina(p, dt, regen_paused);  // committed to the stab
            } else if (a.throw_molotov && p.molotov_ammo > 0 && p.fire_cd == 0 && p.dash_ticks_left == 0) {
                Vec2 land = resolve_lob_target(a.molotov_tx, a.molotov_ty, rules.molotov_range);
                double d = dist(p.x, p.y, land.x, land.y);
                int f_ticks = std::max(rules.molotov_min_flight_ticks,
                                       static_cast<int>(std::ceil((d / std::max(1.0, rules.molotov_flight_speed)) * rules.tick_rate)));
                p.molotov_ammo--;
                if (rules.molotov_regen_ticks > 0 && p.molotov_regen_cd == 0) p.molotov_regen_cd = rules.molotov_regen_ticks;
                p.bow_charge = 0;
                p.fire_cd = rules.bow_cd;
                molotovs.push_back(MolotovFlight{
                    next_ent_id++, i, p.team, quantize(p.x), quantize(p.y), land.x, land.y, 0, f_ticks
                });
                metrics.molotovs_thrown++;
                add_sound(p.team, p.x, p.y, rules.molotov_throw_sound, "molotov_throw");
            } else if (rules.grenade_enabled && a.throw_grenade && p.grenade_ammo > 0 && p.fire_cd == 0 && p.dash_ticks_left == 0) {
                Vec2 land = resolve_lob_target(a.grenade_tx, a.grenade_ty, rules.grenade_range);
                double d = dist(p.x, p.y, land.x, land.y);
                int f_ticks = std::max(rules.grenade_min_flight_ticks,
                                       static_cast<int>(std::ceil((d / std::max(1.0, rules.grenade_flight_speed)) * rules.tick_rate)));
                p.grenade_ammo--;
                p.bow_charge = 0;
                p.fire_cd = rules.bow_cd;
                grenades.push_back(GrenadeFlight{
                    next_ent_id++, i, p.team, quantize(p.x), quantize(p.y), land.x, land.y, 0, f_ticks, rules.grenade_fuse_ticks
                });
                metrics.grenades_thrown++;
                add_sound(p.team, p.x, p.y, rules.grenade_throw_sound, "grenade_throw");
            } else if (rules.dp_enabled && a.dragon_piercer && p.dp_cd == 0 && p.bow_charge == 0 && p.dash_ticks_left == 0) {
                p.dp_windup_left = rules.dp_windup;
                p.dp_cd = rules.dp_cd;
                p.dp_aim_x = p.aim_x; p.dp_aim_y = p.aim_y;
                add_sound(p.team, p.x, p.y, rules.dp_windup_sound, "dragon_windup");
            } else if (a.melee && p.melee_cd == 0 && p.dash_ticks_left == 0) {
                // Start a stab (not mid-dash). A draw in progress is dropped: no arrow, no stagger.
                if (p.bow_charge > 0) {
                    p.bow_charge = 0;
                    metrics.stab_draw_cancels++;
                }
                p.melee_windup_left = rules.melee_windup;
                p.melee_cd = rules.melee_cd;
                regen_stamina(p, dt, regen_paused);
            } else if (a.cancel_charge && p.bow_charge > 0) {
                // Put the bow away: no arrow, no coating spent, a short stagger. The stamina already drawn is gone.
                p.bow_charge = 0;
                p.stun_ticks = rules.bow_cancel_stun;
                metrics.bow_cancels++;
                if (p.dash_ticks_left == 0) regen_stamina(p, dt, regen_paused);
            } else {
                if (a.charge && p.fire_cd == 0 && !p.exhausted) {
                    p.bow_charge++;
                    p.stamina = std::max(0.0, quantize(p.stamina - rules.charge_stamina_per_sec * dt));
                    p.stamina_regen_delay = rules.stamina_regen_delay_ticks;
                    bool using_power = (p.active_coating == Coating::Power && p.coat_ammo[static_cast<int>(Coating::Power)] > 0);
                    // A full draw can be held as long as stamina lasts: Lv3 stays at its first tick.
                    if (!using_power && p.bow_charge > rules.bow_lv3_ticks) p.bow_charge = rules.bow_lv3_ticks;
                    if (p.stamina <= 0.01) {
                        p.exhausted = true;
                        metrics.exhaustions++;
                        p.bow_charge = 0;
                    } else if (using_power && p.bow_charge >= rules.power_overcharge_ticks) {
                        // Power has one stage only: held too long, the bow is put away (same stagger as a cancel).
                        p.bow_charge = 0;
                        p.stun_ticks = rules.bow_cancel_stun;
                        p.overcharges++;
                        bursts.push_back(BurstFx{p.team, 3, p.x, p.y, 1.1, 12});
                        add_event("overcharge", p.x, p.y, p.team,
                                  "T" + std::to_string(p.team) + "P" + std::to_string(p.slot) + " overcharged!");
                    }
                } else {
                    if (p.bow_charge > 0) {
                        fire_bow_release(p);
                    }
                    if (p.dash_ticks_left == 0) {
                        regen_stamina(p, dt, regen_paused);
                    }
                }
            }
        }

        // 2b. Melee stabs whose windup ended this tick, against positions after every player has moved
        if (!melee_strikes.empty()) resolve_melee_strikes(melee_strikes);

        // 3. Captain drones (autonomous program: continues running even while captain is respawning;
        // may fly freely across walls, but vision turns off if hovering inside a wall tile > drone_wall_hover_max ticks)
        for (int t = 0; t < 3; ++t) {
            auto& dr = drones[t];
            const auto& cap = players[t * 4];
            const auto& ca = actions[t * 4];
            if (!dr.active) {
                dr.wall_hover_ticks = 0;
                dr.sound_cd = 0;
                if (dr.cd > 0) dr.cd--;
                if (dr.cd == 0 && cap.alive && ca.drone_deploy) {
                    dr.active = true; dr.x = cap.x; dr.y = cap.y;
                    dr.hp = rules.drone_hp;
                    dr.wall_hover_ticks = 0;
                }
            } else {
                if (dr.sound_cd > 0) dr.sound_cd--;
                if (std::fabs(ca.drone_mx) > 1e-6 || std::fabs(ca.drone_my) > 1e-6) {
                    Vec2 mv = norm_vec(ca.drone_mx, ca.drone_my);
                    dr.x = quantize(std::clamp(dr.x + mv.x * rules.drone_speed * dt, 1.0, map.width - 1.0));
                    dr.y = quantize(std::clamp(dr.y + mv.y * rules.drone_speed * dt, 1.0, map.height - 1.0));
                }
                if (map.is_blocked(static_cast<int>(dr.x), static_cast<int>(dr.y))) dr.wall_hover_ticks++;
                else dr.wall_hover_ticks = 0;
                // Always heard while out, flying or hovering (inside a wall too): a sound from where it now is, then
                // none for drone_sound_interval ticks.
                if (dr.sound_cd == 0 && rules.drone_sound > 0.0 && rules.drone_sound_interval > 0) {
                    add_sound(t, dr.x, dr.y, rules.drone_sound, "drone");
                    dr.sound_cd = rules.drone_sound_interval;
                }
            }
        }

        // 4. Arrows & Dragon Piercer
        std::vector<Arrow> next_arrows;
        for (auto& ar : arrows) {
            double step_len = std::sqrt(ar.vx * ar.vx + ar.vy * ar.vy);
            // Each tick's move is split into equal sub-steps no longer than arrow_substep_max; every sub-step moves,
            // spends range, and checks bounds/range, drones, walls, then players (see RULES on arrow reach).
            int sub = std::max(1, static_cast<int>(std::ceil(step_len / rules.bow_arrow_substep_max)));
            bool dead = false;
            for (int s = 0; s < sub && !dead; ++s) {
                double prev_x = ar.x, prev_y = ar.y;
                ar.x = quantize(ar.x + ar.vx / sub);
                ar.y = quantize(ar.y + ar.vy / sub);
                ar.dist_left -= step_len / sub;

                if (ar.x < 0.2 || ar.y < 0.2 || ar.x >= map.width - 0.2 || ar.y >= map.height - 0.2 || ar.dist_left <= 0.0) {
                    if (!ar.is_dragon) {
                        if (ar.coating == Coating::Blast) trigger_blast(prev_x, prev_y, ar.owner);
                        else if (ar.coating == Coating::Para) trigger_para(prev_x, prev_y, ar.owner);
                    }
                    dead = true; break;
                }

                // Check enemy drone BEFORE wall block so drones perched over walls / wall edges are hittable!
                for (int t = 0; t < 3; ++t) {
                    if (t == ar.team || !drones[t].active) continue;
                    if (dist2(ar.x, ar.y, drones[t].x, drones[t].y) <= (rules.drone_radius + 0.18) * (rules.drone_radius + 0.18)) {
                        double ddmg = ar.is_dragon ? rules.dp_sweet_dmg : std::max(30.0, ar.damage);
                        drones[t].hp -= ddmg;
                        if (drones[t].hp <= 0.0) {
                            drones[t].active = false;
                            drones[t].cd = rules.drone_cd;
                            drones[t].wall_hover_ticks = 0;
                            metrics.drone_kills++;
                            add_event("drone_down", drones[t].x, drones[t].y, t, "T" + std::to_string(t) + " drone shot down");
                        }
                        if (!ar.is_dragon) { dead = true; break; }
                    }
                }
                if (dead) break;

                // Wall check (Dragon Piercer pierces ALL walls! Blast/Para detonate on walkable front face!)
                if (!ar.is_dragon && map.is_blocked(static_cast<int>(ar.x), static_cast<int>(ar.y))) {
                    if (ar.coating == Coating::Blast) trigger_blast(prev_x, prev_y, ar.owner);
                    else if (ar.coating == Coating::Para) trigger_para(prev_x, prev_y, ar.owner);
                    dead = true; break;
                }

                double hit_r = ar.is_dragon ? (rules.player_radius + rules.dp_width * 0.5) : (rules.player_radius + rules.bow_arrow_hit_radius);
                for (int i = 0; i < 12; ++i) {
                    if (i == ar.owner || !players[i].alive) continue;
                    if (ar.is_dragon && (ar.hit_mask & (1u << i))) continue;
                    bool is_ally = (players[i].team == ar.team);
                    if (is_ally && ar.coating != Coating::Blast && ar.coating != Coating::Para) continue;
                    if (dist2(ar.x, ar.y, players[i].x, players[i].y) <= hit_r * hit_r) {
                        if (ar.is_dragon) {
                            ar.hit_mask |= static_cast<uint16_t>(1u << i);
                            // d = the target's distance from the caster's launch position (the piercer's start),
                            // so "one-shot only at 9-17 cells" holds for the target itself, not the bolt's travel.
                            double target_d = dist(ar.sx, ar.sy, players[i].x, players[i].y);
                            double dmg = rules.dragon_piercer_damage(target_d);
                            apply_damage(i, ar.owner, dmg, false, "dragon_piercer", true);
                        } else if (ar.coating == Coating::Blast) {
                            apply_damage(i, ar.owner, ar.damage, true, "blast");
                            trigger_blast(ar.x, ar.y, ar.owner);
                            dead = true; break;
                        } else if (ar.coating == Coating::Para) {
                            trigger_para(ar.x, ar.y, ar.owner);
                            dead = true; break;
                        } else {
                            apply_damage(i, ar.owner, ar.damage, false, coating_name(ar.coating));
                            dead = true; break;
                        }
                    }
                }
                if (dead) break;
            }
            if (!dead) next_arrows.push_back(ar);
        }
        arrows.swap(next_arrows);

        // 4b. Wall-arcing Molotov flights & burning FirePools (area-denial flush tool, friendly fire ON, blocked by walls)
        std::vector<MolotovFlight> next_molotovs;
        for (auto& mf : molotovs) {
            if (++mf.elapsed >= mf.total_ticks) {
                fire_pools.push_back(FirePool{
                    next_ent_id++, mf.owner, mf.team, mf.tx, mf.ty,
                    rules.molotov_radius, rules.molotov_dur_ticks, rules.molotov_dur_ticks
                });
                add_sound(mf.team, mf.tx, mf.ty, rules.molotov_land_sound, "molotov_land");
                add_event("molotov", mf.tx, mf.ty, mf.team, "T" + std::to_string(mf.team) + " molotov fire!");
            } else {
                next_molotovs.push_back(mf);
            }
        }
        molotovs.swap(next_molotovs);

        std::vector<FirePool> next_pools;
        for (auto& fp : fire_pools) {
            double hit_r = fp.radius + rules.player_radius;
            double dmg_tick = quantize(rules.molotov_dps * dt);
            for (int i = 0; i < 12; ++i) {
                if (!players[i].alive) continue;
                if (dist2(fp.x, fp.y, players[i].x, players[i].y) <= hit_r * hit_r &&
                    has_clear_shot(fp.x, fp.y, players[i].x, players[i].y)) {
                    apply_damage(i, fp.owner, dmg_tick, true, "molotov", false);
                }
            }
            if (--fp.ttl > 0) next_pools.push_back(fp);
        }
        fire_pools.swap(next_pools);

        // 4c. Wall-arcing Grenades (flight over walls -> short landing telegraph fuse -> explosive blast!)
        std::vector<GrenadeFlight> next_grenades;
        for (auto& gr : grenades) {
            if (gr.elapsed < gr.flight_ticks) {
                gr.elapsed++;
                next_grenades.push_back(gr);
            } else if (--gr.fuse_left <= 0) {
                trigger_grenade(gr.tx, gr.ty, gr.owner);
            } else {
                next_grenades.push_back(gr);
            }
        }
        grenades.swap(next_grenades);

        // 5. Supply pads respawn
        for (auto& sp : supplies) {
            if (!sp.available && --sp.respawn_cd <= 0) sp.available = true;
        }

        // 6. Chargers
        for (auto& ch : chargers) {
            if (ch.battery_id < 0) ch.protect_ticks = 0;
            else if (ch.protect_ticks > 0) ch.protect_ticks--;
            if (ch.battery_id >= 0) {
                auto& b = batteries[ch.battery_id];
                double before = b.charge;
                b.charge = std::min(rules.bat_max, quantize(b.charge + rules.bat_charge_per_sec * dt));
                b.x = ch.x; b.y = ch.y;
                if (before < rules.bat_max - 0.01 && b.charge >= rules.bat_max - 0.01) {
                    add_event("charge_full", ch.x, ch.y, ch.last_team, "Battery 100% charged");
                }
            }
        }

        // 7. Sync carried batteries & auto-advance powered carts
        for (auto& b : batteries) {
            if (b.loc == BatLoc::Carried && b.owner_id >= 0) {
                b.x = players[b.owner_id].x;
                b.y = players[b.owner_id].y;
            }
            if (b.id == 3 && !(b.loc == BatLoc::Ground && b.x == map.center_battery.x && b.y == map.center_battery.y)) {
                b.left_center = true;
            }
        }
        for (int t = 0; t < 3; ++t) {
            auto& c = carts[t];
            c.moving = false;
            if (c.battery_id >= 0) {
                auto& b = batteries[c.battery_id];
                // start_delay counts the ticks still to stand: set to N on tick T, the cart stands on T..T+N-1
                // (draining nothing) and rolls again from T+N.
                if (c.start_delay > 0) {
                    c.start_delay--;
                } else if (b.charge > 0.0) {
                    c.moving = true;
                    b.charge = std::max(0.0, quantize(b.charge - rules.drain_per_sec * dt));
                    c.progress = std::min(100.0, quantize(c.progress + rules.progress_per_sec * dt));
                    Vec2 np = map.cart_pos(c.map_slot, c.progress);
                    c.x = np.x; c.y = np.y;
                }
                b.x = c.x; b.y = c.y;
                if (c.progress >= 100.0 && !finished) {
                    finished = true;
                    winner_team = t;
                    add_event("match_end", c.x, c.y, t, "T" + std::to_string(t) + " reached 100%!");
                }
            }
        }

        tick++;
        if (!finished && tick >= rules.max_ticks) {
            finished = true;
            winner_team = rankings()[0];
            add_event("match_end", map.center_battery.x, map.center_battery.y, winner_team, "Time up!");
        }

        if (run_inv) run_invariant_check(inv_tracker.pre, actions);

        if (record_replay && (tick % rules.decision_ticks == 0 || finished)) record_frame();
    }

    // Teams ordered by cart progress, highest first. Teams whose progress is tied (within 1e-6) are listed by team
    // index, but that order means nothing: places() and team_scores() treat them as sharing the higher place.
    std::array<int, 3> rankings() const {
        std::array<int, 3> ord = {0, 1, 2};
        std::sort(ord.begin(), ord.end(), [&](int a, int b) {
            if (std::fabs(carts[a].progress - carts[b].progress) > 1e-6)
                return carts[a].progress > carts[b].progress;
            return a < b;
        });
        return ord;
    }

    // Calls f(i, j) for each group ord[i..j) of rankings() whose progress is tied with the group's first team.
    template <typename F>
    void for_each_tie_group(const std::array<int, 3>& ord, F f) const {
        int i = 0;
        while (i < 3) {
            int j = i + 1;
            while (j < 3 && std::fabs(carts[ord[j]].progress - carts[ord[i]].progress) <= 1e-6) j++;
            f(i, j);
            i = j;
        }
    }

    // Place of each team (indexed by team), 1 = first. Tied teams share the higher place and the next place is
    // skipped (1,1,3 or 1,2,2), matching how team_scores() splits the placement points. Team index never decides.
    std::array<int, 3> places() const {
        auto ord = rankings();
        std::array<int, 3> pl = {1, 1, 1};
        for_each_tie_group(ord, [&](int i, int j) { for (int k = i; k < j; ++k) pl[ord[k]] = i + 1; });
        return pl;
    }

    std::array<double, 3> team_scores() const {
        auto ord = rankings();
        std::array<double, 3> sc = {0.0, 0.0, 0.0};
        for_each_tie_group(ord, [&](int i, int j) {
            double sum = 0.0;
            for (int k = i; k < j; ++k) sum += rules.rank_points[k];
            for (int k = i; k < j; ++k) sc[ord[k]] = sum / static_cast<double>(j - i);
        });
        return sc;
    }

    template<class PointEffect>
    bool visible_effect(int team, const PointEffect& effect) const {
        return effect.team == team || can_team_see(team, effect.x, effect.y);
    }

    bool visible_flight(int team, int owner_team, double sx, double sy, double tx, double ty,
                        int elapsed, int total) const {
        double f = std::clamp(static_cast<double>(elapsed) / std::max(1, total), 0.0, 1.0);
        return team == owner_team || can_team_see(team, sx + (tx - sx) * f, sy + (ty - sy) * f);
    }

    bool visible_effect(int team, const MolotovFlight& m) const {
        return visible_flight(team, m.team, m.sx, m.sy, m.tx, m.ty, m.elapsed, m.total_ticks);
    }

    bool visible_effect(int team, const GrenadeFlight& g) const {
        if (g.elapsed >= g.flight_ticks) return team == g.team || can_team_see(team, g.tx, g.ty);
        return visible_flight(team, g.team, g.sx, g.sy, g.tx, g.ty, g.elapsed, g.flight_ticks);
    }

    bool visible_effect(int team, const SoundRipple& sound) const {
        if (sound.team == team) return true;
        for (int slot = 0; slot < 4; ++slot) {
            const auto& p = players[team * 4 + slot];
            if (p.alive && dist2(p.x, p.y, sound.x, sound.y) <= sound.radius * sound.radius) return true;
        }
        return false;
    }

    bool battery_position_visible_to(int team, const Battery& b) const {
        if (b.loc == BatLoc::Carried) {
            return b.owner_id >= 0 && b.owner_id < 12 &&
                   (players[b.owner_id].team == team || can_team_see_player(team, b.owner_id));
        }
        if (b.loc != BatLoc::Ground) return true;
        // Public only while never picked up or moved (RULES: "未被捡走且仍留在初始中央点"); dropped back on the exact
        // centre spot it is an ordinary ground battery (match-1-t1 seat-note report, reproduced 2026-12-05).
        return (b.id == 3 && !b.left_center && b.x == map.center_battery.x && b.y == map.center_battery.y)
            || can_team_see(team, b.x, b.y);
    }

    // One digit per object. Bits 0..2 identify teams that can observe the object at this frame.
    void write_replay_visibility(std::ostream& out) const {
        auto masks = [&](const auto& items, auto visible) {
            out << '"';
            for (const auto& item : items) {
                unsigned mask = 0;
                for (int t = 0; t < 3; ++t) if (visible(t, item)) mask |= 1u << t;
                out << static_cast<char>('0' + mask);
            }
            out << '"';
        };
        auto effect = [this](int t, const auto& item) { return visible_effect(t, item); };
        out << "{\"p\":";
        masks(players, [this](int t, const Player& p) { return can_team_see_player(t, p.id); });
        out << ",\"line\":";
        masks(players, [this](int t, const Player& p) { return dp_redline_visible_to(t, p.id); });
        out << ",\"b\":";
        masks(batteries, [this](int t, const Battery& b) { return battery_position_visible_to(t, b); });
        out << ",\"d\":";
        masks(drones, [&](int t, const Drone& d) { return d.active && effect(t, d); });
        out << ",\"ar\":";   masks(arrows, effect);
        out << ",\"af\":";   masks(afterimages, effect);
        out << ",\"bf\":";   masks(bursts, effect);
        out << ",\"fp\":";   masks(footprints, effect);
        out << ",\"sr\":";   masks(sounds, effect);
        out << ",\"mf\":";   masks(molotovs, effect);
        out << ",\"fire\":"; masks(fire_pools, effect);
        out << ",\"gr\":";   masks(grenades, effect);
        out << '}';
    }

    // Visible floor cells in row-major order, compressed as [start,end) pairs for each team.
    // Use full-precision positions here; the display coordinates in the replay are rounded.
    void write_visible_cells(std::ostream& out) const {
        out << '[';
        int n = map.width * map.height;
        for (int t = 0; t < 3; ++t) {
            if (t) out << ',';
            out << '[';
            bool first = true;
            int start = -1;
            for (int i = 0; i <= n; ++i) {
                bool seen = i < n && can_team_see(t, i % map.width + 0.5, i / map.width + 0.5);
                if (seen && start < 0) start = i;
                if (!seen && start >= 0) {
                    if (!first) out << ',';
                    out << start << ',' << i;
                    first = false;
                    start = -1;
                }
            }
            out << ']';
        }
        out << ']';
    }

    void record_frame() {
        std::ostringstream o;
        o << "{\"t\":" << tick << ",\"p\":[";
        for (int i = 0; i < 12; ++i) {
            if (i) o << ',';
            const auto& p = players[i];
            int dp_stage = 0;
            if (p.dp_windup_left > 0) dp_stage = (p.dp_windup_left <= rules.dp_redline) ? 2 : 1;
            // [x, y, aimx, aimy, hp, alive, stamina, charge_lv, bow_charge, active_coat, medkit, bat, stun, dp_stage, dp_ax, dp_ay, exhausted,
            //  steal_ticks, steal_target, melee]  steal_target: -1 none, 0..2 enemy cart (team id), 10+c charger c;
            //  melee: 1 while winding up a stab. Field 20 is the actual nocked coating visible to enemies.
            int steal_target = p.pull_target_cart >= 0 ? p.pull_target_cart
                             : (p.pull_target_charger >= 0 ? 10 + p.pull_target_charger : -1);
            o << "[" << json::fmt_num(p.x) << "," << json::fmt_num(p.y) << ","
              << json::fmt_num(p.aim_x) << "," << json::fmt_num(p.aim_y) << ","
              << json::fmt_num(p.hp) << "," << (p.alive ? 1 : 0) << ","
              << json::fmt_num(p.stamina) << "," << p.charge_level(rules) << "," << p.bow_charge << ","
              << static_cast<int>(p.active_coating) << "," << (p.has_medkit ? 1 : 0) << ","
              << p.carrying_battery << "," << (p.stun_ticks > 0 ? 1 : 0) << ","
              << dp_stage << "," << json::fmt_num(p.dp_aim_x) << "," << json::fmt_num(p.dp_aim_y) << ","
              << (p.exhausted ? 1 : 0) << "," << p.pull_ticks << "," << steal_target << ","
              << (p.melee_windup_left > 0 ? 1 : 0) << "," << static_cast<int>(p.nocked_coating()) << "]";
        }
        o << "],\"ch\":[";
        for (size_t i = 0; i < chargers.size(); ++i) {
            if (i) o << ',';
            // [battery_id, owner team (last_team), protect_ticks left]
            o << "[" << chargers[i].battery_id << "," << chargers[i].last_team << "," << chargers[i].protect_ticks << "]";
        }
        o << "],\"c\":[";
        for (int t = 0; t < 3; ++t) {
            if (t) o << ',';
            const auto& c = carts[t];
            o << "[" << json::fmt_num(c.x) << "," << json::fmt_num(c.y) << ","
              << json::fmt_num(c.progress) << "," << c.battery_id << "," << (c.moving ? 1 : 0) << "]";
        }
        o << "],\"b\":[";
        for (int i = 0; i < 4; ++i) {
            if (i) o << ',';
            const auto& b = batteries[i];
            o << "[" << json::fmt_num(b.x) << "," << json::fmt_num(b.y) << ","
              << json::fmt_num(b.charge) << "," << static_cast<int>(b.loc) << "," << b.owner_id << "]";
        }
        o << "],\"d\":[";
        for (int t = 0; t < 3; ++t) {
            if (t) o << ',';
            const auto& dr = drones[t];
            o << "[" << (dr.active ? 1 : 0) << "," << json::fmt_num(dr.x) << "," << json::fmt_num(dr.y) << ","
              << json::fmt_num(dr.hp) << "," << dr.cd << ","
              << (dr.grants_vision(rules) ? 1 : 0) << "]";
        }
        o << "],\"sp\":[";
        for (size_t i = 0; i < supplies.size(); ++i) {
            if (i) o << ',';
            o << "[" << (supplies[i].available ? 1 : 0) << "," << static_cast<int>(supplies[i].kind) << "]";
        }
        o << "],\"ar\":[";
        for (size_t i = 0; i < arrows.size(); ++i) {
            if (i) o << ',';
            const auto& ar = arrows[i];
            o << "[" << ar.team << "," << (ar.is_dragon ? 9 : static_cast<int>(ar.coating)) << ","
              << ar.level << "," << json::fmt_num(ar.x) << "," << json::fmt_num(ar.y) << ","
              << json::fmt_num(ar.vx) << "," << json::fmt_num(ar.vy) << "]";
        }
        o << "],\"af\":[";
        for (size_t i = 0; i < afterimages.size(); ++i) {
            if (i) o << ',';
            o << "[" << afterimages[i].team << "," << json::fmt_num(afterimages[i].x) << ","
              << json::fmt_num(afterimages[i].y) << "," << afterimages[i].ttl << "]";
        }
        o << "],\"bf\":[";
        for (size_t i = 0; i < bursts.size(); ++i) {
            if (i) o << ',';
            o << "[" << bursts[i].team << "," << bursts[i].kind << "," << json::fmt_num(bursts[i].x) << ","
              << json::fmt_num(bursts[i].y) << "," << json::fmt_num(bursts[i].radius) << "," << bursts[i].ttl << "]";
        }
        o << "],\"fp\":[";
        for (size_t i = 0; i < footprints.size(); ++i) {
            if (i) o << ',';
            o << "[" << footprints[i].team << "," << json::fmt_num(footprints[i].x) << ","
              << json::fmt_num(footprints[i].y) << "," << (footprints[i].carrying ? 1 : 0) << "," << footprints[i].ttl << "]";
        }
        o << "],\"sr\":[";
        for (size_t i = 0; i < sounds.size(); ++i) {
            if (i) o << ',';
            o << "[" << sounds[i].team << "," << json::fmt_num(sounds[i].x) << "," << json::fmt_num(sounds[i].y) << ","
              << json::fmt_num(sounds[i].radius) << "," << sounds[i].ttl << "," << json::escape_str(sounds[i].kind) << "]";
        }
        o << "],\"mf\":[";
        for (size_t i = 0; i < molotovs.size(); ++i) {
            if (i) o << ',';
            const auto& m = molotovs[i];
            o << "[" << m.team << "," << json::fmt_num(m.sx) << "," << json::fmt_num(m.sy) << ","
              << json::fmt_num(m.tx) << "," << json::fmt_num(m.ty) << "," << m.elapsed << "," << m.total_ticks << "]";
        }
        o << "],\"fire\":[";
        for (size_t i = 0; i < fire_pools.size(); ++i) {
            if (i) o << ',';
            const auto& f = fire_pools[i];
            o << "[" << f.team << "," << json::fmt_num(f.x) << "," << json::fmt_num(f.y) << ","
              << json::fmt_num(f.radius) << "," << f.ttl << "," << f.max_ttl << "]";
        }
        o << "],\"gr\":[";
        for (size_t i = 0; i < grenades.size(); ++i) {
            if (i) o << ',';
            const auto& g = grenades[i];
            o << "[" << g.team << "," << json::fmt_num(g.sx) << "," << json::fmt_num(g.sy) << ","
              << json::fmt_num(g.tx) << "," << json::fmt_num(g.ty) << ","
              << g.elapsed << "," << g.flight_ticks << "," << g.fuse_left << "]";
        }
        o << "],\"vis\":";
        write_replay_visibility(o);
        o << ",\"vision_cells\":";
        write_visible_cells(o);
        o << "}";
        replay_frames.push_back(o.str());
    }

    std::string export_replay_json(uint64_t seed, const std::vector<BoardSignal>& signals = {}) const {
        auto sc = team_scores();
        auto ord = rankings();
        auto pl = places();
        std::ostringstream o;
        // A separate first line lets the broadcast writer translate the log while streaming large frame arrays.
        o << "{\"signals\":[";
        for (size_t i = 0; i < signals.size(); ++i) {
            if (i) o << ',';
            const auto& s = signals[i];
            o << "{\"t\":" << s.tick << ",\"pid\":" << s.pid << ",\"word\":" << s.word << '}';
        }
        o << "],\n\"version\":" << json::escape_str(rules.version)
          << ",\"seed\":" << seed
          << ",\"tick_rate\":" << rules.tick_rate
          << ",\"decision_ticks\":" << rules.decision_ticks
          << ",\"drone_vision\":" << json::fmt_num(rules.drone_vision)
          << ",\"melee_range\":" << json::fmt_num(rules.melee_range)
          << ",\"melee_cone_cos\":" << json::fmt_num(rules.melee_cone_cos)
          << ",\"ticks\":" << tick
          << ",\"winner\":" << winner_team
          << ",\"seat_map\":[" << seat_map[0] << "," << seat_map[1] << "," << seat_map[2] << "]"
          << ",\"rankings\":[" << ord[0] << "," << ord[1] << "," << ord[2] << "]"
          << ",\"places\":[" << pl[0] << "," << pl[1] << "," << pl[2] << "]"
          << ",\"scores\":[" << json::fmt_num(sc[0]) << "," << json::fmt_num(sc[1]) << "," << json::fmt_num(sc[2]) << "]"
          << ",\"progress\":[" << json::fmt_num(carts[0].progress) << "," << json::fmt_num(carts[1].progress) << "," << json::fmt_num(carts[2].progress) << "]"
          << ",\"teams\":[";
        for (int t = 0; t < 3; ++t) {
            if (t) o << ',';
            o << "{\"name\":" << json::escape_str(loadouts[t].name) << ",\"slot\":" << seat_map[t] << "}";
        }
        o << "],\"map\":{\"id\":" << json::escape_str(map.id)
          << ",\"name\":" << json::escape_str(map.name)
          << ",\"width\":" << map.width << ",\"height\":" << map.height
          << ",\"bases\":[";
        for (int i = 0; i < 3; ++i) {
            if (i) o << ',';
            o << "[" << json::fmt_num(map.bases[i].x) << "," << json::fmt_num(map.bases[i].y) << "]";
        }
        o << "],\"chargers\":[";
        for (size_t i = 0; i < map.chargers.size(); ++i) {
            if (i) o << ',';
            o << "[" << json::fmt_num(map.chargers[i].x) << "," << json::fmt_num(map.chargers[i].y) << "]";
        }
        // The pads actually in play (none when supplies are switched off), so the list always lines up with the
        // per-frame "sp" entries.
        o << "],\"supplies\":[";
        for (size_t i = 0; i < supplies.size(); ++i) {
            if (i) o << ',';
            o << "[" << json::fmt_num(supplies[i].x) << "," << json::fmt_num(supplies[i].y) << "]";
        }
        o << "],\"tracks\":[";
        for (int i = 0; i < 3; ++i) {
            if (i) o << ',';
            o << "[";
            for (size_t j = 0; j < map.tracks[i].size(); ++j) {
                if (j) o << ',';
                o << "[" << json::fmt_num(map.tracks[i][j].x) << "," << json::fmt_num(map.tracks[i][j].y) << "]";
            }
            o << "]";
        }
        o << "],\"rows\":[";
        for (int y = 0; y < map.height; ++y) {
            if (y) o << ',';
            o << json::escape_str(map.rows[y]);
        }
        o << "]},\"stats\":[";
        for (int i = 0; i < 12; ++i) {
            if (i) o << ',';
            const auto& p = players[i];
            o << "{\"id\":" << i << ",\"team\":" << p.team << ",\"slot\":" << p.slot
              << ",\"kills\":" << p.kills << ",\"assists\":" << p.assists
              << ",\"deaths\":" << p.deaths << ",\"suicides\":" << p.suicides
              << ",\"ff_kills\":" << p.ff_kills << ",\"ff_paras\":" << p.ff_paras
              << ",\"dp_kills\":" << p.dp_kills << ",\"overcharges\":" << p.overcharges
              << ",\"dashes\":" << p.dashes << ",\"dmg\":" << json::fmt_num(p.dmg_dealt)
              << ",\"ff_dmg\":" << json::fmt_num(p.ff_dmg) << ",\"steals\":" << p.batteries_stolen << "}";
        }
        o << "],\"events\":[";
        for (size_t i = 0; i < events.size(); ++i) {
            if (i) o << ',';
            const auto& ev = events[i];
            o << "{\"t\":" << ev.tick << ",\"k\":" << json::escape_str(ev.kind)
              << ",\"x\":" << json::fmt_num(ev.x) << ",\"y\":" << json::fmt_num(ev.y)
              << ",\"team\":" << ev.team << ",\"msg\":" << json::escape_str(ev.text) << "}";
        }
        o << "],\"frames\":[";
        for (size_t i = 0; i < replay_frames.size(); ++i) {
            if (i) o << ',';
            o << replay_frames[i];
        }
        o << "]}\n";
        return o.str();
    }
};

// ============================ Fog-of-war team view ============================
// Seat programs never receive the real Engine. Each decision tick the runner builds, once per team, a
// scrubbed copy with make_team_view() and passes that instead; the real simulation is never touched.
// Classification of every Engine member (keep in sync with workspace/RULES.md section 2):
//   public, copied as is: rules, map, tick, finished, winner_team, seat_map, loadouts, supply_cycle,
//     carts, chargers (incl. protect_ticks), supplies (position/available/kind/seq_idx/respawn_cd),
//     batteries on a cart or on a charger, battery #3 while still on its initial centre spot.
//   own team, copied as is: own players, own drone, own arrows / lobs / fire pools / bursts / afterimages /
//     footprints / sounds, own members' recent_hits.
//   public kill feed: kill_feed (no coordinates) and, for EVERY enemy, alive / respawn_cd and the stats the
//     feed already implies (kills, assists, deaths, suicides, ff_kills, dp_kills).
//   enemy players: every record keeps id/team/slot, carrying_battery (team battery counts are public) and the
//     kill-feed fields above. A visible enemy (can_team_see_player) adds only what the eye sees on the model
//     (fog_detail::add_observable). An unseen caster whose Dragon Piercer redline crosses this team's vision
//     adds x/y, aim, dp_aim and the windup stage. Everything else (cooldowns, ammo, exact stamina, timers,
//     other stats) is zeroed.
//   team vision only: enemy drones, moved ground batteries (else loc=Hidden), the position and charge of
//     batteries carried by unseen enemies (loc/owner_id stay), enemy arrows incl. Dragon Piercer,
//     molotov/grenade lobs (current position), fire pools, bursts, afterimages, footprints; enemy sounds only
//     while an alive member is within the sound radius.
//   hidden, zeroed or emptied: rng state, next_ent_id, metrics, events, replay frames, enemy recent_hits.
// Helper queries on the view answer as on the real engine for the view's own team:
// can_team_see_player(team, i) reads fog_visible; can_team_see(team, ...) only uses own players/drone + map.
// Queries about OTHER teams on a view only know what this team sees (they may under-report).
namespace fog_detail {

// What every team knows about any enemy: identity, battery carrying, and the public kill feed fields.
inline Player public_record(const Player& rp) {
    Player h;
    h.id = rp.id; h.team = rp.team; h.slot = rp.slot;
    h.alive = rp.alive; h.respawn_cd = rp.respawn_cd;
    h.hp = 0.0; h.stamina = 0.0; h.x = 0.0; h.y = 0.0;
    h.coat_base = {0, 0, 0, 0, 0};
    h.coat_bonus = {0, 0, 0, 0, 0};
    h.coat_ammo = {0, 0, 0, 0, 0};
    h.coat_max = rp.coat_max;  // rule constant, same for everyone
    h.has_medkit = false; h.molotov_ammo = 0; h.grenade_ammo = 0;
    h.carrying_battery = rp.carrying_battery;
    h.kills = rp.kills; h.assists = rp.assists; h.deaths = rp.deaths;
    h.suicides = rp.suicides; h.ff_kills = rp.ff_kills; h.dp_kills = rp.dp_kills;
    return h;
}

// Dragon Piercer windup is shown as a stage, not a countdown: dp_redline + 1 while still in the silent
// windup, 1 once the redline is up (i.e. "may fire any tick now"), 0 when not winding up.
inline int dp_stage_ticks(const Player& rp, const Rules& r) {
    if (rp.dp_windup_left <= 0) return 0;
    return rp.dp_windup_left <= r.dp_redline ? 1 : r.dp_redline + 1;
}

inline void add_dp_telegraph(Player& h, const Player& rp, const Rules& r) {
    h.x = rp.x; h.y = rp.y;
    h.aim_x = rp.aim_x; h.aim_y = rp.aim_y;
    h.dp_windup_left = dp_stage_ticks(rp, r);
    h.dp_aim_x = rp.dp_aim_x; h.dp_aim_y = rp.dp_aim_y;
}

// A visible enemy: only what a spectator sees on the model. Timed states are reduced to "in progress"
// (value 1) and the bow charge to the first tick of its visible level, so charge_level() stays exact.
inline void add_observable(Player& h, const Player& rp, const Rules& r) {
    h.x = rp.x; h.y = rp.y;
    h.aim_x = rp.aim_x; h.aim_y = rp.aim_y;
    h.hp = rp.hp;
    h.exhausted = rp.exhausted;
    int lv = rp.charge_level(r);
    h.bow_charge = lv <= 0 ? 0 : (lv == 1 ? 1 : (lv == 2 ? r.bow_lv2_ticks : r.bow_lv3_ticks));
    h.active_coating = rp.nocked_coating();
    if (rp.dash_ticks_left > 0) { h.dash_ticks_left = 1; h.dash_vx = rp.dash_vx; h.dash_vy = rp.dash_vy; }
    if (rp.dp_windup_left > 0) add_dp_telegraph(h, rp, r);
    h.melee_windup_left = rp.melee_windup_left > 0 ? 1 : 0;  // the stab windup is visible; melee_cd is not
    h.stun_ticks = rp.stun_ticks > 0 ? 1 : 0;
    h.pull_target_cart = rp.pull_target_cart;
    h.pull_target_charger = rp.pull_target_charger;
    h.pull_ticks = rp.pull_ticks > 0 ? 1 : 0;
}

}  // namespace fog_detail

inline void make_team_view(const Engine& real, int team, Engine& v) {
    if (&real == &v || team < 0 || team > 2) return;
    v.rules = real.rules;
    v.map = real.map;
    v.rng.state = 0;
    v.tick = real.tick;
    v.finished = real.finished;
    v.winner_team = real.winner_team;
    v.seat_map = real.seat_map;
    v.loadouts = real.loadouts;
    v.supply_cycle = real.supply_cycle;
    v.match_random = real.match_random;
    v.spawn_jit_f = real.spawn_jit_f;
    v.spawn_jit_r = real.spawn_jit_r;
    v.next_ent_id = 0;
    v.record_replay = false;
    v.replay_frames.clear();
    v.events.clear();
    v.metrics = MatchMetrics{};
    v.invariant_violations.clear();
    v.inv_tracker.reset();

    uint32_t vis = 0;
    for (int i = 0; i < 12; ++i) {
        if (real.can_team_see_player(team, i)) vis |= (1u << i);
    }
    v.fog_team = team;
    v.fog_visible = vis;

    for (int i = 0; i < 12; ++i) {
        const Player& rp = real.players[i];
        if (rp.team == team) { v.players[i] = rp; continue; }
        Player h = fog_detail::public_record(rp);
        if ((vis >> i) & 1u) fog_detail::add_observable(h, rp, real.rules);
        else if (real.dp_redline_visible_to(team, i)) fog_detail::add_dp_telegraph(h, rp, real.rules);
        v.players[i] = h;
    }
    v.kill_feed = real.kill_feed;

    for (int t = 0; t < 3; ++t) {
        const Drone& rd = real.drones[t];
        if (t == team || (rd.active && real.can_team_see(team, rd.x, rd.y))) { v.drones[t] = rd; continue; }
        Drone h;
        h.team = rd.team; h.active = false; h.x = 0.0; h.y = 0.0; h.hp = 0.0; h.cd = 0; h.wall_hover_ticks = 0;
        v.drones[t] = h;
    }

    v.carts = real.carts;
    v.chargers = real.chargers;
    v.supplies = real.supplies;

    for (size_t k = 0; k < real.batteries.size(); ++k) {
        const Battery& b = real.batteries[k];
        Battery out = b;
        if (!real.battery_position_visible_to(team, b)) {
            if (b.loc == BatLoc::Ground) { out.loc = BatLoc::Hidden; out.owner_id = -1; }
            out.x = 0.0; out.y = 0.0; out.charge = 0.0;
        }
        v.batteries[k] = out;
    }

    uint32_t hit_keep = vis;
    for (int s = 0; s < 4; ++s) hit_keep |= (1u << (team * 4 + s));
    v.arrows.clear();
    for (const auto& ar : real.arrows) {
        if (ar.team == team) { v.arrows.push_back(ar); continue; }
        if (!real.visible_effect(team, ar)) continue;
        Arrow a = ar;
        a.hit_mask = static_cast<uint16_t>(a.hit_mask & hit_keep);
        v.arrows.push_back(a);
    }
    v.molotovs.clear();
    for (const auto& m : real.molotovs) {
        if (real.visible_effect(team, m)) v.molotovs.push_back(m);
    }
    v.fire_pools.clear();
    for (const auto& fp : real.fire_pools) {
        if (real.visible_effect(team, fp)) v.fire_pools.push_back(fp);
    }
    v.grenades.clear();
    for (const auto& g : real.grenades) {
        if (real.visible_effect(team, g)) v.grenades.push_back(g);
    }
    v.afterimages.clear();
    for (const auto& af : real.afterimages) {
        if (real.visible_effect(team, af)) v.afterimages.push_back(af);
    }
    v.bursts.clear();
    for (const auto& bf : real.bursts) {
        if (real.visible_effect(team, bf)) v.bursts.push_back(bf);
    }
    v.footprints.clear();
    for (const auto& fp : real.footprints) {
        if (real.visible_effect(team, fp)) v.footprints.push_back(fp);
    }
    v.sounds.clear();
    for (const auto& sr : real.sounds) {
        if (real.visible_effect(team, sr)) v.sounds.push_back(sr);
    }
    for (int i = 0; i < 12; ++i) {
        if (real.players[i].team == team) v.recent_hits[i] = real.recent_hits[i];
        else v.recent_hits[i].clear();
    }
}

}  // namespace escort
