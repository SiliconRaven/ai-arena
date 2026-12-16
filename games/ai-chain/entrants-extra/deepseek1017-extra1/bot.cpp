// AI Chain Arena bot — chain-0.3, aae-step-1.
// Strategy: hold the centre side of the arena, keep the hammer airborne, steer it
// with predictive lead onto the nearest/weakest enemy, aim knockback outward at
// cliffs/pits/walls, brace & dodge incoming hammers, and always protect against
// the ball dragging us off the island.  Late game: collapse to the origin.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

struct PO {
    int seat = 0;
    int team = 0;
    bool alive = false;
    Vec2 pos;
    Vec2 vel;
    Vec2 bp;
    Vec2 bv;
    double hp = 100.0;
    double stam = 100.0;
    double stance = 0.5;
    double bz = 0.65;
    double bvz = 0.0;
    bool slipping = false;
    std::string embed = "air";
    double extract = 0.0;
};

struct World {
    int tick = 0;
    int seat = 0;
    double R = 14.0;
    std::vector<Platform> plats;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PO> ps;

    const PO* me() const {
        for (const auto& p : ps) {
            if (p.seat == seat) return &p;
        }
        return nullptr;
    }
};

World parse_obs(const chain_json::Value& o) {
    World w;
    w.tick = static_cast<int>(o.get_int("tick", 0));
    w.seat = static_cast<int>(o.get_int("seat", 0));
    w.R = o.get_number("arena_radius", 14.0);
    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& v : a->arr_val) {
            if (!v.is_object()) continue;
            Platform p;
            p.kind = v.get_string("kind", "circle");
            p.role = v.get_string("role", "island");
            p.x = v.get_number("x");
            p.y = v.get_number("y");
            p.r = v.get_number("r");
            p.hx = v.get_number("hx");
            p.hy = v.get_number("hy");
            Vec2 u = normalize({v.get_number("ux", 1.0), v.get_number("uy", 0.0)}, {1.0, 0.0});
            p.ux = u.x;
            p.uy = u.y;
            w.plats.push_back(p);
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& v : a->arr_val) {
            if (!v.is_object()) continue;
            Platform p;
            p.kind = v.get_string("kind", "circle");
            p.role = "pit";
            p.x = v.get_number("x");
            p.y = v.get_number("y");
            p.r = v.get_number("r");
            p.hx = v.get_number("hx");
            p.hy = v.get_number("hy");
            Vec2 u = normalize({v.get_number("ux", 1.0), v.get_number("uy", 0.0)}, {1.0, 0.0});
            p.ux = u.x;
            p.uy = u.y;
            w.pits.push_back(p);
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& v : a->arr_val) {
            if (!v.is_object()) continue;
            w.pillars.push_back({v.get_number("x"), v.get_number("y"), v.get_number("r", 1.0)});
        }
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& v : a->arr_val) {
            if (!v.is_object()) continue;
            w.walls.push_back({v.get_number("x1"), v.get_number("y1"), v.get_number("x2"),
                               v.get_number("y2"), v.get_number("r", 0.8)});
        }
    }
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& v : a->arr_val) {
            if (!v.is_object()) continue;
            PO p;
            p.seat = static_cast<int>(v.get_int("seat", 0));
            p.team = static_cast<int>(v.get_int("team", p.seat));
            p.alive = v.get_bool("alive", true);
            p.pos = {v.get_number("x"), v.get_number("y")};
            p.vel = {v.get_number("vx"), v.get_number("vy")};
            p.hp = v.get_number("hp", 100.0);
            p.stam = v.get_number("stamina", 100.0);
            p.stance = v.get_number("stance", 0.5);
            p.slipping = v.get_bool("slipping", false);
            w.ps.push_back(p);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& v : a->arr_val) {
            if (!v.is_object()) continue;
            int owner = static_cast<int>(v.get_int("owner_seat", -1));
            for (auto& p : w.ps) {
                if (p.seat != owner) continue;
                p.bp = {v.get_number("x"), v.get_number("y")};
                p.bv = {v.get_number("vx"), v.get_number("vy")};
                p.bz = v.get_number("z", 0.65);
                p.bvz = v.get_number("vz", 0.0);
                p.embed = v.get_string("embed", "air");
                p.extract = v.get_number("extract", 0.0);
                break;
            }
        }
    }
    return w;
}

