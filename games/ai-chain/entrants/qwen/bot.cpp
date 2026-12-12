// AI Chain Arena bot (C++17, protocol aae-step-1).
// Strategy: survive first (ground-margin aware movement, stance/grip management),
// keep the ball airborne as a shield, strike with lead prediction, prefer targets
// near hazards, rescue void balls, extract embeds, camp origin in the final circle.
#include <cmath>
#include <iostream>
#include <string>
#include <vector>
#include <algorithm>

#include "engine.hpp"

using namespace chain;

namespace {

struct Obs {
    int seat = 0;
    int tick = 0;
    double arena_radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PlayerState> players;
};

Obs parse_obs(const chain_json::Value& o) {
    Obs v;
    v.seat = static_cast<int>(o.get_int("seat", 0));
    v.tick = static_cast<int>(o.get_int("tick", 0));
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

// ---- geometry helpers (mirror engine semantics) ----

double ground_margin(const Obs& v, const Vec2& p) {
    double m_outer = v.arena_radius - length(p);
    double m_pit_safe = 1e9;
    for (const auto& h : v.pits) m_pit_safe = std::min(m_pit_safe, -platform_signed_dist(h, p));
    if (!v.platforms.empty()) {
        double m_island = -1e9, m_bridge = -1e9;
        for (const auto& pf : v.platforms) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") m_bridge = std::max(m_bridge, sd);
            else m_island = std::max(m_island, sd);
        }
        double m_ground = std::max(m_bridge, std::min(m_island, m_pit_safe));
        return std::min(m_outer, m_ground);
    }
    return std::min(m_outer, m_pit_safe);
}

double obstacle_clearance(const Obs& v, const Vec2& p, double rad) {
    double best = 1e9;
    for (const auto& pil : v.pillars)
        best = std::min(best, length(p - Vec2{pil.x, pil.y}) - (pil.r + rad));
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        best = std::min(best, length(p - q) - (w.r + rad));
    }
    return best;
}

// direction of steepest safety at probe distance
Vec2 safest_dir(const Obs& v, const Vec2& p, double probe) {
    Vec2 best = {0.0, 0.0};
    double best_sc = -1e18;
    for (int i = 0; i < 16; ++i) {
        double ang = 6.283185307179586 * (i / 16.0);
        Vec2 d = {std::cos(ang), std::sin(ang)};
        Vec2 q = p + d * probe;
        double sc = ground_margin(v, q) + std::min(0.0, obstacle_clearance(v, q, 0.82)) * 2.0;
        if (sc > best_sc) { best_sc = sc; best = d; }
    }
    return best;
}

// push away from nearby obstacles (wall-crush risk); zero when far from all
Vec2 obstacle_repulsion(const Obs& v, const Vec2& p) {
    Vec2 rep = {0.0, 0.0};
    for (const auto& pil : v.pillars) {
        Vec2 d = p - Vec2{pil.x, pil.y};
        double dist = length(d);
        double reach = pil.r + 0.82 + 1.4;
        if (dist < reach) rep += normalize(d) * ((reach - dist) / reach);
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 d = p - q;
        double dist = length(d);
        double reach = w.r + 0.82 + 1.4;
        if (dist < reach) rep += normalize(d) * ((reach - dist) / reach);
    }
    return rep;
}

// ---- movement: candidate directions with velocity lookahead ----

