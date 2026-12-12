#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "json.hpp"

namespace chain {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;

    Vec2 operator+(const Vec2& o) const { return {x + o.x, y + o.y}; }
    Vec2 operator-(const Vec2& o) const { return {x - o.x, y - o.y}; }
    Vec2 operator-() const { return {-x, -y}; }
    Vec2 operator*(double s) const { return {x * s, y * s}; }
    Vec2 operator/(double s) const { return {x / s, y / s}; }
    Vec2& operator+=(const Vec2& o) {
        x += o.x;
        y += o.y;
        return *this;
    }
    Vec2& operator-=(const Vec2& o) {
        x -= o.x;
        y -= o.y;
        return *this;
    }
};

inline double dot(const Vec2& a, const Vec2& b) { return a.x * b.x + a.y * b.y; }
inline double cross2(const Vec2& a, const Vec2& b) { return a.x * b.y - a.y * b.x; }
inline double len2(const Vec2& a) { return a.x * a.x + a.y * a.y; }
inline double length(const Vec2& a) { return std::sqrt(len2(a)); }

inline Vec2 normalize(const Vec2& a, const Vec2& fallback = {1.0, 0.0}) {
    double l = length(a);
    if (l < 1e-9) return fallback;
    return {a.x / l, a.y / l};
}

inline double clamp_val(double v, double lo, double hi) {
    if (!std::isfinite(v)) return lo;
    return std::max(lo, std::min(hi, v));
}

inline double quantize(double v) {
    if (!std::isfinite(v)) return 0.0;
    double q = std::round(v * 10000.0) / 10000.0;
    return (std::abs(q) < 1e-9) ? 0.0 : q;
}

inline double lerp(double a, double b, double t) { return a + (b - a) * t; }

struct Pillar {
    double x = 0.0;
    double y = 0.0;
    double r = 1.0;
};

struct Wall {
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    double r = 0.8;
};

struct Platform {
    std::string kind = "circle";  // "circle" or "rect"
    std::string role = "island";  // "island" or "bridge"
    double x = 0.0;
    double y = 0.0;
    double r = 0.0;
    double hx = 0.0;
    double hy = 0.0;
    double ux = 1.0;
    double uy = 0.0;
};

inline bool point_on_platform(const Vec2& p, const Platform& pf) {
    if (pf.kind == "rect") {
        Vec2 d = p - Vec2{pf.x, pf.y};
        double lx = d.x * pf.ux + d.y * pf.uy;
        double ly = -d.x * pf.uy + d.y * pf.ux;
        return (std::abs(lx) <= pf.hx + 1e-9) && (std::abs(ly) <= pf.hy + 1e-9);
    }
    return length(p - Vec2{pf.x, pf.y}) <= pf.r + 1e-9;
}

inline Vec2 closest_on_segment(const Vec2& p, const Vec2& a, const Vec2& b) {
    Vec2 ab = b - a;
    double l2 = len2(ab);
    if (l2 < 1e-12) return a;
    double t = clamp_val(dot(p - a, ab) / l2, 0.0, 1.0);
    return a + ab * t;
}

inline double segment_segment_dist(const Vec2& p, const Vec2& q, const Vec2& u, const Vec2& v) {
    Vec2 d1 = q - p;
    Vec2 d2 = v - u;
    double denom = cross2(d1, d2);
    if (std::abs(denom) > 1e-12) {
        Vec2 up = u - p;
        double t = cross2(up, d2) / denom;
        double s = cross2(up, d1) / denom;
        if (t >= 0.0 && t <= 1.0 && s >= 0.0 && s <= 1.0) {
            return 0.0;
        }
    }
    double best = len2(p - closest_on_segment(p, u, v));
    best = std::min(best, len2(q - closest_on_segment(q, u, v)));
    best = std::min(best, len2(u - closest_on_segment(u, p, q)));
    best = std::min(best, len2(v - closest_on_segment(v, p, q)));
    return std::sqrt(std::max(0.0, best));
}

inline double platform_signed_dist(const Platform& pf, const Vec2& p) {
    if (pf.kind == "rect") {
        Vec2 d = p - Vec2{pf.x, pf.y};
        double lx = d.x * pf.ux + d.y * pf.uy;
        double ly = -d.x * pf.uy + d.y * pf.ux;
        double dx = std::abs(lx) - pf.hx;
        double dy = std::abs(ly) - pf.hy;
        if (dx > 0.0 && dy > 0.0) {
            return -std::sqrt(dx * dx + dy * dy);
        }
        return -std::max(dx, dy);
    }
    return pf.r - length(p - Vec2{pf.x, pf.y});
}

inline double platform_margin(const Vec2& p, const Platform& pf) {
    return platform_signed_dist(pf, p);
}

struct ChainPath {
    std::vector<Vec2> points;  // [A, W_1, ..., W_m, B], always size >= 2
    double total_length = 0.0;
};

static constexpr double kChainWrapClearance = 0.06;
static constexpr double kChainWrapSurfacePad = 0.075;

inline Vec2 circle_tangent_normal(const Vec2& pt, const Vec2& c, double R, double side) {
    Vec2 pc = pt - c;
    double d = length(pc);
    if (d <= R + 1e-6) return normalize(pc, {1.0, 0.0});
    Vec2 e = pc / d;
    Vec2 left_of_p_to_c = {e.y, -e.x};
    double cos_a = clamp_val(R / d, 0.0, 1.0);
    double sin_a = std::sqrt(std::max(0.0, 1.0 - cos_a * cos_a));
    return normalize(e * cos_a + left_of_p_to_c * (side * sin_a), e);
}

inline void append_arc_waypoints(const Vec2& c, double R, const Vec2& u_p, const Vec2& u_q, double s,
                                 const Vec2& fallback_mid, bool allow_reflex, std::vector<Vec2>& out) {
    double dp = clamp_val(dot(u_p, u_q), -1.0, 1.0);
    double cr = cross2(u_p, u_q);
    bool reflex = (cr * (-s) < -1e-6);
    if (!allow_reflex && reflex) {
        out.push_back(c + u_q * R);
        return;
    }
    if (!reflex && dp > 0.9998) {
        out.push_back(c + normalize(u_p + u_q, u_p) * R);
        return;
    }
    Vec2 sum = u_p + u_q;
    Vec2 u_mid = (len2(sum) < 1e-10) ? normalize(fallback_mid, {1.0, 0.0})
                                     : normalize(sum) * (reflex ? -1.0 : 1.0);
    double c_half = dot(u_p, u_mid);
    if (!reflex && c_half >= 0.7071) {
        out.push_back(c + u_mid * (R / c_half));
        return;
    }
    if (!reflex) {
        Vec2 u1 = normalize(u_p + u_mid, u_p);
        double c1 = std::max(0.7071, dot(u_p, u1));
        Vec2 u2 = normalize(u_q + u_mid, u_q);
        double c2 = std::max(0.7071, dot(u_q, u2));
        out.push_back(c + u1 * (R / c1));
        out.push_back(c + u2 * (R / c2));
        return;
    }
    auto emit_sub = [&](const Vec2& ua, const Vec2& ub) {
        Vec2 um = normalize(ua + ub, ua);
        double ch = dot(ua, um);
        if (ch >= 0.7071) {
            out.push_back(c + um * (R / ch));
        } else {
            Vec2 ua1 = normalize(ua + um, ua);
            double ca1 = std::max(0.7071, dot(ua, ua1));
            Vec2 ub1 = normalize(ub + um, ub);
            double cb1 = std::max(0.7071, dot(ub, ub1));
            out.push_back(c + ua1 * (R / ca1));
            out.push_back(c + ub1 * (R / cb1));
        }
    };
    emit_sub(u_p, u_mid);
    emit_sub(u_mid, u_q);
}

inline void build_obstacle_wrap_side(const Vec2& P, const Vec2& Q, const Vec2& U, const Vec2& V,
                                     bool is_seg, double R, double s, std::vector<Vec2>& out) {
    out.clear();
    Vec2 dir_pq = normalize(Q - P, {1.0, 0.0});
    Vec2 side_nrm = (s > 0.0) ? Vec2{-dir_pq.y, dir_pq.x} : Vec2{dir_pq.y, -dir_pq.x};
    if (!is_seg) {
        Vec2 u_p = circle_tangent_normal(P, U, R, s);
        Vec2 u_q = circle_tangent_normal(Q, U, R, -s);
        append_arc_waypoints(U, R, u_p, u_q, s, side_nrm, true, out);
        return;
    }
    Vec2 up_u = circle_tangent_normal(P, U, R, s);
    Vec2 up_v = circle_tangent_normal(P, V, R, s);
    Vec2 tp_u = U + up_u * R;
    Vec2 tp_v = V + up_v * R;
    bool p_picks_v = (cross2(tp_u - P, tp_v - P) * s > 0.0);
    Vec2 c_p = p_picks_v ? V : U;
    Vec2 u_p = p_picks_v ? up_v : up_u;

    Vec2 uq_u = circle_tangent_normal(Q, U, R, -s);
    Vec2 uq_v = circle_tangent_normal(Q, V, R, -s);
    Vec2 tq_u = U + uq_u * R;
    Vec2 tq_v = V + uq_v * R;
    bool q_picks_v = (cross2(tq_u - Q, tq_v - Q) * (-s) > 0.0);
    Vec2 c_q = q_picks_v ? V : U;
    Vec2 u_q = q_picks_v ? uq_v : uq_u;

    if (p_picks_v == q_picks_v) {
        Vec2 other = p_picks_v ? U : V;
        Vec2 out_dir = normalize(c_p - other, side_nrm);
        append_arc_waypoints(c_p, R, u_p, u_q, s, out_dir, true, out);
    } else {
        Vec2 edge_dir = normalize(c_q - c_p, {1.0, 0.0});
        Vec2 flat_nrm = Vec2{-edge_dir.y, edge_dir.x} * s;
        append_arc_waypoints(c_p, R, u_p, flat_nrm, s, flat_nrm, false, out);
        append_arc_waypoints(c_q, R, flat_nrm, u_q, s, flat_nrm, false, out);
    }
}

inline ChainPath solve_chain_path_obstacles(const Vec2& A, const Vec2& B,
                                            const std::vector<Pillar>& pillars,
                                            const std::vector<Wall>& walls,
                                            const std::vector<Vec2>& prev_wrap) {
    ChainPath res;
    res.points = {A, B};
    if ((pillars.empty() && walls.empty()) || length(B - A) < 1e-6) {
        res.total_length = length(B - A);
        return res;
    }

    auto endpoint_inside = [](const Vec2& pt, const Vec2& U, const Vec2& V, bool is_seg, double r_eff) -> bool {
        Vec2 q = is_seg ? closest_on_segment(pt, U, V) : U;
        return length(pt - q) <= r_eff + 1e-4;
    };

    auto segment_penetration = [&](const Vec2& P, const Vec2& Q, int skip_kind, int skip_idx,
                                   int& hit_kind, int& hit_idx) -> double {
        double best_pen = 0.0;
        hit_kind = 0;
        hit_idx = -1;
        for (int pi = 0; pi < static_cast<int>(pillars.size()); ++pi) {
            if (skip_kind == 1 && skip_idx == pi) continue;
            const auto& pil = pillars[pi];
            Vec2 c{pil.x, pil.y};
            double r_eff = pil.r + kChainWrapClearance;
            if (endpoint_inside(P, c, c, false, r_eff) || endpoint_inside(Q, c, c, false, r_eff)) continue;
            Vec2 q = closest_on_segment(c, P, Q);
            double pen = r_eff - length(c - q);
            if (pen > 1e-4 && pen > best_pen) {
                best_pen = pen;
                hit_kind = 1;
                hit_idx = pi;
            }
        }
        for (int wi = 0; wi < static_cast<int>(walls.size()); ++wi) {
            if (skip_kind == 2 && skip_idx == wi) continue;
            const auto& w = walls[wi];
            Vec2 u{w.x1, w.y1};
            Vec2 v{w.x2, w.y2};
            bool is_seg = len2(v - u) > 1e-12;
            double r_eff = w.r + kChainWrapClearance;
            if (endpoint_inside(P, u, v, is_seg, r_eff) || endpoint_inside(Q, u, v, is_seg, r_eff)) continue;
            double d = is_seg ? segment_segment_dist(P, Q, u, v)
                              : length(u - closest_on_segment(u, P, Q));
            double pen = r_eff - d;
            if (pen > 1e-4 && pen > best_pen) {
                best_pen = pen;
                hit_kind = 2;
                hit_idx = wi;
            }
        }
        return best_pen;
    };

    bool has_prev = !prev_wrap.empty();
    Vec2 prev_mid{0.0, 0.0};
    if (has_prev) {
        for (const auto& wp : prev_wrap) prev_mid += wp;
        prev_mid = prev_mid / static_cast<double>(prev_wrap.size());
    }

    std::vector<Vec2> cand_pos;
    std::vector<Vec2> cand_neg;
    for (int iter = 0; iter < 3; ++iter) {
        int best_seg = -1;
        int best_kind = 0;
        int best_idx = -1;
        double best_pen = 0.0;
        for (int si = 0; si + 1 < static_cast<int>(res.points.size()); ++si) {
            int hk = 0, hi = -1;
            double pen = segment_penetration(res.points[si], res.points[si + 1], 0, -1, hk, hi);
            if (pen > best_pen) {
                best_pen = pen;
                best_seg = si;
                best_kind = hk;
                best_idx = hi;
            }
        }
        if (best_seg < 0) break;

        Vec2 P = res.points[best_seg];
        Vec2 Q = res.points[best_seg + 1];
        Vec2 U, V;
        bool is_seg = false;
        double R_wrap = 0.0;
        if (best_kind == 1) {
            const auto& pil = pillars[best_idx];
            U = V = {pil.x, pil.y};
            is_seg = false;
            R_wrap = pil.r + kChainWrapSurfacePad;
        } else {
            const auto& w = walls[best_idx];
            U = {w.x1, w.y1};
            V = {w.x2, w.y2};
            is_seg = len2(V - U) > 1e-12;
            R_wrap = w.r + kChainWrapSurfacePad;
        }

        build_obstacle_wrap_side(P, Q, U, V, is_seg, R_wrap, 1.0, cand_pos);
        build_obstacle_wrap_side(P, Q, U, V, is_seg, R_wrap, -1.0, cand_neg);

        auto eval_cand = [&](const std::vector<Vec2>& cand, Vec2& out_mid) -> double {
            if (cand.empty()) return 1e9;
            double L = 0.0;
            double pen_cost = 0.0;
            Vec2 prev = P;
            Vec2 sum{0.0, 0.0};
            for (const auto& wp : cand) {
                L += length(wp - prev);
                int hk = 0, hi = -1;
                if (segment_penetration(prev, wp, best_kind, best_idx, hk, hi) > 1e-4) {
                    pen_cost += 1.25;
                }
                prev = wp;
                sum += wp;
            }
            L += length(Q - prev);
            int hk = 0, hi = -1;
            if (segment_penetration(prev, Q, best_kind, best_idx, hk, hi) > 1e-4) {
                pen_cost += 1.25;
            }
            out_mid = sum / static_cast<double>(cand.size());
            return L + pen_cost;
        };

        Vec2 mid_pos{0.0, 0.0}, mid_neg{0.0, 0.0};
        double score_pos = eval_cand(cand_pos, mid_pos);
        double score_neg = eval_cand(cand_neg, mid_neg);
        if (has_prev) {
            double d_pos = length(mid_pos - prev_mid);
            double d_neg = length(mid_neg - prev_mid);
            if (d_pos < d_neg - 0.1) {
                score_pos -= 0.65;
            } else if (d_neg < d_pos - 0.1) {
                score_neg -= 0.65;
            }
        }
        const auto& chosen = (score_pos <= score_neg) ? cand_pos : cand_neg;
        if (chosen.empty()) break;
        res.points.insert(res.points.begin() + best_seg + 1, chosen.begin(), chosen.end());
    }

    // String-pulling pass: prune any redundant intermediate vertex whose bypass segment is clear.
    bool pruned = true;
    while (pruned && res.points.size() > 2) {
        pruned = false;
        for (size_t k = 1; k + 1 < res.points.size(); ++k) {
            if (length(res.points[k] - res.points[k - 1]) < 1e-4 ||
                length(res.points[k + 1] - res.points[k]) < 1e-4) {
                res.points.erase(res.points.begin() + static_cast<std::ptrdiff_t>(k));
                pruned = true;
                break;
            }
            int hk = 0, hi = -1;
            if (segment_penetration(res.points[k - 1], res.points[k + 1], 0, -1, hk, hi) <= 1e-4) {
                res.points.erase(res.points.begin() + static_cast<std::ptrdiff_t>(k));
                pruned = true;
                break;
            }
        }
    }

    double total = 0.0;
    for (size_t k = 0; k + 1 < res.points.size(); ++k) {
        total += length(res.points[k + 1] - res.points[k]);
    }
    res.total_length = total;
    return res;
}

