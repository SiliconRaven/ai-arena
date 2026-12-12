// AI Chain Arena bot v1 - "iron wall flail"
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

constexpr double PI2 = 6.28318530717958647692;
constexpr double DT = 0.05;
constexpr double M_P = 1.225;
constexpr double M_B = 1.175;

struct World {
    int tick = 0;
    int seat = 0;
    int n = 0;
    double radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PlayerState> pl;
};

World parse_obs(const chain_json::Value& o) {
    World w;
    w.tick = static_cast<int>(o.get_int("tick", 0));
    w.seat = static_cast<int>(o.get_int("seat", 0));
    w.radius = o.get_number("arena_radius", 14.0);
    auto parse_pf = [](const chain_json::Value& pv, const std::string& role) {
        Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
        return Platform{pv.get_string("kind", "circle"), role,
                        pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                        pv.get_number("hx"), pv.get_number("hy"), u.x, u.y};
    };
    if (const auto* a = o.find("platforms"); a && a->is_array())
        for (const auto& pv : a->arr_val)
            if (pv.is_object()) w.platforms.push_back(parse_pf(pv, pv.get_string("role", "island")));
    if (const auto* a = o.find("pits"); a && a->is_array())
        for (const auto& pv : a->arr_val)
            if (pv.is_object()) w.pits.push_back(parse_pf(pv, "pit"));
    if (const auto* a = o.find("pillars"); a && a->is_array())
        for (const auto& p : a->arr_val)
            if (p.is_object()) w.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    if (const auto* a = o.find("walls"); a && a->is_array())
        for (const auto& q : a->arr_val)
            if (q.is_object())
                w.walls.push_back({q.get_number("x1"), q.get_number("y1"), q.get_number("x2"),
                                   q.get_number("y2"), q.get_number("r", 0.8)});
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& p : a->arr_val) if (p.is_object()) w.n = std::max(w.n, static_cast<int>(p.get_int("seat", 0)) + 1);
        w.pl.assign(std::max(1, w.n), PlayerState{});
        for (const auto& p : a->arr_val) {
            if (!p.is_object()) continue;
            int s = static_cast<int>(p.get_int("seat", 0));
            if (s < 0 || s >= static_cast<int>(w.pl.size())) continue;
            PlayerState& st = w.pl[s];
            st.seat = s;
            st.team = static_cast<int>(p.get_int("team", s));
            st.alive = p.get_bool("alive", true);
            st.pos = {p.get_number("x"), p.get_number("y")};
            st.vel = {p.get_number("vx"), p.get_number("vy")};
            st.hp = p.get_number("hp", 100.0);
            st.stamina = p.get_number("stamina", 100.0);
            st.stance = p.get_number("stance", 0.5);
            st.slipping = p.get_bool("slipping", false);
        }
    }
    if (w.pl.empty()) w.pl.assign(1, PlayerState{});
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int s = static_cast<int>(b.get_int("owner_seat", -1));
            if (s < 0 || s >= static_cast<int>(w.pl.size())) continue;
            PlayerState& st = w.pl[s];
            st.ball_pos = {b.get_number("x"), b.get_number("y")};
            st.ball_vel = {b.get_number("vx"), b.get_number("vy")};
            st.ball_z = b.get_number("z", 0.65);
            st.ball_vz = b.get_number("vz", 0.0);
            st.embed_state = b.get_string("embed", "air");
            st.extract_progress = b.get_number("extract", 0.0);
            st.chain_wrap.clear();
            if (const auto* wr = b.find("wrap"); wr && wr->is_array())
                for (const auto& wp : wr->arr_val)
                    if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() && wp.arr_val[1].is_number())
                        st.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
        }
    }
    return w;
}

double gmargin(const World& w, const Vec2& p, double radius) {
    double m_outer = radius - length(p);
    double m_pit = 1e9;
    for (const auto& h : w.pits) m_pit = std::min(m_pit, -platform_signed_dist(h, p));
    if (!w.platforms.empty()) {
        double m_island = -1e9, m_bridge = -1e9;
        for (const auto& pf : w.platforms) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") m_bridge = std::max(m_bridge, sd);
            else m_island = std::max(m_island, sd);
        }
        return std::min(m_outer, std::max(m_bridge, std::min(m_island, m_pit)));
    }
    return std::min(m_outer, m_pit);
}

bool on_ground(const World& w, const Vec2& p, double radius) {
    return gmargin(w, p, radius) >= 0.0;
}