Vec2 pick_move(const Obs& v, const PlayerState& me, const Vec2& goal, double stance_next) {
    double accel = me.slipping ? 24.0 * 0.65 : lerp(30.0, 24.0, stance_next);
    double drag = me.slipping ? 0.65 : lerp(4.2, 10.5, stance_next);
    Vec2 g = normalize(goal, {0.0, 0.0});
    bool have_goal = len2(goal) > 1e-6;
    Vec2 best = {0.0, 0.0};
    double best_sc = -1e18;
    bool any_feasible = false;
    for (int i = 0; i < 25; ++i) {
        Vec2 d = {0.0, 0.0};
        if (i < 24) {
            double ang = 6.283185307179586 * (i / 24.0);
            d = {std::cos(ang), std::sin(ang)};
        }
        Vec2 p = me.pos, vel = me.vel;
        double min_m = 1e9, min_obs = 1e9, end_m = 0.0;
        for (int k = 0; k < 6; ++k) {
            vel += d * (accel * 0.1);
            vel = vel * std::max(0.0, 1.0 - drag * 0.1);
            p += vel * 0.1;
            double m = ground_margin(v, p);
            min_m = std::min(min_m, m);
            min_obs = std::min(min_obs, obstacle_clearance(v, p, 0.82));
            end_m = m;
        }
        bool feasible = min_m > 0.25 && min_obs > 0.1;
        double sc;
        if (feasible) {
            any_feasible = true;
            sc = (have_goal ? dot(d, g) * 2.2 : 0.0) + min_m * 0.45 + end_m * 0.15 + std::min(min_obs, 1.5) * 0.4;
            if (min_obs < 0.45) sc -= (0.45 - min_obs) * 2.0;  // don't linger near crushable obstacles
            if (!have_goal) sc += -length(vel) * 0.05;
        } else {
            sc = -100.0 + min_m * 2.0 + std::min(min_obs, 0.0) * 4.0;
        }
        if (sc > best_sc) { best_sc = sc; best = d; }
    }
    (void)any_feasible;
    return best;
}

// ---- persistent bits ----
int g_guard_side = 1;
int g_post_extract = 0;   // vulnerable window right after hauling the ball out

struct Threat {
    const PlayerState* foe = nullptr;
    double t = 1e9;
    Vec2 ball_vel;
    Vec2 ball_pos;
};

Threat find_incoming(const Obs& v, const PlayerState& me) {
    Threat th;
    for (const auto& e : v.players) {
        if (e.seat == me.seat || e.team == me.team || !e.alive) continue;
        if (e.embed_state != "air" || e.ball_z < -0.6) continue;
        double sp2 = len2(e.ball_vel);
        if (sp2 < 25.0) continue;
        Vec2 rel = me.pos - e.ball_pos;
        double t = dot(rel, e.ball_vel) / sp2;
        if (t < -0.05 || t > 0.65) continue;
        Vec2 closest = e.ball_pos + e.ball_vel * std::max(0.0, t);
        double miss = length(me.pos + me.vel * std::max(0.0, t) - closest);
        if (miss < 2.1 && t < th.t) {
            th.foe = &e;
            th.t = std::max(0.0, t);
            th.ball_vel = e.ball_vel;
            th.ball_pos = e.ball_pos;
        }
    }
    return th;
}

const PlayerState* pick_target(const Obs& v, const PlayerState& me) {
    const PlayerState* best = nullptr;
    double best_sc = -1e18;
    for (const auto& e : v.players) {
        if (e.seat == me.seat || e.team == me.team || !e.alive) continue;
        double dist = length(e.pos - me.pos);
        double gm = ground_margin(v, e.pos);
        double oc = obstacle_clearance(v, e.pos, 0.82);
        double sc = -dist * 0.6;
        if (gm < 2.2) sc += (2.2 - gm) * 3.0;
        if (oc < 1.2) sc += (1.2 - oc) * 2.2;
        sc += (100.0 - e.hp) * 0.06;
        if (e.slipping) sc += 2.0;
        if (e.embed_state != "air") sc += 2.5;
        if (dist > 9.5) sc -= (dist - 9.5) * 2.0;
        if (sc > best_sc) { best_sc = sc; best = &e; }
    }
    return best;
}

