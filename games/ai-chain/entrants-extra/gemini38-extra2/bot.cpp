// AI Chain Arena Bot - Championship Architecture v8 (MiniMax-Counter Edition)
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>
#include <algorithm>

#include "engine.hpp"

using namespace chain;

namespace {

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
    }
    return v;
}

// Exact signed distance to ground boundary: >0 is safe ground, <0 is void/pit.
double get_ground_margin(const Obs& v, const Vec2& p) {
    double m_outer = v.arena_radius - length(p);
    double m_pit_safe = 1e9;
    for (const auto& h : v.pits) {
        m_pit_safe = std::min(m_pit_safe, -platform_signed_dist(h, p));
    }
    if (!v.platforms.empty()) {
        double m_island = -1e9;
        double m_bridge = -1e9;
        for (const auto& pf : v.platforms) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") {
                m_bridge = std::max(m_bridge, sd);
            } else {
                m_island = std::max(m_island, sd);
            }
        }
        double m_ground = std::max(m_bridge, std::min(m_island, m_pit_safe));
        return std::min(m_outer, m_ground);
    }
    return std::min(m_outer, m_pit_safe);
}

// Clearance to nearest obstacle (pillar or wall capsule)
double get_obstacle_dist(const Obs& v, const Vec2& p) {
    double min_d = 1e9;
    for (const auto& pil : v.pillars) {
        double d = length(p - Vec2{pil.x, pil.y}) - pil.r;
        min_d = std::min(min_d, d);
    }
    for (const auto& w : v.walls) {
        double d = length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) - w.r;
        min_d = std::min(min_d, d);
    }
    return min_d;
}

// Check line of sight (free of pillars and walls)
bool line_of_sight(const Obs& v, const Vec2& a, const Vec2& b, double clear_radius) {
    for (const auto& pil : v.pillars) {
        Vec2 c = {pil.x, pil.y};
        Vec2 closest = closest_on_segment(c, a, b);
        if (length(c - closest) < pil.r + clear_radius) return false;
    }
    for (const auto& w : v.walls) {
        if (segment_segment_dist(a, b, {w.x1, w.y1}, {w.x2, w.y2}) < w.r + clear_radius) return false;
    }
    return true;
}

// Closest point on any obstacle
Vec2 get_closest_obstacle_point(const Obs& v, const Vec2& p, double& out_dist) {
    out_dist = 1e9;
    Vec2 best_pt = p;
    for (const auto& pil : v.pillars) {
        Vec2 c = {pil.x, pil.y};
        Vec2 dir = normalize(p - c, {1.0, 0.0});
        Vec2 pt = c + dir * pil.r;
        double d = length(p - pt);
        if (d < out_dist) {
            out_dist = d;
            best_pt = pt;
        }
    }
    for (const auto& w : v.walls) {
        Vec2 seg_pt = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 dir = normalize(p - seg_pt, {1.0, 0.0});
        Vec2 pt = seg_pt + dir * w.r;
        double d = length(p - pt);
        if (d < out_dist) {
            out_dist = d;
            best_pt = pt;
        }
    }
    return best_pt;
}

// Unit vector pointing toward the nearest hazard (cliff or pit) from point p
Vec2 get_hazard_direction(const Obs& v, const Vec2& p) {
    const double eps = 0.15;
    double gm0 = get_ground_margin(v, p);
    double gmx = get_ground_margin(v, {p.x + eps, p.y});
    double gmy = get_ground_margin(v, {p.x, p.y + eps});
    Vec2 grad = {(gmx - gm0) / eps, (gmy - gm0) / eps};
    if (len2(grad) < 1e-6) return normalize(p, {1.0, 0.0});
    return normalize(-grad, normalize(p, {1.0, 0.0}));
}

