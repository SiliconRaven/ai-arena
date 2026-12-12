// AI Chain Arena bot (C++17, protocol: aae-step-1).
//
// Protocol (NDJSON on stdin/stdout, 1 JSON object per line, flush every reply; logs to stderr only):
//   init: recv {"t":"init","rules":{...},...}
//         send {"t":"ready","proto":"aae-step-1"}
//   obs:  recv {"t":"obs","turn":N,"obs":{...}}
//         send {"t":"act","proto":"aae-step-1","turn":N,"act":{...}}
//   end:  recv {"t":"end"} -> exit 0
//
// Strategy: stay braced (high grip), keep the ball resting in a "pocket" between me and the
// nearest enemy, and fire straight full-power shots when a target is within chain reach.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDt = 0.05;
constexpr double kChain = 6.5;

struct Obs {
    int tick = 0;
    int seat = 0;
    double arena_radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PlayerState> players;
};

Obs parse_obs(const chain_json::Value& o) {
    Obs v;
    v.tick = static_cast<int>(o.get_int("tick", 0));
    v.seat = static_cast<int>(o.get_int("seat", 0));
    v.arena_radius = o.get_number("arena_radius", 14.0);
    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            v.platforms.push_back({pv.get_string("kind", "circle"), pv.get_string("role", "island"),
                                   pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                                   pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            v.pits.push_back({pv.get_string("kind", "circle"), "pit",
                              pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                              pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& p : a->arr_val)
            if (p.is_object()) v.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& w : a->arr_val)
            if (w.is_object())
                v.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                   w.get_number("y2"), w.get_number("r", 0.8)});
    }
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (!p.is_object()) continue;
            PlayerState st;
            st.seat = static_cast<int>(p.get_int("seat"));
            st.team = static_cast<int>(p.get_int("team"));
            st.alive = p.get_bool("alive", true);
            st.pos = {p.get_number("x"), p.get_number("y")};
            st.vel = {p.get_number("vx"), p.get_number("vy")};
            st.hp = p.get_number("hp", 100.0);
            st.stamina = p.get_number("stamina", 100.0);
            st.stance = p.get_number("stance", 0.5);
            st.slipping = p.get_bool("slipping", false);
            v.players.push_back(st);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            for (auto& pl : v.players) {
                if (pl.seat == owner) {
                    pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                    pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                    pl.ball_z = b.get_number("z", 0.65);
                    pl.ball_vz = b.get_number("vz", 0.0);
                    pl.embed_state = b.get_string("embed", "air");
                    pl.extract_progress = b.get_number("extract", 0.0);
                    break;
                }
            }
        }
    }
    return v;
}

bool in_pit(const Obs& v, const Vec2& p) {
    for (const auto& h : v.pits)
        if (platform_signed_dist(h, p) >= 0.0) return true;
    return false;
}

bool on_ground_r(const Obs& v, const Vec2& p, double R) {
    if (len2(p) > R * R) return false;
    if (!v.platforms.empty()) {
        bool on_island = false;
        for (const auto& pf : v.platforms) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            if (pf.role == "island") on_island = true;
        }
        return on_island && !in_pit(v, p);
    }
    return !in_pit(v, p);
}

// Distance from p to the nearest non-ground point (lower bound; same formula as the engine's
// ground_margin). Bridges are narrow, so ground reachable only over a bridge counts as tight.
double margin_r(const Obs& v, const Vec2& p, double R) {
    double m_pit = 1e9;
    for (const auto& h : v.pits) m_pit = std::min(m_pit, -platform_signed_dist(h, p));
    if (!v.platforms.empty()) {
        double m_island = -1e9;
        double m_bridge = -1e9;
        for (const auto& pf : v.platforms) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") m_bridge = std::max(m_bridge, sd);
            else m_island = std::max(m_island, sd);
        }
        m_pit = std::max(m_bridge - 0.5, std::min(m_island, m_pit));
    }
    return std::min(R - length(p), m_pit);
}

double obstacle_clear(const Obs& v, const Vec2& p) {
    double c = 1e9;
    for (const auto& pil : v.pillars) c = std::min(c, length(p - Vec2{pil.x, pil.y}) - pil.r);
    for (const auto& w : v.walls)
        c = std::min(c, length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) - w.r);
    return c;
}

