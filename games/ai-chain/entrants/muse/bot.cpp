// AI Chain Arena bot v1: safety-margin navigation + MPC-lite flail planning.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double DT = 0.05;
constexpr double PI = 3.14159265358979323846;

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
    auto load_platforms = [&](const char* key, bool is_pit) {
        if (const auto* a = o.find(key); a && a->is_array()) {
            for (const auto& pv : a->arr_val) {
                if (!pv.is_object()) continue;
                Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
                Platform pf{pv.get_string("kind", "circle"),
                            is_pit ? std::string("pit") : pv.get_string("role", "island"),
                            pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                            pv.get_number("hx"), pv.get_number("hy"), u.x, u.y};
                (is_pit ? v.pits : v.platforms).push_back(pf);
            }
        }
    };
    load_platforms("platforms", false);
    load_platforms("pits", true);
    if (const auto* a = o.find("pillars"); a && a->is_array())
        for (const auto& p : a->arr_val)
            if (p.is_object()) v.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    if (const auto* a = o.find("walls"); a && a->is_array())
        for (const auto& w : a->arr_val)
            if (w.is_object())
                v.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                   w.get_number("y2"), w.get_number("r", 0.8)});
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
                        if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() && wp.arr_val[1].is_number())
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                    }
                }
                break;
            }
        }
    }
    return v;
}

