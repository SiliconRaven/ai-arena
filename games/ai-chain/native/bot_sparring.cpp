#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

struct BotView {
    int tick = 0;
    int seat = 0;
    double arena_radius = 11.5;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<PlayerState> players;
};

static BotView parse_obs(const chain_json::Value& obs) {
    BotView v;
    v.tick = static_cast<int>(obs.get_int("tick", 0));
    v.seat = static_cast<int>(obs.get_int("seat", 0));
    v.arena_radius = obs.get_number("arena_radius", 11.5);

    if (const auto* ps = obs.find("pillars")) {
        if (ps->is_array()) {
            for (const auto& p : ps->arr_val) {
                if (p.is_object()) {
                    v.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
                }
            }
        }
    }
    if (const auto* ws = obs.find("walls")) {
        if (ws->is_array()) {
            for (const auto& w : ws->arr_val) {
                if (w.is_object()) {
                    v.walls.push_back({
                        w.get_number("x1"),
                        w.get_number("y1"),
                        w.get_number("x2"),
                        w.get_number("y2"),
                        std::max(0.15, w.get_number("r", 0.8)),
                    });
                }
            }
        }
    }
    if (const auto* pfs = obs.find("platforms")) {
        if (pfs->is_array()) {
            for (const auto& pv : pfs->arr_val) {
                if (pv.is_object()) {
                    Platform pf;
                    pf.kind = pv.get_string("kind", "circle");
                    pf.role = pv.get_string("role", "island");
                    pf.x = pv.get_number("x");
                    pf.y = pv.get_number("y");
                    pf.r = std::max(0.0, pv.get_number("r", 0.0));
                    pf.hx = std::max(0.0, pv.get_number("hx", 0.0));
                    pf.hy = std::max(0.0, pv.get_number("hy", 0.0));
                    Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
                    pf.ux = u.x;
                    pf.uy = u.y;
                    v.platforms.push_back(std::move(pf));
                }
            }
        }
    }
    if (const auto* pts = obs.find("pits")) {
        if (pts->is_array()) {
            for (const auto& pv : pts->arr_val) {
                if (pv.is_object()) {
                    Platform pit;
                    pit.kind = pv.get_string("kind", "circle");
                    pit.role = "pit";
                    pit.x = pv.get_number("x");
                    pit.y = pv.get_number("y");
                    pit.r = std::max(0.0, pv.get_number("r", 0.0));
                    pit.hx = std::max(0.0, pv.get_number("hx", 0.0));
                    pit.hy = std::max(0.0, pv.get_number("hy", 0.0));
                    Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
                    pit.ux = u.x;
                    pit.uy = u.y;
                    v.pits.push_back(std::move(pit));
                }
            }
        }
    }
    if (const auto* pls = obs.find("players")) {
        if (pls->is_array()) {
            for (const auto& p : pls->arr_val) {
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
    }
    if (const auto* bs = obs.find("balls")) {
        if (bs->is_array()) {
            for (const auto& b : bs->arr_val) {
                int owner = static_cast<int>(b.get_int("owner_seat", -1));
                if (owner >= 0 && owner < static_cast<int>(v.players.size())) {
                    v.players[owner].ball_pos = {b.get_number("x"), b.get_number("y")};
                    v.players[owner].ball_vel = {b.get_number("vx"), b.get_number("vy")};
                    v.players[owner].ball_z = b.get_number("z", 0.65);
                    v.players[owner].ball_vz = b.get_number("vz", 0.0);
                    v.players[owner].embed_state = b.get_string("embed", "air");
                    v.players[owner].extract_progress = b.get_number("extract", 0.0);
                    v.players[owner].chain_wrap.clear();
                    if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                        for (const auto& wp : wr->arr_val) {
                            if (wp.is_array() && wp.arr_val.size() >= 2 &&
                                wp.arr_val[0].is_number() && wp.arr_val[1].is_number()) {
                                v.players[owner].chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                            }
                        }
                    }
                }
            }
        }
    }
    return v;
}

static const PlayerState* find_nearest_enemy(const BotView& v, const PlayerState& me) {
    const PlayerState* best = nullptr;
    double best_d2 = std::numeric_limits<double>::max();
    const int n = static_cast<int>(v.players.size());
    for (int off = 1; off < n; ++off) {
        const auto& p = v.players[(me.seat + off) % n];
        if (p.seat == me.seat || p.team == me.team || !p.alive) continue;
        double d2 = len2(p.pos - me.pos);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = &p;
        }
    }
    return best;
}

static void closest_segment_pair(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d,
                                 double& s_out, Vec2& p1_out, Vec2& p2_out) {
    Vec2 d1 = b - a;
    Vec2 d2 = d - c;
    Vec2 r = a - c;
    double a_len = len2(d1);
    double e_len = len2(d2);
    double f = dot(d2, r);
    double s = 0.0;
    double t = 0.0;
    if (a_len <= 1e-12 && e_len <= 1e-12) {
        s = 0.0;
        t = 0.0;
    } else if (a_len <= 1e-12) {
        s = 0.0;
        t = clamp_val(f / e_len, 0.0, 1.0);
    } else {
        double c_dot = dot(d1, r);
        if (e_len <= 1e-12) {
            t = 0.0;
            s = clamp_val(-c_dot / a_len, 0.0, 1.0);
        } else {
            double b_dot = dot(d1, d2);
            double denom = a_len * e_len - b_dot * b_dot;
            if (denom > 1e-12) {
                s = clamp_val((b_dot * f - c_dot * e_len) / denom, 0.0, 1.0);
            } else {
                s = 0.0;
            }
            t = (b_dot * s + f) / e_len;
            if (t < 0.0) {
                t = 0.0;
                s = clamp_val(-c_dot / a_len, 0.0, 1.0);
            } else if (t > 1.0) {
                t = 1.0;
                s = clamp_val((b_dot - c_dot) / a_len, 0.0, 1.0);
            }
        }
    }
    s_out = s;
    p1_out = a + d1 * s;
    p2_out = c + d2 * t;
}

struct ObstacleHit {
    bool is_wall = false;
    Vec2 closest_pt = {0.0, 0.0};
    Vec2 end1 = {0.0, 0.0};
    Vec2 end2 = {0.0, 0.0};
    double r = 0.0;
};

static bool obstacle_blocks_shot(const BotView& v, const Vec2& from, const Vec2& to, double margin,
                                 ObstacleHit* hit = nullptr) {
    Vec2 seg = to - from;
    double slen2 = len2(seg);
    if (slen2 < 1e-6) return false;
    double best_t = 2.0;
    bool found = false;
    for (const auto& pil : v.pillars) {
        Vec2 center = {pil.x, pil.y};
        double t = clamp_val(dot(center - from, seg) / slen2, 0.0, 1.0);
        Vec2 closest = from + seg * t;
        if (length(closest - center) < pil.r + margin && t < best_t) {
            best_t = t;
            found = true;
            if (hit) {
                hit->is_wall = false;
                hit->closest_pt = center;
                hit->end1 = center;
                hit->end2 = center;
                hit->r = pil.r;
            }
        }
    }
    for (const auto& w : v.walls) {
        Vec2 w1 = {w.x1, w.y1};
        Vec2 w2 = {w.x2, w.y2};
        double t_ab = 0.0;
        Vec2 p_ab, p_cd;
        closest_segment_pair(from, to, w1, w2, t_ab, p_ab, p_cd);
        if (length(p_ab - p_cd) < w.r + margin && t_ab < best_t) {
            best_t = t_ab;
            found = true;
            if (hit) {
                hit->is_wall = true;
                hit->closest_pt = p_cd;
                hit->end1 = w1;
                hit->end2 = w2;
                hit->r = w.r;
            }
        }
    }
    return found;
}

static const std::vector<Vec2>& unit_dirs_12() {
    static const std::vector<Vec2> dirs = []() {
        std::vector<Vec2> d;
        d.reserve(12);
        constexpr double kTwoPi = 6.28318530717958647692;
        for (int i = 0; i < 12; ++i) {
            double ang = kTwoPi * (static_cast<double>(i) / 12.0);
            d.push_back({std::cos(ang), std::sin(ang)});
        }
        return d;
    }();
    return dirs;
}

static const std::vector<Vec2>& unit_dirs_16() {
    static const std::vector<Vec2> dirs = []() {
        std::vector<Vec2> d;
        d.reserve(16);
        constexpr double kTwoPi = 6.28318530717958647692;
        for (int i = 0; i < 16; ++i) {
            double ang = kTwoPi * (static_cast<double>(i) / 16.0);
            d.push_back({std::cos(ang), std::sin(ang)});
        }
        return d;
    }();
    return dirs;
}

static bool in_any_pit(const BotView& v, const Vec2& p) {
    for (const auto& h : v.pits) {
        if (platform_signed_dist(h, p) >= 0.0) return true;
    }
    return false;
}

static bool is_ground(const BotView& v, const Vec2& p, double radius_pad = 0.0) {
    if (length(p) > v.arena_radius - radius_pad + 1e-9) return false;
    if (!v.platforms.empty()) {
        bool on_island = false;
        for (const auto& pf : v.platforms) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            if (pf.role == "island") on_island = true;
        }
        return on_island && !in_any_pit(v, p);
    }
    return !in_any_pit(v, p);
}

static bool is_on_bridge(const BotView& v, const Vec2& p) {
    bool on_bridge = false;
    bool on_solid_island = false;
    bool in_pit = in_any_pit(v, p);
    for (const auto& pf : v.platforms) {
        if (!point_on_platform(p, pf)) continue;
        if (pf.role == "bridge") on_bridge = true;
        if (pf.role == "island" && !in_pit) on_solid_island = true;
    }
    return on_bridge && !on_solid_island;
}

static double platform_signed_margin(const Platform& pf, const Vec2& p) {
    return platform_signed_dist(pf, p);
}

static Vec2 push_out_of_pits(const BotView& v, Vec2 p, double pad) {
    for (int iter = 0; iter < 2; ++iter) {
        for (const auto& h : v.pits) {
            double sd = platform_signed_dist(h, p);
            if (sd >= -pad) {
                Vec2 d = p - Vec2{h.x, h.y};
                if (h.kind == "rect") {
                    double lx = d.x * h.ux + d.y * h.uy;
                    double ly = -d.x * h.uy + d.y * h.ux;
                    double ox = (h.hx + pad) - std::abs(lx);
                    double oy = (h.hy + pad) - std::abs(ly);
                    if (ox < oy) {
                        lx = (lx >= 0.0) ? (h.hx + pad) : -(h.hx + pad);
                    } else {
                        ly = (ly >= 0.0) ? (h.hy + pad) : -(h.hy + pad);
                    }
                    p = {h.x + h.ux * lx - h.uy * ly, h.y + h.uy * lx + h.ux * ly};
                } else {
                    Vec2 dir = normalize(d, {1.0, 0.0});
                    p = Vec2{h.x, h.y} + dir * (h.r + pad);
                }
            }
        }
    }
    return p;
}

static Vec2 closest_point_on_platform(const Platform& pf, const Vec2& p) {
    Vec2 c = {pf.x, pf.y};
    if (pf.kind == "rect") {
        Vec2 d = p - c;
        double lx = clamp_val(d.x * pf.ux + d.y * pf.uy, -pf.hx, pf.hx);
        double ly = clamp_val(-d.x * pf.uy + d.y * pf.ux, -pf.hy, pf.hy);
        return {c.x + pf.ux * lx - pf.uy * ly, c.y + pf.uy * lx + pf.ux * ly};
    }
    Vec2 d = p - c;
    double dist = length(d);
    if (dist <= pf.r) return p;
    return c + normalize(d, {1.0, 0.0}) * pf.r;
}