// True when a ball flying from a to b would not hit any pillar or wall.
bool path_clear(const Obs& v, const Vec2& a, const Vec2& b, double pad) {
    double len = length(b - a);
    int n = std::max(2, static_cast<int>(len / 0.2) + 1);
    for (int i = 0; i <= n; ++i) {
        Vec2 p = a + (b - a) * (static_cast<double>(i) / n);
        if (obstacle_clear(v, p) < 0.8 + pad) return false;
    }
    return true;
}

double radius_at(const Obs& v, const Rules& r, int tick) {
    double R = v.arena_radius;
    const int t0 = v.tick;
    if (tick <= t0) return R;
    const int shrink_start = static_cast<int>(r.shrink_start_tick);
    const int sudden = static_cast<int>(r.sudden_death_tick);
    int t = t0;
    if (t < sudden && tick > shrink_start) {
        int from = std::max(t, shrink_start);
        int to = std::min(tick, sudden);
        if (to > from) R = std::max(r.min_radius, R - r.shrink_rate_per_sec * (to - from) * kDt);
        t = to;
    }
    if (tick > sudden) R = std::max(0.0, R - r.sudden_death_rate_per_sec * (tick - sudden) * kDt);
    return R;
}

Vec2 hazard_dir(const Obs& v, const Vec2& p, double R) {
    Vec2 best{1.0, 0.0};
    double bm = 1e9;
    for (int i = 0; i < 8; ++i) {
        double ang = 2.0 * kPi * i / 8.0;
        Vec2 c{std::cos(ang), std::sin(ang)};
        double m = margin_r(v, p + c * 1.2, R);
        if (m < bm) { bm = m; best = c; }
    }
    return best;
}

// Pick the safest move direction that best matches `desired` (simulates the body for 1.2 s).
Vec2 choose_move(const Obs& v, const Rules& rules, const PlayerState& me, const Vec2& desired, double need) {
    auto eval = [&](const Vec2& d, double& out) {
        Vec2 p = me.pos;
        Vec2 vel = me.vel;
        double minm = 1e9;
        for (int k = 0; k <= 24; ++k) {
            if (k > 0) {
                bool slip = me.slipping && k <= 6;
                double accel = slip ? rules.move_accel_braced * 0.65 : rules.move_accel_braced;
                double drag = slip ? rules.slip_drag : rules.ground_drag_braced;
                vel = vel + d * (accel * kDt);
                vel = vel * std::max(0.0, 1.0 - drag * kDt);
                p = p + vel * kDt;
            }
            // The sample spacing grows with the horizon so the far future still counts.
            if ((k & 1) && k > 6) continue;
            double R = radius_at(v, rules, v.tick + k);
            double m = std::min(margin_r(v, p, R), obstacle_clear(v, p) - rules.player_radius);
            minm = std::min(minm, m);
        }
        out = minm;
        // The margin term breaks ties in favour of roomier directions: standing on the shrinking
        // rim must never score the same as stepping inward.
        if (minm >= need) return dot(d, desired) + 0.5 * std::min(minm, 4.0);
        return -50.0 + minm * 10.0;
    };
    Vec2 best{0.0, 0.0};
    double bs = -1e18;
    {
        double m = 0.0;
        double s = eval(Vec2{0.0, 0.0}, m);
        if (std::isfinite(s)) { bs = s; }
    }
    auto consider = [&](const Vec2& c) {
        double m = 0.0;
        double s = eval(c, m);
        if (!std::isfinite(s)) return;
        if (s > bs + 1e-9) { bs = s; best = c; }
    };
    if (len2(desired) > 1e-8) consider(normalize(desired));
    for (int i = 0; i < 16; ++i) {
        double ang = 2.0 * kPi * i / 16.0;
        consider(Vec2{std::cos(ang), std::sin(ang)});
    }
    return best;
}

struct Bot {
    int shot_ticks = 0;
    int target = -1;
    int cooldown = 0;
    int last_tick = -1;