// Waypoint router: bypasses blocking walls and pillars
Vec2 navigate_path(const Obs& v, const Rules& rules, const Vec2& from, const Vec2& to) {
    double req_clear = rules.player_radius + 0.20;
    double min_block_dist = 1e9;
    Vec2 best_waypoint = to;
    bool blocked = false;

    for (const auto& w : v.walls) {
        Vec2 w1 = {w.x1, w.y1};
        Vec2 w2 = {w.x2, w.y2};
        double d = segment_segment_dist(from, to, w1, w2);
        if (d < w.r + req_clear) {
            Vec2 mid = (w1 + w2) * 0.5;
            double d_from = length(mid - from);
            if (d_from < min_block_dist) {
                Vec2 w_dir = normalize(w2 - w1, {1.0, 0.0});
                Vec2 wp1 = w1 - w_dir * (w.r + req_clear + 0.3);
                Vec2 wp2 = w2 + w_dir * (w.r + req_clear + 0.3);

                double gm1 = get_ground_margin(v, wp1);
                double gm2 = get_ground_margin(v, wp2);

                double cost1 = (gm1 < 0.35) ? 1e9 : (length(wp1 - from) + length(to - wp1));
                double cost2 = (gm2 < 0.35) ? 1e9 : (length(wp2 - from) + length(to - wp2));

                if (cost1 < 1e8 || cost2 < 1e8) {
                    min_block_dist = d_from;
                    best_waypoint = (cost1 <= cost2) ? wp1 : wp2;
                    blocked = true;
                }
            }
        }
    }

    for (const auto& pil : v.pillars) {
        Vec2 c = {pil.x, pil.y};
        Vec2 closest = closest_on_segment(c, from, to);
        double d = length(c - closest);
        if (d < pil.r + req_clear) {
            double d_from = length(c - from);
            if (d_from < min_block_dist) {
                Vec2 perp = normalize({-(to.y - from.y), to.x - from.x}, {0.0, 1.0});
                Vec2 wp1 = c + perp * (pil.r + req_clear + 0.3);
                Vec2 wp2 = c - perp * (pil.r + req_clear + 0.3);

                double gm1 = get_ground_margin(v, wp1);
                double gm2 = get_ground_margin(v, wp2);

                double cost1 = (gm1 < 0.35) ? 1e9 : (length(wp1 - from) + length(to - wp1));
                double cost2 = (gm2 < 0.35) ? 1e9 : (length(wp2 - from) + length(to - wp2));

                if (cost1 < 1e8 || cost2 < 1e8) {
                    min_block_dist = d_from;
                    best_waypoint = (cost1 <= cost2) ? wp1 : wp2;
                    blocked = true;
                }
            }
        }
    }

    if (blocked) {
        return normalize(best_waypoint - from, normalize(to - from));
    }
    return normalize(to - from, {0.0, 0.0});
}

// Check if there is water / void between cur_pos and (0,0)
bool needs_bridge(const Obs& v, const Vec2& cur_pos) {
    if (length(cur_pos) <= 4.0) return false;
    const int checks = 6;
    for (int i = 1; i < checks; ++i) {
        double t = static_cast<double>(i) / checks;
        Vec2 pt = cur_pos * (1.0 - t);
        if (get_ground_margin(v, pt) < 0.15) return true;
    }
    return false;
}

// Check if point is on a bridge platform
bool is_on_bridge(const Obs& v, const Vec2& p) {
    for (const auto& pf : v.platforms) {
        if (pf.role == "bridge" && point_on_platform(p, pf)) return true;
    }
    return false;
}

// Intermediate navigation target to reach the central island via bridges
Vec2 get_bridge_navigation_target(const Obs& v, const Vec2& cur_pos) {
    const Platform* best_bridge = nullptr;
    Vec2 best_outer = {0.0, 0.0};
    Vec2 best_inner = {0.0, 0.0};
    double min_d = 1e9;

    for (const auto& pf : v.platforms) {
        if (pf.role != "bridge") continue;
        Vec2 e1 = {pf.x + pf.ux * pf.hx, pf.y + pf.uy * pf.hx};
        Vec2 e2 = {pf.x - pf.ux * pf.hx, pf.y - pf.uy * pf.hx};
        Vec2 outer = (len2(e1) > len2(e2)) ? e1 : e2;
        Vec2 inner = (len2(e1) > len2(e2)) ? e2 : e1;
        double d = length(cur_pos - outer);
        if (d < min_d) {
            min_d = d;
            best_bridge = &pf;
            best_outer = outer;
            best_inner = inner;
        }
    }

    if (!best_bridge || min_d > 9.0) {
        return {0.0, 0.0};
    }

    double d_outer = length(cur_pos - best_outer);
    if (d_outer > 1.0 && point_on_platform(cur_pos, *best_bridge) == false) {
        return best_outer;
    } else {
        return best_inner;
    }
}