static Vec2 inset_point_on_platform(const Platform& pf, const Vec2& p, double inset) {
    Vec2 c = {pf.x, pf.y};
    if (pf.kind == "rect") {
        double ihx = std::max(0.0, pf.hx - inset);
        double ihy = std::max(0.0, pf.hy - inset);
        Vec2 d = p - c;
        double lx = clamp_val(d.x * pf.ux + d.y * pf.uy, -ihx, ihx);
        double ly = clamp_val(-d.x * pf.uy + d.y * pf.ux, -ihy, ihy);
        return {c.x + pf.ux * lx - pf.uy * ly, c.y + pf.uy * lx + pf.ux * ly};
    }
    double ir = std::max(0.0, pf.r - inset);
    Vec2 d = p - c;
    double dist = length(d);
    if (dist <= ir) return p;
    return c + normalize(d, {1.0, 0.0}) * ir;
}

static Vec2 project_to_ground(const BotView& v, const Vec2& p, double inset = 0.45) {
    double max_r = std::max(0.5, v.arena_radius - inset);
    if (v.platforms.empty()) {
        Vec2 q = v.pits.empty() ? p : push_out_of_pits(v, p, inset);
        double r = length(q);
        return (r > max_r) ? (q * (max_r / r)) : q;
    }
    Vec2 best = p;
    double best_d2 = std::numeric_limits<double>::max();
    bool found = false;
    for (const auto& pf : v.platforms) {
        Vec2 q = inset_point_on_platform(pf, p, inset);
        if (pf.role == "island" && !v.pits.empty() && in_any_pit(v, q)) {
            q = inset_point_on_platform(pf, push_out_of_pits(v, q, inset), inset);
        }
        if (length(q) > max_r) {
            Vec2 qc = closest_point_on_platform(pf, p);
            if (pf.role == "island" && !v.pits.empty() && in_any_pit(v, qc)) {
                qc = push_out_of_pits(v, qc, inset * 0.5);
            }
            if (length(qc) <= v.arena_radius - 0.15 && is_ground(v, qc)) {
                q = qc;
            } else {
                // Pull along segment from qc toward origin to stay inside arena_radius if possible
                Vec2 to_pf = inset_point_on_platform(pf, {0.0, 0.0}, inset * 0.5);
                if (length(to_pf) <= v.arena_radius - 0.15 && is_ground(v, to_pf)) {
                    q = to_pf;
                } else {
                    continue;
                }
            }
        }
        if (!is_ground(v, q)) continue;
        double d2 = len2(q - p);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = q;
            found = true;
        }
    }
    if (found) return best;
    // Fallback if all platforms were clipped: closest platform point without radius filter
    for (const auto& pf : v.platforms) {
        Vec2 q = closest_point_on_platform(pf, p);
        if (pf.role == "island" && !v.pits.empty() && in_any_pit(v, q)) {
            q = push_out_of_pits(v, q, inset * 0.5);
        }
        double d2 = len2(q - p);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = q;
        }
    }
    return best;
}

static double safe_step_dist(const BotView& v, const Vec2& p, const Vec2& dir, double max_d,
                             double radius_pad = 0.0) {
    if (max_d <= 0.0) return 0.0;
    static constexpr double kProbes[] = {0.15, 0.35, 0.60, 0.90, 1.25, 1.65, 2.10, 2.60, 3.20};
    double prev = 0.0;
    for (double probe : kProbes) {
        double d = std::min(probe, max_d);
        if (!is_ground(v, p + dir * d, radius_pad)) {
            double mid = 0.5 * (prev + d);
            return is_ground(v, p + dir * mid, radius_pad) ? mid : prev;
        }
        prev = d;
        if (d >= max_d - 1e-6) return max_d;
    }
    return prev;
}

struct MarginInfo {
    double margin = 0.0;
    Vec2 nearest_void_dir = {1.0, 0.0};
};

static MarginInfo ground_margin_info(const BotView& v, const Vec2& p, double max_probe = 3.2) {
    MarginInfo info;
    double arena_m = v.arena_radius - length(p);
    if (v.platforms.empty() && v.pits.empty()) {
        info.margin = arena_m;
        info.nearest_void_dir = normalize(p, {1.0, 0.0});
        return info;
    }
    if (!is_ground(v, p)) {
        double m_pit_safe = 1e9;
        Vec2 worst_pit_dir = normalize(p, {1.0, 0.0});
        for (const auto& h : v.pits) {
            double m = -platform_signed_dist(h, p);
            if (m < m_pit_safe) {
                m_pit_safe = m;
                worst_pit_dir = normalize(Vec2{h.x, h.y} - p, worst_pit_dir);
            }
        }
        if (v.platforms.empty()) {
            info.margin = std::min(arena_m, m_pit_safe);
            info.nearest_void_dir = (m_pit_safe < arena_m) ? worst_pit_dir : normalize(p, {1.0, 0.0});
            return info;
        }
        double best_island = -1e9;
        double best_bridge = -1e9;
        Vec2 best_pt = {0.0, 0.0};
        double best_any = -1e9;
        for (const auto& pf : v.platforms) {
            double m = platform_signed_margin(pf, p);
            if (pf.role == "bridge") {
                best_bridge = std::max(best_bridge, m);
            } else {
                best_island = std::max(best_island, m);
            }
            if (m > best_any) {
                best_any = m;
                best_pt = closest_point_on_platform(pf, p);
            }
        }
        double m_ground = std::max(best_bridge, std::min(best_island, m_pit_safe));
        info.margin = std::min(arena_m, m_ground);
        info.nearest_void_dir = (m_pit_safe < 0.0 && best_island >= 0.0)
                                    ? worst_pit_dir
                                    : normalize(p - best_pt, normalize(p, {1.0, 0.0}));
        return info;
    }
    double best = std::min(max_probe, std::max(0.0, arena_m));
    Vec2 worst_dir = normalize(p, {1.0, 0.0});
    for (const auto& d : unit_dirs_12()) {
        double sd = safe_step_dist(v, p, d, best);
        if (sd < best) {
            best = sd;
            worst_dir = d;
            if (best <= 0.01) break;
        }
    }
    if (!v.pits.empty()) {
        for (const auto& h : v.pits) {
            double d_pit = -platform_signed_dist(h, p);
            if (d_pit > 0.0 && d_pit < best) {
                Vec2 to_pit = normalize(Vec2{h.x, h.y} - p, worst_dir);
                if (!is_ground(v, p + to_pit * (d_pit + 0.15))) {
                    best = d_pit;
                    worst_dir = to_pit;
                }
            }
        }
    }
    info.margin = best;
    info.nearest_void_dir = worst_dir;
    return info;
}

static double ground_margin(const BotView& v, const Vec2& p, double max_probe = 3.2) {
    return ground_margin_info(v, p, max_probe).margin;
}

static bool segment_on_ground(const BotView& v, const Vec2& a, const Vec2& b, double side_pad = 0.0) {
    Vec2 seg = b - a;
    double dist = length(seg);
    if (dist < 1e-4) return is_ground(v, a);
    Vec2 dir = seg / dist;
    Vec2 perp = {-dir.y, dir.x};
    int steps = std::max(2, std::min(40, static_cast<int>(std::ceil(dist / 0.35))));
    for (int i = 1; i <= steps; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(steps);
        Vec2 pt = a + seg * t;
        if (!is_ground(v, pt)) return false;
        if (side_pad > 0.0 && i < steps && t >= 0.15 && t <= 0.85) {
            if (!is_ground(v, pt + perp * side_pad) || !is_ground(v, pt - perp * side_pad)) {
                return false;
            }
        }
    }
    return true;
}

static double point_near_obstacle_pen(const BotView& v, const Vec2& p, double min_clear) {
    double pen = 0.0;
    for (const auto& pil : v.pillars) {
        double clear = length(p - Vec2{pil.x, pil.y}) - pil.r;
        if (clear < min_clear) pen = std::max(pen, min_clear - clear);
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        double clear = length(p - q) - w.r;
        if (clear < min_clear) pen = std::max(pen, min_clear - clear);
    }
    return pen;
}

static Vec2 safe_inward_dir(const BotView& v, const Vec2& p, const Vec2& prefer_dir = {0.0, 0.0},
                            bool shrink_pressure = false) {
    Vec2 radial_in = normalize(Vec2{-p.x, -p.y}, {1.0, 0.0});
    if (v.platforms.empty() && v.pits.empty()) {
        if (len2(prefer_dir) > 1e-6) {
            return normalize(radial_in * 0.85 + normalize(prefer_dir, radial_in) * 0.25, radial_in);
        }
        return radial_in;
    }
    double p_r = length(p);
    bool has_pref = (len2(prefer_dir) > 1e-6);
    Vec2 pref = has_pref ? normalize(prefer_dir, radial_in) : Vec2{0.0, 0.0};
    double best_score = -1e9;
    Vec2 best_dir = radial_in;
    for (const auto& d : unit_dirs_16()) {
        double sd = safe_step_dist(v, p, d, 3.2);
        double step = std::min(1.0, sd * 0.65);
        Vec2 q = p + d * step;
        Vec2 perp = {-d.y, d.x};
        double side_l = (sd > 0.05) ? safe_step_dist(v, q, perp, 2.0) : 0.0;
        double side_r = (sd > 0.05) ? safe_step_dist(v, q, -perp, 2.0) : 0.0;
        double corridor = std::min(std::max(0.0, sd - step), std::min(side_l, side_r));
        double obs_pen = point_near_obstacle_pen(v, q, 0.95) * 1.6;
        double shrink_gain = 0.0;
        if (shrink_pressure && sd >= 0.95) {
            shrink_gain = (p_r - length(q)) * 2.0;
        }
        double score = sd * 1.05 + corridor * 2.2 + (side_l + side_r) * 0.22 - obs_pen + shrink_gain +
                       (has_pref ? dot(d, pref) * 0.45 : 0.0);
        if (score > best_score) {
            best_score = score;
            best_dir = d;
        }
    }
    return best_dir;
}

static bool find_platform_junction(const BotView& v, const Platform& a, const Platform& b, Vec2& jpt_out) {
    double ra = (a.kind == "rect") ? std::hypot(a.hx, a.hy) : a.r;
    double rb = (b.kind == "rect") ? std::hypot(b.hx, b.hy) : b.r;
    if (length(Vec2{a.x - b.x, a.y - b.y}) > ra + rb + 0.1) return false;

    double max_r = std::max(0.5, v.arena_radius - 0.25);
    auto valid_on_pf = [&](const Vec2& pt, const Platform& pf) -> bool {
        if (!point_on_platform(pt, pf)) return false;
        if (pf.role == "island" && in_any_pit(v, pt)) return false;
        return true;
    };
    auto try_rect_axis = [&](const Platform& rect, const Platform& other) -> bool {
        if (rect.kind != "rect") return false;
        Vec2 c = {rect.x, rect.y};
        Vec2 axis = (rect.hx >= rect.hy) ? Vec2{rect.ux, rect.uy} : Vec2{-rect.uy, rect.ux};
        double hlen = std::max(rect.hx, rect.hy);
        int count = 0;
        Vec2 sum = {0.0, 0.0};
        constexpr int kSamples = 24;
        for (int k = 0; k <= kSamples; ++k) {
            double t = -1.0 + 2.0 * (static_cast<double>(k) / static_cast<double>(kSamples));
            Vec2 pt = c + axis * (t * hlen);
            if (valid_on_pf(pt, rect) && valid_on_pf(pt, other) && length(pt) <= max_r) {
                sum += pt;
                ++count;
            }
        }
        if (count > 0) {
            Vec2 mid = sum / static_cast<double>(count);
            if (valid_on_pf(mid, rect) && valid_on_pf(mid, other) && length(mid) <= max_r) {
                jpt_out = mid;
                return true;
            }
        }
        return false;
    };

    if (a.role == "bridge" && try_rect_axis(a, b)) return true;
    if (b.role == "bridge" && try_rect_axis(b, a)) return true;
    if (try_rect_axis(a, b)) return true;
    if (try_rect_axis(b, a)) return true;

    Vec2 cb = {b.x, b.y};
    Vec2 pa = closest_point_on_platform(a, cb);
    Vec2 pb = closest_point_on_platform(b, pa);
    Vec2 pa2 = closest_point_on_platform(a, pb);
    Vec2 mid = (pb + pa2) * 0.5;
    if (valid_on_pf(mid, a) && valid_on_pf(mid, b) && length(mid) <= max_r) {
        jpt_out = mid;
        return true;
    }
    return false;
}

