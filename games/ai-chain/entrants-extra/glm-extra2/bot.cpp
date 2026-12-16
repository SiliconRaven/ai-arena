// AI Chain Arena bot (C++17, protocol aae-step-1).
// Strategy: safety-first movement (forward simulation of every candidate move against the live
// arena geometry), keep the hammer alive and close, aimed straight whips at the nearest / most
// exposed enemy, braced stance whenever anything can go wrong, end-game control of the origin.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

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
    auto read_plat = [&](const char* key, std::vector<Platform>& out, const char* role) {
        const auto* a = o.find(key);
        if (!a || !a->is_array()) return;
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            out.push_back({pv.get_string("kind", "circle"), pv.get_string("role", role),
                           pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                           pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
        }
    };
    read_plat("platforms", v.platforms, "island");
    read_plat("pits", v.pits, "pit");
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
                        if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() &&
                            wp.arr_val[1].is_number())
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                    }
                }
                break;
            }
        }
    }
    return v;
}

// ---------------------------------------------------------------- geometry helpers
// Distance to the nearest "not ground" (negative when off ground). Mirrors Engine::ground_margin.
double margin(const Obs& v, const Vec2& p) {
    double m_outer = v.arena_radius - length(p);
    double m_pit = 1e9;
    for (const auto& h : v.pits) m_pit = std::min(m_pit, -platform_signed_dist(h, p));
    if (!v.platforms.empty()) {
        double m_island = -1e9, m_bridge = -1e9;
        for (const auto& pf : v.platforms) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") m_bridge = std::max(m_bridge, sd);
            else m_island = std::max(m_island, sd);
        }
        return std::min(m_outer, std::max(m_bridge, std::min(m_island, m_pit)));
    }
    return std::min(m_outer, m_pit);
}

bool on_ground(const Obs& v, const Vec2& p) { return margin(v, p) >= 0.0; }

std::vector<Vec2> g_bodies;  // alive enemy bodies (for the movement simulator)

// Push a body (radius 0.82) out of pillars / walls / other bodies.
Vec2 push_out(const Obs& v, Vec2 p) {
    const double R = 0.82;
    for (int it = 0; it < 2; ++it) {
        for (const auto& pil : v.pillars) {
            Vec2 c{pil.x, pil.y};
            double d = length(p - c), m = pil.r + R;
            if (d < m && d > 1e-6) p = c + (p - c) * (m / d);
        }
        for (const auto& w : v.walls) {
            Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
            double d = length(p - q), m = w.r + R;
            if (d < m && d > 1e-6) p = q + (p - q) * (m / d);
        }
        for (const auto& b : g_bodies) {
            double d = length(p - b), m = 2.0 * R;
            if (d < m && d > 1e-6) p = b + (p - b) * (m / d);
        }
    }
    return p;
}