// Robust trajectory evaluator & candidate movement selector
Vec2 choose_movement(const Obs& v, const Rules& rules, const PlayerState& me,
                     const Vec2& desired_dir, double target_stance) {
    std::vector<Vec2> candidates;
    candidates.push_back({0.0, 0.0});
    if (len2(me.vel) > 0.3) {
        candidates.push_back(normalize(-me.vel));
    }
    if (len2(desired_dir) > 0.01) {
        candidates.push_back(normalize(desired_dir));
    }
    candidates.push_back(normalize(-me.pos, {0.0, 0.0}));

    for (int i = 0; i < 24; ++i) {
        double ang = 6.28318530717958647692 * (static_cast<double>(i) / 24.0);
        candidates.push_back({std::cos(ang), std::sin(ang)});
    }

    const double dt = 1.0 / static_cast<double>(rules.tick_hz);
    const int sim_steps = 8;
    Vec2 best_move = {0.0, 0.0};
    double best_score = -1e12;

    for (const auto& c : candidates) {
        Vec2 cur_pos = me.pos;
        Vec2 cur_vel = me.vel;
        double cur_stance = me.stance;

        double min_gm = 1e9;
        double min_ob = 1e9;

        for (int s = 0; s < sim_steps; ++s) {
            cur_stance = clamp_val(cur_stance + clamp_val(target_stance - cur_stance, -0.2, 0.2), 0.0, 1.0);
            double accel = me.slipping ? (rules.move_accel_braced * 0.65)
                                       : lerp(rules.move_accel_light, rules.move_accel_braced, cur_stance);
            double drag = me.slipping ? rules.slip_drag
                                      : lerp(rules.ground_drag_light, rules.ground_drag_braced, cur_stance);
            cur_vel += c * (accel * dt);
            cur_vel = cur_vel * std::max(0.0, 1.0 - drag * dt);
            cur_pos += cur_vel * dt;

            double gm = get_ground_margin(v, cur_pos);
            double ob = get_obstacle_dist(v, cur_pos);
            min_gm = std::min(min_gm, gm);
            min_ob = std::min(min_ob, ob);
        }

        double score = 0.0;
        if (min_gm <= 0.0) {
            score = -1e7 + min_gm * 1000.0;
        } else {
            if (min_gm < 0.45) {
                score -= (0.45 - min_gm) * 800.0;
            } else {
                score += std::min(2.5, min_gm) * 20.0;
            }

            if (min_ob < 0.70) {
                score -= (0.70 - min_ob) * 120.0;
            }

            // Ring shrinkage & center dominance
            double center_dist = length(cur_pos);
            double safe_r = std::max(0.5, std::min(2.8, (v.arena_radius - 2.5) * 0.45));
            if (center_dist > safe_r) {
                double center_w = 14.0 + (v.tick / 100.0) * 7.0;
                score -= (center_dist - safe_r) * center_w;
            }

            // Tactical intent
            if (len2(desired_dir) > 0.01) {
                score += dot(c, normalize(desired_dir)) * 35.0;
            }

            // Speed control in danger
            if ((min_gm < 1.2 || me.slipping) && len2(me.vel) > 1.0) {
                score -= dot(c, normalize(me.vel)) * 35.0;
            }
        }

        if (score > best_score) {
            best_score = score;
            best_move = c;
        }
    }

    return best_move;
}