double clearance(const World& w, const Vec2& p, double rad) {
    double mc = 1e9;
    for (const auto& q : w.pillars) mc = std::min(mc, length(p - Vec2{q.x, q.y}) - (q.r + rad));
    for (const auto& q : w.walls)
        mc = std::min(mc, length(p - closest_on_segment(p, {q.x1, q.y1}, {q.x2, q.y2})) - (q.r + rad));
    return mc;
}

struct SimRes {
    double min_m = -1e9;
    double min_c = -1e9;
    Vec2 pos{0, 0};
    Vec2 vel{0, 0};
};

double shrink_rate(const World& w, const Rules& r) {
    if (w.tick >= r.sudden_death_tick) return r.sudden_death_rate_per_sec;
    if (w.tick >= r.shrink_start_tick && w.radius > r.min_radius + 0.05) return r.shrink_rate_per_sec;
    return 0.0;
}

SimRes sim_body(const World& w, const Rules& r, Vec2 p, Vec2 v, double stance, Vec2 mv,
                Vec2 impulse, int ticks = 8) {
    SimRes res;
    res.min_m = 1e9;
    res.min_c = 1e9;
    double accel = lerp(r.move_accel_light, r.move_accel_braced, stance);
    double drag = lerp(r.ground_drag_light, r.ground_drag_braced, stance);
    double sdt = DT / r.physics_substeps;
    double rate = shrink_rate(w, r);
    for (int t = 0; t < ticks; ++t) {
        v += impulse;
        double rad = std::max(0.0, w.radius - rate * DT * (t + 1));
        for (int s = 0; s < r.physics_substeps; ++s) {
            v += mv * (accel * sdt);
            v = v * std::max(0.0, 1.0 - drag * sdt);
            p += v * sdt;
            res.min_m = std::min(res.min_m, gmargin(w, p, rad));
            res.min_c = std::min(res.min_c, clearance(w, p, r.player_radius));
        }
    }
    res.pos = p;
    res.vel = v;
    return res;
}

Vec2 pick_move(const World& w, const Rules& r, const PlayerState& me, double stance,
               Vec2 impulse, Vec2 want) {
    std::vector<Vec2> cand;
    cand.push_back({0.0, 0.0});
    for (int i = 0; i < 20; ++i) {
        double ang = PI2 * i / 20.0;
        cand.push_back({std::cos(ang), std::sin(ang)});
    }
    Vec2 best{0, 0};
    double best_score = -1e18;
    for (const Vec2& c : cand) {
        SimRes s = sim_body(w, r, me.pos, me.vel, stance, c, impulse, 7);
        double sc = 2.0 * dot(c, want);
        // safety: hard penalty for landing near/over a ledge
        double m = std::min(gmargin(w, me.pos, w.radius), s.min_m);
        if (m < 0.85) sc += 6.0 * (m - 0.85);
        if (m < 0.12) sc -= 40.0 * (0.12 - m);
        sc += 0.10 * std::min(6.0, m);
        if (s.min_c < 0.0) sc += 2.0 * s.min_c;
        // Standing close to a pillar/wall lets an enemy hammer crush us instantly.
        if (s.min_c < 2.0) sc -= 0.9 * (2.0 - s.min_c);
        // prefer reducing speed when close to a ledge
        if (m < 2.0) sc -= 0.25 * length(s.vel);
        // small penalty for dithering
        if (length(c) < 1e-6) sc += 0.12;
        if (sc > best_score) { best_score = sc; best = c; }
    }
    return best;
}
// ---- Lightweight forward model of our own body + ball (mirrors Engine::step) ----------
struct Sim {
    Vec2 p{0, 0}, v{0, 0}, b{0, 0}, bv{0, 0};
    double z = 0.65, vz = 0.0, stance = 0.5, stam = 100.0;
    double m_min = 1e9;
    double c_min = 1e9;
    double void_pen = 0.0;
    double low_pen = 0.0;
};

struct Cand {
    Action a;
    int hold = 3;
};

