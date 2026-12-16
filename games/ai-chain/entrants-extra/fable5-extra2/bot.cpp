// AI Chain Arena bot (C++17, protocol: aae-step-1).
// Strategy: survival-first heuristics (shrink-aware ground planning, void-ball rescue,
// brake-on-slip) + predictive full-power whip attacks on the most vulnerable enemy.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double TAU = 6.28318530717958647692;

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
                if (pl.seat != owner) continue;
                pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                pl.ball_z = b.get_number("z", 0.65);
                pl.ball_vz = b.get_number("vz", 0.0);
                pl.embed_state = b.get_string("embed", "air");
                pl.extract_progress = b.get_number("extract", 0.0);
                pl.chain_wrap.clear();
                if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                    for (const auto& wp : wr->arr_val) {
                        if (wp.is_array() && wp.arr_val.size() >= 2 &&
                            wp.arr_val[0].is_number() && wp.arr_val[1].is_number()) {
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                        }
                    }
                }
                break;
            }
        }
    }
    return v;
}

struct Bot {
    Rules R;
    bool burst = true;
    double dt = 0.05;

    // per-tick scratch
    Obs v;
    const PlayerState* me = nullptr;
    bool danger_near = false;  // enemies/hammers close: keep clear of pillars & walls

    double radius_at(double tf) const {
        double r = v.arena_radius;
        double t = static_cast<double>(v.tick);
        if (tf <= t) return r;
        double hz = std::max(1, R.tick_hz);
        if (t < R.shrink_start_tick) t = std::min(tf, static_cast<double>(R.shrink_start_tick));
        double sd = (R.sudden_death_tick > 0) ? static_cast<double>(R.sudden_death_tick) : 1e18;
        if (tf > t && t < sd) {
            double adv = std::min(tf, sd) - t;
            r = std::max(R.min_radius, r - R.shrink_rate_per_sec * adv / hz);
            t += adv;
        }
        if (tf > t) r -= R.sudden_death_rate_per_sec * (tf - t) / hz;
        return std::max(0.0, r);
    }

