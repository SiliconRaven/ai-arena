#pragma once
// 4-tier sparring AI ladder + Starter baseline for AI Escort v0.2 (MH Slide-Bow 4v4v4).
//
// Tiers (strictly fog-compliant, same rules & stats):
//   - tier1_weak   (Tier 1): Naive logistics, no arrow dodging, no slide-step, clumsy aim/FF/DP.
//   - starter      (Base)  : Clean contestant template; uses all arrows + simple dodge, NO slide-step.
//   - tier2_mid    (Tier 2): Dedicated roles, steals chargers/carts, dodges arrows (+ non-charge dash).
//   - tier3_strong (Tier 3): Unlocks MH slide-step charge combos (Lv1->Lv2->Lv3), fog sound/footprint hunting.
//   - tier4_master (Tier 4): Lead aiming, dodge-dash counter-snipes, through-wall intel DP, anti-leader
//                            double-team steals, low-HP battery relay, coating/medkit sharing.

#include "starter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numeric>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace escort {

enum class PolicyStyle {
    Starter,
    Tier1Weak,
    Tier2Mid,
    Tier3Strong,
    Tier4Master,
};

inline PolicyStyle parse_style(const std::string& s) {
    if (s == "starter") return PolicyStyle::Starter;
    if (s == "tier1" || s == "tier1_weak" || s == "weak" || s == "chaos") return PolicyStyle::Tier1Weak;
    if (s == "tier2" || s == "tier2_mid" || s == "mid" || s == "escort") return PolicyStyle::Tier2Mid;
    if (s == "tier3" || s == "tier3_strong" || s == "strong" || s == "balanced" || s == "thief") return PolicyStyle::Tier3Strong;
    if (s == "tier4" || s == "tier4_master" || s == "master") return PolicyStyle::Tier4Master;
    return PolicyStyle::Tier2Mid;
}

inline TeamLoadout default_loadout(const std::string& style_name) {
    TeamLoadout l;
    l.name = style_name;
    return l;
}

// Path distance from every charger to every cell, built once per map (chargers are public map data).
// Uses 32-direction grid moves (a radius-0.38 body must fit the swept cells) so that the measured
// length does not depend on heading; on the 3-fold maps every seat then sees the same numbers.
struct ChargerFields {
    struct Move {
        int dx = 0, dy = 0;
        float cost = 0.0f;
        std::vector<std::pair<int, int>> cells;
    };

    const MapData* map_ptr = nullptr;
    std::string map_id;
    int w = 0, h = 0;
    std::vector<std::vector<float>> field;

    static const std::vector<Move>& moves() {
        static const std::vector<Move> mv = [] {
            std::vector<Move> out;
            for (int dx = -3; dx <= 3; ++dx) {
                for (int dy = -3; dy <= 3; ++dy) {
                    if ((dx == 0 && dy == 0) || std::gcd(std::abs(dx), std::abs(dy)) != 1) continue;
                    Move m;
                    m.dx = dx; m.dy = dy;
                    m.cost = static_cast<float>(std::sqrt(static_cast<double>(dx * dx + dy * dy)));
                    int n = 40 * std::max(std::abs(dx), std::abs(dy));
                    for (int i = 0; i <= n; ++i) {
                        double px = 0.5 + dx * static_cast<double>(i) / n;
                        double py = 0.5 + dy * static_cast<double>(i) / n;
                        for (double ox : {-0.38, 0.38}) {
                            for (double oy : {-0.38, 0.38}) {
                                std::pair<int, int> c{static_cast<int>(std::floor(px + ox)), static_cast<int>(std::floor(py + oy))};
                                if (c != std::pair<int, int>{0, 0} &&
                                    std::find(m.cells.begin(), m.cells.end(), c) == m.cells.end()) {
                                    m.cells.push_back(c);
                                }
                            }
                        }
                    }
                    out.push_back(m);
                }
            }
            return out;
        }();
        return mv;
    }

    void ensure(const Engine& eng) {
        if (map_ptr == &eng.map && map_id == eng.map.id && field.size() == eng.chargers.size()) return;
        map_ptr = &eng.map;
        map_id = eng.map.id;
        w = eng.map.width;
        h = eng.map.height;
        field.assign(eng.chargers.size(), {});
        for (size_t i = 0; i < eng.chargers.size(); ++i) build(eng.map, eng.chargers[i].x, eng.chargers[i].y, field[i]);
    }

    void build(const MapData& m, double sx, double sy, std::vector<float>& d) const {
        const float INF = 1e9f;
        d.assign(static_cast<size_t>(w * h), INF);
        using QN = std::pair<float, int>;
        std::priority_queue<QN, std::vector<QN>, std::greater<QN>> pq;
        int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy);
        for (int yy = y0 - 1; yy <= y0 + 1; ++yy) {
            for (int xx = x0 - 1; xx <= x0 + 1; ++xx) {
                if (m.is_blocked(xx, yy)) continue;
                if (xx != x0 && yy != y0 && (m.is_blocked(xx, y0) || m.is_blocked(x0, yy))) continue;
                float v = static_cast<float>(dist(sx, sy, xx + 0.5, yy + 0.5));
                d[yy * w + xx] = v;
                pq.push({v, yy * w + xx});
            }
        }
        const auto& mv = moves();
        while (!pq.empty()) {
            auto [cd, ci] = pq.top();
            pq.pop();
            if (cd > d[ci]) continue;
            int cx = ci % w, cy = ci / w;
            for (const auto& m2 : mv) {
                int nx = cx + m2.dx, ny = cy + m2.dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                float nd = cd + m2.cost;
                if (nd >= d[ny * w + nx]) continue;
                bool ok = true;
                for (const auto& c : m2.cells) {
                    if (m.is_blocked(cx + c.first, cy + c.second)) { ok = false; break; }
                }
                if (!ok) continue;
                d[ny * w + nx] = nd;
                pq.push({nd, ny * w + nx});
            }
        }
    }

    // Distance from the exact point (x, y): best open cell of its 3x3 block plus the short last hop.
    double at(const Engine& eng, int ci, double x, double y) const {
        int ix = std::clamp(static_cast<int>(x), 1, w - 2);
        int iy = std::clamp(static_cast<int>(y), 1, h - 2);
        double best = 1e9;
        for (int yy = iy - 1; yy <= iy + 1; ++yy) {
            for (int xx = ix - 1; xx <= ix + 1; ++xx) {
                float v = field[ci][yy * w + xx];
                if (v >= 1e8f) continue;
                if (xx != ix && yy != iy && (eng.map.is_blocked(xx, iy) || eng.map.is_blocked(ix, yy))) continue;
                best = std::min(best, static_cast<double>(v) + dist(x, y, xx + 0.5, yy + 0.5));
            }
        }
        double e = dist(x, y, eng.chargers[ci].x, eng.chargers[ci].y);
        return best < 1e8 ? std::max(e, best) : e + 60.0;
    }
};