void sim_step(Sim& s, const World& w, const Rules& r, const Action& act,
              double target_stance, Vec2 mdir, int t) {
    double sdt = DT / r.physics_substeps;
    double rate = shrink_rate(w, r);
    double rad = std::max(0.0, w.radius - rate * DT * (t + 1));
    s.stance = clamp_val(s.stance + clamp_val(target_stance - s.stance, -0.2, 0.2), 0.0, 1.0);
    double wl = length(Vec2{act.whip_x, act.whip_y});
    double wp = (wl > 1e-6 && act.whip_power > 0.01) ? act.whip_power : 0.0;
    double rp = (act.reel_power > 0.01) ? act.reel_power : 0.0;
    double cost = r.whip_stamina_cost_per_sec * DT * wp + r.reel_stamina_cost_per_sec * DT * rp;
    if (cost > 1e-6 && s.stam > 1e-9) {
        double scale = (s.stam >= cost) ? 1.0 : s.stam / cost;
        s.stam = std::max(0.0, s.stam - cost * scale);
        wp *= scale;
        rp *= scale;
    } else {
        wp = rp = 0.0;
        s.stam = std::min(r.max_stamina, s.stam + r.stamina_regen_per_sec * DT);
    }
    if (wp > 1e-6) {
        Vec2 wd = normalize({act.whip_x, act.whip_y}, {1, 0});
        double j = r.whip_max_impulse * wp * DT;
        s.bv += wd * (j / M_B);
        s.v -= wd * (j / M_P);
        double lift = (s.z <= r.ball_max_z - 0.45) ? 1.0
                                                   : clamp_val((r.ball_max_z - s.z) / 0.45, 0.0, 1.0);
        s.vz += r.whip_lift_accel * wp * DT * lift;
    }
    if (rp > 1e-6) {
        Vec2 dp = normalize(s.b - s.p, {1, 0});
        double dz = r.ball_hand_z - s.z;
        double lh = length(s.b - s.p);
        double l3 = std::max(0.25, std::hypot(lh, dz));
        double hr = lh / l3, zr = dz / l3;
        double j = r.reel_max_impulse * rp * DT;
        s.bv -= dp * (j * hr / M_B);
        s.vz += j * zr / M_B;
        s.v += dp * (j * hr / M_P);
    }
    double accel = lerp(r.move_accel_light, r.move_accel_braced, s.stance);
    double drag = lerp(r.ground_drag_light, r.ground_drag_braced, s.stance);
    for (int sub = 0; sub < r.physics_substeps; ++sub) {
        s.v += mdir * (accel * sdt);
        s.v = s.v * std::max(0.0, 1.0 - drag * sdt);
        s.p += s.v * sdt;
        s.m_min = std::min(s.m_min, gmargin(w, s.p, rad));
        s.c_min = std::min(s.c_min, clearance(w, s.p, r.player_radius));
        s.b += s.bv * sdt;
        double vh = length(s.bv);
        double swing = std::min(r.gravity * 0.62, 0.038 * vh * vh);
        s.vz += (swing - r.gravity) * sdt;
        if (s.z > r.ball_max_z - 0.25 && s.vz > 0.0) s.vz *= std::max(0.0, 1.0 - 12.0 * sdt);
        s.z += s.vz * sdt;
        if (s.z > r.ball_max_z) { s.z = r.ball_max_z; if (s.vz > 0.0) s.vz = 0.0; }
        bool over = gmargin(w, s.b, rad) >= 0.0;
        if (!over) s.void_pen += 0.06;  // ball over the abyss: it will eventually drag us out
        double bdrag;
        if (over) {
            if (s.z < -0.30) {
                if (rp > 0.1) { s.z = std::min(0.0, s.z + 4.2 * sdt); s.vz = std::max(s.vz, 4.2); }
            } else if (s.z <= 0.0) {
                s.z = 0.0;
                s.vz = (s.vz < -3.0) ? -s.vz * 0.20 : 0.0;
            }
            bdrag = (s.z <= 0.04 && s.z >= -0.30) ? r.ball_ground_drag : r.ball_air_drag;
        } else {
            bdrag = r.ball_air_drag;
            s.vz *= std::max(0.0, 1.0 - 0.15 * sdt);
        }
        s.bv = s.bv * std::max(0.0, 1.0 - bdrag * sdt);
        // void hanging weight
        Vec2 dp = normalize(s.b - s.p, {1, 0});
        double lh = length(s.b - s.p);
        double dzc = s.z - r.ball_hand_z;
        double l3 = std::hypot(lh, dzc);
        if ((!over && s.z < -0.15) || s.z < -0.30) {
            double frac = clamp_val((-s.z - 0.15) / 1.15, 0.0, 1.0);
            double taut = (l3 >= r.chain_length - 0.20) ? 1.0 : 0.45;
            double f = (r.ball_mass + 0.65 * r.chain_mass) * r.gravity * frac * taut;
            s.v += dp * (f * sdt / M_P);
            s.void_pen += 0.35 * sdt;
            if (s.z < -0.2) s.void_pen += (-0.2 - s.z) * 0.05;
        }
        // taut chain
        if (l3 > r.chain_length && l3 > 1e-9) {
            double excess = l3 - r.chain_length;
            double hr = lh / l3, zr = dzc / l3;
            double wsum = hr * hr / M_P + 1.0 / M_B;
            double lam = excess / wsum;
            s.p += dp * (lam * hr / M_P);
            s.b -= dp * (lam * hr / M_B);
            s.z -= lam * zr / M_B;
            if (s.z > r.ball_max_z) s.z = r.ball_max_z;
            double vrel = -hr * dot(s.v, dp) + hr * dot(s.bv, dp) + zr * s.vz;
            if (vrel > 0.0) {
                double jt = vrel * (1.0 - r.tension_damping) / wsum;
                s.v += dp * (jt * hr / M_P);
                s.bv -= dp * (jt * hr / M_B);
                s.vz -= jt * zr / M_B;
            }
        }
        s.low_pen = std::max(s.low_pen, std::max(0.0, 0.45 - s.z));
    }
}