struct Rules {
    std::string version = "chain-0.3";
    int team_count = 4;
    int min_teams = 2;
    int max_teams = 4;
    int team_size = 1;
    bool has_captain = false;
    bool has_roles = false;
    int tick_hz = 20;
    int physics_substeps = 4;
    int max_ticks = 900;
    int first_cpu_ms = 1000;
    int step_cpu_ms = 40;

    double initial_radius = 11.5;
    int shrink_start_tick = 120;
    double min_radius = 2.4;
    double shrink_rate_per_sec = 0.50;
    // Final circle: from this tick the safe radius keeps shrinking past min_radius down to 0,
    // so every match ends with one survivor instead of a 45-second stand-off.
    int sudden_death_tick = 700;
    double sudden_death_rate_per_sec = 1.2;
    int pillar_count = 4;
    double pillar_ring_radius = 5.2;
    double pillar_radius = 1.1;
    double spawn_jitter_radius = 0.65;
    double spawn_radius = 0.0;
    bool has_custom_pillars = false;
    std::vector<Pillar> map_pillars;
    std::vector<Wall> map_walls;
    std::vector<Platform> map_platforms;
    std::vector<Platform> map_pits;
    std::vector<Vec2> map_spawns;
    std::vector<Vec2> map_spawns_3;

    double player_radius = 0.82;
    double player_mass = 1.0;
    double max_hp = 100.0;
    double max_stamina = 100.0;
    double stamina_regen_per_sec = 34.0;
    double move_accel_light = 30.0;
    double move_accel_braced = 24.0;
    double ground_drag_light = 4.2;
    double ground_drag_braced = 10.5;
    double grip_light = 15.0;
    double grip_braced = 100.0;
    double stance_change_rate_per_sec = 4.0;
    double slip_drag = 0.65;
    int slip_recovery_ticks = 6;

    std::string chain_mode = "ball";
    double chain_length = 6.5;
    double ball_radius = 0.80;
    double ball_mass = 0.95;
    double chain_mass = 0.45;
    double gravity = 16.0;
    double whip_lift_accel = 36.0;
    double ball_ground_drag = 6.5;
    double ball_hand_z = 0.85;
    double ball_max_z = 1.35;     // flying balls never rise above this, so any two can clash
    double clash_max_dz = 1.35;
    double whip_max_impulse = 72.0;
    double whip_stamina_cost_per_sec = 60.0;
    double reel_max_impulse = 85.0;
    double reel_stamina_cost_per_sec = 22.0;
    double ball_air_drag = 0.25;
    double tension_damping = 0.04;
    double ground_embed_speed = 5.0;
    double pillar_embed_speed = 13.0;
    double embed_min_dist = 2.6;
    double extract_stance_min = 0.55;
    double extract_duration_sec = 0.40;
    double extract_move_scale = 0.25;
    double extract_pop_speed = 14.0;

    double hit_min_speed = 6.0;
    double hit_damage_scale = 2.60;
    double hit_knockback_scale = 1.42;
    double hit_grip_absorb_sec = 0.045;
    double hit_min_knockback_factor = 0.55;
    double hit_slip_break_sec = 0.11;
    int hit_slip_ticks = 8;
    int hit_cooldown_ticks = 6;
    double ball_clash_restitution = 0.92;
    double wall_min_speed = 7.5;
    double wall_damage_scale = 4.8;
    double wall_restitution = 0.85;
    bool wall_smash_instant_kill = true;
    int wall_smash_window_ticks = 5;
    double wall_crush_margin = 0.25;
    double wall_crush_ball_speed = 4.0;
    bool friendly_fire = false;
    int kill_credit_ticks = 80;
    int touch_credit_ticks = 40;

    double kill_weight_c = 0.5;

    static Rules from_json(const chain_json::Value& root) {
        Rules r;
        r.version = root.get_string("version", r.version);
        if (const auto* m = root.find("match")) {
            r.team_count = static_cast<int>(m->get_int("team_count", r.team_count));
            r.min_teams = static_cast<int>(m->get_int("min_teams", r.min_teams));
            r.max_teams = static_cast<int>(m->get_int("max_teams", r.max_teams));
            r.team_size = static_cast<int>(m->get_int("team_size", r.team_size));
            r.has_captain = m->get_bool("has_captain", r.has_captain);
            r.has_roles = m->get_bool("has_roles", r.has_roles);
            r.tick_hz = static_cast<int>(m->get_int("tick_hz", r.tick_hz));
            r.physics_substeps = static_cast<int>(m->get_int("physics_substeps", r.physics_substeps));
            r.max_ticks = static_cast<int>(m->get_int("max_ticks", r.max_ticks));
            r.first_cpu_ms = static_cast<int>(m->get_int("first_cpu_ms", r.first_cpu_ms));
            r.step_cpu_ms = static_cast<int>(m->get_int("step_cpu_ms", r.step_cpu_ms));
        }
        if (const auto* a = root.find("arena")) {
            r.initial_radius = a->get_number("initial_radius", r.initial_radius);
            r.shrink_start_tick = static_cast<int>(a->get_int("shrink_start_tick", r.shrink_start_tick));
            r.min_radius = a->get_number("min_radius", r.min_radius);
            r.shrink_rate_per_sec = a->get_number("shrink_rate_per_sec", r.shrink_rate_per_sec);
            r.sudden_death_tick = static_cast<int>(a->get_int("sudden_death_tick", r.sudden_death_tick));
            r.sudden_death_rate_per_sec = a->get_number("sudden_death_rate_per_sec", r.sudden_death_rate_per_sec);
            r.pillar_count = static_cast<int>(a->get_int("pillar_count", r.pillar_count));
            r.pillar_ring_radius = a->get_number("pillar_ring_radius", r.pillar_ring_radius);
            r.pillar_radius = a->get_number("pillar_radius", r.pillar_radius);
            r.spawn_jitter_radius = a->get_number("spawn_jitter_radius", r.spawn_jitter_radius);
            r.spawn_radius = a->get_number("spawn_radius", r.spawn_radius);
            if (const auto* pls = a->find("pillars")) {
                if (pls->is_array()) {
                    r.has_custom_pillars = true;
                    r.map_pillars.clear();
                    for (const auto& pv : pls->arr_val) {
                        if (pv.is_object()) {
                            r.map_pillars.push_back({pv.get_number("x"), pv.get_number("y"), pv.get_number("r", r.pillar_radius)});
                        }
                    }
                }
            }
            if (const auto* wls = a->find("walls")) {
                if (wls->is_array()) {
                    r.map_walls.clear();
                    for (const auto& wv : wls->arr_val) {
                        if (wv.is_object()) {
                            r.map_walls.push_back({
                                wv.get_number("x1"),
                                wv.get_number("y1"),
                                wv.get_number("x2"),
                                wv.get_number("y2"),
                                std::max(0.15, wv.get_number("r", 0.8)),
                            });
                        }
                    }
                }
            }
            if (const auto* pfs = a->find("platforms")) {
                if (pfs->is_array()) {
                    r.map_platforms.clear();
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
                            r.map_platforms.push_back(std::move(pf));
                        }
                    }
                }
            }
            if (const auto* pts = a->find("pits")) {
                if (pts->is_array()) {
                    r.map_pits.clear();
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
                            r.map_pits.push_back(std::move(pit));
                        }
                    }
                }
            }
            if (const auto* sps = a->find("spawns")) {
                if (sps->is_array()) {
                    r.map_spawns.clear();
                    for (const auto& sv : sps->arr_val) {
                        if (sv.is_object()) {
                            r.map_spawns.push_back({sv.get_number("x"), sv.get_number("y")});
                        }
                    }
                }
            }
            if (const auto* sps3 = a->find("spawns_3")) {
                if (sps3->is_array()) {
                    r.map_spawns_3.clear();
                    for (const auto& sv : sps3->arr_val) {
                        if (sv.is_object()) {
                            r.map_spawns_3.push_back({sv.get_number("x"), sv.get_number("y")});
                        }
                    }
                }
            }
        }
        if (const auto* p = root.find("player")) {
            r.player_radius = p->get_number("radius", r.player_radius);
            r.player_mass = p->get_number("mass", r.player_mass);
            r.max_hp = p->get_number("max_hp", r.max_hp);
            r.max_stamina = p->get_number("max_stamina", r.max_stamina);
            r.stamina_regen_per_sec = p->get_number("stamina_regen_per_sec", r.stamina_regen_per_sec);
            r.move_accel_light = p->get_number("move_accel_light", r.move_accel_light);
            r.move_accel_braced = p->get_number("move_accel_braced", r.move_accel_braced);
            r.ground_drag_light = p->get_number("ground_drag_light", r.ground_drag_light);
            r.ground_drag_braced = p->get_number("ground_drag_braced", r.ground_drag_braced);
            r.grip_light = p->get_number("grip_light", r.grip_light);
            r.grip_braced = p->get_number("grip_braced", r.grip_braced);
            r.stance_change_rate_per_sec = p->get_number("stance_change_rate_per_sec", r.stance_change_rate_per_sec);
            r.slip_drag = p->get_number("slip_drag", r.slip_drag);
            r.slip_recovery_ticks = static_cast<int>(p->get_int("slip_recovery_ticks", r.slip_recovery_ticks));
        }
        if (const auto* c = root.find("chain")) {
            r.chain_mode = c->get_string("mode", r.chain_mode);
            r.chain_length = c->get_number("length", r.chain_length);
            r.ball_radius = c->get_number("ball_radius", r.ball_radius);
            r.ball_mass = c->get_number("ball_mass", r.ball_mass);
            r.chain_mass = c->get_number("chain_mass", r.chain_mass);
            r.gravity = c->get_number("gravity", r.gravity);
            r.whip_lift_accel = c->get_number("whip_lift_accel", r.whip_lift_accel);
            r.ball_ground_drag = c->get_number("ball_ground_drag", r.ball_ground_drag);
            r.ball_hand_z = c->get_number("ball_hand_z", r.ball_hand_z);
            r.ball_max_z = c->get_number("ball_max_z", r.ball_max_z);
            r.clash_max_dz = c->get_number("clash_max_dz", r.clash_max_dz);
            r.whip_max_impulse = c->get_number("whip_max_impulse", r.whip_max_impulse);
            r.whip_stamina_cost_per_sec = c->get_number("whip_stamina_cost_per_sec", r.whip_stamina_cost_per_sec);
            r.reel_max_impulse = c->get_number("reel_max_impulse", r.reel_max_impulse);
            r.reel_stamina_cost_per_sec = c->get_number("reel_stamina_cost_per_sec", r.reel_stamina_cost_per_sec);
            r.ball_air_drag = c->get_number("ball_air_drag", r.ball_air_drag);
            r.tension_damping = c->get_number("tension_damping", r.tension_damping);
            r.ground_embed_speed = c->get_number("ground_embed_speed", r.ground_embed_speed);
            r.pillar_embed_speed = c->get_number("pillar_embed_speed", r.pillar_embed_speed);
            r.embed_min_dist = c->get_number("embed_min_dist", r.embed_min_dist);
            r.extract_stance_min = c->get_number("extract_stance_min", r.extract_stance_min);
            r.extract_duration_sec = c->get_number("extract_duration_sec", r.extract_duration_sec);
            r.extract_move_scale = c->get_number("extract_move_scale", r.extract_move_scale);
            r.extract_pop_speed = c->get_number("extract_pop_speed", r.extract_pop_speed);
        }
        if (const auto* cb = root.find("combat")) {
            r.hit_min_speed = cb->get_number("hit_min_speed", r.hit_min_speed);
            r.hit_damage_scale = cb->get_number("hit_damage_scale", r.hit_damage_scale);
            r.hit_knockback_scale = cb->get_number("hit_knockback_scale", r.hit_knockback_scale);
            r.hit_grip_absorb_sec = cb->get_number("hit_grip_absorb_sec", r.hit_grip_absorb_sec);
            r.hit_min_knockback_factor = cb->get_number("hit_min_knockback_factor", r.hit_min_knockback_factor);
            r.hit_slip_break_sec = cb->get_number("hit_slip_break_sec", r.hit_slip_break_sec);
            r.hit_slip_ticks = static_cast<int>(cb->get_int("hit_slip_ticks", r.hit_slip_ticks));
            r.hit_cooldown_ticks = static_cast<int>(cb->get_int("hit_cooldown_ticks", r.hit_cooldown_ticks));
            r.ball_clash_restitution = cb->get_number("ball_clash_restitution", r.ball_clash_restitution);
            r.wall_min_speed = cb->get_number("wall_min_speed", r.wall_min_speed);
            r.wall_damage_scale = cb->get_number("wall_damage_scale", r.wall_damage_scale);
            r.wall_restitution = cb->get_number("wall_restitution", r.wall_restitution);
            r.wall_smash_instant_kill = cb->get_bool("wall_smash_instant_kill", r.wall_smash_instant_kill);
            r.wall_smash_window_ticks = static_cast<int>(cb->get_int("wall_smash_window_ticks", r.wall_smash_window_ticks));
            r.wall_crush_margin = cb->get_number("wall_crush_margin", r.wall_crush_margin);
            r.wall_crush_ball_speed = cb->get_number("wall_crush_ball_speed", r.wall_crush_ball_speed);
            r.friendly_fire = cb->get_bool("friendly_fire", r.friendly_fire);
            r.kill_credit_ticks = static_cast<int>(cb->get_int("kill_credit_ticks", r.kill_credit_ticks));
            r.touch_credit_ticks = static_cast<int>(cb->get_int("touch_credit_ticks", r.touch_credit_ticks));
        }
        if (const auto* sc = root.find("scoring")) {
            r.kill_weight_c = sc->get_number("kill_weight_c", r.kill_weight_c);
        }
        return r;
    }

    static Rules from_file(const std::string& path) {
        std::ifstream ifs(path);
        if (!ifs) throw std::runtime_error("Cannot open rules file: " + path);
        std::ostringstream oss;
        oss << ifs.rdbuf();
        return from_json(chain_json::parse(oss.str()));
    }
};