// ---------------------------------------------------------------- geometry

bool in_pit(const World& w, const Vec2& p) {
    for (const auto& h : w.pits) {
        if (platform_signed_dist(h, p) >= 0.0) return true;
    }
    return false;
}

bool on_ground(const World& w, const Vec2& p) {
    if (len2(p) > w.R * w.R) return false;
    if (!w.plats.empty()) {
        bool island = false;
        for (const auto& pf : w.plats) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            if (pf.role == "island") island = true;
        }
        return island && !in_pit(w, p);
    }
    return !in_pit(w, p);
}

double ground_margin(const World& w, const Vec2& p) {
    double m_outer = w.R - length(p);
    double m_pit = 1e9;
    for (const auto& h : w.pits) m_pit = std::min(m_pit, -platform_signed_dist(h, p));
    if (!w.plats.empty()) {
        double m_island = -1e9;
        double m_bridge = -1e9;
        for (const auto& pf : w.plats) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") {
                m_bridge = std::max(m_bridge, sd);
            } else {
                m_island = std::max(m_island, sd);
            }
        }
        return std::min(m_outer, std::max(m_bridge, std::min(m_island, m_pit)));
    }
    return std::min(m_outer, m_pit);
}

double obstacle_clearance(const World& w, const Vec2& p) {
    double best = 1e9;
    for (const auto& q : w.pillars) best = std::min(best, length(p - Vec2{q.x, q.y}) - q.r);
    for (const auto& q : w.walls) {
        Vec2 c = closest_on_segment(p, {q.x1, q.y1}, {q.x2, q.y2});
        best = std::min(best, length(p - c) - q.r);
    }
    return best;
}

Vec2 obstacle_repel(const World& w, const Vec2& p) {
    Vec2 best_dir{0.0, 0.0};
    double best = 1e9;
    for (const auto& q : w.pillars) {
        Vec2 c{q.x, q.y};
        double d = length(p - c) - q.r;
        if (d < best) {
            best = d;
            best_dir = normalize(p - c, {1.0, 0.0});
        }
    }
    for (const auto& q : w.walls) {
        Vec2 c = closest_on_segment(p, {q.x1, q.y1}, {q.x2, q.y2});
        double d = length(p - c) - q.r;
        if (d < best) {
            best = d;
            best_dir = normalize(p - c, {1.0, 0.0});
        }
    }
    return best_dir;
}

bool ball_path_blocked(const World& w, const Vec2& a, const Vec2& b, double pad) {
    for (const auto& q : w.pillars) {
        Vec2 c{q.x, q.y};
        if (length(closest_on_segment(c, a, b) - c) < q.r + pad) return true;
    }
    for (const auto& q : w.walls) {
        Vec2 p1{q.x1, q.y1};
        Vec2 p2{q.x2, q.y2};
        if (segment_segment_dist(a, b, p1, p2) < q.r + pad) return true;
    }
    return false;
}

Vec2 predict_pos(const Vec2& p, const Vec2& v, const Vec2& dir, double t, double accel, double drag) {
    if (drag < 1e-6) return p + (v + dir * (accel * t)) * t;
    double e = (1.0 - std::exp(-drag * t)) / drag;
    return p + v * e + dir * ((accel / drag) * (t - e));
}

Vec2 predict_vel(const Vec2& v, const Vec2& dir, double t, double accel, double drag) {
    if (drag < 1e-6) return v + dir * (accel * t);
    double e = std::exp(-drag * t);
    return v * e + dir * ((accel / drag) * (1.0 - e));
}