Action decide(const Obs& v, const Rules& rules) {
    Action a;
    const PlayerState* me = nullptr;
    for (const auto& p : v.players)
        if (p.seat == v.seat) { me = &p; break; }
    if (!me || !me->alive) return a;

    double my_gm = get_ground_margin(v, me->pos);
    bool edge_danger = (my_gm < 1.2) || (length(me->pos) > v.arena_radius - 1.5);
    bool high_speed = length(me->vel) > 4.2;
    double bdist = length(me->ball_pos - me->pos);

    // 1. Embedded State Handling
    if (me->embed_state != "air") {
        if (my_gm < 0.0) {
            a.stance = 0.0;
            a.reel_power = 1.0;
            a.whip_power = 0.0;
            return a;
        }
        a.stance = 1.0;
        if (me->stance >= 0.55 && !me->slipping) {
            a.reel_power = 1.0;
        } else {
            a.reel_power = 0.0;
        }
        a.whip_power = 0.0;
        Vec2 nav_target = needs_bridge(v, me->pos) ? get_bridge_navigation_target(v, me->pos) : Vec2{0.0, 0.0};
        Vec2 nav_center = navigate_path(v, rules, me->pos, nav_target);
        Vec2 mv = choose_movement(v, rules, *me, nav_center, 1.0);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // 2. Void-Ball Hazard Rescue
    bool ball_over_ground = (get_ground_margin(v, me->ball_pos) >= 0.0);
    bool ball_void_drop = (!ball_over_ground && me->ball_z < -0.10) || (me->ball_z < -0.28) ||
                          (!ball_over_ground && me->ball_z < 0.20 && me->ball_vz < -1.2);

    if (ball_void_drop) {
        a.stance = 1.0;
        Vec2 away_dir = normalize(me->pos - me->ball_pos, normalize(-me->pos));
        Vec2 mv = choose_movement(v, rules, *me, away_dir, 1.0);
        a.move_x = mv.x;
        a.move_y = mv.y;

        // CRITICAL: Engine requires reel_power > 0.1 to lift a sunken ball!
        // Setting reel_power = 0 when slipping causes hanging weight (19.9N) to drag player into abyss.
        // 0.22 reel_power guarantees upward guidance (+4.2m/s) without exceeding grip.
        double grip_est = lerp(rules.grip_light, rules.grip_braced, std::min(1.0, me->stance + 0.20));
        double safe_reel = clamp_val((grip_est - 26.0) / std::max(1.0, rules.reel_max_impulse), 0.22, 0.40);
        if (edge_danger || me->slipping) safe_reel = 0.22;
        a.reel_power = safe_reel;
        a.whip_power = 0.0;
        return a;
    }

    // 2b. Safe Bridge Transit (Never whip on narrow bridges, tuck ball close, walk to mainland)
    bool crossing_bridge = needs_bridge(v, me->pos) || is_on_bridge(v, me->pos);
    if (crossing_bridge) {
        a.stance = 1.0;
        a.whip_power = 0.0;
        if (bdist > 2.2 && !me->slipping) {
            a.reel_power = 0.32;
        } else {
            a.reel_power = 0.0;
        }
        Vec2 bridge_target = get_bridge_navigation_target(v, me->pos);
        Vec2 desired_move = navigate_path(v, rules, me->pos, bridge_target);
        Vec2 mv = choose_movement(v, rules, *me, desired_move, 1.0);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // 3. Taut Chain Snap / High Speed Damping Prevention
    Vec2 ball_rel_pos = me->ball_pos - me->pos;
    Vec2 ball_rel_vel = me->ball_vel - me->vel;
    double outward_speed = dot(ball_rel_vel, normalize(ball_rel_pos, {1.0, 0.0}));

    bool needs_taut_brake = (bdist > 3.2 && outward_speed > 7.0) ||
                            (bdist > 4.2 && outward_speed > 4.5) ||
                            (bdist > 5.0 && outward_speed > 2.5);

    if (needs_taut_brake) {
        a.stance = 1.0;
        Vec2 pull_dir = normalize(me->ball_pos - me->pos);
        if (get_ground_margin(v, me->pos + pull_dir * 0.8) >= 0.4 && !me->slipping) {
            a.reel_power = clamp_val(outward_speed / 13.0, 0.35, 0.60);
        } else {
            a.reel_power = 0.20;
        }
        a.whip_power = 0.0;
        Vec2 brake_dir = normalize(-me->vel * 0.85 - me->pos * 0.35, normalize(-me->pos));
        Vec2 mv = choose_movement(v, rules, *me, brake_dir, 1.0);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    if (me->slipping || high_speed) {
        a.stance = 1.0;
        a.reel_power = 0.0;
        a.whip_power = 0.0;
        Vec2 brake_dir = normalize(-me->vel * 0.85 - me->pos * 0.35, normalize(-me->pos));
        Vec2 mv = choose_movement(v, rules, *me, brake_dir, 1.0);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // 4. Tactical Threat Detection: High-Speed Ball Dodge & Anti-Wall-Crush
    Vec2 incoming_dodge = {0.0, 0.0};
    bool incoming_threat = false;

    for (const auto& p : v.players) {
        if (p.seat == me->seat || p.team == me->team || !p.alive) continue;
        if (p.embed_state != "air") continue;
        double bspeed = length(p.ball_vel);
        if (bspeed < 6.0) continue;

        Vec2 to_me = me->pos - p.ball_pos;
        double dist_to_ball = length(to_me);
        double closing_speed = dot(p.ball_vel, normalize(to_me, {1.0, 0.0}));
        if (closing_speed < 5.0) continue;

        double t_impact = dist_to_ball / closing_speed;
        if (t_impact > 0.50) continue;

        Vec2 b_future = p.ball_pos + p.ball_vel * (t_impact + 0.08);
        Vec2 closest_pt = closest_on_segment(me->pos, p.ball_pos, b_future);
        double miss_dist = length(me->pos - closest_pt);
        if (miss_dist < 1.85) {
            incoming_threat = true;
            Vec2 away = me->pos - closest_pt;
            Vec2 lat = (len2(away) > 1e-4) ? normalize(away) : normalize({-p.ball_vel.y, p.ball_vel.x});
            double gm_pos = get_ground_margin(v, me->pos + lat * 1.4);
            double gm_neg = get_ground_margin(v, me->pos - lat * 1.4);
            double d_pos = length(me->pos + lat * 1.4);
            double d_neg = length(me->pos - lat * 1.4);
            if (gm_pos >= 0.45 && gm_neg >= 0.45) {
                // Both directions safe: prefer dodging towards center (never back toward cliff!)
                incoming_dodge = (d_pos <= d_neg) ? lat : -lat;
            } else {
                incoming_dodge = (gm_pos >= gm_neg) ? lat : -lat;
            }
            break;
        }
    }

    // Anti-Wall-Crush check
    double obs_dist = 0.0;
    Vec2 obs_pt = get_closest_obstacle_point(v, me->pos, obs_dist);
    bool wall_crush_danger = false;
    Vec2 wall_escape_dir = {0.0, 0.0};

    if (obs_dist < 1.4) {
        Vec2 to_obs = normalize(obs_pt - me->pos, {1.0, 0.0});
        for (const auto& p : v.players) {
            if (p.seat == me->seat || p.team == me->team || !p.alive) continue;
            Vec2 to_foe = p.pos - me->pos;
            if (length(to_foe) < 4.5 && dot(normalize(to_foe), to_obs) < -0.3) {
                wall_crush_danger = true;
                Vec2 tangent = normalize({-to_obs.y, to_obs.x});
                double gm1 = get_ground_margin(v, me->pos + tangent * 1.5);
                double gm2 = get_ground_margin(v, me->pos - tangent * 1.5);
                double d1 = length(me->pos + tangent * 1.5);
                double d2 = length(me->pos - tangent * 1.5);
                if (gm1 >= 0.45 && gm2 >= 0.45) {
                    wall_escape_dir = (d1 <= d2) ? tangent : -tangent;
                } else {
                    wall_escape_dir = (gm1 >= gm2) ? tangent : -tangent;
                }
                break;
            }
        }
    }

    // 5. Tactical Foes Selection
    const PlayerState* target_foe = nullptr;
    double best_foe_score = -1e9;
    for (const auto& p : v.players) {
        if (p.seat == me->seat || p.team == me->team || !p.alive) continue;
        double d = length(p.pos - me->pos);
        double foe_gm = get_ground_margin(v, p.pos);

        double sc = -d * 1.0 + (100.0 - p.hp) * 0.12;
        if (foe_gm < 1.5) sc += 6.0;
        if (p.slipping) sc += 7.0;
        if (d <= rules.chain_length + 1.2) sc += 5.0;

        bool los = line_of_sight(v, me->ball_pos, p.pos, rules.ball_radius + 0.05);
        if (los) sc += 4.0;

        double foe_obs_d = 0.0;
        get_closest_obstacle_point(v, p.pos, foe_obs_d);
        if (foe_obs_d < 1.6) sc += 5.0;

        if (sc > best_foe_score) {
            best_foe_score = sc;
            target_foe = &p;
        }
    }

    // 6. Navigation: Dodge / Anti-Wall / Bridge / Island / Center Navigation
    Vec2 desired_move = {0.0, 0.0};
    if (v.tick > 650) {
        // Sudden death ring collapse: hold center (0,0) with absolute priority
        desired_move = navigate_path(v, rules, me->pos, {0.0, 0.0});
    } else if (incoming_threat) {
        desired_move = incoming_dodge;
    } else if (wall_crush_danger) {
        desired_move = wall_escape_dir;
    } else if (needs_bridge(v, me->pos)) {
        Vec2 bridge_target = get_bridge_navigation_target(v, me->pos);
        desired_move = navigate_path(v, rules, me->pos, bridge_target);
    } else if (edge_danger) {
        desired_move = navigate_path(v, rules, me->pos, {0.0, 0.0});
    } else if (target_foe) {
        Vec2 d = target_foe->pos - me->pos;
        double dist = length(d);
        if (dist > 5.0) {
            desired_move = navigate_path(v, rules, me->pos, target_foe->pos);
        } else if (dist < 3.8) {
            desired_move = navigate_path(v, rules, me->pos, me->pos - d);
        } else {
            Vec2 to_center = navigate_path(v, rules, me->pos, {0.0, 0.0});
            desired_move = to_center * 0.75 + normalize({-d.y, d.x}) * 0.45;
        }
    } else {
        if (length(me->pos) > 1.8) desired_move = navigate_path(v, rules, me->pos, {0.0, 0.0});
    }

    double target_stance = (edge_danger || incoming_threat || wall_crush_danger || v.tick > 600) ? 1.0 : 0.85;
    Vec2 mv = choose_movement(v, rules, *me, desired_move, target_stance);
    a.move_x = mv.x;
    a.move_y = mv.y;
    a.stance = target_stance;

    // 7. Offense: Strike Foe
    if (target_foe && me->stamina >= 16.0 && !edge_danger) {
        double d = length(target_foe->pos - me->pos);
        if (d <= rules.chain_length + 1.6) {
            // Slingshot momentum check: if ball is too far and stationary, reel it in to coil momentum
            if (bdist > 4.5 && length(me->ball_vel) < 4.0 && me->stamina >= 25.0) {
                a.reel_power = 0.60;
                a.whip_power = 0.0;
                a.stance = 0.95;
                return a;
            }

            double v_est = std::max(10.0, length(me->ball_vel));
            double lead_time = clamp_val(length(target_foe->pos - me->ball_pos) / v_est, 0.05, 0.28);
            Vec2 pred_foe = target_foe->pos + target_foe->vel * lead_time;

            double foe_obs_d = 0.0;
            Vec2 obs_pt_f = get_closest_obstacle_point(v, pred_foe, foe_obs_d);
            Vec2 strike_aim;
            if (v.tick > 650) {
                // Sudden death ring collapse: smash foes outward into the collapsing abyss
                Vec2 outward = normalize(pred_foe, {1.0, 0.0});
                strike_aim = pred_foe - outward * 0.40;
            } else if (foe_obs_d < 1.6) {
                Vec2 push_into_obs = normalize(obs_pt_f - pred_foe, {1.0, 0.0});
                strike_aim = pred_foe - push_into_obs * 0.35;
            } else {
                Vec2 hazard_dir = get_hazard_direction(v, pred_foe);
                strike_aim = pred_foe - hazard_dir * 0.35;
            }

            Vec2 needed_dir = strike_aim - me->ball_pos;
            Vec2 w = normalize(needed_dir - me->ball_vel * 0.20, normalize(needed_dir));

            Vec2 recoil_check = me->pos - w * 1.1;
            if (get_ground_margin(v, recoil_check) >= 0.5) {
                a.whip_x = w.x;
                a.whip_y = w.y;
                double cur_grip = lerp(rules.grip_light, rules.grip_braced, me->stance);
                a.whip_power = clamp_val(cur_grip / 72.0, 0.60, 0.92);
                a.reel_power = 0.0;
                a.stance = 0.95;
                return a;
            }
        }
    }

    // 8. Anti-Embed Float & Keep Airborne Maintenance
    // Rule 5: embed == "ground" ONLY triggers when no whip and no reel this tick and v < 5!
    bool ball_ground_threat = (me->embed_state == "air" && me->ball_z < 0.22 && bdist >= 2.4 &&
                               length(me->ball_vel) < 5.5 && !edge_danger);

    if (ball_ground_threat && me->stamina >= 10.0) {
        // Micro-reel to physically prohibit ground-embed per Rule 5, and give upward lift!
        a.reel_power = 0.25;
        a.whip_power = 0.0;
        a.stance = 0.88;
        return a;
    }

    // 9. Slack Reeling & Upward Float Maintenance
    if (bdist > rules.chain_length * 0.72 && length(me->ball_vel) < 3.2 &&
        me->stamina >= 20.0 && !me->slipping && !edge_danger) {
        a.reel_power = 0.45;
        a.whip_power = 0.0;
        a.stance = 0.90;
    } else if (me->ball_z < 0.24 && me->ball_vz < 0.1 && me->stamina >= 25.0 && !edge_danger) {
        Vec2 rel = me->ball_pos - me->pos;
        Vec2 tang = normalize({-rel.y, rel.x}, {1.0, 0.0});
        a.whip_x = tang.x;
        a.whip_y = tang.y;
        a.whip_power = 0.42;
        a.reel_power = 0.0;
        a.stance = 0.88;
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
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) act = decide(parse_obs(*obs), rules);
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