// Per-team fog-legal memory (only updated from enemies visible to this team).
struct EnemyTrack {
    bool valid = false;
    double x = 0.0, y = 0.0;
    double vx = 0.0, vy = 0.0;
    int last_tick = -999;
    bool carrying = false;
};

struct TeamMemory {
    std::array<EnemyTrack, 12> enemies;
    mutable ChargerFields chargers;   // lazily built path-distance fields, see charger_path()

    void update(const Engine& eng, int team) {
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (e.team == team) continue;
            if (!e.alive) {
                enemies[i].valid = false;
                continue;
            }
            if (eng.can_team_see_player(team, i)) {
                auto& tr = enemies[i];
                int dt_ticks = eng.tick - tr.last_tick;
                if (tr.valid && dt_ticks > 0 && dt_ticks <= 12) {
                    double dt = static_cast<double>(dt_ticks) / static_cast<double>(eng.rules.tick_rate);
                    double nvx = (e.x - tr.x) / dt;
                    double nvy = (e.y - tr.y) / dt;
                    // Smooth velocity to avoid dash spikes
                    double spd = std::hypot(nvx, nvy);
                    if (spd > 6.5) { nvx *= 6.5 / spd; nvy *= 6.5 / spd; }
                    tr.vx = 0.65 * nvx + 0.35 * tr.vx;
                    tr.vy = 0.65 * nvy + 0.35 * tr.vy;
                } else {
                    tr.vx = 0.0; tr.vy = 0.0;
                }
                tr.x = e.x; tr.y = e.y;
                tr.last_tick = eng.tick;
                tr.carrying = (e.carrying_battery >= 0);
                tr.valid = true;
            }
        }
    }
};