// Point on safe ground with the most clearance, biased toward the origin.
Vec2 find_home(const World& w) {
    Vec2 best{0.0, 0.0};
    double best_score = -1e18;
    double max_r = std::min(std::max(0.0, w.R * 0.92), 6.5);
    const double radii[7] = {0.0, 0.7, 1.4, 2.2, 3.1, 4.3, 5.6};
    for (int i = 0; i < 24; ++i) {
        double ang = kTwoPi * (static_cast<double>(i) / 24.0);
        Vec2 dir{std::cos(ang), std::sin(ang)};
        for (double rr : radii) {
            if (rr > max_r) break;
            Vec2 p = dir * rr;
            double m = ground_margin(w, p);
            double oc = obstacle_clearance(w, p);
            if (m < 0.15) continue;
            double score = std::min(m, 3.0) - 0.30 * rr + 0.30 * std::min(oc, 1.8);
            if (score > best_score) {
                best_score = score;
                best = p;
            }
        }
    }
    if (w.R < 1.6) best = {0.0, 0.0};
    return best;
}

Vec2 choose_move(const World& w, const PO& me, const Vec2& desired, double stance, bool hold) {
    double accel = lerp(30.0, 24.0, stance);
    double drag = lerp(4.2, 10.5, stance);
    if (me.slipping) {
        accel = 24.0 * 0.65;
        drag = 0.65;
    }
    const double times[4] = {0.09, 0.26, 0.52, 0.88};
    Vec2 best{0.0, 0.0};
    double best_score = -1e18;
    for (int i = 0; i < 40; ++i) {
        Vec2 d{0.0, 0.0};
        if (i == 0) {
            if (len2(desired) < 1e-9) continue;
            d = normalize(desired);
        } else if (i == 1) {
            d = {0.0, 0.0};
        } else {
            double ang = kTwoPi * (static_cast<double>(i - 2) / 38.0);
            d = {std::cos(ang), std::sin(ang)};
        }
        double min_margin = ground_margin(w, me.pos);
        double min_obst = 1e9;
        for (double t : times) {
            Vec2 q = predict_pos(me.pos, me.vel, d, t, accel, drag);
            min_margin = std::min(min_margin, ground_margin(w, q));
            min_obst = std::min(min_obst, obstacle_clearance(w, q));
        }
        double score;
        if (hold) {
            Vec2 ve = predict_vel(me.vel, d, 0.25, accel, drag);
            score = 1.10 * dot(d, desired) - 0.30 * length(ve) + 1.35 * std::min(min_margin, 1.5) -
                    4.0 * std::max(0.0, 0.55 - min_margin);
        } else {
            score = 1.75 * dot(d, desired) + 1.30 * std::min(min_margin, 1.5) -
                    4.0 * std::max(0.0, 0.55 - min_margin);
        }
        if (min_obst < 0.90) score -= 3.0 * (0.90 - min_obst);
        if (score > best_score) {
            best_score = score;
            best = d;
        }
    }
    return best;
}

// ---------------------------------------------------------------- targeting

struct EnemyInfo {
    const PO* p = nullptr;
    double dist = 1e9;
    double hazard_dist = 1e9;
    Vec2 hazard_dir{0.0, 0.0};
};

// March outward along 16 rays and find the nearest place where ground ends.
void find_hazard(const World& w, const Vec2& p, double& out_dist, Vec2& out_dir) {
    out_dist = 1e9;
    out_dir = {0.0, 0.0};
    for (int i = 0; i < 16; ++i) {
        double ang = kTwoPi * (static_cast<double>(i) / 16.0);
        Vec2 d{std::cos(ang), std::sin(ang)};
        for (double t = 0.4; t <= 4.8; t += 0.4) {
            if (!on_ground(w, p + d * t) || ground_margin(w, p + d * t) < 0.02) {
                if (t < out_dist) {
                    out_dist = t;
                    out_dir = d;
                }
                break;
            }
        }
    }
}

EnemyInfo pick_target(const World& w, const PO& me) {
    EnemyInfo best;
    double best_score = -1e18;
    for (const auto& p : w.ps) {
        if (p.seat == me.seat || p.team == me.team || !p.alive) continue;
        double d = length(p.pos - me.pos);
        if (d > 12.0) continue;
        double score = 4.2 / (d + 2.0);
        if (p.hp < 45.0) score += 1.3;
        if (p.hp < 25.0) score += 1.1;
        double em = ground_margin(w, p.pos);
        if (em < 2.5) score += (2.5 - em) * 0.45;
        if (obstacle_clearance(w, p.pos) < 1.4) score += 0.5;
        if (!ball_path_blocked(w, me.bp, p.pos, 0.85)) score += 0.35;
        if (score > best_score) {
            best_score = score;
            best.p = &p;
            best.dist = d;
        }
    }
    if (best.p) find_hazard(w, best.p->pos, best.hazard_dist, best.hazard_dir);
    return best;
}