static bool find_pit_bypass_waypoint(const BotView& v, const Vec2& from, const Vec2& to, Vec2& wp_out,
                                     double& len_out, bool* clean_out = nullptr) {
    if (clean_out) *clean_out = false;
    if (v.pits.empty()) return false;
    Vec2 seg = to - from;
    double slen = length(seg);
    if (slen < 1e-4) return false;
    Vec2 sdir = seg / slen;
    Vec2 perp = {-sdir.y, sdir.x};

    const Platform* blocker = nullptr;
    double best_t = 2.0;
    int steps = std::max(4, std::min(64, static_cast<int>(std::ceil(slen / 0.35))));
    for (const auto& h : v.pits) {
        for (int i = 1; i < steps; ++i) {
            double st = static_cast<double>(i) / static_cast<double>(steps);
            Vec2 s = from + seg * st;
            if (!is_ground(v, s) && platform_signed_dist(h, s) >= -0.05) {
                if (st < best_t) {
                    best_t = st;
                    blocker = &h;
                }
                break;
            }
        }
    }
    if (!blocker) return false;

    Vec2 c{blocker->x, blocker->y};
    double rad = (blocker->kind == "rect") ? std::hypot(blocker->hx, blocker->hy) : blocker->r;
    double offsets[2] = {rad + 1.35, rad + 2.45};
    bool found = false;
    double best_cost = 1e18;
    bool best_clean = false;
    for (double off : offsets) {
        Vec2 cands[2] = {c + perp * off, c - perp * off};
        for (const Vec2& cand : cands) {
            if (!is_ground(v, cand, 0.20)) continue;
            bool seg1_0 = segment_on_ground(v, from, cand, 0.0);
            bool seg2_0 = segment_on_ground(v, cand, to, 0.0);
            bool seg1_pad = seg1_0 && segment_on_ground(v, from, cand, 0.15);
            bool seg2_pad = seg2_0 && segment_on_ground(v, cand, to, 0.15);
            double obs_pen = point_near_obstacle_pen(v, cand, 0.80) * 1.8;
            double raw_len = length(cand - from) + length(to - cand);
            double pen = (seg1_0 ? 0.0 : 14.0) + (seg2_0 ? 0.0 : 10.0) +
                         (seg1_pad ? 0.0 : 2.0) + (seg2_pad ? 0.0 : 1.0) + obs_pen;
            double cost = raw_len + pen;
            if (cost < best_cost) {
                best_cost = cost;
                wp_out = cand;
                len_out = cost;
                best_clean = (seg1_0 && seg2_0);
                found = true;
            }
        }
    }
    if (clean_out) *clean_out = best_clean;
    return found;
}

struct RouteResult {
    Vec2 waypoint = {0.0, 0.0};
    bool via_bridge = false;
    bool reachable = true;
};

static RouteResult route_across_platforms(const BotView& v, const Vec2& from, const Vec2& to) {
    RouteResult res;
    res.waypoint = to;
    if (v.platforms.empty() && v.pits.empty()) return res;

    bool to_valid = is_ground(v, to);
    Vec2 final_to = to_valid ? to : project_to_ground(v, to, 0.40);
    if (is_ground(v, final_to) && segment_on_ground(v, from, final_to, 0.25)) {
        res.waypoint = final_to;
        res.via_bridge = is_on_bridge(v, from) || is_on_bridge(v, final_to);
        return res;
    }

    Vec2 pit_wp = final_to;
    double pit_len = 1e18;
    bool pit_bypass_clean = false;
    bool has_pit_bypass = find_pit_bypass_waypoint(v, from, final_to, pit_wp, pit_len, &pit_bypass_clean);
    if (v.platforms.empty()) {
        if (has_pit_bypass) {
            res.waypoint = pit_wp;
            return res;
        }
        res.waypoint = final_to;
        return res;
    }

    const int m = static_cast<int>(v.platforms.size());
    std::vector<uint8_t> has_edge(m * m, 0);
    std::vector<Vec2> edge_jpt(m * m, {0.0, 0.0});
    for (int i = 0; i < m; ++i) {
        for (int j = i + 1; j < m; ++j) {
            Vec2 jpt;
            if (find_platform_junction(v, v.platforms[i], v.platforms[j], jpt)) {
                has_edge[i * m + j] = 1;
                has_edge[j * m + i] = 1;
                edge_jpt[i * m + j] = jpt;
                edge_jpt[j * m + i] = jpt;
            }
        }
    }

    std::vector<uint8_t> is_start(m, 0);
    std::vector<uint8_t> is_goal(m, 0);
    bool any_start = false;
    bool any_goal = false;
    bool from_in_pit = in_any_pit(v, from);
    bool to_in_pit = in_any_pit(v, final_to);
    for (int i = 0; i < m; ++i) {
        if (point_on_platform(from, v.platforms[i]) && !(v.platforms[i].role == "island" && from_in_pit)) {
            is_start[i] = 1;
            any_start = true;
        }
        if (point_on_platform(final_to, v.platforms[i]) && !(v.platforms[i].role == "island" && to_in_pit)) {
            is_goal[i] = 1;
            any_goal = true;
        }
    }
    if (!any_start) {
        int best_i = 0;
        double best_d2 = std::numeric_limits<double>::max();
        for (int i = 0; i < m; ++i) {
            double d2 = len2(from - closest_point_on_platform(v.platforms[i], from));
            if (d2 < best_d2) {
                best_d2 = d2;
                best_i = i;
            }
        }
        is_start[best_i] = 1;
    }
    if (!any_goal) {
        int best_i = 0;
        double best_d2 = std::numeric_limits<double>::max();
        for (int i = 0; i < m; ++i) {
            double d2 = len2(final_to - closest_point_on_platform(v.platforms[i], final_to));
            if (d2 < best_d2) {
                best_d2 = d2;
                best_i = i;
            }
        }
        is_goal[best_i] = 1;
    }

    // Same-platform fallback (e.g. near rim where side_pad=0.25 failed)
    for (int i = 0; i < m; ++i) {
        if (is_start[i] && is_goal[i] && segment_on_ground(v, from, final_to, 0.0)) {
            res.waypoint = final_to;
            res.via_bridge = (v.platforms[i].role == "bridge");
            return res;
        }
    }

    constexpr double kInf = 1e18;
    std::vector<double> dist(m, kInf);
    std::vector<int> parent(m, -1);
    std::vector<Vec2> entry(m, from);
    std::vector<uint8_t> vis(m, 0);

    for (int i = 0; i < m; ++i) {
        if (is_start[i]) {
            dist[i] = 0.0;
            entry[i] = from;
        }
    }

    auto calc_leg_dist = [&](int u, const Vec2& a, const Vec2& b, double& out_dist) -> bool {
        out_dist = length(b - a);
        if (v.platforms[u].role == "bridge") {
            return segment_on_ground(v, a, b, 0.0);
        }
        if (!v.pits.empty() && is_ground(v, a) && !segment_on_ground(v, a, b, 0.0)) {
            Vec2 bp_wp;
            double bp_len = 0.0;
            bool bp_clean = false;
            if (find_pit_bypass_waypoint(v, a, b, bp_wp, bp_len, &bp_clean) && bp_clean) {
                out_dist = bp_len;
                return true;
            }
            return false;
        }
        return true;
    };

    for (int iter = 0; iter < m; ++iter) {
        int u = -1;
        double best_d = kInf;
        for (int i = 0; i < m; ++i) {
            if (!vis[i] && dist[i] < best_d) {
                best_d = dist[i];
                u = i;
            }
        }
        if (u < 0) break;
        vis[u] = 1;
        for (int w = 0; w < m; ++w) {
            if (!has_edge[u * m + w]) continue;
            const Vec2& jpt = edge_jpt[u * m + w];
            double leg_dist = 0.0;
            if (!calc_leg_dist(u, entry[u], jpt, leg_dist)) {
                continue;
            }
            double obs_pen = point_near_obstacle_pen(v, jpt, 0.75) * 1.4;
            double nd = dist[u] + leg_dist + obs_pen;
            if (nd < dist[w]) {
                dist[w] = nd;
                parent[w] = u;
                entry[w] = jpt;
            }
        }
    }

    // Evaluate every incoming edge into any goal platform for exact Euclidean total length
    double best_total = kInf;
    int best_prev = -1;
    int best_goal = -1;
    for (int g = 0; g < m; ++g) {
        if (!is_goal[g]) continue;
        for (int u = 0; u < m; ++u) {
            if (dist[u] >= kInf * 0.5 || !has_edge[u * m + g]) continue;
            const Vec2& jpt = edge_jpt[u * m + g];
            if (parent[u] == g && length(jpt - entry[u]) < 0.25) {
                continue;
            }
            double leg_dist = 0.0;
            if (!calc_leg_dist(u, entry[u], jpt, leg_dist)) {
                continue;
            }
            double close_dist = length(final_to - jpt);
            if (is_ground(v, final_to) && !segment_on_ground(v, jpt, final_to, 0.0)) {
                Vec2 bp_wp;
                double bp_len = 0.0;
                bool bp_clean = false;
                if (find_pit_bypass_waypoint(v, jpt, final_to, bp_wp, bp_len, &bp_clean) && bp_clean) {
                    close_dist = bp_len;
                } else {
                    continue;
                }
            }
            double obs_pen = point_near_obstacle_pen(v, jpt, 0.75) * 1.4;
            double total = dist[u] + leg_dist + close_dist + obs_pen;
            if (total < best_total) {
                best_total = total;
                best_prev = u;
                best_goal = g;
            }
        }
    }

    if (has_pit_bypass &&
        (best_prev < 0 || best_goal < 0 || (pit_bypass_clean && pit_len + 0.5 < best_total))) {
        res.waypoint = pit_wp;
        res.via_bridge = is_on_bridge(v, from);
        return res;
    }

    if (best_prev < 0 || best_goal < 0) {
        res.reachable = false;
        Vec2 safe_d = safe_inward_dir(v, from, normalize(final_to - from, {1.0, 0.0}),
                                      length(from) > v.arena_radius - 2.6);
        res.waypoint = from + safe_d * 2.0;
        res.via_bridge = is_on_bridge(v, from);
        return res;
    }

    // Reconstruct junction chain: [j_0, j_1, ..., j_last, final_to]
    std::vector<Vec2> rev_wps;
    rev_wps.push_back(final_to);
    rev_wps.push_back(edge_jpt[best_prev * m + best_goal]);
    int cur = best_prev;
    int guard = 0;
    while (cur >= 0 && parent[cur] >= 0 && guard++ < m) {
        int prev = parent[cur];
        rev_wps.push_back(edge_jpt[prev * m + cur]);
        cur = prev;
    }
    std::reverse(rev_wps.begin(), rev_wps.end());

    // Pick farthest directly-walkable waypoint along the chain (with corridor side padding first)
    for (int idx = static_cast<int>(rev_wps.size()) - 1; idx >= 0; --idx) {
        if (length(rev_wps[idx] - from) > 0.30 && segment_on_ground(v, from, rev_wps[idx], 0.26)) {
            res.waypoint = rev_wps[idx];
            res.via_bridge = (idx < static_cast<int>(rev_wps.size()) - 1) || is_on_bridge(v, from) ||
                             is_on_bridge(v, rev_wps[idx]);
            return res;
        }
    }
    for (int idx = static_cast<int>(rev_wps.size()) - 1; idx >= 0; --idx) {
        if (length(rev_wps[idx] - from) > 0.20 && segment_on_ground(v, from, rev_wps[idx], 0.0)) {
            res.waypoint = rev_wps[idx];
            res.via_bridge = true;
            return res;
        }
    }
    for (const auto& wp : rev_wps) {
        if (length(wp - from) > 0.20) {
            Vec2 bp_wp;
            double bp_len = 0.0;
            bool bp_clean = false;
            if (!v.pits.empty() && find_pit_bypass_waypoint(v, from, wp, bp_wp, bp_len, &bp_clean) &&
                length(bp_wp - from) > 0.20) {
                res.waypoint = bp_wp;
            } else {
                res.waypoint = wp;
            }
            res.via_bridge = true;
            return res;
        }
    }
    res.waypoint = final_to;
    res.via_bridge = true;
    return res;
}