namespace detail {

inline Vec2 lead_aim(const Engine& eng, double sx, double sy, const Player& target,
                     const EnemyTrack& tr, double proj_speed) {
    double d = dist(sx, sy, target.x, target.y);
    double t = std::clamp(d / std::max(8.0, proj_speed), 0.0, 0.55);
    double px = target.x, py = target.y;
    if (tr.valid && (eng.tick - tr.last_tick) <= 6) {
        double lx = target.x + tr.vx * t;
        double ly = target.y + tr.vy * t;
        if (!eng.map.is_blocked(static_cast<int>(lx), static_cast<int>(ly)) &&
            eng.has_clear_shot(sx, sy, lx, ly)) {
            px = lx; py = ly;
        }
    }
    return norm_vec(px - sx, py - sy);
}

inline int leading_enemy_team(const Engine& eng, int team, bool require_battery) {
    int best = -1;
    double best_prog = -1.0;
    for (int et = 0; et < 3; ++et) {
        if (et == team) continue;
        if (require_battery && eng.carts[et].battery_id < 0) continue;
        if (eng.carts[et].progress > best_prog) {
            best_prog = eng.carts[et].progress;
            best = et;
        }
    }
    return best;
}

// Path distance from (x, y) to charger ci (public map data, cached per map in the team memory).
inline double charger_path(const Engine& eng, const TeamMemory& mem, int ci, double x, double y) {
    mem.chargers.ensure(eng);
    return mem.chargers.at(eng, ci, x, y);
}

// Which side of this team's own spoke (centre -> own base) charger ci lies on: +1 / -1, 0 if on it.
inline int charger_side(const Engine& eng, int team, int ci) {
    const Vec2& b = eng.map.bases[eng.carts[team].map_slot];
    const Vec2& c = eng.map.center_battery;
    const auto& ch = eng.chargers[ci];
    double cr = (b.x - c.x) * (ch.y - c.y) - (b.y - c.y) * (ch.x - c.x);
    double scale = dist(b.x, b.y, c.x, c.y) * dist(ch.x, ch.y, c.x, c.y);
    if (scale < 1e-9 || std::abs(cr) < 0.2 * scale) return 0;
    return cr > 0.0 ? 1 : -1;
}

// Tie-break between near-equal chargers: prefer one side of the own spoke, alternating with `alt`
// (player slot / time window, never the team index). Side-relative rather than index-based, so on
// the 3-fold maps every seat makes the same choice and no team is singled out.
inline double charger_tiebreak(const Engine& eng, int team, int ci, int alt) {
    int pref = (alt & 1) ? 1 : -1;
    return charger_side(eng, team, ci) == pref ? 0.0 : 1.5;
}

inline int nearest_empty_charger(const Engine& eng, const TeamMemory& mem, int team, double x, double y, int alt) {
    int best = -1; double bd = 1e9;
    for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
        if (eng.chargers[i].battery_id >= 0) continue;
        double d = charger_path(eng, mem, i, x, y) + charger_tiebreak(eng, team, i, alt);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

// The charger nearest to this team's base on the given side of its spoke (drone patrol targets).
inline int flank_charger(const Engine& eng, int team, int side) {
    const Vec2& b = eng.map.bases[eng.carts[team].map_slot];
    int best = -1; double bd = 1e9;
    for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
        if (charger_side(eng, team, i) != side) continue;
        double d = dist(b.x, b.y, eng.chargers[i].x, eng.chargers[i].y);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

inline bool ally_near_point(const Engine& eng, int team, int skip_pid, double x, double y, double radius) {
    double r2 = radius * radius;
    for (int s = 0; s < 4; ++s) {
        int mid = team * 4 + s;
        if (mid == skip_pid) continue;
        const auto& m = eng.players[mid];
        if (m.alive && dist2(m.x, m.y, x, y) < r2) return true;
    }
    return false;
}

// Check whether an enemy sound ripple is legally audible to any alive member of `team`.
inline bool team_hears_sound(const Engine& eng, int team, const SoundRipple& sr) {
    double r2 = sr.radius * sr.radius;
    for (int s = 0; s < 4; ++s) {
        const auto& m = eng.players[team * 4 + s];
        if (m.alive && dist2(m.x, m.y, sr.x, sr.y) <= r2) return true;
    }
    return false;
}

// Find highest-value fog clue (sound ripple or visible enemy footprint) for Tier 3 / Tier 4.
inline bool find_fog_clue(const Engine& eng, int team, double px, double py,
                          Vec2& out_pos, bool& out_is_carry) {
    double best_score = 1e9;
    bool found = false;
    out_is_carry = false;

    for (const auto& sr : eng.sounds) {
        if (sr.team == team || sr.ttl <= 2 || sr.kind == "drone") continue;  // a flying drone is not a person
        if (!team_hears_sound(eng, team, sr)) continue;
        double d = dist(px, py, sr.x, sr.y);
        bool carry = (sr.kind == "battery");
        bool dp = (sr.kind == "dragon_windup");
        double score = d - (carry ? 10.0 : (dp ? 6.0 : 0.0));
        if (score < best_score) {
            best_score = score;
            out_pos = {sr.x, sr.y};
            out_is_carry = carry;
            found = true;
        }
    }

    for (const auto& fp : eng.footprints) {
        if (fp.team == team || fp.ttl < 30) continue;
        if (!eng.can_team_see(team, fp.x, fp.y)) continue;
        double d = dist(px, py, fp.x, fp.y);
        double score = d - (fp.carrying ? 7.0 : 0.0) + (90 - fp.ttl) * 0.08;
        if (score < best_score) {
            best_score = score;
            out_pos = {fp.x, fp.y};
            out_is_carry = fp.carrying;
            found = true;
        }
    }
    return found;
}

// ======================== TIER 1: WEAK (1 档·新兵队) ========================
inline Action decide_tier1_weak(const Engine& eng, const NavGrid& nav, const TeamMemory& mem, int pid) {
    Action a;
    const auto& p = eng.players[pid];
    const int team = p.team;
    const auto& my_cart = eng.carts[team];

    // Naive drone: deploys late, just lingers near own cart (a dead captain's drone keeps flying)
    if (p.slot == 0) {
        const auto& dr = eng.drones[team];
        if (!dr.active && dr.cd == 0 && eng.tick >= 160) {
            a.drone_deploy = true;
        } else if (dr.active) {
            Vec2 mv = norm_vec(my_cart.x - dr.x, my_cart.y - dr.y);
            a.drone_mx = mv.x; a.drone_my = mv.y;
        }
    }
    if (!p.alive) return a;

    // Medkit only when critically low
    if (p.has_medkit && p.medkit_cd == 0 && p.hp <= 30.0) a.use_medkit = true;

    // Sense nearest visible enemy
    int best_enemy = -1; double best_d = 1e9;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team) continue;
        if (!eng.can_team_see_player(team, i)) continue;
        double d = dist(p.x, p.y, e.x, e.y);
        if (d < best_d) { best_d = d; best_enemy = i; }
    }

    // Naive objective: only reacts when cart is completely out of power, rarely steals
    Vec2 goal = {my_cart.x, my_cart.y};
    // Battery actions: pick_battery names the battery to take; put_battery / swap_battery act on the carried one.
    // At the own cart, put only works when the cart is empty and swap only when it holds a battery.
    auto put_or_swap_at_cart = [&]() {
        if (my_cart.battery_id < 0) a.put_battery = true;
        else a.swap_battery = true;
    };
    if (p.carrying_battery >= 0) {
        const auto& b = eng.batteries[p.carrying_battery];
        if (b.charge >= 30.0) {
            goal = {my_cart.x, my_cart.y};
            // putting a battery on stops the cart for a moment, so only when it is the better one
            bool better = (my_cart.battery_id < 0) || (eng.batteries[my_cart.battery_id].charge + 5.0 < b.charge);
            if (better && dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) put_or_swap_at_cart();
        } else {
            int ci = nearest_empty_charger(eng, mem, team, p.x, p.y, p.slot);
            if (ci >= 0) {
                goal = {eng.chargers[ci].x, eng.chargers[ci].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.station_r) a.put_battery = true;
            }
        }
    } else {
        bool cart_dead = (my_cart.battery_id < 0 || eng.batteries[my_cart.battery_id].charge <= 1.0);
        int own_ch = -1;
        for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
            if (eng.chargers[i].battery_id >= 0 && eng.chargers[i].last_team == team &&
                eng.batteries[eng.chargers[i].battery_id].charge >= 95.0) {
                own_ch = i; break;
            }
        }
        int near_bat = -1; double nbd = 10.0;
        for (const auto& b : eng.batteries) {
            bool untouched_center = (b.id == 3 && dist2(b.x, b.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.01);
            if (b.loc == BatLoc::Ground && (eng.can_team_see(team, b.x, b.y) || untouched_center)) {
                double d = dist(p.x, p.y, b.x, b.y);
                if (d < nbd) { nbd = d; near_bat = b.id; }
            }
        }
        if (cart_dead && my_cart.battery_id >= 0 && p.slot == 3) {
            goal = {my_cart.x, my_cart.y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) a.pick_battery = my_cart.battery_id;
        } else if (own_ch >= 0 && p.slot == 3) {
            goal = {eng.chargers[own_ch].x, eng.chargers[own_ch].y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.station_r) a.pick_battery = eng.chargers[own_ch].battery_id;
        } else if (near_bat >= 0 && (cart_dead || p.slot == 1)) {
            goal = {eng.batteries[near_bat].x, eng.batteries[near_bat].y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.bat_pickup_r) a.pick_battery = near_bat;
        } else if (p.slot == 1 || p.slot == 2) {
            goal = eng.map.center_battery;
        } else {
            goal = {my_cart.x, my_cart.y};
        }
    }
    // Clumsy bow: NO dodge, NO dash, sloppy DP distance, ignores Blast/Para FF, fires weak Lv1/Lv2 shots
    a.dash = false;
    if (p.carrying_battery < 0 && best_enemy >= 0) {
        const auto& e = eng.players[best_enemy];
        Vec2 to_e = norm_vec(e.x - p.x, e.y - p.y);
        a.aim_x = to_e.x; a.aim_y = to_e.y;
        bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);

        // Blindly fires DP even at bad close distance!
        if (eng.rules.dp_enabled && p.dp_cd == 0 && p.bow_charge == 0 && best_d <= 8.0) {
            a.dragon_piercer = true;
        } else if (clear || p.bow_charge > 0) {
            Coating chosen = Coating::None;
            if (p.coat_ammo[static_cast<int>(Coating::Blast)] > 0 && best_d <= 10.0) chosen = Coating::Blast;
            else if (p.coat_ammo[static_cast<int>(Coating::Para)] > 0 && best_d <= 9.0) chosen = Coating::Para;
            else if (p.coat_ammo[static_cast<int>(Coating::Power)] > 0 && best_d <= 10.0) chosen = Coating::Power;
            else if (p.coat_ammo[static_cast<int>(Coating::Close)] > 0 && best_d <= 6.5) chosen = Coating::Close;
            a.coating = chosen;

            int lv = p.charge_level(eng.rules);
            // Clumsy timing: fires undercharged Lv1/Lv2 when clear, or greedily holds behind walls (burning stamina)
            if (clear && p.bow_charge > 0 && (lv >= 2 || (chosen != Coating::None && lv >= 1) || ((eng.tick + pid) % 24 == 0))) {
                a.charge = false;
            } else if (best_d <= 12.5 && !p.exhausted) {
                a.charge = true;
            }
        }
    }