struct Threat {
    bool active = false;
    double t = 9.0;
    double sev = 0.0;
    Vec2 point;
    Vec2 ball_vel;
    int seat = -1;
};

// Project each enemy hammer's current velocity over the next 0.7 s.  If the
// path passes close to us it is dangerous even before it is visibly aimed.
Threat assess_threat(const World& w, const PO& me) {
    Threat best;
    for (const auto& p : w.ps) {
        if (p.seat == me.seat || p.team == me.team || !p.alive) continue;
        if (p.embed != "air") continue;
        double spd = length(p.bv);
        if (spd < 4.0) continue;
        Vec2 dir = p.bv / spd;
        double ahead = dot(me.pos - p.bp, dir);
        if (ahead < -0.4) continue;
        double t_hit = clamp_val(ahead / spd, 0.0, 0.70);
        Vec2 pred = p.bp + p.bv * t_hit;
        double d = length(me.pos - pred);
        if (d > 2.15) continue;
        double sev = clamp_val(1.0 - d / 2.15, 0.0, 1.0) *
                     clamp_val(spd / 11.0, 0.0, 1.5) *
                     clamp_val(1.25 - t_hit, 0.30, 1.25);
        if (sev > best.sev) {
            best.active = true;
            best.sev = sev;
            best.t = t_hit;
            best.point = pred;
            best.ball_vel = p.bv;
            best.seat = p.seat;
        }
    }
    return best;
}

// ---------------------------------------------------------------- decision

