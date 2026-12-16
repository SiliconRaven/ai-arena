// AI Chain Arena bot — "Survive first, collect kills."
// Protocol aae-step-1. Uses engine.hpp forward simulation to guarantee edge/ball safety.
#include <cmath>
#include <iostream>
#include <string>
#include <vector>
#include <algorithm>
#include <limits>
#include "engine.hpp"

using namespace chain;

namespace {

constexpr double PI2 = 6.28318530717958647692;

// ---------------- persistent memory ----------------
struct Memory {
    double prev_hp = 100.0;
    int last_hurt_tick = -9999;
    int last_interrupt_tick = -9999;
    double prev_extract = 0.0;
    int mode = 0;             // hysteresis
    int mode_ticks = 0;
    Vec2 home{0.0, 0.0};
    bool have_home = false;
};

// ---------------- world reconstruction ----------------
Platform parse_platform(const chain_json::Value& pv, const char* role_default) {
    Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
    Platform pf;
    pf.kind = pv.get_string("kind", "circle");
    pf.role = pv.get_string("role", role_default);
    pf.x = pv.get_number("x"); pf.y = pv.get_number("y");
    pf.r = pv.get_number("r"); pf.hx = pv.get_number("hx"); pf.hy = pv.get_number("hy");
    pf.ux = u.x; pf.uy = u.y;
    return pf;
}

Engine build_world(const chain_json::Value& o, const Rules& rules, int& seat_out) {
    Engine w;
    w.rules = rules;
    w.tick = static_cast<int>(o.get_int("tick", 0));
    seat_out = static_cast<int>(o.get_int("seat", 0));
    w.arena_radius = o.get_number("arena_radius", rules.initial_radius);
    if (const auto* a = o.find("platforms"); a && a->is_array())
        for (const auto& pv : a->arr_val) if (pv.is_object()) w.platforms.push_back(parse_platform(pv, "island"));
    if (const auto* a = o.find("pits"); a && a->is_array())
        for (const auto& pv : a->arr_val) if (pv.is_object()) w.pits.push_back(parse_platform(pv, "pit"));
    if (const auto* a = o.find("pillars"); a && a->is_array())
        for (const auto& p : a->arr_val) if (p.is_object())
            w.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    if (const auto* a = o.find("walls"); a && a->is_array())
        for (const auto& p : a->arr_val) if (p.is_object())
            w.walls.push_back({p.get_number("x1"), p.get_number("y1"), p.get_number("x2"),
                               p.get_number("y2"), p.get_number("r", 0.8)});
    if (const auto* a = o.find("players"); a && a->is_array())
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
            st.slip_timer = st.slipping ? 5 : 0;
            w.players.push_back(st);
        }
    if (const auto* a = o.find("balls"); a && a->is_array())
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            for (auto& pl : w.players) if (pl.seat == owner) {
                pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                pl.ball_z = b.get_number("z", 0.65);
                pl.ball_vz = b.get_number("vz", 0.0);
                pl.embed_state = b.get_string("embed", "air");
                pl.extract_progress = b.get_number("extract", 0.0);
                pl.has_embed_pillar = false;
                pl.embed_pillar_pos = pl.ball_pos;
                if (const auto* wr = b.find("wrap"); wr && wr->is_array())
                    for (const auto& wp : wr->arr_val)
                        if (wp.is_array() && wp.arr_val.size() >= 2 &&
                            wp.arr_val[0].is_number() && wp.arr_val[1].is_number())
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                break;
            }
        }
    int n = static_cast<int>(w.players.size());
    w.hit_cooldowns.assign(n, std::vector<int>(n, 0));
    return w;
}

// ---------------- forward simulation ----------------
double obstacle_clearance(const Engine& w, const Vec2& p);
bool nearest_obstacle(const Engine& w, const Vec2& p, Vec2& nrm, double& dist);

struct SimResult {
    bool alive = true;
    double min_margin = 1e9;
    double end_margin = 0.0;
    int slip_ticks = 0;
    double end_speed = 0.0;
    Vec2 end_pos{0, 0};
    double stamina_end = 100.0;
    double hp_end = 100.0;
    // ball
    bool ball_air_end = true;
    bool ball_embed_end = false;
    double ball_z_end = 0.0;
    double ball_dist_end = 0.0;
    bool ball_over_ground_end = true;
    bool ball_recovered = false;   // ended over ground with z >= -0.02
    double min_ball_z = 1e9;
    bool ever_hanging = false;
    double min_obs_clear = 1e9;
};