    Vec2 predict(const PlayerState& me, const PlayerState& t, double bdist) const {
        double d = length(t.pos - me.pos);
        double trav = std::max(0.5, d - std::min(bdist, d));
        int n = 1;
        while (n < 14 && 0.0765 * n * (n + 1) < trav) ++n;
        double lead = n * kDt * 0.85;
        double drag = t.slipping ? 0.65 : lerp(4.2, 10.5, t.stance);
        double dis = (drag > 0.01) ? (1.0 - std::exp(-drag * lead)) / drag : lead;
        return t.pos + t.vel * dis;
    }

    Action decide(const Obs& v, const Rules& rules) {
        Action a;
        a.stance = 1.0;
        if (v.tick != last_tick + 1) {
            shot_ticks = 0;
            cooldown = 0;
            target = -1;
        }
        last_tick = v.tick;
        if (cooldown > 0) --cooldown;

        const PlayerState* me = nullptr;
        for (const auto& p : v.players)
            if (p.seat == v.seat) { me = &p; break; }
        if (!me || !me->alive) return a;

        const double R = v.arena_radius;
        const Vec2 bp = me->ball_pos;
        const Vec2 bv = me->ball_vel;
        const double bz = me->ball_z;
        const Vec2 rel = bp - me->pos;
        const double bdist = length(rel);
        const Vec2 ru = normalize(rel, {1.0, 0.0});
        const double L3 = std::hypot(bdist, bz - rules.ball_hand_z);
        const bool ball_air = me->embed_state == "air";

        const double stance1 = std::min(1.0, me->stance + rules.stance_change_rate_per_sec * kDt);
        const double grip1 = lerp(rules.grip_light, rules.grip_braced, stance1);

        std::vector<const PlayerState*> foes;
        const PlayerState* foe = nullptr;
        double de = 1e9;
        for (const auto& p : v.players) {
            if (!p.alive || p.seat == me->seat || p.team == me->team) continue;
            foes.push_back(&p);
            double d = length(p.pos - me->pos);
            if (d < de) { de = d; foe = &p; }
        }
        Vec2 ue{1.0, 0.0};
        if (foe) ue = normalize(foe->pos - me->pos, {1.0, 0.0});

        // ---- ball state
        const bool b_over = on_ground_r(v, bp, R);
        double hang_f = 0.0;
        bool hang = false;
        if (ball_air && ((!b_over && bz < -0.15) || bz < -0.30)) {
            hang = true;
            hang_f = (rules.ball_mass + 0.65 * rules.chain_mass) * rules.gravity *
                     clamp_val((-bz - 0.15) / 1.15, 0.0, 1.0) * (L3 >= kChain - 0.2 ? 1.0 : 0.45);
        }
        const Vec2 bpred = bp + bv * 0.30;
        const bool exit_risk = ball_air && !hang && dot(bv, ru) > 2.0 && bdist > 3.0 &&
                               !on_ground_r(v, bpred, R);

        const double my_margin = margin_r(v, me->pos, R);
        double reel_cap = clamp_val((grip1 - 6.0 - hang_f) / rules.reel_max_impulse, 0.0, 1.0);
        double whip_cap = clamp_val((grip1 - 6.0) / rules.whip_max_impulse, 0.0, 1.0);
        if (me->slipping) whip_cap = std::min(whip_cap, 0.5);

        // ---- desired movement direction
        Vec2 g{0.0, 0.0};
        double bestg = -1e9;
        for (int i = 0; i < 16; ++i) {
            double ang = 2.0 * kPi * i / 16.0;
            Vec2 c{std::cos(ang), std::sin(ang)};
            Vec2 q = me->pos + c * 1.5;
            double mm = std::min(margin_r(v, q, R), obstacle_clear(v, q) - 1.0);
            if (mm > bestg) { bestg = mm; g = c; }
        }
        // Keep a wide buffer to the nearest edge: a clean hit throws the body 4-8 m, so standing
        // within 1.5 m of a drop is a loss waiting to happen.
        Vec2 w = g * (clamp_val((7.0 - my_margin) / 5.0, 0.0, 1.0) * 4.0);
        const double Rf = radius_at(v, rules, v.tick + 40);
        const Vec2 to_center = (len2(me->pos) > 1e-6) ? normalize(me->pos * -1.0) : Vec2{0.0, 0.0};
        w = w + to_center * (clamp_val((length(me->pos) - (Rf - 3.0)) / 3.0, 0.0, 1.0) * 4.0);
        // Late game: the circle keeps shrinking to zero and whoever sits farther out falls first,
        // so once it is tight, getting to the origin outranks everything except braking.
        if (v.tick > 620) w = w + to_center * 5.0;
        const bool endgame = R < 3.0 && len2(me->pos) > 0.04;
        if (endgame) w = w + to_center * 20.0;
        const double spd = length(me->vel);
        if (spd > 2.0) {
            Vec2 back = me->vel * (-1.0 / spd);
            // After a hit or a chain yank the only thing that matters is shedding speed.
            w = w + back * (clamp_val((spd - 2.0) / 4.0, 0.0, 1.0) * (me->slipping ? 8.0 : 2.0));
        }
        // "Loaded" means my ball is in hand and can be fired or used as a shield; without it I keep away.
        const bool loaded = ball_air && bdist <= 3.4 && !hang && !exit_risk;
        const bool attack = loaded && me->stamina > 20.0;
        const double sgn = (((v.tick / 4 + v.seat) % 2) == 0) ? 1.0 : -1.0;
        // Threat: nearest enemy whose ball is loaded (can fire at me). The pocket faces that one.
        const PlayerState* threat = nullptr;
        double dth = 1e9;
        for (const auto* e : foes) {
            if (e->embed_state != "air" || e->ball_z < -0.30) continue;
            if (length(e->ball_pos - e->pos) > 3.8) continue;
            double d = length(e->pos - me->pos);
            if (d < dth) { dth = d; threat = e; }
        }
        Vec2 ut = ue;
        if (threat) {
            // Aim the pocket along the enemy ball's line to my body, so a shot has to pass the
            // pocket ball first (ball vs ball clash costs no health).
            Vec2 line = me->pos - threat->ball_pos;
            ut = (len2(line) > 1e-6) ? normalize(line * -1.0) : normalize(threat->pos - me->pos, ue);
        }
        if (!attack && threat && dth < 9.0) w = w + Vec2{-ut.y, ut.x} * (0.9 * sgn);  // jitter spoils lead
        for (const auto* e : foes) {
            Vec2 u = e->pos - me->pos;
            double d = length(u);
            if (d < 1e-6) continue;
            Vec2 f = u * (1.0 / d);
            if (attack) {
                if (d > 7.6) w = w + f * 1.0;
                else if (d < 5.2) w = w + f * -1.2;
                else w = w + Vec2{-f.y, f.x} * (0.6 * sgn);
            } else if (d < 9.5) {
                w = w + f * -1.5;
            }
            // dodge incoming enemy balls sideways, away from their line of flight
            if (e->embed_state == "air" && e->ball_z > -0.65) {
                Vec2 rb = e->ball_pos - me->pos;
                double sp = length(e->ball_vel);
                if (sp > 5.0 && len2(rb) < 100.0) {
                    double t = -dot(rb, e->ball_vel) / (sp * sp);
                    if (t > 0.0 && t < 0.6) {
                        Vec2 cp = rb + e->ball_vel * t;
                        double cd = length(cp);
                        if (cd < 2.2) {
                            Vec2 ub = e->ball_vel * (1.0 / sp);
                            Vec2 pp{-ub.y, ub.x};
                            if (dot(pp, cp) < 0.0) pp = pp * -1.0;
                            if (cd < 0.05) pp = pp * sgn;
                            w = w + pp * 3.0;
                        }
                    }
                }
            }
        }
        const Vec2 desire = (len2(w) > 1e-8) ? normalize(w) : Vec2{0.0, 0.0};
        // Urgent: with hardly any ground left underfoot, every other goal yields to getting off
        // the rim at full speed. When the shrinking ring itself is the nearby edge, the way out is
        // straight to the origin; otherwise head for the roomiest spot.
        Vec2 urgent = to_center;
        if (my_margin < R - length(me->pos) - 0.05) urgent = g;
        const bool ring_urgent = my_margin < 1.2 && my_margin >= R - length(me->pos) - 0.05;
        const Vec2 final_desire = (my_margin < 1.2) ? urgent : desire;
        const double need = me->slipping ? 0.2 : 0.6;
        // On the collapsing ring the scored candidates keep trading places while the rim catches
        // up, so when it is this close simply run straight for the origin, which is always ground.
        const Vec2 forced = (ring_urgent && length(me->pos) > 0.3) ? to_center : Vec2{1e9, 0.0};

        // ---- embedded ball: brace and pull it out
        if (!ball_air) {
            a.reel_power = 1.0;
            Vec2 mv = (forced.x < 1e8) ? forced : choose_move(v, rules, *me, final_desire, need);
            a.move_x = mv.x;
            a.move_y = mv.y;
            return a;
        }

        // ---- ball hanging off the ledge: step back from it and haul with limited force
        if (hang) {
            Vec2 dr = normalize(desire + ru * -1.2, ru * -1.0);
            Vec2 mv = choose_move(v, rules, *me, dr, need);
            a.move_x = mv.x;
            a.move_y = mv.y;
            if (grip1 > hang_f + 20.0) a.reel_power = clamp_val(std::min(reel_cap, 0.30 + 0.25 * my_margin), 0.12, 0.85);
            return a;
        }

        // ---- shooting
        bool shooting = false;
        Vec2 aim{0.0, 0.0};
        if (shot_ticks > 0) {
            const PlayerState* t = nullptr;
            for (const auto* e : foes)
                if (e->seat == target) t = e;
            bool cont = (t != nullptr) && shot_ticks < 12 && L3 < kChain - 0.25 && me->stamina > 0.5;
            if (cont) {
                aim = predict(*me, *t, bdist);
                double sp = length(bv);
                if (sp > 4.0) {
                    Vec2 ua = normalize(aim - bp, ru);
                    if (dot(bv * (1.0 / sp), ua) < 0.5) cont = false;
                }
                // Once the chain starts dragging me after a missed shot, let go: the whip's own
                // impulse plus the taut chain is what throws the body off the island.
                if (me->slipping || dot(me->vel, ru) > 3.0) cont = false;
            }
            if (cont) {
                shooting = true;
            } else {
                shot_ticks = 0;
                cooldown = 8;
                target = -1;
            }
        }
        if (!shooting && cooldown <= 0 && bdist <= 3.4 && me->stamina >= 18.0 && whip_cap >= 0.6) {
            bool found = false;
            double best_score = -1e9;
            const PlayerState* best_t = nullptr;
            Vec2 best_aim{0.0, 0.0};
            for (const auto* e : foes) {
                Vec2 u = e->pos - me->pos;
                double d = length(u);
                if (d < 0.5 || d > 8.3) continue;
                Vec2 f = u * (1.0 / d);
                Vec2 pa = predict(*me, *e, bdist);
                if (len2(pa - me->pos) > 8.4 * 8.4) continue;
                double em = margin_r(v, e->pos, R);
                if (em < 3.0) pa = pa + hazard_dir(v, e->pos, R) * -0.75;
                Vec2 dirp = normalize(pa - bp, f);
                if (!path_clear(v, bp, pa + dirp * 0.6, 0.1)) continue;
                // A missed long shot yanks me toward the target when the chain snaps taut, so the
                // ground ahead must be able to take a ~5 m slide.
                double fwd = 1e9;
                for (double k = 1.0; k <= 5.0; k += 1.0) fwd = std::min(fwd, margin_r(v, me->pos + f * k, R));
                if (fwd < 0.5 && d > 5.5) continue;
                // The whip's recoil pushes me backwards (~0.7 m over a full-power volley).
                double back = 1e9;
                for (double k = 0.6; k <= 2.4; k += 0.6) back = std::min(back, margin_r(v, me->pos + f * -k, R));
                if (back < 0.5) continue;
                // Far targets are only worth the exposure when a counter-shot would not throw me off.
                bool behind = true;
                for (double k = 0.8; k <= 3.2; k += 0.8) {
                    if (margin_r(v, me->pos + f * -k, R) < 0.35) { behind = false; break; }
                }
                if (!behind && d > 6.3) continue;
                double score = 10.0 - d * 0.15;
                if (em < 3.0) score += 4.0;
                if (em < 1.5) score += 3.0;
                if (e->slipping) score += 3.0;
                score += (1.0 - e->stance) * 2.0;
                if (e->embed_state != "air") score += 2.0;
                if (d < 6.3) score += 1.0;
                if (e->hp < 25.0) score += 2.0;
                if (!found || score > best_score) {
                    found = true;
                    best_score = score;
                    best_t = e;
                    best_aim = pa;
                }
            }
            if (found) {
                shooting = true;
                shot_ticks = 1;
                target = best_t->seat;
                aim = best_aim;
            }
        }

        Vec2 mv = (forced.x < 1e8) ? forced : choose_move(v, rules, *me, final_desire, need);
        a.move_x = mv.x;
        a.move_y = mv.y;

        if (shooting) {
            ++shot_ticks;
            Vec2 ua = normalize(aim - bp, ue);
            Vec2 lat = bv + ua * -dot(bv, ua);
            Vec2 wd = normalize(ua + lat * -0.05, ua);
            a.whip_x = wd.x;
            a.whip_y = wd.y;
            a.whip_power = std::min(1.0, whip_cap);
            return a;
        }

        // ---- pocket control: keep the ball resting ~1.7 m from me on the enemy's side.
        // Against a distant sniper a closer guard covers a wider angle, so tighten the pocket.
        double vr = -dot(bv, ru);
        const double pocket_r = (dth > 8.0) ? 1.15 : 1.7;
        if (exit_risk) {
            a.reel_power = reel_cap;
        } else if (foe && de < 10.0 && (bdist > 1.5 && (bdist > 2.3 || dot(rel, ut) < 0.5 * bdist))) {
            // A ball resting on the ground (no whip / reel) keeps the ground's high friction, so an
            // enemy ball clashing into it is absorbed instead of dragging me along the chain.
            Vec2 pocket = me->pos + ut * pocket_r;
            Vec2 err = pocket - bp;
            double el = length(err);
            Vec2 vstar = (el > 1e-6) ? err * (std::min(5.0, 2.5 * el) / el) : Vec2{0.0, 0.0};
            Vec2 dv = vstar - bv;
            double toward = -dot(dv, ru);
            double p = 0.0;
            if (toward > 0.4) p = clamp_val(toward / 3.6, 0.1, 1.0);
            Vec2 rem = dv + ru * std::max(0.0, toward);
            double rl = length(rem);
            if (rl > 1.0 && whip_cap >= 0.4 && me->stamina > 30.0) {
                Vec2 wd = rem * (1.0 / rl);
                a.whip_x = wd.x;
                a.whip_y = wd.y;
                a.whip_power = std::min(whip_cap, clamp_val(rl / 3.06, 0.2, 0.7));
            }
            a.reel_power = std::min(p, reel_cap);
        } else if (foe && de < 10.0 && bdist <= 1.5 && whip_cap >= 0.4 && me->stamina > 25.0 &&
                   path_clear(v, me->pos + ut * 0.9, me->pos + ut * 2.4, -0.3)) {
            // Ball parked against my feet: shove it out to the pocket spot so it shields the body.
            Vec2 wd = normalize(ut * 1.0 + Vec2{-ut.y, ut.x} * 0.15 * sgn, ut);
            a.whip_x = wd.x;
            a.whip_y = wd.y;
            a.whip_power = std::min(whip_cap, 0.35);
        } else if (bdist > 2.4) {
            double v_des = std::min(9.0, std::sqrt(2.0 * 30.0 * std::max(0.0, bdist - 1.6)));
            a.reel_power = std::min(clamp_val((v_des - vr) / 3.6 + 0.1, 0.1, 1.0), reel_cap);
        }
        return a;
    }
};

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    Bot bot;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            bot = Bot{};
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                rules = Rules::from_json(*rv);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) act = bot.decide(parse_obs(*obs), rules);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("act");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            r["turn"] = chain_json::Value::make_int(turn);
            r["act"] = Action::sanitized(act).to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