Action decide(const World& w, const Rules& R) {
    Action a;
    a.stance = 0.55;
    const PO* me = w.me();
    if (!me || !me->alive) return a;

    const bool embedded = me->embed != "air";
    const double bdist = length(me->bp - me->pos);
    const bool ball_over = !on_ground(w, me->bp);
    const double my_margin = ground_margin(w, me->pos);
    const Vec2 home = find_home(w);
    const EnemyInfo foe = pick_target(w, *me);
    const Threat th = assess_threat(w, *me);
    const bool endgame = (w.tick >= 640) || (w.R < 3.8);

    // A. Ball hanging over a pit / below the deck: brace, walk inward, haul it back.
    if (!embedded && (me->bz < -0.02 || (ball_over && me->bz < 0.90))) {
        a.stance = 1.0;
        Vec2 toward_home = normalize(home - me->pos, normalize(-me->pos));
        Vec2 away = normalize(me->pos - me->bp, toward_home);
        Vec2 want = normalize(away * 0.55 + toward_home * 0.45);
        Vec2 mv = choose_move(w, *me, want, 1.0, false);
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.reel_power = (me->bz < -0.35) ? 0.55 : 0.38;
        return a;
    }

    // B. Embedded hammer: brace and extract.
    if (embedded) {
        a.stance = 0.95;
        a.reel_power = 1.0;
        Vec2 want = normalize(home - me->pos, normalize(-me->pos));
        Vec2 mv = choose_move(w, *me, want, 0.95, false);
        a.move_x = mv.x * 0.85;
        a.move_y = mv.y * 0.85;
        return a;
    }

    // C. Incoming enemy hammer: sidestep early and try to meet it with our own.
    if (th.active && th.sev > 0.23) {
        Vec2 bdir = normalize(th.ball_vel, {1.0, 0.0});
        Vec2 perp{-bdir.y, bdir.x};
        Vec2 side = perp;
        double side_score = 0.0;
        for (int k = 0; k < 2; ++k) {
            Vec2 d = (k == 0) ? perp : -perp;
            double s = ground_margin(w, me->pos + d * 2.4) + 0.35 * obstacle_clearance(w, me->pos + d * 2.4);
            if (k == 0 || s > side_score) {
                side_score = s;
                side = d;
            }
        }
        Vec2 away = normalize(me->pos - th.point, -bdir);
        Vec2 want = normalize(side * 1.1 + away * 0.35);
        Vec2 mv = choose_move(w, *me, want, 0.55, false);
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = 0.60;

        double reach = length(me->bp - th.point);
        if (me->stam > 12.0 && th.t > 0.06 && reach < 5.0) {
            Vec2 to = th.point - me->bp;
            Vec2 dv = normalize(to) * clamp_val(9.0 + 2.4 * length(to), 12.0, 28.0) - me->bv;
            double power = clamp_val(length(dv) / (R.whip_max_impulse * (1.0 / R.tick_hz) /
                                                   (R.ball_mass + 0.5 * R.chain_mass)),
                                     0.2, 1.0);
            Vec2 wd = normalize(dv, normalize(to));
            a.whip_x = wd.x;
            a.whip_y = wd.y;
            a.whip_power = power;
            a.stance = 0.80;
            return a;
        }
        if (me->bz < 0.85 && me->stam > 6.0) {
            Vec2 tang = normalize({-bdir.y, bdir.x}, {1.0, 0.0});
            a.whip_x = tang.x;
            a.whip_y = tang.y;
            a.whip_power = 0.45;
        }
        return a;
    }

    // D. Slipping: plant feet, kill the slide, head for clearance.
    if (me->slipping && length(me->vel) > 0.8) {
        a.stance = 1.0;
        Vec2 want = normalize(-me->vel * 0.65 + normalize(home - me->pos, -me->vel) * 0.60);
        Vec2 mv = choose_move(w, *me, want, 1.0, false);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // E. About to walk / slide off the island: last-moment brace & escape.
    Vec2 v1 = me->pos + me->vel * 0.35;
    Vec2 v2 = me->pos + me->vel * 0.55 + normalize(home - me->pos, -me->vel) * 0.65;
    bool pred_off = !on_ground(w, v1) || !on_ground(w, v2) || ground_margin(w, v1) < 0.10;
    if ((my_margin < 0.38 && w.R > 2.4) || pred_off) {
        a.stance = 1.0;
        Vec2 want = normalize(normalize(home - me->pos, -me->vel) * 1.6 + normalize(-me->vel, home - me->pos) * 0.7);
        Vec2 mv = choose_move(w, *me, want, 1.0, false);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // F. Positioning: own the central safe ground.  Stay near home, strafe at
    // hammer range and let opponents come to us; only chase a nearly-dead foe.
    const double desired_dist = endgame ? 4.2 : 5.6;
    Vec2 want{0.0, 0.0};
    Vec2 inward = normalize(home - me->pos, {0.0, 0.0});
    if (foe.p) {
        Vec2 to_foe = foe.p->pos - me->pos;
        double d = foe.dist;
        Vec2 ufoe = normalize(to_foe, {1.0, 0.0});
        // Hold hammer range but keep drifting back to the safe centre.
        want = inward * 0.75;
        if (d < desired_dist - 0.5) {
            want += -ufoe * (desired_dist - d) * 1.3;
        } else if (d < desired_dist + 2.0) {
            Vec2 p1{-ufoe.y, ufoe.x};
            double s1 = ground_margin(w, me->pos + p1 * 2.2) + 0.4 * obstacle_clearance(w, me->pos + p1 * 2.2);
            double s2 = ground_margin(w, me->pos - p1 * 2.2) + 0.4 * obstacle_clearance(w, me->pos - p1 * 2.2);
            want += ((s1 >= s2) ? p1 : -p1) * 1.0;
        } else {
            want += ufoe * std::min(1.3, d - desired_dist - 0.8);
        }
        if (d < 3.0) want += -ufoe * (3.0 - d) * 1.6;
    } else {
        want = home - me->pos;
    }
    // In the tiny final circle, forget kiting: plant on the origin.
    if (w.R < 2.4) {
        want = normalize(home - me->pos, {0.0, 0.0}) * 2.0;
    }
    Vec2 from_home = me->pos - home;
    double home_r = (endgame ? 0.8 : 4.2);
    if (length(from_home) > home_r) {
        want += normalize(home - me->pos) * (length(from_home) - home_r) * 1.3;
    }
    double oc = obstacle_clearance(w, me->pos);
    if (oc < 1.4) want += obstacle_repel(w, me->pos) * (1.4 - oc) * 2.0;
    const double stam = me->stam;
    const bool recovering = stam < 18.0;
    bool will_attack = foe.p && !recovering &&
                       foe.dist < (endgame ? 10.5 : 8.4) &&
                       length(foe.p->pos - me->bp) < 8.6;
    double st = (will_attack ? 0.78 : 0.46);
    if (endgame) st = std::max(st, 0.72);
    if (w.R < 2.4) st = std::max(st, 0.90);
    if (my_margin < 1.5) st = std::max(st, 0.85);
    Vec2 mv = choose_move(w, *me, normalize(want, {0.0, 0.0}), st, false);
    a.move_x = mv.x;
    a.move_y = mv.y;
    a.stance = st;

    // G. Hammer control: burst-fire the hammer at the target with predictive
    // lead, then spend the recovery time kiting and keeping it airborne.
    const double dv_per_power = R.whip_max_impulse * (1.0 / R.tick_hz) / (R.ball_mass + 0.5 * R.chain_mass);
    bool attacking = false;
    if (will_attack) {
        Vec2 aim = foe.p->pos;
        for (int it = 0; it < 2; ++it) {
            double d = length(aim - me->bp);
            double spd = std::max(9.0, length(me->bv));
            double tf = clamp_val(d / (spd + 4.0), 0.04, 0.55);
            aim = foe.p->pos + foe.p->vel * tf;
        }
        Vec2 to = aim - me->bp;
        double d = length(to);
        bool blocked = ball_path_blocked(w, me->bp, aim, 0.85);
        Vec2 vdes = normalize(to, {1.0, 0.0}) * clamp_val(9.0 + 2.2 * d, 12.0, 25.0);
        Vec2 dv = vdes - me->bv;
        double power = clamp_val(length(dv) / dv_per_power, 0.0, 1.0);
        if (blocked) power = std::min(power, 0.38);
        if (stam < 45.0) power = std::min(power, 0.62);
        if (stam < 18.0) power = std::min(power, 0.40);
        // Always add lift when the hammer is low.
        if (me->bz < 0.60) power = std::max(power, 0.45);
        if (power > 0.05) {
            Vec2 wd = normalize(dv, normalize(to));
            double recoil_out = dot(-wd, normalize(me->pos));
            if (my_margin < 1.3 && recoil_out > 0.25) power *= 0.5;
            a.whip_x = wd.x;
            a.whip_y = wd.y;
            a.whip_power = power;
            attacking = true;
        }
    }
    if (!attacking) {
        // Idle lift: let the hammer sink slowly, catch it before it grounds.
        bool lift = false;
        double power = 0.0;
        if (me->bz < 0.40) {
            lift = true;
            power = (me->bz < 0.15) ? 0.62 : 0.52;
        } else if (me->bz < 0.75 && me->bvz < -0.2 && (w.tick % 2 == 0)) {
            lift = true;
            power = 0.45;
        }
        if (lift && stam > 2.0) {
            Vec2 rel = me->bp - me->pos;
            Vec2 tang = normalize({-rel.y, rel.x}, {1.0, 0.0});
            Vec2 wdir = tang;
            Vec2 move_dir = normalize(want, {0.0, 0.0});
            if (foe.p && foe.dist < 8.0) {
                wdir = normalize(foe.p->pos - me->pos, tang);
            } else if (len2(move_dir) > 0.25) {
                double behind = dot(normalize(rel, move_dir), -move_dir);
                if (behind < 0.3 || bdist < 4.6) wdir = -move_dir;
            }
            if (!on_ground(w, me->bp + wdir * 1.5)) wdir = -wdir;
            a.stance = std::max(a.stance, 0.62);
            a.whip_x = wdir.x;
            a.whip_y = wdir.y;
            a.whip_power = power;
        }
    }
    return a;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                rules = Rules::from_json(*rv);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                act = decide(parse_obs(*obs), rules);
            }
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("act");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            r["turn"] = chain_json::Value::make_int(turn);
            r["act"] = act.to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