Action decide(const Obs& v, const Rules& rules) {
    Action a;
    const PlayerState* me = nullptr;
    for (const auto& p : v.players)
        if (p.seat == v.seat) { me = &p; break; }
    if (!me || !me->alive) return a;

    const double dt = 1.0 / std::max(1, rules.tick_hz);
    double max_ds = rules.stance_change_rate_per_sec * dt;
    double stance_next = clamp_val(me->stance + max_ds, 0.0, 1.0);  // max ramp per tick
    double speed = length(me->vel);
    double my_margin = ground_margin(v, me->pos);
    bool final_circle = v.tick >= rules.sudden_death_tick || v.arena_radius < 5.0;
    if (me->embed_state != "air") g_post_extract = 8;
    else if (g_post_extract > 0) --g_post_extract;

    // ---------- embedded ball: brace & extract (needs stamina to finish) ----------
    if (me->embed_state != "air") {
        a.stance = 1.0;
        // Once pulling, keep reeling: releasing resets progress. Only gate the START
        // on enough stamina to finish the 8-tick burst (cost ~8.8) without hitting 0.
        if (me->extract_progress > 0.02) a.reel_power = 1.0;
        else a.reel_power = (me->stamina >= 11.0) ? 1.0 : 0.0;
        Vec2 g = safest_dir(v, me->pos, 1.8);
        if (my_margin < 2.5 || length(me->pos) > 5.5)
            g = normalize(g + normalize(-me->pos, {0.0, 0.0}) * 1.3);
        else g = {0.0, 0.0};
        Vec2 rep = obstacle_repulsion(v, me->pos);
        if (len2(rep) > 1e-6) g = normalize(g * 0.5 + normalize(rep) * 1.4);
        Vec2 mv = pick_move(v, *me, g, 1.0);
        a.move_x = mv.x; a.move_y = mv.y;
        return a;
    }

    // ---------- void ball rescue ----------
    double ball_margin = ground_margin(v, me->ball_pos);
    bool ball_over_void = ball_margin < 0.0;
    bool deep = me->ball_z < -0.10;
    bool sinking = ball_over_void && (me->ball_z < 0.55 || me->ball_vz < -1.5);
    if (deep || sinking) {
        a.stance = 1.0;
        Vec2 away = normalize(me->pos - me->ball_pos, normalize(-me->pos, {1.0, 0.0}));
        double cw = length(me->pos) > 5.0 ? 1.0 : 0.4;
        Vec2 g = away + normalize(-me->pos, {0.0, 0.0}) * cw;
        Vec2 mv = pick_move(v, *me, g, 1.0);
        a.move_x = mv.x; a.move_y = mv.y;
        if (me->ball_z > 0.15 && ball_over_void) {
            // still above deck: whip it back toward me (recoil pushes me inland)
            Vec2 w = normalize(me->pos - me->ball_pos, away);
            a.whip_x = w.x; a.whip_y = w.y;
            a.whip_power = 0.8;
            a.stance = 0.9;
        } else {
            double hang = 0.0;
            if (me->ball_z < -0.15) {
                double frac = clamp_val((-me->ball_z - 0.15) / 1.15, 0.0, 1.0);
                hang = (0.95 + 0.65 * 0.45) * 16.0 * frac;
            }
            double grip_next = lerp(15.0, 100.0, stance_next);
            double p = (grip_next - hang - 10.0) / 85.0;
            a.reel_power = clamp_val(p, 0.3, 0.8);
        }
        return a;
    }

    // ---------- threat & target ----------
    Threat th = find_incoming(v, *me);
    const PlayerState* target = pick_target(v, *me);
    double tdist = target ? length(target->pos - me->pos) : 1e9;

    // ---------- movement goal ----------
    Vec2 goal = {0.0, 0.0};
    double move_stance = 0.3;
    bool urgent = false;

    if (me->slipping || speed > 5.5) {
        Vec2 safe = safest_dir(v, me->pos, 2.2);
        goal = safe * 1.3 - me->vel * 0.22;
        move_stance = 1.0;
        urgent = true;
    } else if (th.foe) {
        // dodge perpendicular to incoming ball, toward safer side (center + clear of obstacles)
        Vec2 bv = normalize(th.ball_vel);
        Vec2 p1 = {-bv.y, bv.x}, p2 = {bv.y, -bv.x};
        Vec2 inward = normalize(-me->pos, {0.0, 0.0});
        auto side_sc = [&](const Vec2& s) {
            Vec2 q = me->pos + s * 2.0;
            return ground_margin(v, q) + obstacle_clearance(v, q, 0.82) * 0.8 + dot(s, inward) * 0.6;
        };
        Vec2 side = (side_sc(p1) >= side_sc(p2)) ? p1 : p2;
        goal = side * 1.5 + normalize(me->pos - th.ball_pos) * 0.4;
        move_stance = 0.4;
        urgent = true;
    } else if (target) {
        Vec2 d = target->pos - me->pos;
        Vec2 away = normalize(-d);
        double back_margin = ground_margin(v, me->pos + away * 2.6);
        double back_obs = obstacle_clearance(v, me->pos + away * 2.0, 0.82);
        if (tdist < 4.2) {
            goal = away;
        } else if (tdist > 7.0 && !final_circle) {
            goal = normalize(d);
        } else {
            Vec2 p1 = normalize(Vec2{-d.y, d.x});
            Vec2 p2 = -p1;
            double m1 = ground_margin(v, me->pos + p1 * 2.2);
            double m2 = ground_margin(v, me->pos + p2 * 2.2);
            if (std::abs(m1 - m2) < 0.4) {
                if (g_guard_side < 0) std::swap(m1, m2);
            }
            Vec2 side = (m1 >= m2) ? p1 : p2;
            g_guard_side = (dot(side, p1) > 0) ? 1 : -1;
            goal = side;
            if (back_margin < 2.0 || back_obs < 0.6) goal = normalize(goal + away * 1.2);
        }
        if (my_margin < 1.6) goal = normalize(goal + safest_dir(v, me->pos, 2.0) * 1.5);
        move_stance = 0.35;
    } else {
        goal = safest_dir(v, me->pos, 2.0);
        move_stance = 0.4;
    }

    if (final_circle && !urgent) {
        // camp near origin (guaranteed ground), keep a little offset from exact center
        Vec2 camp = normalize(-me->pos, {0.0, 0.0});
        if (length(me->pos) > 1.2) goal = normalize(goal * 0.4 + camp * 1.2);
        else goal = goal * 0.3;
    }
    // Stay in the safe central region: never linger on outer islands / near the rim,
    // where any solid hit knocks us into the void. Don't chase targets out to the edge.
    if (!urgent) {
        double home_r = std::min(v.arena_radius - 2.3, me->hp < 35.0 ? 5.0 : 6.3);
        double my_r = length(me->pos);
        if (my_r > home_r) {
            Vec2 inward = normalize(-me->pos, {0.0, 0.0});
            goal = normalize(goal * 0.25 + inward * 1.6);
            move_stance = std::max(move_stance, 0.45);
        }
    }
    if (my_margin < 1.0 && !urgent) {
        goal = normalize(goal + safest_dir(v, me->pos, 1.8) * 2.0);
        move_stance = std::max(move_stance, 0.6);
    }
    // Repel from nearby obstacles so we don't get hammer-crushed against them.
    // Strong only when an enemy can actually crush us (incoming ball or close foe).
    {
        bool threatened = th.foe || (target && tdist < 6.5);
        Vec2 rep = obstacle_repulsion(v, me->pos);
        if (len2(rep) > 1e-6) {
            double w = threatened ? 1.2 : 0.35;
            goal = normalize(goal * 0.7 + normalize(rep) * w);
        }
    }

    // ---------- ball action ----------
    double grip_next = lerp(15.0, 100.0, stance_next);
    double whip_cap = clamp_val((grip_next - 5.0) / 72.0, 0.0, 1.0);
    double bd = length(me->ball_pos - me->pos);
    Vec2 ball_dir = normalize(me->ball_pos - me->pos, {1.0, 0.0});
    double ball_out = dot(me->ball_vel, ball_dir);  // >0: ball flying away from me
    double ahead_margin = ground_margin(v, me->pos + ball_dir * 2.2);

    // Chain near taut & ball dragging me toward danger: brace, whip ball back, retreat.
    if (bd > rules.chain_length - 0.7 && ball_out > 3.5 && (ahead_margin < 1.6 || my_margin < 1.6)) {
        a.stance = 1.0;
        Vec2 w = normalize(me->pos - me->ball_pos);
        a.whip_x = w.x; a.whip_y = w.y;
        a.whip_power = std::min(0.9, whip_cap);
        Vec2 g = normalize(-ball_dir * 1.4 + safest_dir(v, me->pos, 2.0));
        Vec2 mv = pick_move(v, *me, g, 1.0);
        a.move_x = mv.x; a.move_y = mv.y;
        return a;
    }

    if (th.foe) {
        // intercept: put my ball in the incoming ball's path
        double tc = clamp_val(th.t * 0.55, 0.08, 0.4);
        Vec2 aim = th.ball_pos + th.ball_vel * tc;
        Vec2 w = normalize(aim - me->ball_pos - me->ball_vel * 0.15);
        a.whip_x = w.x; a.whip_y = w.y;
        a.whip_power = std::min(1.0, whip_cap);
        a.stance = 0.9;
    } else if (target && tdist < 6.8 && bd < 5.2 && me->stamina > 25.0 && g_post_extract == 0 &&
               my_margin > (me->hp < 35.0 ? 2.6 : 1.8) && me->ball_z > -0.25) {
        // attack with lead, only from safe footing and with the ball close enough
        // that it reaches the target before the chain goes taut.
        Vec2 away = normalize(me->pos - target->pos);
        double back_margin = ground_margin(v, me->pos + away * 2.4);
        if (back_margin > 1.2) {
            Vec2 aim = target->pos;
            double bs = std::max(10.0, length(me->ball_vel));
            for (int it = 0; it < 3; ++it) {
                double tf = length(aim - me->ball_pos) / bs;
                aim = target->pos + target->vel * tf;
                bs = std::max(12.0, length(me->ball_vel) + 10.0);
            }
            Vec2 w = normalize(aim - me->ball_pos - me->ball_vel * 0.22);
            double pw = me->stamina > 60.0 ? 1.0 : 0.8;
            pw = std::min(pw, whip_cap);
            a.whip_x = w.x; a.whip_y = w.y;
            a.whip_power = pw;
            a.stance = 0.9;
            goal = normalize(goal + normalize(target->pos - me->pos) * 0.3);
        }
    }

    if (a.whip_power <= 0.01) {
        // guard / recovery: keep the ball close, airborne and moving.
        if (bd > 3.6) {
            // ball drifted far: haul it back toward me (recoil pushes me away from it)
            Vec2 w = normalize(me->pos - me->ball_pos);
            double pw = (me->ball_z < 0.5 ? 0.75 : 0.6);
            if (me->stamina < 18.0) pw = 0.0;
            a.whip_x = w.x; a.whip_y = w.y;
            a.whip_power = std::min(pw, whip_cap);
            a.stance = 0.85;
            // step away from the ball so the return doesn't drag us toward its side
            goal = normalize(goal * 0.5 - ball_dir * 0.8);
        } else {
            // Guard: hover the ball on the threat side, airborne. Keep a stamina reserve.
            Vec2 gdir = target ? normalize(target->pos - me->pos) : safest_dir(v, me->pos, 2.0);
            Vec2 want = me->pos + gdir * 2.3;
            Vec2 err = want - me->ball_pos;
            double pw = 0.0;
            if (me->ball_z < 0.75 || me->ball_vz < -1.5) pw = 0.6;
            else if (length(err) > 1.1) pw = 0.38;
            if (me->stamina < 16.0) pw *= 0.4;
            if (g_post_extract > 0) pw = std::min(pw, 0.3);
            pw = std::min(pw, whip_cap);
            if (pw > 0.02) {
                Vec2 w = normalize(err * 1.5 - me->ball_vel * 0.45, gdir);
                a.whip_x = w.x; a.whip_y = w.y;
                a.whip_power = pw;
                a.stance = 0.8;
            } else {
                a.stance = 0.6;
            }
        }
    }

    // stance for pure movement when not whipping/reeling
    if (a.whip_power <= 0.01 && a.reel_power <= 0.01) {
        a.stance = me->slipping ? 1.0 : move_stance;
    }
    Vec2 mv = pick_move(v, *me, goal, a.stance);
    a.move_x = mv.x; a.move_y = mv.y;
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