Vec2 foe_pred(const World& w, const Rules& r, const PlayerState& e, double t) {
    double sdt = DT / r.physics_substeps;
    double drag = lerp(r.ground_drag_light, r.ground_drag_braced, e.stance);
    double f = std::pow(std::max(0.0, 1.0 - drag * sdt), r.physics_substeps);
    Vec2 off = e.vel * ((1.0 - std::pow(f, t)) / std::max(0.1, drag));
    return e.pos + off;
}

double evaluate(const World& w, const Rules& r, const PlayerState& me,
                const std::vector<int>& foes, const Cand& c, double target_stance, Vec2 mdir) {
    Sim s;
    s.p = me.pos; s.v = me.vel; s.b = me.ball_pos; s.bv = me.ball_vel;
    s.z = me.ball_z; s.vz = me.ball_vz; s.stance = me.stance; s.stam = me.stamina;
    double score = 0.0;
    double best_d = 1e9;
    // How exposed are we to enemy hammers right now?
    double menace = 0.0;
    for (int f : foes) {
        const PlayerState& e = w.pl[f];
        if (e.embed_state != "air") continue;
        double d = length(e.ball_pos - me.pos);
        if (d < 9.0) menace = std::max(menace, (9.0 - d) * 0.4 + length(e.ball_vel) * 0.08);
    }
    const int H = 9;
    for (int t = 0; t < H; ++t) {
        Action a = (t < c.hold) ? c.a : Action{};
        sim_step(s, w, r, a, target_stance, mdir, t);
        // Penalty for standing in the path of an enemy hammer (and reward for shielding).
        for (int f : foes) {
            const PlayerState& e = w.pl[f];
            if (e.embed_state != "air" || e.ball_z < -0.65) continue;
            Vec2 eb = e.ball_pos + e.ball_vel * DT * (t + 1);
            Vec2 to_me = s.p - eb;
            double hd = length(to_me);
            double closing = dot(e.ball_vel, normalize(to_me, {1, 0}));
            if (hd < 2.6 && closing > 4.0 && t < 6) {
                double exposed = (2.6 - hd) * (closing / 10.0);
                // Our own ball can intercept it.
                double shield = 0.0;
                Vec2 bp = s.b;
                double dist_to_line = length(bp - (eb + normalize(e.ball_vel, {1, 0}) *
                                                  std::max(0.0, dot(bp - eb, normalize(e.ball_vel, {1, 0})))));
                if (dist_to_line < 1.6) shield = 0.75;
                score -= 5.0 * exposed * (1.0 - shield);
            }
            // Keep our own ball as a shield between us and the nearest threat.
            if (t < 6 && menace > 1.0) {
                Vec2 to_threat = normalize(e.ball_pos - s.p, {1, 0});
                double bd = length(s.b - s.p);
                double align = dot(normalize(s.b - s.p, {1, 0}), to_threat);
                if (bd < 3.5 && align > 0.25) score += 0.45 * align;
                else if (bd > 4.5) score -= 0.18;
            }
        }
        // Hit quality against predicted enemy positions.
        for (int f : foes) {
            const PlayerState& e = w.pl[f];
            Vec2 ep = foe_pred(w, r, e, t + 1);
            double d = length(ep - s.b);
            best_d = std::min(best_d, d);
            double rad = std::max(0.0, w.radius - shrink_rate(w, r) * DT * (t + 1));
            if (d < r.ball_radius + r.player_radius + 0.05 && s.z > -0.65) {
                Vec2 nrm = normalize(ep - s.b, {1, 0});
                double vrel = dot(s.bv - e.vel, nrm);
                if (vrel > r.hit_min_speed) {
                    double dmg = (vrel - r.hit_min_speed) * r.hit_damage_scale;
                    score += 0.035 * dmg;
                    if (dmg >= e.hp) score += 2.5;
                    double beyond = gmargin(w, ep + nrm * 2.6, rad);
                    if (beyond < 0.0) score += 2.2;
                    else if (beyond < 1.2) score += 0.7;
                } else if (vrel > 0.0) {
                    score += 0.12;
                }
            }
            // Deflect an incoming hammer with our ball.
            if (e.embed_state == "air" && e.ball_z > -0.65 && t < 4) {
                Vec2 eb = e.ball_pos + e.ball_vel * DT * (t + 1);
                if (length(eb - s.b) < 1.6 && std::abs(e.ball_z - s.z) < 1.35) {
                    double closing = length(s.bv - e.ball_vel);
                    if (closing > 6.0) score += 1.0;
                }
            }
        }
    }
    // Shape rewards: fast, airborne ball; safe body; stamina reserve.
    score += 0.035 * std::min(24.0, length(s.bv));
    if (s.z > 0.35 && s.z < 1.35) score += 0.35;
    double final_bd = length(s.b - s.p);
    if (menace > 1.0 && final_bd > 3.5) score -= 0.30 * (final_bd - 3.5);
    score -= 1.4 * s.low_pen;
    score -= 2.5 * s.void_pen;
    if (s.m_min < 0.9) score -= (0.9 - s.m_min) * 6.0;
    if (s.m_min < 0.0) score -= 12.0;
    // When hammers are nearby, insist on a deep cushion of ground behind us.
    if (menace > 1.0) score -= 0.45 * std::max(0.0, 5.0 - s.m_min);
    // Hammer crush: never let an enemy pin us against an obstacle.
    if (s.c_min < 2.0) score -= (2.0 - s.c_min) * (0.7 + 0.35 * menace);
    if (s.stam < 18.0) score -= (18.0 - s.stam) * 0.10;
    score -= 0.012 * std::max(0.0, 100.0 - s.stam);
    score -= 0.004 * best_d;
    // Reward net progress toward the middle (includes whip recoil!).
    double rr0 = length(me.pos);
    if (rr0 > 3.2) score += 0.16 * clamp_val(rr0 - length(s.p), -4.0, 4.0);
    // Slight preference for cheaper actions; while repositioning, avoid costly wild swings.
    double wp = c.a.whip_power, rp = c.a.reel_power;
    double extra = (rr0 > 4.5 && menace > 0.5) ? 0.35 : 0.0;
    score -= (0.10 + extra) * wp * c.hold + 0.04 * rp * c.hold;
    return score;
}