struct Action {
    double move_x = 0.0;
    double move_y = 0.0;
    double stance = 0.0;
    double whip_x = 0.0;
    double whip_y = 0.0;
    double whip_power = 0.0;
    double reel_power = 0.0;

    // Clamp every field to its legal range (non-finite values become the lower bound / 0).
    // Engine::step applies this too, so a forward simulation with raw values matches the referee.
    static Action sanitized(const Action& in) {
        Action a;
        a.move_x = clamp_val(in.move_x, -1.0, 1.0);
        a.move_y = clamp_val(in.move_y, -1.0, 1.0);
        double mlen = std::sqrt(a.move_x * a.move_x + a.move_y * a.move_y);
        if (mlen > 1.0) {
            a.move_x /= mlen;
            a.move_y /= mlen;
        }
        a.stance = clamp_val(in.stance, 0.0, 1.0);
        a.whip_x = clamp_val(in.whip_x, -1.0, 1.0);
        a.whip_y = clamp_val(in.whip_y, -1.0, 1.0);
        double wlen = std::sqrt(a.whip_x * a.whip_x + a.whip_y * a.whip_y);
        if (wlen > 1.0) {
            a.whip_x /= wlen;
            a.whip_y /= wlen;
        }
        a.whip_power = clamp_val(in.whip_power, 0.0, 1.0);
        a.reel_power = clamp_val(in.reel_power, 0.0, 1.0);
        return a;
    }

    static Action from_json(const chain_json::Value& v) {
        Action a;
        if (!v.is_object()) return a;
        a.move_x = v.get_number("move_x", 0.0);
        a.move_y = v.get_number("move_y", 0.0);
        a.stance = v.get_number("stance", 0.0);
        a.whip_x = v.get_number("whip_x", 0.0);
        a.whip_y = v.get_number("whip_y", 0.0);
        a.whip_power = v.get_number("whip_power", 0.0);
        a.reel_power = v.get_number("reel_power", 0.0);
        return sanitized(a);
    }

    chain_json::Value to_json() const {
        chain_json::Value::Object o;
        o["move_x"] = chain_json::Value::make_number(quantize(move_x));
        o["move_y"] = chain_json::Value::make_number(quantize(move_y));
        o["stance"] = chain_json::Value::make_number(quantize(stance));
        o["whip_x"] = chain_json::Value::make_number(quantize(whip_x));
        o["whip_y"] = chain_json::Value::make_number(quantize(whip_y));
        o["whip_power"] = chain_json::Value::make_number(quantize(whip_power));
        o["reel_power"] = chain_json::Value::make_number(quantize(reel_power));
        return chain_json::Value::make_object(std::move(o));
    }
};

struct PlayerState {
    int seat = 0;
    int team = 0;
    bool alive = true;
    Vec2 pos;
    Vec2 vel;
    Vec2 ball_pos;
    Vec2 ball_vel;
    double ball_z = 0.65;
    double ball_vz = 0.0;
    double hp = 100.0;
    double stamina = 100.0;
    double stance = 0.5;
    bool slipping = false;
    int slip_timer = 0;
    double whip_power_eff = 0.0;
    double reel_power_eff = 0.0;
    std::string embed_state = "air";  // "air", "ground", "pillar", "wall"
    double extract_progress = 0.0;
    Vec2 embed_pillar_pos = {0.0, 0.0};
    bool has_embed_pillar = false;
    std::vector<Vec2> chain_wrap;

    int kills = 0;
    int deaths = 0;
    int suicides = 0;
    int elim_tick = -1;
    // "", "cliff_ko", "self_cliff", "ball_ko", "wall_ko" (hammer crush), "slam_ko" (credited wall
    // bump), "self_wall" (uncredited wall bump)
    std::string elim_cause;
    int last_attacker = -1;
    int last_hit_tick = -9999;
    std::string last_hit_cause;
    // Last enemy that pushed this player without damage (low-speed ball, ball clash, body bump).
    int last_toucher = -1;
    int last_touch_tick = -9999;
};

struct Event {
    int tick = 0;
    std::string type;
    double x = 0.0;
    double y = 0.0;
    int actor = -1;
    int target = -1;
    double value = 0.0;
    std::string cause;
    std::vector<double> score_values;

    chain_json::Value to_json() const {
        chain_json::Value::Object o;
        o["tick"] = chain_json::Value::make_int(tick);
        o["type"] = chain_json::Value::make_string(type);
        if (type == "score") {
            chain_json::Value::Array vals;
            for (double v : score_values) {
                vals.push_back(chain_json::Value::make_number(quantize(v)));
            }
            o["values"] = chain_json::Value::make_array(std::move(vals));
        } else {
            o["x"] = chain_json::Value::make_number(quantize(x));
            o["y"] = chain_json::Value::make_number(quantize(y));
            if (actor >= 0) o["actor"] = chain_json::Value::make_int(actor);
            if (target >= 0) o["target"] = chain_json::Value::make_int(target);
            if (value != 0.0) o["value"] = chain_json::Value::make_number(quantize(value));
            if (!cause.empty()) o["cause"] = chain_json::Value::make_string(cause);
        }
        return chain_json::Value::make_object(std::move(o));
    }
};