    bool on_ground_at(const Vec2& p, double radius) const {
        if (length(p) > radius) return false;
        bool on_island = false;
        for (const auto& pf : v.platforms) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            on_island = true;
        }
        if (!v.platforms.empty() && !on_island) return false;
        for (const auto& pit : v.pits)
            if (platform_signed_dist(pit, p) >= 0.0) return false;
        return true;
    }

    // Positive: roughly how far p is from any lethal boundary (shrunk circle, island edge, pit).
    double margin_at(const Vec2& p, double radius) const {
        double m = radius - length(p);
        double bridge_sd = -1e9;
        double island_sd = v.platforms.empty() ? 1e9 : -1e9;
        for (const auto& pf : v.platforms) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") bridge_sd = std::max(bridge_sd, sd);
            else island_sd = std::max(island_sd, sd);
        }
        double pit_m = 1e9;
        for (const auto& pit : v.pits) pit_m = std::min(pit_m, -platform_signed_dist(pit, p));
        double land = std::max(bridge_sd, std::min(island_sd, pit_m));
        return std::min(m, land);
    }

    // Contact normal if p is pressed against (or within 0.1 of) a pillar/wall.
    bool contact_normal(const Vec2& p, Vec2& nr_out) const {
        double best = 0.35;
        bool found = false;
        for (const auto& pil : v.pillars) {
            Vec2 dd = p - Vec2{pil.x, pil.y};
            double clr = length(dd) - pil.r - R.player_radius;
            if (clr < best) {
                best = clr;
                nr_out = normalize(dd, {1.0, 0.0});
                found = true;
            }
        }
        for (const auto& w : v.walls) {
            Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
            Vec2 dd = p - q;
            double clr = length(dd) - w.r - R.player_radius;
            if (clr < best) {
                best = clr;
                nr_out = normalize(dd, {1.0, 0.0});
                found = true;
            }
        }
        return found;
    }

    // Pushing straight into a wall does nothing: slide along it instead.
    Vec2 wall_slide(const Vec2& d, const Vec2& p) const {
        if (len2(d) < 1e-9) return d;
        Vec2 nr;
        if (!contact_normal(p, nr)) return d;
        double dn_ = dot(d, nr);
        if (dn_ >= -0.05) return d;
        Vec2 tang = d - nr * dn_;
        if (len2(tang) < 1e-6) return tang;  // dead-on push: stall (scored accordingly)
        return normalize(tang) * std::min(1.0, length(d));
    }

    // Short kinematic rollout of our own body to pick a safe move direction.
    Vec2 plan_move(const Vec2& desired, double stance, double pad) const {
        Vec2 dn = (len2(desired) > 1e-9) ? normalize(desired) : Vec2{0.0, 0.0};
        double accel = me->slipping ? R.move_accel_braced * 0.65
                                    : lerp(R.move_accel_light, R.move_accel_braced, stance);
        double drag = me->slipping ? R.slip_drag
                                   : lerp(R.ground_drag_light, R.ground_drag_braced, stance);
        const int H = 24;
        auto eval = [&](const Vec2& d, const Vec2& d2, int& survive_steps, double& final_m) -> double {
            Vec2 pos = me->pos;
            Vec2 vel = me->vel;
            double minm = 1e9;
            survive_steps = H;
            final_m = -1.0;
            for (int k = 1; k <= H; ++k) {
                vel += wall_slide(k <= 12 ? d : d2, pos) * (accel * dt);
                vel = vel * std::max(0.0, 1.0 - drag * dt);
                pos += vel * dt;
                for (const auto& pil : v.pillars) {
                    Vec2 dd = pos - Vec2{pil.x, pil.y};
                    double dl = length(dd);
                    double md = pil.r + R.player_radius;
                    if (dl < md) {
                        Vec2 nr = normalize(dd, {1.0, 0.0});
                        pos = Vec2{pil.x, pil.y} + nr * md;
                        double vn = dot(vel, nr);
                        if (vn < 0.0) vel -= nr * vn;
                    }
                }
                for (const auto& w : v.walls) {
                    Vec2 q = closest_on_segment(pos, {w.x1, w.y1}, {w.x2, w.y2});
                    Vec2 dd = pos - q;
                    double dl = length(dd);
                    double md = w.r + R.player_radius;
                    if (dl < md) {
                        Vec2 nr = normalize(dd, {1.0, 0.0});
                        pos = q + nr * md;
                        double vn = dot(vel, nr);
                        if (vn < 0.0) vel -= nr * vn;
                    }
                }
                double rad = radius_at(v.tick + 1.0 + k) - 0.05;
                double m = margin_at(pos, rad);
                if (danger_near) {
                    double clr = 1e9;
                    for (const auto& pil : v.pillars)
                        clr = std::min(clr, length(pos - Vec2{pil.x, pil.y}) - pil.r - R.player_radius);
                    for (const auto& w : v.walls)
                        clr = std::min(clr, length(pos - closest_on_segment(pos, {w.x1, w.y1}, {w.x2, w.y2})) -
                                                w.r - R.player_radius);
                    if (clr < 1.4) m = std::min(m, m - (1.4 - clr) * 0.8);
                }
                minm = std::min(minm, m);
                final_m = m;
                if (m < 0.02) {
                    survive_steps = k;
                    break;
                }
            }
            return minm;
        };
        double bestScore = -1e18;
        Vec2 best{0.0, 0.0};
        auto consider1 = [&](const Vec2& d, const Vec2& d2) {
            int steps = 0;
            double final_m = -1.0;
            double minm = eval(d, d2, steps, final_m);
            double sc = dot(d, dn) * 1.2 + std::min(minm, 2.6) * 0.8 +
                        clamp_val(final_m, -1.0, 3.0) * 0.5;
            if (minm <= 0.05) {
                // Doomed path: prefer whichever survives the longest.
                sc -= 60.0 - steps * 2.0;
            } else if (minm <= pad) {
                // Transient squeeze (e.g. slipping between a pit and the ring): mild penalty only.
                sc -= (pad - minm) * 6.0;
            }
            if (sc > bestScore) {
                bestScore = sc;
                best = d;
            }
        };
        auto consider = [&](const Vec2& d) {
            consider1(d, d);
            // Sidestep-then-steer variant: escape around walls/pits toward the goal.
            if (len2(dn) > 1e-9 && dot(d, dn) < 0.95) consider1(d, dn);
        };
        if (len2(dn) > 1e-9) consider(dn);
        consider({0.0, 0.0});
        for (int i = 0; i < 16; ++i) {
            double ang = TAU * (static_cast<double>(i) / 16.0);
            consider({std::cos(ang), std::sin(ang)});
        }
        return wall_slide(best, me->pos);
    }

    bool clear_line(const Vec2& a, const Vec2& b, double radius) const {
        double L = length(b - a);
        int steps = std::max(2, static_cast<int>(L / 0.6));
        for (int k = 1; k <= steps; ++k) {
            Vec2 p = a + (b - a) * (static_cast<double>(k) / steps);
            if (!on_ground_at(p, radius)) return false;
        }
        return true;
    }

    // Direction toward goal; detours over bridges when the straight path crosses void/water.
    Vec2 route_to(const Vec2& goal, double radius) const {
        Vec2 direct = normalize(goal - me->pos, {0.0, 0.0});
        if (length(goal - me->pos) < 0.8) return direct;
        if (clear_line(me->pos, goal, radius)) return direct;
        double bestCost = 1e18;
        Vec2 sub{0.0, 0.0};
        bool found = false;
        for (const auto& pf : v.platforms) {
            if (pf.role != "bridge" || pf.kind != "rect") continue;
            Vec2 c{pf.x, pf.y};
            Vec2 u{pf.ux, pf.uy};
            double ext = std::max(0.0, pf.hx - 0.5);
            Vec2 e1 = c + u * ext;
            Vec2 e2 = c - u * ext;
            for (int o = 0; o < 2; ++o) {
                Vec2 nearE = o ? e2 : e1;
                Vec2 farE = o ? e1 : e2;
                double cost = length(nearE - me->pos) + length(farE - goal);
                if (cost < bestCost) {
                    bestCost = cost;
                    sub = (length(nearE - me->pos) > 1.2) ? nearE : farE;
                    found = true;
                }
            }
        }
        if (!found) return direct;
        return normalize(sub - me->pos, direct);
    }

    // Direction of locally increasing safety margin (away from pits, cliffs, shrink ring).
    Vec2 margin_grad(const Vec2& p, double radius) const {
        double e = 0.4;
        double gx = margin_at({p.x + e, p.y}, radius) - margin_at({p.x - e, p.y}, radius);
        double gy = margin_at({p.x, p.y + e}, radius) - margin_at({p.x, p.y - e}, radius);
        Vec2 g{gx, gy};
        if (len2(g) < 1e-9) return {0.0, 0.0};
        return normalize(g);
    }

    double chain_len_h() const {
        double L = 0.0;
        Vec2 prev = me->pos;
        for (const auto& wp : me->chain_wrap) {
            L += length(wp - prev);
            prev = wp;
        }
        L += length(me->ball_pos - prev);
        return L;
    }

    double chain_len3d() const {
        double dz = me->ball_z - R.ball_hand_z;
        return std::hypot(chain_len_h(), dz);
    }

    // Where will the free-flying ball touch z=0?
    Vec2 ball_landing(double& t_out) const {
        double z = std::max(0.0, me->ball_z);
        double vz = me->ball_vz;
        double g = std::max(1.0, R.gravity);
        double t = (vz + std::sqrt(std::max(0.0, vz * vz + 2.0 * g * z))) / g;
        t_out = t;
        return me->ball_pos + me->ball_vel * (t * 0.92);
    }

    Action decide() {
        Action a;
        me = nullptr;
        for (const auto& p : v.players)
            if (p.seat == v.seat) me = &p;
        if (!me || !me->alive) return a;

        double radNow = radius_at(v.tick + 1.0);
        double myMargin = margin_at(me->pos, radNow);
        Vec2 center_dir = (length(me->pos) > 0.3) ? normalize(-me->pos) : Vec2{0.0, 0.0};
        Vec2 chain_dir = normalize((me->chain_wrap.empty() ? me->ball_pos : me->chain_wrap.front()) - me->pos,
                                   {1.0, 0.0});
        bool ball_grounded = on_ground_at(me->ball_pos, radNow);
        double bdist = length(me->ball_pos - me->pos);
        double speed = length(me->vel);

        std::vector<const PlayerState*> foes;
        for (const auto& p : v.players)
            if (p.alive && p.seat != me->seat && p.team != me->team) foes.push_back(&p);

        // Our island is dying soon (shrink/final circle): head for the middle, over bridges if needed.
        bool must_centralize = (margin_at(me->pos, radius_at(v.tick + 110.0)) < 1.3 && length(me->pos) > 1.2) ||
                               (v.tick >= 680 && length(me->pos) > 1.0);

        double foe_dist_min = 1e9;
        danger_near = false;
        for (const auto* foe : foes) {
            foe_dist_min = std::min(foe_dist_min, length(foe->pos - me->pos));
            if (length(foe->pos - me->pos) < 4.5) danger_near = true;
            if (foe->embed_state == "air" && length(foe->ball_pos - me->pos) < 7.5 &&
                length(foe->ball_vel) > 5.0)
                danger_near = true;
        }

        // Centering urge grows near edges and in the endgame.
        Vec2 grad = margin_grad(me->pos, radNow);
        double cw = clamp_val(2.2 - myMargin, 0.0, 2.2) * 0.2;
        if (v.tick > 650) cw += 0.7;

        // Incoming-hammer threat scan (used by several branches).
        const PlayerState* thr = nullptr;
        double thr_tc = 1e9;
        Vec2 thr_c{0.0, 0.0};
        Vec2 thr_relv{0.0, 0.0};
        for (const auto* foe : foes) {
            if (foe->embed_state != "air" || foe->ball_z < -0.3) continue;
            Vec2 rel = foe->ball_pos - me->pos;
            Vec2 relv = foe->ball_vel - me->vel;
            double bs = length(foe->ball_vel);
            // Fast hammer at point-blank range closing on us: count it even off-axis.
            bool point_blank = length(rel) < 1.9 && bs > 7.5 && dot(rel, relv) < 0.0;
            if (bs < 5.0 && !point_blank) continue;
            double a2 = len2(relv);
            if (a2 < 1e-6) continue;
            double tc = -dot(rel, relv) / a2;
            if (!point_blank && (tc < -0.02 || tc > 0.55)) continue;
            Vec2 c = rel + relv * clamp_val(tc, 0.0, 0.55);
            if (!point_blank && length(c) > R.ball_radius + R.player_radius + 0.7) continue;
            double eff_tc = point_blank ? std::min(std::max(tc, 0.05), 0.3) : tc;
            if (eff_tc < thr_tc) {
                thr_tc = eff_tc;
                thr = foe;
                thr_c = (len2(c) > 1e-6) ? c : rel;
                thr_relv = relv;
            }
        }
        bool threat_now = (thr && thr_tc < 0.38);

        // ---- 0. Panic: the ring/edge is about to eat us. Nothing else matters: get inside. ----
        if (myMargin < 0.6 || radNow - length(me->pos) < 0.9) {
            a.stance = me->slipping ? 1.0 : 0.75;
            if (me->embed_state == "air" && me->ball_z < -0.3) a.reel_power = 0.15;
            Vec2 desired = (len2(grad) > 1e-9) ? grad : center_dir;
            Vec2 mv = plan_move(desired, a.stance, 0.1);
            if (len2(mv) < 1e-9) mv = wall_slide(desired, me->pos);
            if (len2(mv) < 1e-9) {
                // Dead-on against a wall: slide toward whichever side points centerward.
                Vec2 perp{-desired.y, desired.x};
                mv = (dot(perp, center_dir) >= 0.0) ? perp : -perp;
            }
            a.move_x = mv.x;
            a.move_y = mv.y;
            return a;
        }

        // ---- 1. Embedded ball: extract when action is near, else park and regenerate. ----
        if (me->embed_state != "air") {
            bool need_ball = foe_dist_min < 11.0 || must_centralize || myMargin < 2.5 ||
                             length(me->ball_pos - me->pos) > R.chain_length - 1.0;
            int foes_close = 0;
            for (const auto* foe : foes)
                if (length(foe->pos - me->pos) < 7.0) ++foes_close;
            if (!threat_now && foes_close >= 2 && me->hp < 55.0) {
                // Ganked while embedded: extraction resets on every hit. Run first, extract later.
                a.stance = 1.0;
                Vec2 rep{0.0, 0.0};
                for (const auto* foe : foes) {
                    double d = std::max(1.0, length(foe->pos - me->pos));
                    if (d < 9.0) rep += normalize(me->pos - foe->pos, {0.0, 0.0}) * (6.0 / d);
                }
                Vec2 desired = normalize(rep + grad * 1.0 + center_dir * 0.4, center_dir);
                Vec2 mv = plan_move(desired, 1.0, 0.35);
                a.move_x = mv.x;
                a.move_y = mv.y;
                return a;
            }
            if (threat_now) {
                // Don't stand still reeling while a hammer bears down: dodge first.
                a.stance = 1.0;
                Vec2 perp = normalize({-thr_relv.y, thr_relv.x}, {1.0, 0.0});
                double side = (dot(perp, thr_c) > 0.0) ? -1.0 : 1.0;
                Vec2 desired = normalize(perp * side + grad * 0.8, perp * side);
                Vec2 mv = plan_move(desired, 1.0, 0.3);
                a.move_x = mv.x;
                a.move_y = mv.y;
                return a;
            }
            // Standing on narrow ground (bridge/ledge) with enemies around: any tap is lethal.
            // Move somewhere wider first if such a spot is reachable, then extract.
            if (need_ball && myMargin < 1.6 && foe_dist_min < 10.0 &&
                margin_at(me->pos + grad * 1.2, radNow) > myMargin + 0.25) {
                a.stance = 1.0;
                Vec2 desired = normalize(grad + center_dir * 0.5, center_dir);
                Vec2 mv = plan_move(desired, 1.0, 0.35);
                a.move_x = mv.x;
                a.move_y = mv.y;
                return a;
            }
            // Extraction pops the ball at ~14 m/s along the chain toward us and beyond:
            // if that would launch it over water, sidestep around the anchor first.
            Vec2 pop_dir = normalize(me->pos - me->ball_pos, {1.0, 0.0});
            bool pop_safe = on_ground_at(me->ball_pos + pop_dir * 5.0, radNow) ||
                            on_ground_at(me->ball_pos + pop_dir * 2.8, radNow);
            if (need_ball && !pop_safe && !must_centralize && myMargin > 1.2 && foe_dist_min > 7.0) {
                a.stance = 0.8;
                Vec2 t1{-pop_dir.y, pop_dir.x};
                Vec2 t2{pop_dir.y, -pop_dir.x};
                Vec2 tt = (margin_at(me->pos + t1 * 1.6, radNow) >=
                           margin_at(me->pos + t2 * 1.6, radNow))
                              ? t1
                              : t2;
                Vec2 mv = plan_move(tt, 0.8, 0.4);
                a.move_x = mv.x;
                a.move_y = mv.y;
                return a;
            }
            if (need_ball) {
                a.stance = 1.0;
                a.reel_power = 1.0;
                Vec2 mv = plan_move(center_dir * 0.6, 1.0, 0.4);
                a.move_x = mv.x;
                a.move_y = mv.y;
            } else {
                a.stance = 0.5;
                Vec2 mv = plan_move(center_dir * 0.4, 0.5, 0.5);
                a.move_x = mv.x;
                a.move_y = mv.y;
            }
            return a;
        }

        double ball_out_speed = dot(me->ball_vel, chain_dir);  // outbound speed along the chain
        double L3 = chain_len3d();

        // ---- 2. Ball dangling over the void: rescue. ----
        if ((!ball_grounded && me->ball_z < -0.05) || me->ball_z < -0.30) {
            a.stance = 1.0;
            double L3 = std::max(0.5, chain_len3d());
            double h_ratio = clamp_val(chain_len_h() / L3, 0.15, 1.0);
            bool taut = L3 >= R.chain_length - 0.25;
            double hang_frac = clamp_val((-me->ball_z - 0.15) / 1.15, 0.0, 1.0);
            double hang = 19.9 * hang_frac * (taut ? 1.0 : 0.45);
            // Our legs can only counter ~24 of force: keep total horizontal pull below that,
            // otherwise the reel itself drags us over the edge. Vertical chains lift cheaply.
            double reel = clamp_val((22.0 - hang) / (R.reel_max_impulse * h_ratio), 0.15, 0.95);
            if (me->slipping || ball_out_speed > 9.0) reel = 0.15;
            if (myMargin < 1.5) reel = std::min(reel, 0.2);  // at the lip ourselves: legs first
            a.reel_power = reel;
            Vec2 desired = normalize(-chain_dir + grad * 0.9, -chain_dir);
            Vec2 mv = plan_move(desired, 1.0, 0.3);
            a.move_x = mv.x;
            a.move_y = mv.y;
            return a;
        }

        // ---- 3. Yank guard: ball screaming outward, chain about to snap taut. Never reel into it. ----
        if (ball_out_speed > 9.0 && L3 > R.chain_length - 1.3) {
            a.stance = 1.0;
            Vec2 desired = normalize(-chain_dir + center_dir * 0.5, -chain_dir);
            Vec2 mv = plan_move(desired, 1.0, 0.3);
            a.move_x = mv.x;
            a.move_y = mv.y;
            return a;
        }

        // ---- 4. Brake when slipping or sliding toward danger. ----
        {
            double radF = radius_at(v.tick + 10.0);
            Vec2 ahead = me->pos + me->vel * 0.45;
            bool danger_ahead = margin_at(ahead, radF) < 1.0;
            if ((me->slipping && (speed > 2.5 || myMargin < 2.0)) || (speed > 5.2 && danger_ahead)) {
                a.stance = 1.0;
                Vec2 desired = normalize(normalize(-me->vel, center_dir) + grad * 1.1, center_dir);
                // Chain anchor: reeling toward a calm ball behind us decelerates us.
                if (me->stance > 0.5 && bdist > 2.5 && ball_grounded && me->ball_z > -0.1 &&
                    length(me->ball_vel) < 6.0 &&
                    dot(chain_dir, normalize(me->vel, {1.0, 0.0})) < -0.45) {
                    a.reel_power = 0.5;
                }
                Vec2 mv = plan_move(desired, 1.0, 0.3);
                a.move_x = mv.x;
                a.move_y = mv.y;
                return a;
            }
        }

        // Ball is going to splash down in the void: catch it early (unless it's about to hit someone).
        {
            double tf = 0.0;
            Vec2 land = ball_landing(tf);
            bool lands_void = !on_ground_at(land, radius_at(v.tick + tf * R.tick_hz + 4.0)) &&
                              !on_ground_at(land * 0.96, radius_at(v.tick + tf * R.tick_hz + 4.0));
            bool about_to_hit = false;
            for (const auto* foe : foes) {
                Vec2 fp = closest_on_segment(foe->pos, me->ball_pos,
                                             me->ball_pos + me->ball_vel * 0.35);
                if (length(foe->pos - fp) < R.ball_radius + R.player_radius + 0.35) about_to_hit = true;
            }
            if (lands_void && !about_to_hit) {
                a.stance = 1.0;
                double bspd = length(me->ball_vel);
                if (ball_out_speed < 2.0 && bspd < 6.0) {
                    a.reel_power = 0.8;  // slow drift: shorten the chain, keep it on our side
                } else if (me->stamina > 8.0 && !me->slipping) {
                    // Fast ball: brake it with a counter-whip. Never reel a fast inbound ball:
                    // that accelerates the flyby straight over the far edge.
                    Vec2 wd = (ball_out_speed < 0.0)
                                  ? normalize(-me->ball_vel, {1.0, 0.0})
                                  : normalize(normalize(me->pos - me->ball_pos, {1.0, 0.0}) +
                                                  normalize(-me->ball_vel, {1.0, 0.0}),
                                              {1.0, 0.0});
                    a.whip_x = wd.x;
                    a.whip_y = wd.y;
                    a.whip_power = 1.0;
                }
                Vec2 desired = normalize(-chain_dir + grad * 0.9, -chain_dir);
                Vec2 mv = plan_move(desired, 1.0, 0.3);
                a.move_x = mv.x;
                a.move_y = mv.y;
                return a;
            }
        }

        // ---- 5. Incoming hammer: brace, dodge, try a clash block. ----
        {
            if (threat_now) {
                a.stance = 1.0;
                Vec2 perp = normalize({-thr_relv.y, thr_relv.x}, {1.0, 0.0});
                double side = (dot(perp, thr_c) > 0.0) ? -1.0 : 1.0;
                Vec2 desired = normalize(perp * side + grad * 0.8, perp * side);
                Vec2 mv = plan_move(desired, 1.0, 0.3);
                a.move_x = mv.x;
                a.move_y = mv.y;
                if (bdist < 3.5 && me->stamina > 10.0 && me->ball_z > -0.2) {
                    Vec2 ip = me->pos + normalize(thr->ball_pos - me->pos, {1.0, 0.0}) * 1.4;
                    Vec2 steer = (ip - me->ball_pos) * 6.0 - me->ball_vel;
                    Vec2 wd = normalize(steer, {1.0, 0.0});
                    a.whip_x = wd.x;
                    a.whip_y = wd.y;
                    a.whip_power = 1.0;
                }
                return a;
            }
        }

        // ---- 6. Pick a target. ----
        const PlayerState* tgt = nullptr;
        double bestsc = -1e18;
        for (const auto* foe : foes) {
            double d = length(foe->pos - me->pos);
            double fm = margin_at(foe->pos, radNow);
            double sc = -d * 0.8 - foe->hp * 0.04;
            sc += clamp_val(2.2 - fm, 0.0, 2.2);
            if (foe->slipping) sc += 1.6;
            if (foe->embed_state != "air") sc += 2.2;
            if (foe->ball_z < -0.2) sc += 1.2;
            if (d > R.chain_length + 2.0 && !clear_line(me->pos, foe->pos, radNow)) sc -= 2.6;
            if (sc > bestsc) {
                bestsc = sc;
                tgt = foe;
            }
        }
        if (!tgt) {
            a.stance = 0.6;
            Vec2 mv = plan_move(center_dir, 0.6, 0.5);
            a.move_x = mv.x;
            a.move_y = mv.y;
            return a;
        }

        double d = length(tgt->pos - me->pos);
        double reach = R.chain_length + R.ball_radius + R.player_radius;

        if (!burst && me->stamina > 55.0) burst = true;
        if (burst && me->stamina < 10.0) burst = false;

        // ---- 6b. Low HP & outnumbered: evade, survive to a better placement. ----
        bool finisher_shot = (d < reach + 0.5 && tgt->hp < 28.0);
        if (me->hp < 35.0 && foes.size() >= 2 && !finisher_shot && v.tick < 680) {
            a.stance = 0.75;
            Vec2 rep{0.0, 0.0};
            for (const auto* foe : foes) {
                double fd = std::max(1.0, length(foe->pos - me->pos));
                if (fd < 11.0) rep += normalize(me->pos - foe->pos, {0.0, 0.0}) * (7.0 / fd);
            }
            double edge_need = clamp_val(3.6 - myMargin, 0.0, 3.0) * 0.9;
            Vec2 desired = normalize(rep + grad * edge_need + center_dir * 0.3, center_dir);
            Vec2 mv = plan_move(desired, 0.75, 0.4);
            a.move_x = mv.x;
            a.move_y = mv.y;
            // Keep the hammer in hand while fleeing (block-ready, no ground embeds).
            if (bdist > 2.4 && ball_out_speed < 7.0) a.reel_power = 0.4;
            return a;
        }

        double tgtMargin = margin_at(tgt->pos, radNow);
        bool must_attack = (tgt->hp < 24.0) || (tgtMargin < 1.1) || tgt->embed_state != "air" ||
                           tgt->slipping;
        bool in_range = d < reach + 1.2;
        bool can_whip = me->stamina > 6.0 && !me->slipping;

        // ---- 7. Attack. ----
        if (in_range && can_whip && (burst || must_attack)) {
            double bs = length(me->ball_vel);
            double s_eff = clamp_val(bs + 7.0, 10.0, 22.0);
            Vec2 to_t0 = tgt->pos - me->ball_pos;
            double t_hit = clamp_val(length(to_t0) / s_eff, 0.0, 0.5);
            Vec2 pred = tgt->pos + tgt->vel * (t_hit * 0.85);
            Vec2 to_pred = pred - me->ball_pos;
            double dist_bt = length(to_pred);
            Vec2 u = normalize(to_pred, {1.0, 0.0});
            double va = dot(me->ball_vel, u);                 // closing speed along aim line
            double lateral = length(me->ball_vel - u * va);   // off-line speed to correct
            double v_imp = clamp_val(10.0 + dist_bt * 2.0, 11.0, 19.5);
            // A miss beyond the target would drop our ball into the void: throw shorter & softer.
            Vec2 beyond = pred + u * 2.2;
            if (!on_ground_at(beyond, radNow)) {
                if (dist_bt > 4.6) {
                    v_imp = 0.0;  // too risky from this far
                } else {
                    v_imp = std::min(v_imp, 13.0);
                }
            }
            Vec2 vdes = u * v_imp;
            Vec2 steer = vdes - me->ball_vel;
            Vec2 wd = normalize(steer, {1.0, 0.0});
            bool runway_ok = (L3 < R.chain_length - 0.45) || (ball_out_speed < 2.0);
            bool need_push = (va < v_imp && dist_bt > 1.1) || (lateral > 2.5);
            double pw = (v_imp > 1.0 && runway_ok && need_push) ? 1.0 : 0.0;
            // Never out-pull our own grip: a self-inflicted slip mid-brawl is lethal.
            double next_stance = std::min(1.0, me->stance + R.stance_change_rate_per_sec * dt);
            double grip_next = lerp(R.grip_light, R.grip_braced, next_stance);
            pw = std::min(pw, grip_next * 0.9 / std::max(1.0, R.whip_max_impulse));
            if (pw > 0.0 && margin_at(me->pos - wd * 1.6, radNow) < 0.7) pw = std::min(pw, 0.45);
            if (pw > 0.0 && margin_at(me->pos - wd * 0.9, radNow) < 0.35) pw = 0.0;
            if (pw > 0.0) {
                a.whip_x = wd.x;
                a.whip_y = wd.y;
                a.whip_power = pw;
                a.stance = (myMargin < 2.0) ? 1.0 : 0.85;
            } else {
                a.stance = 0.85;
            }
            Vec2 desired;
            if (must_centralize) {
                desired = route_to({0.0, 0.0}, radNow);
            } else if (d > 5.4) {
                desired = normalize(tgt->pos - me->pos);
            } else if (d < 3.0) {
                desired = normalize(me->pos - tgt->pos);
            } else {
                Vec2 t = normalize(tgt->pos - me->pos);
                Vec2 p1{-t.y, t.x};
                Vec2 p2{t.y, -t.x};
                desired = (margin_at(me->pos + p1 * 1.6, radNow) >=
                           margin_at(me->pos + p2 * 1.6, radNow))
                              ? p1
                              : p2;
            }
            if (!must_centralize) {
                double edge_need = clamp_val(4.2 - myMargin, 0.0, 3.0) * (foe_dist_min < 7.0 ? 0.9 : 0.4);
                desired = normalize(desired + grad * edge_need + center_dir * cw, desired);
            }
            Vec2 mv = plan_move(desired, a.stance, 0.35);
            a.move_x = mv.x;
            a.move_y = mv.y;
            return a;
        }

        // ---- 8. Loose cannon: our ball is flying fast with no one to hit; damp it down. ----
        {
            double bs = length(me->ball_vel);
            if (bs > 8.5 && me->stamina > 12.0 && !me->slipping) {
                Vec2 wd = normalize(-me->ball_vel, {1.0, 0.0});
                a.whip_x = wd.x;
                a.whip_y = wd.y;
                a.whip_power = clamp_val((bs - 6.0) / 6.0, 0.3, 1.0);
                a.stance = 0.9;
                Vec2 desired0 = must_centralize ? route_to({0.0, 0.0}, radNow) : center_dir * 0.5;
                Vec2 mv0 = plan_move(desired0, 0.9, 0.35);
                a.move_x = mv0.x;
                a.move_y = mv0.y;
                return a;
            }
        }

        // ---- 9. Approach / recover / manage the ball. ----
        Vec2 desired;
        if (must_centralize) {
            desired = route_to({0.0, 0.0}, radNow);
        } else if (d > 5.0) {
            desired = route_to(tgt->pos, radNow);
        } else if (!burst) {
            desired = normalize(me->pos - tgt->pos);  // kite while regenerating
        } else {
            Vec2 t = normalize(tgt->pos - me->pos);
            desired = Vec2{-t.y, t.x};
        }
        if (!must_centralize) {
            double edge_need = clamp_val(4.2 - myMargin, 0.0, 3.0) * (foe_dist_min < 7.0 ? 0.9 : 0.4);
            desired = normalize(desired + grad * edge_need + center_dir * cw, center_dir);
        }

        double stanceT = (foe_dist_min < 9.0) ? 0.55 : 0.4;
        if (v.tick >= 680) stanceT = std::max(stanceT, 0.8);  // final circle: stay braced
        bool reel_dir_safe = margin_at(me->pos + chain_dir * 1.2, radNow) > 0.6;
        bool ball_calm = ball_out_speed < 7.0;
        bool embed_risk = foe_dist_min < 12.5 && bdist > R.embed_min_dist - 0.2 &&
                          length(me->ball_vel) < R.ground_embed_speed + 0.8 &&
                          me->ball_z < 0.35 && me->ball_vz < 0.5 && ball_grounded;
        if (bdist > R.chain_length * 0.85 && ball_calm) {
            a.reel_power = reel_dir_safe ? 0.55 : 0.25;
            stanceT = 0.65;
        } else if (ball_calm && foe_dist_min < 9.0 && bdist > 3.4) {
            // Enemies near: keep the hammer at hand (block-ready, no ground parking).
            a.reel_power = reel_dir_safe ? 0.45 : 0.25;
            stanceT = 0.6;
        } else if (ball_calm && bdist > 1.8 &&
                   radius_at(v.tick + 30.0) - length(me->ball_pos) < 1.0) {
            // Ball lying near the crumbling shrink ring: bring it home before it hangs.
            a.reel_power = reel_dir_safe ? 0.6 : 0.3;
            stanceT = 0.7;
        } else if (embed_risk) {
            a.reel_power = reel_dir_safe ? 0.35 : 0.2;
            stanceT = std::max(stanceT, 0.55);
        } else if (L3 > R.chain_length - 0.7 && speed > 1.5) {
            a.reel_power = 0.3;
            stanceT = std::max(stanceT, 0.55);
        }
        a.stance = stanceT;
        Vec2 mv = plan_move(desired, stanceT, 0.4);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }
};

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Bot bot;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                bot.R = Rules::from_json(*rv);
            if (bot.R.tick_hz > 0) bot.dt = 1.0 / bot.R.tick_hz;
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                bot.v = parse_obs(*obs);
                act = bot.decide();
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