// ---- Coarse Dijkstra navigation over the real (rotated) geometry -----------------------
constexpr int NAV_N = 64;
constexpr double NAV_CELL = 0.5;
constexpr double NAV_HALF = NAV_N * NAV_CELL * 0.5;

struct NavGrid {
    std::vector<float> cost;
    std::vector<float> margin;
    double radius = -100;
    int npil = -1, nwal = -1;
};

Vec2 nav_cell_center(int i, int j) {
    return {(i + 0.5) * NAV_CELL - NAV_HALF, (j + 0.5) * NAV_CELL - NAV_HALF};
}

NavGrid& nav_grid(const World& w, const Rules& r) {
    static NavGrid g;
    bool stale = (g.cost.empty() || std::fabs(g.radius - w.radius) > 0.30 ||
                  g.npil != static_cast<int>(w.pillars.size()) || g.nwal != static_cast<int>(w.walls.size()));
    if (!stale) return g;
    g.radius = w.radius;
    g.npil = static_cast<int>(w.pillars.size());
    g.nwal = static_cast<int>(w.walls.size());
    const int N = NAV_N * NAV_N;
    g.margin.assign(N, -1e9f);
    g.cost.assign(N, 1e30f);
    std::vector<char> ok(N, 0);
    std::vector<float> risk(N, 0.f);
    for (int i = 0; i < NAV_N; ++i) {
        for (int j = 0; j < NAV_N; ++j) {
            int k = i * NAV_N + j;
            Vec2 p = nav_cell_center(i, j);
            double m = gmargin(w, p, w.radius);
            g.margin[k] = static_cast<float>(m);
            if (m < 0.35) continue;
            double c = clearance(w, p, r.player_radius);
            if (c < 0.15) continue;
            ok[k] = 1;
            // Prefer deep ground and open space.
            risk[k] = static_cast<float>(1.0 + 1.6 * std::max(0.0, 1.6 - m) / 1.6 +
                                         0.5 * std::max(0.0, 1.5 - c));
        }
    }
    using QI = std::pair<float, int>;
    std::priority_queue<QI, std::vector<QI>, std::greater<QI>> pq;
    for (int i = 0; i < NAV_N; ++i) {
        for (int j = 0; j < NAV_N; ++j) {
            int k = i * NAV_N + j;
            if (!ok[k]) continue;
            Vec2 p = nav_cell_center(i, j);
            // Only the very centre cell is the goal: in sudden death the ring
            // collapses to radius 0 and survivors are ordered by distance to origin.
            if (length(p) < 0.36) { g.cost[k] = 0.f; pq.push({0.f, k}); }
        }
    }
    const int di[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    const int dj[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    while (!pq.empty()) {
        auto [d, k] = pq.top(); pq.pop();
        if (d > g.cost[k] + 1e-6f) continue;
        int i = k / NAV_N, j = k % NAV_N;
        for (int q = 0; q < 8; ++q) {
            int ni = i + di[q], nj = j + dj[q];
            if (ni < 0 || ni >= NAV_N || nj < 0 || nj >= NAV_N) continue;
            int nk = ni * NAV_N + nj;
            if (!ok[nk]) continue;
            double step = NAV_CELL * ((q < 4) ? 1.0 : 1.41421356) *
                          (0.5 * (risk[k] + risk[nk]));
            float nd = static_cast<float>(d + step);
            if (nd < g.cost[nk]) { g.cost[nk] = nd; pq.push({nd, nk}); }
        }
    }
    return g;
}

Vec2 nav_dir(const World& w, const Rules& r, const Vec2& p) {
    NavGrid& g = nav_grid(w, r);
    int ci = static_cast<int>((p.x + NAV_HALF) / NAV_CELL);
    int cj = static_cast<int>((p.y + NAV_HALF) / NAV_CELL);
    ci = std::max(0, std::min(NAV_N - 1, ci));
    cj = std::max(0, std::min(NAV_N - 1, cj));
    // Within 3 m of the hub, drive straight at the exact origin (no plateau).
    if (length(p) < 3.0) return length(p) < 0.12 ? Vec2{0, 0} : normalize(-p, {1, 0});
    double here = g.cost[ci * NAV_N + cj];
    if (here < 0.2) return {0, 0};
    double best = 1e30;
    Vec2 best_dir{0, 0};
    for (int di = -2; di <= 2; ++di) {
        for (int dj = -2; dj <= 2; ++dj) {
            int i = ci + di, j = cj + dj;
            if (i < 0 || i >= NAV_N || j < 0 || j >= NAV_N) continue;
            double c = g.cost[i * NAV_N + j];
            if (c > 1e20) continue;
            Vec2 cp = nav_cell_center(i, j);
            double d = length(cp - p);
            double sc = c + 0.35 * d + 0.12 * std::max(0.0, 1.2 - g.margin[i * NAV_N + j]);
            if (sc < best - 0.02) { best = sc; best_dir = normalize(cp - p, {0, 0}); }
        }
    }
    if (best > 1e20 || length(best_dir) < 1e-9) return normalize(-p, {1, 0});
    return best_dir;
}

Action decide(const World& w, const Rules& r) {
    Action a;
    a.stance = 1.0;
    if (w.seat < 0 || w.seat >= static_cast<int>(w.pl.size())) return a;
    const PlayerState& me = w.pl[w.seat];
    if (!me.alive) return a;

    std::vector<int> foes;
    for (int i = 0; i < static_cast<int>(w.pl.size()); ++i)
        if (w.pl[i].alive && i != w.seat && w.pl[i].team != me.team) foes.push_back(i);

    Vec2 to_center = normalize(-me.pos, {1.0, 0.0});
    double my_margin = gmargin(w, me.pos, w.radius);
    Vec2 ball_dir = normalize(me.chain_wrap.empty() ? (me.ball_pos - me.pos)
                                                    : (me.chain_wrap.front() - me.pos),
                              {1.0, 0.0});

    // ---- Opening: sprint inward on light stance, no stamina spent -----------------------
    double nearest = 1e9;
    for (int f : foes) nearest = std::min(nearest, length(w.pl[f].pos - me.pos));
    double rr = length(me.pos);
    double chain_d = length(me.ball_pos - me.pos);
    bool hanging = (me.ball_z < -0.10 && !on_ground(w, me.ball_pos, w.radius)) || me.ball_z < -0.30;
    double min_ball_d = 1e9;
    for (int f : foes) min_ball_d = std::min(min_ball_d, length(w.pl[f].ball_pos - me.pos));
    // Only sprint while no enemy hammer can reach us: light stance has almost no grip.
    bool dash_ok = (w.tick < 120 && rr > 3.5 && nearest > 7.0 && min_ball_d > 9.5 &&
                    !hanging && me.embed_state == "air" && !me.slipping &&
                    length(me.vel) < 3.0);
    bool need_center = rr > 3.2;
    if (dash_ok) {
        a.stance = 0.1;
        Vec2 want = nav_dir(w, r, me.pos);
        Vec2 mv = pick_move(w, r, me, 0.1, Vec2{0, 0}, want);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // ---- Embedded ball: brace, rest until we can afford a full extraction ---------------
    if (me.embed_state != "air") {
        a.stance = 1.0;
        // 8 consecutive full-reel ticks cost ~8.8 stamina: wait until we can afford the
        // whole pull, then never let go (releasing resets the progress to zero).
        if (!me.slipping && me.stance >= r.extract_stance_min &&
            (me.extract_progress > 0.0 || me.stamina >= 11.0)) a.reel_power = 1.0;
        Vec2 want = nav_dir(w, r, me.pos);
        if (my_margin < 2.5 || length(me.vel) > 3.0)
            want = normalize(-me.vel * 0.8 - me.pos * 0.2, want);
        Vec2 mv = pick_move(w, r, me, 1.0, Vec2{0, 0}, want);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // ---- Threat / stance ---------------------------------------------------------------
    double threat = 0.0;
    for (int f : foes) {
        const PlayerState& e = w.pl[f];
        if (e.embed_state != "air" || e.ball_z < -0.65) continue;
        Vec2 db = e.ball_pos - me.pos;
        double d = length(db);
        double closing = dot(e.ball_vel, normalize(-db, {1, 0}));
        if (d < 5.0 && closing > 1.0)
            threat = std::max(threat, (6.0 - d) * 0.4 + std::max(0.0, 4.0 - d / std::max(1.0, closing)) * 1.5);
    }
    bool danger = threat > 2.0 || my_margin < 1.8 || me.slipping || length(me.vel) > 6.0;
    double stance = 1.0;

    // ---- Movement intent (before impulses) ---------------------------------------------
    Vec2 want{0, 0};
    Vec2 hub = nav_dir(w, r, me.pos);
    // Ring emergency: the shrinking boundary is about to swallow us. Drop all
    // ball games and sprint inward; grip/drag beat the 0.44~1.2 m/s shrink rate.
    bool ring_emergency = (w.tick >= r.shrink_start_tick && my_margin < 1.9);
    if (ring_emergency) {
        want = to_center * 3.0;
        a.stance = 1.0;
        a.whip_power = 0.0; a.whip_x = 0.0; a.whip_y = 0.0;
        a.reel_power = 0.0;
        Vec2 mv = pick_move(w, r, me, 1.0, Vec2{0, 0}, to_center);
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }
    // Sudden death: only the exact origin matters, ignore foe spacing / obstacle shyness.
    bool sd = (w.radius < 4.2);
    if (sd) {
        want = to_center * 3.0;
    } else if (hanging) {
        want = normalize(me.pos - me.ball_pos, to_center) * 1.2 + hub * 0.8;
    } else if (danger || my_margin < 2.5) {
        want = normalize(-me.vel * 0.9 + hub * 1.4 + to_center * 0.5, to_center);
    } else {
        // Follow the safe route to the middle: maximum cushion against knockback.
        double center_w = (rr > 2.5) ? 1.4 : 0.0;
        if (w.radius < 7.0) center_w = (rr > 0.15) ? 2.2 : 0.0;
        want = hub * center_w;
        if (w.radius < 5.0) want += to_center * 1.2;  // hug the exact origin
        if (!foes.empty()) {
            int f = foes[0];
            double bd = 1e9;
            for (int g : foes) if (length(w.pl[g].pos - me.pos) < bd) { bd = length(w.pl[g].pos - me.pos); f = g; }
            Vec2 tf = normalize(w.pl[f].pos - me.pos, {1, 0});
            if (bd > r.chain_length + 0.5) want += tf * 0.45;
            else if (bd < 2.2) want -= tf * 0.35;
            else want += Vec2{-tf.y, tf.x} * 0.18;
        }
    }
    // Steer away from nearby rigid obstacles (crush risk).
    for (const auto& q : w.pillars) {
        Vec2 d = me.pos - Vec2{q.x, q.y};
        double gap = length(d) - (q.r + r.player_radius);
        if (gap < 2.5) want += normalize(d, {1, 0}) * (2.5 - gap) * 0.8;
    }
    for (const auto& q : w.walls) {
        Vec2 cp = closest_on_segment(me.pos, {q.x1, q.y1}, {q.x2, q.y2});
        Vec2 d = me.pos - cp;
        double gap = length(d) - (q.r + r.player_radius);
        if (gap < 2.5) want += normalize(d, {1, 0}) * (2.5 - gap) * 0.8;
    }
    if (length(want) > 1e-6) want = normalize(want, {0, 0});

    // ---- Candidate shot planning -------------------------------------------------------
    std::vector<Cand> cands;
    cands.push_back({Action{}, 0});
    for (double rp : {0.3, 0.6, 1.0}) {
        Cand c; c.a.stance = stance; c.a.reel_power = rp; c.hold = 3;
        cands.push_back(c);
    }
    std::vector<Vec2> dirs;
    for (int i = 0; i < 20; ++i) {
        double ang = PI2 * i / 20.0;
        dirs.push_back({std::cos(ang), std::sin(ang)});
    }
    // Steering directions tailored to enemies.
    for (int f : foes) {
        Vec2 aim = w.pl[f].pos + w.pl[f].vel * 0.18 - me.ball_pos;
        dirs.push_back(normalize(aim, {1, 0}));
        Vec2 desired = normalize(aim, {1, 0}) * 20.0;
        dirs.push_back(normalize(desired - me.ball_vel, normalize(aim, {1, 0})));
        if (w.pl[f].embed_state == "air")
            dirs.push_back(normalize(w.pl[f].ball_pos - me.ball_pos, {1, 0}));
    }
    double grip_next = lerp(r.grip_light, r.grip_braced,
                           clamp_val(me.stance + clamp_val(stance - me.stance, -0.2, 0.2), 0.0, 1.0));
    double max_p = clamp_val((grip_next - 8.0) / r.whip_max_impulse, 0.0, 1.0);
    for (const Vec2& d : dirs)
        for (double p : {0.3, 0.65, 1.0}) {
            Cand c;
            c.a.stance = stance;
            c.a.whip_x = d.x; c.a.whip_y = d.y;
            c.a.whip_power = std::min(p, max_p);
            c.hold = 3;
            cands.push_back(c);
        }
    // Emergency ball rescue candidate (braced moderate reel + inward move).
    if (hanging) {
        double frac = clamp_val((-me.ball_z - 0.15) / 1.15, 0.0, 1.0);
        double f = (r.ball_mass + 0.65 * r.chain_mass) * r.gravity * frac;
        double rp = clamp_val((grip_next - f - 12.0) / r.reel_max_impulse, 0.18, 0.55);
        Cand c; c.a.stance = 1.0; c.a.reel_power = rp; c.hold = 5;
        cands.push_back(c);
        stance = 1.0;
    }

    Cand best = cands[0];
    double best_sc = -1e18;
    for (const Cand& c : cands) {
        double sc = evaluate(w, r, me, foes, c, stance, want);
        if (sc > best_sc) { best_sc = sc; best = c; }
    }
    Action chosen = best.a;
    a.whip_x = chosen.whip_x; a.whip_y = chosen.whip_y;
    a.whip_power = chosen.whip_power; a.reel_power = chosen.reel_power;

    // ---- Final move selection with the chosen impulses ----------------------------------
    Vec2 impulse{0, 0};
    if (a.whip_power > 0.01) {
        Vec2 wd = normalize({a.whip_x, a.whip_y}, {0, 0});
        impulse -= wd * (r.whip_max_impulse * a.whip_power * DT / M_P);
    }
    if (a.reel_power > 0.01) impulse += ball_dir * (r.reel_max_impulse * a.reel_power * DT / M_P);
    if (hanging) {
        double hf = (r.ball_mass + 0.65 * r.chain_mass) * r.gravity *
                    clamp_val((-me.ball_z - 0.15) / 1.15, 0.0, 1.0);
        impulse += ball_dir * (hf * DT / M_P);
    }
    Vec2 mv = pick_move(w, r, me, stance, impulse, want);
    a.move_x = mv.x;
    a.move_y = mv.y;
    a.stance = stance;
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
            chain_json::Value::Object o;
            o["t"] = chain_json::Value::make_string("ready");
            o["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(o))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) act = decide(parse_obs(*obs), rules);
            chain_json::Value::Object o;
            o["t"] = chain_json::Value::make_string("act");
            o["proto"] = chain_json::Value::make_string("aae-step-1");
            o["turn"] = chain_json::Value::make_int(turn);
            o["act"] = act.to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(o))) << '\n' << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