    if (dist(p.x, p.y, goal.x, goal.y) > 0.8) {
        Vec2 mv = step_clear(eng, nav, p, goal.x, goal.y);
        a.move_x = mv.x; a.move_y = mv.y;
        if (best_enemy < 0) { a.aim_x = mv.x; a.aim_y = mv.y; }
    }
    return a;
}

// Per-match, per-team salt from the public per-match random number (eng.match_random). Identical
// sparring teams would otherwise replay the same races every match, so whichever seat is a fraction
// of a tile ahead (grid rounding of rotated walls) would win them all; the salt varies the races per seed.
inline uint32_t team_salt(const Engine& eng, int team) {
    uint64_t h = 0x9e3779b97f4a7c15ULL * static_cast<uint64_t>(team + 1);
    h = (h ^ static_cast<uint64_t>(eng.match_random)) * 0x100000001b3ULL;
    h ^= h >> 31; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 29;
    return static_cast<uint32_t>(h);
}

// ======================== TIER 2 / TIER 3 / TIER 4 ========================
inline Action decide_tiered(const Engine& eng, const NavGrid& nav, const TeamMemory& mem,
                            int pid, PolicyStyle style) {
    Action a;
    const auto& p = eng.players[pid];
    const int team = p.team;
    const auto& my_cart = eng.carts[team];

    const bool is_t2 = (style == PolicyStyle::Tier2Mid);
    const bool is_t3 = (style == PolicyStyle::Tier3Strong);
    const bool is_t4 = (style == PolicyStyle::Tier4Master);

    // Per-match variation (see team_salt): a 0-8 tick opening hesitation per player and a shifted
    // 6 s time window for the alternating tie-breaks.
    const uint32_t salt = team_salt(eng, team);
    if (eng.tick < static_cast<int>(((salt >> (4 * p.slot)) % 3) * 4)) return a;
    const int tw = (eng.tick + static_cast<int>(salt % 120)) / 120;

    // 1. Captain drone (slot 0). Runs while the captain is dead too: a drone already out keeps flying.
    if (p.slot == 0) {
        const auto& dr = eng.drones[team];
        if (!dr.active && dr.cd == 0 && eng.tick >= 12) {
            a.drone_deploy = true;
        } else if (dr.active) {
            Vec2 dgoal = eng.map.center_battery;
            bool picked = false;
            // Prioritize the nearest enemy-occupied charger (side-relative tie-break)
            double best_cd = 1e9;
            for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
                const auto& ch = eng.chargers[i];
                if (ch.battery_id < 0 || ch.last_team == team) continue;
                double cd = dist(dr.x, dr.y, ch.x, ch.y) + charger_tiebreak(eng, team, i, tw);
                if (cd < best_cd) { best_cd = cd; dgoal = {ch.x, ch.y}; picked = true; }
            }
            // Tier 3/4: track recent enemy carry sound ripple
            if (!picked && (is_t3 || is_t4)) {
                Vec2 clue; bool is_carry = false;
                if (find_fog_clue(eng, team, dr.x, dr.y, clue, is_carry) && is_carry) {
                    dgoal = clue; picked = true;
                }
            }
            if (!picked) {
                int lead_e = leading_enemy_team(eng, team, false);
                int phase = (eng.tick / (is_t4 ? 55 : 70) + team) % 3;
                int flank = (phase == 1) ? flank_charger(eng, team, 1) : flank_charger(eng, team, -1);
                if (phase == 0 && lead_e >= 0) dgoal = {eng.carts[lead_e].x, eng.carts[lead_e].y};
                else if (phase != 0 && flank >= 0) dgoal = {eng.chargers[flank].x, eng.chargers[flank].y};
            }
            Vec2 mv = norm_vec(dgoal.x - dr.x, dgoal.y - dr.y);
            a.drone_mx = mv.x; a.drone_my = mv.y;
        }
    }
    if (!p.alive) return a;

    // 2. Medkit & coating sharing
    if (p.has_medkit && p.medkit_cd == 0) {
        if (p.hp <= (is_t4 ? 62.0 : 55.0)) {
            a.use_medkit = true;
        } else if (p.hp >= 85.0) {
            for (int s = 0; s < 4; ++s) {
                int mid = team * 4 + s;
                if (mid == pid) continue;
                const auto& m = eng.players[mid];
                if (m.alive && !m.has_medkit && m.hp <= 60.0 &&
                    dist(p.x, p.y, m.x, m.y) <= eng.rules.swap_range) {
                    a.give_medkit_to = mid; break;
                }
            }
        }
    }
    // Tier 4 shares spare Power/Close coatings with teammates who ran dry
    if (is_t4 && a.give_medkit_to < 0) {
        for (Coating ck : {Coating::Power, Coating::Close}) {
            int ci = static_cast<int>(ck);
            if (p.coat_ammo[ci] >= 2) {
                for (int s = 0; s < 4; ++s) {
                    int mid = team * 4 + s;
                    if (mid == pid) continue;
                    const auto& m = eng.players[mid];
                    if (m.alive && m.coat_ammo[ci] == 0 && m.coat_max[ci] > 0 &&
                        dist(p.x, p.y, m.x, m.y) <= eng.rules.swap_range) {
                        a.give_coating_to = mid;
                        a.give_coating_kind = ck;
                        break;
                    }
                }
                if (a.give_coating_to >= 0) break;
            }
        }
    }

    // 3. Sense visible enemies & enemy drones (strictly fog-legal)
    int best_enemy = -1; double best_es = 1e9;
    int dp_target = -1; double best_dp_score = 1e9;
    bool enemy_near_my_cart = false;
    int cart_threat_enemy = -1;

    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team) continue;
        if (!eng.can_team_see_player(team, i)) continue;
        double d = dist(p.x, p.y, e.x, e.y);
        if (dist(e.x, e.y, my_cart.x, my_cart.y) <= 8.5) {
            enemy_near_my_cart = true;
            cart_threat_enemy = i;
        }
        if (d >= eng.rules.dp_sweet_min && d <= eng.rules.dp_sweet_max) {
            double dps = d - (e.carrying_battery >= 0 ? 5.0 : 0.0) - (!eng.has_clear_shot(p.x, p.y, e.x, e.y) ? 4.0 : 0.0);
            if (dps < best_dp_score) { best_dp_score = dps; dp_target = i; }
        }
        bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);
        double score = d - (clear ? 3.5 : 0.0) - (e.carrying_battery >= 0 ? 5.5 : 0.0)
                         - (e.hp <= 45.0 ? 2.5 : 0.0)
                         - (dist(e.x, e.y, my_cart.x, my_cart.y) < 6.0 ? 4.0 : 0.0);
        if (score < best_es) { best_es = score; best_enemy = i; }
    }

    int vis_drone = -1;
    for (int et = 0; et < 3; ++et) {
        if (et != team && eng.drones[et].active &&
            eng.can_team_see(team, eng.drones[et].x, eng.drones[et].y) &&
            dist(p.x, p.y, eng.drones[et].x, eng.drones[et].y) <= 12.0) {
            vis_drone = et; break;
        }
    }

    // 4. Objective selection: coordinated 4-bot macro
    Vec2 goal = {my_cart.x, my_cart.y};
    // Battery actions: pick_battery names the battery to take; put_battery / swap_battery act on the carried one.
    // At the own cart, put only works when the cart is empty and swap only when it holds a battery.
    auto put_or_swap_at_cart = [&]() {
        if (my_cart.battery_id < 0) a.put_battery = true;
        else a.swap_battery = true;
    };

    int lead_e_bat = leading_enemy_team(eng, team, true);
    bool enemy_is_ahead = (lead_e_bat >= 0 && eng.carts[lead_e_bat].progress > my_cart.progress + 3.0);
    bool enemy_critical = (lead_e_bat >= 0 && eng.carts[lead_e_bat].progress >= 65.0);

    // Roles: slot 3 = runner/cart-ops, slot 1 = thief/battery-control, slot 2 = hunter/flex, slot 0 = captain/guard
    bool is_runner = (p.slot == 3);
    bool is_thief  = (p.slot == 1) || (is_t4 && p.slot == 2 && enemy_critical && !enemy_near_my_cart);
    bool is_guard  = (p.slot == 0);

    if (p.carrying_battery >= 0) {
        const auto& b = eng.batteries[p.carrying_battery];
        bool my_cart_empty = (my_cart.battery_id < 0);
        double cart_bat_charge = my_cart_empty ? 0.0 : eng.batteries[my_cart.battery_id].charge;
        bool my_cart_needs = my_cart_empty ||
                             (cart_bat_charge <= (is_t4 ? 25.0 : 10.0) && b.charge >= 45.0) ||
                             (cart_bat_charge + 25.0 < b.charge);
        if (b.charge >= (is_t4 ? 50.0 : 45.0) && my_cart_needs) {
            goal = {my_cart.x, my_cart.y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) put_or_swap_at_cart();
        } else if (b.charge < (is_t4 ? 88.0 : 80.0)) {
            int ci = nearest_empty_charger(eng, mem, team, p.x, p.y, p.slot + tw);
            if (ci >= 0) {
                goal = {eng.chargers[ci].x, eng.chargers[ci].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.station_r) a.put_battery = true;
            } else {
                goal = {my_cart.x, my_cart.y};
                if (b.charge > 5.0 && my_cart_needs && dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r)
                    put_or_swap_at_cart();
            }
        } else {
            // Tier 4 pre-stages a fully charged backup battery right beside own cart!
            goal = {my_cart.x, my_cart.y};
            if ((my_cart_empty || cart_bat_charge <= 18.0) &&
                dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) {
                put_or_swap_at_cart();
            }
        }

        // Tier 4 low-HP battery relay: ONLY throw if a healthy teammate is right nearby (<5.5 tiles)
        if (is_t4 && p.hp <= 35.0 && best_enemy >= 0) {
            int best_mate = -1; double best_td = 5.5;
            for (int s = 0; s < 4; ++s) {
                int mid = team * 4 + s;
                if (mid == pid) continue;
                const auto& m = eng.players[mid];
                if (m.alive && m.carrying_battery < 0 && m.hp >= 65.0) {
                    double d = dist(p.x, p.y, m.x, m.y);
                    if (d < best_td && eng.has_clear_shot(p.x, p.y, m.x, m.y)) {
                        best_td = d; best_mate = mid;
                    }
                }
            }
            if (best_mate >= 0) {
                Vec2 to_t = norm_vec(eng.players[best_mate].x - p.x, eng.players[best_mate].y - p.y);
                a.aim_x = to_t.x; a.aim_y = to_t.y;
                a.throw_battery = true;
            }
        }
    } else {
        bool cart_has_power = (my_cart.battery_id >= 0 && eng.batteries[my_cart.battery_id].charge > 1.0);
        bool cart_depleted = (my_cart.battery_id >= 0 && eng.batteries[my_cart.battery_id].charge <= 1.0);
        bool cart_low = (my_cart.battery_id >= 0 && eng.batteries[my_cart.battery_id].charge <= 22.0);

        int team_carriers = 0;
        for (int s = 0; s < 4; ++s) {
            const auto& m = eng.players[team * 4 + s];
            if (m.alive && m.carrying_battery >= 0) team_carriers++;
        }
        int empty_ch = nearest_empty_charger(eng, mem, team, my_cart.x, my_cart.y, tw);

        int best_ground = -1; double best_gd = 1e9;
        for (const auto& b : eng.batteries) {
            bool untouched_center = (b.id == 3 && dist2(b.x, b.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.01);
            if (b.loc == BatLoc::Ground && (eng.can_team_see(team, b.x, b.y) || untouched_center)) {
                double d = dist(p.x, p.y, b.x, b.y);
                if (d < best_gd) { best_gd = d; best_ground = b.id; }
            }
        }

        const int n_ch = static_cast<int>(eng.chargers.size());
        const int ch_alt = p.slot + tw;
        int ready_ch = -1; double best_ch_score = 1e9;
        for (int i = 0; i < n_ch; ++i) {
            if (eng.chargers[i].battery_id >= 0) {
                const auto& b = eng.batteries[eng.chargers[i].battery_id];
                bool enemy_ch = (eng.chargers[i].last_team != team);
                double thresh = enemy_ch ? (is_t4 ? 38.0 : 55.0) : (cart_has_power ? 92.0 : 62.0);
                if (b.charge >= thresh) {
                    double sc = charger_path(eng, mem, i, p.x, p.y) + charger_tiebreak(eng, team, i, ch_alt)
                                - (enemy_ch ? 10.0 : 0.0);
                    if (sc < best_ch_score) { best_ch_score = sc; ready_ch = i; }
                }
            }
        }

        // Tier 4 proactively takes depleted battery out of own cart ONLY if an empty charger exists,
        // or rushes to grab a fresh battery first so cart downtime is minimized!
        double supply_search_r = is_t4 ? 14.0 : (is_t3 ? 13.5 : 10.0);
        int near_supply = -1; double ns_d = supply_search_r;
        for (size_t i = 0; i < eng.supplies.size(); ++i) {
            if (!can_take_supply(eng, p, eng.supplies[i])) continue;
            double d = dist(p.x, p.y, eng.supplies[i].x, eng.supplies[i].y);
            if (d < ns_d) { ns_d = d; near_supply = static_cast<int>(i); }
        }

        Vec2 fog_clue{0.0, 0.0};
        bool clue_carry = false;
        bool has_clue = (is_t3 || is_t4) && find_fog_clue(eng, team, p.x, p.y, fog_clue, clue_carry);

        if (cart_depleted && (is_runner || dist(p.x, p.y, my_cart.x, my_cart.y) < 7.0) &&
            (!is_t4 || empty_ch >= 0)) {
            goal = {my_cart.x, my_cart.y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) a.pick_battery = my_cart.battery_id;
        } else if ((is_guard || (is_t4 && p.slot == 2)) && enemy_near_my_cart && cart_threat_enemy >= 0) {
            goal = {eng.players[cart_threat_enemy].x, eng.players[cart_threat_enemy].y};
        } else if (ready_ch >= 0 && (is_thief || is_runner || !cart_has_power || (is_t4 && team_carriers == 0)) && team_carriers < 2) {
            goal = {eng.chargers[ready_ch].x, eng.chargers[ready_ch].y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.station_r) a.pick_battery = eng.chargers[ready_ch].battery_id;
        } else if (best_ground >= 0 && (is_thief || !cart_has_power || cart_low || best_gd < 12.0) && team_carriers < 2) {
            goal = {eng.batteries[best_ground].x, eng.batteries[best_ground].y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.bat_pickup_r) a.pick_battery = best_ground;
        } else if (is_thief && lead_e_bat >= 0 && (is_t4 || enemy_is_ahead || !cart_has_power)) {
            goal = {eng.carts[lead_e_bat].x, eng.carts[lead_e_bat].y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) a.pick_battery = eng.carts[lead_e_bat].battery_id;
        } else if (is_t4 && !cart_has_power && !is_guard) {
            // Emergency: own cart has no power -> rush nearest occupied charger or leading enemy cart!
            int any_ch = -1; double best_acd = 1e9;
            for (int i = 0; i < n_ch; ++i) {
                if (eng.chargers[i].battery_id >= 0) {
                    double d = charger_path(eng, mem, i, p.x, p.y) + charger_tiebreak(eng, team, i, ch_alt);
                    if (d < best_acd) { best_acd = d; any_ch = i; }
                }
            }
            if (any_ch >= 0) {
                goal = {eng.chargers[any_ch].x, eng.chargers[any_ch].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.station_r) a.pick_battery = eng.chargers[any_ch].battery_id;
            } else if (lead_e_bat >= 0) {
                goal = {eng.carts[lead_e_bat].x, eng.carts[lead_e_bat].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) a.pick_battery = eng.carts[lead_e_bat].battery_id;
            } else {
                goal = eng.map.center_battery;
            }
        } else if (near_supply >= 0 && (!is_runner || ns_d < 6.0)) {
            goal = {eng.supplies[near_supply].x, eng.supplies[near_supply].y};
        } else if (has_clue && (p.slot == 2 || (is_t4 && clue_carry && !is_runner))) {
            goal = fog_clue;
        } else if (is_runner && cart_has_power) {
            // Tier 4 runner patrols toward nearest charger/center when cart is healthy so it is ready to grab next battery
            if (is_t4 && !cart_low) {
                int c0 = -1; double best_pd = 1e9;
                for (int i = 0; i < n_ch; ++i) {
                    double d = charger_path(eng, mem, i, my_cart.x, my_cart.y) + charger_tiebreak(eng, team, i, tw);
                    if (d < best_pd) { best_pd = d; c0 = i; }
                }
                goal = (c0 >= 0) ? Vec2{eng.chargers[c0].x, eng.chargers[c0].y} : Vec2{my_cart.x, my_cart.y};
            } else {
                goal = {my_cart.x, my_cart.y};
            }
        } else if (is_guard) {
            Vec2 to_c = norm_vec(eng.map.center_battery.x - my_cart.x, eng.map.center_battery.y - my_cart.y);
            goal = {my_cart.x + to_c.x * 4.5, my_cart.y + to_c.y * 4.5};
        } else if (best_enemy >= 0 && !is_t2) {
            goal = {eng.players[best_enemy].x, eng.players[best_enemy].y};
        } else {
            goal = eng.map.center_battery;
        }
    }
    // Detect incoming arrow threat early (used for walking dodge in T2, dodge-dash in T3/T4)
    Vec2 dodge = detect_simple_arrow_dodge(eng, pid, is_t4 ? 10.0 : (is_t3 ? 9.0 : 8.0));
    bool under_arrow_fire = (std::hypot(dodge.x, dodge.y) > 0.1);

    // 5. Combat: MH Slide-Bow + Coatings + Dragon Piercer
    if (p.carrying_battery < 0) {
        // 5a. Dragon Piercer (visible sweet-spot enemy OR Tier 4 blind through-wall intel!)
        if (eng.rules.dp_enabled && p.dp_cd == 0 && p.bow_charge == 0) {
            if (dp_target >= 0) {
                const auto& de = eng.players[dp_target];
                bool behind_wall = !eng.has_clear_shot(p.x, p.y, de.x, de.y);
                if (behind_wall || is_t4 || is_t3 || (is_t2 && de.carrying_battery >= 0)) {
                    Vec2 dir = is_t4
                        ? lead_aim(eng, p.x, p.y, de, mem.enemies[dp_target], eng.rules.dp_speed)
                        : norm_vec(de.x - p.x, de.y - p.y);
                    // Dragon Piercer has NO friendly fire (passes safely through allies).
                    a.aim_x = dir.x; a.aim_y = dir.y;
                    a.dragon_piercer = true;
                }
            } else if (is_t4) {
                // Tier 4 blind through-wall DP from fresh memory (<1.2s) or enemy carry sound in 9..17 sweet spot!
                Vec2 blind_pt{0.0, 0.0};
                bool has_blind = false;
                for (int i = 0; i < 12; ++i) {
                    const auto& tr = mem.enemies[i];
                    if (!tr.valid || (eng.tick - tr.last_tick) > 22) continue;
                    double d = dist(p.x, p.y, tr.x, tr.y);
                    if (d >= eng.rules.dp_sweet_min + 0.5 && d <= eng.rules.dp_sweet_max - 0.5) {
                        blind_pt = {tr.x + tr.vx * 0.4, tr.y + tr.vy * 0.4};
                        has_blind = true;
                        break;
                    }
                }
                if (!has_blind) {
                    for (const auto& sr : eng.sounds) {
                        if (sr.team == team || sr.ttl < 10) continue;
                        if (sr.kind != "battery" && sr.kind != "dragon_windup") continue;
                        if (!team_hears_sound(eng, team, sr)) continue;
                        double d = dist(p.x, p.y, sr.x, sr.y);
                        if (d >= eng.rules.dp_sweet_min + 0.5 && d <= eng.rules.dp_sweet_max - 0.5) {
                            blind_pt = {sr.x, sr.y};
                            has_blind = true;
                            break;
                        }
                    }
                }
                if (has_blind && !is_runner && best_enemy < 0) {
                    Vec2 dir = norm_vec(blind_pt.x - p.x, blind_pt.y - p.y);
                    a.aim_x = dir.x; a.aim_y = dir.y;
                    a.dragon_piercer = true;
                }
            }
        }

        // 5a2. Wall-arcing Grenade (burst/knockback) & Molotov (area flush) over cover!
        if (!a.dragon_piercer && (p.molotov_ammo > 0 || p.grenade_ammo > 0) && p.bow_charge == 0 && p.fire_cd == 0) {
            Vec2 tpos{0.0, 0.0};
            bool has_t = false;
            bool prefer_grenade = false;
            if (best_enemy >= 0) {
                const auto& e = eng.players[best_enemy];
                double ed = dist(p.x, p.y, e.x, e.y);
                bool behind_wall = !eng.has_clear_shot(p.x, p.y, e.x, e.y);
                if (ed >= 3.2 && ed <= eng.rules.grenade_range && (behind_wall || e.carrying_battery >= 0 || e.pull_ticks > 0)) {
                    tpos = {e.x, e.y};
                    has_t = true;
                    prefer_grenade = (e.hp <= 75.0 || e.carrying_battery >= 0 || e.pull_ticks > 0);
                }
            } else if ((is_t3 || is_t4) && !is_runner) {
                for (const auto& sr : eng.sounds) {
                    if (sr.team == team || sr.ttl < 10 || sr.kind == "drone") continue;
                    if (!team_hears_sound(eng, team, sr)) continue;
                    double sd = dist(p.x, p.y, sr.x, sr.y);
                    if (sd >= 4.0 && sd <= eng.rules.molotov_range && !eng.has_clear_shot(p.x, p.y, sr.x, sr.y)) {
                        tpos = {sr.x, sr.y};
                        has_t = true;
                        prefer_grenade = (sr.kind == "battery" || sr.kind == "dragon_windup");
                        break;
                    }
                }
            }
            if (has_t) {
                bool ally_near = false;
                for (int s = 0; s < 4; ++s) {
                    int mid = team * 4 + s;
                    if (eng.players[mid].alive && dist(eng.players[mid].x, eng.players[mid].y, tpos.x, tpos.y) < eng.rules.grenade_radius + 0.8) {
                        ally_near = true; break;
                    }
                }
                if (!ally_near) {
                    if (prefer_grenade && p.grenade_ammo > 0) {
                        a.throw_grenade = true; a.grenade_tx = tpos.x; a.grenade_ty = tpos.y;
                    } else if (p.molotov_ammo > 0) {
                        a.throw_molotov = true; a.molotov_tx = tpos.x; a.molotov_ty = tpos.y;
                    } else if (p.grenade_ammo > 0) {
                        a.throw_grenade = true; a.grenade_tx = tpos.x; a.grenade_ty = tpos.y;
                    }
                }
            }
        }

        // 5b. Primary Bow + 4 Coatings + MH Slide-Step
        if (!a.dragon_piercer && !a.throw_molotov && !a.throw_grenade && best_enemy >= 0) {
            const auto& e = eng.players[best_enemy];
            double ed = dist(p.x, p.y, e.x, e.y);
            bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);

            bool ally_near_e = ally_near_point(eng, team, pid, e.x, e.y, is_t4 ? 3.1 : 2.6);

            Coating chosen = (p.bow_charge > 0) ? p.active_coating : Coating::None;
            if (p.bow_charge == 0) {
                if (ed <= 4.7 && p.coat_ammo[static_cast<int>(Coating::Close)] > 0) {
                    chosen = Coating::Close;
                } else if (e.carrying_battery >= 0 && !ally_near_e && ed > eng.rules.para_radius + 0.6 &&
                           p.coat_ammo[static_cast<int>(Coating::Para)] > 0 && ed <= eng.rules.para_range) {
                    chosen = Coating::Para;
                } else if (p.coat_ammo[static_cast<int>(Coating::Power)] > 0 && ed <= eng.rules.power_range) {
                    chosen = Coating::Power;
                } else if (!ally_near_e && ed > eng.rules.blast_radius + 0.6 &&
                           p.coat_ammo[static_cast<int>(Coating::Blast)] > 0 && ed <= eng.rules.blast_range) {
                    chosen = Coating::Blast;
                } else if (!ally_near_e && ed > eng.rules.para_radius + 0.6 &&
                           p.coat_ammo[static_cast<int>(Coating::Para)] > 0 && ed <= eng.rules.para_range) {
                    chosen = Coating::Para;
                }
            }
            a.coating = chosen;

            double proj_spd = eng.rules.lv3_speed;
            if (chosen == Coating::Power) proj_spd = eng.rules.power_speed;
            else if (chosen == Coating::Close) proj_spd = eng.rules.close_speed;
            else if (chosen == Coating::Blast) proj_spd = eng.rules.blast_speed;
            else if (chosen == Coating::Para) proj_spd = eng.rules.para_speed;

            Vec2 aim = is_t4
                ? lead_aim(eng, p.x, p.y, e, mem.enemies[best_enemy], proj_spd)
                : norm_vec(e.x - p.x, e.y - p.y);
            a.aim_x = aim.x; a.aim_y = aim.y;

            int lv = p.charge_level(eng.rules);
            // Only a Power draw has a limit (it is put away at power_overcharge_ticks); other draws can be held.
            bool near_overcharge = chosen == Coating::Power && p.coat_ammo[static_cast<int>(Coating::Power)] > 0 &&
                                   p.bow_charge >= eng.rules.power_overcharge_ticks - 6;
            bool ready_to_fire = false;
            if (clear) {
                if (chosen == Coating::Power && lv >= 1 && ed <= eng.rules.power_range) ready_to_fire = true;
                else if (chosen == Coating::Close && lv >= 2 && ed <= eng.rules.close_range) ready_to_fire = true;
                else if ((chosen == Coating::Blast || chosen == Coating::Para) && lv >= 1 && ed <= 11.2) ready_to_fire = true;
                else if (lv >= 3 && ed <= eng.rules.lv3_range) ready_to_fire = true;
                else if (lv >= 2 && e.hp <= 62.0 && ed <= eng.rules.lv2_range) ready_to_fire = true;
                else if (lv >= 1 && e.hp <= 28.0 && ed <= eng.rules.lv1_range) ready_to_fire = true;
            }

            // Tier 3 and 4 never draw until winded; tier 2 keeps drawing (and gasps), like tier 1.
            const bool guards_stamina = is_t3 || is_t4;
            if (p.bow_charge > 0 && (ready_to_fire || near_overcharge)) {
                a.charge = false; // release lethal arrow!
            } else if (guards_stamina && draw_runs_dry(eng, p)) {
                stop_draw_before_exhaustion(eng, p, clear, a);
            } else if (ed <= 15.0 && !p.exhausted && (!guards_stamina || p.bow_charge > 0 || can_start_draw(eng, p)) &&
                       (clear || (is_t4 && ed <= 8.5 && !is_runner && p.stamina >= 60.0))) {
                // Tier 4 pre-charges only at close ambush corners (without slowing long-range travel!)
                a.charge = true;
                if (is_t3 || is_t4) {
                    int target_lv = (chosen == Coating::Close) ? 2 : ((chosen == Coating::None) ? 3 : 1);
                    double stam_reserve = is_t4 ? 4.5 : 14.0;
                    // Tier 3 uses single-dash combos (Lv1->Lv2); Tier 4 executes full double-dash Lv1->Lv2->Lv3!
                    bool allow_lv2_dash = is_t4 || (chosen == Coating::Close);
                    bool want_combo_dash = (clear && lv > 0 && lv < target_lv && (lv == 1 || allow_lv2_dash));
                    bool want_dodge_dash = (is_t4 && under_arrow_fire && lv > 0);
                    if ((want_combo_dash || want_dodge_dash) && p.dash_cd == 0 &&
                        p.stamina >= eng.rules.dash_cost + stam_reserve) {
                        a.dash = true;
                    }
                }
            }
        } else if (!a.dragon_piercer && vis_drone >= 0) {
            const auto& dr = eng.drones[vis_drone];
            Vec2 to_d = norm_vec(dr.x - p.x, dr.y - p.y);
            a.aim_x = to_d.x; a.aim_y = to_d.y;
            if (eng.has_clear_shot(p.x, p.y, dr.x, dr.y)) {
                int lv = p.charge_level(eng.rules);
                a.charge = (lv < 2);
                if ((is_t3 || is_t4) && lv == 1 && p.dash_cd == 0 && p.stamina >= eng.rules.dash_cost + 20.0) {
                    a.dash = true;
                }
            }
        }
    }

    // Tier 2 defensive-only dash (ONLY when NOT charging bow, so T2 never uses slide-step charge combos!)
    if (is_t2 && under_arrow_fire && p.bow_charge == 0 && !a.charge && p.dash_cd == 0 &&
        p.stamina >= eng.rules.dash_cost + 15.0) {
        a.dash = true;
    }
    // Tier 3/4 emergency dodge-dash when not carrying battery (dashing is disabled while carrying battery)
    if ((is_t3 || is_t4) && p.carrying_battery < 0 && under_arrow_fire && !a.dash && p.dash_cd == 0 &&
        p.stamina >= eng.rules.dash_cost + 5.0) {
        a.dash = true;
    }

    // 6. Movement (arrow dodge & fire escape override pathing)
    Vec2 fire_esc = detect_fire_escape(eng, pid);
    bool in_fire = (std::hypot(fire_esc.x, fire_esc.y) > 0.1);
    if (under_arrow_fire) {
        a.move_x = dodge.x;
        a.move_y = dodge.y;
    } else if (in_fire) {
        a.move_x = fire_esc.x;
        a.move_y = fire_esc.y;
    } else if (a.dash && best_enemy >= 0) {
        const auto& e = eng.players[best_enemy];
        Vec2 to_e = norm_vec(e.x - p.x, e.y - p.y);
        double sign = ((pid + eng.tick / 16) % 2 == 0) ? 1.0 : -1.0;
        double sx = -to_e.y * sign, sy = to_e.x * sign;
        if (eng.circle_hits_wall(p.x + sx * 1.6, p.y + sy * 1.6, eng.rules.player_radius)) {
            sx = -sx; sy = -sy;
        }
        a.move_x = sx;
        a.move_y = sy;
    } else if (dist(p.x, p.y, goal.x, goal.y) > 0.7) {
        Vec2 mv = step_clear(eng, nav, p, goal.x, goal.y);
        a.move_x = mv.x; a.move_y = mv.y;
        if (best_enemy < 0 && vis_drone < 0 && !a.throw_battery && !a.dragon_piercer) {
            a.aim_x = mv.x; a.aim_y = mv.y;
        }
    }
    return a;
}

}  // namespace detail