static Vec2 find_safest_retreat_point(const BotView& v, const Vec2& from) {
    if (v.platforms.empty() && v.pits.empty()) return {0.0, 0.0};
    double best_score = -1e9;
    Vec2 best_pt = {0.0, 0.0};
    bool found = false;
    auto eval_cand = [&](const Vec2& c) {
        if (!is_ground(v, c, 0.35)) return;
        double m = ground_margin(v, c, 2.6);
        double obs_pen = point_near_obstacle_pen(v, c, 1.0) * 3.0;
        double score = -length(c) * 1.45 + std::min(m, 2.4) * 1.85 - length(c - from) * 0.14 - obs_pen;
        if (score > best_score) {
            best_score = score;
            best_pt = c;
            found = true;
        }
    };
    if (is_ground(v, {0.0, 0.0}, 0.5)) {
        eval_cand({0.0, 0.0});
    }
    for (const auto& pf : v.platforms) {
        double min_dim = (pf.kind == "rect") ? std::min(pf.hx, pf.hy) : pf.r;
        double inset = std::min(1.1, min_dim * 0.55);
        eval_cand(inset_point_on_platform(pf, {0.0, 0.0}, inset));
        eval_cand({pf.x, pf.y});
    }
    if (!v.pits.empty()) {
        double r_ring = std::max(1.2, std::min(v.arena_radius * 0.55, v.arena_radius - 2.2));
        for (const auto& d : unit_dirs_12()) {
            eval_cand(d * r_ring);
        }
    }
    if (found) return best_pt;
    return from + safe_inward_dir(v, from, {0.0, 0.0}, true) * 2.0;
}

static Vec2 clamp_safe_move(const BotView& v, const PlayerState& me, const Vec2& desired_move, double strictness) {
    double mlen = length(desired_move);
    if (mlen < 1e-6) {
        double m = ground_margin(v, me.pos, 1.5);
        if (m < 0.55 * strictness) {
            return safe_inward_dir(v, me.pos, {0.0, 0.0}, length(me.pos) > v.arena_radius - 2.6);
        }
        return {0.0, 0.0};
    }
    Vec2 dir = desired_move / mlen;
    if (v.platforms.empty() && v.pits.empty() && length(me.pos) < v.arena_radius - 2.0) {
        return dir;
    }

    double min_step = 0.55 + 0.55 * strictness;  // ~0.80 (starter), 0.96 (brawler), 1.10 (anchor/whipmaster)
    double sd_cur = safe_step_dist(v, me.pos, dir, min_step + 0.35);
    Vec2 next_drift = me.pos + me.vel * (0.18 * strictness) + dir * (0.55 * strictness);
    bool drift_ok = is_ground(v, next_drift);
    if (drift_ok && strictness >= 0.9) {
        drift_ok = (ground_margin(v, next_drift, 0.8) >= 0.25);
    }
    if (sd_cur >= min_step && drift_ok) {
        return dir;
    }

    double best_score = -1e9;
    Vec2 best_dir = dir;
    for (const auto& d : unit_dirs_16()) {
        double sd = safe_step_dist(v, me.pos, d, 2.4);
        Vec2 q = me.pos + me.vel * (0.18 * strictness) + d * (0.60 * strictness);
        bool q_ok = is_ground(v, q);
        double align = dot(d, dir);
        Vec2 p_step = me.pos + d * std::min(0.85, sd * 0.65);
        Vec2 perp = {-d.y, d.x};
        double side_clear = (sd > 0.1) ? std::min(safe_step_dist(v, p_step, perp, 1.5),
                                                  safe_step_dist(v, p_step, -perp, 1.5))
                                       : 0.0;
        double score = (q_ok ? 4.0 : -4.0) + (sd >= min_step ? 2.5 : sd * 2.0) + align * 2.1 +
                       std::min(sd, 2.2) * 0.65 + side_clear * (0.85 * strictness);
        if (score > best_score) {
            best_score = score;
            best_dir = d;
        }
    }
    return best_dir;
}

static bool whip_recoil_safe(const BotView& v, const Rules& rules, const PlayerState& me, const Vec2& wdir,
                             double power, double horizon = 0.28) {
    double dt = 1.0 / std::max(1, rules.tick_hz);
    double m_p = std::max(0.1, rules.player_mass + 0.5 * rules.chain_mass);
    double m_b = std::max(0.1, rules.ball_mass + 0.5 * rules.chain_mass);
    double imp = rules.whip_max_impulse * power * dt;
    double dv_mag = imp / m_p;
    Vec2 v_after = me.vel - wdir * dv_mag;
    if (!is_ground(v, me.pos + v_after * 0.11)) return false;
    if (!is_ground(v, me.pos + v_after * (horizon * 0.68))) return false;
    if (!is_ground(v, me.pos + v_after * horizon)) return false;

    // Also predict taut-chain snap yank if whipping stretches the ball past chain_length!
    if (me.embed_state == "air") {
        Vec2 bv_after = me.ball_vel + wdir * (imp / m_b);
        Vec2 p_next = me.pos + v_after * dt;
        Vec2 b_next = me.ball_pos + bv_after * dt;
        Vec2 diff = b_next - p_next;
        double dist = length(diff);
        if (dist > rules.chain_length - 0.18 && dist > 1e-6) {
            Vec2 nrm = diff / dist;
            double v_rel = dot(bv_after - v_after, nrm);
            if (v_rel > 0.0) {
                double w_body = 1.0 / m_p;
                double w_ball = 1.0 / m_b;
                double jt = v_rel * (1.0 - rules.tension_damping) / (w_body + w_ball);
                Vec2 v_snap = v_after + nrm * (jt * w_body);
                if (!is_ground(v, p_next + v_snap * 0.14)) return false;
                if (!is_ground(v, p_next + v_snap * horizon)) return false;
            }
        }
    }
    return true;
}

static bool reel_pull_safe(const BotView& v, const Rules& rules, const PlayerState& me, double power,
                           double horizon = 0.26) {
    Vec2 to_ball = me.ball_pos - me.pos;
    double bdist = length(to_ball);
    if (bdist <= 0.25) return true;
    Vec2 rdir = to_ball / bdist;
    double dt = 1.0 / std::max(1, rules.tick_hz);
    double m_p = std::max(0.1, rules.player_mass + 0.5 * rules.chain_mass);
    double dv_mag = (rules.reel_max_impulse * power * dt) / m_p;
    Vec2 v_after = me.vel + rdir * dv_mag;
    if (!is_ground(v, me.pos + v_after * 0.11)) return false;
    if (!is_ground(v, me.pos + v_after * (horizon * 0.68))) return false;
    if (!is_ground(v, me.pos + v_after * horizon)) return false;
    return true;
}

static bool try_void_ball_rescue(const BotView& v, const Rules& rules, const PlayerState& me, const Vec2& inward,
                                 Action& a, double z_thresh = -0.05) {
    if (me.embed_state != "air") return false;
    bool dropping_over_void =
        (me.ball_z < z_thresh) || (!is_ground(v, me.ball_pos) && me.ball_z < 0.28 && me.ball_vz < -1.2);
    if (!dropping_over_void) return false;
    Vec2 away_ball = normalize(me.pos - me.ball_pos, inward);
    Vec2 brace_move = clamp_safe_move(
        v, me, safe_inward_dir(v, me.pos, away_ball, length(me.pos) > v.arena_radius - 2.4), 0.95);
    a.move_x = brace_move.x;
    a.move_y = brace_move.y;
    a.stance = 1.0;
    if (me.slipping) {
        a.reel_power = 0.0;
        return true;
    }
    double dt = 1.0 / std::max(1, rules.tick_hz);
    double next_stance = std::min(1.0, me.stance + rules.stance_change_rate_per_sec * dt);
    double grip_est = lerp(rules.grip_light, rules.grip_braced, next_stance);
    double safe_pull = std::max(0.0, grip_est - 24.0);
    double max_p = clamp_val(safe_pull / std::max(1.0, rules.reel_max_impulse), 0.0, 1.0);
    // Respect cliff margin toward the dangling ball: near the ledge, haul with controlled tension so
    // braced backward footing (move_accel_braced) overpowers Newton's 3rd Law horizontal pull!
    Vec2 to_ball = normalize(me.ball_pos - me.pos, -away_ball);
    double edge_dist = safe_step_dist(v, me.pos, to_ball, 3.0);
    if (edge_dist < 1.8) {
        double min_edge_cap = (next_stance >= 0.85) ? 0.36 : 0.24;
        double edge_cap = clamp_val(min_edge_cap + 0.30 * (edge_dist / 1.8), min_edge_cap, 0.66);
        max_p = std::min(max_p, edge_cap);
    }
    a.reel_power = max_p;
    return true;
}

