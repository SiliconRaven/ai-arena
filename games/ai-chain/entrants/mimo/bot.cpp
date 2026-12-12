// AI Chain Arena submission bot (C++17, protocol: aae-step-1).
// Style: mid-range whip sniper. Terrain kills (pits / off-arena / wall crush) first,
// damage second. Ball rescue, brace discipline, grip-capped impulses, edge-aware movement.
//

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

// ---------------------------------------------------------------------------
// Terrain helpers (mirror engine.hpp semantics, all from live observation).

double ground_margin(const Obs& v, const Vec2& p) {
    double m_outer = v.arena_radius - length(p);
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
        double m_ground = std::max(m_bridge, std::min(m_island, m_pit));
        return std::min(m_outer, m_ground);
    }
    return std::min(m_outer, m_pit);
}

bool on_ground(const Obs& v, const Vec2& p) { return ground_margin(v, p) >= 0.0; }

double obstacle_clearance(const Obs& v, const Vec2& p) {
    double m = 1e9;
    for (const auto& pil : v.pillars) m = std::min(m, length(p - Vec2{pil.x, pil.y}) - pil.r);
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        m = std::min(m, length(p - q) - w.r);
    }
    return m;
}

// Direction in which `pos` is easiest to knock off the map (lowest ground margin
// just beyond it). Returns margin along that direction.
double kill_margin(const Obs& v, const Vec2& pos, Vec2& out_dir) {
    double best_m = 1e9;
    out_dir = normalize(pos, {1.0, 0.0});
    for (int i = 0; i < 16; ++i) {
        double ang = 6.28318530717958647692 * (static_cast<double>(i) / 16.0);
        Vec2 d = {std::cos(ang), std::sin(ang)};
        double m = std::min(ground_margin(v, pos + d * 1.7), ground_margin(v, pos + d * 3.4));
        if (m < best_m) { best_m = m; out_dir = d; }
    }
    return best_m;
}

// Ball-to-target shot must not drill through a pillar/wall on the way.
bool shot_clear(const Obs& v, const Vec2& from, const Vec2& to) {
    for (int k = 1; k <= 3; ++k) {
        double t = static_cast<double>(k) / 4.0;
        Vec2 p = from + (to - from) * t;
        if (obstacle_clearance(v, p) < 0.70) return false;
    }
    return true;
}