// Ground margin: >0 on ground, magnitude ~ distance to nearest edge/pit/ring. Mirrors Engine::ground_margin.
double margin_at(const Obs& v, const Vec2& p, double radius) {
    double m_outer = radius - length(p);
    double m_pit = 1e9;
    for (const auto& h : v.pits) m_pit = std::min(m_pit, -platform_signed_dist(h, p));
    if (!v.platforms.empty()) {
        double m_island = -1e9, m_bridge = -1e9;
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

// Clearance to obstacles for a body (player radius included). >0 free.
double body_clear_at(const Obs& v, const Vec2& p, double body_r) {
    double c = 1e9;
    for (const auto& pil : v.pillars) c = std::min(c, length(p - Vec2{pil.x, pil.y}) - (pil.r + body_r));
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        c = std::min(c, length(p - q) - (w.r + body_r));
    }
    return c;
}

// Ball obstacle clearance (ball radius included).
double ball_clear_at(const Obs& v, const Vec2& p, double ball_r) { return body_clear_at(v, p, ball_r); }

double seg_point_dist(const Vec2& a, const Vec2& b, const Vec2& p) {
    return length(p - closest_on_segment(p, a, b));
}

double grip_of(const Rules& r, double stance) { return lerp(r.grip_light, r.grip_braced, stance); }
double drag_of(const Rules& r, double stance, bool slipping) {
    return slipping ? r.slip_drag : lerp(r.ground_drag_light, r.ground_drag_braced, stance);
}
double accel_of(const Rules& r, double stance, bool slipping) {
    return slipping ? r.move_accel_braced * 0.65 : lerp(r.move_accel_light, r.move_accel_braced, stance);
}

struct Ctx {
    const Obs* v = nullptr;
    const Rules* rules = nullptr;
    const PlayerState* me = nullptr;
    std::vector<const PlayerState*> foes;
    double shrink_rate = 0.0;  // future arena shrink per sec (approx)
    double radius_now() const { return v->arena_radius; }
    double radius_at(double t) const { return std::max(0.0, v->arena_radius - shrink_rate * t); }
    double margin(const Vec2& p, double t = 0.0) const { return margin_at(*v, p, radius_at(t)); }
};

// Opponent motion tracking (updated once per decide()): smoothed acceleration per seat.
double g_accel[16][2] = {};
double g_ballaccel[16][2] = {};
double g_prevvel[16][2] = {};
double g_prevbvel[16][2] = {};
int g_prevtick[16] = {};

Vec2 capped_accel_displ(double ax, double ay, double tau, double cap) {
    Vec2 d{0.5 * ax * tau * tau, 0.5 * ay * tau * tau};
    double l = length(d);
    if (l > cap && l > 1e-9) d = d * (cap / l);
    return d;
}

Vec2 predict_body(const PlayerState& p, double t) {
    double f = p.slipping ? 0.92 : 0.78;
    double tau = t * f;
    Vec2 out = p.pos + p.vel * tau;
    if (p.seat >= 0 && p.seat < 16) {
        double cap = length(p.vel) * tau * 0.35 + 0.2;
        out += capped_accel_displ(g_accel[p.seat][0], g_accel[p.seat][1], tau, cap);
    }
    return out;
}

Vec2 predict_ball_pos(const PlayerState& p, double t) {
    double tau = t * 0.95;
    Vec2 out = p.ball_pos + p.ball_vel * tau;
    if (p.seat >= 0 && p.seat < 16 && p.embed_state == "air") {
        out += capped_accel_displ(g_ballaccel[p.seat][0], g_ballaccel[p.seat][1], tau, 1.8);
    }
    return out;
}

Vec2 rotate2(Vec2 a, double ang) {
    double c = std::cos(ang), s = std::sin(ang);
    return {a.x * c - a.y * s, a.x * s + a.y * c};
}

// Direction from p that most increases ground margin (sampled).
Vec2 safe_gradient_dir(const Ctx& ctx, const Vec2& p, double step = 1.6) {
    Vec2 best{1, 0};
    double best_m = -1e18;
    for (int i = 0; i < 16; ++i) {
        double a = 2 * PI * i / 16.0;
        Vec2 d{std::cos(a), std::sin(a)};
        double m = ctx.margin(p + d * step, 0.3);
        // slight pull to origin as tiebreak late
        m -= 0.02 * length(p + d * step);
        if (m > best_m) { best_m = m; best = d; }
    }
    return best;
}

// Nearest obstacle info for a body position: returns surface distance minus body radius, dir to it, closest point.
struct ObstNear {
    double clear = 1e9;
    Vec2 dir{1, 0};
    Vec2 point{0, 0};
};
ObstNear nearest_obstacle(const Obs& v, const Vec2& p, double body_r) {
    ObstNear o;
    for (const auto& pil : v.pillars) {
        Vec2 c{pil.x, pil.y};
        double d = length(p - c) - (pil.r + body_r);
        if (d < o.clear) { o.clear = d; o.dir = normalize(c - p, {1, 0}); o.point = c; }
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        double d = length(p - q) - (w.r + body_r);
        if (d < o.clear) { o.clear = d; o.dir = normalize(q - p, {1, 0}); o.point = q; }
    }
    return o;
}

// ---------------- Navigation (grid BFS) ----------------
bool segment_safe(const Ctx& ctx, const Vec2& a, const Vec2& b) {
    for (int i = 1; i <= 10; ++i) {
        Vec2 p = a + (b - a) * (i / 10.0);
        if (ctx.margin(p, 0.4) <= 0.22) return false;
        if (body_clear_at(*ctx.v, p, 0.7) < -0.15) return false;
    }
    return true;
}

Vec2 nav_lookahead(const Ctx& ctx, const Vec2& goal) {
    const Obs& v = *ctx.v;
    if (segment_safe(ctx, ctx.me->pos, goal)) return goal;
    // bounds from platforms
    double minx = 1e9, miny = 1e9, maxx = -1e9, maxy = -1e9;
    for (const auto& pf : v.platforms) {
        if (pf.kind == "rect") {
            Vec2 u{pf.ux, pf.uy}, w{-pf.uy, pf.ux};
            for (double sx : {-1.0, 1.0}) for (double sy : {-1.0, 1.0}) {
                Vec2 c = {pf.x + u.x * pf.hx * sx + w.x * pf.hy * sy, pf.y + u.y * pf.hx * sx + w.y * pf.hy * sy};
                minx = std::min(minx, c.x); maxx = std::max(maxx, c.x);
                miny = std::min(miny, c.y); maxy = std::max(maxy, c.y);
            }
        } else {
            minx = std::min(minx, pf.x - pf.r); maxx = std::max(maxx, pf.x + pf.r);
            miny = std::min(miny, pf.y - pf.r); maxy = std::max(maxy, pf.y + pf.r);
        }
    }
    if (minx > maxx) { minx = -v.arena_radius; maxx = v.arena_radius; miny = -v.arena_radius; maxy = v.arena_radius; }
    const double cell = 0.5;
    int nx = static_cast<int>((maxx - minx) / cell) + 1;
    int ny = static_cast<int>((maxy - miny) / cell) + 1;
    if (nx <= 0 || ny <= 0 || nx * ny > 20000) return goal;
    auto center = [&](int ix, int iy) { return Vec2{minx + (ix + 0.5) * cell, miny + (iy + 0.5) * cell}; };
    std::vector<char> walk(static_cast<size_t>(nx * ny), 0);
    for (int iy = 0; iy < ny; ++iy)
        for (int ix = 0; ix < nx; ++ix) {
            Vec2 c = center(ix, iy);
            if (ctx.margin(c, 0.2) > 0.22 && body_clear_at(v, c, 0.65) > -0.1) walk[static_cast<size_t>(iy * nx + ix)] = 1;
        }
    auto nearest_walk = [&](const Vec2& p) {
        int best = -1; double bd = 1e18;
        for (int iy = 0; iy < ny; ++iy) for (int ix = 0; ix < nx; ++ix) {
            if (!walk[static_cast<size_t>(iy * nx + ix)]) continue;
            double d = len2(center(ix, iy) - p);
            if (d < bd) { bd = d; best = iy * nx + ix; }
        }
        return best;
    };
    int start = nearest_walk(ctx.me->pos);
    int goal_i = nearest_walk(goal);
    if (start < 0 || goal_i < 0) return goal;
    std::vector<int> prev(static_cast<size_t>(nx * ny), -2);
    std::queue<int> q;
    prev[start] = -1; q.push(start);
    const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
    while (!q.empty()) {
        int cur = q.front(); q.pop();
        if (cur == goal_i) break;
        int cx = cur % nx, cy = cur / nx;
        for (int k = 0; k < 4; ++k) {
            int nix = cx + dx[k], niy = cy + dy[k];
            if (nix < 0 || niy < 0 || nix >= nx || niy >= ny) continue;
            int ni = niy * nx + nix;
            if (!walk[static_cast<size_t>(ni)] || prev[static_cast<size_t>(ni)] != -2) continue;
            prev[static_cast<size_t>(ni)] = cur; q.push(ni);
        }
    }
    if (prev[static_cast<size_t>(goal_i)] == -2 && goal_i != start) return goal;
    std::vector<Vec2> path;
    for (int c = goal_i; c != -1; c = prev[static_cast<size_t>(c)]) path.push_back(center(c % nx, c / nx));
    std::reverse(path.begin(), path.end());
    // lookahead ~2.6 m along path from nearest point
    int near_i = 0; double nd = 1e18;
    for (int i = 0; i < static_cast<int>(path.size()); ++i) {
        double d = len2(path[static_cast<size_t>(i)] - ctx.me->pos);
        if (d < nd) { nd = d; near_i = i; }
    }
    double acc = 0;
    for (int i = near_i + 1; i < static_cast<int>(path.size()); ++i) {
        acc += length(path[static_cast<size_t>(i)] - path[static_cast<size_t>(i - 1)]);
        if (acc >= 2.6) return path[static_cast<size_t>(i)];
    }
    return goal;
}

// ---------------- Movement candidate evaluation ----------------
double eval_move(const Ctx& ctx, Vec2 move, double stance_target, const Vec2& nav_target, const Vec2& v_des,
                 bool include_foe_balls) {
    const Rules& R = *ctx.rules;
    Vec2 p = ctx.me->pos, vel = ctx.me->vel;
    double stance = ctx.me->stance;
    bool slipping = ctx.me->slipping;
    double score = 0.0;
    const int H = 16;
    for (int k = 1; k <= H; ++k) {
        double t = k * DT;
        double ds = clamp_val(stance_target - stance, -0.2, 0.2);
        stance = clamp_val(stance + ds, 0.0, 1.0);
        double acc = accel_of(R, stance, slipping);
        double drg = drag_of(R, stance, slipping);
        vel += move * (acc * DT);
        vel = vel * std::max(0.0, 1.0 - drg * DT);
        p += vel * DT;
        double m = ctx.margin(p, t + 1.5);  // shrink lookahead: don't linger where the ring will be
        if (m <= 0) score -= 120.0 + (-m) * 60.0;
        if (m < 1.6) score -= (1.6 - m) * 0.7;
        if (m < 1.2) score -= (1.2 - m) * 3.0;
        if (m < 0.6) score -= (0.6 - m) * 10.0;
        double cl = body_clear_at(*ctx.v, p, R.player_radius);
        if (cl < 0) score -= 25.0 + (-cl) * 20.0;
        else if (cl < 0.35) score -= (0.35 - cl) * 6.0;
        if (include_foe_balls) {
            for (const auto* f : ctx.foes) {
                if (f->ball_z < -0.55 || f->embed_state != "air") continue;
                Vec2 bp = predict_ball_pos(*f, t);
                double d = length(bp - p);
                if (d < 1.7) score -= (1.7 - d) * 22.0 + 4.0;
                else if (d < 2.6) score -= (2.6 - d) * 2.0;
                // enemy body avoidance
                Vec2 ep = predict_body(*f, t);
                double db = length(ep - p);
                if (db < 1.7) score -= (1.7 - db) * 8.0;
            }
        }
    }
    double m_end = ctx.margin(p, H * DT);
    score += std::min(m_end, 2.5) * 1.6;
    score -= length(p - nav_target) * 1.35;
    score -= length(vel - v_des) * 0.85;
    score += dot(move, normalize(v_des, {0, 0})) * 0.15;
    return score;
}

Vec2 choose_move(const Ctx& ctx, double stance_target, const Vec2& nav_target, const Vec2& v_des) {
    Vec2 vel = ctx.me->vel;
    Vec2 base = (v_des - vel) * 0.30;
    if (length(base) > 1.0) base = normalize(base);
    std::vector<Vec2> cands;
    cands.push_back(base);
    cands.push_back({0, 0});
    const double rots[] = {0.35, -0.35, 0.7, -0.7, 1.2, -1.2, 2.2, -2.2, PI};
    for (double a : rots) cands.push_back(rotate2(base, a));
    cands.push_back(base * 0.5);
    cands.push_back(normalize(v_des, {0, 0}));
    cands.push_back(normalize(-vel, {0, 0}));
    Vec2 sg = safe_gradient_dir(ctx, ctx.me->pos);
    cands.push_back(sg);
    cands.push_back(normalize(v_des + sg * 1.5, sg));
    // perpendicular dodges
    Vec2 vd = normalize(v_des, {1, 0});
    cands.push_back({-vd.y, vd.x});
    cands.push_back({vd.y, -vd.x});
    double best = -1e18;
    Vec2 best_mv = base;
    for (Vec2 c : cands) {
        if (length(c) > 1.0) c = normalize(c);
        double s = eval_move(ctx, c, stance_target, nav_target, v_des, true);
        if (s > best) { best = s; best_mv = c; }
    }
    return best_mv;
}

// ---------------- Whip/reel plan simulation ----------------
struct Plan {
    int type = 0;  // 0 none, 1 whip, 2 reel
    Vec2 dir{1, 0};
    double power = 0.0;
    int dur = 0;
    double score = -1e18;
};

// simulate foe knockback after a hit; returns bonus (kill via edge/wall big)
double knockback_bonus(const Ctx& ctx, const PlayerState& foe, Vec2 hit_pos, Vec2 kb_dir, double eff_kb,
                       Vec2 ball_vel_at_hit, Vec2 ball_pos_at_hit) {
    (void)hit_pos;
    double bonus = 0.0;
    ObstNear ob = nearest_obstacle(*ctx.v, foe.pos, ctx.rules->player_radius);
    // wall crush check: foe close to obstacle, hit pushing toward it, ball behind foe
    if (ob.clear < 0.55) {
        double align = dot(kb_dir, ob.dir);
        double ball_push = dot(ball_vel_at_hit, ob.dir);
        double b_to_body = length(ball_pos_at_hit - foe.pos);
        if (align > 0.6 && ball_push >= 4.0 && b_to_body <= 1.9 && eff_kb >= 7.0) bonus += 55.0;
    }
    // simulate foe flying
    Vec2 p = predict_body(foe, 0.1);
    Vec2 v = foe.vel + kb_dir * eff_kb;
    bool slip = foe.slipping || (eff_kb * 1.4 >= grip_of(*ctx.rules, foe.stance) * 0.11);
    for (int k = 0; k < 14; ++k) {
        double drg = (slip && k < 8) ? ctx.rules->slip_drag
                                     : lerp(ctx.rules->ground_drag_light, ctx.rules->ground_drag_braced, foe.stance);
        v = v * std::max(0.0, 1.0 - drg * DT);
        p += v * DT;
        double t = 0.1 + (k + 1) * DT;
        if (ctx.margin(p, t) <= 0) { bonus += 50.0; break; }
        double cl = body_clear_at(*ctx.v, p, ctx.rules->player_radius);
        if (cl < 0) {
            double impact = length(v);
            if (impact >= 7.5) {
                // potential slam; crush already checked above
                bonus += (impact - 7.5) * ctx.rules->wall_damage_scale * 0.45;
            }
            break;
        }
    }
    return bonus;
}

double simulate_plan(const Ctx& ctx, const Plan& plan_in, Vec2 planned_move, double stance_tentative,
                     const PlayerState* target_foe, Vec2 target_pushdir, double threat_level) {
    const Rules& R = *ctx.rules;
    const PlayerState& me = *ctx.me;
    const double m_p = std::max(0.1, R.player_mass + 0.5 * R.chain_mass);
    const double m_b = std::max(0.1, R.ball_mass + 0.5 * R.chain_mass);
    Plan plan = plan_in;
    double stance_target = stance_tentative;
    if (plan.type == 1) stance_target = std::max(stance_target, plan.power >= 0.55 ? 0.95 : 0.8);
    if (plan.type == 2) stance_target = std::max(stance_target, 0.85);

    Vec2 p = me.pos, vel = me.vel, b = me.ball_pos, bv = me.ball_vel;
    double bz = me.ball_z, bvz = me.ball_vz;
    double stance = me.stance, stamina = me.stamina;
    bool slipping = me.slipping;
    int slip_steps = slipping ? 6 : 0;
    double score = 0.0;
    if (plan.type != 0) score -= 0.6;  // tiny bias to coast

    std::vector<char> hit_done(ctx.foes.size(), 0);
    std::vector<char> clash_done(ctx.foes.size(), 0);
    std::vector<char> eb_deflected(ctx.foes.size(), 0);
    bool embed_pen_applied = false;
    double min_ball_foe = 1e9;
    double ball_low_acc = 0;
    const int H = 22;
    bool terminated = false;
    for (int k = 0; k < H && !terminated; ++k) {
        double t_mid = (k + 0.5) * DT;
        stance = clamp_val(stance + clamp_val(stance_target - stance, -0.2, 0.2), 0.0, 1.0);
        Vec2 pull{0, 0};
        // impulses
        if (k < plan.dur && plan.type == 1 && me.embed_state == "air") {
            double cost = R.whip_stamina_cost_per_sec * DT * plan.power;
            double effp = plan.power;
            if (cost > 1e-6 && stamina > 1e-9) {
                double sc = (stamina >= cost) ? 1.0 : stamina / cost;
                effp = plan.power * sc;
                stamina = std::max(0.0, stamina - cost);
            } else { effp = 0; stamina = std::min(R.max_stamina, stamina + R.stamina_regen_per_sec * DT); }
            double imp = R.whip_max_impulse * effp * DT;
            bv += plan.dir * (imp / m_b);
            vel -= plan.dir * (imp / m_p);
            pull -= plan.dir * imp;
            double lift_scale = (bz <= R.ball_max_z - 0.45) ? 1.0 : clamp_val((R.ball_max_z - bz) / 0.45, 0.0, 1.0);
            bvz += R.whip_lift_accel * effp * DT * lift_scale;
        } else if (k < plan.dur && plan.type == 2 && me.embed_state == "air") {
            double cost = R.reel_stamina_cost_per_sec * DT * plan.power;
            double effp = plan.power;
            if (cost > 1e-6 && stamina > 1e-9) {
                double sc = (stamina >= cost) ? 1.0 : stamina / cost;
                effp = plan.power * sc;
                stamina = std::max(0.0, stamina - cost);
            } else { effp = 0; stamina = std::min(R.max_stamina, stamina + R.stamina_regen_per_sec * DT); }
            Vec2 to_p = p - b;
            double Lh = length(to_p);
            double dz = R.ball_hand_z - bz;
            double L3 = std::hypot(Lh, dz);
            if (L3 > 0.25 && Lh > 1e-6) {
                double j = R.reel_max_impulse * effp * DT;
                double jh = j * (Lh / L3), jz = j * (dz / L3);
                Vec2 dirp = to_p / Lh;
                bv += dirp * (jh / m_b);
                bvz += jz / m_b;
                vel += dirp * (jh / m_p);
                pull += dirp * jh;
            }
        } else {
            stamina = std::min(R.max_stamina, stamina + R.stamina_regen_per_sec * DT);
        }
        // slip check (approx, this tick's pull)
        double grip = grip_of(R, stance);
        if (length(pull) / DT > grip) { slipping = true; slip_steps = std::max(slip_steps, R.slip_recovery_ticks); }
        else if (slipping) { if (--slip_steps <= 0) slipping = false; }

        // player move
        double acc = accel_of(R, stance, slipping);
        double drg = drag_of(R, stance, slipping);
        vel += planned_move * (acc * DT);
        vel = vel * std::max(0.0, 1.0 - drg * DT);
        Vec2 p_old = p;
        p += vel * DT;

        // ball move (2 substeps with segment tests per tick handled coarsely: 1 step + segment dist)
        Vec2 b_old = b;
        double vh = length(bv);
        double swing_lift = std::min(R.gravity * 0.62, 0.038 * vh * vh);
        bvz += (swing_lift - R.gravity) * DT;
        if (bz > R.ball_max_z - 0.25 && bvz > 0) bvz *= std::max(0.0, 1.0 - 12.0 * DT);
        bz += bvz * DT;
        if (bz > R.ball_max_z) { bz = R.ball_max_z; if (bvz > 0) bvz = 0; }
        b += bv * DT;
        bool b_over_ground = ctx.margin(b, (k + 1) * DT) > 0;
        if (b_over_ground) {
            if (bz <= 0.0 && bz >= -0.30) {
                bz = 0;
                bvz = (bvz < -3.0) ? -bvz * 0.20 : 0.0;
            }
            double bdrag = (bz <= 0.04 && bz >= -0.30) ? R.ball_ground_drag : R.ball_air_drag;
            bv = bv * std::max(0.0, 1.0 - bdrag * DT);
        } else {
            bv = bv * std::max(0.0, 1.0 - R.ball_air_drag * DT);
        }
        // chain constraint (straight, ignore wrap)
        {
            Vec2 d = b - p;
            double Lh = length(d);
            double L3 = std::hypot(Lh, bz - R.ball_hand_z);
            if (L3 > R.chain_length && Lh > 1e-6) {
                Vec2 dir = d / Lh;
                double excess_h = Lh - std::sqrt(std::max(0.0, R.chain_length * R.chain_length -
                                                           (bz - R.ball_hand_z) * (bz - R.ball_hand_z)));
                // Chain-taut sling: whipping beyond reach drags the player toward the ball.
                score -= std::min(excess_h, 2.0) * 1.0;
                double vel_to_ball = dot(vel, dir);
                if (vel_to_ball > 6.0) score -= (vel_to_ball - 6.0) * 0.8;
                // move both toward each other by mass weights
                double wp = (1.0 / m_p), wb = (1.0 / m_b);
                p += dir * (excess_h * wp / (wp + wb));
                b -= dir * (excess_h * wb / (wp + wb));
            }
        }
        // ball vs obstacles: segment proximity, reflect or embed-risk penalty
        {
            auto reflect_ball = [&](Vec2 obs_pt, double obs_r, bool is_wall, Vec2 wq) {
                (void)is_wall; (void)wq;
                Vec2 nrm = normalize(b - obs_pt, {1, 0});
                double vn = dot(bv, nrm);
                if (vn < 0) {
                    if (-vn >= R.pillar_embed_speed) score -= 9.0;
                    else score -= 1.2;
                    bv -= nrm * (1.85 * vn);
                }
                double min_d = obs_r + R.ball_radius;
                double d = length(b - obs_pt);
                if (d < min_d && d > 1e-6) b = obs_pt + nrm * min_d;
            };
            for (const auto& pil : ctx.v->pillars) {
                Vec2 c{pil.x, pil.y};
                if (seg_point_dist(b_old, b, c) < pil.r + R.ball_radius && length(b - c) < pil.r + R.ball_radius + 0.3)
                    reflect_ball(c, pil.r, false, c);
            }
            for (const auto& w : ctx.v->walls) {
                Vec2 q = closest_on_segment(b, {w.x1, w.y1}, {w.x2, w.y2});
                if (seg_point_dist(b_old, b, q) < w.r + R.ball_radius && length(b - q) < w.r + R.ball_radius + 0.3)
                    reflect_ball(q, w.r, true, q);
            }
        }
        // player obstacle push-out
        {
            double cl = body_clear_at(*ctx.v, p, R.player_radius);
            if (cl < 0) {
                ObstNear ob = nearest_obstacle(*ctx.v, p, R.player_radius);
                p -= ob.dir * (-cl) * 0.9;
                score -= 2.0;
            }
        }
        // enemy interactions (segment ball vs predicted enemy point at mid-time)
        for (size_t fi = 0; fi < ctx.foes.size(); ++fi) {
            const PlayerState& f = *ctx.foes[fi];
            if (!f.alive) continue;
            // body hit
            if (!hit_done[fi] && bz >= -0.65) {
                Vec2 fp = predict_body(f, t_mid);
                double d = seg_point_dist(b_old, b, fp);
                if (f.seat == (target_foe ? target_foe->seat : -99)) min_ball_foe = std::min(min_ball_foe, d);
                if (d < R.ball_radius + R.player_radius) {
                    Vec2 nrm = normalize(fp - (b_old + b) * 0.5, normalize(f.pos - b, {1, 0}));
                    double vrel = dot(bv - f.vel, nrm);
                    if (vrel > 0) {
                        hit_done[fi] = 1;
                        double dmg = vrel >= R.hit_min_speed ? (vrel - R.hit_min_speed) * R.hit_damage_scale : 0.0;
                        double reward = 5.0 + dmg * 1.5;
                        if (vrel < R.hit_min_speed) reward = 2.0 + vrel * 0.4;
                        // knockback direction approx nrm with ball vel blend
                        Vec2 kbdir = normalize(nrm * 0.7 + normalize(bv, nrm) * 0.5, nrm);
                        double raw = 1.142 * vrel;
                        double absorb = f.slipping ? 0.0 : grip_of(R, f.stance) * 0.045;
                        double eff = std::max(raw * 0.55, raw - absorb);
                        reward += knockback_bonus(ctx, f, fp, kbdir, eff, bv, b);
                        // push toward hazard shaping
                        if (target_foe && f.seat == target_foe->seat)
                            reward += std::max(0.0, dot(kbdir, target_pushdir)) * 4.0;
                        score += reward;
                        if (vrel >= 7.0) terminated = true;
                    }
                }
            }
            // ball clash
            if (!clash_done[fi] && f.embed_state == "air" && std::abs(bz - f.ball_z) <= 1.35) {
                Vec2 eb = predict_ball_pos(f, t_mid);
                double eb_z = f.ball_z + f.ball_vz * t_mid - 0.5 * R.gravity * t_mid * t_mid * 0.4;
                if (std::abs(bz - eb_z) <= 1.35) {
                    double d = seg_point_dist(b_old, b, eb);
                    if (d < 2 * R.ball_radius) {
                        Vec2 nrm = normalize(eb - (b_old + b) * 0.5, {1, 0});
                        double closing = dot(bv - f.ball_vel, nrm);
                        if (closing > 0) {
                            clash_done[fi] = 1;
                            eb_deflected[fi] = 1;
                            score += 3.0 + threat_level * 26.0 * (closing / (closing + 6.0));
                            // deflect my ball along -nrm component approx (elastic equal mass): reflect normal rel vel
                            double reln = dot(bv - f.ball_vel, nrm);
                            bv -= nrm * ((1.0 + R.ball_clash_restitution) * reln * 0.5);
                        }
                    }
                }
            }
            // enemy ball hitting my sim player
            if (!eb_deflected[fi] && f.embed_state == "air" && f.ball_z >= -0.65) {
                Vec2 eb = predict_ball_pos(f, t_mid);
                if (seg_point_dist(p_old, p, eb) < R.ball_radius + R.player_radius &&
                    seg_point_dist(b_old, b, eb) >= 2 * R.ball_radius)
                    score -= 26.0;
            }
        }
        // ball hazard / welfare
        double bm = ctx.margin(b, (k + 1) * DT);
        if (bm <= 0 && bz < -0.15) {
            score -= 2.5 + (-bz) * 5.0;
            if (bz < -0.9) score -= 12.0;
        } else if (bm > 0) {
            if (bz <= 0.04) {
                ball_low_acc += 1;
                if (!embed_pen_applied && length(b - p) > R.embed_min_dist && length(bv) < R.ground_embed_speed && k >= 2) {
                    score -= 8.5;
                    embed_pen_applied = true;
                }
            }
        }
        if (bz < 0.15 && bm > 0) score -= 0.25;
        // player safety along sim
        double pm = ctx.margin(p, (k + 1) * DT);
        if (pm <= 0) score -= 90.0;
        if (pm < 1.6) score -= (1.6 - pm) * 1.1;
        if (pm < 1.1) score -= (1.1 - pm) * 3.0;
        if (pm < 0.6) score -= (0.6 - pm) * 9.0;
        if (terminated) break;
    }
    // terminal shaping
    {
        double pm_end = ctx.margin(p, H * DT);
        if (pm_end < 2.2) {
            Vec2 sd = safe_gradient_dir(ctx, p);
            double toward_danger = -dot(vel, sd);
            if (toward_danger > 1.0) score -= (toward_danger - 1.0) * (2.2 - pm_end) * 2.2;
        }
    }
    if (min_ball_foe < 1e8) score -= std::min(min_ball_foe, 8.0) * 0.9;
    if (stamina < 15) score -= (15 - stamina) * 0.35;
    double bdist = length(b - p);
    if (bdist > 5.6) score -= (bdist - 5.6) * 1.2;
    if (bz > 0.25 && bz < 1.3) score += 0.5;
    return score;
}

// ---------------- Main decision ----------------
Action decide(const Obs& v_in, const Rules& rules) {
    Action a;
    Ctx ctx;
    ctx.v = &v_in;
    ctx.rules = &rules;
    const PlayerState* me_ptr = nullptr;
    for (const auto& p : v_in.players) if (p.seat == v_in.seat) { me_ptr = &p; break; }
    if (!me_ptr || !me_ptr->alive) return a;
    ctx.me = me_ptr;
    const PlayerState& me = *me_ptr;
    for (const auto& p : v_in.players)
        if (p.seat != me.seat && p.team != me.team && p.alive) ctx.foes.push_back(&p);

    // Update opponent/body acceleration tracking from consecutive observations.
    {
        int tk = v_in.tick;
        if (tk == 0) {
            for (int s = 0; s < 16; ++s) {
                g_accel[s][0] = g_accel[s][1] = 0;
                g_ballaccel[s][0] = g_ballaccel[s][1] = 0;
                g_prevtick[s] = -999;
            }
        }
        for (const auto& p : v_in.players) {
            int s = p.seat;
            if (s < 0 || s >= 16) continue;
            if (g_prevtick[s] == tk - 1) {
                double ax = (p.vel.x - g_prevvel[s][0]) / DT;
                double ay = (p.vel.y - g_prevvel[s][1]) / DT;
                double al = std::hypot(ax, ay);
                if (al > 30.0) { ax *= 30.0 / al; ay *= 30.0 / al; }
                g_accel[s][0] = 0.55 * g_accel[s][0] + 0.45 * ax;
                g_accel[s][1] = 0.55 * g_accel[s][1] + 0.45 * ay;
                if (p.embed_state == "air") {
                    double bx = (p.ball_vel.x - g_prevbvel[s][0]) / DT;
                    double by = (p.ball_vel.y - g_prevbvel[s][1]) / DT;
                    double bl = std::hypot(bx, by);
                    if (bl > 80.0) { bx *= 80.0 / bl; by *= 80.0 / bl; }
                    g_ballaccel[s][0] = 0.5 * g_ballaccel[s][0] + 0.5 * bx;
                    g_ballaccel[s][1] = 0.5 * g_ballaccel[s][1] + 0.5 * by;
                } else {
                    g_ballaccel[s][0] *= 0.5; g_ballaccel[s][1] *= 0.5;
                }
            } else {
                g_accel[s][0] *= 0.5; g_accel[s][1] *= 0.5;
            }
            g_prevvel[s][0] = p.vel.x; g_prevvel[s][1] = p.vel.y;
            g_prevbvel[s][0] = p.ball_vel.x; g_prevbvel[s][1] = p.ball_vel.y;
            g_prevtick[s] = tk;
        }
    }

    // shrink rate estimate
    {
        int tick = v_in.tick;
        if (tick >= rules.sudden_death_tick - 20) ctx.shrink_rate = rules.sudden_death_rate_per_sec;
        else if (tick >= rules.shrink_start_tick && v_in.arena_radius > rules.min_radius + 0.05) ctx.shrink_rate = rules.shrink_rate_per_sec;
        else ctx.shrink_rate = 0.0;
    }

    double my_margin = ctx.margin(me.pos, 0.0);
    Vec2 safe_dir = safe_gradient_dir(ctx, me.pos);

    auto move_toward = [&](Vec2 nav_target, Vec2 v_des, double stance_t) {
        Vec2 mv = choose_move(ctx, stance_t, nav_target, v_des);
        a.move_x = mv.x; a.move_y = mv.y; a.stance = stance_t;
        return mv;
    };

    // ---- Embedded: extract (braced), or grapple if slipping and anchor is inland ----
    if (me.embed_state != "air") {
        if (me.slipping) {
            Vec2 to_ball = normalize(me.ball_pos - me.pos, safe_dir);
            double m_anchor = ctx.margin(me.pos + to_ball * 1.8, 0.3);
            if (m_anchor > my_margin + 0.2 && m_anchor > 0.4) {
                a.stance = 0.0;
                a.reel_power = 0.8;
                Vec2 mv = choose_move(ctx, 0.0, me.pos + safe_dir * 2.5, safe_dir * 1.5);
                a.move_x = mv.x; a.move_y = mv.y;
            } else {
                a.stance = 1.0;
                a.reel_power = 0.0;  // braced reel is blocked while slipping; wait it out
                Vec2 mv = choose_move(ctx, 1.0, me.pos + safe_dir * 2.5, safe_dir * 1.5);
                a.move_x = mv.x; a.move_y = mv.y;
            }
            return a;
        }
        // Embedded but threatened / near edge: grapple toward an inland anchor, or abort extract and dodge.
        {
            double emb_threat = 0.0, emb_tt = 1e9;
            for (const auto* f : ctx.foes) {
                if (f->embed_state != "air" || f->ball_z < -0.55) continue;
                Vec2 rel = f->ball_pos - me.pos;
                Vec2 relv = f->ball_vel - me.vel;
                double lv2 = len2(relv);
                double ts = lv2 > 1e-6 ? clamp_val(-dot(rel, relv) / lv2, 0.0, 0.6) : 0.6;
                double closest = length(rel + relv * ts);
                double bsp = length(f->ball_vel);
                if (closest < 2.1 && bsp > 4.0) {
                    double sev = ((2.1 - closest) / 2.1) * (1.0 - ts * 0.9) * clamp_val(bsp / 11.0, 0.35, 1.25);
                    if (sev > emb_threat) { emb_threat = sev; emb_tt = ts; }
                }
            }
            bool danger = (emb_threat > 0.30 && emb_tt < 0.45);
            bool edge_escape = my_margin < 0.95;
            if (danger || edge_escape) {
                Vec2 to_ball = normalize(me.ball_pos - me.pos, safe_dir);
                double anchor_m = ctx.margin(me.pos + to_ball * 2.0, 0.3);
                double anchor_clear = body_clear_at(v_in, me.pos + to_ball * 1.5, rules.player_radius);
                if (anchor_m > my_margin + 0.35 && anchor_m > 0.55 && anchor_clear > 0.15) {
                    a.stance = 0.0;  // grapple: extract first ticks while stance falls, then sling to anchor
                    a.reel_power = 0.85;
                    Vec2 mv = choose_move(ctx, 0.0, me.pos + to_ball * 2.5, to_ball * 2.2);
                    a.move_x = mv.x; a.move_y = mv.y;
                    return a;
                }
                if (danger && my_margin < 1.0) {
                    a.stance = 0.45;
                    a.reel_power = 0.0;  // abort: full-speed dodge beats 0.25x extract shuffle
                    Vec2 mv = choose_move(ctx, 0.45, me.pos + safe_dir * 3.0, safe_dir * 3.0);
                    a.move_x = mv.x; a.move_y = mv.y;
                    return a;
                }
            }
        }
        a.stance = 1.0;
        // Extract stamina trap: progress resets on any tick with no *effective* reel.
        // Starting below the stamina needed to finish guarantees a 0-stamina reset tick.
        // Wait (regenerating 1.7/tick) until completion is affordable, then reel non-stop.
        double total_extract_cost = rules.reel_stamina_cost_per_sec * rules.extract_duration_sec;  // ~8.8
        double remaining_cost = (1.0 - me.extract_progress) * total_extract_cost;
        if (me.stamina >= remaining_cost + 1.2) {
            a.reel_power = 1.0;
        } else {
            a.reel_power = 0.0;  // regen tick(s); progress already lost/reset by engine
        }
        Vec2 mv = choose_move(ctx, 1.0, me.pos + safe_dir * 2.0, safe_dir * 1.2);
        a.move_x = mv.x; a.move_y = mv.y;
        return a;
    }

    // ---- Ball over void / sinking below deck: rescue ----
    {
        double bm = ctx.margin(me.ball_pos, 0.0);
        double zp = me.ball_z + me.ball_vz * 0.25 - 4.0 * 0.0625;
        bool void_now = (bm <= 0 && me.ball_z < -0.12) || me.ball_z < -0.28;
        bool void_soon = (bm <= 0 && zp < -0.18 && me.ball_z < 0.15);
        if (void_now || void_soon) {
            Vec2 away = normalize(me.pos - me.ball_pos, safe_dir);
            Vec2 dirv = normalize(away * 1.2 + safe_dir * 0.9, safe_dir);
            move_toward(me.pos + dirv * 3.0, dirv * 2.2, 1.0);
            double next_stance = std::min(1.0, me.stance + 0.2);
            double grip_next = grip_of(rules, next_stance);
            double Lh = length(me.ball_pos - me.pos);
            double L3 = std::hypot(Lh, rules.ball_hand_z - me.ball_z);
            double hang_per = (L3 >= rules.chain_length - 0.2) ? 19.9 : 8.95;
            double hang = hang_per * clamp_val((-me.ball_z - 0.15) / 1.15, 0.0, 1.0);
            double h_ratio = Lh / std::max(1e-6, L3);
            double max_by_grip = clamp_val((grip_next * 0.82 - hang) / std::max(1.0, 85.0 * h_ratio), 0.0, 0.85);
            Vec2 to_ball = normalize(me.ball_pos - me.pos, away);
            double m_along = ctx.margin(me.pos + to_ball * 1.2, 0.15);
            double edge_cap = (m_along < 0.7) ? 0.22 : (m_along < 1.4 ? 0.40 : 0.62);
            if (Lh < 1.6) edge_cap = std::max(edge_cap, 0.7);
            double pw = std::min(max_by_grip, edge_cap);
            if (bm > 0 && me.ball_z < -0.3) pw = std::max(pw, std::min(0.4, max_by_grip));  // lip-lift needs reel>0.1
            a.reel_power = pw;
            a.whip_power = 0.0;
            // Deep void ball: whip *toward* the ball — lift is strong, and the recoil
            // pulls us away from the ball/edge (opposite to the hang pull, easing grip).
            if (bm <= 0 && me.ball_z < -0.6 && me.stamina >= 6.0) {
                Vec2 dir_b = normalize(me.ball_pos - me.pos, away);
                double recoil_m = ctx.margin(me.pos - dir_b * 1.4, 0.15);
                if (recoil_m > 0.35) {
                    double pw_w = std::min(0.85, (grip_next * 0.8 + hang) / 72.0);
                    pw_w = std::min(pw_w, me.stamina >= 18.0 ? 0.85 : 0.6);
                    if (pw_w >= 0.25) {
                        a.whip_x = dir_b.x; a.whip_y = dir_b.y; a.whip_power = pw_w;
                        a.reel_power = std::min(pw, 0.2);
                    }
                }
            }
            return a;
        }
    }

    // ---- Slipping: brake toward safety, no pulls ----
    if (me.slipping) {
        Vec2 vdes = safe_dir * 1.6;
        // if sliding fast toward danger, vdes mostly cancel velocity
        if (dot(me.vel, safe_dir) < 0) vdes = safe_dir * 2.2;
        move_toward(me.pos + normalize(vdes, safe_dir) * 2.5, vdes, 1.0);
        return a;
    }

    // ---- Enemy ball threat ----
    double threat_level = 0.0;
    const PlayerState* threat_foe = nullptr;
    double threat_t = 1e9;
    for (const auto* f : ctx.foes) {
        if (f->embed_state != "air" || f->ball_z < -0.55) continue;
        Vec2 rel = f->ball_pos - me.pos;
        Vec2 relv = f->ball_vel - me.vel;
        double lv2 = len2(relv);
        double tstar = lv2 > 1e-6 ? clamp_val(-dot(rel, relv) / lv2, 0.0, 0.6) : 0.6;
        double closest = length(rel + relv * tstar);
        double bsp = length(f->ball_vel);
        if (closest < 2.1 && bsp > 4.0) {
            double sev = ((2.1 - closest) / 2.1) * (1.0 - tstar * 0.9) * clamp_val(bsp / 11.0, 0.35, 1.25);
            if (sev > threat_level) { threat_level = sev; threat_foe = f; threat_t = tstar; }
        }
    }

    // ---- Target selection with push direction ----
    static int lock_seat = -1;
    static int lock_until_tick = -1;
    if (v_in.tick == 0) { lock_seat = -1; lock_until_tick = -1; }
    const PlayerState* target = nullptr;
    Vec2 target_push{1, 0};
    double target_margin = 9.0, target_clear = 9.0;
    {
        double best_score = 1e18;
        for (const auto* f : ctx.foes) {
            double dist = length(f->pos - me.pos);
            double fm = ctx.margin(f->pos, 0.2);
            ObstNear ob = nearest_obstacle(v_in, f->pos, rules.player_radius);
            double sc = dist * 0.9;
            sc -= clamp_val(2.8 - fm, 0.0, 2.8) * 2.3;
            if (ob.clear < 1.6) sc -= (1.6 - ob.clear) * 2.2;
            if (f->slipping) sc -= 2.0;
            if (f->embed_state != "air") sc -= 3.2;
            sc -= (100.0 - f->hp) * 0.045;
            if (f->seat == lock_seat && v_in.tick < lock_until_tick) sc -= 1.3;
            if (sc < best_score) { best_score = sc; target = f; }
        }
        if (target) {
            lock_seat = target->seat;
            lock_until_tick = v_in.tick + 18;
            target_margin = ctx.margin(target->pos, 0.2);
            ObstNear ob = nearest_obstacle(v_in, target->pos, rules.player_radius);
            target_clear = ob.clear;
            // edge direction (min margin 2m ahead)
            Vec2 edge_dir{1, 0}; double best_m = 1e18;
            for (int i = 0; i < 16; ++i) {
                double ang = 2 * PI * i / 16.0;
                Vec2 d{std::cos(ang), std::sin(ang)};
                double m = ctx.margin(target->pos + d * 2.0, 0.35);
                if (m < best_m) { best_m = m; edge_dir = d; }
            }
            if (target_margin < 1.3) target_push = edge_dir;
            else if (ob.clear < 0.9) target_push = ob.dir;
            else if (ob.clear < 1.7) target_push = normalize(edge_dir + ob.dir, edge_dir);
            else target_push = edge_dir;
        }
    }

    // ---- Attack position sampling around target ----
    Vec2 attack_pos = me.pos;
    double nearest_foe_dist = 1e9;
    for (const auto* f : ctx.foes) nearest_foe_dist = std::min(nearest_foe_dist, length(f->pos - me.pos));
    if (target) {
        Vec2 fp = predict_body(*target, 0.25);
        double vuln = clamp_val(2.8 - target_margin, 0.0, 2.8) / 2.8;
        if (target_clear < 1.5) vuln += 0.35;
        if (target->slipping) vuln += 0.3;
        if (target->embed_state != "air") vuln += 0.4;
        vuln = clamp_val(vuln, 0.0, 1.2);
        std::vector<double> radii = (target->embed_state != "air" || target->slipping)
                                        ? std::vector<double>{2.7, 3.6, 4.6}
                                        : std::vector<double>{3.0, 4.0, 5.0};
        double best_sc = -1e18; bool found = false;
        for (double rad : radii) {
            for (int i = 0; i < 16; ++i) {
                double ang = 2 * PI * i / 16.0;
                Vec2 d{std::cos(ang), std::sin(ang)};
                Vec2 cand = fp + d * rad;
                double cm = ctx.margin(cand, ctx.shrink_rate > 0 ? 2.0 : 0.4);
                double min_cm = (v_in.arena_radius < 9.0) ? 1.25 : 0.95;
                if (cm < min_cm) continue;
                double cc = body_clear_at(v_in, cand, rules.player_radius);
                if (cc < 0.12) continue;
                Vec2 push_dir = normalize(fp - cand, target_push);
                double align = dot(push_dir, target_push);
                double sc = align * (3.0 + 7.0 * vuln) + std::min(cm, 3.0) * 0.9 +
                            std::min(cc, 2.0) * 0.5 - length(cand - me.pos) * 0.32;
                // ball path cand->foe blocked by obstacle?
                bool blocked_path = false;
                for (int sni = 1; sni <= 6; ++sni) {
                    Vec2 sp = cand + (fp - cand) * (sni / 7.0);
                    if (ball_clear_at(v_in, sp, rules.ball_radius) < 0) { blocked_path = true; break; }
                }
                if (blocked_path) sc -= 6.0;
                // prefer same-landmass attack positions over crossing bridges/water to reach the spot
                bool cross_void = false;
                for (int sni = 1; sni <= 6; ++sni) {
                    Vec2 sp = me.pos + (cand - me.pos) * (sni / 7.0);
                    if (ctx.margin(sp, 0.4) <= 0) { cross_void = true; break; }
                }
                if (cross_void) sc -= 4.0;
                if (sc > best_sc) { best_sc = sc; attack_pos = cand; found = true; }
            }
        }
        if (!found) {
            // fallback: safest sampled point behind the foe
            double fb_best = -1e18;
            Vec2 fb = fp - target_push * 4.0;
            for (int i = 0; i < 16; ++i) {
                double ang = 2 * PI * i / 16.0;
                Vec2 d{std::cos(ang), std::sin(ang)};
                Vec2 cand = fp + d * 3.6;
                double cm2 = ctx.margin(cand, 0.4);
                if (cm2 < 0.25) continue;
                if (body_clear_at(v_in, cand, rules.player_radius) < 0) continue;
                double sc2 = std::min(cm2, 3.0) * 2.0 + dot(normalize(fp - cand, target_push), target_push) * 3.0 -
                             length(cand - me.pos) * 0.2;
                if (sc2 > fb_best) { fb_best = sc2; fb = cand; }
            }
            attack_pos = fb;
        }
    } else {
        attack_pos = {0, 0};
    }
    // late sudden death: drift to origin
    Vec2 final_goal = attack_pos;
    if (v_in.tick > 640 && ctx.foes.size() > 0) {
        Vec2 org{0, 0};
        if (ctx.margin(org, 1.0) > 0.3) final_goal = attack_pos * 0.35 + org * 0.65;
    }

    Vec2 nav_target = nav_lookahead(ctx, final_goal);

    // Imminent enemy ball: dodge perpendicular to its flight (side with more margin)
    bool dodge_override = false;
    Vec2 dodge_dir{1, 0};
    if (threat_foe && threat_level > 0.32 && threat_t < 0.38 && !ctx.foes.empty()) {
        Vec2 bv = normalize(threat_foe->ball_vel, {1, 0});
        Vec2 perp{-bv.y, bv.x};
        double m1 = ctx.margin(me.pos + perp * 2.0, 0.35);
        double m2 = ctx.margin(me.pos - perp * 2.0, 0.35);
        dodge_dir = (m1 >= m2) ? perp : Vec2{-perp.x, -perp.y};
        nav_target = me.pos + dodge_dir * 3.0;
        final_goal = nav_target;
        dodge_override = true;
    }

    // ---- Tentative stance ----
    double stance_t = 0.25;
    if (my_margin < 1.4) stance_t = 0.95;
    else if (threat_level > 0.22) stance_t = 1.0;
    else if (nearest_foe_dist < 9.0) stance_t = 0.80;
    else if (nearest_foe_dist < 13.0) stance_t = 0.35;
    if (me.ball_z < 0.22) stance_t = std::max(stance_t, 0.68);
    // foe close behind us (toward danger side): brace against the push
    if (my_margin < 2.4) {
        for (const auto* f : ctx.foes) {
            Vec2 tof = f->pos - me.pos;
            if (length(tof) < 5.5 && dot(normalize(tof, safe_dir), safe_dir) < -0.25) {
                stance_t = std::max(stance_t, 0.95);
                break;
            }
        }
    }

    // ---- Desired velocity & movement ----
    double vmax = stance_t < 0.4 ? 6.0 : (stance_t < 0.7 ? 4.2 : 2.9);
    if (threat_level > 0.3) vmax = std::max(vmax, 3.4);
    Vec2 to_nav = nav_target - me.pos;
    Vec2 v_des = to_nav * 1.5;
    if (length(v_des) > vmax) v_des = normalize(v_des) * vmax;
    double dist_goal = length(final_goal - me.pos);
    if (length(nav_target - final_goal) < 0.05 && dist_goal < 2.0)
        v_des = v_des * clamp_val(dist_goal / 2.0, 0.12, 1.0);
    if (my_margin < 2.2) {
        Vec2 inward = normalize(-me.pos, safe_dir);
        Vec2 blend = normalize(safe_dir * 0.6 + inward * 0.8, safe_dir);
        v_des += blend * ((2.2 - my_margin) * 2.0);
        double cap = vmax + 1.0;
        if (length(v_des) > cap) v_des = normalize(v_des) * cap;
    }
    if (dodge_override) v_des = dodge_dir * 3.4;
    Vec2 planned_move = choose_move(ctx, stance_t, nav_target, v_des);
    a.move_x = planned_move.x; a.move_y = planned_move.y;
    a.stance = stance_t;

    // ---- Whip / reel planning (MPC-lite) ----
    if (me.embed_state == "air") {
        std::vector<Plan> plans;
        auto add_whip = [&](Vec2 desired_dir, double speed, int dur, double power) {
            if (length(desired_dir) < 1e-6) return;
            Vec2 d = normalize(desired_dir);
            Vec2 desired_vel = d * speed;
            Vec2 delta = desired_vel - me.ball_vel;
            Vec2 wdir = length(delta) < 0.8 ? d : normalize(delta);
            plans.push_back(Plan{1, wdir, power, dur, 0});
        };
        if (target) {
            struct LC { double lead, speed; int dur; double power; };
            const LC leads[] = {{0.12, 16, 4, 0.95}, {0.25, 14, 6, 0.9}, {0.25, 18, 3, 1.0},
                                {0.40, 12, 7, 0.85}, {0.60, 13, 8, 0.85}};
            bool far_target = length(target->pos - me.pos) > 9.5;
            for (auto& lc : leads) {
                if (far_target && lc.lead < 0.6) continue;  // beyond chain reach: approach on foot, don't sling
                Vec2 fp = predict_body(*target, lc.lead);
                Vec2 d = normalize(fp - me.ball_pos, normalize(fp - me.pos, {1, 0}));
                add_whip(d, lc.speed, lc.dur, lc.power);
            }
            // angular offsets around the 0.25-lead aim
            if (!far_target) {
                Vec2 fp25 = predict_body(*target, 0.25);
                Vec2 d25 = normalize(fp25 - me.ball_pos, normalize(fp25 - me.pos, {1, 0}));
                add_whip(rotate2(d25, 0.30), 16, 4, 0.95);
                add_whip(rotate2(d25, -0.30), 16, 4, 0.95);
                add_whip(rotate2(d25, 0.15), 15, 5, 0.9);
                add_whip(rotate2(d25, -0.15), 15, 5, 0.9);
            }
        }
        if (threat_foe && threat_level > 0.12) {
            Vec2 bvdir = normalize(threat_foe->ball_vel, {1, 0});
            Vec2 block_pt = me.pos - bvdir * 2.3;
            Vec2 d = normalize(block_pt - me.ball_pos, block_pt - me.pos);
            add_whip(d, 15, 4, 0.95);
            add_whip(d, 12, 7, 0.9);
            Vec2 intercept_pt = threat_foe->ball_pos + threat_foe->ball_vel * (threat_t * 0.65);
            Vec2 d2 = normalize(intercept_pt - me.ball_pos, d);
            add_whip(d2, 16, 4, 0.95);
        }
        // tangent / radial swing-building
        {
            Vec2 rel = me.ball_pos - me.pos;
            if (length(rel) > 0.4) {
                Vec2 tang{-normalize(rel).y, normalize(rel).x};
                add_whip(tang, 12, 4, 0.85);
                add_whip({-tang.x, -tang.y}, 12, 4, 0.85);
                add_whip(normalize(rel), 10, 3, 0.8);
            }
        }
        // lift toward a safe ball direction
        {
            Vec2 sd = safe_gradient_dir(ctx, me.ball_pos, 1.5);
            Vec2 toward = target ? normalize(target->pos - me.ball_pos, sd) : sd;
            Vec2 d = normalize(sd * 0.8 + toward * 0.55, sd);
            add_whip(d, 7, 2, 0.7);
        }
        // side-lift plans: whip sideways (lift without recoil toward/away from foe axis)
        {
            Vec2 sd = safe_gradient_dir(ctx, me.pos);
            Vec2 perp{-sd.y, sd.x};
            plans.push_back(Plan{1, perp, 0.65, 2, 0});
            plans.push_back(Plan{1, {-perp.x, -perp.y}, 0.65, 2, 0});
        }
        // reel plans
        double bdist = length(me.ball_pos - me.pos);
        Vec2 rel_dir = normalize(me.ball_pos - me.pos, {1, 0});
        bool ball_receding = dot(me.ball_vel, rel_dir) > 2.0;
        if (bdist > 2.8 || ball_receding || me.ball_z < 0.35) {
            plans.push_back(Plan{2, rel_dir, 0.75, 4, 0});
            plans.push_back(Plan{2, rel_dir, 1.0, 7, 0});
        }

        Plan none_plan{0, {1, 0}, 0.0, 0, 0};
        double none_score = simulate_plan(ctx, none_plan, planned_move, stance_t, target, target_push, threat_level);
        Plan best = none_plan;
        double best_score = none_score;
        for (auto& pl : plans) {
            // Soft stamina floor: at near-zero stamina only short whips (pulse-lift), unless defending.
            if (pl.type == 1 && me.stamina < 5 && threat_level < 0.35 && me.ball_z > 0.25) continue;
            if (pl.type == 1 && me.stamina < 10 && threat_level < 0.30 && pl.dur > 5) continue;
            if (pl.type == 1 && me.stamina < 16 && threat_level < 0.45 && pl.dur > 3) continue;
            double sc = simulate_plan(ctx, pl, planned_move, stance_t, target, target_push, threat_level);
            if (sc > best_score) { best_score = sc; best = pl; }
        }
        double need_margin = (best.type == 1) ? 1.5 : 1.0;
        if (best.type == 1 && threat_level > 0.35) need_margin += 5.0;
        if (best.type != 0 && best_score > none_score + need_margin) {
            double stance_chosen = stance_t;
            if (best.type == 1) stance_chosen = std::max(stance_t, best.power >= 0.55 ? 0.95 : 0.8);
            else stance_chosen = std::max(stance_t, 0.85);
            double next_stance = clamp_val(me.stance + clamp_val(stance_chosen - me.stance, -0.2, 0.2), 0.0, 1.0);
            double grip_next = grip_of(rules, next_stance);
            if (best.type == 1) {
                double max_p = clamp_val((grip_next - 14.0) / 72.0, 0.0, 1.0);
                double pw = std::min(best.power, max_p);
                // Narrow-ground veto: recoil must not point straight off a bridge/island edge.
                bool recoil_ok = true;
                if (my_margin < 1.3) {
                    double recoil_m = ctx.margin(me.pos - best.dir * 1.3, 0.15);
                    if (recoil_m < 0.25) recoil_ok = false;
                }
                if (pw >= 0.18 && recoil_ok) {
                    a.whip_x = best.dir.x; a.whip_y = best.dir.y; a.whip_power = pw;
                }
                a.stance = stance_chosen;
            } else {
                double Lh = length(me.ball_pos - me.pos);
                double L3 = std::hypot(Lh, rules.ball_hand_z - me.ball_z);
                double hr = Lh / std::max(1e-6, L3);
                double max_p = clamp_val((grip_next - 12.0) / std::max(1.0, 85.0 * hr), 0.0, 1.0);
                double pw = std::min(best.power, max_p);
                if (pw >= 0.12) a.reel_power = pw;
                a.stance = stance_chosen;
            }
        }
        // imminent ground embed: force a lift whip if MPC chose nothing
        if (a.whip_power <= 0.01 && a.reel_power <= 0.01 && me.embed_state == "air") {
            double bm = ctx.margin(me.ball_pos, 0.0);
            if (bm > 0 && me.ball_z <= 0.06 && length(me.ball_vel) < 5.0 && bdist > 2.6 && me.stamina >= 14) {
                Vec2 rel = me.ball_pos - me.pos;
                Vec2 tang = normalize({-rel.y, rel.x}, {1, 0});
                if (dot(me.ball_vel, tang) < 0) tang = {-tang.x, -tang.y};
                Vec2 sd = safe_gradient_dir(ctx, me.ball_pos, 1.5);
                // Pick the lift direction whose recoil stays on safe ground (both tangents / blends).
                Vec2 d = normalize(tang * 0.8 + sd * 0.5, tang);
                {
                    Vec2 cands[4] = {d, tang, {-tang.x, -tang.y},
                                     normalize(tang * 0.8 - sd * 0.5, tang)};
                    double bd = -1e18;
                    for (auto& cd : cands) {
                        double rm = ctx.margin(me.pos - cd * 1.5, 0.15);
                        double sc = rm + dot(cd, tang) * 0.3;
                        if (sc > bd) { bd = sc; d = cd; }
                    }
                    if (ctx.margin(me.pos - d * 1.5, 0.15) < 0.2) {
                        // no safe lift direction: skip force whip rather than recoil off a bridge/edge
                        d = {0, 0};
                    }
                }
                double stance_chosen = std::max(a.stance, 0.9);
                double next_stance = clamp_val(me.stance + clamp_val(stance_chosen - me.stance, -0.2, 0.2), 0.0, 1.0);
                double max_p = clamp_val((grip_of(rules, next_stance) - 14.0) / 72.0, 0.0, 1.0);
                double pw = std::min(0.7, max_p);
                if (pw >= 0.18 && length(d) > 1e-6) {
                    a.whip_x = d.x; a.whip_y = d.y; a.whip_power = pw; a.stance = stance_chosen;
                }
            }
        }
    }
    (void)threat_t;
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