static bool try_hazard_recovery(const BotView& v, const Rules& rules, const PlayerState& me, const Vec2& inward,
                                Action& a, bool prefer_parry = false) {
    double my_r = length(me.pos);
    double spd = length(me.vel);
    Vec2 future1 = me.pos + me.vel * 0.14;
    Vec2 future2 = me.pos + me.vel * 0.26;
    Vec2 future3 = me.pos + me.vel * 0.40;
    double my_margin = ground_margin(v, me.pos, 2.4);

    bool vel_off_edge = !is_ground(v, future1) || !is_ground(v, future2) ||
                        (me.slipping && !is_ground(v, future3));
    bool rim_danger = (my_r > v.arena_radius - 1.45) ||
                      (my_margin < 0.56 && (me.slipping || spd > 2.0));
    bool narrow_slip = me.slipping && (my_margin < 0.95) && (spd > 3.2) &&
                       !is_ground(v, me.pos + normalize(me.vel, {1.0, 0.0}) * 1.35);
    bool cliff_danger = vel_off_edge || rim_danger || narrow_slip;

    Vec2 rescue_dir = inward;
    if (cliff_danger) {
        Vec2 anti_vel = (spd > 0.8) ? normalize(-me.vel, inward) : Vec2{0.0, 0.0};
        rescue_dir = safe_inward_dir(v, me.pos, anti_vel, my_r > v.arena_radius - 2.2);
    }
    bool wall_danger = false;
    if (me.slipping && spd > 1e-6 && spd >= rules.wall_min_speed * 0.90) {
        Vec2 vdir = me.vel / spd;
        for (const auto& pil : v.pillars) {
            Vec2 to_pil = Vec2{pil.x, pil.y} - me.pos;
            double pd = length(to_pil);
            if (pd < pil.r + rules.player_radius + spd * 0.25 && dot(vdir, normalize(to_pil)) > 0.78) {
                wall_danger = true;
                rescue_dir = normalize(-to_pil, inward);
                break;
            }
        }
        if (!wall_danger) {
            for (const auto& w : v.walls) {
                double t_ab = 0.0;
                Vec2 p_ab, p_cd;
                closest_segment_pair(me.pos, future2, {w.x1, w.y1}, {w.x2, w.y2}, t_ab, p_ab, p_cd);
                Vec2 q_now = closest_on_segment(me.pos, {w.x1, w.y1}, {w.x2, w.y2});
                Vec2 to_q = q_now - me.pos;
                if (length(p_ab - p_cd) < w.r + rules.player_radius + 0.15 &&
                    dot(vdir, normalize(to_q, vdir)) > 0.35) {
                    wall_danger = true;
                    rescue_dir = normalize(me.pos - q_now, inward);
                    break;
                }
            }
        }
    }

    // Detect imminent enemy hammer-crush against a nearby pillar or wall
    bool crush_danger = false;
    bool crush_parryable = false;
    if (!cliff_danger && !wall_danger) {
        bool near_obs = false;
        double best_clearance = 2.0;
        Vec2 obs_pt = {0.0, 0.0};
        for (const auto& pil : v.pillars) {
            double clearance = length(me.pos - Vec2{pil.x, pil.y}) - (pil.r + rules.player_radius);
            if (clearance < best_clearance) {
                best_clearance = clearance;
                obs_pt = {pil.x, pil.y};
                near_obs = true;
            }
        }
        for (const auto& w : v.walls) {
            Vec2 q = closest_on_segment(me.pos, {w.x1, w.y1}, {w.x2, w.y2});
            double clearance = length(me.pos - q) - (w.r + rules.player_radius);
            if (clearance < best_clearance) {
                best_clearance = clearance;
                obs_pt = q;
                near_obs = true;
            }
        }
        if (near_obs) {
            Vec2 to_obs = normalize(obs_pt - me.pos, -inward);
            Vec2 away_obs = -to_obs;
            for (const auto& other : v.players) {
                if (other.seat == me.seat || other.team == me.team || !other.alive || other.embed_state != "air" ||
                    other.ball_z < -0.60) {
                    continue;
                }
                Vec2 rel = me.pos - other.ball_pos;
                double dist = length(rel);
                double bspd = length(other.ball_vel);
                if (dist < 5.5 && bspd > 1e-6 && bspd >= rules.hit_min_speed * 0.90) {
                    Vec2 bdir = other.ball_vel / bspd;
                    double approach = dot(bdir, normalize(rel));
                    double tti = dist / bspd;
                    if (approach > 0.65 && tti < 0.32 && dot(bdir, to_obs) > 0.45) {
                        crush_danger = true;
                        Vec2 perp = {-bdir.y, bdir.x};
                        if (dot(perp, away_obs) < 0.0) perp = -perp;
                        if (std::abs(dot(perp, away_obs)) < 0.1 && dot(perp, inward) < 0.0) perp = -perp;
                        rescue_dir = normalize(perp * 0.85 + away_obs * 0.60, away_obs);
                        if (me.embed_state == "air" && tti < 0.24 &&
                            length(other.ball_pos - me.ball_pos) < 3.2) {
                            crush_parryable = true;
                        }
                        break;
                    }
                }
            }
        }
    }

    if (!cliff_danger && !wall_danger && !crush_danger) return false;
    rescue_dir = clamp_safe_move(v, me, rescue_dir, 0.85);
    Vec2 to_ball = me.ball_pos - me.pos;
    double bdist = length(to_ball);
    if (bdist > 0.5 && me.stamina > 6.0) {
        Vec2 bdir = to_ball / bdist;
        if (dot(bdir, rescue_dir) > 0.30 && is_ground(v, me.pos + bdir * std::min(1.2, bdist))) {
            a.move_x = rescue_dir.x;
            a.move_y = rescue_dir.y;
            a.stance = 0.02;
            a.reel_power = 1.0;
            return true;
        }
    }
    if (crush_danger && !cliff_danger && !wall_danger) {
        if (prefer_parry && crush_parryable && !me.slipping && me.stamina > 24.0) {
            return false;
        }
        a.move_x = rescue_dir.x;
        a.move_y = rescue_dir.y;
        if (me.embed_state != "air") {
            a.stance = 0.08;
            a.reel_power = 0.0;
            return true;
        }
        if (me.stamina > 12.0 && whip_recoil_safe(v, rules, me, -rescue_dir, 0.80, 0.26)) {
            a.stance = 0.12;
            a.whip_x = -rescue_dir.x;
            a.whip_y = -rescue_dir.y;
            a.whip_power = 0.80;
            return true;
        }
        a.stance = 0.08;
        return true;
    }
    if (me.embed_state == "air") {
        a.move_x = rescue_dir.x;
        a.move_y = rescue_dir.y;
        bool urgent_boost = me.slipping || wall_danger || spd > 4.2 || !is_ground(v, future1);
        double ball_out_proj = dot(me.ball_pos - me.pos, -rescue_dir);
        bool room_for_counter_whip = (ball_out_proj < rules.chain_length - 1.35);
        if (urgent_boost && room_for_counter_whip && me.stamina > 12.0) {
            a.stance = 0.96;
            a.whip_x = -rescue_dir.x;
            a.whip_y = -rescue_dir.y;
            a.whip_power = 0.78;
            return true;
        }
        // Ball already stretched outward (or moderate speed): brake cleanly so slip_timer decays & braced drag holds!
        a.stance = 1.0;
        a.whip_power = 0.0;
        return true;
    }
    return false;
}

static Vec2 steer_around_pillar(const Vec2& from, const Vec2& dir, const Pillar& pil, const Vec2& bias) {
    Vec2 perp = {-dir.y, dir.x};
    Vec2 to_pil = Vec2{pil.x, pil.y} - from;
    double side = dot(perp, to_pil);
    if (std::abs(side) > 0.05) {
        if (side > 0.0) perp = -perp;
    } else if (dot(perp, bias) < 0.0) {
        perp = -perp;
    }
    return normalize(dir * 0.45 + perp * 0.85, perp);
}

static Vec2 steer_around_obstacle(const BotView& v, const Vec2& from, const Vec2& to, const ObstacleHit& hit,
                                  double clearance, const Vec2& bias) {
    Vec2 dir = normalize(to - from, bias);
    if (!hit.is_wall) {
        Pillar pil{hit.closest_pt.x, hit.closest_pt.y, hit.r};
        return steer_around_pillar(from, dir, pil, bias);
    }
    Vec2 seg = hit.end2 - hit.end1;
    double wlen = length(seg);
    if (wlen < 1e-4) {
        Pillar pil{hit.end1.x, hit.end1.y, hit.r};
        return steer_around_pillar(from, dir, pil, bias);
    }
    Vec2 u = seg / wlen;
    Vec2 q = closest_on_segment(from, hit.end1, hit.end2);
    Vec2 out_n = normalize(from - q, {-u.y, u.x});

    double pad = hit.r + clearance;
    Vec2 wp1 = hit.end1 - u * pad;
    Vec2 wp2 = hit.end2 + u * pad;
    double cliff_safe = std::max(1.5, v.arena_radius - 1.4);
    auto cliff_pen = [&](const Vec2& p) {
        double pen = std::max(0.0, length(p) - cliff_safe) * 6.0;
        if (!v.platforms.empty() || !v.pits.empty()) {
            if (!is_ground(v, p)) {
                pen += 28.0;
            } else {
                double m = ground_margin(v, p, 1.0);
                if (m < 0.75) pen += (0.75 - m) * 12.0;
            }
        }
        return pen;
    };
    double cost1 = length(wp1 - from) + length(to - wp1) + cliff_pen(wp1);
    double cost2 = length(wp2 - from) + length(to - wp2) + cliff_pen(wp2);

    bool pick_end1 = false;
    if (std::abs(cost1 - cost2) > 1e-3) {
        pick_end1 = (cost1 < cost2);
    } else if (std::abs(length(wp1) - length(wp2)) > 1e-3) {
        pick_end1 = (length(wp1) < length(wp2));
    } else {
        pick_end1 = true;
    }

    Vec2 chosen_end = pick_end1 ? hit.end1 : hit.end2;
    Vec2 other_end = pick_end1 ? hit.end2 : hit.end1;
    Vec2 tang = pick_end1 ? -u : u;

    // Normal pointing toward `to`'s side of the wall (invariant as `from` walks around the wall)
    Vec2 to_n = {-u.y, u.x};
    double to_side = dot(to_n, to - chosen_end);
    if (std::abs(to_side) > 1e-3) {
        if (to_side < 0.0) to_n = -to_n;
    } else if (dot(to_n, from - q) > 0.0) {
        to_n = -to_n;
    }

    // If `from` and `to` are on the same side of the wall, graze past smoothly along `out_n` instead of routing behind it
    double from_side = dot(to_n, from - chosen_end);
    if (std::abs(to_side) > 1e-3 && from_side > 0.0 && dot(from - q, to_n) > 0.0) {
        Vec2 dir = normalize(to - from, tang);
        double dist_wall = length(from - q);
        double push = (dist_wall < hit.r + clearance) ? 0.72 : 0.45;
        return normalize(dir * (1.0 - push * 0.4) + out_n * push, out_n);
    }

    // Handle collinear end-to-end case where `from` is past the opposite endcap
    if (dot(from - other_end, -tang) > -0.2 && std::abs(dot(from - other_end, to_n)) < pad) {
        return normalize(-to_n * 0.78 + tang * 0.62, -to_n);
    }

    double along = dot(from - chosen_end, tang);
    if (along < 0.0) {
        double dist_wall = length(from - q);
        if (dist_wall < hit.r + clearance * 0.75) {
            return normalize(tang * 0.88 + out_n * 0.48, tang);
        }
        Vec2 shoulder = chosen_end + tang * pad - to_n * (hit.r + clearance * 0.85);
        return normalize(shoulder - from, tang);
    }

    // Past `chosen_end`: follow smooth circular tangent around the capsule endcap toward `to_n`
    Vec2 from_end = from - chosen_end;
    double dist_end = length(from_end);
    Vec2 rad = normalize(from_end, tang);
    double cross_sign = tang.x * to_n.y - tang.y * to_n.x;
    Vec2 circ_t = (cross_sign >= 0.0) ? Vec2{-rad.y, rad.x} : Vec2{rad.y, -rad.x};
    double radial_push = (dist_end < pad) ? clamp_val((pad - dist_end) / pad, 0.0, 0.70) : 0.0;
    return normalize(circ_t + rad * radial_push, circ_t);
}