// Direction that gains the most ground margin soonest (with a light pull toward the
// arena center — the origin is always solid ground on every map).
Vec2 retreat_dir(const Obs& v, const PlayerState& me) {
    Vec2 best{0.0, 0.0};
    double best_s = -1e9;
    for (int i = 0; i < 12; ++i) {
        double ang = 6.28318530717958647692 * (static_cast<double>(i) / 12.0);
        Vec2 d = {std::cos(ang), std::sin(ang)};
        Vec2 p = me.pos + d * 1.8;
        double s = ground_margin(v, p) - 0.8 * length(p) / std::max(2.0, v.arena_radius);
        if (s > best_s) { best_s = s; best = d; }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Movement: pick the safe unit direction closest to `desired`.

Vec2 choose_move(const Obs& v, const PlayerState& me, const Vec2& desired, bool avoid_obstacles) {
    double sp = length(me.vel);
    double look1 = 0.32 + sp * 0.13;
    double look2 = 0.85 + sp * 0.26;
    auto ok = [&](const Vec2& d, double& score) {
        Vec2 p1 = me.pos + me.vel * 0.10 + d * look1;
        Vec2 p2 = me.pos + me.vel * 0.20 + d * look2;
        double m1 = ground_margin(v, p1);
        double m2 = ground_margin(v, p2);
        if (m1 < 0.45 || m2 < 0.75) return false;
        if (avoid_obstacles) {
            if (obstacle_clearance(v, p1) < 0.85 || obstacle_clearance(v, p2) < 1.05) return false;
        }
        score = 2.0 * dot(d, desired) + 0.30 * std::min(m2, 3.0) + 0.20 * std::min(m1, 3.0);
        return true;
    };
    Vec2 want = (len2(desired) > 1e-6) ? normalize(desired, {0.0, 0.0}) : Vec2{0.0, 0.0};
    if (len2(desired) > 1e-6) {
        double s = 0.0;
        if (ok(want, s)) return want;
    }
    Vec2 best = {0.0, 0.0};
    double best_score = -1e9;
    for (int i = 0; i < 24; ++i) {
        double ang = 6.28318530717958647692 * (static_cast<double>(i) / 24.0);
        Vec2 c = {std::cos(ang), std::sin(ang)};
        double s = 0.0;
        if (!ok(c, s)) continue;
        if (s > best_score) { best_score = s; best = c; }
    }
    if (best_score <= -1e8) {
        // Nothing passes the strict test (tiny pillar / bridge lip): take the safest
        // available direction anyway instead of standing still like a target dummy.
        double bm = -1e9;
        for (int i = 0; i < 16; ++i) {
            double ang = 6.28318530717958647692 * (static_cast<double>(i) / 16.0);
            Vec2 c = {std::cos(ang), std::sin(ang)};
            double m = ground_margin(v, me.pos + me.vel * 0.10 + c * look1);
            if (m > bm) { bm = m; best = c; }
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Persistent cross-tick state.

struct Memory {
    int last_tick = -1;
    double prev_hp = 100.0;
    int guard_ticks = 0;      // play safer right after taking a hit
    int strafe_sign = 1;
    int strafe_timer = 0;
    int dodge_sign = 1;       // keep the dodge side stable across ticks
    int whip_burst = 0;       // ticks of whip already spent on the current swing
    Vec2 last_ball_pos{0.0, 0.0};
    Vec2 last_ball_vel{0.0, 0.0};
    Vec2 last_enemy_ball_vel{0.0, 0.0};
    int block_cooldown = 0;
};

Memory g_mem;

struct Threat {
    bool active = false;
    double tmin = 1e9;
    double dist = 1e9;
    Vec2 dir{0.0, 0.0};       // unit vector from incoming ball toward me
    Vec2 bpos_at{0.0, 0.0};   // ball position at closest approach
    Vec2 bpos_now{0.0, 0.0};
    Vec2 bvel{0.0, 0.0};
    double speed = 0.0;
    int seat = -1;
};

Threat analyze_threat(const Obs& v, const PlayerState& me, const std::vector<const PlayerState*>& foes) {
    (void)v;
    Threat best;
    for (const PlayerState* foe : foes) {
        if (foe->embed_state != "air" || foe->ball_z < -0.55) continue;
        double bspd = length(foe->ball_vel);
        if (bspd < 3.5) continue;
        for (int k = 1; k <= 16; ++k) {
            double t = 0.05 * k;
            Vec2 bp = foe->ball_pos + foe->ball_vel * t;
            Vec2 mp = me.pos + me.vel * t;
            double d = length(bp - mp);
            if (d < best.dist) {
                best.dist = d;
                best.tmin = t;
                best.bpos_at = bp;
                best.bpos_now = foe->ball_pos;
                best.bvel = foe->ball_vel;
                best.speed = bspd;
                best.seat = foe->seat;
                best.dir = normalize(mp - bp, {1.0, 0.0});
            }
        }
    }
    best.active = (best.dist < 1.80 && best.speed >= 4.5 && best.tmin < 0.85);
    return best;
}

// ---------------------------------------------------------------------------

Action decide(const Obs& v, const Rules& rules) {
    Action a;
    const PlayerState* me = nullptr;
    for (const auto& p : v.players)
        if (p.seat == v.seat) { me = &p; break; }
    if (!me || !me->alive) return a;

    // Cross-tick bookkeeping.
    if (g_mem.last_tick != v.tick - 1 && g_mem.last_tick != v.tick) {
        // First observation (or a gap): reset transient state.
        g_mem.guard_ticks = 0;
        g_mem.whip_burst = 0;
        g_mem.block_cooldown = 0;
    }
    if (me->hp < g_mem.prev_hp - 0.5) g_mem.guard_ticks = 6;
    if (g_mem.guard_ticks > 0) --g_mem.guard_ticks;
    if (g_mem.block_cooldown > 0) --g_mem.block_cooldown;
    g_mem.prev_hp = me->hp;
    g_mem.last_tick = v.tick;

    std::vector<const PlayerState*> foes;
    double nearest_foe = 1e9;
    const PlayerState* nearest = nullptr;
    for (const auto& p : v.players) {
        if (p.seat == me->seat || p.team == me->team || !p.alive) continue;
        foes.push_back(&p);
        double d = length(p.pos - me->pos);
        if (d < nearest_foe) { nearest_foe = d; nearest = &p; }
    }

    const double grip_next = lerp(rules.grip_light, rules.grip_braced,
                                  std::min(1.0, me->stance + 0.2));
    const double whip_cap = me->slipping ? 0.0 : clamp_val(grip_next / rules.whip_max_impulse, 0.0, 1.0);
    const double reel_cap = me->slipping ? 0.0 : clamp_val(grip_next / rules.reel_max_impulse, 0.0, 1.0);

    Vec2 ball_rel = me->ball_pos - me->pos;
    double bdist = length(ball_rel);
    bool ball_air = (me->embed_state == "air");

    double self_margin = ground_margin(v, me->pos);

    // ---------------- 1. Ball hanging over the void: rescue ----------------
    bool ball_over_ground = on_ground(v, me->ball_pos);
    Vec2 b_unit = (bdist > 1e-6) ? ball_rel / bdist : Vec2{1.0, 0.0};
    bool ball_escaping = ball_air && !ball_over_ground && bdist > 4.8 &&
                         dot(me->ball_vel, b_unit) > 5.0 &&
                         !on_ground(v, me->ball_pos + me->ball_vel * 0.55);
    bool ball_void_soon =
        ball_air && !ball_over_ground &&
        ((me->ball_z + me->ball_vz * 0.30) < -0.10) &&
        !on_ground(v, me->ball_pos + me->ball_vel * 0.30);
    bool ball_void = ball_air &&
                     ((me->ball_z < -0.05) ||
                      (!ball_over_ground && me->ball_z < 0.22) ||
                      ball_void_soon || ball_escaping);
    if (ball_void) {
        Vec2 away = normalize(me->pos - me->ball_pos, normalize(-me->pos, {1.0, 0.0}));
        away = normalize(away + retreat_dir(v, *me) * 1.0, away);
        Vec2 mv = choose_move(v, *me, away, true);
        if (len2(mv) < 1e-9) mv = retreat_dir(v, *me);  // never stand still while being dragged
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = 1.0;
        double hang_force = (me->ball_z < -0.15) ? (rules.ball_mass + 0.65 * rules.chain_mass) *
                                                      rules.gravity *
                                                      clamp_val((-me->ball_z - 0.15) / 1.15, 0.0, 1.0)
                                                : 0.0;
        double budget = std::max(0.0, rules.grip_braced - hang_force - 6.0);
        double rp = clamp_val(budget / rules.reel_max_impulse, 0.35, 0.72);
        if (me->ball_z < -1.0) rp = 0.72;                 // deep hang: haul it home fast
        else if (ball_escaping) rp = 0.62;
        if (ground_margin(v, me->pos + b_unit * 1.0) < 0.35) rp = std::min(rp, 0.5);
        if (me->slipping) {
            // Sliding already: brakes are useless, so shorten the chain at once — the
            // hanging weight (up to ~19.9) is what drags us into the sea.
            rp = (me->ball_z < -0.15) ? 0.8 : 0.35;
        }
        a.reel_power = rp;
        return a;
    }

    // ---------------- 2. Ball embedded: extract ----------------
    if (!ball_air) {
        Vec2 want{0.0, 0.0};
        if (self_margin < 2.0) want = normalize(-me->pos, {1.0, 0.0});
        if (nearest && nearest_foe < 4.0) {
            // Reposition away from the foe while the ball is stuck (it can still block).
            want = normalize(me->pos - nearest->pos, want);
        }
        Vec2 mv = choose_move(v, *me, want, true);
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = 0.95;
        a.reel_power = 1.0;
        return a;
    }

    // ---------------- 3. Threat response ----------------
    Threat th = analyze_threat(v, *me, foes);
    if (th.active && th.tmin <= 0.80) {
        // Brace and dodge perpendicular to the incoming shot. Keep the dodge side stable:
        // flip-flopping every tick caps our speed at ~1 m/s and we just eat the shot.
        Vec2 perp1{-th.dir.y, th.dir.x};
        Vec2 perp2{th.dir.y, -th.dir.x};
        double m1 = ground_margin(v, me->pos + perp1 * 1.4);
        double m2 = ground_margin(v, me->pos + perp2 * 1.4);
        Vec2 away = th.dir;  // away from incoming ball
        double maway = ground_margin(v, me->pos + away * 1.4);
        Vec2 dodge;
        if (std::abs(m1 - m2) > 0.35) {
            g_mem.dodge_sign = (m1 >= m2) ? 1 : -1;
            dodge = (m1 >= m2) ? perp1 : perp2;
        } else {
            dodge = (g_mem.dodge_sign >= 0) ? perp1 : perp2;
        }
        if (ground_margin(v, me->pos + dodge * 1.4) < 0.35 && maway > 0.8) dodge = away;
        if (std::max(m1, std::max(m2, maway)) < 0.35) dodge = th.dir;  // cornered: accept it
        Vec2 mv = choose_move(v, *me, dodge, true);
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = 0.3;   // light feet: dodge speed beats grip absorption here

        // Counter-block: meet the incoming hammer with ours mid-flight. Gate on the ball's
        // CURRENT distance — an aimed shot has ~0 closest approach, so the old gate
        // (th.dist > 1.2) never blocked the shots that actually hit us.
        double ball_now_d = length(th.bpos_now - me->pos);
        if (g_mem.block_cooldown == 0 && me->stamina > 22.0 && ball_now_d > 1.6) {
            Vec2 intercept = th.bpos_now + th.bvel * clamp_val(th.tmin * 0.55, 0.05, 0.30);
            Vec2 gap = intercept - me->ball_pos;
            double glen = length(gap);
            if (glen > 0.3 && glen < 8.5) {
                Vec2 w = normalize(gap, {0.0, 0.0});
                if (shot_clear(v, me->ball_pos, intercept)) {
                    a.whip_x = w.x;
                    a.whip_y = w.y;
                    a.whip_power = std::min(1.0, whip_cap);
                    g_mem.whip_burst = 0;
                    g_mem.block_cooldown = 2;
                }
            }
        }
        return a;
    }

    // ---------------- 4. Target selection ----------------
    const PlayerState* tgt = nullptr;
    double best_score = -1e9;
    Vec2 tgt_kdir{0.0, 0.0};
    double tgt_kmargin = 1e9;
    for (const PlayerState* foe : foes) {
        double d = length(foe->pos - me->pos);
        if (d > 22.0) continue;
        Vec2 kd;
        double km = kill_margin(v, foe->pos, kd);
        double s = 0.0;
        if (km < 1.6) s += 3.2 * (1.6 - km);                 // knock-off opportunity
        s += (rules.max_hp - foe->hp) * 0.035;              // finish the wounded (kill = 50 pts)
        if (foe->hp < 30.0) s += 1.6;                       // execute mode
        s -= std::abs(d - 6.0) * 0.10;                       // prefer good range
        if (foe->slipping) s += 0.8;
        if (foe->embed_state != "air") s += 1.2;             // sitting duck (ball stuck)
        if (d < 2.6) s += 0.5;
        if (s > best_score) {
            best_score = s;
            tgt = foe;
            tgt_kdir = kd;
            tgt_kmargin = km;
        }
    }

    bool endgame = (v.arena_radius < 7.0) || (v.tick >= rules.sudden_death_tick);

    // Nearest obstacle to the chosen target (for wall-crush setups).
    Vec2 push_dir{0.0, 0.0};
    double obs_d = 1e9;
    if (tgt) {
        for (const auto& pil : v.pillars) {
            Vec2 c{pil.x, pil.y};
            double dd = length(tgt->pos - c) - pil.r;
            if (dd < obs_d) { obs_d = dd; push_dir = normalize(tgt->pos - c, {1.0, 0.0}); }
        }
        for (const auto& w : v.walls) {
            Vec2 q = closest_on_segment(tgt->pos, {w.x1, w.y1}, {w.x2, w.y2});
            double dd = length(tgt->pos - q) - w.r;
            if (dd < obs_d) { obs_d = dd; push_dir = normalize(tgt->pos - q, {1.0, 0.0}); }
        }
    }

    // ---------------- 5. Swing: charge a fast hammer, then steer it in ----------------
    // (A 15+ m/s ball does ~25 damage per hit; the slow "poke" style loses the damage race.)
    bool enemy_close = nearest_foe < 10.0;
    // Intercept mode: a charged enemy hammer is already in flight toward us — meet it
    // with ours mid-air instead of trading body blows.
    bool intercept_mode = (th.active && th.tmin < 0.75 && th.speed >= 6.5 && th.dist < 2.6);
    Vec2 swing_aim{0.0, 0.0};
    Vec2 swing_ref{0.0, 0.0};
    bool have_swing_target = false;
    if (intercept_mode) {
        swing_aim = th.bpos_now + th.bvel * clamp_val(th.tmin * 0.55, 0.05, 0.30);
        swing_ref = swing_aim;
        have_swing_target = true;
    } else if (tgt != nullptr && g_mem.guard_ticks < 8 &&
               length(tgt->pos - me->ball_pos) < 8.5) {
        double d_lead = length(tgt->pos - me->ball_pos);
        Vec2 dir_lead = normalize(tgt->pos - me->ball_pos, {1.0, 0.0});
        double spd_lead = dot(me->ball_vel, dir_lead);
        double travel = std::max(0.05, d_lead / std::max(8.0, spd_lead + 5.0));
        double lead = clamp_val(travel * 0.9, 0.06, 0.85);
        swing_aim = tgt->pos + tgt->vel * lead;
        swing_ref = tgt->pos;
        // Terrain kill bias: only a mild overshoot along the drop direction when the foe
        // is right at the lip — bending the shot line wide just misses.
        if (tgt_kmargin < 1.3) {
            swing_aim += tgt_kdir * (0.9 + (1.3 - tgt_kmargin) * 0.8);
        } else if (obs_d < 1.8 && dot(push_dir, normalize(me->ball_pos - tgt->pos, push_dir)) > 0.35) {
            // Wall crush: we are on the far side of the foe from the obstacle — hammer him into it.
            swing_aim -= push_dir * 1.0;
        } else if (endgame && length(tgt->pos) > 1.0) {
            swing_aim += normalize(tgt->pos, {0.0, 0.0}) * 0.9;
        }
        have_swing_target = true;
    }
    Vec2 swing_dir{0.0, 0.0};
    if (have_swing_target && ball_air && me->stamina > 10.0 && whip_cap > 0.05) {
        double d_b2t = length(swing_ref - me->ball_pos);
        Vec2 base_dir = normalize(swing_ref - me->ball_pos, {1.0, 0.0});
        double toward = dot(me->ball_vel, base_dir);
        Vec2 aim = swing_aim;
        Vec2 wdir = normalize(aim - me->ball_pos, base_dir);
        if (dot(wdir, base_dir) < 0.85) wdir = normalize(base_dir + wdir * 0.3, base_dir);
        toward = dot(me->ball_vel, wdir);

        // Steering error between the current ball course and the shot line.
        double ang_err = 0.0;
        double bspd = length(me->ball_vel);
        if (bspd > 0.5) {
            ang_err = std::acos(clamp_val(dot(me->ball_vel / bspd, wdir), -1.0, 1.0));
        }

        double p = 0.0;
        double gap_to_foe = d_b2t;  // ball-to-target distance
        double outward = dot(me->ball_vel, normalize(me->ball_pos - me->pos, {1.0, 0.0}));
        // Can the ball physically reach the target before the chain goes taut? If not the
        // shot always whiffs and the 15+ m/s taut yank drags us off the map (m05 x2).
        double reach = rules.chain_length - bdist + 1.7;
        bool in_reach = (gap_to_foe < reach);
        if (bspd < 20.0 && bdist < 4.6 && in_reach) {
            p = 1.0;  // charge phase: pump it while it is still on a short leash
        } else if (bspd < 20.0 && gap_to_foe < 5.0 && bdist < 5.2 && in_reach) {
            p = 0.7;  // top up mid-flight
        } else if (ang_err > 0.12 && bdist < 5.6) {
            p = (ang_err > 0.35) ? 0.8 : 0.5;  // bend a cruising shot back onto the line
        } else if (me->ball_z < 0.40 && me->ball_vz < 0.2 && bdist < 5.0) {
            p = 0.40;  // lift corrections while the shot cruises
        }
        // Never pump past the leash: a missed shot going taut at 15+ m/s yanks us
        // 5-6 m/s and forces a slip (m05: slid into lava this way).
        if (bdist > 5.2 && outward > 5.0) p = std::min(p, 0.25);
        if (bdist > 6.0) p = 0.0;
        if (p > 0.0) {
            // Recoil pushes us along -wdir; require a retreat path there.
            double rm = ground_margin(v, me->pos - wdir * 1.3);
            bool recoil_safe = (rm >= 0.45 && obstacle_clearance(v, me->pos - wdir * 1.3) >= 0.5);
            if (rm < 0.45) p = std::min(p, 0.35);
            if (rm < 0.10) p = 0.0;
            if (obstacle_clearance(v, me->pos - wdir * 1.3) < 0.5) p = std::min(p, 0.5);
            // Cross-void shots need speed to clear the gap; never shove a ball that is
            // already drifting out over the abyss (the rescue pass will haul it back).
            if (!on_ground(v, me->ball_pos + wdir * 2.2) && !on_ground(v, me->ball_pos + wdir * 4.5)) {
                if (!on_ground(v, me->ball_pos)) p = std::min(p, 0.25);
                else if (recoil_safe && toward < 4.0 && d_b2t > 5.0) p = std::max(p, 0.9);
            }
        }
        if (p > 0.01 && d_b2t > 1.1 && shot_clear(v, me->ball_pos, swing_ref)) {
            p = std::min(p, whip_cap);
            if (p > 0.01) {
                a.whip_x = wdir.x;
                a.whip_y = wdir.y;
                a.whip_power = p;
                swing_dir = wdir;
            }
        }
    }

    // ---------------- 6. Reel / leash ----------------
    // Never reel while pumping the whip: the leash rule below was cancelling the charge
    // (whip +3.06 m/s per tick vs reel -2.7) and capping every shot at ~13 m/s.
    if (a.reel_power <= 0.01 && a.whip_power <= 0.01 && reel_cap > 0.05) {
        Vec2 pull_dir = normalize(me->ball_pos - me->pos, {1.0, 0.0});
        double pull_safety = ground_margin(v, me->pos + pull_dir * 1.2);
        double outward = dot(me->ball_vel, pull_dir);
        double rp = 0.0;
        if (bdist > 5.2 && outward > 6.0) {
            rp = 0.75;  // shorten the leash before the taut chain yanks us off the map
            if (me->slipping && !ball_over_ground) rp = 0.85;  // already sliding: haul it back now
        } else if (bdist > 3.4 && length(me->ball_vel) < 6.0) {
            rp = (nearest_foe > 4.2) ? 0.85 : 0.5;  // cycle the hammer home for the next swing
        } else if (bdist > 2.4 && nearest_foe > 8.0 && length(me->ball_vel) < 5.0) {
            rp = 0.45;
        } else if (bdist > 6.1) {
            rp = 0.35;
        }
        // Reeling drags us toward the ball; do not reel ourselves off a ledge.
        if (rp > 0.0 && pull_safety < 0.55 && me->ball_z > -0.15) rp = std::min(rp, 0.2);
        if (rp > 0.0 && me->slipping && me->ball_z > -0.15) rp = 0.0;
        a.reel_power = std::min(rp, reel_cap);
    }

    // Anti-embed micro flick: a ball that stops on the ground gets stuck for 0.4 s of
    // extraction. Keep it twitching (tiny whip) whenever it is slow, grounded and away.
    // Runs AFTER the reel pass so a 0.06 flick can never suppress ball retrieval
    // (a stuck ball 6 m away used to sit there forever).
    if (a.reel_power <= 0.01 && a.whip_power <= 0.01 && ball_air && ball_over_ground &&
        me->ball_z < 0.12 && length(me->ball_vel) < 4.2 && bdist > 2.15 && bdist < 4.2 &&
        me->stamina > 6.0 && whip_cap > 0.05 && nearest_foe < 16.0) {
        Vec2 flick = normalize(me->ball_pos - me->pos, {1.0, 0.0});
        if (tgt) flick = normalize(tgt->pos - me->ball_pos, flick);
        a.whip_x = flick.x;
        a.whip_y = flick.y;
        a.whip_power = std::min(0.06, whip_cap);
    }

    // ---------------- 7. Movement ----------------
    Vec2 want{0.0, 0.0};
    bool avoid_obst = enemy_close;
    // How much margin is "safe" depends on the local terrain: on bridges and piers the
    // ground is narrow everywhere, so only a real edge drift should trigger the retreat.
    double local_max = self_margin;
    for (int i = 0; i < 12; ++i) {
        double ang = 6.28318530717958647692 * (static_cast<double>(i) / 12.0);
        local_max = std::max(local_max, ground_margin(v, me->pos + Vec2{std::cos(ang), std::sin(ang)} * 1.5));
    }
    double danger_margin = std::min(2.8, std::max(1.0, local_max * 0.75));
    // Real danger only: extremely close to a drop, or actually sliding toward one.
    // (A naive "margin shrinking" test is always true at low speed and froze the bot
    // in permanent retreat on small islands — see halftime replay snow_peaks/m15078.)
    double margin_next = ground_margin(v, me->pos + me->vel * 0.35);
    bool sliding_out = ((self_margin - margin_next) > 0.12) && (length(me->vel) > 1.2);
    bool self_danger = (self_margin < 1.3) ||
                       (self_margin < danger_margin && sliding_out);
    if (self_danger && !endgame) {
        // Survival first: climb back to safe ground before re-angling for shots.
        want = retreat_dir(v, *me);
        if (tgt) {
            Vec2 to_e = tgt->pos - me->pos;
            Vec2 tang{-to_e.y * g_mem.strafe_sign, to_e.x * g_mem.strafe_sign};
            want = want * 1.15 + normalize(tang, {0.0, 0.0}) * 0.35;
        }
    } else if (endgame && self_margin < 3.2) {
        want = normalize(-me->pos, retreat_dir(v, *me));
    } else if (tgt) {
        Vec2 to_e = tgt->pos - me->pos;
        double d = length(to_e);
        if (--g_mem.strafe_timer <= 0) {
            g_mem.strafe_sign = -g_mem.strafe_sign;
            g_mem.strafe_timer = 15 + (v.tick % 9);
        }
        Vec2 tang{-to_e.y * g_mem.strafe_sign, to_e.x * g_mem.strafe_sign};
        if (d > 7.5) {
            want = normalize(to_e);
        } else if (d < 5.0) {
            want = normalize(-to_e, normalize(tang, {1.0, 0.0})) * 1.0 + normalize(tang, {0.0, 0.0}) * 0.6;
        } else {
            want = normalize(tang, {1.0, 0.0}) * 0.8 + normalize(to_e) * 0.25;
        }
        // Line up the terrain kill: stand on the side of the foe opposite the drop
        // (only when we ourselves have room to dance — never on a bridge lip).
        if (tgt_kmargin < 2.2 && self_margin > 1.6) {
            Vec2 flank = (tgt->pos - tgt_kdir * 2.2) - me->pos;
            want += normalize(flank, {0.0, 0.0}) * 1.1;
        }
        // Line up the wall crush: stand behind the foe on the side opposite the obstacle.
        if (obs_d < 2.0 && tgt_kmargin >= 1.3) {
            Vec2 stand = tgt->pos + push_dir * 2.6;
            want += normalize(stand - me->pos, {0.0, 0.0}) * 0.8;
        }
        if (endgame && length(tgt->pos) > 2.0) {
            // In the final circle, hold inside the foe so the knock sends him out of the arena.
            Vec2 inner = normalize(tgt->pos) * std::max(0.5, length(tgt->pos) - 3.2) - me->pos;
            want += normalize(inner, {0.0, 0.0}) * 0.9;
        }
        // Never stand with a foe between us and a drop while he is close.
        if (self_margin < 2.2) want = want * 0.5 + normalize(-me->pos, {1.0, 0.0}) * 1.2;
        // Move with the shot to cancel whip recoil and keep pressure on.
        if (a.whip_power > 0.5 && len2(swing_dir) > 1e-6) {
            want = want * 0.45 + swing_dir * 0.85;
        }
        if (obstacle_clearance(v, me->pos) < 1.9 && d < 6.0) {
            // Do not get pinned against a pillar/wall (instant-kill sandwich).
            Vec2 away_ob{0.0, 0.0};
            for (const auto& pil : v.pillars) {
                Vec2 diff = me->pos - Vec2{pil.x, pil.y};
                double dd = length(diff);
                if (dd < pil.r + 2.2 && dd > 1e-6) away_ob += diff / dd * (2.2 - dd);
            }
            for (const auto& w : v.walls) {
                Vec2 q = closest_on_segment(me->pos, {w.x1, w.y1}, {w.x2, w.y2});
                Vec2 diff = me->pos - q;
                double dd = length(diff);
                if (dd < w.r + 2.2 && dd > 1e-6) away_ob += diff / dd * (2.2 - dd);
            }
            want += away_ob * 1.3;
        }
    } else {
        // No foes (or all far): hold near safe interior, keep the ball tight.
        want = normalize(-me->pos * 0.6, {0.0, 0.0});
    }
    // Pre-threat juke: a fast hammer already in flight — slide sideways early.
    if (th.active && th.tmin > 0.32 && th.tmin < 0.8) {
        Vec2 perp{-th.dir.y, th.dir.x};
        if (ground_margin(v, me->pos + perp * 1.3) < ground_margin(v, me->pos - perp * 1.3)) perp = -perp;
        want += perp * 1.0;
    }
    if (me->slipping) {
        // Brake toward open ground: straight -vel often points into a pit while sliding.
        Vec2 brake = normalize(-me->vel * 0.6 + retreat_dir(v, *me) * 0.8, normalize(-me->vel, want));
        Vec2 mv = choose_move(v, *me, brake, true);
        if (len2(mv) < 1e-9) mv = retreat_dir(v, *me);
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = 1.0;
        a.whip_power = 0.0;
        return a;
    }

    Vec2 mv = choose_move(v, *me, want, avoid_obst);
    a.move_x = mv.x;
    a.move_y = mv.y;

    // ---------------- 8. Stance ----------------
    if (a.whip_power > 0.5 || a.reel_power > 0.45) {
        a.stance = 0.98;   // grip: never slip mid-swing
    } else if (ball_void || g_mem.guard_ticks > 0 || self_margin < 2.4 || th.active) {
        a.stance = 1.0;
    } else if (enemy_close) {
        a.stance = 0.35;   // light feet for juking at mid range
    } else if (nearest_foe > 11.0 && self_margin > 3.5 && bdist < 3.0) {
        a.stance = 0.22;   // sprint across open ground
    } else {
        a.stance = 0.55;
    }

    g_mem.last_ball_pos = me->ball_pos;
    g_mem.last_ball_vel = me->ball_vel;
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
            g_mem = Memory{};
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