// Can a hammer (radius 0.8) fly from a to b without hitting a pillar / wall?
bool ball_path_clear(const Obs& v, const Vec2& a, const Vec2& b) {
    for (const auto& pil : v.pillars) {
        Vec2 q = closest_on_segment({pil.x, pil.y}, a, b);
        if (length(q - Vec2{pil.x, pil.y}) < pil.r + 0.8) return false;
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(a, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 q2 = closest_on_segment(q, a, b);
        if (length(q - q2) < w.r + 0.8) return false;
    }
    return true;
}

struct Sim {
    double minm = 1e9;
    double endm = 0.0;
    Vec2 end{0.0, 0.0};
};

// Forward-simulate body motion for `steps` ticks (no collisions with other bodies).
Sim sim_move(const Obs& v, Vec2 p, Vec2 vel, Vec2 mv, double stance, int slip_ticks, Vec2 ext_acc,
             int steps, double shrink_rate) {
    Sim s;
    s.minm = margin(v, p);
    for (int i = 0; i < steps; ++i) {
        bool slip = i < slip_ticks;
        double accel = slip ? 24.0 * 0.65 : lerp(30.0, 24.0, stance);
        double drag = slip ? 0.65 : lerp(4.2, 10.5, stance);
        vel += mv * (accel * 0.05) + ext_acc * 0.05;
        vel = vel * std::max(0.0, 1.0 - drag * 0.05);
        p += vel * 0.05;
        Vec2 q = push_out(v, p);
        if (len2(q - p) > 1e-12) {
            Vec2 n = normalize(q - p, {1.0, 0.0});
            double vn = dot(vel, n);
            if (vn < 0.0) vel = vel - n * vn;  // slide along the obstacle
            p = q;
        }
        s.minm = std::min(s.minm, margin(v, p) - shrink_rate * (i + 1) * 0.05);
    }
    s.end = p;
    s.endm = margin(v, p) - shrink_rate * steps * 0.05;
    return s;
}

const double DT = 0.05;
bool g_stuck = false;

// Pick the safest move that still makes progress toward `desired`.
Vec2 choose_move(const Obs& v, const Vec2& pos, const Vec2& vel, double stance, int slip_ticks,
                 const Vec2& desired, double desired_w, Vec2 ext_acc, double* out_minm, double shrink_rate) {
    if (g_stuck) desired_w = 0.0;
    auto score = [&](const Vec2& c, Sim& s) {
        double sc = 10.0 * std::min(s.minm, 1.5) + 0.6 * std::min(s.endm, 4.0) + desired_w * dot(c, desired) +
                    desired_w * 2.0 * dot(s.end - pos, desired);
        if (s.minm < 0.45) sc -= 12.0 * (0.45 - s.minm);
        if (len2(c) > 1e-9 && dot(s.end - pos, c) < 0.12) sc -= 5.0;  // blocked by an obstacle
        return sc;
    };
    Vec2 best{0.0, 0.0};
    double best_sc = -1e18;
    Sim bs;
    for (int i = 0; i <= 16; ++i) {
        Vec2 c = (i == 16) ? Vec2{0.0, 0.0}
                           : Vec2{std::cos(6.283185307179586 * i / 16.0), std::sin(6.283185307179586 * i / 16.0)};
        Sim s = sim_move(v, pos, vel, c, stance, slip_ticks, ext_acc, 12, shrink_rate);
        double sc = score(c, s);
        if (g_stuck && len2(c) > 1e-9) sc += 3.0 * length(s.end - pos);
        if (len2(c) < 1e-9) sc -= 0.05;  // slight preference for moving
        if (sc > best_sc) { best_sc = sc; best = c; bs = s; }
    }
    if (out_minm) *out_minm = bs.minm;
    return best;
}

// Direction toward the most open ground around us.
Vec2 safest_dir(const Obs& v, const Vec2& pos, double radius) {
    Vec2 best = normalize(-pos, {1.0, 0.0});
    double best_m = -1e9;
    for (int i = 0; i < 16; ++i) {
        double ang = 6.283185307179586 * i / 16.0;
        Vec2 c{std::cos(ang), std::sin(ang)};
        Vec2 p2 = push_out(v, pos + c * radius);
        double m = std::min(margin(v, p2), margin(v, pos + c * radius * 0.5));
        m += 0.15 * dot(c, normalize(-pos, {1.0, 0.0}));
        if (m > best_m) { best_m = m; best = c; }
    }
    return best;
}

// When the direct way inward is blocked (small outer island), find a walkable direction that gets us
// closer to the origin within a few metres (i.e. the bridge), instead of pacing in place.
bool find_inward_exit(const Obs& v, const Vec2& pos, Vec2& out) {
    double my_r = length(pos);
    double best = my_r - 0.6;
    bool found = false;
    for (int i = 0; i < 32; ++i) {
        double ang = 6.283185307179586 * i / 32.0;
        Vec2 c{std::cos(ang), std::sin(ang)};
        Vec2 p3 = push_out(v, pos + c * 3.0), p45 = push_out(v, pos + c * 4.5);
        if (margin(v, p3) < 0.3 || margin(v, pos + c * 1.5) < 0.3) continue;
        double r = std::min(length(p3), length(p45));
        if (r < best) { best = r; out = c; found = true; }
    }
    return found;
}

Action decide(const Obs& v, const Rules& rules) {
    Action a;
    const PlayerState* me = nullptr;
    for (const auto& p : v.players)
        if (p.seat == v.seat) { me = &p; break; }
    if (!me || !me->alive) return a;

    const Vec2 pos = me->pos, vel = me->vel;
    const double m_now = margin(v, pos);
    const int slip_ticks = me->slipping ? 6 : 0;
    const double chain_len = rules.chain_length;
    const Vec2 to_origin = normalize(-pos, {1.0, 0.0});
    double shrink_rate = 0.0;
    if (rules.sudden_death_tick > 0 && v.tick >= rules.sudden_death_tick) shrink_rate = rules.sudden_death_rate_per_sec;
    else if (v.tick >= rules.shrink_start_tick && v.arena_radius > rules.min_radius + 1e-6) shrink_rate = rules.shrink_rate_per_sec;
    else if (v.tick + 60 >= rules.shrink_start_tick) shrink_rate = 0.5 * rules.shrink_rate_per_sec;

    // Stuck detector (pressed against a wall/pillar while trying to move)
    static Vec2 hist[10];
    static int hist_n = 0, hist_i = 0;
    Vec2 ref = hist_n > 0 ? hist[hist_i] : pos;
    double moved = length(pos - ref);
    hist[hist_i] = pos;
    hist_i = (hist_i + 1) % 10;
    if (hist_n < 10) ++hist_n;
    g_stuck = hist_n >= 10 && moved < 0.3;

    // Enemies
    std::vector<const PlayerState*> foes;
    for (const auto& p : v.players)
        if (p.alive && p.team != me->team && p.seat != me->seat) foes.push_back(&p);

    const PlayerState* foe = nullptr;
    double foe_d = 1e9;
    for (const auto* f : foes) {
        double d = length(f->pos - pos);
        double fm = margin(v, f->pos);
        double sc = d - (fm < 1.5 ? 2.0 : 0.0) - (f->slipping ? 1.0 : 0.0);
        if (me->embed_state == "air" && d < chain_len + 2.5 && !ball_path_clear(v, me->ball_pos, f->pos)) sc += 3.0;
        if (sc < foe_d) { foe_d = sc; foe = f; }
    }
    double foe_dist = foe ? length(foe->pos - pos) : 1e9;

    // Incoming hammer threat: enemy ball flying at us
    bool incoming = false;
    Vec2 dodge{0.0, 0.0};
    for (const auto* f : foes) {
        if (f->embed_state != "air" || f->ball_z < -0.65) continue;
        Vec2 rel = pos - f->ball_pos;
        double d = length(rel);
        if (d > 8.0) continue;
        Vec2 n = rel / std::max(d, 1e-6);
        double closing = dot(f->ball_vel, n);
        if (closing < 3.0) continue;
        double perp = std::abs(cross2(f->ball_vel, n)) / std::max(length(f->ball_vel), 1e-6) * d;
        if (perp < 1.4) {
            incoming = true;
            Vec2 side{-n.y, n.x};
            if (dot(side, to_origin) < 0.0) side = -side;
            dodge = dodge + side;
        }
    }

    g_bodies.clear();
    for (const auto* f : foes) g_bodies.push_back(f->pos);

    // Coasting prediction (what happens if we just stand)
    Sim coast = sim_move(v, pos, vel, {0.0, 0.0}, std::max(me->stance, 0.8), slip_ticks, {0.0, 0.0}, 10, shrink_rate);
    bool danger = m_now < 1.2 || coast.minm < 0.8 || me->slipping;
    bool endgame = v.arena_radius < 7.0 || v.tick > 560;
    const double my_r = length(pos), foe_r = foe ? length(foe->pos) : 0.0;
    double desired_stance = 1.0;

    Vec2 move{0.0, 0.0};
    Vec2 desired = to_origin;
    double desired_w = 1.0;

    // ---- 1. Embedded hammer: brace and extract (or grapple if it is far and toward open ground)
    if (me->embed_state != "air") {
        a.stance = 1.0;
        a.reel_power = 1.0;
        desired = danger ? safest_dir(v, pos, 2.5) : to_origin;
        if (incoming) desired = safest_dir(v, pos, 2.5) + dodge;
        move = choose_move(v, pos, vel, 1.0, slip_ticks, desired, 1.0, {0.0, 0.0}, nullptr, shrink_rate);
        a.move_x = move.x;
        a.move_y = move.y;
        return a;
    }

    // ---- 2. Hammer falling into the void / heading there: brace, step back, moderate reel
    const Vec2 bp = me->ball_pos, bv = me->ball_vel;
    const double ball_d = length(bp - pos);
    Vec2 chain_dir = me->chain_wrap.empty() ? normalize(bp - pos, {1.0, 0.0})
                                            : normalize(me->chain_wrap[0] - pos, bp - pos);
    // Anything returned below: never let a slow hammer rest on the ground far away (it would embed and
    // extraction slows our movement to 25% for 0.4 s+ while enemies are close).
    auto finish = [&](Action& act) {
        if (act.reel_power <= 0.01 && act.whip_power <= 0.01 && ball_d > 2.3 && length(bv) < 5.0 && me->ball_z < 0.12) {
            act.reel_power = 0.35;
        }
        return act;
    };
    bool ball_void = (!on_ground(v, bp) && me->ball_z < 0.35) || me->ball_z < -0.1 ||
                     (!on_ground(v, bp + bv * 0.3) && me->ball_z < 0.5 && length(bv) > 3.0) ||
                     (!on_ground(v, bp + bv * 0.6) && me->ball_z < 0.9 && length(bv) > 6.0) ||
                     (!on_ground(v, bp + bv * 0.9) && length(bv) > 9.0 && ball_d > 4.0) ||
                     (!on_ground(v, bp + bv * 0.4) && ball_d > 3.5 && dot(bv, bp - pos) > 0.0);
    if (ball_void) {
        a.stance = 1.0;
        Vec2 safe = safest_dir(v, pos, 2.5);
        bool toward_ok = margin(v, push_out(v, pos + chain_dir * 3.0)) > 1.0 && margin(v, push_out(v, pos + chain_dir * 1.5)) > 0.8;
        double reel;
        if (toward_ok) {
            // hammer hangs toward open ground: let it pull us that way while we haul it up
            reel = me->slipping ? 0.3 : 0.55;
            desired = normalize(chain_dir + safe * 0.3, chain_dir);
        } else {
            // hammer hangs toward danger: walk away from it and haul with moderate power so it rises
            // (a deep hanging hammer makes the 3D chain taut and yanks us toward it)
            reel = (m_now > 1.2 && !me->slipping) ? 0.45 : (m_now > 0.8 ? 0.2 : 0.0);
            desired = normalize(-chain_dir * 0.8 + safe * 0.8, safe);
        }
        if (incoming) desired = normalize(desired + dodge, desired);
        desired_w = 1.0;
        Vec2 pull = chain_dir * (85.0 * reel / 1.225);
        move = choose_move(v, pos, vel, 1.0, slip_ticks, desired, 1.0, pull, nullptr, shrink_rate);
        a.move_x = move.x;
        a.move_y = move.y;
        a.reel_power = reel;
        return finish(a);
    }

    // ---- 3. Danger (edge, sliding): brace, get to open ground. Reel only if hammer is close by.
    if (danger) {
        a.stance = 1.0;
        desired = safest_dir(v, pos, 2.5);
        if (incoming) desired = normalize(desired + dodge * 0.8, desired);
        Vec2 pull{0.0, 0.0};
        double reel = 0.0;
        if (ball_d > 4.0 && on_ground(v, pos + chain_dir * 2.0) && margin(v, pos + chain_dir * 2.0) > 1.0) {
            reel = 0.35;
            pull = chain_dir * (85.0 * reel / 1.225);
        }
        move = choose_move(v, pos, vel, 1.0, slip_ticks, desired, 1.0, pull, nullptr, shrink_rate);
        a.move_x = move.x;
        a.move_y = move.y;
        a.reel_power = reel;
        return finish(a);
    }

    // ---- 3b. Own hammer racing toward us (extraction pop): brake it so it does not fly past and yank us
    double approach_spd = dot(bv, pos - bp) / std::max(ball_d, 1e-6);
    if (approach_spd > 5.0 && ball_d < 6.0 && me->stamina > 10.0) {
        Vec2 w = normalize(-bv, to_origin);
        a.whip_x = w.x;
        a.whip_y = w.y;
        a.whip_power = 1.0;
        a.stance = 0.9;
        move = choose_move(v, pos, vel, 0.9, slip_ticks, to_origin, 0.5, w * (72.0 / 1.225), nullptr, shrink_rate);
        a.move_x = move.x;
        a.move_y = move.y;
        return finish(a);
    }

    // ---- 4. Attack: enemy in reach and we are reasonably safe
    bool can_attack = foe && (!incoming || foe_dist < 6.0) && foe_dist < chain_len + 2.1 && me->stamina > 30.0 &&
                      m_now > 1.0 && me->ball_z > -0.6 && coast.minm > 0.6;
    if (endgame && foe) {
        // final circle: only strike foes that are further out than us (the shot pushes them off,
        // the recoil pushes us inward); never swing hard when the ring is tiny
        bool outward_shot = foe_r > my_r + 0.3 && foe_dist < (v.arena_radius < 2.5 ? 3.5 : 6.0);
        // a foe squatting on the origin wins the collapse: while the ring is still wide enough to
        // absorb the recoil, take point-blank shots at them too
        bool centre_shot = v.arena_radius > 2.8 && foe_dist < 5.5 && m_now > 2.0 && ball_d < 3.0 && me->stamina > 40.0;
        can_attack = can_attack && (outward_shot || centre_shot);
    }
    if (can_attack) {
        Vec2 aim = foe->pos + foe->vel * 0.15;
        Vec2 to_aim = aim - bp;
        double d_aim = length(to_aim);
        Vec2 adir = to_aim / std::max(d_aim, 1e-6);
        bool past = dot(bp - foe->pos, foe->pos - pos) > 0.4;
        bool clear = ball_path_clear(v, bp, aim);
        if (!past && clear && d_aim < chain_len + 1.5 && ball_d < chain_len - 0.4) {
            double spd = std::max(length(bv), 7.0);
            Vec2 w = normalize(adir * spd - bv * 0.85, adir);
            double power = me->stamina > 25.0 ? 1.0 : 0.6;
            // spin-up: with room to spare, first push the hammer sideways so it is already fast
            // when it gets redirected at the foe (a slow straight whip is easily blocked)
            if (endgame) power = std::min(power, v.arena_radius < 2.5 ? 0.6 : 0.85);
            // recoil check: we get pushed opposite to the whip
            double back_m = margin(v, pos - adir * 1.2);
            if (back_m < 0.5) power *= 0.35;
            else if (back_m < 1.2) power *= 0.6;
            a.whip_x = w.x;
            a.whip_y = w.y;
            a.whip_power = power;
            a.stance = 0.95;
            desired_stance = 0.95;
            // keep the foe in front; back off if it is very close, otherwise hold position
            Vec2 to_foe = normalize(foe->pos - pos, {1.0, 0.0});
            desired = foe_dist < 3.2 ? -to_foe : Vec2{0.0, 0.0};
            desired_w = 0.6;
            if (endgame) { desired = to_origin; desired_w = 1.0; }
            Vec2 recoil = -adir * (72.0 * power / 1.225);
            move = choose_move(v, pos, vel, 0.95, slip_ticks, desired, desired_w, recoil, nullptr, shrink_rate);
            a.move_x = move.x;
            a.move_y = move.y;
            return finish(a);
        }
    }

    // ---- 5. Hammer retrieval: bring it back when it is far / fast / past the foe
    if (ball_d > 3.0 || (length(bv) > 6.0 && dot(bv, pos - bp) < 0.0)) {
        a.stance = 1.0;
        double reel = ball_d > 5.0 ? 0.75 : 0.5;
        Vec2 pull = chain_dir * (85.0 * reel / 1.225);
        bool toward_ok = margin(v, push_out(v, pos + chain_dir * 2.5)) > 1.0;
        if (!toward_ok) {
            reel = 0.3;
            pull = chain_dir * (85.0 * reel / 1.225);
        }
        desired = safest_dir(v, pos, 2.5);
        if (foe && !endgame) desired = foe_dist > 7.5 ? normalize(foe->pos - pos, to_origin) : normalize(foe->pos - pos, to_origin) * -1.0;
        if (endgame) desired = to_origin;
        if (!on_ground(v, bp) && !on_ground(v, bp + bv * 0.4)) {
            // hammer is over water/void: hauling drags us toward it, so barely reel and step back
            reel = 0.2;
            pull = chain_dir * (85.0 * reel / 1.225);
            desired = safest_dir(v, pos, 2.5);
        }
        if (incoming) desired = normalize(desired + dodge, desired);
        move = choose_move(v, pos, vel, 1.0, slip_ticks, desired, 0.8, pull, nullptr, shrink_rate);
        a.move_x = move.x;
        a.move_y = move.y;
        a.reel_power = reel;
        return finish(a);
    }

    // ---- 6. positioning
    if (endgame) {
        desired = to_origin;
        if (length(pos) < 0.2) desired = -vel;
        desired_w = 1.0;
        desired_stance = 1.0;
    } else if (foe) {
        // Mid-game: never hug the shrinking edge. Hold the "safe ring" (>= 4 m from any edge, which
        // for the arena circle means |p| <= R - 4), face the foe from ~6.5 m and prefer the inside.
        Vec2 to_foe = foe->pos - pos;
        Vec2 to_foe_n = normalize(to_foe, to_origin);
        Vec2 foe_in = normalize(-foe->pos, to_origin);
        double ring = std::max(0.0, v.arena_radius - 4.0);
        desired = to_origin;
        desired_w = 1.0;
        desired_stance = 1.0;
        if (my_r <= ring - 0.3 || ring < 1.0) {
            Vec2 slot = foe->pos + foe_in * 6.5;
            bool slot_ok = margin(v, push_out(v, slot)) > 3.0 && length(slot) <= ring;
            if (foe_r > my_r + 0.5 && slot_ok) {
                // foe is outside of us: take the inside slot, hammer reach is ~8 m
                desired = normalize(slot - pos, to_foe_n);
                if (length(slot - pos) < 1.0) desired = to_origin * 0.5;
            } else if (foe_dist < 6.0) {
                // too close and no inside position: sidestep around the foe, never toward the edge
                Vec2 side{-to_foe_n.y, to_foe_n.x};
                Vec2 cand_a = pos + side * 2.5, cand_b = pos - side * 2.5;
                if (margin(v, push_out(v, cand_a)) < margin(v, push_out(v, cand_b))) side = -side;
                desired = normalize(side * 0.8 - to_foe_n * 0.5, side);
            } else {
                // hold at ~6.5 m from the foe: drift toward the foe only if it is further out
                Vec2 hold = foe->pos + normalize(pos - foe->pos, to_origin) * 6.5;
                desired = foe_r > my_r ? normalize(hold - pos, to_origin) : normalize(hold - pos, to_origin) * 0.6;
            }
        }
        if (m_now < 3.5) {
            desired = normalize(safest_dir(v, pos, 3.0) + to_origin * 0.5, to_origin);
            desired_w = 1.0;
            desired_stance = 1.0;
        }
        if (false && my_r > ring + 0.5 && m_now < 2.5) {
            Vec2 exit_dir;
            if (find_inward_exit(v, pos, exit_dir)) {
                desired = exit_dir;
                desired_w = 1.5;
                desired_stance = 1.0;
            }
        }
    } else {
        desired = to_origin;
        desired_stance = 0.6;
    }
    if (incoming) {
        desired = normalize(desired + dodge * 1.5, desired);
        desired_stance = 1.0;
    }
    // keep the hammer from embedding idle far away (and from dragging us)
    double reel = 0.0;
    Vec2 pull{0.0, 0.0};
    if (ball_d > 2.1 && length(bv) < 5.5 && me->ball_z < 0.12) {
        reel = 0.4;
        pull = chain_dir * (85.0 * reel / 1.225);
    }
    if (endgame && ball_d > 1.3 && length(bv) < 4.0 && reel == 0.0) {
        // keep the hammer tucked in during the final circle so a taut chain can never yank us outward
        reel = 0.35;
        pull = chain_dir * (85.0 * reel / 1.225);
    }
    // Shield: with an enemy in reach but no shot, park the hammer on the line toward them so their
    // flying hammer clashes with ours instead of reaching our body.
    if (foe && foe_dist < 8.5 && me->stamina > 50.0 && ball_d < 3.2 && me->ball_z < 0.3 && length(bv) < 2.0 &&
        !incoming && !(endgame && v.arena_radius < 5.0)) {
        Vec2 to_foe_n = normalize(foe->pos - pos, to_origin);
        Vec2 bdir = normalize(bp - pos, to_foe_n);
        double in_front = dot(bdir, to_foe_n);
        double lat = length((bp - pos) - to_foe_n * dot(bp - pos, to_foe_n));
        if (in_front < 0.9 || lat > 1.0 || ball_d < 1.2) {
            a.whip_x = to_foe_n.x;
            a.whip_y = to_foe_n.y;
            a.whip_power = 0.3;
            reel = 0.0;
            a.stance = std::max(a.stance, 0.8);
        }
    }
    a.stance = desired_stance;
    double st = std::min(1.0, std::max(me->stance, desired_stance));
    move = choose_move(v, pos, vel, st, slip_ticks, desired, desired_w, pull, nullptr, shrink_rate);
    a.move_x = move.x;
    a.move_y = move.y;
    a.reel_power = reel;
    return finish(a);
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