static Vec2 push_spot_clear(const BotView& v, const Rules& rules, Vec2 spot, double safe_r) {
    if (!v.platforms.empty() || !v.pits.empty()) {
        if (!is_ground(v, spot, 0.25)) {
            spot = project_to_ground(v, spot, 0.55);
        }
    } else if (length(spot) > safe_r) {
        spot = spot * (safe_r / length(spot));
    }
    double min_clear = rules.player_radius + 0.45;
    for (const auto& pil : v.pillars) {
        Vec2 d = spot - Vec2{pil.x, pil.y};
        double dist = length(d);
        if (dist < pil.r + min_clear) {
            spot = Vec2{pil.x, pil.y} + normalize(d, {1.0, 0.0}) * (pil.r + min_clear);
        }
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(spot, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 d = spot - q;
        double dist = length(d);
        if (dist < w.r + min_clear) {
            Vec2 fallback = normalize(Vec2{-(w.y2 - w.y1), w.x2 - w.x1}, {1.0, 0.0});
            spot = q + normalize(d, fallback) * (w.r + min_clear);
        }
    }
    if (!v.platforms.empty() || !v.pits.empty()) {
        if (!is_ground(v, spot, 0.20)) {
            spot = project_to_ground(v, spot, 0.45);
        }
    } else if (length(spot) > safe_r) {
        spot = spot * (safe_r / length(spot));
    }
    return spot;
}

static bool want_extract_reel(const PlayerState& me, const Rules& rules) {
    if (me.slipping) return false;
    double full_cost = rules.reel_stamina_cost_per_sec * rules.extract_duration_sec;
    if (me.extract_progress > 0.0) return me.stamina > 1e-3;
    double start_need = std::min(rules.max_stamina - 1e-3, full_cost + 2.2);
    return me.stamina >= start_need;
}

// Level 0: starter - reckless chaser; crosses bridges cleanly, slowly extracts when stuck, rarely reels or dodges
static Action act_starter(const BotView& v, const Rules& rules) {
    const PlayerState& me = v.players[v.seat];
    Action a;
    if (me.embed_state != "air") {
        a.stance = std::max(0.75, rules.extract_stance_min + 0.15);
        a.reel_power = want_extract_reel(me, rules) ? 1.0 : 0.0;
        return a;
    }
    if (me.ball_z < -0.20) {
        Vec2 inward = safe_inward_dir(v, me.pos, normalize(me.pos - me.ball_pos), length(me.pos) > v.arena_radius - 2.0);
        a.move_x = inward.x;
        a.move_y = inward.y;
        a.stance = 1.0;
        if (!me.slipping) {
            double dt = 1.0 / std::max(1, rules.tick_hz);
            double next_stance = std::min(1.0, me.stance + rules.stance_change_rate_per_sec * dt);
            double grip_est = lerp(rules.grip_light, rules.grip_braced, next_stance);
            a.reel_power = clamp_val(std::max(0.0, grip_est - 24.0) / std::max(1.0, rules.reel_max_impulse), 0.0, 1.0);
        }
        return a;
    }
    const PlayerState* target = find_nearest_enemy(v, me);
    if (!target) return a;
    Vec2 diff = target->pos - me.pos;
    double d_e = length(diff);
    Vec2 to_e = normalize(diff);

    Vec2 move_dir = to_e;
    if (length(me.pos) > v.arena_radius - 1.8) {
        Vec2 retreat_pt = find_safest_retreat_point(v, me.pos);
        RouteResult rt = route_across_platforms(v, me.pos, retreat_pt);
        move_dir = normalize(rt.waypoint - me.pos, safe_inward_dir(v, me.pos, {0.0, 0.0}, true));
    } else {
        RouteResult rt = route_across_platforms(v, me.pos, target->pos);
        move_dir = normalize(rt.waypoint - me.pos, to_e);
    }
    move_dir = clamp_safe_move(v, me, move_dir, 0.50);
    a.move_x = move_dir.x;
    a.move_y = move_dir.y;
    a.stance = 0.25;
    double my_margin = ground_margin(v, me.pos, 1.5);
    if (d_e < rules.chain_length + 2.4 && me.stamina > 18.0 && my_margin > 0.72) {
        a.whip_x = to_e.x;
        a.whip_y = to_e.y;
        a.whip_power = 0.72;
    } else if (me.ball_z < 0.18 && me.stamina > 24.0 && my_margin > 0.85) {
        Vec2 rel = me.ball_pos - me.pos;
        Vec2 tang = normalize({-rel.y, rel.x}, to_e);
        a.stance = 0.75;
        a.whip_x = tang.x;
        a.whip_y = tang.y;
        a.whip_power = 0.50;
    }
    return a;
}

// Level 1: brawler - simple aggressive fighter; navigates bridges/shrink, forgets stall risk & dodges, extracts bluntly
static Action act_brawler(const BotView& v, const Rules& rules) {
    const PlayerState& me = v.players[v.seat];
    Action a;
    const PlayerState* target = find_nearest_enemy(v, me);
    if (!target) return a;

    double r = length(me.pos);
    double my_margin = ground_margin(v, me.pos, 2.0);
    bool shrink_urgent = (r > v.arena_radius - 2.6);
    Vec2 inward = safe_inward_dir(v, me.pos, {0.0, 0.0}, shrink_urgent);
    if (me.embed_state != "air") {
        bool edge_push = shrink_urgent || (my_margin < 0.75);
        a.move_x = edge_push ? inward.x : 0.0;
        a.move_y = edge_push ? inward.y : 0.0;
        a.stance = std::min(1.0, rules.extract_stance_min + 0.15);
        a.reel_power = want_extract_reel(me, rules) ? 1.0 : 0.0;
        return a;
    }
    if (try_void_ball_rescue(v, rules, me, inward, a, -0.05)) {
        return a;
    }

    Vec2 to_e = target->pos - me.pos;
    double d_e = length(to_e);
    Vec2 edir = normalize(to_e);

    Vec2 nav_goal = shrink_urgent ? find_safest_retreat_point(v, me.pos) : target->pos;
    RouteResult rt = route_across_platforms(v, me.pos, nav_goal);
    Vec2 move = normalize(rt.waypoint - me.pos, inward);
    if (!shrink_urgent && !rt.via_bridge && d_e < 1.8 && my_margin > 1.0) {
        Vec2 strafe = {-edir.y, edir.x};
        if (dot(strafe, inward) < 0.0) strafe = -strafe;
        move = strafe;
    }
    for (const auto& pil : v.pillars) {
        Vec2 from_p = me.pos - Vec2{pil.x, pil.y};
        if (length(from_p) < pil.r + 1.3) move += normalize(from_p) * 2.5;
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(me.pos, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 from_w = me.pos - q;
        if (length(from_w) < w.r + 1.3) {
            Vec2 nrm = normalize(from_w, inward);
            move += nrm * 2.5;
            Vec2 wtang = normalize(Vec2{w.x2 - w.x1, w.y2 - w.y1}, {-nrm.y, nrm.x});
            if (dot(wtang, rt.waypoint - me.pos) < 0.0) wtang = -wtang;
            move += wtang * 1.2;
        }
    }
    move = clamp_safe_move(v, me, move, 0.78);
    a.move_x = move.x;
    a.move_y = move.y;

    double bdist = length(me.ball_pos - me.pos);
    bool ball_away = dot(me.ball_vel, edir) < 1.0 && bdist > 3.8;

    if (ball_away && me.stamina > 16.0) {
        bool safe_reel = reel_pull_safe(v, rules, me, 0.75, 0.22);
        a.stance = safe_reel ? 0.65 : 0.92;
        a.reel_power = safe_reel ? 0.75 : 0.45;
    } else if (d_e < rules.chain_length + 1.0 && me.stamina > 24.0) {
        bool recoil_ok = (my_margin > 0.65) && whip_recoil_safe(v, rules, me, edir, 0.80, 0.22);
        if (recoil_ok) {
            a.stance = (r > v.arena_radius - 2.8 || bdist <= 3.4) ? 0.70 : 0.52;
            a.whip_x = edir.x;
            a.whip_y = edir.y;
            a.whip_power = 0.80;
        } else {
            a.stance = 0.78;
        }
    } else if (me.ball_z < 0.22 && me.ball_vz < 0.5 && me.stamina > 20.0 && my_margin > 0.75) {
        Vec2 rel = me.ball_pos - me.pos;
        Vec2 tang = normalize({-rel.y, rel.x}, edir);
        if (whip_recoil_safe(v, rules, me, tang, 0.52, 0.20)) {
            a.stance = 0.85;
            a.whip_x = tang.x;
            a.whip_y = tang.y;
            a.whip_power = 0.52;
        } else {
            a.stance = 0.90;
        }
    } else {
        a.stance = (r > v.arena_radius - 2.8 || my_margin < 0.85) ? 0.70 : 0.25;
    }
    return a;
}

// Level 2: anchor - pillar/void-aware throws, bridge routing, recoil-safe bracing, punishes stuck foes
static Action act_anchor(const BotView& v, const Rules& rules) {
    const PlayerState& me = v.players[v.seat];
    Action a;

    // Pick target, preferring close/same-island enemies or stuck/extracting enemies
    const PlayerState* target = nullptr;
    double best_score = -1e9;
    const int n = static_cast<int>(v.players.size());
    for (int off = 1; off < n; ++off) {
        const auto& p = v.players[(me.seat + off) % n];
        if (p.seat == me.seat || p.team == me.team || !p.alive) continue;
        double d = length(p.pos - me.pos);
        double stuck_bonus = (p.embed_state != "air") ? 2.4 : 0.0;
        double ext_bonus = (p.extract_progress > 0.0) ? 2.8 : 0.0;
        double local_bonus = ((!v.platforms.empty() || !v.pits.empty()) && segment_on_ground(v, me.pos, p.pos, 0.15)) ? 0.9 : 0.0;
        double score = -d + stuck_bonus + ext_bonus + local_bonus + 0.03 * (p.pos.x + 0.31 * p.pos.y);
        if (score > best_score) {
            best_score = score;
            target = &p;
        }
    }
    if (!target) return a;

    double my_r = length(me.pos);
    double safe_r = std::max(1.5, v.arena_radius - 2.8);
    bool shrink_urgent = (my_r > v.arena_radius - 2.6);
    double my_margin = ground_margin(v, me.pos, 2.4);
    Vec2 inward = safe_inward_dir(v, me.pos, {0.0, 0.0}, shrink_urgent);

    // Mid-flight knockback / cliff-edge / void-edge / wall-smash recovery
    if (try_hazard_recovery(v, rules, me, inward, a)) {
        return a;
    }
    // Emergency void-ball cliff-drag rescue: brace & reel ball back up out of pit/abyss
    if (try_void_ball_rescue(v, rules, me, inward, a, -0.05)) {
        return a;
    }

    // Check immediate incoming enemy ball threat for defensive dodging
    Vec2 dodge = {0.0, 0.0};
    for (const auto& other : v.players) {
        if (other.seat == me.seat || other.team == me.team || !other.alive || other.embed_state != "air" ||
            other.ball_z < -0.60) continue;
        Vec2 rel = me.pos - other.ball_pos;
        double dist = length(rel);
        double bspd = length(other.ball_vel);
        if (dist < 4.5 && bspd > rules.hit_min_speed) {
            Vec2 bdir = other.ball_vel / bspd;
            if (dot(bdir, normalize(rel)) > 0.7 && dist / bspd < 0.28) {
                Vec2 perp = {-bdir.y, bdir.x};
                double sd_pos = safe_step_dist(v, me.pos, perp, 2.0);
                double sd_neg = safe_step_dist(v, me.pos, -perp, 2.0);
                if (sd_neg > sd_pos + 0.15 || (std::abs(sd_neg - sd_pos) <= 0.15 && dot(perp, inward) < 0.0)) {
                    perp = -perp;
                }
                dodge += perp * 3.0;
            }
        }
    }

    if (me.embed_state != "air") {
        if (shrink_urgent || my_margin < 0.85) {
            a.move_x = inward.x;
            a.move_y = inward.y;
        } else if (len2(dodge) > 1e-6) {
            Vec2 dmove = clamp_safe_move(v, me, dodge, 0.90) * 0.35;
            a.move_x = dmove.x;
            a.move_y = dmove.y;
        }
        a.stance = 0.96;
        a.reel_power = want_extract_reel(me, rules) ? 1.0 : 0.0;
        return a;
    }

    Vec2 lead = target->pos + target->vel * 0.18;
    Vec2 to_e = lead - me.pos;
    double d_e = length(to_e);
    Vec2 edir = normalize(to_e);

    Vec2 spot = push_spot_clear(v, rules, lead - edir * (rules.chain_length * 0.55), safe_r);
    Vec2 nav_goal = shrink_urgent ? find_safest_retreat_point(v, me.pos) : spot;
    RouteResult rt = route_across_platforms(v, me.pos, nav_goal);
    Vec2 move = (rt.waypoint - me.pos) + dodge;
    ObstacleHit sight_obs;
    if (obstacle_blocks_shot(v, me.pos, rt.waypoint, rules.player_radius * 0.80, &sight_obs) && sight_obs.is_wall) {
        Vec2 around = steer_around_obstacle(v, me.pos, rt.waypoint, sight_obs, rules.player_radius + 0.55, inward);
        move = around * 4.0 + dodge;
    }
    if (my_r > safe_r && !shrink_urgent) move += inward * 2.4;
    for (const auto& pil : v.pillars) {
        Vec2 from_p = me.pos - Vec2{pil.x, pil.y};
        if (length(from_p) < pil.r + 1.5) move += normalize(from_p) * 3.0;
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(me.pos, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 from_w = me.pos - q;
        if (length(from_w) < w.r + 1.5) move += normalize(from_w, inward) * 3.0;
    }
    move = clamp_safe_move(v, me, move, 1.0);

    Vec2 rel_b = me.ball_pos - me.pos;
    double bdist = length(rel_b);
    double bspd = length(me.ball_vel);
    Vec2 b2e = lead - me.ball_pos;
    double b2ed = length(b2e);
    Vec2 b2edir = normalize(b2e, edir);
    double b_toward = dot(me.ball_vel, b2edir);

    bool stall_risk = (bdist >= rules.embed_min_dist - 0.15) && (bspd < rules.ground_embed_speed + 1.2);
    bool need_reload = (bdist > 3.9 && b_toward < 3.0) || (d_e > rules.chain_length + 1.4 && bdist > 2.4) ||
                       (stall_risk && d_e > rules.chain_length + 0.6);
    a.move_x = move.x;
    a.move_y = move.y;

    if (need_reload && me.stamina > 12.0) {
        bool pull_ok = reel_pull_safe(v, rules, me, 1.0, 0.26);
        a.stance = 0.96;
        a.reel_power = pull_ok ? 1.0 : 0.48;
    } else if (d_e < rules.chain_length + 1.8 && me.stamina > 20.0 && (bdist <= 4.0 || b_toward > 3.0 || b2ed < 3.8)) {
        Vec2 shot_dir = b2edir;
        ObstacleHit block_obs;
        bool hold_fire = false;
        if (obstacle_blocks_shot(v, me.ball_pos, lead, rules.ball_radius * 0.55, &block_obs)) {
            Vec2 nudge = steer_around_obstacle(v, me.ball_pos, lead, block_obs, rules.ball_radius + 0.50, inward);
            if (!block_obs.is_wall) {
                shot_dir = normalize(b2edir * 0.70 + nudge * 0.45, b2edir);
            } else {
                Vec2 cand = normalize(b2edir * 0.35 + nudge * 0.85, nudge);
                double probe = std::min(b2ed, 2.5);
                if (dot(nudge, b2edir) > 0.45 &&
                    !obstacle_blocks_shot(v, me.ball_pos, me.ball_pos + cand * probe, rules.ball_radius * 0.45)) {
                    shot_dir = cand;
                } else if (dot(nudge, b2edir) > 0.35 &&
                           !obstacle_blocks_shot(v, me.ball_pos, me.ball_pos + nudge * probe, rules.ball_radius * 0.45)) {
                    shot_dir = nudge;
                } else {
                    hold_fire = true;
                }
            }
        }
        if (hold_fire) {
            if ((bdist > 2.0 || stall_risk) && me.stamina > 12.0) {
                bool wall_between = obstacle_blocks_shot(v, me.ball_pos, me.pos, rules.ball_radius * 0.35);
                bool pull_ok = reel_pull_safe(v, rules, me, wall_between ? 0.45 : 0.90, 0.24);
                a.stance = pull_ok ? 0.85 : 0.96;
                a.reel_power = pull_ok ? (wall_between ? 0.45 : 0.90) : 0.46;
            } else {
                a.stance = (my_r > safe_r * 0.9 || my_margin < 0.9) ? 0.9 : 0.25;
            }
        } else if (whip_recoil_safe(v, rules, me, shot_dir, 1.0, 0.28)) {
            a.stance = 0.96;
            a.whip_x = shot_dir.x;
            a.whip_y = shot_dir.y;
            a.whip_power = 1.0;
        } else if (!me.slipping && my_margin > 0.35 && whip_recoil_safe(v, rules, me, shot_dir, 0.44, 0.14)) {
            // Non-slipping braced poke near bridge/void ledge
            a.stance = 0.98;
            a.whip_x = shot_dir.x;
            a.whip_y = shot_dir.y;
            a.whip_power = 0.44;
        } else {
            a.stance = 0.94;
        }
    } else if (me.ball_z < 0.24 && me.ball_vz < 0.5 && me.stamina > 20.0 && my_margin > 0.70) {
        Vec2 tang = normalize({-rel_b.y, rel_b.x}, edir);
        if (whip_recoil_safe(v, rules, me, tang, 0.50, 0.22)) {
            a.stance = 0.92;
            a.whip_x = tang.x;
            a.whip_y = tang.y;
            a.whip_power = 0.50;
        } else {
            a.stance = (my_r > safe_r * 0.9 || my_margin < 0.9) ? 0.9 : 0.25;
        }
    } else {
        a.stance = (my_r > safe_r * 0.9 || my_margin < 0.9) ? 0.9 : 0.25;
    }
    return a;
}

// Level 3: whipmaster - bridge-knockoff predator, recoil-safe, curve shots, parry, safe grapple mobility
static Action act_whipmaster(const BotView& v, const Rules& rules) {
    const PlayerState& me = v.players[v.seat];
    Action a;

    // 1. Target priority: proximity + bridge/void-edge knockoff bonus + extracting/embedded punish + low HP + anvil angle
    const PlayerState* target = nullptr;
    double best_score = -1e9;
    const int n = static_cast<int>(v.players.size());
    for (int off = 1; off < n; ++off) {
        const auto& p = v.players[(me.seat + off) % n];
        if (p.seat == me.seat || p.team == me.team || !p.alive) continue;
        double d = length(p.pos - me.pos);
        double er = length(p.pos);
        double obs_bonus = 0.0;
        for (const auto& pil : v.pillars) {
            double clear = length(p.pos - Vec2{pil.x, pil.y}) - pil.r;
            if (clear < 2.6) obs_bonus = std::max(obs_bonus, 2.6 - clear);
        }
        for (const auto& w : v.walls) {
            Vec2 q = closest_on_segment(p.pos, {w.x1, w.y1}, {w.x2, w.y2});
            double clear = length(p.pos - q) - w.r;
            if (clear < 2.8) obs_bonus = std::max(obs_bonus, 2.8 - clear);
        }
        double void_bonus = 0.0;
        double local_bonus = 0.0;
        if (!v.platforms.empty() || !v.pits.empty()) {
            double em = ground_margin(v, p.pos, 2.4);
            if (em < 1.8) void_bonus += (1.8 - em) * 2.2;
            if (is_on_bridge(v, p.pos)) void_bonus += 1.6;
            if (segment_on_ground(v, me.pos, p.pos, 0.15)) local_bonus = 1.2;
        }
        double stuck_bonus = (p.embed_state != "air") ? 3.2 : 0.0;
        double ext_bonus = (p.extract_progress > 0.05) ? (4.5 * p.extract_progress + 1.5) : 0.0;
        double score = -d * 1.1 + (100.0 - p.hp) * 0.05 + er * 0.35 + obs_bonus * 1.2 +
                       void_bonus + local_bonus + stuck_bonus + ext_bonus + 0.04 * (p.pos.x + 0.37 * p.pos.y);
        if (score > best_score) {
            best_score = score;
            target = &p;
        }
    }
    if (!target) return a;

    double my_r = length(me.pos);
    double ball_r = length(me.ball_pos);
    double safe_r = std::max(1.6, v.arena_radius - 2.6);
    bool shrink_urgent = (my_r > safe_r);
    double my_margin = ground_margin(v, me.pos, 2.4);
    Vec2 inward = safe_inward_dir(v, me.pos, {0.0, 0.0}, shrink_urgent);

    // 2. Emergency knockback / cliff / void-edge / wall-smash / hammer-crush rescue via grapple or counter-whip
    if (try_hazard_recovery(v, rules, me, inward, a, true)) {
        return a;
    }
    // 2b. Emergency void-ball cliff-drag rescue: brace & reel ball back up out of pit/abyss
    if (try_void_ball_rescue(v, rules, me, inward, a, -0.05)) {
        return a;
    }

    // 3. Detect incoming flying enemy ball threat -> parry or dodge sideways onto safe ground
    Vec2 dodge = {0.0, 0.0};
    bool imminent_hit = false;
    const PlayerState* parry_threat = nullptr;
    double best_threat_t = 0.24;
    for (const auto& other : v.players) {
        if (other.seat == me.seat || other.team == me.team || !other.alive || other.embed_state != "air" ||
            other.ball_z < -0.60) continue;
        Vec2 rel = me.pos - other.ball_pos;
        double dist = length(rel);
        double bspd = length(other.ball_vel);
        if (dist < 5.8 && bspd > rules.hit_min_speed * 1.1) {
            Vec2 bdir = other.ball_vel / bspd;
            double approach = dot(bdir, normalize(rel));
            double tti = dist / bspd;
            if (approach > 0.65 && tti < 0.30) {
                imminent_hit = true;
                Vec2 perp = {-bdir.y, bdir.x};
                double sd_pos = safe_step_dist(v, me.pos, perp, 2.2);
                double sd_neg = safe_step_dist(v, me.pos, -perp, 2.2);
                if (sd_neg > sd_pos + 0.15 || (std::abs(sd_neg - sd_pos) <= 0.15 && dot(perp, inward) < 0.0)) {
                    perp = -perp;
                }
                dodge += perp * (5.0 / std::max(0.8, dist));
                if (me.embed_state == "air" && tti < best_threat_t && length(other.ball_pos - me.ball_pos) < 3.2) {
                    best_threat_t = tti;
                    parry_threat = &other;
                }
            }
        }
    }

    Vec2 rel_b = me.ball_pos - me.pos;
    double bdist = length(rel_b);

    // 4. Embedded ball decisions (ground / pillar / wall): ground-safe grapple gap-close / fast braced extraction
    if (me.embed_state != "air") {
        double d_self_target = length(target->pos - me.pos);
        double d_ball_target = length(target->pos - me.ball_pos);
        bool solid_anchor = (me.embed_state == "pillar" || me.embed_state == "wall");
        Vec2 to_anchor = normalize(me.ball_pos - me.pos, inward);
        Vec2 probe_end = me.ball_pos - to_anchor * std::min(1.1, bdist * 0.4);
        bool grapple_path_clear = !obstacle_blocks_shot(v, me.pos, probe_end, rules.player_radius * 0.45);
        bool grapple_ground_safe = (v.platforms.empty() && v.pits.empty()) ||
                                   (segment_on_ground(v, me.pos, probe_end, 0.20) &&
                                    ground_margin(v, probe_end, 1.5) > 0.65);
        bool speed_safe = !solid_anchor || (length(me.vel) < rules.wall_min_speed * 0.70);
        bool grapple_helpful = (bdist > (solid_anchor ? 4.0 : 3.8)) && (ball_r < safe_r - 1.0) &&
                               (d_ball_target + 2.2 < d_self_target) &&
                               (d_self_target > rules.chain_length + 1.0) &&
                               grapple_path_clear && grapple_ground_safe && speed_safe &&
                               !imminent_hit && me.extract_progress < 0.1;
        if (grapple_helpful && me.stamina > 22.0) {
            a.move_x = to_anchor.x;
            a.move_y = to_anchor.y;
            a.stance = std::max(0.0, std::min(0.20, rules.extract_stance_min - 0.35));
            a.reel_power = solid_anchor ? 0.75 : 1.0;
            return a;
        }
        if (shrink_urgent || my_margin < 0.85) {
            a.move_x = inward.x;
            a.move_y = inward.y;
        } else if (len2(dodge) > 1e-6) {
            Vec2 dmove = clamp_safe_move(v, me, dodge, 0.95) * 0.35;
            a.move_x = dmove.x;
            a.move_y = dmove.y;
        }
        a.stance = 1.0;
        a.reel_power = want_extract_reel(me, rules) ? 1.0 : 0.0;
        return a;
    }

    // 5. Movement when ball is airborne: position to knock target off bridge/void edge or into nearest wall/pillar!
    Vec2 pred = target->pos + target->vel * 0.22;
    Vec2 to_pred = pred - me.pos;
    double d_e = length(to_pred);
    MarginInfo pred_void = ground_margin_info(v, pred, 2.8);
    Vec2 attack_axis = pred_void.nearest_void_dir;
    double best_obs_score = std::min(3.6, pred_void.margin + 0.65);
    for (const auto& pil : v.pillars) {
        Vec2 to_pil = Vec2{pil.x, pil.y} - pred;
        double pd = length(to_pil);
        double clear = pd - pil.r;
        if (clear < best_obs_score && clear > 0.35) {
            best_obs_score = clear;
            attack_axis = normalize(to_pil, attack_axis);
        }
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(pred, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 to_w = q - pred;
        double wd = length(to_w);
        double clear = wd - w.r;
        // Prefer wide walls slightly as an anvil for reliable instant wall_ko
        if (clear - 0.35 < best_obs_score && clear > 0.35) {
            best_obs_score = clear - 0.35;
            attack_axis = normalize(to_w, attack_axis);
        }
    }
    Vec2 spot = push_spot_clear(v, rules, pred - attack_axis * std::min(rules.chain_length * 0.55, 3.6), safe_r);
    Vec2 nav_goal = shrink_urgent ? find_safest_retreat_point(v, me.pos) : spot;
    RouteResult rt = route_across_platforms(v, me.pos, nav_goal);
    Vec2 move = (rt.waypoint - me.pos) + dodge;

    ObstacleHit sight_obs;
    if (obstacle_blocks_shot(v, me.pos, rt.waypoint, rules.player_radius * 0.85, &sight_obs)) {
        Vec2 around = steer_around_obstacle(v, me.pos, rt.waypoint, sight_obs, rules.player_radius + 0.55, inward);
        if (sight_obs.is_wall) {
            move = around * 4.5 + dodge;
        } else {
            move += around * 3.5;
        }
    } else if (!rt.via_bridge && !shrink_urgent &&
               obstacle_blocks_shot(v, me.pos, pred, rules.player_radius * 0.80, &sight_obs)) {
        Vec2 around = steer_around_obstacle(v, me.pos, pred, sight_obs, rules.player_radius + 0.55, inward);
        if (sight_obs.is_wall) {
            move = around * 4.2 + dodge;
        } else {
            move += around * 3.2;
        }
    }
    if (!shrink_urgent && !rt.via_bridge && d_e < 2.8 && my_margin > 1.0) {
        Vec2 edir = normalize(to_pred);
        Vec2 strafe = {-edir.y, edir.x};
        double sd_pos = safe_step_dist(v, me.pos, strafe, 2.0);
        double sd_neg = safe_step_dist(v, me.pos, -strafe, 2.0);
        if (sd_neg > sd_pos + 0.15 || (std::abs(sd_neg - sd_pos) <= 0.15 && dot(strafe, inward) < 0.0)) {
            strafe = -strafe;
        }
        move += strafe * 2.2;
    }
    if (my_r > safe_r * 0.90 && !shrink_urgent) move += inward * 2.4;
    for (const auto& pil : v.pillars) {
        Vec2 from_p = me.pos - Vec2{pil.x, pil.y};
        double pd = length(from_p);
        if (pd < pil.r + 1.20) move += normalize(from_p) * 2.5;
    }
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(me.pos, {w.x1, w.y1}, {w.x2, w.y2});
        Vec2 from_w = me.pos - q;
        double wd = length(from_w);
        if (wd < w.r + 1.25) move += normalize(from_w, inward) * 2.8;
    }
    move = clamp_safe_move(v, me, move, 1.0);

    Vec2 b2e = pred - me.ball_pos;
    double b2ed = length(b2e);
    Vec2 b2edir = normalize(b2e, normalize(to_pred));
    double bspd = length(me.ball_vel);
    double b_toward = dot(me.ball_vel, b2edir);

    a.move_x = move.x;
    a.move_y = move.y;

    // Active parry if enemy cannonball is about to strike and our ball can intercept it safely!
    if (parry_threat != nullptr && me.stamina > 24.0) {
        Vec2 intercept = normalize((parry_threat->ball_pos + parry_threat->ball_vel * 0.08) - me.ball_pos);
        if (whip_recoil_safe(v, rules, me, intercept, 1.0, 0.26)) {
            a.stance = 1.0;
            a.whip_x = intercept.x;
            a.whip_y = intercept.y;
            a.whip_power = 1.0;
            return a;
        } else if (!me.slipping && my_margin > 0.35 && whip_recoil_safe(v, rules, me, intercept, 0.44, 0.14)) {
            a.stance = 1.0;
            a.whip_x = intercept.x;
            a.whip_y = intercept.y;
            a.whip_power = 0.44;
            return a;
        }
    }

    if (me.slipping) {
        a.stance = 1.0;
        return a;
    }

    // Keep ball fast enough to not ground-embed while closing in or coasting straight on target
    bool stall_imminent = (bdist >= rules.embed_min_dist - 0.25) && (bspd < rules.ground_embed_speed + 1.8);
    if (b_toward > 16.0 && b2ed < 2.5 && bdist < rules.chain_length - 0.5 && !stall_imminent) {
        a.stance = (my_r > safe_r * 0.88 || my_margin < 0.9) ? 0.85 : 0.20;
        return a;
    }

    // Reel snap before stall or when ball overshot/out-of-range (avoiding self-pull into void)
    bool ball_spent = (bdist > 3.6 && b_toward < 3.5) ||
                      (d_e > rules.chain_length + 1.5 && bdist > 2.0) ||
                      (stall_imminent && (d_e > rules.chain_length + 0.6 || me.stamina < 24.0));
    if (ball_spent && me.stamina > 12.0) {
        bool pull_ok = reel_pull_safe(v, rules, me, 1.0, 0.26);
        a.stance = 0.98;
        a.reel_power = pull_ok ? 1.0 : 0.48;
        return a;
    }

    // Cannonball launch / mid-air curve (curving around pillars & wall endcaps; recoil-safe near bridges & cliffs)
    if ((d_e <= rules.chain_length + 2.0 || stall_imminent) && me.stamina > 20.0) {
        Vec2 aim_dir = b2edir;
        ObstacleHit block_obs;
        bool wall_blocked = false;
        if (obstacle_blocks_shot(v, me.ball_pos, pred, rules.ball_radius * 0.55, &block_obs)) {
            Vec2 nudge = steer_around_obstacle(v, me.ball_pos, pred, block_obs, rules.ball_radius + 0.55, inward);
            if (!block_obs.is_wall) {
                aim_dir = normalize(b2edir * 0.72 + nudge * 0.48, b2edir);
            } else {
                Vec2 cand = normalize(b2edir * 0.30 + nudge * 0.85, nudge);
                double probe = std::min(b2ed, 2.8);
                if (dot(nudge, b2edir) > 0.35 &&
                    !obstacle_blocks_shot(v, me.ball_pos, me.ball_pos + cand * probe, rules.ball_radius * 0.45)) {
                    aim_dir = cand;
                } else if (dot(nudge, b2edir) > 0.25 &&
                           !obstacle_blocks_shot(v, me.ball_pos, me.ball_pos + nudge * probe, rules.ball_radius * 0.45)) {
                    aim_dir = nudge;
                } else {
                    wall_blocked = true;
                }
            }
        }
        if (wall_blocked) {
            if ((bdist > 2.0 || stall_imminent) && me.stamina > 12.0) {
                bool wall_between = obstacle_blocks_shot(v, me.ball_pos, me.pos, rules.ball_radius * 0.35);
                double want_p = wall_between ? 0.45 : 1.0;
                bool pull_ok = reel_pull_safe(v, rules, me, want_p, 0.25);
                a.stance = pull_ok ? 0.92 : 0.98;
                a.reel_power = pull_ok ? want_p : 0.46;
                return a;
            }
            a.stance = (my_r > safe_r * 0.88 || my_margin < 0.9) ? 0.85 : 0.15;
            return a;
        }
        Vec2 desired_v = aim_dir * 26.0;
        Vec2 steer = normalize(desired_v - me.ball_vel, aim_dir);
        double align = (bspd > 1.0) ? dot(me.ball_vel / bspd, aim_dir) : 0.0;
        Vec2 fire_dir = (align > 0.72 && bspd > 11.0) ? steer : aim_dir;
        double want_pow = (d_e <= rules.chain_length + 2.0) ? 1.0 : 0.55;
        if (whip_recoil_safe(v, rules, me, fire_dir, want_pow, 0.28)) {
            a.stance = 0.98;
            a.whip_x = fire_dir.x;
            a.whip_y = fire_dir.y;
            a.whip_power = want_pow;
            return a;
        }
        if (my_margin > 0.35 && whip_recoil_safe(v, rules, me, fire_dir, 0.44, 0.14)) {
            a.stance = 0.98;
            a.whip_x = fire_dir.x;
            a.whip_y = fire_dir.y;
            a.whip_power = 0.44;
            return a;
        }
        if (stall_imminent && me.stamina > 12.0) {
            a.stance = 0.98;
            a.reel_power = reel_pull_safe(v, rules, me, 0.46, 0.20) ? 0.46 : 0.0;
            return a;
        }
        a.stance = 0.95;
        return a;
    }

    if (me.ball_z < 0.24 && me.ball_vz < 0.5 && me.stamina > 20.0 && my_margin > 0.70) {
        Vec2 tang = normalize({-rel_b.y, rel_b.x}, b2edir);
        if (whip_recoil_safe(v, rules, me, tang, 0.50, 0.22)) {
            a.stance = 0.92;
            a.whip_x = tang.x;
            a.whip_y = tang.y;
            a.whip_power = 0.50;
            return a;
        }
    }

    a.stance = (my_r > safe_r * 0.88 || my_margin < 0.9) ? 0.85 : 0.15;
    return a;
}

int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string style = "starter";
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--style") {
            style = argv[i + 1];
        }
    }

    Rules rules;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");

        if (t == "init") {
            if (const auto* rv = msg.find("rules")) {
                if (rv->is_object() && !rv->obj_val.empty()) {
                    rules = Rules::from_json(*rv);
                }
            }
            chain_json::Value::Object ready;
            ready["t"] = chain_json::Value::make_string("ready");
            ready["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(ready))) << '\n'
                      << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            const auto* obs = msg.find("obs");
            Action act;
            if (obs && obs->is_object()) {
                BotView view = parse_obs(*obs);
                if (view.seat >= 0 && view.seat < static_cast<int>(view.players.size()) &&
                    view.players[view.seat].alive) {
                    if (style == "whipmaster") act = act_whipmaster(view, rules);
                    else if (style == "anchor") act = act_anchor(view, rules);
                    else if (style == "brawler") act = act_brawler(view, rules);
                    else act = act_starter(view, rules);
                }
            }
            chain_json::Value::Object resp;
            resp["t"] = chain_json::Value::make_string("act");
            resp["proto"] = chain_json::Value::make_string("aae-step-1");
            resp["turn"] = chain_json::Value::make_int(turn);
            resp["act"] = act.to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(resp))) << '\n'
                      << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