// Deterministic splitmix64 PRNG (zero platform variance).
inline uint64_t splitmix64(uint64_t& state) {
    state += 0x9e3779b97f4a7c15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

inline double rand_unit_signed(uint64_t& state) {
    uint64_t r = splitmix64(state) >> 11;
    return (static_cast<double>(r) / static_cast<double>(1ULL << 53)) * 2.0 - 1.0;
}

class Engine {
public:
    Rules rules;
    uint64_t seed = 0;
    int tick = 0;
    bool finished = false;
    double arena_radius = 11.5;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<PlayerState> players;

    bool in_any_pit(const Vec2& p) const {
        for (const auto& h : pits) {
            if (platform_signed_dist(h, p) >= 0.0) return true;
        }
        return false;
    }

    bool is_on_ground(const Vec2& p) const {
        if (len2(p) > arena_radius * arena_radius) return false;
        if (!platforms.empty()) {
            bool on_island = false;
            for (const auto& pf : platforms) {
                if (!point_on_platform(p, pf)) continue;
                if (pf.role == "bridge") return true;
                if (pf.role == "island") on_island = true;
            }
            return on_island && !in_any_pit(p);
        }
        return !in_any_pit(p);
    }

    double ground_margin(const Vec2& p) const {
        double m_outer = arena_radius - length(p);
        double m_pit_safe = 1e9;
        for (const auto& h : pits) {
            m_pit_safe = std::min(m_pit_safe, -platform_signed_dist(h, p));
        }
        if (!platforms.empty()) {
            double m_island = -1e9;
            double m_bridge = -1e9;
            for (const auto& pf : platforms) {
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

    ChainPath solve_chain_path(const Vec2& A, const Vec2& B, const std::vector<Vec2>& prev_wrap) const {
        return solve_chain_path_obstacles(A, B, pillars, walls, prev_wrap);
    }
    std::vector<Event> last_events;
    std::vector<std::vector<int>> hit_cooldowns;

    void init(const Rules& r, uint64_t match_seed, const std::vector<int>& seat_teams) {
        rules = r;
        seed = match_seed;
        tick = 0;
        finished = false;
        arena_radius = rules.initial_radius;
        last_events.clear();

        const int n = static_cast<int>(seat_teams.size());
        if (n < 2) throw std::runtime_error("Engine requires at least 2 seats");

        // Derive deterministic 2D rotation unit vector without sin/cos.
        uint64_t rng = match_seed ^ 0xA1C4A1D5EEDULL;
        Vec2 rot = {1.0, 0.0};
        for (int attempt = 0; attempt < 32; ++attempt) {
            double rx = rand_unit_signed(rng);
            double ry = rand_unit_signed(rng);
            double l2 = rx * rx + ry * ry;
            if (l2 > 0.05 && l2 <= 1.0) {
                double l = std::sqrt(l2);
                rot = {rx / l, ry / l};
                break;
            }
        }
        auto rotate = [&](const Vec2& v) -> Vec2 {
            return {v.x * rot.x - v.y * rot.y, v.x * rot.y + v.y * rot.x};
        };

        // Exact unit circle directions without sin/cos for 2..4+ seats and pillars.
        auto circle_dirs = [](int count) -> std::vector<Vec2> {
            std::vector<Vec2> dirs;
            if (count <= 0) return dirs;
            if (count == 1) return {{1.0, 0.0}};
            if (count == 2) return {{1.0, 0.0}, {-1.0, 0.0}};
            if (count == 3) {
                const double half = 0.5;
                const double sq3_2 = 0.8660254037844386;
                return {{1.0, 0.0}, {-half, sq3_2}, {-half, -sq3_2}};
            }
            if (count == 4) {
                return {{1.0, 0.0}, {0.0, 1.0}, {-1.0, 0.0}, {0.0, -1.0}};
            }
            // Fallback polygon via chord stepping on unit circle (no trig).
            // Use complex step derived from repeated halving of 90 deg or normalized vectors.
            Vec2 cur = {1.0, 0.0};
            double chord = 6.283185307179586 / static_cast<double>(count);
            Vec2 step = normalize({1.0 - 0.5 * chord * chord, chord});
            for (int i = 0; i < count; ++i) {
                dirs.push_back(cur);
                cur = normalize({cur.x * step.x - cur.y * step.y, cur.x * step.y + cur.y * step.x});
            }
            return dirs;
        };

        // Place custom map pillars if specified, else procedural ring rotated 45 deg from spawns.
        pillars.clear();
        if (rules.has_custom_pillars || !rules.map_pillars.empty()) {
            for (const auto& mp : rules.map_pillars) {
                Vec2 pos = rotate({mp.x, mp.y});
                pillars.push_back({quantize(pos.x), quantize(pos.y), quantize(mp.r)});
            }
        } else if (rules.pillar_count > 0 && rules.map_walls.empty()) {
            const Vec2 offset45 = {0.7071067811865476, 0.7071067811865476};
            auto pdirs = circle_dirs(rules.pillar_count);
            for (const auto& d : pdirs) {
                Vec2 dp = {d.x * offset45.x - d.y * offset45.y, d.x * offset45.y + d.y * offset45.x};
                Vec2 pos = rotate(dp) * rules.pillar_ring_radius;
                pillars.push_back({quantize(pos.x), quantize(pos.y), quantize(rules.pillar_radius)});
            }
        }

        // Place custom map walls (capsule segments) rotated with the arena.
        walls.clear();
        for (const auto& mw : rules.map_walls) {
            Vec2 p1 = rotate({mw.x1, mw.y1});
            Vec2 p2 = rotate({mw.x2, mw.y2});
            walls.push_back({quantize(p1.x), quantize(p1.y), quantize(p2.x), quantize(p2.y), quantize(mw.r)});
        }

        // Place custom sky-island platforms & bridges rotated with the arena.
        platforms.clear();
        for (const auto& mp : rules.map_platforms) {
            Platform pf;
            pf.kind = mp.kind;
            pf.role = mp.role;
            Vec2 c = rotate({mp.x, mp.y});
            pf.x = quantize(c.x);
            pf.y = quantize(c.y);
            pf.r = quantize(mp.r);
            pf.hx = quantize(mp.hx);
            pf.hy = quantize(mp.hy);
            Vec2 u = normalize(rotate({mp.ux, mp.uy}), {1.0, 0.0});
            pf.ux = quantize(u.x);
            pf.uy = quantize(u.y);
            platforms.push_back(std::move(pf));
        }

        // Place custom hazard pits rotated with the arena.
        pits.clear();
        for (const auto& mh : rules.map_pits) {
            Platform pit;
            pit.kind = mh.kind;
            pit.role = "pit";
            Vec2 c = rotate({mh.x, mh.y});
            pit.x = quantize(c.x);
            pit.y = quantize(c.y);
            pit.r = quantize(mh.r);
            pit.hx = quantize(mh.hx);
            pit.hy = quantize(mh.hy);
            Vec2 u = normalize(rotate({mh.ux, mh.uy}), {1.0, 0.0});
            pit.ux = quantize(u.x);
            pit.uy = quantize(u.y);
            pits.push_back(std::move(pit));
        }

        // Place players on map spawn pads (or spawn ring) inside safe ground and clear of pillars & walls.
        double spawn_r = (rules.spawn_radius > 0.0)
                             ? rules.spawn_radius
                             : std::min(rules.initial_radius * 0.68, rules.pillar_ring_radius + 2.5);
        auto obstacle_clearance = [&](const Vec2& pt, double rad) -> double {
            double min_clear = 1e9;
            for (const auto& pil : pillars) {
                min_clear = std::min(min_clear, length(pt - Vec2{pil.x, pil.y}) - (pil.r + rad));
            }
            for (const auto& w : walls) {
                Vec2 q = closest_on_segment(pt, {w.x1, w.y1}, {w.x2, w.y2});
                min_clear = std::min(min_clear, length(pt - q) - (w.r + rad));
            }
            return min_clear;
        };
        auto sdirs = circle_dirs(n);
        std::vector<Vec2> base_spawns;
        if (n == 4 && rules.map_spawns.size() >= 4) {
            base_spawns = rules.map_spawns;
        } else if (n == 2 && rules.map_spawns.size() >= 4) {
            base_spawns = {rules.map_spawns[0], rules.map_spawns[2]};
        } else if (n == 3 && rules.map_spawns_3.size() >= 3) {
            base_spawns = rules.map_spawns_3;
        } else if (n == 3 && rules.map_spawns.size() >= 3) {
            base_spawns = rules.map_spawns;
        } else {
            base_spawns.reserve(n);
            for (int i = 0; i < n; ++i) {
                base_spawns.push_back(sdirs[i] * spawn_r);
            }
        }

        // Deterministically permute spawn slots & apply safe micro-jitter seeded only from match_seed.
        uint64_t spawn_rng = match_seed ^ 0x5A17C0DE91E3ULL;
        const size_t slot_count = base_spawns.size();
        std::vector<size_t> perm(slot_count);
        for (size_t i = 0; i < slot_count; ++i) perm[i] = i;
        for (size_t i = slot_count; i > 1; --i) {
            size_t j = static_cast<size_t>(splitmix64(spawn_rng) % i);
            std::swap(perm[i - 1], perm[j]);
        }

        std::vector<Vec2> spawn_pos(n);
        for (int i = 0; i < n; ++i) {
            Vec2 base_pt = rotate(base_spawns[perm[static_cast<size_t>(i)]]);
            Vec2 chosen = base_pt;
            if (rules.spawn_jitter_radius > 0.0) {
                const double jr = rules.spawn_jitter_radius;
                for (int attempt = 0; attempt < 32; ++attempt) {
                    double jx = rand_unit_signed(spawn_rng);
                    double jy = rand_unit_signed(spawn_rng);
                    if (jx * jx + jy * jy > 1.0) continue;
                    Vec2 cand = {quantize(base_pt.x + jx * jr), quantize(base_pt.y + jy * jr)};
                    if (!is_on_ground(cand) || ground_margin(cand) < 1.15) continue;
                    if (obstacle_clearance(cand, rules.player_radius) < 0.55) continue;
                    bool too_close = false;
                    for (int prev = 0; prev < i; ++prev) {
                        if (length(cand - spawn_pos[prev]) < 4.5) {
                            too_close = true;
                            break;
                        }
                    }
                    if (too_close) continue;
                    chosen = cand;
                    break;
                }
            }
            spawn_pos[i] = {quantize(chosen.x), quantize(chosen.y)};
        }

        // Exact unit (cos, sin) table for 0..180 deg in 15-deg increments (no trig calls -> bit-identical).
        static constexpr double kCos15[13] = {
            1.0,
            0.9659258262890683,
            0.8660254037844386,
            0.7071067811865476,
            0.5,
            0.25881904510252074,
            0.0,
            -0.25881904510252074,
            -0.5,
            -0.7071067811865476,
            -0.8660254037844386,
            -0.9659258262890683,
            -1.0,
        };
        static constexpr double kSin15[13] = {
            0.0,
            0.25881904510252074,
            0.5,
            0.7071067811865476,
            0.8660254037844386,
            0.9659258262890683,
            1.0,
            0.9659258262890683,
            0.8660254037844386,
            0.7071067811865476,
            0.5,
            0.25881904510252074,
            0.0,
        };

        const double ball_off_r = std::min(rules.chain_length * 0.35, 2.2);
        players.clear();
        players.resize(n);
        for (int i = 0; i < n; ++i) {
            const Vec2 pos = spawn_pos[i];
            Vec2 radial_out = normalize(pos, rotate(sdirs[i]));

            // Point ball away from nearest opponent(s) for fair paired-spawn symmetry.
            double min_opp_d = 1e9;
            for (int j = 0; j < n; ++j) {
                if (j == i) continue;
                min_opp_d = std::min(min_opp_d, length(pos - spawn_pos[j]));
            }
            Vec2 away_sum{0.0, 0.0};
            for (int j = 0; j < n; ++j) {
                if (j == i) continue;
                double d = length(pos - spawn_pos[j]);
                if (d <= min_opp_d + 0.5) {
                    away_sum += normalize(pos - spawn_pos[j], radial_out);
                }
            }
            Vec2 away = (length(away_sum) > 1e-6) ? normalize(away_sum) : radial_out;

            auto eval_tier = [&](int tier, double rad, Vec2& out_bpos) -> bool {
                auto is_valid = [&](const Vec2& c, double& out_score) -> bool {
                    double obs_c = obstacle_clearance(c, rules.ball_radius);
                    if (obs_c < 0.15) return false;
                    double gm = ground_margin(c);
                    if (tier <= 2 && !is_on_ground(c)) return false;
                    if (tier == 0) {
                        if (length(c) > arena_radius - 1.2) return false;
                        if (gm < 0.45) return false;
                    }
                    if (tier <= 1) {
                        if (solve_chain_path(pos, c, {}).points.size() > 2) return false;
                    }
                    out_score = std::min(obs_c, gm);
                    return true;
                };
                for (int k = 0; k <= 12; ++k) {
                    double ck = kCos15[k];
                    double sk = kSin15[k];
                    Vec2 d_pos = {away.x * ck - away.y * sk, away.x * sk + away.y * ck};
                    Vec2 c_pos = pos + d_pos * rad;
                    double s_pos = -1e9;
                    bool ok_pos = is_valid(c_pos, s_pos);
                    if (k == 0 || k == 12) {
                        if (ok_pos) {
                            out_bpos = c_pos;
                            return true;
                        }
                        continue;
                    }
                    Vec2 d_neg = {away.x * ck + away.y * sk, -away.x * sk + away.y * ck};
                    Vec2 c_neg = pos + d_neg * rad;
                    double s_neg = -1e9;
                    bool ok_neg = is_valid(c_neg, s_neg);
                    if (ok_pos && ok_neg) {
                        out_bpos = (s_neg > s_pos + 1e-3) ? c_neg : c_pos;
                        return true;
                    }
                    if (ok_pos) {
                        out_bpos = c_pos;
                        return true;
                    }
                    if (ok_neg) {
                        out_bpos = c_neg;
                        return true;
                    }
                }
                return false;
            };

            Vec2 bpos = pos + away * (ball_off_r * 0.5);
            bool picked = false;
            const double try_radii[2] = {ball_off_r, ball_off_r * 0.72};
            for (int tier = 0; tier <= 3 && !picked; ++tier) {
                int r_max = (tier == 0) ? 1 : 2;
                for (int ri = 0; ri < r_max && !picked; ++ri) {
                    if (eval_tier(tier, try_radii[ri], bpos)) {
                        picked = true;
                    }
                }
            }

            PlayerState& ps = players[i];
            ps.seat = i;
            ps.team = seat_teams[i];
            ps.alive = true;
            ps.pos = {quantize(pos.x), quantize(pos.y)};
            ps.vel = {0.0, 0.0};
            ps.ball_pos = {quantize(bpos.x), quantize(bpos.y)};
            ps.ball_vel = {0.0, 0.0};
            ps.ball_z = 0.65;
            ps.ball_vz = 0.0;
            ps.hp = rules.max_hp;
            ps.stamina = rules.max_stamina;
            ps.stance = 0.5;
            ps.slipping = false;
            ps.slip_timer = 0;
            ps.whip_power_eff = 0.0;
            ps.reel_power_eff = 0.0;
            ps.embed_state = "air";
            ps.extract_progress = 0.0;
            ps.embed_pillar_pos = {0.0, 0.0};
            ps.has_embed_pillar = false;
            ps.chain_wrap.clear();
            auto init_path = solve_chain_path(ps.pos, ps.ball_pos, {});
            if (init_path.points.size() > 2) {
                for (size_t wi = 1; wi + 1 < init_path.points.size(); ++wi) {
                    ps.chain_wrap.push_back({quantize(init_path.points[wi].x), quantize(init_path.points[wi].y)});
                }
            }
            ps.kills = 0;
            ps.deaths = 0;
            ps.suicides = 0;
            ps.elim_tick = -1;
            ps.elim_cause.clear();
            ps.last_attacker = -1;
            ps.last_hit_tick = -9999;
            ps.last_hit_cause.clear();
            ps.last_toucher = -1;
            ps.last_touch_tick = -9999;
        }

        hit_cooldowns.assign(n, std::vector<int>(n, 0));

        // Emit tick-0 score event so replay timelines always have tick 0.
        Event s0;
        s0.tick = 0;
        s0.type = "score";
        s0.score_values = compute_scores();
        last_events.push_back(std::move(s0));
    }

    std::vector<double> compute_scores() const {
        const int n = static_cast<int>(players.size());
        std::vector<double> out(n, 0.0);
        if (n <= 1) return out;
        for (int i = 0; i < n; ++i) {
            double beaten = 0.0;
            double tied = 0.0;
            for (int j = 0; j < n; ++j) {
                if (i == j) continue;
                if (players[i].alive) {
                    if (!players[j].alive) {
                        beaten += 1.0;
                    } else {
                        tied += 1.0;
                    }
                } else {
                    if (!players[j].alive) {
                        if (players[i].elim_tick > players[j].elim_tick) {
                            beaten += 1.0;
                        } else if (players[i].elim_tick == players[j].elim_tick) {
                            tied += 1.0;
                        }
                    }
                }
            }
            double placement = (beaten + 0.5 * tied) / static_cast<double>(n - 1);
            out[i] = quantize(placement + rules.kill_weight_c * static_cast<double>(players[i].kills));
        }
        return out;
    }

    std::vector<Action> step(const std::vector<Action>& raw_actions) {
        last_events.clear();
        const int n = static_cast<int>(players.size());
        std::vector<Action> eff(n);
        if (finished) return eff;

        ++tick;
        const double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
        const int substeps = std::max(1, rules.physics_substeps);
        const double sdt = dt / static_cast<double>(substeps);

        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                if (hit_cooldowns[i][j] > 0) --hit_cooldowns[i][j];
            }
        }

        std::vector<Vec2> pull_impulse(n, {0.0, 0.0});
        const double m_p = std::max(0.1, rules.player_mass + 0.5 * rules.chain_mass);
        const double m_b = std::max(0.1, rules.ball_mass + 0.5 * rules.chain_mass);

        // 1. Sanitize actions, update stamina, apply Newton's 3rd Law whip & bidirectional reel impulses.
        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) {
                ps.whip_power_eff = 0.0;
                ps.reel_power_eff = 0.0;
                ps.chain_wrap.clear();
                continue;
            }
            Action act = Action::sanitized((i < static_cast<int>(raw_actions.size())) ? raw_actions[i] : Action{});
            eff[i] = act;
            double target_stance = clamp_val(act.stance, 0.0, 1.0);
            double max_ds = std::max(0.0, rules.stance_change_rate_per_sec) * dt;
            ps.stance = clamp_val(ps.stance + clamp_val(target_stance - ps.stance, -max_ds, max_ds), 0.0, 1.0);

            double wdir_len = std::sqrt(act.whip_x * act.whip_x + act.whip_y * act.whip_y);
            double desired_whip =
                (ps.embed_state == "air" && wdir_len > 1e-6 && act.whip_power > 0.01) ? act.whip_power : 0.0;
            bool blocked_braced_extract =
                (ps.embed_state != "air" && ps.stance >= rules.extract_stance_min && ps.slipping);
            double desired_reel = (!blocked_braced_extract && act.reel_power > 0.01) ? act.reel_power : 0.0;

            double whip_cost = rules.whip_stamina_cost_per_sec * dt * desired_whip;
            double reel_cost = rules.reel_stamina_cost_per_sec * dt * desired_reel;
            double total_cost = whip_cost + reel_cost;

            double eff_whip = 0.0;
            double eff_reel = 0.0;
            // Stamina regenerates whenever none is actually spent, so a bot that keeps requesting a
            // whip at 0 stamina recovers in pulses instead of freezing at 0 forever.
            if (total_cost > 1e-6 && ps.stamina > 1e-9) {
                double scale = (ps.stamina >= total_cost) ? 1.0 : std::max(0.0, ps.stamina / total_cost);
                ps.stamina = std::max(0.0, ps.stamina - total_cost);
                eff_whip = desired_whip * scale;
                eff_reel = desired_reel * scale;
            } else {
                ps.stamina = std::min(rules.max_stamina, ps.stamina + rules.stamina_regen_per_sec * dt);
            }
            ps.whip_power_eff = eff_whip;
            ps.reel_power_eff = eff_reel;

            if (ps.embed_state == "air") {
                ps.extract_progress = 0.0;
                if (eff_whip > 1e-6) {
                    Vec2 wdir = {act.whip_x / wdir_len, act.whip_y / wdir_len};
                    double impulse = rules.whip_max_impulse * eff_whip * dt;
                    ps.ball_vel += wdir * (impulse / m_b);
                    ps.vel -= wdir * (impulse / m_p);
                    pull_impulse[i] -= wdir * impulse;
                    // Active whip generates upward lift against gravity, tapered to zero at the ceiling
                    double lift_scale = (ps.ball_z <= rules.ball_max_z - 0.45)
                                            ? 1.0
                                            : clamp_val((rules.ball_max_z - ps.ball_z) / 0.45, 0.0, 1.0);
                    ps.ball_vz += rules.whip_lift_accel * eff_whip * dt * lift_scale;
                }
                if (eff_reel > 1e-6) {
                    ChainPath cpath = solve_chain_path(ps.pos, ps.ball_pos, ps.chain_wrap);
                    ps.chain_wrap.assign(cpath.points.begin() + 1, cpath.points.end() - 1);
                    double dz = rules.ball_hand_z - ps.ball_z;
                    double L_3d = std::hypot(cpath.total_length, dz);
                    if (L_3d > 0.25) {
                        double h_ratio = cpath.total_length / L_3d;
                        double z_ratio = dz / L_3d;
                        Vec2 dir_p = (cpath.total_length > 1e-6)
                                         ? normalize(cpath.points[1] - ps.pos, {1.0, 0.0})
                                         : Vec2{0.0, 0.0};
                        Vec2 dir_b = (cpath.total_length > 1e-6)
                                         ? normalize(cpath.points[cpath.points.size() - 2] - ps.ball_pos, -dir_p)
                                         : Vec2{0.0, 0.0};
                        double j_reel = rules.reel_max_impulse * eff_reel * dt;
                        double j_h = j_reel * h_ratio;
                        double j_z = j_reel * z_ratio;
                        ps.ball_vel += dir_b * (j_h / m_b);
                        ps.ball_vz += j_z / m_b;
                        ps.vel += dir_p * (j_h / m_p);
                        pull_impulse[i] += dir_p * j_h;
                    }
                }
            } else {
                ps.ball_vel = {0.0, 0.0};
                ps.ball_vz = 0.0;
                if (eff_reel > 1e-6) {
                    if (ps.stance >= rules.extract_stance_min) {
                        // Braced extraction (blocked_braced_extract ensures !ps.slipping when eff_reel > 0).
                        double dur = std::max(1e-6, rules.extract_duration_sec);
                        ps.extract_progress = std::min(1.0, ps.extract_progress + (eff_reel * dt) / dur);
                        if (ps.extract_progress >= 1.0 - 1e-9) {
                            ChainPath cpath = solve_chain_path(ps.pos, ps.ball_pos, ps.chain_wrap);
                            ps.chain_wrap.assign(cpath.points.begin() + 1, cpath.points.end() - 1);
                            ps.embed_state = "air";
                            ps.extract_progress = 0.0;
                            ps.has_embed_pillar = false;
                            Vec2 pop_dir = normalize(cpath.points[cpath.points.size() - 2] - ps.ball_pos, {1.0, 0.0});
                            ps.ball_vel = pop_dir * rules.extract_pop_speed;
                            ps.ball_z = std::max(ps.ball_z, 0.35);
                            ps.ball_vz = 5.2;
                            Event ev;
                            ev.tick = tick;
                            ev.type = "ball_extract";
                            ev.x = ps.ball_pos.x;
                            ev.y = ps.ball_pos.y;
                            ev.actor = i;
                            last_events.push_back(std::move(ev));
                        }
                    } else {
                        // Light-stance grapple (stance < extract_stance_min): anchor holds, full reel pulls player along chain.
                        ps.extract_progress = 0.0;
                        ChainPath cpath = solve_chain_path(ps.pos, ps.ball_pos, ps.chain_wrap);
                        ps.chain_wrap.assign(cpath.points.begin() + 1, cpath.points.end() - 1);
                        if (cpath.total_length > 0.25) {
                            Vec2 dir_p = normalize(cpath.points[1] - ps.pos, {1.0, 0.0});
                            double j_reel = rules.reel_max_impulse * eff_reel * dt;
                            ps.vel += dir_p * (j_reel / m_p);
                            pull_impulse[i] += dir_p * j_reel;
                        }
                    }
                } else {
                    ps.extract_progress = 0.0;
                }
            }
            double grip_max = lerp(rules.grip_light, rules.grip_braced, ps.stance);
            if ((length(pull_impulse[i]) / dt) > grip_max) {
                ps.slip_timer = rules.slip_recovery_ticks;
                ps.slipping = true;
            }
        }

        // Accumulate per-tick damage & hit credit simultaneously across substeps.
        std::vector<double> tick_damage(n, 0.0);
        std::vector<int> tick_attacker(n, -1);
        std::vector<std::string> tick_cause(n);
        std::vector<bool> tick_hit_slip(n, false);
        std::vector<int> tick_hit_interrupt_actor(n, -1);
        std::vector<bool> tick_wall_crushed(n, false);
        std::vector<int> tick_wall_ev_idx(n, -1);

        // Credit goes to whoever did the most this tick, never to whichever seat index was processed
        // last; an exact tie is settled by a coin derived from the match seed.
        std::vector<std::vector<double>> tick_dmg_by(n, std::vector<double>(n, 0.0));
        std::vector<std::vector<double>> tick_touch_by(n, std::vector<double>(n, 0.0));
        auto pick_top = [&](int victim, const std::vector<double>& by) -> int {
            double best = 0.0;
            int count = 0;
            for (int a = 0; a < n; ++a) {
                if (by[a] > best + 1e-9) {
                    best = by[a];
                    count = 1;
                } else if (by[a] > 0.0 && std::abs(by[a] - best) <= 1e-9) {
                    ++count;
                }
            }
            if (count == 0) return -1;
            uint64_t coin = seed ^ (static_cast<uint64_t>(tick) * 0x9E3779B97F4A7C15ULL) ^
                            (static_cast<uint64_t>(victim + 1) * 0xC2B2AE3D27D4EB4FULL);
            int pick = static_cast<int>(splitmix64(coin) % static_cast<uint64_t>(count));
            for (int a = 0; a < n; ++a) {
                if (by[a] > 0.0 && std::abs(by[a] - best) <= 1e-9) {
                    if (pick-- == 0) return a;
                }
            }
            return -1;
        };
        auto cause_rank = [](const std::string& c) -> int {
            if (c == "wall_crush") return 3;
            if (c == "ball_ko") return 2;
            if (c == "wall_bump") return 1;
            return 0;
        };
        auto record_damage = [&](int victim, int attacker, double dmg, const std::string& cause) {
            if (dmg <= 0.0 || !players[victim].alive) return;
            tick_damage[victim] += dmg;
            if (attacker >= 0 && attacker != victim) {
                tick_dmg_by[victim][attacker] += dmg;
                tick_attacker[victim] = pick_top(victim, tick_dmg_by[victim]);
            }
            if (cause_rank(cause) > cause_rank(tick_cause[victim])) {
                tick_cause[victim] = cause;
            }
        };
        auto record_touch = [&](int victim, int toucher, double impulse) {
            if (impulse <= 0.0 || victim == toucher || !players[victim].alive) return;
            if (players[victim].team == players[toucher].team) return;
            tick_touch_by[victim][toucher] += impulse;
        };

        // 2. Run deterministic substeps with simultaneous collision collection.
        for (int sub = 0; sub < substeps; ++sub) {
            // 2a. Move, integrate, chain constraint, traction/slip check.
            for (int i = 0; i < n; ++i) {
                PlayerState& ps = players[i];
                if (!ps.alive) continue;

                Vec2 mdir = {eff[i].move_x, eff[i].move_y};
                double accel = ps.slipping
                                   ? (rules.move_accel_braced * 0.65)
                                   : lerp(rules.move_accel_light, rules.move_accel_braced, ps.stance);
                if (ps.embed_state != "air" && ps.extract_progress > 0.0) {
                    accel *= rules.extract_move_scale;
                }
                ps.vel += mdir * (accel * sdt);
                double sub_drag = ps.slipping ? rules.slip_drag : lerp(rules.ground_drag_light, rules.ground_drag_braced, ps.stance);
                ps.vel = ps.vel * std::max(0.0, 1.0 - sub_drag * sdt);

                ps.pos += ps.vel * sdt;
                bool ball_over_ground = true;
                if (ps.embed_state == "air") {
                    ps.ball_pos += ps.ball_vel * sdt;

                    // Gravity + partial dynamic swing lift (< gravity so unpowered ball always arcs down)
                    double vh = length(ps.ball_vel);
                    double swing_lift = std::min(rules.gravity * 0.62, 0.038 * vh * vh);
                    ps.ball_vz += (swing_lift - rules.gravity) * sdt;
                    if (ps.ball_z > rules.ball_max_z - 0.25 && ps.ball_vz > 0.0) {
                        ps.ball_vz *= std::max(0.0, 1.0 - 12.0 * sdt);
                    }
                    ps.ball_z += ps.ball_vz * sdt;
                    if (ps.ball_z > rules.ball_max_z) {
                        ps.ball_z = rules.ball_max_z;
                        if (ps.ball_vz > 0.0) ps.ball_vz = 0.0;
                    }

                    ball_over_ground = is_on_ground(ps.ball_pos);
                    if (ball_over_ground) {
                        if (ps.ball_z < -0.30) {
                            // Ball is below cliff lip; active reeling guides it smoothly back up over the deck lip from any depth
                            if (ps.reel_power_eff > 0.1) {
                                ps.ball_z = std::min(0.0, ps.ball_z + 4.2 * sdt);
                                ps.ball_vz = std::max(ps.ball_vz, 4.2);
                            }
                        } else if (ps.ball_z <= 0.0) {
                            ps.ball_z = 0.0;
                            if (ps.ball_vz < -3.0) {
                                ps.ball_vz = -ps.ball_vz * 0.20;
                            } else {
                                ps.ball_vz = 0.0;
                            }
                        }
                        double bdrag_rate =
                            (ps.ball_z <= 0.04 && ps.ball_z >= -0.30) ? rules.ball_ground_drag : rules.ball_air_drag;
                        ps.ball_vel = ps.ball_vel * std::max(0.0, 1.0 - bdrag_rate * sdt);
                    } else {
                        // Over outer abyss or hazard pit: no floor clamp; ball plunges negative under gravity
                        ps.ball_vel = ps.ball_vel * std::max(0.0, 1.0 - rules.ball_air_drag * sdt);
                        ps.ball_vz *= std::max(0.0, 1.0 - 0.15 * sdt);
                    }
                } else {
                    ps.ball_vel = {0.0, 0.0};
                    ps.ball_vz = 0.0;
                    if (ps.embed_state == "ground") {
                        ps.ball_z = 0.0;
                    } else {
                        ps.ball_z = clamp_val(ps.ball_z, 0.35, 1.25);
                    }
                }

                // Taut 3D chain constraint & void hanging-weight cliff-drag (with obstacle-wrapping polyline)
                ChainPath cpath = solve_chain_path(ps.pos, ps.ball_pos, ps.chain_wrap);
                ps.chain_wrap.assign(cpath.points.begin() + 1, cpath.points.end() - 1);
                double L_h = cpath.total_length;
                double dz_c = ps.ball_z - rules.ball_hand_z;
                double L_3d = std::hypot(L_h, dz_c);

                // Void hanging-weight cliff-drag pull whenever ball hangs below deck (over void/pit or tucked under cliff lip)
                if (ps.embed_state == "air" && ((!ball_over_ground && ps.ball_z < -0.15) || ps.ball_z < -0.30)) {
                    double hang_frac = clamp_val((-ps.ball_z - 0.15) / 1.15, 0.0, 1.0);
                    double taut_scale = (L_3d >= rules.chain_length - 0.20) ? 1.0 : 0.45;
                    double f_hang = (rules.ball_mass + 0.65 * rules.chain_mass) * rules.gravity * hang_frac * taut_scale;
                    Vec2 dir_p = (L_h > 1e-4)
                                     ? normalize(cpath.points[1] - ps.pos, {1.0, 0.0})
                                     : normalize(ps.ball_pos - ps.pos, {1.0, 0.0});
                    double j_hang = f_hang * sdt;
                    ps.vel += dir_p * (j_hang / m_p);
                    pull_impulse[i] += dir_p * j_hang;
                }

                if (L_3d > rules.chain_length && L_3d > 1e-9) {
                    double excess = L_3d - rules.chain_length;
                    double h_ratio = L_h / L_3d;
                    double z_ratio = dz_c / L_3d;
                    Vec2 dir_p = (L_h > 1e-6)
                                     ? normalize(cpath.points[1] - ps.pos, {1.0, 0.0})
                                     : Vec2{0.0, 0.0};
                    Vec2 dir_b = (L_h > 1e-6)
                                     ? normalize(cpath.points[cpath.points.size() - 2] - ps.ball_pos, -dir_p)
                                     : Vec2{0.0, 0.0};
                    if (ps.embed_state != "air") {
                        if (L_h > 1e-6) {
                            double max_h = std::sqrt(std::max(0.0, rules.chain_length * rules.chain_length - dz_c * dz_c));
                            double h_excess = std::max(0.0, L_h - max_h);
                            ps.pos += dir_p * h_excess;
                            double v_rel = -dot(ps.vel, dir_p);
                            if (v_rel > 0.0) {
                                double jt = v_rel * (1.0 - rules.tension_damping) * m_p;
                                ps.vel += dir_p * (jt / m_p);
                                pull_impulse[i] += dir_p * jt;
                            }
                        }
                    } else {
                        double w_body_eff = (h_ratio * h_ratio) / m_p;
                        double w_ball_eff = 1.0 / m_b;
                        double w_sum = w_body_eff + w_ball_eff;

                        double lambda_pos = excess / w_sum;
                        ps.pos += dir_p * (lambda_pos * (h_ratio / m_p));
                        ps.ball_pos += dir_b * (lambda_pos * (h_ratio / m_b));
                        ps.ball_z -= lambda_pos * (z_ratio / m_b);
                        if (ps.ball_z > rules.ball_max_z) ps.ball_z = rules.ball_max_z;

                        double v_rel = -h_ratio * dot(ps.vel, dir_p) - h_ratio * dot(ps.ball_vel, dir_b) +
                                       z_ratio * ps.ball_vz;
                        if (v_rel > 0.0) {
                            double jt = v_rel * (1.0 - rules.tension_damping) / w_sum;
                            ps.vel += dir_p * (jt * h_ratio / m_p);
                            ps.ball_vel += dir_b * (jt * h_ratio / m_b);
                            ps.ball_vz -= jt * z_ratio / m_b;
                            pull_impulse[i] += dir_p * (jt * h_ratio);
                        }
                    }
                }
            }

            // 2b. Collect collisions simultaneously before mutating velocities/states for pair interactions.
            std::vector<Vec2> body_dpos(n, {0.0, 0.0});
            std::vector<Vec2> body_dvel(n, {0.0, 0.0});
            std::vector<Vec2> ball_dpos(n, {0.0, 0.0});
            std::vector<Vec2> ball_dvel(n, {0.0, 0.0});
            std::vector<bool> sub_hit_slip(n, false);
            std::vector<std::string> sub_embed_kind(n);
            std::vector<Vec2> sub_embed_ball_pos(n, {0.0, 0.0});
            std::vector<Vec2> sub_embed_pil_pos(n, {0.0, 0.0});

            // Pass 1: Body vs Pillar & Wall (reads immutable pre-substep positions & embed_state)
            auto collide_body_obstacle = [&](int i, const Vec2& obs_pt, double obs_r) {
                Vec2 d = players[i].pos - obs_pt;
                double dist = length(d);
                double min_d = rules.player_radius + obs_r;
                if (dist < min_d) {
                    Vec2 nrm = normalize(d, {1.0, 0.0});
                    body_dpos[i] += nrm * (min_d - dist);
                    double vn = dot(players[i].vel, nrm);
                    if (vn < 0.0) {
                        double impact = -vn;
                        body_dvel[i] -= nrm * ((1.0 + rules.wall_restitution) * vn);
                        if (impact >= rules.wall_min_speed && !tick_wall_crushed[i]) {
                            int atk = -1;
                            if (tick_attacker[i] >= 0) {
                                atk = tick_attacker[i];
                            } else if (players[i].last_attacker >= 0 &&
                                       (tick - players[i].last_hit_tick) <= rules.wall_smash_window_ticks) {
                                atk = players[i].last_attacker;
                            }
                            bool direct_hammer_crush = false;
                            if (rules.wall_smash_instant_kill && atk >= 0 && atk < n && players[atk].alive &&
                                players[atk].embed_state == "air" && players[atk].ball_z >= -0.65) {
                                Vec2 body_to_ball = players[atk].ball_pos - players[i].pos;
                                double b_to_body = length(body_to_ball);
                                double crush_reach =
                                    rules.ball_radius + rules.player_radius + rules.wall_crush_margin;
                                // The hammer itself must drive the victim into the obstacle: in (near)
                                // contact, on the far side from the obstacle, and still moving toward it.
                                // A victim merely knocked back into a wall takes normal wall damage.
                                double ball_push = dot(players[atk].ball_vel, nrm * -1.0);
                                if (b_to_body <= crush_reach &&
                                    dot(normalize(body_to_ball, nrm), nrm) >= 0.2 &&
                                    ball_push >= rules.wall_crush_ball_speed) {
                                    direct_hammer_crush = true;
                                }
                            }
                            double dmg = direct_hammer_crush
                                             ? rules.max_hp
                                             : (impact - rules.wall_min_speed) * rules.wall_damage_scale;
                            record_damage(i, direct_hammer_crush ? atk : -1, dmg,
                                          direct_hammer_crush ? "wall_crush" : "wall_bump");
                            if (direct_hammer_crush) {
                                tick_wall_crushed[i] = true;
                            }
                            if (tick_wall_ev_idx[i] >= 0) {
                                Event& prev = last_events[tick_wall_ev_idx[i]];
                                if (direct_hammer_crush || dmg > prev.value) {
                                    prev.x = obs_pt.x + nrm.x * obs_r;
                                    prev.y = obs_pt.y + nrm.y * obs_r;
                                    prev.actor = direct_hammer_crush ? atk : prev.actor;
                                    prev.value = direct_hammer_crush ? rules.max_hp : dmg;
                                }
                            } else {
                                Event ev;
                                ev.tick = tick;
                                ev.type = "wall_hit";
                                ev.x = obs_pt.x + nrm.x * obs_r;
                                ev.y = obs_pt.y + nrm.y * obs_r;
                                ev.actor = direct_hammer_crush ? atk : -1;
                                ev.target = i;
                                ev.value = dmg;
                                tick_wall_ev_idx[i] = static_cast<int>(last_events.size());
                                last_events.push_back(std::move(ev));
                            }
                        }
                    }
                }
            };
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (const auto& pil : pillars) {
                    collide_body_obstacle(i, {pil.x, pil.y}, pil.r);
                }
                for (const auto& w : walls) {
                    Vec2 q = closest_on_segment(players[i].pos, {w.x1, w.y1}, {w.x2, w.y2});
                    collide_body_obstacle(i, q, w.r);
                }
            }

            // Pass 2: Ball vs Pillar & Wall (defer embed state/pos mutations to simultaneous commit for seat symmetry)
            auto collide_ball_obstacle = [&](int i, const Vec2& obs_pt, double obs_r, const Vec2& anchor_pos, const char* kind) {
                if (!sub_embed_kind[i].empty()) return;
                Vec2 bd = players[i].ball_pos - obs_pt;
                double bdist = length(bd);
                double bmin = rules.ball_radius + obs_r;
                if (bdist < bmin) {
                    Vec2 nrm = normalize(bd, {1.0, 0.0});
                    double vn = dot(players[i].ball_vel, nrm);
                    if (vn < 0.0 && (-vn) >= rules.pillar_embed_speed) {
                        sub_embed_kind[i] = kind;
                        sub_embed_pil_pos[i] = anchor_pos;
                        sub_embed_ball_pos[i] = obs_pt + nrm * (obs_r + rules.ball_radius * 0.85);
                        ball_dpos[i] = {0.0, 0.0};
                        ball_dvel[i] = {0.0, 0.0};
                        Event ev;
                        ev.tick = tick;
                        ev.type = "ball_embed";
                        ev.x = obs_pt.x + nrm.x * obs_r;
                        ev.y = obs_pt.y + nrm.y * obs_r;
                        ev.actor = i;
                        ev.cause = kind;
                        last_events.push_back(std::move(ev));
                    } else {
                        ball_dpos[i] += nrm * (bmin - bdist);
                        if (vn < 0.0) {
                            ball_dvel[i] -= nrm * (1.85 * vn);
                        }
                    }
                }
            };
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive || players[i].embed_state != "air" || players[i].ball_z < -0.55) continue;
                if (players[i].ball_z < -0.30 && is_on_ground(players[i].ball_pos)) continue;
                for (const auto& pil : pillars) {
                    if (!sub_embed_kind[i].empty()) break;
                    collide_ball_obstacle(i, {pil.x, pil.y}, pil.r, {pil.x, pil.y}, "pillar");
                }
                for (const auto& w : walls) {
                    if (!sub_embed_kind[i].empty()) break;
                    Vec2 q = closest_on_segment(players[i].ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                    Vec2 mid = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
                    collide_ball_obstacle(i, q, w.r, mid, "wall");
                }
            }

            // Ball i vs Body j (accumulate raw knockback per victim for seat-order symmetry & single grip resistance)
            struct PendingSandwich {
                int attacker;
                int victim;
                Vec2 nrm;
            };
            std::vector<Vec2> sub_raw_kb_vec(n, {0.0, 0.0});
            std::vector<bool> sub_had_valid_hit(n, false);
            std::vector<PendingSandwich> pending_sandwiches;

            for (int i = 0; i < n; ++i) {
                if (!players[i].alive || players[i].embed_state != "air" || players[i].ball_z < -0.65) continue;
                if (players[i].ball_z < -0.30 && is_on_ground(players[i].ball_pos)) continue;
                for (int j = 0; j < n; ++j) {
                    if (i == j || !players[j].alive) continue;
                    if (!rules.friendly_fire && players[i].team == players[j].team) continue;

                    Vec2 d = players[j].pos - players[i].ball_pos;
                    double dist = length(d);
                    double min_d = rules.ball_radius + rules.player_radius;
                    if (dist < min_d) {
                        Vec2 nrm = normalize(d, {1.0, 0.0});
                        double overlap = min_d - dist;
                        body_dpos[j] += nrm * (overlap * 0.6);
                        ball_dpos[i] -= nrm * (overlap * 0.4);

                        double v_rel = dot(players[i].ball_vel - players[j].vel, nrm);
                        if (v_rel > 0.0) {
                            double w_ball = 1.0 / rules.ball_mass;
                            double w_body = 1.0 / rules.player_mass;
                            double jimp = (1.0 + 0.65) * v_rel / (w_ball + w_body);
                            double raw_kb = jimp * rules.hit_knockback_scale;
                            record_touch(j, i, jimp);
                            sub_raw_kb_vec[j] += nrm * raw_kb;

                            // A braced target anchored by ground grip behaves as a stiffer mass, so the
                            // ball rebounds crisply instead of dribbling forward into a guarding fighter.
                            double grip_j = players[j].slipping
                                                ? 0.0
                                                : lerp(rules.grip_light, rules.grip_braced, players[j].stance);
                            double absorbed_i = grip_j * rules.hit_grip_absorb_sec;
                            double eff_kb_i = std::max(raw_kb * rules.hit_min_knockback_factor, raw_kb - absorbed_i);
                            double kb_ratio = (raw_kb > 1e-9) ? (eff_kb_i / raw_kb) : 1.0;
                            double jimp_ball = (1.0 + 0.65) * v_rel / (w_ball + w_body * kb_ratio);
                            ball_dvel[i] -= nrm * (jimp_ball * w_ball);

                            if (v_rel >= rules.hit_min_speed && hit_cooldowns[i][j] == 0) {
                                hit_cooldowns[i][j] = rules.hit_cooldown_ticks;
                                sub_had_valid_hit[j] = true;
                                tick_hit_interrupt_actor[j] = i;
                                double dmg = (v_rel - rules.hit_min_speed) * rules.hit_damage_scale;
                                record_damage(j, i, dmg, "ball_ko");
                                Event ev;
                                ev.tick = tick;
                                ev.type = "ball_hit";
                                ev.x = players[j].pos.x - nrm.x * rules.player_radius;
                                ev.y = players[j].pos.y - nrm.y * rules.player_radius;
                                ev.actor = i;
                                ev.target = j;
                                ev.value = dmg;
                                last_events.push_back(std::move(ev));
                                pending_sandwiches.push_back({i, j, nrm});
                            }
                        }
                    }
                }
            }

            // Apply single per-substep grip absorption & guard-break to each victim's net knockback vector.
            for (int j = 0; j < n; ++j) {
                if (!players[j].alive) continue;
                double net_raw_kb = length(sub_raw_kb_vec[j]);
                if (net_raw_kb <= 1e-9) continue;
                double w_body = 1.0 / rules.player_mass;
                double grip_j = players[j].slipping
                                    ? 0.0
                                    : lerp(rules.grip_light, rules.grip_braced, players[j].stance);
                double absorbed = grip_j * rules.hit_grip_absorb_sec;
                double eff_kb = std::max(net_raw_kb * rules.hit_min_knockback_factor, net_raw_kb - absorbed);
                body_dvel[j] += sub_raw_kb_vec[j] * ((eff_kb / net_raw_kb) * w_body);
                if (sub_had_valid_hit[j] && (players[j].slipping || net_raw_kb >= grip_j * rules.hit_slip_break_sec)) {
                    sub_hit_slip[j] = true;
                }
            }

            // Evaluate direct hammer+body sandwich crushes AFTER all body_dvel[j] are accumulated (seat-order symmetric).
            double sandwich_gap = std::min(rules.wall_crush_margin, 0.45);
            if (rules.wall_smash_instant_kill && sandwich_gap > 0.0) {
                for (const auto& ps_hit : pending_sandwiches) {
                    int i = ps_hit.attacker;
                    int j = ps_hit.victim;
                    Vec2 nrm = ps_hit.nrm;
                    if (tick_wall_crushed[j]) continue;
                    Vec2 post_vel = players[j].vel + body_dvel[j];
                    auto try_sandwich_crush = [&](const Vec2& obs_pt, double obs_r) -> bool {
                        Vec2 to_obs = obs_pt - players[j].pos;
                        double pd = length(to_obs);
                        if (pd > obs_r + rules.player_radius + sandwich_gap) return false;
                        Vec2 pdir = normalize(to_obs, nrm);
                        double align = dot(nrm, pdir);
                        if (align < 0.65) return false;
                        double perp_d = pd * std::sqrt(std::max(0.0, 1.0 - align * align));
                        if (perp_d >= obs_r + rules.player_radius) return false;
                        if (dot(post_vel, pdir) < rules.wall_min_speed) return false;

                        tick_wall_crushed[j] = true;
                        record_damage(j, i, rules.max_hp, "wall_crush");
                        if (tick_wall_ev_idx[j] >= 0) {
                            Event& prev = last_events[tick_wall_ev_idx[j]];
                            prev.x = obs_pt.x - pdir.x * obs_r;
                            prev.y = obs_pt.y - pdir.y * obs_r;
                            prev.actor = i;
                            prev.value = rules.max_hp;
                        } else {
                            Event wev;
                            wev.tick = tick;
                            wev.type = "wall_hit";
                            wev.x = obs_pt.x - pdir.x * obs_r;
                            wev.y = obs_pt.y - pdir.y * obs_r;
                            wev.actor = i;
                            wev.target = j;
                            wev.value = rules.max_hp;
                            tick_wall_ev_idx[j] = static_cast<int>(last_events.size());
                            last_events.push_back(std::move(wev));
                        }
                        return true;
                    };
                    bool crushed = false;
                    for (const auto& pil : pillars) {
                        if (try_sandwich_crush({pil.x, pil.y}, pil.r)) {
                            crushed = true;
                            break;
                        }
                    }
                    if (!crushed) {
                        for (const auto& w : walls) {
                            Vec2 q = closest_on_segment(players[j].pos, {w.x1, w.y1}, {w.x2, w.y2});
                            if (try_sandwich_crush(q, w.r)) {
                                break;
                            }
                        }
                    }
                }
            }

            // Ball i vs Ball j (elastic clash with sparks; embedded balls act as fixed anchors)
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (int j = i + 1; j < n; ++j) {
                    if (!players[j].alive) continue;
                    bool emb_i = (players[i].embed_state != "air");
                    bool emb_j = (players[j].embed_state != "air");
                    if (emb_i && emb_j) continue;
                    if (std::abs(players[i].ball_z - players[j].ball_z) > rules.clash_max_dz) continue;
                    Vec2 d = players[j].ball_pos - players[i].ball_pos;
                    double dist = length(d);
                    double min_d = rules.ball_radius * 2.0;
                    if (dist < min_d) {
                        Vec2 nrm = normalize(d, {1.0, 0.0});
                        double overlap = min_d - dist;
                        if (emb_i) {
                            ball_dpos[j] += nrm * overlap;
                        } else if (emb_j) {
                            ball_dpos[i] -= nrm * overlap;
                        } else {
                            ball_dpos[i] -= nrm * (0.5 * overlap);
                            ball_dpos[j] += nrm * (0.5 * overlap);
                        }

                        Vec2 vi = emb_i ? Vec2{0.0, 0.0} : players[i].ball_vel;
                        Vec2 vj = emb_j ? Vec2{0.0, 0.0} : players[j].ball_vel;
                        double v_rel = dot(vi - vj, nrm);
                        if (v_rel > 0.0) {
                            double w = 1.0 / rules.ball_mass;
                            if (emb_i) {
                                double jimp = (1.0 + rules.ball_clash_restitution) * v_rel / w;
                                ball_dvel[j] += nrm * (jimp * w);
                            } else if (emb_j) {
                                double jimp = (1.0 + rules.ball_clash_restitution) * v_rel / w;
                                ball_dvel[i] -= nrm * (jimp * w);
                            } else {
                                double jimp = (1.0 + rules.ball_clash_restitution) * v_rel / (2.0 * w);
                                ball_dvel[i] -= nrm * (jimp * w);
                                ball_dvel[j] += nrm * (jimp * w);
                            }
                            record_touch(i, j, v_rel);
                            record_touch(j, i, v_rel);
                            if (v_rel >= rules.hit_min_speed) {
                                Event ev;
                                ev.tick = tick;
                                ev.type = "ball_clash";
                                ev.x = 0.5 * (players[i].ball_pos.x + players[j].ball_pos.x);
                                ev.y = 0.5 * (players[i].ball_pos.y + players[j].ball_pos.y);
                                ev.actor = i;
                                ev.target = j;
                                ev.value = v_rel;
                                last_events.push_back(std::move(ev));
                            }
                        }
                    }
                }
            }

            // Body i vs Body j
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (int j = i + 1; j < n; ++j) {
                    if (!players[j].alive) continue;
                    Vec2 d = players[j].pos - players[i].pos;
                    double dist = length(d);
                    double min_d = rules.player_radius * 2.0;
                    if (dist < min_d) {
                        Vec2 nrm = normalize(d, {1.0, 0.0});
                        double overlap = min_d - dist;
                        body_dpos[i] -= nrm * (0.5 * overlap);
                        body_dpos[j] += nrm * (0.5 * overlap);

                        double v_rel = dot(players[i].vel - players[j].vel, nrm);
                        if (v_rel > 0.0) {
                            double w = 1.0 / rules.player_mass;
                            double jimp = 1.35 * v_rel / (2.0 * w);
                            body_dvel[i] -= nrm * (jimp * w);
                            body_dvel[j] += nrm * (jimp * w);
                            record_touch(i, j, jimp);
                            record_touch(j, i, jimp);
                        }
                    }
                }
            }

            // Apply all accumulated collision updates simultaneously.
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                players[i].pos += body_dpos[i];
                players[i].vel += body_dvel[i];
                if (sub_hit_slip[i]) {
                    players[i].slip_timer = std::max(players[i].slip_timer, rules.hit_slip_ticks);
                    players[i].slipping = true;
                    tick_hit_slip[i] = true;
                }
                if (!sub_embed_kind[i].empty()) {
                    players[i].embed_state = sub_embed_kind[i];
                    players[i].extract_progress = 0.0;
                    players[i].embed_pillar_pos = sub_embed_pil_pos[i];
                    players[i].has_embed_pillar = true;
                    players[i].ball_pos = sub_embed_ball_pos[i];
                    players[i].ball_vel = {0.0, 0.0};
                    players[i].ball_z = clamp_val(players[i].ball_z, 0.35, 1.25);
                    players[i].ball_vz = 0.0;
                } else if (players[i].embed_state == "air") {
                    players[i].ball_pos += ball_dpos[i];
                    players[i].ball_vel += ball_dvel[i];
                }
            }
        }

        // 3. Finalize slip recovery timer (using net vector pull force across whip, reel, and chain tension).
        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) continue;
            double grip_max = lerp(rules.grip_light, rules.grip_braced, ps.stance);
            double total_pull = length(pull_impulse[i]) / dt;
            if (total_pull > grip_max) {
                ps.slip_timer = std::max(ps.slip_timer, rules.slip_recovery_ticks);
            } else if (!tick_hit_slip[i] && ps.slip_timer > 0) {
                --ps.slip_timer;
            }
            ps.slipping = (ps.slip_timer > 0);
        }

        // 4. Shrink arena, collapse outer pillars, & apply damage / cliff eliminations simultaneously.
        if (rules.sudden_death_tick > 0 && tick >= rules.sudden_death_tick) {
            arena_radius = std::max(0.0, arena_radius - rules.sudden_death_rate_per_sec * dt);
        } else if (tick >= rules.shrink_start_tick) {
            arena_radius = std::max(rules.min_radius, arena_radius - rules.shrink_rate_per_sec * dt);
        }
        if (!pillars.empty()) {
            std::vector<Pillar> remaining;
            remaining.reserve(pillars.size());
            for (const auto& pil : pillars) {
                if (length(Vec2{pil.x, pil.y}) > arena_radius + 0.25) {
                    Event pc;
                    pc.tick = tick;
                    pc.type = "pillar_collapse";
                    pc.x = pil.x;
                    pc.y = pil.y;
                    pc.value = pil.r;
                    last_events.push_back(std::move(pc));
                } else {
                    remaining.push_back(pil);
                }
            }
            if (remaining.size() != pillars.size()) {
                pillars.swap(remaining);
            }
        }
        if (!walls.empty()) {
            std::vector<Wall> remaining_walls;
            remaining_walls.reserve(walls.size());
            for (const auto& w : walls) {
                Vec2 mid = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
                if (length(mid) > arena_radius + 0.25) {
                    Event wc;
                    wc.tick = tick;
                    wc.type = "wall_collapse";
                    wc.x = mid.x;
                    wc.y = mid.y;
                    wc.value = length(Vec2{w.x2 - w.x1, w.y2 - w.y1}) + 2.0 * w.r;
                    last_events.push_back(std::move(wc));
                } else {
                    remaining_walls.push_back(w);
                }
            }
            if (remaining_walls.size() != walls.size()) {
                walls.swap(remaining_walls);
            }
        }

        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) continue;

            if (tick_damage[i] > 0.0 || tick_hit_interrupt_actor[i] >= 0) {
                ps.hp = std::max(0.0, ps.hp - tick_damage[i]);
                if (ps.extract_progress > 0.0) {
                    ps.extract_progress = 0.0;
                    Event ie;
                    ie.tick = tick;
                    ie.type = "extract_interrupt";
                    ie.x = ps.pos.x;
                    ie.y = ps.pos.y;
                    ie.actor = (tick_attacker[i] >= 0) ? tick_attacker[i] : tick_hit_interrupt_actor[i];
                    ie.target = i;
                    last_events.push_back(std::move(ie));
                }
                if (tick_damage[i] > 0.0 && tick_attacker[i] >= 0) {
                    ps.last_attacker = tick_attacker[i];
                    ps.last_hit_tick = tick;
                    ps.last_hit_cause = tick_cause[i];
                }
            }
            {
                int toucher = pick_top(i, tick_touch_by[i]);
                if (toucher >= 0) {
                    ps.last_toucher = toucher;
                    ps.last_touch_tick = tick;
                }
            }
            if (ps.slipping && ps.extract_progress > 0.0) {
                ps.extract_progress = 0.0;
            }

            bool off_cliff = !is_on_ground(ps.pos);
            bool hp_zero = ps.hp <= 0.0;
            if (off_cliff || hp_zero) {
                ps.alive = false;
                ps.elim_tick = tick;
                ++ps.deaths;

                // Kill credit: the enemy who last damaged this player (within kill_credit_ticks) or,
                // if more recent, the enemy who last pushed them without damage (within
                // touch_credit_ticks): a clash or bump that sends someone into a pit is a kill.
                bool dmg_ok = (ps.last_attacker >= 0 && (tick - ps.last_hit_tick) <= rules.kill_credit_ticks);
                bool touch_ok = (ps.last_toucher >= 0 && (tick - ps.last_touch_tick) <= rules.touch_credit_ticks);
                int killer = -1;
                if (dmg_ok && touch_ok) {
                    killer = (ps.last_touch_tick > ps.last_hit_tick) ? ps.last_toucher : ps.last_attacker;
                } else if (dmg_ok) {
                    killer = ps.last_attacker;
                } else if (touch_ok) {
                    killer = ps.last_toucher;
                }
                bool credited = killer >= 0;
                if (off_cliff) {
                    ps.elim_cause = credited ? "cliff_ko" : "self_cliff";
                } else if (tick_cause[i] == "wall_crush") {
                    ps.elim_cause = "wall_ko";
                } else if (tick_cause[i] == "wall_bump") {
                    ps.elim_cause = credited ? "slam_ko" : "self_wall";
                } else {
                    ps.elim_cause = "ball_ko";
                }

                if (credited) {
                    ++players[killer].kills;
                } else {
                    ++ps.suicides;
                }

                Event ko;
                ko.tick = tick;
                ko.type = "ko";
                ko.x = ps.pos.x;
                ko.y = ps.pos.y;
                ko.actor = killer;
                ko.target = i;
                ko.cause = ps.elim_cause;
                last_events.push_back(std::move(ko));
            }
        }

        // 4b. Dead-state cleanup, ground/pillar crumble release & ground-embed stall check.
        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) {
                ps.slipping = false;
                ps.slip_timer = 0;
                ps.embed_state = "air";
                ps.extract_progress = 0.0;
                ps.has_embed_pillar = false;
                ps.whip_power_eff = 0.0;
                ps.reel_power_eff = 0.0;
                ps.chain_wrap.clear();
                continue;
            }
            if (ps.embed_state == "ground") {
                if (!is_on_ground(ps.ball_pos)) {
                    ps.embed_state = "air";
                    ps.extract_progress = 0.0;
                    ps.has_embed_pillar = false;
                }
            } else if (ps.embed_state == "pillar") {
                bool still_anchored = false;
                for (const auto& pil : pillars) {
                    if (ps.has_embed_pillar) {
                        if (length(ps.embed_pillar_pos - Vec2{pil.x, pil.y}) < 1e-3) {
                            still_anchored = true;
                            break;
                        }
                    } else if (length(ps.ball_pos - Vec2{pil.x, pil.y}) <= pil.r + rules.ball_radius * 0.85 + 0.05) {
                        still_anchored = true;
                        break;
                    }
                }
                if (!still_anchored) {
                    ps.embed_state = "air";
                    ps.extract_progress = 0.0;
                    ps.has_embed_pillar = false;
                }
            } else if (ps.embed_state == "wall") {
                bool still_anchored = false;
                for (const auto& w : walls) {
                    Vec2 mid = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
                    if (ps.has_embed_pillar) {
                        if (length(ps.embed_pillar_pos - mid) < 1e-3) {
                            still_anchored = true;
                            break;
                        }
                    } else {
                        Vec2 q = closest_on_segment(ps.ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                        if (length(ps.ball_pos - q) <= w.r + rules.ball_radius * 0.85 + 0.05) {
                            still_anchored = true;
                            break;
                        }
                    }
                }
                if (!still_anchored) {
                    ps.embed_state = "air";
                    ps.extract_progress = 0.0;
                    ps.has_embed_pillar = false;
                }
            } else if (ps.embed_state == "air") {
                if (length(ps.ball_pos - ps.pos) >= rules.embed_min_dist &&
                    is_on_ground(ps.ball_pos) &&
                    ps.ball_z <= 0.05 &&
                    ps.ball_z >= -0.05 &&
                    ps.whip_power_eff <= 0.01 &&
                    ps.reel_power_eff <= 0.01 &&
                    length(ps.ball_vel) < rules.ground_embed_speed) {
                    ps.embed_state = "ground";
                    ps.ball_vel = {0.0, 0.0};
                    ps.ball_z = 0.0;
                    ps.ball_vz = 0.0;
                    ps.extract_progress = 0.0;
                    Event ev;
                    ev.tick = tick;
                    ev.type = "ball_embed";
                    ev.x = ps.ball_pos.x;
                    ev.y = ps.ball_pos.y;
                    ev.actor = i;
                    ev.cause = "ground";
                    last_events.push_back(std::move(ev));
                }
            }
        }

        // 5. Quantize state at end of tick for bit-identical determinism.
        arena_radius = quantize(arena_radius);
        for (auto& ps : players) {
            ps.pos.x = quantize(ps.pos.x);
            ps.pos.y = quantize(ps.pos.y);
            ps.vel.x = quantize(ps.vel.x);
            ps.vel.y = quantize(ps.vel.y);
            ps.ball_pos.x = quantize(ps.ball_pos.x);
            ps.ball_pos.y = quantize(ps.ball_pos.y);
            ps.ball_vel.x = quantize(ps.ball_vel.x);
            ps.ball_vel.y = quantize(ps.ball_vel.y);
            if (ps.ball_z > rules.ball_max_z) {
                ps.ball_z = rules.ball_max_z;
                if (ps.ball_vz > 0.0) ps.ball_vz = 0.0;
            }
            ps.ball_z = quantize(ps.ball_z);
            ps.ball_vz = quantize(ps.ball_vz);
            ps.hp = quantize(ps.hp);
            ps.stamina = quantize(ps.stamina);
            ps.stance = quantize(ps.stance);
            ps.extract_progress = quantize(ps.extract_progress);
            if (ps.alive) {
                ChainPath final_path = solve_chain_path(ps.pos, ps.ball_pos, ps.chain_wrap);
                ps.chain_wrap.clear();
                if (final_path.points.size() > 2) {
                    for (size_t wi = 1; wi + 1 < final_path.points.size(); ++wi) {
                        ps.chain_wrap.push_back(
                            {quantize(final_path.points[wi].x), quantize(final_path.points[wi].y)});
                    }
                }
            } else {
                ps.chain_wrap.clear();
            }
        }

        // 6. Check match termination.
        int alive_teams = 0;
        std::vector<int> seen_teams;
        for (const auto& ps : players) {
            if (!ps.alive) continue;
            if (std::find(seen_teams.begin(), seen_teams.end(), ps.team) == seen_teams.end()) {
                seen_teams.push_back(ps.team);
                ++alive_teams;
            }
        }
        if (alive_teams <= 1 || tick >= rules.max_ticks) {
            finished = true;
        }

        // Emit periodic score event (and always on final tick).
        if (finished || (tick % 20 == 0)) {
            Event sc;
            sc.tick = tick;
            sc.type = "score";
            sc.score_values = compute_scores();
            last_events.push_back(std::move(sc));
        }

        return eff;
    }

    chain_json::Value make_observation(int seat) const {
        chain_json::Value::Object o;
        o["tick"] = chain_json::Value::make_int(tick);
        o["seat"] = chain_json::Value::make_int(seat);
        o["arena_radius"] = chain_json::Value::make_number(arena_radius);

        chain_json::Value::Array p_arr;
        for (const auto& pil : pillars) {
            chain_json::Value::Object po;
            po["x"] = chain_json::Value::make_number(pil.x);
            po["y"] = chain_json::Value::make_number(pil.y);
            po["r"] = chain_json::Value::make_number(pil.r);
            p_arr.push_back(chain_json::Value::make_object(std::move(po)));
        }
        o["pillars"] = chain_json::Value::make_array(std::move(p_arr));

        chain_json::Value::Array w_arr;
        for (const auto& w : walls) {
            chain_json::Value::Object wo;
            wo["x1"] = chain_json::Value::make_number(w.x1);
            wo["y1"] = chain_json::Value::make_number(w.y1);
            wo["x2"] = chain_json::Value::make_number(w.x2);
            wo["y2"] = chain_json::Value::make_number(w.y2);
            wo["r"] = chain_json::Value::make_number(w.r);
            w_arr.push_back(chain_json::Value::make_object(std::move(wo)));
        }
        o["walls"] = chain_json::Value::make_array(std::move(w_arr));

        chain_json::Value::Array pf_arr;
        for (const auto& pf : platforms) {
            chain_json::Value::Object pfo;
            pfo["kind"] = chain_json::Value::make_string(pf.kind);
            pfo["role"] = chain_json::Value::make_string(pf.role);
            pfo["x"] = chain_json::Value::make_number(pf.x);
            pfo["y"] = chain_json::Value::make_number(pf.y);
            if (pf.kind == "rect") {
                pfo["hx"] = chain_json::Value::make_number(pf.hx);
                pfo["hy"] = chain_json::Value::make_number(pf.hy);
                pfo["ux"] = chain_json::Value::make_number(pf.ux);
                pfo["uy"] = chain_json::Value::make_number(pf.uy);
            } else {
                pfo["r"] = chain_json::Value::make_number(pf.r);
            }
            pf_arr.push_back(chain_json::Value::make_object(std::move(pfo)));
        }
        o["platforms"] = chain_json::Value::make_array(std::move(pf_arr));

        chain_json::Value::Array pit_arr;
        for (const auto& pit : pits) {
            chain_json::Value::Object pto;
            pto["kind"] = chain_json::Value::make_string(pit.kind);
            pto["x"] = chain_json::Value::make_number(pit.x);
            pto["y"] = chain_json::Value::make_number(pit.y);
            if (pit.kind == "rect") {
                pto["hx"] = chain_json::Value::make_number(pit.hx);
                pto["hy"] = chain_json::Value::make_number(pit.hy);
                pto["ux"] = chain_json::Value::make_number(pit.ux);
                pto["uy"] = chain_json::Value::make_number(pit.uy);
            } else {
                pto["r"] = chain_json::Value::make_number(pit.r);
            }
            pit_arr.push_back(chain_json::Value::make_object(std::move(pto)));
        }
        o["pits"] = chain_json::Value::make_array(std::move(pit_arr));

        chain_json::Value::Array pl_arr;
        chain_json::Value::Array b_arr;
        for (const auto& ps : players) {
            chain_json::Value::Object plo;
            plo["seat"] = chain_json::Value::make_int(ps.seat);
            plo["team"] = chain_json::Value::make_int(ps.team);
            plo["alive"] = chain_json::Value::make_bool(ps.alive);
            plo["x"] = chain_json::Value::make_number(ps.pos.x);
            plo["y"] = chain_json::Value::make_number(ps.pos.y);
            plo["vx"] = chain_json::Value::make_number(ps.vel.x);
            plo["vy"] = chain_json::Value::make_number(ps.vel.y);
            plo["hp"] = chain_json::Value::make_number(ps.hp);
            plo["stamina"] = chain_json::Value::make_number(ps.stamina);
            plo["stance"] = chain_json::Value::make_number(ps.stance);
            plo["slipping"] = chain_json::Value::make_bool(ps.slipping);
            pl_arr.push_back(chain_json::Value::make_object(std::move(plo)));

            chain_json::Value::Object bo;
            bo["owner_seat"] = chain_json::Value::make_int(ps.seat);
            // An eliminated player's ball is gone from play: flagged, and reported at rest.
            bo["alive"] = chain_json::Value::make_bool(ps.alive);
            bo["x"] = chain_json::Value::make_number(ps.ball_pos.x);
            bo["y"] = chain_json::Value::make_number(ps.ball_pos.y);
            bo["z"] = chain_json::Value::make_number(ps.ball_z);
            bo["vx"] = chain_json::Value::make_number(ps.alive ? ps.ball_vel.x : 0.0);
            bo["vy"] = chain_json::Value::make_number(ps.alive ? ps.ball_vel.y : 0.0);
            bo["vz"] = chain_json::Value::make_number(ps.alive ? ps.ball_vz : 0.0);
            bo["embed"] = chain_json::Value::make_string(ps.embed_state);
            bo["extract"] = chain_json::Value::make_number(ps.extract_progress);
            chain_json::Value::Array wr_arr;
            for (const auto& wp : ps.chain_wrap) {
                chain_json::Value::Array pt;
                pt.push_back(chain_json::Value::make_number(wp.x));
                pt.push_back(chain_json::Value::make_number(wp.y));
                wr_arr.push_back(chain_json::Value::make_array(std::move(pt)));
            }
            bo["wrap"] = chain_json::Value::make_array(std::move(wr_arr));
            b_arr.push_back(chain_json::Value::make_object(std::move(bo)));
        }
        o["players"] = chain_json::Value::make_array(std::move(pl_arr));
        o["balls"] = chain_json::Value::make_array(std::move(b_arr));
        return chain_json::Value::make_object(std::move(o));
    }

    chain_json::Value make_frame() const {
        chain_json::Value::Object o;
        o["tick"] = chain_json::Value::make_int(tick);
        o["arena_radius"] = chain_json::Value::make_number(arena_radius);

        chain_json::Value::Array p_arr;
        for (const auto& pil : pillars) {
            chain_json::Value::Object po;
            po["x"] = chain_json::Value::make_number(pil.x);
            po["y"] = chain_json::Value::make_number(pil.y);
            po["r"] = chain_json::Value::make_number(pil.r);
            p_arr.push_back(chain_json::Value::make_object(std::move(po)));
        }
        o["pillars"] = chain_json::Value::make_array(std::move(p_arr));

        chain_json::Value::Array w_arr;
        for (const auto& w : walls) {
            chain_json::Value::Object wo;
            wo["x1"] = chain_json::Value::make_number(w.x1);
            wo["y1"] = chain_json::Value::make_number(w.y1);
            wo["x2"] = chain_json::Value::make_number(w.x2);
            wo["y2"] = chain_json::Value::make_number(w.y2);
            wo["r"] = chain_json::Value::make_number(w.r);
            w_arr.push_back(chain_json::Value::make_object(std::move(wo)));
        }
        o["walls"] = chain_json::Value::make_array(std::move(w_arr));

        chain_json::Value::Array pf_arr;
        for (const auto& pf : platforms) {
            chain_json::Value::Object pfo;
            pfo["kind"] = chain_json::Value::make_string(pf.kind);
            pfo["role"] = chain_json::Value::make_string(pf.role);
            pfo["x"] = chain_json::Value::make_number(pf.x);
            pfo["y"] = chain_json::Value::make_number(pf.y);
            if (pf.kind == "rect") {
                pfo["hx"] = chain_json::Value::make_number(pf.hx);
                pfo["hy"] = chain_json::Value::make_number(pf.hy);
                pfo["ux"] = chain_json::Value::make_number(pf.ux);
                pfo["uy"] = chain_json::Value::make_number(pf.uy);
            } else {
                pfo["r"] = chain_json::Value::make_number(pf.r);
            }
            pf_arr.push_back(chain_json::Value::make_object(std::move(pfo)));
        }
        o["platforms"] = chain_json::Value::make_array(std::move(pf_arr));

        chain_json::Value::Array pit_arr;
        for (const auto& pit : pits) {
            chain_json::Value::Object pto;
            pto["kind"] = chain_json::Value::make_string(pit.kind);
            pto["x"] = chain_json::Value::make_number(pit.x);
            pto["y"] = chain_json::Value::make_number(pit.y);
            if (pit.kind == "rect") {
                pto["hx"] = chain_json::Value::make_number(pit.hx);
                pto["hy"] = chain_json::Value::make_number(pit.hy);
                pto["ux"] = chain_json::Value::make_number(pit.ux);
                pto["uy"] = chain_json::Value::make_number(pit.uy);
            } else {
                pto["r"] = chain_json::Value::make_number(pit.r);
            }
            pit_arr.push_back(chain_json::Value::make_object(std::move(pto)));
        }
        o["pits"] = chain_json::Value::make_array(std::move(pit_arr));

        chain_json::Value::Array pl_arr;
        for (const auto& ps : players) {
            chain_json::Value::Object plo;
            plo["seat"] = chain_json::Value::make_int(ps.seat);
            plo["team"] = chain_json::Value::make_int(ps.team);
            plo["alive"] = chain_json::Value::make_bool(ps.alive);
            plo["x"] = chain_json::Value::make_number(ps.pos.x);
            plo["y"] = chain_json::Value::make_number(ps.pos.y);
            plo["vx"] = chain_json::Value::make_number(ps.vel.x);
            plo["vy"] = chain_json::Value::make_number(ps.vel.y);
            plo["bx"] = chain_json::Value::make_number(ps.ball_pos.x);
            plo["by"] = chain_json::Value::make_number(ps.ball_pos.y);
            plo["bz"] = chain_json::Value::make_number(ps.ball_z);
            plo["bvx"] = chain_json::Value::make_number(ps.ball_vel.x);
            plo["bvy"] = chain_json::Value::make_number(ps.ball_vel.y);
            plo["bvz"] = chain_json::Value::make_number(ps.ball_vz);
            plo["hp"] = chain_json::Value::make_number(ps.hp);
            plo["stamina"] = chain_json::Value::make_number(ps.stamina);
            plo["stance"] = chain_json::Value::make_number(ps.stance);
            plo["slipping"] = chain_json::Value::make_bool(ps.slipping);
            plo["whip"] = chain_json::Value::make_number(quantize(ps.whip_power_eff));
            plo["reel"] = chain_json::Value::make_number(quantize(ps.reel_power_eff));
            plo["embed"] = chain_json::Value::make_string(ps.embed_state);
            plo["extract"] = chain_json::Value::make_number(ps.extract_progress);
            plo["kills"] = chain_json::Value::make_int(ps.kills);
            plo["cause"] = chain_json::Value::make_string(ps.elim_cause);
            if (!ps.chain_wrap.empty()) {
                chain_json::Value::Array wr_arr;
                for (const auto& wp : ps.chain_wrap) {
                    chain_json::Value::Array pt;
                    pt.push_back(chain_json::Value::make_number(wp.x));
                    pt.push_back(chain_json::Value::make_number(wp.y));
                    wr_arr.push_back(chain_json::Value::make_array(std::move(pt)));
                }
                plo["wrap"] = chain_json::Value::make_array(std::move(wr_arr));
            }
            pl_arr.push_back(chain_json::Value::make_object(std::move(plo)));
        }
        o["players"] = chain_json::Value::make_array(std::move(pl_arr));

        chain_json::Value::Array sc_arr;
        for (double s : compute_scores()) {
            sc_arr.push_back(chain_json::Value::make_number(s));
        }
        o["scores"] = chain_json::Value::make_array(std::move(sc_arr));
        return chain_json::Value::make_object(std::move(o));
    }

    chain_json::Value make_result() const {
        const int n = static_cast<int>(players.size());
        auto scores = compute_scores();
        std::vector<int> order(n);
        for (int i = 0; i < n; ++i) order[i] = i;

        // Placement = survival order. The match winner is the last player standing (if the clock
        // runs out with several alive: most HP, then most kills). Scores (fair-share placement +
        // kill bonus) are reported separately and do not decide the winner.
        auto same_place = [&](int a, int b) {
            return players[a].alive == players[b].alive && players[a].elim_tick == players[b].elim_tick &&
                   std::abs(players[a].hp - players[b].hp) <= 1e-6 && players[a].kills == players[b].kills;
        };
        auto cmp_key = [&](int a, int b) {
            if (players[a].alive != players[b].alive) return players[a].alive;
            if (players[a].elim_tick != players[b].elim_tick) return players[a].elim_tick > players[b].elim_tick;
            if (std::abs(players[a].hp - players[b].hp) > 1e-6) return players[a].hp > players[b].hp;
            if (players[a].kills != players[b].kills) return players[a].kills > players[b].kills;
            if (std::abs(scores[a] - scores[b]) > 1e-6) return scores[a] > scores[b];
            return a < b;
        };
        std::sort(order.begin(), order.end(), cmp_key);

        // Draw when the top two cannot be told apart by survival, HP or kills.
        bool is_draw = (n >= 2) && same_place(order[0], order[1]);

        chain_json::Value::Array ranks_arr;
        for (int s : order) ranks_arr.push_back(chain_json::Value::make_int(s));

        chain_json::Value::Object scores_obj;
        for (int i = 0; i < n; ++i) {
            scores_obj[std::to_string(i)] = chain_json::Value::make_number(scores[i]);
        }

        chain_json::Value::Object res;
        res["domain"] = chain_json::Value::make_string("seat");
        res["winner"] = is_draw ? chain_json::Value::make_null() : chain_json::Value::make_int(order[0]);
        res["ranks"] = chain_json::Value::make_array(std::move(ranks_arr));
        res["scores"] = chain_json::Value::make_object(std::move(scores_obj));
        res["tick"] = chain_json::Value::make_int(tick);
        return chain_json::Value::make_object(std::move(res));
    }
};

}  // namespace chain