SimResult simulate(const Engine& base, int seat, const Action& a, int horizon) {
    Engine w = base;
    int n = static_cast<int>(w.players.size());
    std::vector<Action> acts(n);
    for (int i = 0; i < n; ++i) {
        if (i == seat) acts[i] = a;
        else { acts[i] = Action{}; acts[i].stance = w.players[i].stance; }
    }
    SimResult r;
    const PlayerState* me0 = &w.players[seat];
    (void)me0;
    for (int t = 0; t < horizon; ++t) {
        w.step(acts);
        const PlayerState& me = w.players[seat];
        if (!me.alive) { r.alive = false; break; }
        double m = w.ground_margin(me.pos);
        r.min_margin = std::min(r.min_margin, m);
        r.min_obs_clear = std::min(r.min_obs_clear, obstacle_clearance(w, me.pos));
        if (me.slipping) ++r.slip_ticks;
        r.min_ball_z = std::min(r.min_ball_z, me.ball_z);
        bool over = w.is_on_ground(me.ball_pos);
        if (me.embed_state == "air" && !over && me.ball_z < -0.1) r.ever_hanging = true;
        if (w.finished) break;
    }
    const PlayerState& me = w.players[seat];
    r.end_pos = me.pos;
    r.end_margin = w.ground_margin(me.pos);
    r.end_speed = length(me.vel);
    r.stamina_end = me.stamina;
    r.hp_end = me.hp;
    r.ball_air_end = (me.embed_state == "air");
    r.ball_embed_end = (me.embed_state != "air");
    r.ball_z_end = me.ball_z;
    r.ball_dist_end = length(me.ball_pos - me.pos);
    r.ball_over_ground_end = w.is_on_ground(me.ball_pos);
    r.ball_recovered = r.ball_over_ground_end && me.ball_z >= -0.02;
    if (!r.alive) { r.min_margin = std::min(r.min_margin, -1.0); }
    return r;
}

// Two-phase plan: action a1 for h1 ticks, then a2 for h2 ticks. Lets us plan a detour around an
// obstacle (phase 1) followed by heading inward (phase 2), which a constant-direction sim cannot.
SimResult simulate2(const Engine& base, int seat, const Action& a1, int h1, const Action& a2, int h2) {
    Engine w = base;
    int n = static_cast<int>(w.players.size());
    std::vector<Action> acts(n);
    for (int i = 0; i < n; ++i) {
        if (i == seat) acts[i] = a1;
        else { acts[i] = Action{}; acts[i].stance = w.players[i].stance; }
    }
    SimResult r;
    int total = h1 + h2;
    for (int t = 0; t < total; ++t) {
        acts[seat] = (t < h1) ? a1 : a2;
        w.step(acts);
        const PlayerState& me = w.players[seat];
        if (!me.alive) { r.alive = false; break; }
        r.min_margin = std::min(r.min_margin, w.ground_margin(me.pos));
        r.min_obs_clear = std::min(r.min_obs_clear, obstacle_clearance(w, me.pos));
        if (me.slipping) ++r.slip_ticks;
        r.min_ball_z = std::min(r.min_ball_z, me.ball_z);
        if (me.embed_state == "air" && !w.is_on_ground(me.ball_pos) && me.ball_z < -0.1) r.ever_hanging = true;
        if (w.finished) break;
    }
    const PlayerState& me = w.players[seat];
    r.end_pos = me.pos;
    r.end_margin = w.ground_margin(me.pos);
    r.end_speed = length(me.vel);
    r.stamina_end = me.stamina;
    r.hp_end = me.hp;
    r.ball_z_end = me.ball_z;
    r.ball_dist_end = length(me.ball_pos - me.pos);
    r.ball_over_ground_end = w.is_on_ground(me.ball_pos);
    r.ball_recovered = r.ball_over_ground_end && me.ball_z >= -0.02;
    if (!r.alive) r.min_margin = std::min(r.min_margin, -1.0);
    return r;
}