inline Action decide_player(const Engine& eng, const NavGrid& nav, const TeamMemory& mem,
                            int pid, PolicyStyle style) {
    switch (style) {
        case PolicyStyle::Starter:     return decide_starter(eng, nav, pid);
        case PolicyStyle::Tier1Weak:   return detail::decide_tier1_weak(eng, nav, mem, pid);
        case PolicyStyle::Tier2Mid:
        case PolicyStyle::Tier3Strong:
        case PolicyStyle::Tier4Master: {
            Action a = detail::decide_tiered(eng, nav, mem, pid, style);
            apply_melee_finisher(eng, pid, a);
            return a;
        }
    }
    return decide_starter(eng, nav, pid);
}

inline void run_policy_match(Engine& eng, const std::array<PolicyStyle, 3>& styles) {
    NavGrid nav;
    nav.init(&eng.map, eng.rules);
    std::array<TeamMemory, 3> mems;
    std::array<Action, 12> cur_actions;
    while (!eng.finished) {
        if (eng.tick % eng.rules.decision_ticks == 0) {
            for (int t = 0; t < 3; ++t) mems[t].update(eng, t);
            for (int i = 0; i < 12; ++i) {
                int team = eng.players[i].team;
                cur_actions[i] = decide_player(eng, nav, mems[team], i, styles[team]);
            }
        }
        eng.step_tick(cur_actions);
    }
}

}  // namespace escort