// ---------------- geometry helpers ----------------
double obstacle_clearance(const Engine& w, const Vec2& p) {
    double c = 1e9;
    for (const auto& pil : w.pillars) c = std::min(c, length(p - Vec2{pil.x, pil.y}) - pil.r);
    for (const auto& wl : w.walls)
        c = std::min(c, length(p - closest_on_segment(p, {wl.x1, wl.y1}, {wl.x2, wl.y2})) - wl.r);
    return c;
}

// nearest obstacle and outward normal (from obstacle to point)
bool nearest_obstacle(const Engine& w, const Vec2& p, Vec2& nrm, double& dist) {
    bool found = false; dist = 1e9;
    for (const auto& pil : w.pillars) {
        Vec2 d = p - Vec2{pil.x, pil.y};
        double dd = length(d) - pil.r;
        if (dd < dist) { dist = dd; nrm = normalize(d); found = true; }
    }
    for (const auto& wl : w.walls) {
        Vec2 q = closest_on_segment(p, {wl.x1, wl.y1}, {wl.x2, wl.y2});
        Vec2 d = p - q;
        double dd = length(d) - wl.r;
        if (dd < dist) { dist = dd; nrm = normalize(d); found = true; }
    }
    return found;
}

Vec2 rotate(const Vec2& v, double ang) {
    double c = std::cos(ang), s = std::sin(ang);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

// ---------------- threat / target analysis ----------------
struct Threat {
    int seat = -1;
    double arrive = 1e9;     // ticks until ball reaches me (ballistic)
    double speed = 0.0;
    Vec2 ball_vel{0, 0};
    Vec2 intercept{0, 0};
    double miss = 1e9;       // closest approach distance
};

// Predict enemy ball ballistic (gravity+drag, no whip) and find closest approach to my predicted pos.
Threat assess_threat(const Engine& w, int /*seat*/, const PlayerState& me, const PlayerState& e, int horizon) {
    Threat th; th.seat = e.seat;
    if (e.embed_state != "air") return th;
    Vec2 bp = e.ball_pos, bv = e.ball_vel;
    double bz = e.ball_z, vz = e.ball_vz;
    Vec2 mp = me.pos, mv = me.vel;
    double sdt = 1.0 / (w.rules.tick_hz * w.rules.physics_substeps);
    double best = 1e9; int best_t = horizon;
    for (int t = 0; t < horizon; ++t) {
        for (int s = 0; s < w.rules.physics_substeps; ++s) {
            bp += bv * sdt;
            double vh = length(bv);
            double lift = std::min(w.rules.gravity * 0.62, 0.038 * vh * vh);
            vz += (lift - w.rules.gravity) * sdt;
            bz += vz * sdt;
            bv = bv * std::max(0.0, 1.0 - w.rules.ball_air_drag * sdt);
            mp += mv * sdt;
            mv = mv * std::max(0.0, 1.0 - 4.0 * sdt);
            if (bz < -0.65) continue;
            double d = length(bp - mp);
            if (d < best) { best = d; best_t = t; th.intercept = bp; th.ball_vel = bv; th.speed = length(bv); }
        }
        if (bz < -1.5) break;
    }
    th.miss = best;
    if (best < w.rules.ball_radius + w.rules.player_radius + 0.35) th.arrive = best_t;
    return th;
}

// ---------------- action builders ----------------
Action mk(double mx, double my, double stance, double wx, double wy, double wp, double reel) {
    Action a;
    Vec2 m = normalize({mx, my}, {0, 0});
    a.move_x = m.x; a.move_y = m.y;
    a.stance = stance;
    Vec2 wv = normalize({wx, wy}, {0, 0});
    a.whip_x = wv.x; a.whip_y = wv.y;
    a.whip_power = wp;
    a.reel_power = reel;
    return a;
}

// ---------------- main decision ----------------
Action decide(const Engine& w, int seat, Memory& mem) {
    Action zero;
    const PlayerState* mep = nullptr;
    for (const auto& p : w.players) if (p.seat == seat) { mep = &p; break; }
    if (!mep || !mep->alive) return zero;
    const PlayerState& me = *mep;
    const Rules& R = w.rules;
    int tick = w.tick;

    // memory: hurt tracking
    if (me.hp < mem.prev_hp - 0.01) mem.last_hurt_tick = tick;
    mem.prev_hp = me.hp;
    if (me.extract_progress < mem.prev_extract - 0.05 && me.embed_state != "air")
        mem.last_interrupt_tick = tick;
    mem.prev_extract = me.extract_progress;

    double margin = w.ground_margin(me.pos);
    double speed = length(me.vel);
    bool recent_hurt = (tick - mem.last_hurt_tick) <= 12;

    // enemies
    std::vector<const PlayerState*> foes;
    for (const auto& p : w.players)
        if (p.alive && p.seat != seat && p.team != me.team) foes.push_back(&p);

    // nearest foe & threat
    const PlayerState* nearest = nullptr; double nd = 1e9;
    for (auto* f : foes) { double d = length(f->pos - me.pos); if (d < nd) { nd = d; nearest = f; } }
    Threat worst; double worst_score = -1e9;
    for (auto* f : foes) {
        Threat th = assess_threat(w, seat, me, *f, 16);
        double sc = (th.arrive < 1e8 ? (16 - th.arrive) * 2.0 + th.speed : 0.0) - th.miss * 0.5;
        if (sc > worst_score) { worst_score = sc; worst = th; }
    }
    bool incoming = (worst.arrive <= 7 && worst.speed >= 5.0);
    bool hot_threat = (worst.arrive <= 4 && worst.speed >= 7.0); (void)hot_threat;

    // ball state
    bool ball_air = (me.embed_state == "air");
    bool ball_over = w.is_on_ground(me.ball_pos);
    double bdist = length(me.ball_pos - me.pos);
    bool ball_hanging = ball_air && ((!ball_over && me.ball_z < -0.05) || me.ball_z < -0.28 ||
                        (!ball_over && me.ball_z < 0.3 && me.ball_vz < -1.5));
    bool ball_void_risk = ball_air && !ball_over && me.ball_z < 0.5;

    // ============ MODE: RESCUE (ball hanging over void) ============
    if (ball_hanging) {
        // Two-phase rescue: if near the edge, FIRST haul ourselves inward (reel pulls us toward the
        // ball/edge, so don't reel hard yet); once we have margin, reel to lift the ball back up.
        Vec2 away = normalize(me.pos - me.ball_pos, normalize(-me.pos));
        Vec2 center = normalize(-me.pos, away);
        Vec2 base_dir = normalize(away * 0.6 + center * 0.7);
        bool near_edge = margin < 3.0;
        double best_score = -1e18; Action best = mk(base_dir.x, base_dir.y, 1.0, 0, 0, 0, 0.4);
        double reels[] = {0.0, 0.3, 0.45, 0.6, 0.78};
        double angs[] = {0.0, 0.45, -0.45, 0.9, -0.9, 1.5, -1.5};
        for (double reel : reels) {
            if (near_edge && reel > 0.6) continue;   // escaping: avoid strong edge-ward reel pull
            for (double ang : angs) {
                Vec2 d = rotate(base_dir, ang);
                Action a = mk(d.x, d.y, 1.0, 0, 0, 0, reel);
                SimResult s = simulate(w, seat, a, 24);
                double sc = 0;
                if (!s.alive) sc -= 100000;
                sc += s.min_margin * 12.0 + s.end_margin * 6.0;
                sc -= s.slip_ticks * 5.0;
                if (s.ball_recovered) sc += 45.0;
                sc += s.ball_z_end * 5.0;
                if (s.ever_hanging) sc -= 6.0;
                if (near_edge) sc += s.end_margin * 4.0;  // extra emphasis on getting inland
                if (sc > best_score) { best_score = sc; best = a; }
            }
        }
        return best;
    }

    // ============ MODE: CIRCLE-SAFETY (get inward fast before the shrinking circle catches us) ============
    {
        double rad0 = w.arena_radius;
        double pos_r = length(me.pos);
        Vec2 tc = normalize(-me.pos, {0, 0});
        bool blocked = obstacle_clearance(w, me.pos + tc * 1.6) < R.player_radius + 0.4;
        bool need = blocked ? (pos_r > rad0 - 3.5 && rad0 < 9.0 && pos_r > 2.0)
                            : (pos_r > rad0 - 2.0 && pos_r > 1.5);
        if (need) {
            // if the ball is embedded it anchors us: extract (reel) while fleeing so we can move inward
            bool emb = (me.embed_state != "air");
            double emb_reel = emb ? 1.0 : 0.0;
            double flee_st = emb ? 0.7 : 0.5;
            double best_score = -1e18; Action best; bool found = false;
            if (blocked) {
                Action inward = mk(tc.x, tc.y, flee_st, 0, 0, 0, emb_reel);
                double angs[] = {0.0, 0.6, -0.6, 1.2, -1.2, 1.8, -1.8, 2.6, -2.6};
                for (double ang : angs) {
                    Vec2 d = rotate(tc, ang);
                    Action cand = mk(d.x, d.y, flee_st, 0, 0, 0, emb_reel);
                    SimResult s = simulate2(w, seat, cand, 12, inward, 12);
                    if (!s.alive) continue;
                    double sc = s.min_margin * 5 + s.end_margin * 8 - s.slip_ticks * 2;
                    if (sc > best_score) { best_score = sc; best = cand; found = true; }
                }
            } else {
                double angs[] = {0.0, 0.4, -0.4, 0.8, -0.8, 1.3, -1.3};
                for (double ang : angs) {
                    Vec2 d = rotate(tc, ang);
                    Action cand = mk(d.x, d.y, flee_st, 0, 0, 0, emb_reel);   // light stance = fast inward flee
                    SimResult s = simulate(w, seat, cand, 16);
                    if (!s.alive) continue;
                    double sc = s.min_margin * 6 + s.end_margin * 8 - s.slip_ticks * 2;
                    if (sc > best_score) { best_score = sc; best = cand; found = true; }
                }
            }
            if (found && best_score > w.ground_margin(me.pos) * 8.0) return best;
        }
    }

    // ============ MODE: EXTRACT (ball embedded) ============
    if (!ball_air) {
        Vec2 on; double od;
        bool obs_near = nearest_obstacle(w, me.pos, on, od) && od < 2.3;
        bool obs_close = obs_near && od < 1.5;
        bool crush_risk = obs_near && incoming && dot(normalize(worst.ball_vel), -on) > 0.2;
        bool under_fire = recent_hurt && (worst.arrive <= 8 || nd < 4.0);
        bool interrupted_recently = (tick - mem.last_interrupt_tick) <= 15;
        // Leave the wall before extracting: when an incoming ball could crush us, when we're tucked
        // against an obstacle, or when interrupts make extraction futile, haul ourselves to open ground.
        bool spiral = recent_hurt && nd < 5.5;   // being comboed while embedded: break contact, don't extract
        if (crush_risk || obs_close || (under_fire && interrupted_recently) || spiral) {
            Vec2 safe = obs_near ? normalize(on * 1.0 + normalize(-me.pos) * 0.25) : normalize(-me.pos);
            if (spiral && nearest) safe = normalize(safe * 0.5 + normalize(me.pos - nearest->pos) * 0.8);
            if (incoming) {
                Vec2 perp = normalize(Vec2{-worst.ball_vel.y, worst.ball_vel.x});
                if (dot(perp, on) < 0) perp = -perp;   // dodge toward the open side, not the wall
                safe = normalize(safe + perp * 0.45);
            }
            double esc_stance = (crush_risk || obs_close) ? 1.0 : 0.6;   // flee fast unless bracing vs crush
            double best_score = -1e18; Action best = mk(safe.x, safe.y, esc_stance, 0, 0, 0, 0);
            for (int i = 0; i < 12; ++i) {
                Vec2 d = rotate(safe, PI2 * i / 12.0);
                Action a = mk(d.x, d.y, esc_stance, 0, 0, 0, 0);
                SimResult s = simulate(w, seat, a, 12);
                double sc = (s.alive ? 0 : -10000) + s.min_margin * 3 + s.end_margin * 2
                            + std::min(3.0, s.min_obs_clear) * 8.0 - s.slip_ticks * 3;
                if (sc > best_score) { best_score = sc; best = a; }
            }
            return best;
        }
        // Standard braced extraction. Verify safety; move gently toward center while extracting.
        Vec2 mv = normalize(-me.pos, {0, 0});
        if (margin > 3.5) mv = {0, 0};
        Action a = mk(mv.x, mv.y, 1.0, 0, 0, 0, 1.0);
        SimResult s = simulate(w, seat, a, 12);
        if (!s.alive || s.min_margin < 0.6) {
            double best_score = -1e18; Action best = a;
            for (int i = 0; i < 8; ++i) {
                Vec2 d = rotate(normalize(-me.pos), PI2 * i / 8.0);
                Action cand = mk(d.x, d.y, 1.0, 0, 0, 0, 1.0);
                SimResult ss = simulate(w, seat, cand, 12);
                double sc = (ss.alive ? 0 : -10000) + ss.min_margin * 6 + ss.end_margin * 3;
                if (sc > best_score) { best_score = sc; best = cand; }
            }
            return best;
        }
        return a;
    }

    // ============ MODE: RECOVER (slipping / fast after a hit) ============
    if (me.slipping || speed > 6.0) {
        // brake: brace, steer toward safe ground, no whip. Reel only if ball needs it (adds pull, avoid).
        Vec2 safe = normalize(-me.vel * 0.6 - me.pos * 0.4, normalize(-me.pos));
        double best_score = -1e18; Action best = mk(safe.x, safe.y, 1.0, 0, 0, 0, 0);
        double angs[] = {0.0, 0.4, -0.4, 0.9, -0.9, 1.5, -1.5, 3.14};
        for (double ang : angs) {
            Vec2 d = rotate(safe, ang);
            Action a = mk(d.x, d.y, 1.0, 0, 0, 0, 0);
            SimResult s = simulate(w, seat, a, 16);
            double sc = (s.alive ? 0 : -10000) + s.min_margin * 7 + s.end_margin * 4 - s.slip_ticks * 2 - s.end_speed * 1.5;
            if (sc > best_score) { best_score = sc; best = a; }
        }
        return best;
    }

    // ============ combat / positioning ============
    double rad = w.arena_radius;
    Vec2 to_center = normalize(-me.pos, {0, 0});

    // pick best attack target — attack freely (kills are +50 each); prefer edge/low-hp/light targets
    const PlayerState* target = nullptr; double tscore = -1e18; double td = 1e9;
    for (auto* f : foes) {
        double d = length(f->pos - me.pos);
        if (d > R.chain_length + 1.8) continue;
        double fm = w.ground_margin(f->pos);
        double sc = (8.5 - std::min(8.5, d)) * 1.4;       // closer better
        sc += std::max(0.0, 3.5 - fm) * 6.0;            // near edge/pit => kill potential
        sc += (1.0 - f->stance) * 3.0;                  // light stance => more knockback
        sc += (100.0 - f->hp) * 0.12;                   // focus-fire the wounded
        if (f->hp < 35.0) sc += 10.0;                   // secure the kill before rivals do
        Vec2 on; double od;
        if (nearest_obstacle(w, f->pos, on, od) && od < 1.7) {
            Vec2 push = normalize(f->pos - me.pos);
            if (dot(push, -on) > 0.45) sc += 18.0;       // push them into obstacle => instant crush
        }
        if (f->slipping) sc += 6.0;
        if (sc > tscore) { tscore = sc; target = f; td = d; }
    }

    bool ball_ready = ball_air && !ball_void_risk;
    bool close_foe = nearest && nd < 3.0;
    bool opening = tick < 30 && !close_foe && margin < 3.5;

    // ---- FINAL CIRCLE: point-blank brawl at the origin; kill threats, stay centered, brace ----
    if (rad < 4.5 && nearest && nd < 4.5 && ball_air && me.stamina >= 6.0) {
        const PlayerState& f = *nearest;
        Vec2 aim = f.pos + f.vel * 0.1 - me.ball_pos;
        Vec2 wd = normalize(aim - me.ball_vel * 0.05, normalize(f.pos - me.ball_pos));
        Vec2 mv = normalize((f.pos - me.pos) * 0.4 + to_center * 0.8);
        Action a = mk(mv.x, mv.y, 0.85, wd.x, wd.y, 0.78, 0);
        SimResult s = simulate(w, seat, a, 10);
        if (s.alive && s.min_margin > 0.15) return a;
        // safer variant: brace harder, smaller move
        Action b = mk(to_center.x * 0.5, to_center.y * 0.5, 0.95, wd.x, wd.y, 0.7, 0);
        SimResult s2 = simulate(w, seat, b, 10);
        if (s2.alive) return b;
    }

    // ---- ATTACK (aggressive: whip often to create kills; point-blank whip also clashes defense) ----
    if (target && ball_ready && me.stamina >= 10.0 && !opening && (margin > 1.2 || close_foe)) {
        const PlayerState& f = *target;
        double d = td;
        double t_hit = d / std::max(9.0, length(me.ball_vel) + 7.0);
        Vec2 lead = f.pos + f.vel * std::min(0.5, t_hit);
        Vec2 aim = lead - me.ball_pos;
        Vec2 wd = normalize(aim - me.ball_vel * 0.06, normalize(aim));
        double power = (me.stamina >= 30.0) ? 0.85 : 0.72;
        Vec2 mv = normalize(f.pos - me.pos);
        if (margin < 2.0) mv = normalize(mv * 0.35 + to_center * 0.85);
        double stance = 0.6;   // MiniMax-style mobility: dodge better, grip 66 >= whip 61
        Action a = mk(mv.x, mv.y, stance, wd.x, wd.y, power, 0);
        SimResult s = simulate(w, seat, a, 12);
        // accept brief slip for a hard hit (MiniMax-style); only require we don't slide off
        if (s.alive && s.min_margin > 0.35) return a;
        double best_score = -1e18; Action best = a; bool found = false;
        double powers[] = {power, 0.72, 0.55};
        double stances[] = {0.6, 0.75, 0.5};
        for (double pw : powers) for (double st : stances) for (int i = 0; i < 5; ++i) {
            Vec2 mvd = rotate(mv, (i - 2) * 0.35);
            Action cand = mk(mvd.x, mvd.y, st, wd.x, wd.y, pw, 0);
            SimResult ss = simulate(w, seat, cand, 12);
            if (!ss.alive || ss.min_margin < 0.2) continue;
            double sc = ss.min_margin * 5 + ss.end_margin * 2 - ss.slip_ticks * 1.5;
            sc += pw * 4.0;                                   // prefer harder hits
            sc += (length(ss.end_pos - f.pos) < d ? 2.0 : 0.0);
            if (sc > best_score) { best_score = sc; best = cand; found = true; }
        }
        if (found && best_score > -5000) return best;
    }

    // ---- DEFENSE: incoming ball when we can't attack ----
    if (incoming) {
        if (ball_ready && me.stamina >= 15.0 &&
            length(worst.intercept - me.ball_pos) < R.chain_length + 2.0) {
            Vec2 wd = normalize(worst.intercept - me.ball_pos - me.ball_vel * 0.05);
            Action a = mk(0, 0, 1.0, wd.x, wd.y, 0.9, 0);
            SimResult s = simulate(w, seat, a, 8);
            if (s.alive && s.min_margin > 0.4) return a;
        }
        Vec2 perp = normalize(Vec2{-worst.ball_vel.y, worst.ball_vel.x});
        double m1 = w.ground_margin(me.pos + perp * 2.0), m2 = w.ground_margin(me.pos - perp * 2.0);
        Vec2 dodge = (m1 >= m2) ? perp : -perp;
        // avoid being pushed into an obstacle: bias away from any obstacle along the knockback dir
        Vec2 push = normalize(worst.ball_vel);
        Vec2 on; double od;
        if (nearest_obstacle(w, me.pos + push * 1.2, on, od) && od < 1.8) {
            dodge = normalize(dodge + on * 0.9);
        }
        dodge = normalize(dodge * 0.7 + to_center * 0.4);
        Action a = mk(dodge.x, dodge.y, 1.0, 0, 0, 0, 0);
        SimResult s = simulate(w, seat, a, 12);
        if (s.alive && s.min_margin > 0.6 && s.min_obs_clear > 0.3) return a;
        double best_score = -1e18; Action best = a;
        for (int i = 0; i < 10; ++i) {
            Vec2 d = rotate(dodge, PI2 * i / 10.0);
            Action cand = mk(d.x, d.y, 1.0, 0, 0, 0, 0);
            SimResult ss = simulate(w, seat, cand, 12);
            double sc = (ss.alive ? 0 : -10000) + ss.min_margin * 7 + ss.end_margin * 3
                        + std::min(3.0, ss.min_obs_clear) * 3.0;
            if (sc > best_score) { best_score = sc; best = cand; }
        }
        return best;
    }

    // ---- BALL READINESS + REPOSITION (no foe in range) ----
    double wx = 0, wy = 0, wp = 0, reel = 0;
    Vec2 rel = me.ball_pos - me.pos;
    bool room_to_manage = rad > 6.0;   // late tiny circle: whip recoil cancels inward steering, move first
    if (ball_air && room_to_manage && me.stamina > 40.0) {   // rest (regen) when stamina low, don't hover-drain
        if (me.ball_z < 0.42 || me.ball_vz < -1.5) {
            // lift pulse: swing tangentially, bias to keep ball near / toward center
            Vec2 tang = normalize(Vec2{-rel.y, rel.x});
            if (dot(tang, to_center) < 0) tang = -tang;
            Vec2 wd = normalize(tang * 0.8 + normalize(-rel) * 0.25);
            wx = wd.x; wy = wd.y; wp = 0.5;
        } else if (bdist > 4.6 && length(me.ball_vel) < 10.0 && ball_over && me.stamina >= 15.0) {
            reel = 0.55;
        }
    }
    Vec2 dir{0, 0};
    double pos_r = length(me.pos);
    bool circle_urgent = pos_r > rad - 2.5;          // proactive buffer: get inward before the edge
    bool hunting = !target && nearest && nd > R.chain_length + 1.0;
    if (opening) {
        Vec2 away = nearest ? normalize(me.pos - nearest->pos) : to_center;
        dir = normalize(away * 0.6 + to_center * 0.7);
    } else if (circle_urgent || margin < 4.0 || rad < 6.5) {
        dir = to_center;
    } else if (hunting) {
        // seek the nearest fight, but don't chase foes toward the edge
        double fm = w.ground_margin(nearest->pos);
        Vec2 toward = normalize(nearest->pos - me.pos);
        dir = (fm < 2.0) ? normalize(toward * 0.3 + to_center * 0.8) : toward;
    } else if (nearest && nd < 3.2) {
        dir = normalize((me.pos - nearest->pos) * 0.4 + to_center * 0.5);
    }
    double stance = (margin < 2.0 || rad < 4.5 || incoming) ? 0.95 : 0.65;
    if (opening) stance = 0.9;
    if (reel > 0) stance = 0.9;
    Action a = mk(dir.x, dir.y, stance, wx, wy, wp, reel);
    // Detour early when the inward path is blocked (lake's fallen log) so we cross to the center
    // side while there is still room; open spawns keep hover (inward clear) for early defense.
    bool inward_blocked = obstacle_clearance(w, me.pos + to_center * 1.6) < R.player_radius + 0.4;
    bool use_detour = (inward_blocked && (margin < 3.5 || circle_urgent)) || rad < 6.0;
    if (margin < 4.0 || speed > 3.0 || rad < 7.0 || reel > 0 || opening || circle_urgent || hunting) {
        double best_score = -1e18; Action best = a;
        double angs[] = {0.0, 0.5, -0.5, 1.0, -1.0, 1.6, -1.6, 3.14};
        Vec2 base = normalize(dir, to_center);
        double dst = use_detour ? 0.65 : stance;
        Action inward = mk(to_center.x, to_center.y, 0.7, 0, 0, 0, 0);
        for (double ang : angs) {
            Vec2 d = rotate(base, ang);
            Action cand = use_detour ? mk(d.x, d.y, dst, 0, 0, 0, 0)
                                     : mk(d.x, d.y, stance, wx, wy, wp, reel);
            SimResult ss = use_detour ? simulate2(w, seat, cand, 10, inward, 10)
                                      : simulate(w, seat, cand, 14);
            double sc = (ss.alive ? 0 : -10000) + ss.min_margin * 6 + ss.end_margin * (use_detour ? 7.0 : 3.0)
                        - ss.slip_ticks * 3;
            sc += dot(d, base) * 1.5;
            sc += ss.ball_z_end * 2.0;
            sc += std::min(2.5, ss.min_obs_clear) * 1.5;   // don't idle beside walls
            if (sc > best_score) { best_score = sc; best = cand; }
        }
        return best;
    }
    return a;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    Memory mem;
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
                int seat = 0;
                Engine w = build_world(*obs, rules, seat);
                act = decide(w, seat, mem);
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
