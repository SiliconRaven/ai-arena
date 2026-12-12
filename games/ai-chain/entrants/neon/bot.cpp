// AI Chain Arena Championship Bot v6 (C++17, protocol: aae-step-1)
// Second-Half Elite Upgrade:
//   - Zero-allocation exact-physics FastSim (100% parity with referee engine.hpp)
//   - O(1) cached NavField (bridge-aware safety, Chamfer cliff distance, geodesic Dijkstra)
//   - Olympic Hammer-Throw Orbital Swing (PM_HAMMER_ORBIT / PM_ORBIT_SNAP: 18-26 m/s arc strikes!)
//   - Sol Full-Diameter Runway Railgun (PM_SOL_RAILGUN / PM_LOAD_BEHIND: 25-30 m/s railguns!)
//   - Astra Rocket-Boost Recoil Dash (PM_ROCKET_BOOST: 12-15 m/s opening/chase + cocks ball behind!)
//   - Zero-Embed Discipline (PM_PARK_CLOSE < 2.25m + immediate non-stalling extraction!)
//   - Guard-Break Convex Damage Valuation (strongly prefers 20+ m/s bursts over weak 8-dmg pokes)
//   - Trajectory-wide Anti-Wall-Crush Escape, Active Wall-Crush Drive & Immediate Void-Ball Rescue

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace bot {

static constexpr int MAX_P = 4;
static constexpr int MAX_OBS_PIL = 24;
static constexpr int MAX_OBS_WALL = 16;
static constexpr int MAX_PF = 24;
static constexpr int MAX_PIT = 16;
static constexpr int MAX_WRAP = 14;
static constexpr double PI = 3.14159265358979323846;

inline double cpu_time_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) * 1e-6;
}

inline Vec2 rot2(const Vec2& v, double ang) {
    double c = std::cos(ang), s = std::sin(ang);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

enum EmbedKind : uint8_t {
    EMB_AIR = 0,
    EMB_GROUND = 1,
    EMB_PILLAR = 2,
    EMB_WALL = 3,
};

struct FastPlatform {
    bool is_rect = false;
    bool is_bridge = false;
    double x = 0.0, y = 0.0, r = 0.0;
    double hx = 0.0, hy = 0.0, ux = 1.0, uy = 0.0;
};

inline bool fast_point_on_pf(const Vec2& p, const FastPlatform& pf) {
    if (pf.is_rect) {
        double dx = p.x - pf.x;
        double dy = p.y - pf.y;
        double lx = dx * pf.ux + dy * pf.uy;
        double ly = -dx * pf.uy + dy * pf.ux;
        return (std::abs(lx) <= pf.hx + 1e-9) && (std::abs(ly) <= pf.hy + 1e-9);
    }
    double dx = p.x - pf.x;
    double dy = p.y - pf.y;
    double rad = pf.r + 1e-9;
    return dx * dx + dy * dy <= rad * rad;
}

inline double fast_pf_sd(const FastPlatform& pf, const Vec2& p) {
    if (pf.is_rect) {
        double dx = p.x - pf.x;
        double dy = p.y - pf.y;
        double lx = dx * pf.ux + dy * pf.uy;
        double ly = -dx * pf.uy + dy * pf.ux;
        double rx = std::abs(lx) - pf.hx;
        double ry = std::abs(ly) - pf.hy;
        if (rx > 0.0 && ry > 0.0) return -std::sqrt(rx * rx + ry * ry);
        return -std::max(rx, ry);
    }
    return pf.r - length(p - Vec2{pf.x, pf.y});
}

struct SmallVec8 {
    Vec2 data[8];
    int n = 0;
    void clear() { n = 0; }
    void push(const Vec2& v) { if (n < 8) data[n++] = v; }
};

inline void fast_append_arc(const Vec2& c, double R, const Vec2& u_p, const Vec2& u_q, double s,
                            const Vec2& fallback_mid, bool allow_reflex, SmallVec8& out) {
    double dp = clamp_val(dot(u_p, u_q), -1.0, 1.0);
    double cr = cross2(u_p, u_q);
    bool reflex = (cr * (-s) < -1e-6);
    if (!allow_reflex && reflex) { out.push(c + u_q * R); return; }
    if (!reflex && dp > 0.9998) { out.push(c + normalize(u_p + u_q, u_p) * R); return; }
    Vec2 sum = u_p + u_q;
    Vec2 u_mid = (len2(sum) < 1e-10) ? normalize(fallback_mid, {1.0, 0.0})
                                     : normalize(sum) * (reflex ? -1.0 : 1.0);
    double c_half = dot(u_p, u_mid);
    if (!reflex && c_half >= 0.7071) { out.push(c + u_mid * (R / c_half)); return; }
    if (!reflex) {
        Vec2 u1 = normalize(u_p + u_mid, u_p);
        double c1 = std::max(0.7071, dot(u_p, u1));
        Vec2 u2 = normalize(u_q + u_mid, u_q);
        double c2 = std::max(0.7071, dot(u_q, u2));
        out.push(c + u1 * (R / c1));
        out.push(c + u2 * (R / c2));
        return;
    }
    auto emit_sub = [&](const Vec2& ua, const Vec2& ub) {
        Vec2 um = normalize(ua + ub, ua);
        double ch = dot(ua, um);
        if (ch >= 0.7071) {
            out.push(c + um * (R / ch));
        } else {
            Vec2 ua1 = normalize(ua + um, ua);
            double ca1 = std::max(0.7071, dot(ua, ua1));
            Vec2 ub1 = normalize(ub + um, ub);
            double cb1 = std::max(0.7071, dot(ub, ub1));
            out.push(c + ua1 * (R / ca1));
            out.push(c + ub1 * (R / cb1));
        }
    };
    emit_sub(u_p, u_mid);
    emit_sub(u_mid, u_q);
}

inline void fast_build_wrap_side(const Vec2& P, const Vec2& Q, const Vec2& U, const Vec2& V,
                                 bool is_seg, double R, double s, SmallVec8& out) {
    out.clear();
    Vec2 dir_pq = normalize(Q - P, {1.0, 0.0});
    Vec2 side_nrm = (s > 0.0) ? Vec2{-dir_pq.y, dir_pq.x} : Vec2{dir_pq.y, -dir_pq.x};
    if (!is_seg) {
        Vec2 u_p = circle_tangent_normal(P, U, R, s);
        Vec2 u_q = circle_tangent_normal(Q, U, R, -s);
        fast_append_arc(U, R, u_p, u_q, s, side_nrm, true, out);
        return;
    }
    Vec2 up_u = circle_tangent_normal(P, U, R, s);
    Vec2 up_v = circle_tangent_normal(P, V, R, s);
    bool p_picks_v = (cross2(U + up_u * R - P, V + up_v * R - P) * s > 0.0);
    Vec2 c_p = p_picks_v ? V : U;
    Vec2 u_p = p_picks_v ? up_v : up_u;

    Vec2 uq_u = circle_tangent_normal(Q, U, R, -s);
    Vec2 uq_v = circle_tangent_normal(Q, V, R, -s);
    bool q_picks_v = (cross2(U + uq_u * R - Q, V + uq_v * R - Q) * (-s) > 0.0);
    Vec2 c_q = q_picks_v ? V : U;
    Vec2 u_q = q_picks_v ? uq_v : uq_u;

    if (p_picks_v == q_picks_v) {
        Vec2 other = p_picks_v ? U : V;
        Vec2 out_dir = normalize(c_p - other, side_nrm);
        fast_append_arc(c_p, R, u_p, u_q, s, out_dir, true, out);
    } else {
        Vec2 edge_dir = normalize(c_q - c_p, {1.0, 0.0});
        Vec2 flat_nrm = Vec2{-edge_dir.y, edge_dir.x} * s;
        fast_append_arc(c_p, R, u_p, flat_nrm, s, flat_nrm, false, out);
        fast_append_arc(c_q, R, flat_nrm, u_q, s, flat_nrm, false, out);
    }
}

struct FastWrap {
    Vec2 pts[MAX_WRAP];
    int count = 0;
};

struct FastChainPath {
    Vec2 pts[MAX_WRAP + 2];
    int count = 0;
    double total_length = 0.0;
};

struct FastPlayer {
    int seat = 0;
    int team = 0;
    bool alive = false;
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
    EmbedKind embed = EMB_AIR;
    double extract_progress = 0.0;
    Vec2 embed_anchor = {0.0, 0.0};
    bool has_embed_anchor = false;
    FastWrap wrap;

    int last_attacker = -1;
    int last_hit_tick = -9999;
    int last_toucher = -1;
    int last_touch_tick = -9999;
    int elim_tick = -1;
    int kills = 0;
};

struct FastArena {
    double arena_radius = 14.0;
    int n_pf = 0;
    int n_pit = 0;
    int n_pil = 0;
    int n_wall = 0;
    bool has_bridges = false;
    FastPlatform platforms[MAX_PF];
    FastPlatform pits[MAX_PIT];
    Pillar pillars[MAX_OBS_PIL];
    Wall walls[MAX_OBS_WALL];

    bool in_any_pit(const Vec2& p) const {
        for (int i = 0; i < n_pit; ++i) {
            if (fast_pf_sd(pits[i], p) >= 0.0) return true;
        }
        return false;
    }

    bool is_on_bridge(const Vec2& p) const {
        if (!has_bridges) return false;
        for (int i = 0; i < n_pf; ++i) {
            if (platforms[i].is_bridge && fast_point_on_pf(p, platforms[i])) return true;
        }
        return false;
    }

    bool is_on_static_ground(const Vec2& p) const {
        if (n_pf > 0) {
            bool on_island = false;
            for (int i = 0; i < n_pf; ++i) {
                if (!fast_point_on_pf(p, platforms[i])) continue;
                if (platforms[i].is_bridge) return true;
                on_island = true;
            }
            return on_island && !in_any_pit(p);
        }
        return !in_any_pit(p);
    }

    bool is_on_ground(const Vec2& p) const {
        if (len2(p) > arena_radius * arena_radius) return false;
        return is_on_static_ground(p);
    }

    bool is_on_ground_at_r(const Vec2& p, double rad) const {
        if (len2(p) > rad * rad) return false;
        return is_on_static_ground(p);
    }

    double ground_margin(const Vec2& p) const {
        double m_outer = arena_radius - length(p);
        double m_pit_safe = 1e9;
        for (int i = 0; i < n_pit; ++i) {
            m_pit_safe = std::min(m_pit_safe, -fast_pf_sd(pits[i], p));
        }
        if (n_pf > 0) {
            double m_island = -1e9;
            double m_bridge = -1e9;
            for (int i = 0; i < n_pf; ++i) {
                double sd = fast_pf_sd(platforms[i], p);
                if (platforms[i].is_bridge) m_bridge = std::max(m_bridge, sd);
                else m_island = std::max(m_island, sd);
            }
            double m_ground = std::max(m_bridge, std::min(m_island, m_pit_safe));
            return std::min(m_outer, m_ground);
        }
        return std::min(m_outer, m_pit_safe);
    }

    double obstacle_clearance(const Vec2& p, double rad) const {
        double best = 1e9;
        for (int i = 0; i < n_pil; ++i) {
            best = std::min(best, length(p - Vec2{pillars[i].x, pillars[i].y}) - (pillars[i].r + rad));
        }
        for (int i = 0; i < n_wall; ++i) {
            Vec2 q = closest_on_segment(p, {walls[i].x1, walls[i].y1}, {walls[i].x2, walls[i].y2});
            best = std::min(best, length(p - q) - (walls[i].r + rad));
        }
        return best;
    }

    double nearest_obstacle_info(const Vec2& p, Vec2& out_obs_pt, double& out_obs_r) const {
        double best = 1e9;
        out_obs_pt = {0.0, 0.0};
        out_obs_r = 0.0;
        for (int i = 0; i < n_pil; ++i) {
            Vec2 c{pillars[i].x, pillars[i].y};
            double d = length(p - c) - pillars[i].r;
            if (d < best) { best = d; out_obs_pt = c; out_obs_r = pillars[i].r; }
        }
        for (int i = 0; i < n_wall; ++i) {
            Vec2 q = closest_on_segment(p, {walls[i].x1, walls[i].y1}, {walls[i].x2, walls[i].y2});
            double d = length(p - q) - walls[i].r;
            if (d < best) { best = d; out_obs_pt = q; out_obs_r = walls[i].r; }
        }
        return best;
    }

    double segment_penetration(const Vec2& P, const Vec2& Q, int skip_kind, int skip_idx,
                               int& hit_kind, int& hit_idx) const {
        double best_pen = 0.0;
        hit_kind = 0;
        hit_idx = -1;
        double minx = std::min(P.x, Q.x), maxx = std::max(P.x, Q.x);
        double miny = std::min(P.y, Q.y), maxy = std::max(P.y, Q.y);

        auto ep_in = [](const Vec2& pt, const Vec2& U, const Vec2& V, bool is_seg, double r_eff) -> bool {
            Vec2 q = is_seg ? closest_on_segment(pt, U, V) : U;
            double rr = r_eff + 1e-4;
            return len2(pt - q) <= rr * rr;
        };
        for (int pi = 0; pi < n_pil; ++pi) {
            if (skip_kind == 1 && skip_idx == pi) continue;
            double r_eff = pillars[pi].r + kChainWrapClearance;
            if (pillars[pi].x + r_eff < minx || pillars[pi].x - r_eff > maxx ||
                pillars[pi].y + r_eff < miny || pillars[pi].y - r_eff > maxy) continue;
            Vec2 c{pillars[pi].x, pillars[pi].y};
            if (ep_in(P, c, c, false, r_eff) || ep_in(Q, c, c, false, r_eff)) continue;
            Vec2 q = closest_on_segment(c, P, Q);
            double d2 = len2(c - q);
            if (d2 < r_eff * r_eff) {
                double pen = r_eff - std::sqrt(d2);
                if (pen > 1e-4 && pen > best_pen) {
                    best_pen = pen;
                    hit_kind = 1;
                    hit_idx = pi;
                }
            }
        }
        for (int wi = 0; wi < n_wall; ++wi) {
            if (skip_kind == 2 && skip_idx == wi) continue;
            const auto& w = walls[wi];
            double r_eff = w.r + kChainWrapClearance;
            if (std::max(w.x1, w.x2) + r_eff < minx || std::min(w.x1, w.x2) - r_eff > maxx ||
                std::max(w.y1, w.y2) + r_eff < miny || std::min(w.y1, w.y2) - r_eff > maxy) continue;
            Vec2 u{w.x1, w.y1};
            Vec2 v{w.x2, w.y2};
            bool is_seg = len2(v - u) > 1e-12;
            if (ep_in(P, u, v, is_seg, r_eff) || ep_in(Q, u, v, is_seg, r_eff)) continue;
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
    }

    FastChainPath solve_chain_path(const Vec2& A, const Vec2& B, const FastWrap& prev_wrap) const {
        FastChainPath res;
        res.pts[0] = A;
        res.pts[1] = B;
        res.count = 2;
        double ab_len = length(B - A);
        if ((n_pil == 0 && n_wall == 0) || ab_len < 1e-6) {
            res.total_length = ab_len;
            return res;
        }
        int hk0 = 0, hi0 = -1;
        double pen0 = segment_penetration(A, B, 0, -1, hk0, hi0);
        if (pen0 <= 1e-4) {
            res.total_length = ab_len;
            return res;
        }

        bool has_prev = prev_wrap.count > 0;
        Vec2 prev_mid{0.0, 0.0};
        if (has_prev) {
            for (int i = 0; i < prev_wrap.count; ++i) prev_mid += prev_wrap.pts[i];
            prev_mid = prev_mid / static_cast<double>(prev_wrap.count);
        }

        Vec2 pbuf[24];
        int pcnt = 2;
        pbuf[0] = A;
        pbuf[1] = B;
        SmallVec8 cand_pos, cand_neg;

        for (int iter = 0; iter < 3; ++iter) {
            int best_seg = -1, best_kind = 0, best_idx = -1;
            double best_pen = 0.0;
            for (int si = 0; si + 1 < pcnt; ++si) {
                int hk = 0, hi = -1;
                double pen = (iter == 0 && si == 0)
                                 ? pen0
                                 : segment_penetration(pbuf[si], pbuf[si + 1], 0, -1, hk, hi);
                if (iter == 0 && si == 0) { hk = hk0; hi = hi0; }
                if (pen > best_pen) {
                    best_pen = pen;
                    best_seg = si;
                    best_kind = hk;
                    best_idx = hi;
                }
            }
            if (best_seg < 0) break;

            Vec2 P = pbuf[best_seg];
            Vec2 Q = pbuf[best_seg + 1];
            Vec2 U, V;
            bool is_seg = false;
            double R_wrap = 0.0;
            if (best_kind == 1) {
                U = V = {pillars[best_idx].x, pillars[best_idx].y};
                is_seg = false;
                R_wrap = pillars[best_idx].r + kChainWrapSurfacePad;
            } else {
                const auto& w = walls[best_idx];
                U = {w.x1, w.y1};
                V = {w.x2, w.y2};
                is_seg = len2(V - U) > 1e-12;
                R_wrap = w.r + kChainWrapSurfacePad;
            }

            fast_build_wrap_side(P, Q, U, V, is_seg, R_wrap, 1.0, cand_pos);
            fast_build_wrap_side(P, Q, U, V, is_seg, R_wrap, -1.0, cand_neg);

            auto eval_cand = [&](const SmallVec8& cand, Vec2& out_mid) -> double {
                if (cand.n == 0) return 1e9;
                double L = 0.0, pen_cost = 0.0;
                Vec2 prev = P, sum{0.0, 0.0};
                for (int ci = 0; ci < cand.n; ++ci) {
                    const Vec2& wp = cand.data[ci];
                    L += length(wp - prev);
                    int hk = 0, hi = -1;
                    if (segment_penetration(prev, wp, best_kind, best_idx, hk, hi) > 1e-4) pen_cost += 1.25;
                    prev = wp;
                    sum += wp;
                }
                L += length(Q - prev);
                int hk = 0, hi = -1;
                if (segment_penetration(prev, Q, best_kind, best_idx, hk, hi) > 1e-4) pen_cost += 1.25;
                out_mid = sum / static_cast<double>(cand.n);
                return L + pen_cost;
            };

            Vec2 mid_pos{0.0, 0.0}, mid_neg{0.0, 0.0};
            double sp = eval_cand(cand_pos, mid_pos);
            double sn = eval_cand(cand_neg, mid_neg);
            if (has_prev) {
                double dp = length(mid_pos - prev_mid);
                double dn = length(mid_neg - prev_mid);
                if (dp < dn - 0.1) sp -= 0.65;
                else if (dn < dp - 0.1) sn -= 0.65;
            }
            const SmallVec8& chosen = (sp <= sn) ? cand_pos : cand_neg;
            int add_n = chosen.n;
            if (add_n == 0 || pcnt + add_n > 24) break;
            for (int k = pcnt - 1; k >= best_seg + 1; --k) pbuf[k + add_n] = pbuf[k];
            for (int k = 0; k < add_n; ++k) pbuf[best_seg + 1 + k] = chosen.data[k];
            pcnt += add_n;
        }

        bool pruned = true;
        while (pruned && pcnt > 2) {
            pruned = false;
            for (int k = 1; k + 1 < pcnt; ++k) {
                bool rem = (length(pbuf[k] - pbuf[k - 1]) < 1e-4 || length(pbuf[k + 1] - pbuf[k]) < 1e-4);
                if (!rem) {
                    int hk = 0, hi = -1;
                    if (segment_penetration(pbuf[k - 1], pbuf[k + 1], 0, -1, hk, hi) <= 1e-4) rem = true;
                }
                if (rem) {
                    for (int j = k; j + 1 < pcnt; ++j) pbuf[j] = pbuf[j + 1];
                    --pcnt;
                    pruned = true;
                    break;
                }
            }
        }

        res.count = std::min(pcnt, MAX_WRAP + 2);
        for (int k = 0; k < res.count; ++k) res.pts[k] = pbuf[k];
        if (pcnt > MAX_WRAP + 2) res.pts[res.count - 1] = B;
        double total = 0.0;
        for (int k = 0; k + 1 < res.count; ++k) total += length(res.pts[k + 1] - res.pts[k]);
        res.total_length = total;
        return res;
    }
};

struct StepStats {
    double dmg_taken = 0.0;
    double dmg_dealt[MAX_P] = {0.0, 0.0, 0.0, 0.0};
    double max_single_hit[MAX_P] = {0.0, 0.0, 0.0, 0.0};
    bool touch_dealt[MAX_P] = {false, false, false, false};
    bool clash_with[MAX_P] = {false, false, false, false};
    bool extract_interrupted[MAX_P] = {false, false, false, false};
    bool enemy_killed_by_me[MAX_P] = {false, false, false, false};
    bool enemy_died[MAX_P] = {false, false, false, false};
    bool me_died = false;
    bool me_self_cliff = false;
    bool me_wall_crushed = false;
    bool me_new_embed = false;
    double min_me_margin = 1e9;
    bool min_margin_on_bridge = false;
    double min_ball_z_void = 1e9;
    int ball_void_ticks = 0;
    int embed_ticks = 0;
    double max_wall_risk = 0.0;
};

struct FastSim {
    int n = 0;
    int tick = 0;
    FastArena arena;
    FastPlayer players[MAX_P];
    int hit_cooldowns[MAX_P][MAX_P];

    void clear_cooldowns() {
        for (int i = 0; i < MAX_P; ++i)
            for (int j = 0; j < MAX_P; ++j)
                hit_cooldowns[i][j] = 0;
    }

    void step(const Action raw_actions[MAX_P], const Rules& rules, int my_seat, StepStats* stats) {
        ++tick;
        const double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
        const int substeps = std::max(1, rules.physics_substeps);
        const double sdt = dt / static_cast<double>(substeps);

        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j)
                if (hit_cooldowns[i][j] > 0) --hit_cooldowns[i][j];

        Action eff[MAX_P];
        Vec2 pull_impulse[MAX_P];
        for (int i = 0; i < n; ++i) pull_impulse[i] = {0.0, 0.0};

        const double m_p = std::max(0.1, rules.player_mass + 0.5 * rules.chain_mass);
        const double m_b = std::max(0.1, rules.ball_mass + 0.5 * rules.chain_mass);

        // 1. Actions, stamina, whip, reel, extract, grapple
        for (int i = 0; i < n; ++i) {
            FastPlayer& ps = players[i];
            if (!ps.alive) {
                ps.whip_power_eff = 0.0;
                ps.reel_power_eff = 0.0;
                ps.wrap.count = 0;
                continue;
            }
            Action act = Action::sanitized(raw_actions[i]);
            eff[i] = act;
            double max_ds = std::max(0.0, rules.stance_change_rate_per_sec) * dt;
            ps.stance = clamp_val(ps.stance + clamp_val(act.stance - ps.stance, -max_ds, max_ds), 0.0, 1.0);

            double wdir_len = std::sqrt(act.whip_x * act.whip_x + act.whip_y * act.whip_y);
            double desired_whip =
                (ps.embed == EMB_AIR && wdir_len > 1e-6 && act.whip_power > 0.01) ? act.whip_power : 0.0;
            bool blocked_braced_extract =
                (ps.embed != EMB_AIR && ps.stance >= rules.extract_stance_min && ps.slipping);
            double desired_reel = (!blocked_braced_extract && act.reel_power > 0.01) ? act.reel_power : 0.0;

            double whip_cost = rules.whip_stamina_cost_per_sec * dt * desired_whip;
            double reel_cost = rules.reel_stamina_cost_per_sec * dt * desired_reel;
            double total_cost = whip_cost + reel_cost;

            double eff_whip = 0.0, eff_reel = 0.0;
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

            if (ps.embed == EMB_AIR) {
                ps.extract_progress = 0.0;
                if (eff_whip > 1e-6) {
                    Vec2 wdir = {act.whip_x / wdir_len, act.whip_y / wdir_len};
                    double impulse = rules.whip_max_impulse * eff_whip * dt;
                    ps.ball_vel += wdir * (impulse / m_b);
                    ps.vel -= wdir * (impulse / m_p);
                    pull_impulse[i] -= wdir * impulse;
                    double lift_scale = (ps.ball_z <= rules.ball_max_z - 0.45)
                                            ? 1.0
                                            : clamp_val((rules.ball_max_z - ps.ball_z) / 0.45, 0.0, 1.0);
                    ps.ball_vz += rules.whip_lift_accel * eff_whip * dt * lift_scale;
                }
                if (eff_reel > 1e-6) {
                    FastChainPath cpath = arena.solve_chain_path(ps.pos, ps.ball_pos, ps.wrap);
                    ps.wrap.count = std::max(0, cpath.count - 2);
                    for (int k = 0; k < ps.wrap.count; ++k) ps.wrap.pts[k] = cpath.pts[k + 1];
                    double dz = rules.ball_hand_z - ps.ball_z;
                    double L_3d = std::hypot(cpath.total_length, dz);
                    if (L_3d > 0.25) {
                        double h_ratio = cpath.total_length / L_3d;
                        double z_ratio = dz / L_3d;
                        Vec2 dir_p = (cpath.total_length > 1e-6)
                                         ? normalize(cpath.pts[1] - ps.pos, {1.0, 0.0})
                                         : Vec2{0.0, 0.0};
                        Vec2 dir_b = (cpath.total_length > 1e-6)
                                         ? normalize(cpath.pts[cpath.count - 2] - ps.ball_pos, -dir_p)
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
                        double dur = std::max(1e-6, rules.extract_duration_sec);
                        ps.extract_progress = std::min(1.0, ps.extract_progress + (eff_reel * dt) / dur);
                        if (ps.extract_progress >= 1.0 - 1e-9) {
                            FastChainPath cpath = arena.solve_chain_path(ps.pos, ps.ball_pos, ps.wrap);
                            ps.wrap.count = std::max(0, cpath.count - 2);
                            for (int k = 0; k < ps.wrap.count; ++k) ps.wrap.pts[k] = cpath.pts[k + 1];
                            ps.embed = EMB_AIR;
                            ps.extract_progress = 0.0;
                            ps.has_embed_anchor = false;
                            Vec2 pop_dir = normalize(cpath.pts[cpath.count - 2] - ps.ball_pos, {1.0, 0.0});
                            ps.ball_vel = pop_dir * rules.extract_pop_speed;
                            ps.ball_z = std::max(ps.ball_z, 0.35);
                            ps.ball_vz = 5.2;
                        }
                    } else {
                        ps.extract_progress = 0.0;
                        FastChainPath cpath = arena.solve_chain_path(ps.pos, ps.ball_pos, ps.wrap);
                        ps.wrap.count = std::max(0, cpath.count - 2);
                        for (int k = 0; k < ps.wrap.count; ++k) ps.wrap.pts[k] = cpath.pts[k + 1];
                        if (cpath.total_length > 0.25) {
                            Vec2 dir_p = normalize(cpath.pts[1] - ps.pos, {1.0, 0.0});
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

        double tick_damage[MAX_P] = {};
        int tick_attacker[MAX_P] = {-1, -1, -1, -1};
        uint8_t tick_cause_rank[MAX_P] = {};
        bool tick_hit_slip[MAX_P] = {};
        int tick_hit_interrupt[MAX_P] = {-1, -1, -1, -1};
        bool tick_wall_crushed[MAX_P] = {};
        double tick_dmg_by[MAX_P][MAX_P] = {};
        double tick_touch_by[MAX_P][MAX_P] = {};

        auto pick_top = [&](const double by[MAX_P]) -> int {
            double best = 0.0;
            int best_idx = -1;
            for (int a = 0; a < n; ++a) {
                if (by[a] > best + 1e-9) { best = by[a]; best_idx = a; }
            }
            return best_idx;
        };
        auto record_damage = [&](int victim, int attacker, double dmg, uint8_t rank) {
            if (dmg <= 0.0 || !players[victim].alive) return;
            tick_damage[victim] += dmg;
            if (attacker >= 0 && attacker != victim) {
                tick_dmg_by[victim][attacker] += dmg;
                tick_attacker[victim] = pick_top(tick_dmg_by[victim]);
            }
            if (rank > tick_cause_rank[victim]) tick_cause_rank[victim] = rank;
        };
        auto record_touch = [&](int victim, int toucher, double imp) {
            if (imp <= 0.0 || victim == toucher || !players[victim].alive) return;
            if (players[victim].team == players[toucher].team) return;
            tick_touch_by[victim][toucher] += imp;
        };

        // 2. Substeps
        for (int sub = 0; sub < substeps; ++sub) {
            for (int i = 0; i < n; ++i) {
                FastPlayer& ps = players[i];
                if (!ps.alive) continue;

                Vec2 mdir = {eff[i].move_x, eff[i].move_y};
                double accel = ps.slipping
                                   ? (rules.move_accel_braced * 0.65)
                                   : lerp(rules.move_accel_light, rules.move_accel_braced, ps.stance);
                if (ps.embed != EMB_AIR && ps.extract_progress > 0.0) accel *= rules.extract_move_scale;
                ps.vel += mdir * (accel * sdt);
                double sub_drag = ps.slipping ? rules.slip_drag : lerp(rules.ground_drag_light, rules.ground_drag_braced, ps.stance);
                ps.vel = ps.vel * std::max(0.0, 1.0 - sub_drag * sdt);
                ps.pos += ps.vel * sdt;

                bool ball_over_ground = true;
                if (ps.embed == EMB_AIR) {
                    ps.ball_pos += ps.ball_vel * sdt;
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
                    ball_over_ground = arena.is_on_ground(ps.ball_pos);
                    if (ball_over_ground) {
                        if (ps.ball_z < -0.30) {
                            if (ps.reel_power_eff > 0.1) {
                                ps.ball_z = std::min(0.0, ps.ball_z + 4.2 * sdt);
                                ps.ball_vz = std::max(ps.ball_vz, 4.2);
                            }
                        } else if (ps.ball_z <= 0.0) {
                            ps.ball_z = 0.0;
                            if (ps.ball_vz < -3.0) ps.ball_vz = -ps.ball_vz * 0.20;
                            else ps.ball_vz = 0.0;
                        }
                        double bdrag = (ps.ball_z <= 0.04 && ps.ball_z >= -0.30) ? rules.ball_ground_drag : rules.ball_air_drag;
                        ps.ball_vel = ps.ball_vel * std::max(0.0, 1.0 - bdrag * sdt);
                    } else {
                        ps.ball_vel = ps.ball_vel * std::max(0.0, 1.0 - rules.ball_air_drag * sdt);
                        ps.ball_vz *= std::max(0.0, 1.0 - 0.15 * sdt);
                        if (stats && i == my_seat && ps.ball_z < stats->min_ball_z_void) {
                            stats->min_ball_z_void = ps.ball_z;
                        }
                    }
                } else {
                    ps.ball_vel = {0.0, 0.0};
                    ps.ball_vz = 0.0;
                    if (ps.embed == EMB_GROUND) ps.ball_z = 0.0;
                    else ps.ball_z = clamp_val(ps.ball_z, 0.35, 1.25);
                }

                FastChainPath cpath = arena.solve_chain_path(ps.pos, ps.ball_pos, ps.wrap);
                ps.wrap.count = std::max(0, cpath.count - 2);
                for (int k = 0; k < ps.wrap.count; ++k) ps.wrap.pts[k] = cpath.pts[k + 1];
                double L_h = cpath.total_length;
                double dz_c = ps.ball_z - rules.ball_hand_z;
                double L_3d = std::hypot(L_h, dz_c);

                if (ps.embed == EMB_AIR && ((!ball_over_ground && ps.ball_z < -0.15) || ps.ball_z < -0.30)) {
                    double hang_frac = clamp_val((-ps.ball_z - 0.15) / 1.15, 0.0, 1.0);
                    double taut_scale = (L_3d >= rules.chain_length - 0.20) ? 1.0 : 0.45;
                    double f_hang = (rules.ball_mass + 0.65 * rules.chain_mass) * rules.gravity * hang_frac * taut_scale;
                    Vec2 dir_p = (L_h > 1e-4) ? normalize(cpath.pts[1] - ps.pos, {1.0, 0.0})
                                              : normalize(ps.ball_pos - ps.pos, {1.0, 0.0});
                    double j_hang = f_hang * sdt;
                    ps.vel += dir_p * (j_hang / m_p);
                    pull_impulse[i] += dir_p * j_hang;
                }

                if (L_3d > rules.chain_length && L_3d > 1e-9) {
                    double excess = L_3d - rules.chain_length;
                    double h_ratio = L_h / L_3d;
                    double z_ratio = dz_c / L_3d;
                    Vec2 dir_p = (L_h > 1e-6) ? normalize(cpath.pts[1] - ps.pos, {1.0, 0.0}) : Vec2{0.0, 0.0};
                    Vec2 dir_b = (L_h > 1e-6) ? normalize(cpath.pts[cpath.count - 2] - ps.ball_pos, -dir_p) : Vec2{0.0, 0.0};
                    if (ps.embed != EMB_AIR) {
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

            Vec2 body_dpos[MAX_P] = {};
            Vec2 body_dvel[MAX_P] = {};
            Vec2 ball_dpos[MAX_P] = {};
            Vec2 ball_dvel[MAX_P] = {};
            bool sub_hit_slip[MAX_P] = {};
            EmbedKind sub_embed_kind[MAX_P] = {};
            Vec2 sub_embed_ball_pos[MAX_P] = {};
            Vec2 sub_embed_anchor[MAX_P] = {};

            // Pass 1: Body vs Pillar & Wall
            auto collide_body_obs = [&](int i, const Vec2& obs_pt, double obs_r) {
                Vec2 d = players[i].pos - obs_pt;
                double min_d = rules.player_radius + obs_r;
                double d2 = len2(d);
                if (d2 < min_d * min_d) {
                    double dist = std::sqrt(d2);
                    Vec2 nrm = (dist > 1e-9) ? (d / dist) : Vec2{1.0, 0.0};
                    body_dpos[i] += nrm * (min_d - dist);
                    double vn = dot(players[i].vel, nrm);
                    if (vn < 0.0) {
                        double impact = -vn;
                        body_dvel[i] -= nrm * ((1.0 + rules.wall_restitution) * vn);
                        if (impact >= rules.wall_min_speed && !tick_wall_crushed[i]) {
                            int atk = -1;
                            if (tick_attacker[i] >= 0) atk = tick_attacker[i];
                            else if (players[i].last_attacker >= 0 &&
                                     (tick - players[i].last_hit_tick) <= rules.wall_smash_window_ticks) {
                                atk = players[i].last_attacker;
                            }
                            bool direct_crush = false;
                            if (rules.wall_smash_instant_kill && atk >= 0 && atk < n && players[atk].alive &&
                                players[atk].embed == EMB_AIR && players[atk].ball_z >= -0.65) {
                                Vec2 btb = players[atk].ball_pos - players[i].pos;
                                double b_to_body = length(btb);
                                double crush_reach = rules.ball_radius + rules.player_radius + rules.wall_crush_margin;
                                double ball_push = dot(players[atk].ball_vel, nrm * -1.0);
                                if (b_to_body <= crush_reach &&
                                    dot(normalize(btb, nrm), nrm) >= 0.2 &&
                                    ball_push >= rules.wall_crush_ball_speed) {
                                    direct_crush = true;
                                }
                            }
                            double dmg = direct_crush ? rules.max_hp : (impact - rules.wall_min_speed) * rules.wall_damage_scale;
                            record_damage(i, direct_crush ? atk : -1, dmg, direct_crush ? 3 : 1);
                            if (direct_crush) {
                                tick_wall_crushed[i] = true;
                                if (stats && i == my_seat) stats->me_wall_crushed = true;
                            }
                        }
                    }
                }
            };
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (int pi = 0; pi < arena.n_pil; ++pi) {
                    collide_body_obs(i, {arena.pillars[pi].x, arena.pillars[pi].y}, arena.pillars[pi].r);
                }
                for (int wi = 0; wi < arena.n_wall; ++wi) {
                    const auto& w = arena.walls[wi];
                    Vec2 q = closest_on_segment(players[i].pos, {w.x1, w.y1}, {w.x2, w.y2});
                    collide_body_obs(i, q, w.r);
                }
            }

            // Pass 2: Ball vs Pillar & Wall
            auto collide_ball_obs = [&](int i, const Vec2& obs_pt, double obs_r, const Vec2& anchor, EmbedKind kind) {
                if (sub_embed_kind[i] != EMB_AIR) return;
                Vec2 bd = players[i].ball_pos - obs_pt;
                double bmin = rules.ball_radius + obs_r;
                double bd2 = len2(bd);
                if (bd2 < bmin * bmin) {
                    double bdist = std::sqrt(bd2);
                    Vec2 nrm = (bdist > 1e-9) ? (bd / bdist) : Vec2{1.0, 0.0};
                    double vn = dot(players[i].ball_vel, nrm);
                    if (vn < 0.0 && (-vn) >= rules.pillar_embed_speed) {
                        sub_embed_kind[i] = kind;
                        sub_embed_anchor[i] = anchor;
                        sub_embed_ball_pos[i] = obs_pt + nrm * (obs_r + rules.ball_radius * 0.85);
                        ball_dpos[i] = {0.0, 0.0};
                        ball_dvel[i] = {0.0, 0.0};
                    } else {
                        ball_dpos[i] += nrm * (bmin - bdist);
                        if (vn < 0.0) ball_dvel[i] -= nrm * (1.85 * vn);
                    }
                }
            };
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive || players[i].embed != EMB_AIR || players[i].ball_z < -0.55) continue;
                if (players[i].ball_z < -0.30 && arena.is_on_ground(players[i].ball_pos)) continue;
                for (int pi = 0; pi < arena.n_pil; ++pi) {
                    if (sub_embed_kind[i] != EMB_AIR) break;
                    Vec2 c{arena.pillars[pi].x, arena.pillars[pi].y};
                    collide_ball_obs(i, c, arena.pillars[pi].r, c, EMB_PILLAR);
                }
                for (int wi = 0; wi < arena.n_wall; ++wi) {
                    if (sub_embed_kind[i] != EMB_AIR) break;
                    const auto& w = arena.walls[wi];
                    Vec2 q = closest_on_segment(players[i].ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                    Vec2 mid = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
                    collide_ball_obs(i, q, w.r, mid, EMB_WALL);
                }
            }

            // Pass 3: Ball i vs Body j
            struct PendingSand { int atk, vic; Vec2 nrm; };
            PendingSand sands[MAX_P * MAX_P];
            int n_sands = 0;
            Vec2 sub_raw_kb_vec[MAX_P] = {};
            bool sub_had_valid_hit[MAX_P] = {};

            for (int i = 0; i < n; ++i) {
                if (!players[i].alive || players[i].embed != EMB_AIR || players[i].ball_z < -0.65) continue;
                if (players[i].ball_z < -0.30 && arena.is_on_ground(players[i].ball_pos)) continue;
                for (int j = 0; j < n; ++j) {
                    if (i == j || !players[j].alive) continue;
                    if (!rules.friendly_fire && players[i].team == players[j].team) continue;
                    Vec2 d = players[j].pos - players[i].ball_pos;
                    double min_d = rules.ball_radius + rules.player_radius;
                    double d2 = len2(d);
                    if (d2 < min_d * min_d) {
                        double dist = std::sqrt(d2);
                        Vec2 nrm = (dist > 1e-9) ? (d / dist) : Vec2{1.0, 0.0};
                        double overlap = min_d - dist;
                        body_dpos[j] += nrm * (overlap * 0.6);
                        ball_dpos[i] -= nrm * (overlap * 0.4);
                        double v_rel = dot(players[i].ball_vel - players[j].vel, nrm);
                        if (v_rel > 0.0) {
                            double w_ball = 1.0 / rules.ball_mass;
                            double w_body = 1.0 / rules.player_mass;
                            double jimp = 1.65 * v_rel / (w_ball + w_body);
                            double raw_kb = jimp * rules.hit_knockback_scale;
                            record_touch(j, i, jimp);
                            if (stats && i == my_seat) stats->touch_dealt[j] = true;
                            sub_raw_kb_vec[j] += nrm * raw_kb;

                            double grip_j = players[j].slipping ? 0.0 : lerp(rules.grip_light, rules.grip_braced, players[j].stance);
                            double absorbed_i = grip_j * rules.hit_grip_absorb_sec;
                            double eff_kb_i = std::max(raw_kb * rules.hit_min_knockback_factor, raw_kb - absorbed_i);
                            double kb_ratio = (raw_kb > 1e-9) ? (eff_kb_i / raw_kb) : 1.0;
                            double jimp_ball = 1.65 * v_rel / (w_ball + w_body * kb_ratio);
                            ball_dvel[i] -= nrm * (jimp_ball * w_ball);

                            if (v_rel >= rules.hit_min_speed && hit_cooldowns[i][j] == 0) {
                                hit_cooldowns[i][j] = rules.hit_cooldown_ticks;
                                sub_had_valid_hit[j] = true;
                                tick_hit_interrupt[j] = i;
                                double dmg = (v_rel - rules.hit_min_speed) * rules.hit_damage_scale;
                                record_damage(j, i, dmg, 2);
                                if (stats && i == my_seat && dmg > stats->max_single_hit[j]) {
                                    stats->max_single_hit[j] = dmg;
                                }
                                sands[n_sands++] = {i, j, nrm};
                            }
                        }
                    }
                }
            }

            for (int j = 0; j < n; ++j) {
                if (!players[j].alive) continue;
                double net_raw_kb = length(sub_raw_kb_vec[j]);
                if (net_raw_kb <= 1e-9) continue;
                double w_body = 1.0 / rules.player_mass;
                double grip_j = players[j].slipping ? 0.0 : lerp(rules.grip_light, rules.grip_braced, players[j].stance);
                double absorbed = grip_j * rules.hit_grip_absorb_sec;
                double eff_kb = std::max(net_raw_kb * rules.hit_min_knockback_factor, net_raw_kb - absorbed);
                body_dvel[j] += sub_raw_kb_vec[j] * ((eff_kb / net_raw_kb) * w_body);
                if (sub_had_valid_hit[j] && (players[j].slipping || net_raw_kb >= grip_j * rules.hit_slip_break_sec)) {
                    sub_hit_slip[j] = true;
                }
            }

            double sandwich_gap = std::min(rules.wall_crush_margin, 0.45);
            if (rules.wall_smash_instant_kill && sandwich_gap > 0.0) {
                for (int si = 0; si < n_sands; ++si) {
                    int i = sands[si].atk, j = sands[si].vic;
                    Vec2 nrm = sands[si].nrm;
                    if (tick_wall_crushed[j]) continue;
                    Vec2 post_vel = players[j].vel + body_dvel[j];
                    auto try_sand = [&](const Vec2& obs_pt, double obs_r) -> bool {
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
                        record_damage(j, i, rules.max_hp, 3);
                        if (stats && j == my_seat) stats->me_wall_crushed = true;
                        return true;
                    };
                    bool crushed = false;
                    for (int pi = 0; pi < arena.n_pil; ++pi) {
                        if (try_sand({arena.pillars[pi].x, arena.pillars[pi].y}, arena.pillars[pi].r)) {
                            crushed = true;
                            break;
                        }
                    }
                    if (!crushed) {
                        for (int wi = 0; wi < arena.n_wall; ++wi) {
                            const auto& w = arena.walls[wi];
                            Vec2 q = closest_on_segment(players[j].pos, {w.x1, w.y1}, {w.x2, w.y2});
                            if (try_sand(q, w.r)) break;
                        }
                    }
                }
            }

            // Pass 4: Ball vs Ball
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (int j = i + 1; j < n; ++j) {
                    if (!players[j].alive) continue;
                    bool emb_i = (players[i].embed != EMB_AIR);
                    bool emb_j = (players[j].embed != EMB_AIR);
                    if (emb_i && emb_j) continue;
                    if (std::abs(players[i].ball_z - players[j].ball_z) > rules.clash_max_dz) continue;
                    Vec2 d = players[j].ball_pos - players[i].ball_pos;
                    double min_d = rules.ball_radius * 2.0;
                    double d2 = len2(d);
                    if (d2 < min_d * min_d) {
                        double dist = std::sqrt(d2);
                        Vec2 nrm = (dist > 1e-9) ? (d / dist) : Vec2{1.0, 0.0};
                        double overlap = min_d - dist;
                        if (emb_i) ball_dpos[j] += nrm * overlap;
                        else if (emb_j) ball_dpos[i] -= nrm * overlap;
                        else {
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
                            if (stats) {
                                if (i == my_seat) { stats->touch_dealt[j] = true; stats->clash_with[j] = true; }
                                else if (j == my_seat) { stats->touch_dealt[i] = true; stats->clash_with[i] = true; }
                            }
                        }
                    }
                }
            }

            // Pass 5: Body vs Body
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (int j = i + 1; j < n; ++j) {
                    if (!players[j].alive) continue;
                    Vec2 d = players[j].pos - players[i].pos;
                    double min_d = rules.player_radius * 2.0;
                    double d2 = len2(d);
                    if (d2 < min_d * min_d) {
                        double dist = std::sqrt(d2);
                        Vec2 nrm = (dist > 1e-9) ? (d / dist) : Vec2{1.0, 0.0};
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
                            if (stats) {
                                if (i == my_seat) stats->touch_dealt[j] = true;
                                else if (j == my_seat) stats->touch_dealt[i] = true;
                            }
                        }
                    }
                }
            }

            // Commit substep updates
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                players[i].pos += body_dpos[i];
                players[i].vel += body_dvel[i];
                if (sub_hit_slip[i]) {
                    players[i].slip_timer = std::max(players[i].slip_timer, rules.hit_slip_ticks);
                    players[i].slipping = true;
                    tick_hit_slip[i] = true;
                }
                if (sub_embed_kind[i] != EMB_AIR) {
                    players[i].embed = sub_embed_kind[i];
                    players[i].extract_progress = 0.0;
                    players[i].embed_anchor = sub_embed_anchor[i];
                    players[i].has_embed_anchor = true;
                    players[i].ball_pos = sub_embed_ball_pos[i];
                    players[i].ball_vel = {0.0, 0.0};
                    players[i].ball_z = clamp_val(players[i].ball_z, 0.35, 1.25);
                    players[i].ball_vz = 0.0;
                    if (stats && i == my_seat) stats->me_new_embed = true;
                } else if (players[i].embed == EMB_AIR) {
                    players[i].ball_pos += ball_dpos[i];
                    players[i].ball_vel += ball_dvel[i];
                }
            }
            if (stats && my_seat >= 0 && players[my_seat].alive) {
                double m = arena.ground_margin(players[my_seat].pos);
                if (m < stats->min_me_margin) {
                    stats->min_me_margin = m;
                    stats->min_margin_on_bridge = arena.is_on_bridge(players[my_seat].pos);
                }
            }
        }

        // 3. Slip timer
        for (int i = 0; i < n; ++i) {
            FastPlayer& ps = players[i];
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

        // 4. Shrink & collapse
        if (rules.sudden_death_tick > 0 && tick >= rules.sudden_death_tick) {
            arena.arena_radius = std::max(0.0, arena.arena_radius - rules.sudden_death_rate_per_sec * dt);
        } else if (tick >= rules.shrink_start_tick) {
            arena.arena_radius = std::max(rules.min_radius, arena.arena_radius - rules.shrink_rate_per_sec * dt);
        }
        int new_pil = 0;
        for (int pi = 0; pi < arena.n_pil; ++pi) {
            if (length(Vec2{arena.pillars[pi].x, arena.pillars[pi].y}) <= arena.arena_radius + 0.25) {
                arena.pillars[new_pil++] = arena.pillars[pi];
            }
        }
        arena.n_pil = new_pil;
        int new_wall = 0;
        for (int wi = 0; wi < arena.n_wall; ++wi) {
            const auto& w = arena.walls[wi];
            Vec2 mid = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
            if (length(mid) <= arena.arena_radius + 0.25) {
                arena.walls[new_wall++] = w;
            }
        }
        arena.n_wall = new_wall;

        // Apply damage & KOs
        for (int i = 0; i < n; ++i) {
            FastPlayer& ps = players[i];
            if (!ps.alive) continue;
            if (tick_damage[i] > 0.0 || tick_hit_interrupt[i] >= 0) {
                ps.hp = std::max(0.0, ps.hp - tick_damage[i]);
                if (stats) {
                    if (i == my_seat) stats->dmg_taken += tick_damage[i];
                    else if (my_seat >= 0 && tick_dmg_by[i][my_seat] > 0.0) stats->dmg_dealt[i] += tick_dmg_by[i][my_seat];
                }
                if (ps.extract_progress > 0.0) {
                    ps.extract_progress = 0.0;
                    int iact = (tick_attacker[i] >= 0) ? tick_attacker[i] : tick_hit_interrupt[i];
                    if (stats && iact == my_seat && i != my_seat) stats->extract_interrupted[i] = true;
                }
                if (tick_damage[i] > 0.0 && tick_attacker[i] >= 0) {
                    ps.last_attacker = tick_attacker[i];
                    ps.last_hit_tick = tick;
                }
            }
            int toucher = pick_top(tick_touch_by[i]);
            if (toucher >= 0) {
                ps.last_toucher = toucher;
                ps.last_touch_tick = tick;
            }
            if (ps.slipping && ps.extract_progress > 0.0) ps.extract_progress = 0.0;

            bool off_cliff = !arena.is_on_ground(ps.pos);
            bool hp_zero = ps.hp <= 0.0;
            if (off_cliff || hp_zero) {
                ps.alive = false;
                ps.elim_tick = tick;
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
                if (killer >= 0) ++players[killer].kills;
                if (stats) {
                    if (i == my_seat) {
                        stats->me_died = true;
                        if (off_cliff && killer < 0) stats->me_self_cliff = true;
                    } else {
                        stats->enemy_died[i] = true;
                        if (killer == my_seat) stats->enemy_killed_by_me[i] = true;
                    }
                }
            }
        }

        // 4b. Cleanup, crumble release, ground embed
        for (int i = 0; i < n; ++i) {
            FastPlayer& ps = players[i];
            if (!ps.alive) {
                ps.slipping = false;
                ps.slip_timer = 0;
                ps.embed = EMB_AIR;
                ps.extract_progress = 0.0;
                ps.has_embed_anchor = false;
                ps.whip_power_eff = 0.0;
                ps.reel_power_eff = 0.0;
                ps.wrap.count = 0;
                continue;
            }
            if (ps.embed == EMB_GROUND) {
                if (!arena.is_on_ground(ps.ball_pos)) {
                    ps.embed = EMB_AIR;
                    ps.extract_progress = 0.0;
                    ps.has_embed_anchor = false;
                }
            } else if (ps.embed == EMB_PILLAR) {
                bool ok = false;
                for (int pi = 0; pi < arena.n_pil; ++pi) {
                    Vec2 c{arena.pillars[pi].x, arena.pillars[pi].y};
                    if (ps.has_embed_anchor) {
                        if (length(ps.embed_anchor - c) < 1e-3) { ok = true; break; }
                    } else if (length(ps.ball_pos - c) <= arena.pillars[pi].r + rules.ball_radius * 0.85 + 0.05) {
                        ok = true; break;
                    }
                }
                if (!ok) { ps.embed = EMB_AIR; ps.extract_progress = 0.0; ps.has_embed_anchor = false; }
            } else if (ps.embed == EMB_WALL) {
                bool ok = false;
                for (int wi = 0; wi < arena.n_wall; ++wi) {
                    const auto& w = arena.walls[wi];
                    Vec2 mid = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
                    if (ps.has_embed_anchor) {
                        if (length(ps.embed_anchor - mid) < 1e-3) { ok = true; break; }
                    } else {
                        Vec2 q = closest_on_segment(ps.ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                        if (length(ps.ball_pos - q) <= w.r + rules.ball_radius * 0.85 + 0.05) { ok = true; break; }
                    }
                }
                if (!ok) { ps.embed = EMB_AIR; ps.extract_progress = 0.0; ps.has_embed_anchor = false; }
            } else if (ps.embed == EMB_AIR) {
                if (length(ps.ball_pos - ps.pos) >= rules.embed_min_dist &&
                    arena.is_on_ground(ps.ball_pos) &&
                    ps.ball_z <= 0.05 && ps.ball_z >= -0.05 &&
                    ps.whip_power_eff <= 0.01 && ps.reel_power_eff <= 0.01 &&
                    length(ps.ball_vel) < rules.ground_embed_speed) {
                    ps.embed = EMB_GROUND;
                    ps.ball_vel = {0.0, 0.0};
                    ps.ball_z = 0.0;
                    ps.ball_vz = 0.0;
                    ps.extract_progress = 0.0;
                    if (stats && i == my_seat) stats->me_new_embed = true;
                }
            }
        }

        // Trajectory-wide safety & embed tracking
        if (stats && my_seat >= 0 && players[my_seat].alive) {
            const auto& me = players[my_seat];
            if (me.embed != EMB_AIR) ++stats->embed_ticks;
            else if (!arena.is_on_ground(me.ball_pos)) ++stats->ball_void_ticks;
            if (arena.n_pil + arena.n_wall > 0) {
                Vec2 obs_pt;
                double obs_r = 0.0;
                double obs_d = arena.nearest_obstacle_info(me.pos, obs_pt, obs_r) - rules.player_radius;
                if (obs_d < 1.55) {
                    Vec2 to_obs = normalize(obs_pt - me.pos, {1.0, 0.0});
                    double wr = 0.0;
                    for (int j = 0; j < n; ++j) {
                        if (j == my_seat || !players[j].alive || players[j].team == me.team) continue;
                        if (players[j].embed != EMB_AIR) continue;
                        double bd = length(players[j].ball_pos - me.pos);
                        double pd = length(players[j].pos - me.pos);
                        if (bd < 7.0 || pd < 8.0) {
                            Vec2 btm = normalize(me.pos - players[j].ball_pos, {1.0, 0.0});
                            Vec2 ptm = normalize(me.pos - players[j].pos, {1.0, 0.0});
                            double align = std::max(dot(btm, to_obs), dot(ptm, to_obs) * 0.85);
                            if (align > 0.30) {
                                double spdf = 1.0 + std::max(0.0, dot(players[j].ball_vel, btm)) * 0.14;
                                wr += (1.55 - obs_d) * std::max(0.5, 7.2 - std::min(bd, pd)) * align * spdf;
                            }
                        }
                    }
                    if (wr > stats->max_wall_risk) stats->max_wall_risk = wr;
                }
            }
        }
    }
};

// =========================================================================
// Ultra-Fast O(1)-Query Cached Geodesic & Chamfer Cliff Distance Field
// =========================================================================
struct NavField {
    static constexpr double CELL = 0.45;
    int gw = 0;
    double half_ext = 16.0;
    double built_radius = -1.0;
    int built_obs_cnt = -1;

    std::vector<uint8_t> static_ground;
    std::vector<uint8_t> static_bridge;
    std::vector<float> cell_r;

    std::vector<uint8_t> cur_ground;
    std::vector<uint8_t> cur_blocked;
    std::vector<float> cliff_dist;
    std::vector<float> nav_dist;
    std::vector<float> nav_dir_x, nav_dir_y;
    std::vector<float> safe_dir_x, safe_dir_y;
    std::vector<std::pair<float, int>> heap;

    int idx(int x, int y) const { return y * gw + x; }
    Vec2 cell_center(int x, int y) const {
        return {-half_ext + (x + 0.5) * CELL, -half_ext + (y + 0.5) * CELL};
    }
    bool world_to_grid(const Vec2& p, int& gx, int& gy) const {
        gx = static_cast<int>(std::floor((p.x + half_ext) / CELL));
        gy = static_cast<int>(std::floor((p.y + half_ext) / CELL));
        return gx >= 0 && gx < gw && gy >= 0 && gy < gw;
    }

    void heap_push(float d, int u) {
        heap.push_back({d, u});
        size_t i = heap.size() - 1;
        while (i > 0) {
            size_t p = (i - 1) >> 1;
            if (heap[p].first <= heap[i].first) break;
            std::swap(heap[p], heap[i]);
            i = p;
        }
    }

    std::pair<float, int> heap_pop() {
        auto top = heap[0];
        heap[0] = heap.back();
        heap.pop_back();
        size_t n = heap.size();
        size_t i = 0;
        while (true) {
            size_t l = (i << 1) + 1;
            size_t r = l + 1;
            size_t best = i;
            if (l < n && heap[l].first < heap[best].first) best = l;
            if (r < n && heap[r].first < heap[best].first) best = r;
            if (best == i) break;
            std::swap(heap[i], heap[best]);
            i = best;
        }
        return top;
    }

    void maybe_rebuild(const FastArena& arena, double player_r) {
        int obs_cnt = arena.n_pil * 100 + arena.n_wall;
        if (built_radius > 0.0 && std::abs(arena.arena_radius - built_radius) < 0.42 && obs_cnt == built_obs_cnt) {
            return;
        }
        bool first_init = (gw == 0);
        if (first_init) {
            half_ext = std::max(16.0, std::ceil(arena.arena_radius) + 1.5);
            gw = static_cast<int>(std::ceil((2.0 * half_ext) / CELL));
            size_t N = static_cast<size_t>(gw * gw);
            static_ground.assign(N, 0);
            static_bridge.assign(N, 0);
            cell_r.assign(N, 0.0f);
            cur_ground.assign(N, 0);
            cur_blocked.assign(N, 0);
            cliff_dist.assign(N, 0.0f);
            nav_dist.assign(N, 1e6f);
            nav_dir_x.assign(N, 0.0f);
            nav_dir_y.assign(N, 0.0f);
            safe_dir_x.assign(N, 0.0f);
            safe_dir_y.assign(N, 0.0f);
            heap.reserve(N * 2);

            for (int y = 0; y < gw; ++y) {
                for (int x = 0; x < gw; ++x) {
                    int id = idx(x, y);
                    Vec2 p = cell_center(x, y);
                    cell_r[id] = static_cast<float>(length(p));
                    static_ground[id] = arena.is_on_static_ground(p) ? 1 : 0;
                    static_bridge[id] = arena.is_on_bridge(p) ? 1 : 0;
                }
            }
        }

        if (first_init || obs_cnt != built_obs_cnt) {
            for (int y = 0; y < gw; ++y) {
                for (int x = 0; x < gw; ++x) {
                    int id = idx(x, y);
                    if (!static_ground[id]) { cur_blocked[id] = 0; continue; }
                    cur_blocked[id] = (arena.obstacle_clearance(cell_center(x, y), player_r * 0.85) < 0.0) ? 1 : 0;
                }
            }
        }

        built_radius = arena.arena_radius;
        built_obs_cnt = obs_cnt;

        const float rad_f = static_cast<float>(arena.arena_radius);
        const float c1 = static_cast<float>(CELL);
        const float cd2 = static_cast<float>(CELL * 1.41421356);
        const int N = gw * gw;

        for (int id = 0; id < N; ++id) {
            bool g = (static_ground[id] != 0) && (cell_r[id] <= rad_f);
            cur_ground[id] = g ? 1 : 0;
            cliff_dist[id] = g ? 1e5f : 0.0f;
            nav_dist[id] = 1e6f;
        }

        for (int y = 0; y < gw; ++y) {
            int row = y * gw;
            for (int x = 0; x < gw; ++x) {
                int id = row + x;
                float d = cliff_dist[id];
                if (d == 0.0f) continue;
                if (x > 0) d = std::min(d, cliff_dist[id - 1] + c1);
                if (y > 0) {
                    d = std::min(d, cliff_dist[id - gw] + c1);
                    if (x > 0) d = std::min(d, cliff_dist[id - gw - 1] + cd2);
                    if (x + 1 < gw) d = std::min(d, cliff_dist[id - gw + 1] + cd2);
                }
                cliff_dist[id] = d;
            }
        }
        for (int y = gw - 1; y >= 0; --y) {
            int row = y * gw;
            for (int x = gw - 1; x >= 0; --x) {
                int id = row + x;
                float d = cliff_dist[id];
                if (d == 0.0f) continue;
                if (x + 1 < gw) d = std::min(d, cliff_dist[id + 1] + c1);
                if (y + 1 < gw) {
                    d = std::min(d, cliff_dist[id + gw] + c1);
                    if (x + 1 < gw) d = std::min(d, cliff_dist[id + gw + 1] + cd2);
                    if (x > 0) d = std::min(d, cliff_dist[id + gw - 1] + cd2);
                }
                cliff_dist[id] = d;
            }
        }

        heap.clear();
        int cx, cy;
        if (world_to_grid({0.0, 0.0}, cx, cy)) {
            int cid = idx(cx, cy);
            nav_dist[cid] = 0.0f;
            heap_push(0.0f, cid);
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    int nx = cx + dx, ny = cy + dy;
                    if (nx >= 0 && nx < gw && ny >= 0 && ny < gw) {
                        int nid = idx(nx, ny);
                        if (cur_ground[nid] && !cur_blocked[nid]) {
                            float d0 = cell_r[nid];
                            if (d0 < nav_dist[nid]) { nav_dist[nid] = d0; heap_push(d0, nid); }
                        }
                    }
                }
            }
        }

        static constexpr int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        static constexpr int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        static constexpr float DL[8] = {1.0f, 1.0f, 1.0f, 1.0f, 1.41421356f, 1.41421356f, 1.41421356f, 1.41421356f};

        while (!heap.empty()) {
            auto [d, u] = heap_pop();
            if (d > nav_dist[u] + 1e-4f) continue;
            int ux = u % gw, uy = u / gw;
            for (int k = 0; k < 8; ++k) {
                int vx = ux + DX[k], vy = uy + DY[k];
                if (vx < 0 || vx >= gw || vy < 0 || vy >= gw) continue;
                int v = idx(vx, vy);
                if (!cur_ground[v]) continue;
                float cd = cliff_dist[v];
                float edge_pen = 1.0f;
                if (static_bridge[v]) {
                    edge_pen = (cd < 0.75f) ? (1.0f + 2.5f * (0.75f - cd)) : 1.0f;
                } else if (cd < 1.5f) {
                    edge_pen = 1.0f + 0.65f * (1.5f - cd) * (1.5f - cd);
                }
                if (cur_blocked[v]) edge_pen += 12.0f;
                float nd = d + DL[k] * c1 * edge_pen;
                if (nd < nav_dist[v]) { nav_dist[v] = nd; heap_push(nd, v); }
            }
        }

        for (int y = 0; y < gw; ++y) {
            for (int x = 0; x < gw; ++x) {
                int id = idx(x, y);
                Vec2 pc = cell_center(x, y);
                Vec2 to0 = normalize(-pc, {1.0, 0.0});
                float best_nd = 1e9f;
                int bx = x, by = y;
                int x_lo = std::max(0, x - 2), x_hi = std::min(gw - 1, x + 2);
                int y_lo = std::max(0, y - 2), y_hi = std::min(gw - 1, y + 2);
                for (int ny = y_lo; ny <= y_hi; ++ny) {
                    int nrow = ny * gw;
                    for (int nx = x_lo; nx <= x_hi; ++nx) {
                        float nd = nav_dist[nrow + nx];
                        if (nd < best_nd) { best_nd = nd; bx = nx; by = ny; }
                    }
                }
                Vec2 ndir = (best_nd > 1e5f || cell_r[id] < 0.7f)
                                ? to0
                                : normalize(Vec2{static_cast<double>(bx - x), static_cast<double>(by - y)}, to0);
                nav_dir_x[id] = static_cast<float>(ndir.x);
                nav_dir_y[id] = static_cast<float>(ndir.y);

                float gx = 0.0f, gy = 0.0f;
                if (x > 0 && x + 1 < gw) gx = cliff_dist[id + 1] - cliff_dist[id - 1];
                if (y > 0 && y + 1 < gw) gy = cliff_dist[id + gw] - cliff_dist[id - gw];
                Vec2 sdir = (gx * gx + gy * gy > 1e-5f) ? normalize({gx, gy}) : ndir;
                safe_dir_x[id] = static_cast<float>(sdir.x);
                safe_dir_y[id] = static_cast<float>(sdir.y);
            }
        }
    }

    double sample_field(const std::vector<float>& f, const Vec2& p, double def_val) const {
        if (gw == 0) return def_val;
        double fx = (p.x + half_ext) / CELL - 0.5;
        double fy = (p.y + half_ext) / CELL - 0.5;
        int x0 = static_cast<int>(std::floor(fx));
        int y0 = static_cast<int>(std::floor(fy));
        if (x0 < 0 || x0 + 1 >= gw || y0 < 0 || y0 + 1 >= gw) return def_val;
        double tx = fx - x0, ty = fy - y0;
        double v00 = f[idx(x0, y0)];
        double v10 = f[idx(x0 + 1, y0)];
        double v01 = f[idx(x0, y0 + 1)];
        double v11 = f[idx(x0 + 1, y0 + 1)];
        if (v00 > 1e5 || v10 > 1e5 || v01 > 1e5 || v11 > 1e5) {
            int gx = static_cast<int>(clamp_val(std::round(fx), 0.0, gw - 1.0));
            int gy = static_cast<int>(clamp_val(std::round(fy), 0.0, gw - 1.0));
            double v = f[idx(gx, gy)];
            return (v > 1e5) ? def_val : v;
        }
        return lerp(lerp(v00, v10, tx), lerp(v01, v11, tx), ty);
    }

    double query_cliff_dist(const Vec2& p, const FastArena& arena) const {
        double ana = arena.ground_margin(p);
        if (ana <= 0.0) return ana;
        double grid_d = sample_field(cliff_dist, p, ana);
        return std::min(ana, grid_d);
    }

    double query_nav_dist(const Vec2& p) const {
        return sample_field(nav_dist, p, length(p) + 20.0);
    }

    Vec2 query_nav_dir(const Vec2& p) const {
        if (gw == 0) return normalize(-p, {1.0, 0.0});
        int gx, gy;
        if (!world_to_grid(p, gx, gy)) return normalize(-p, {1.0, 0.0});
        if (len2(p) < 0.49) return normalize(-p, {0.0, 0.0});
        int id = idx(gx, gy);
        return {nav_dir_x[id], nav_dir_y[id]};
    }

    Vec2 query_safe_dir(const Vec2& p, const FastArena&) const {
        if (gw == 0) return normalize(-p, {1.0, 0.0});
        int gx, gy;
        if (!world_to_grid(p, gx, gy)) return normalize(-p, {1.0, 0.0});
        int id = idx(gx, gy);
        return {safe_dir_x[id], safe_dir_y[id]};
    }
};

// =========================================================================
// Cross-Tick State Tracker
// =========================================================================
struct MatchTracker {
    bool initialized = false;
    int last_tick = -1;
    FastSim prev_sim;
    int hit_cooldowns[MAX_P][MAX_P] = {};
    int slip_timer_est[MAX_P] = {};
    int last_attacker[MAX_P] = {-1, -1, -1, -1};
    int last_hit_tick[MAX_P] = {-9999, -9999, -9999, -9999};
    int last_toucher[MAX_P] = {-1, -1, -1, -1};
    int last_touch_tick[MAX_P] = {-9999, -9999, -9999, -9999};
    Vec2 opp_inferred_whip[MAX_P] = {};
    double opp_whip_strength[MAX_P] = {};

    void update(FastSim& cur, const Rules& rules) {
        if (!initialized) {
            initialized = true;
            for (int i = 0; i < MAX_P; ++i) {
                slip_timer_est[i] = cur.players[i].slipping ? rules.slip_recovery_ticks : 0;
                last_attacker[i] = -1;
                last_hit_tick[i] = -9999;
                last_toucher[i] = -1;
                last_touch_tick[i] = -9999;
                opp_inferred_whip[i] = {0.0, 0.0};
                opp_whip_strength[i] = 0.0;
                for (int j = 0; j < MAX_P; ++j) hit_cooldowns[i][j] = 0;
            }
        } else {
            int dt_ticks = std::max(1, cur.tick - last_tick);
            for (int i = 0; i < cur.n; ++i)
                for (int j = 0; j < cur.n; ++j)
                    hit_cooldowns[i][j] = std::max(0, hit_cooldowns[i][j] - dt_ticks);

            for (int i = 0; i < cur.n; ++i) {
                const auto& p = cur.players[i];
                const auto& pp = prev_sim.players[i];
                if (!p.alive) continue;
                if (!p.slipping) slip_timer_est[i] = 0;
                else if (!pp.slipping) slip_timer_est[i] = (pp.hp - p.hp > 0.1) ? rules.hit_slip_ticks : rules.slip_recovery_ticks;
                else slip_timer_est[i] = std::max(1, slip_timer_est[i] - dt_ticks);

                if (pp.alive && p.hp < pp.hp - 0.05) {
                    int best_atk = -1;
                    double best_d = 1e9;
                    for (int a = 0; a < cur.n; ++a) {
                        if (a == i || !cur.players[a].alive || cur.players[a].team == p.team) continue;
                        double d1 = length(cur.players[a].ball_pos - p.pos);
                        double d2 = prev_sim.players[a].alive ? length(prev_sim.players[a].ball_pos - pp.pos) : 1e9;
                        double d = std::min(d1, d2);
                        if (d < best_d && d < rules.ball_radius + rules.player_radius + 1.8) {
                            best_d = d;
                            best_atk = a;
                        }
                    }
                    if (best_atk >= 0) {
                        hit_cooldowns[best_atk][i] = rules.hit_cooldown_ticks;
                        last_attacker[i] = best_atk;
                        last_hit_tick[i] = cur.tick;
                    }
                }
                for (int a = 0; a < cur.n; ++a) {
                    if (a == i || !cur.players[a].alive || cur.players[a].team == p.team) continue;
                    bool touched = false;
                    if (length(cur.players[a].ball_pos - p.pos) < rules.ball_radius + rules.player_radius + 0.55) touched = true;
                    if (length(cur.players[a].ball_pos - p.ball_pos) < rules.ball_radius * 2.0 + 0.55) touched = true;
                    if (length(cur.players[a].pos - p.pos) < rules.player_radius * 2.0 + 0.35) touched = true;
                    if (touched) {
                        last_toucher[i] = a;
                        last_touch_tick[i] = cur.tick;
                    }
                }
                if (pp.alive && p.embed == EMB_AIR && pp.embed == EMB_AIR && p.stamina < pp.stamina - 0.5) {
                    Vec2 dv = p.ball_vel - pp.ball_vel;
                    double dvl = length(dv);
                    if (dvl > 1.6 && dvl < 5.0) {
                        opp_inferred_whip[i] = dv / dvl;
                        opp_whip_strength[i] = clamp_val(dvl / 3.05, 0.0, 1.0);
                    } else {
                        opp_whip_strength[i] *= 0.3;
                    }
                } else {
                    opp_whip_strength[i] = 0.0;
                }
            }
        }

        for (int i = 0; i < cur.n; ++i) {
            cur.players[i].slip_timer = slip_timer_est[i];
            cur.players[i].last_attacker = last_attacker[i];
            cur.players[i].last_hit_tick = last_hit_tick[i];
            cur.players[i].last_toucher = last_toucher[i];
            cur.players[i].last_touch_tick = last_touch_tick[i];
            for (int j = 0; j < cur.n; ++j) cur.hit_cooldowns[i][j] = hit_cooldowns[i][j];

            auto& ps = cur.players[i];
            ps.has_embed_anchor = false;
            if (ps.embed == EMB_PILLAR) {
                double bd = 1e9;
                for (int pi = 0; pi < cur.arena.n_pil; ++pi) {
                    Vec2 c{cur.arena.pillars[pi].x, cur.arena.pillars[pi].y};
                    double d = length(ps.ball_pos - c);
                    if (d < bd) { bd = d; ps.embed_anchor = c; ps.has_embed_anchor = true; }
                }
            } else if (ps.embed == EMB_WALL) {
                double bd = 1e9;
                for (int wi = 0; wi < cur.arena.n_wall; ++wi) {
                    const auto& w = cur.arena.walls[wi];
                    Vec2 q = closest_on_segment(ps.ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                    double d = length(ps.ball_pos - q);
                    if (d < bd) {
                        bd = d;
                        ps.embed_anchor = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
                        ps.has_embed_anchor = true;
                    }
                }
            }
        }
        prev_sim = cur;
        last_tick = cur.tick;
    }
};

// =========================================================================
// Helpers: Future Radius & Braking Stopping Position
// =========================================================================
inline double future_radius(const Rules& rules, int cur_tick, double cur_radius, int dt_ticks) {
    double r = cur_radius;
    double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
    for (int k = 1; k <= dt_ticks; ++k) {
        int tk = cur_tick + k;
        if (rules.sudden_death_tick > 0 && tk >= rules.sudden_death_tick) {
            r = std::max(0.0, r - rules.sudden_death_rate_per_sec * dt);
        } else if (tk >= rules.shrink_start_tick) {
            r = std::max(rules.min_radius, r - rules.shrink_rate_per_sec * dt);
        }
    }
    return r;
}

inline Vec2 estimate_stop_pos(const FastPlayer& p, const Rules& rules, const Vec2& brake_dir) {
    Vec2 pos = p.pos;
    Vec2 vel = p.vel;
    double st = p.stance;
    int sl = p.slip_timer;
    bool slipping = p.slipping;
    double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
    double sdt = dt / 4.0;
    double max_ds = rules.stance_change_rate_per_sec * dt;
    for (int t = 0; t < 6; ++t) {
        st = std::min(1.0, st + max_ds);
        double accel = slipping ? (rules.move_accel_braced * 0.65) : lerp(rules.move_accel_light, rules.move_accel_braced, st);
        double drag = slipping ? rules.slip_drag : lerp(rules.ground_drag_light, rules.ground_drag_braced, st);
        for (int s = 0; s < 4; ++s) {
            vel += brake_dir * (accel * sdt);
            vel = vel * std::max(0.0, 1.0 - drag * sdt);
            pos += vel * sdt;
        }
        if (sl > 0) --sl;
        slipping = (sl > 0);
    }
    return pos;
}

// =========================================================================
// Opponent Policy (Aware of Sol Railguns & Astra 6.2m Orbital Hammers!)
// =========================================================================
Action predict_opponent_action(const FastSim& sim, int seat, int my_seat, int step_k, const Rules& rules,
                               const NavField& nav, const MatchTracker& tracker, bool hostile_to_me) {
    Action a;
    const FastPlayer& p = sim.players[seat];
    if (!p.alive) return a;

    if (p.embed != EMB_AIR) {
        double m = sim.arena.ground_margin(p.pos);
        if (m < 1.2 && dot(p.vel, p.ball_pos - p.pos) < 0.0 && sim.arena.ground_margin(p.ball_pos) > m + 1.0) {
            a.stance = 0.0;
            a.reel_power = 1.0;
        } else {
            a.stance = 1.0;
            double rem_stm = (1.0 - p.extract_progress) * rules.extract_duration_sec * rules.reel_stamina_cost_per_sec + 0.2;
            a.reel_power = (p.stamina >= rem_stm) ? 1.0 : 0.0;
            Vec2 sdir = nav.query_safe_dir(p.pos, sim.arena);
            a.move_x = sdir.x;
            a.move_y = sdir.y;
        }
        return a;
    }

    bool ball_void = (p.ball_z < -0.05) || (!sim.arena.is_on_ground(p.ball_pos) && p.ball_z < 0.25 && p.ball_vz < -1.0);
    if (ball_void) {
        Vec2 away = normalize(p.pos - p.ball_pos, nav.query_nav_dir(p.pos));
        a.move_x = away.x;
        a.move_y = away.y;
        a.stance = 1.0;
        a.reel_power = p.slipping ? 0.0 : 0.50;
        return a;
    }

    double pred_m = sim.arena.ground_margin(p.pos + p.vel * 0.28);
    bool edge_danger = (pred_m < 0.85) || (length(p.pos) > sim.arena.arena_radius - 1.5);
    if (edge_danger || p.slipping) {
        Vec2 sdir = (length(p.pos) > sim.arena.arena_radius - 2.0) ? nav.query_nav_dir(p.pos)
                                                                   : nav.query_safe_dir(p.pos, sim.arena);
        Vec2 brake = normalize(sdir * 0.65 - normalize(p.vel, {0.0, 0.0}) * 0.35, sdir);
        a.move_x = brake.x;
        a.move_y = brake.y;
        a.stance = 1.0;
        if (!hostile_to_me) return a;
    }

    int target = -1;
    double best_score = 1e9;
    for (int j = 0; j < sim.n; ++j) {
        if (j == seat || !sim.players[j].alive || sim.players[j].team == p.team) continue;
        double d = length(sim.players[j].pos - p.pos);
        if (hostile_to_me && j == my_seat) d *= 0.28;
        if (d < best_score) { best_score = d; target = j; }
    }
    if (target < 0) return a;
    const FastPlayer& tgt = sim.players[target];

    Vec2 to_tgt = tgt.pos - p.pos;
    double d_tgt = length(to_tgt);
    if (!edge_danger && !p.slipping) {
        Vec2 mv = (d_tgt > rules.chain_length * 0.65) ? normalize(to_tgt) : normalize({-to_tgt.y, to_tgt.x});
        if (sim.arena.arena_radius <= 4.5) mv = normalize(-p.pos * 0.6 + mv * 0.4, normalize(-p.pos));
        if (!sim.arena.is_on_ground(p.pos + mv * 1.4)) mv = nav.query_nav_dir(p.pos);
        a.move_x = mv.x;
        a.move_y = mv.y;
    }

    if (!hostile_to_me && step_k <= 1 && tracker.opp_whip_strength[seat] > 0.45 && p.stamina >= 4.0) {
        a.stance = 0.92;
        a.whip_x = tracker.opp_inferred_whip[seat].x;
        a.whip_y = tracker.opp_inferred_whip[seat].y;
        a.whip_power = tracker.opp_whip_strength[seat];
        return a;
    }

    double bspd = length(p.ball_vel);
    Vec2 b_to_tgt = tgt.pos - p.ball_pos;
    double d_bt = length(b_to_tgt);
    double closing = dot(p.ball_vel, normalize(b_to_tgt, {1.0, 0.0}));
    bool mid_sniper = (bspd > 8.0 && closing > 6.5 && d_bt < 12.5);

    double approx_spd = std::max(14.0, bspd + 4.0);
    double lead_t = clamp_val(d_bt / approx_spd, 0.03, 0.38);
    Vec2 aim = (tgt.pos + tgt.vel * lead_t) - p.ball_pos;
    Vec2 aim_dir = normalize(aim, {1.0, 0.0});
    double target_spd = std::max(18.5, bspd + 3.6);
    Vec2 bullseye_w = normalize(aim_dir * target_spd - p.ball_vel, aim_dir);

    if ((d_tgt <= rules.chain_length + (hostile_to_me ? 2.5 : 1.9) || mid_sniper) && p.stamina >= 4.0) {
        Vec2 p_to_b = p.ball_pos - p.pos;
        double bL = length(p_to_b);
        double b_proj = dot(p_to_b, normalize(to_tgt));
        if (b_proj < -0.7 && bspd < 10.5 && bL > 1.2) {
            a.stance = 1.0;
            a.reel_power = 0.92;
        } else if (hostile_to_me && bL > 4.5 && bspd > 9.5 && closing < 6.5 && d_bt > 4.0) {
            // Model Astra's full-radius 6.2m orbital hammer swing ONLY when orbiting (not already lined up!)
            double cr = cross2(p_to_b, to_tgt);
            Vec2 tang = (cr >= 0.0) ? normalize({-p_to_b.y, p_to_b.x}) : normalize({p_to_b.y, -p_to_b.x});
            Vec2 w = normalize(tang * 0.65 + aim_dir * 0.35, tang);
            a.stance = 0.88;
            a.whip_x = w.x;
            a.whip_y = w.y;
            a.whip_power = 1.0;
        } else {
            // Model Sol's dead-center velocity-matching bullseye railgun!
            a.stance = 0.98;
            a.whip_x = bullseye_w.x;
            a.whip_y = bullseye_w.y;
            a.whip_power = (hostile_to_me || mid_sniper) ? 1.0 : 0.96;
        }
    } else if (p.ball_z < 0.20 && p.ball_vz < 0.5 && p.stamina >= 25.0) {
        Vec2 rel = p.ball_pos - p.pos;
        Vec2 tang = normalize({-rel.y, rel.x}, {1.0, 0.0});
        a.stance = 0.85;
        a.whip_x = tang.x;
        a.whip_y = tang.y;
        a.whip_power = 0.55;
    } else {
        a.stance = 0.15;
    }
    return a;
}

// =========================================================================
// Tactical Micro-Policies
// =========================================================================
enum PolicyMode : uint8_t {
    PM_NONE = 0,
    PM_WHIP_FIXED = 1,
    PM_WHIP_TRACK = 2,
    PM_REEL_SNIPE = 3,
    PM_TURBO_COMBO = 4,
    PM_SOL_RAILGUN = 5,       // Full-diameter 25-30 m/s reel-through -> whip railgun!
    PM_LOAD_BEHIND = 6,       // Pull ball behind shoulder -> launch 28 m/s railgun!
    PM_HAMMER_ORBIT = 7,      // Olympic Hammer-Throw tangential orbital swing + auto-snap into foe!
    PM_ROCKET_BOOST = 8,      // Astra opening/chase recoil boost: whip backward -> body rockets 12-15 m/s!
    PM_PARRY = 9,
    PM_VOID_RESCUE = 10,
    PM_JETPACK_SAVE = 11,
    PM_EXTRACT = 12,
    PM_GRAPPLE = 13,
    PM_PARK_CLOSE = 14,       // Cheap reel to pull ball < 2.2m so it NEVER ground-embeds while resting!
    PM_WAIT_THEN_WHIP = 15,
    PM_SD_TIGHT_SWEEP = 16,
    PM_WALL_CRUSH_DRIVE = 17,
    PM_SPRINT_TOW = 18,       // Full 7.1 m/s stance=0 sprint with zero-slip 0.16 reel tap to prevent ground embed!
};

enum MoveMode : uint8_t {
    MM_FIXED = 0,
    MM_NAV = 1,
    MM_SAFE = 2,
    MM_BRAKE = 3,
    MM_APPROACH = 4,
    MM_STRAFE_L = 5,
    MM_STRAFE_R = 6,
    MM_DODGE_BALL = 7,
    MM_ORIGIN = 8,
    MM_AWAY_BALL = 9,
    MM_INLAND_FLANK = 10,
    MM_AWAY_WALL = 11,
    MM_SD_ANCHOR = 12,
    MM_RETREAT_BALL = 13,
    MM_KITE_BACK = 14,
};

struct CandidatePolicy {
    PolicyMode mode = PM_NONE;
    MoveMode move_mode = MM_NAV;
    Vec2 fixed_move = {0.0, 0.0};
    Vec2 fixed_whip = {1.0, 0.0};
    double whip_power = 0.0;
    double reel_power = 0.0;
    double stance = 0.85;
    int active_ticks = 10;
    int wait_ticks = 0;
    int target_seat = -1;
    double aim_angle_offset = 0.0;
    Vec2 kill_push_dir = {0.0, 0.0};
    bool grip_cap = true;
    int orbit_sign = 1;
};

Action eval_policy_action(const CandidatePolicy& pol, const FastSim& sim, int my_seat, int step_k,
                          const Rules& rules, const NavField& nav, bool burst_continuing = false) {
    Action a;
    const FastPlayer& me = sim.players[my_seat];
    if (!me.alive) return a;

    a.stance = pol.stance;

    // 1. Movement
    Vec2 mv = {0.0, 0.0};
    switch (pol.move_mode) {
        case MM_FIXED:
            mv = pol.fixed_move;
            break;
        case MM_NAV:
            mv = nav.query_nav_dir(me.pos);
            break;
        case MM_SAFE:
            mv = nav.query_safe_dir(me.pos, sim.arena);
            break;
        case MM_BRAKE: {
            Vec2 sdir = nav.query_safe_dir(me.pos, sim.arena);
            if (length(me.vel) > 0.6) mv = normalize(-me.vel * 0.75 + sdir * 0.25, sdir);
            else mv = sdir;
            break;
        }
        case MM_ORIGIN:
            mv = (length(me.pos) > 0.10) ? normalize(-me.pos) : Vec2{0.0, 0.0};
            break;
        case MM_AWAY_BALL:
            mv = normalize(me.pos - me.ball_pos, nav.query_safe_dir(me.pos, sim.arena));
            break;
        case MM_AWAY_WALL: {
            Vec2 obs_pt;
            double obs_r = 0.0;
            sim.arena.nearest_obstacle_info(me.pos, obs_pt, obs_r);
            Vec2 away = normalize(me.pos - obs_pt, nav.query_nav_dir(me.pos));
            Vec2 nd = nav.query_nav_dir(me.pos);
            mv = normalize(away * 0.78 + nd * 0.22, away);
            break;
        }
        case MM_SD_ANCHOR: {
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive) {
                Vec2 to_f = normalize(sim.players[pol.target_seat].pos, {1.0, 0.0});
                double off = std::min(0.45, sim.arena.arena_radius * 0.25);
                Vec2 d = to_f * off - me.pos;
                mv = (length(d) > 0.12) ? normalize(d) : Vec2{0.0, 0.0};
            } else {
                mv = (length(me.pos) > 0.10) ? normalize(-me.pos) : Vec2{0.0, 0.0};
            }
            break;
        }
        case MM_APPROACH:
        case MM_STRAFE_L:
        case MM_STRAFE_R: {
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive) {
                Vec2 to_t = sim.players[pol.target_seat].pos - me.pos;
                Vec2 dir = normalize(to_t, nav.query_nav_dir(me.pos));
                if (pol.move_mode == MM_APPROACH) mv = dir;
                else if (pol.move_mode == MM_STRAFE_L) mv = {-dir.y, dir.x};
                else mv = {dir.y, -dir.x};
            } else {
                mv = nav.query_nav_dir(me.pos);
            }
            break;
        }
        case MM_INLAND_FLANK: {
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive) {
                const auto& tgt = sim.players[pol.target_seat];
                Vec2 tgt_inland = nav.query_safe_dir(tgt.pos, sim.arena);
                Vec2 stand = tgt.pos + tgt_inland * 3.8;
                if (!sim.arena.is_on_ground(stand)) stand = tgt.pos * 0.35;
                mv = normalize(stand - me.pos, nav.query_nav_dir(me.pos));
            } else {
                mv = nav.query_nav_dir(me.pos);
            }
            break;
        }
        case MM_DODGE_BALL: {
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive) {
                const auto& foe = sim.players[pol.target_seat];
                Vec2 bv = foe.ball_vel;
                Vec2 dir = (length(bv) > 1.5) ? normalize(bv) : normalize(me.pos - foe.ball_pos);
                mv = (pol.orbit_sign >= 0) ? Vec2{-dir.y, dir.x} : Vec2{dir.y, -dir.x};
            } else {
                mv = nav.query_safe_dir(me.pos, sim.arena);
            }
            break;
        }
        case MM_RETREAT_BALL: {
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive) {
                const auto& foe = sim.players[pol.target_seat];
                Vec2 away = normalize(me.pos - foe.ball_pos, nav.query_safe_dir(me.pos, sim.arena));
                Vec2 sdir = nav.query_safe_dir(me.pos, sim.arena);
                mv = normalize(away * 0.72 + sdir * 0.28, sdir);
            } else {
                mv = nav.query_safe_dir(me.pos, sim.arena);
            }
            break;
        }
        case MM_KITE_BACK: {
            // Create clean 3.8-4.8m strike range out of point-blank clinches without stepping near cliffs or bridges!
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive) {
                const auto& foe = sim.players[pol.target_seat];
                Vec2 away = normalize(me.pos - foe.pos, nav.query_safe_dir(me.pos, sim.arena));
                Vec2 sdir = nav.query_safe_dir(me.pos, sim.arena);
                Vec2 ndir = nav.query_nav_dir(me.pos);
                double cm = nav.query_cliff_dist(me.pos, sim.arena);
                Vec2 cand;
                if (sim.arena.has_bridges && nav.query_nav_dist(me.pos) > 2.2) {
                    cand = normalize(away * 0.30 + ndir * 0.70, ndir);
                } else if (cm < 2.2) {
                    cand = normalize(away * 0.45 + sdir * 0.55, sdir);
                } else {
                    cand = normalize(away * 0.72 + ndir * 0.28, away);
                }
                if (!sim.arena.is_on_ground(me.pos + cand * 1.4)) cand = sdir;
                mv = cand;
            } else {
                mv = nav.query_safe_dir(me.pos, sim.arena);
            }
            break;
        }
    }
    a.move_x = mv.x;
    a.move_y = mv.y;

    // 2. Smart Extraction (ALWAYS runs cleanly as soon as stamina >= needed!)
    if (pol.mode == PM_EXTRACT && me.embed != EMB_AIR) {
        a.stance = 1.0;
        double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
        double next_st = std::min(1.0, me.stance + rules.stance_change_rate_per_sec * dt);
        double rem_stamina = (1.0 - me.extract_progress) * rules.extract_duration_sec * rules.reel_stamina_cost_per_sec + 0.25;
        if (next_st < rules.extract_stance_min || me.slipping || me.stamina + 1e-6 < rem_stamina) {
            a.reel_power = 0.0;
        } else {
            a.reel_power = 1.0;
        }
        return a;
    }

    if (step_k >= pol.active_ticks) {
        if (pol.mode == PM_VOID_RESCUE) {
            if (me.ball_z < 0.0 || !sim.arena.is_on_ground(me.ball_pos)) {
                a.stance = 1.0;
                if (me.stamina >= 1.1) a.reel_power = me.slipping ? 0.0 : pol.reel_power;
            }
        } else if (pol.mode == PM_ROCKET_BOOST) {
            // Smooth coasting after rocket boost (low stance while safe, brace near end)
            a.stance = (step_k >= pol.active_ticks + 4) ? 0.85 : 0.0;
        }
        return a;
    }

    double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
    double next_st = clamp_val(me.stance + clamp_val(a.stance - me.stance,
                                                     -rules.stance_change_rate_per_sec * dt,
                                                     rules.stance_change_rate_per_sec * dt), 0.0, 1.0);
    double grip_est = lerp(rules.grip_light, rules.grip_braced, next_st);

    auto compute_track_whip = [&](int tseat, const Vec2& kdir, double aoff, double offset_mag) -> Vec2 {
        const auto& tgt = sim.players[tseat];
        Vec2 to_tgt = tgt.pos - me.ball_pos;
        double dist = length(to_tgt);
        double approx_spd = std::max(14.0, length(me.ball_vel) + 4.5);
        double lead_t = clamp_val(dist / approx_spd, 0.03, 0.40);
        Vec2 aim_pt = tgt.pos + tgt.vel * lead_t;
        if (offset_mag > 1e-4 && len2(kdir) > 0.1) aim_pt -= kdir * offset_mag;
        Vec2 rel = aim_pt - me.ball_pos;
        Vec2 desired_dir = normalize(rel, {1.0, 0.0});
        // Exact intercept velocity matching -> cancels lateral drift for dead-center cosImp ~ 0.95+!
        double target_spd = std::max(18.5, length(me.ball_vel) + 3.6);
        Vec2 v_des = desired_dir * target_spd;
        Vec2 steer = normalize(v_des - me.ball_vel, desired_dir);
        if (std::abs(aoff) > 1e-4) steer = rot2(steer, aoff);
        return steer;
    };

    // Time-consistent Stateful Burst Hysteresis:
    // Start a brand-new burst only at >= 16.0 stm (or urgent finish >= 10.0 / fast ball >= 8.5 m/s),
    // and NEVER abort mid-swing once burst_continuing is active (keep whipping smoothly down to 3.4 stm)!
    bool urgent_finish = false;
    if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive) {
        const auto& ut = sim.players[pol.target_seat];
        if (ut.hp <= 22.0 || nav.query_cliff_dist(ut.pos, sim.arena) < 1.2 || sim.arena.arena_radius <= 4.5) {
            urgent_finish = true;
        }
    }
    double burst_min_stm = urgent_finish ? 10.0 : 16.0;
    bool can_whip_burst = (step_k == 0 && !burst_continuing)
                              ? (me.stamina >= burst_min_stm || length(me.ball_vel) >= 8.5)
                              : (me.stamina >= 3.4);
    bool can_whip_emerg = (me.stamina >= 2.5);

    switch (pol.mode) {
        case PM_NONE:
        case PM_EXTRACT:
            break;

        case PM_SPRINT_TOW: {
            // Full 7.1 m/s stance=0.0 sprint! Tap tiny zero-slip reel ONLY at the exact ground-embed threshold
            // (0.03 if stamina < 2.0 so we NEVER drain stamina to 0 and ground-embed!).
            a.stance = 0.0;
            if (me.embed == EMB_AIR && length(me.ball_pos - me.pos) >= 2.45) {
                if (sim.arena.is_on_ground(me.ball_pos) && me.ball_z <= 0.08 &&
                    length(me.ball_vel) < 5.6 && me.stamina >= 0.05) {
                    a.reel_power = (me.stamina >= 2.0) ? 0.17 : 0.03;
                } else if (!sim.arena.is_on_ground(me.ball_pos) && me.ball_z <= 0.16 &&
                           length(me.ball_vel) < 5.6 && me.stamina >= 1.0) {
                    a.reel_power = 0.17;
                }
            }
            break;
        }

        case PM_GRAPPLE:
            a.stance = 0.0;
            a.reel_power = pol.reel_power;
            break;

        case PM_PARK_CLOSE: {
            // Pull SLOW ball smoothly inside 2.20m (NEVER brake a fast >= 8.5 m/s live attack ball!)
            if (me.embed == EMB_AIR && length(me.ball_pos - me.pos) > 2.20 &&
                length(me.ball_vel) < 8.5 && me.stamina >= 1.1) {
                a.stance = 0.90;
                a.reel_power = std::min(pol.reel_power, std::max(0.0, (grip_est - 2.0) / rules.reel_max_impulse));
            }
            break;
        }

        case PM_VOID_RESCUE: {
            a.stance = 1.0;
            double hang_est = (me.ball_z < -0.15) ? 21.0 : 3.0;
            double max_rp = me.slipping ? 0.0 : clamp_val((grip_est - hang_est - 2.0) / rules.reel_max_impulse, 0.0, 1.0);
            if (me.stamina >= 1.1) a.reel_power = std::min(pol.reel_power, max_rp);
            break;
        }

        case PM_JETPACK_SAVE: {
            if (!can_whip_emerg) break;
            Vec2 wdir = pol.fixed_whip;
            if (len2(wdir) < 1e-6) wdir = normalize(me.vel, normalize(me.pos, {1.0, 0.0}));
            a.whip_x = wdir.x;
            a.whip_y = wdir.y;
            a.whip_power = pol.whip_power;
            break;
        }

        case PM_ROCKET_BOOST: {
            // Astra's signature opening / chase recoil boost:
            // Whip OPPOSITE travel dir at stance 0.0 -> body launches forward at 12-15 m/s AND cocks ball behind us!
            if (me.embed == EMB_AIR && me.stamina >= 15.0) {
                Vec2 boost_dir = (len2(pol.fixed_move) > 0.1) ? pol.fixed_move : mv;
                a.move_x = boost_dir.x;
                a.move_y = boost_dir.y;
                a.stance = 0.0;
                Vec2 wdir = -boost_dir;
                a.whip_x = wdir.x;
                a.whip_y = wdir.y;
                a.whip_power = pol.whip_power;
            }
            break;
        }

        case PM_HAMMER_ORBIT: {
            // Olympic Hammer-Throw: accelerate tangentially along full chain arc -> auto-snap into foe at 20-26 m/s!
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR && can_whip_burst) {
                const auto& tgt = sim.players[pol.target_seat];
                Vec2 rel_b = me.ball_pos - me.pos;
                double bL = length(rel_b);
                Vec2 to_tgt = tgt.pos - me.pos;
                double d_tgt = length(to_tgt);
                Vec2 u_b = normalize(rel_b, {1.0, 0.0});
                Vec2 u_t = normalize(to_tgt, {1.0, 0.0});
                double cos_ang = dot(u_b, u_t);
                double sin_ang = cross2(u_b, u_t) * pol.orbit_sign;

                // Snap into foe cleanly for high cosImp (+0.92+), only holding tangential windup when truly point-blank & dead!
                double d_bt = length(tgt.pos - me.ball_pos);
                double bspd = length(me.ball_vel);
                bool has_power_or_runway = (bspd >= 7.5) || (d_bt >= 2.0);
                bool in_snap_window = has_power_or_runway && ((cos_ang > 0.45 && sin_ang > -0.15) || (d_bt < 3.6));
                if (in_snap_window) {
                    Vec2 steer = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.0);
                    a.whip_x = steer.x;
                    a.whip_y = steer.y;
                    double wp = pol.whip_power;
                    double rp = (bL > d_tgt + 0.6) ? pol.reel_power : 0.0;
                    if (pol.grip_cap) {
                        Vec2 net_f = -steer * (rules.whip_max_impulse * wp) + u_b * (rules.reel_max_impulse * rp);
                        double fn = length(net_f);
                        double lim = std::max(0.0, grip_est - 2.5);
                        if (fn > lim && fn > 1e-6) { wp *= lim / fn; rp *= lim / fn; }
                    }
                    a.whip_power = wp;
                    a.reel_power = rp;
                } else {
                    // Tangential acceleration along orbital arc (uses free chain centripetal tension!)
                    Vec2 tang = (pol.orbit_sign >= 0) ? Vec2{-u_b.y, u_b.x} : Vec2{u_b.y, -u_b.x};
                    // Slight outward blend if radius is too tight (< 3.8m) to widen runway!
                    Vec2 wdir = (bL < 3.8) ? normalize(tang * 0.82 + u_b * 0.35) : tang;
                    a.whip_x = wdir.x;
                    a.whip_y = wdir.y;
                    double wp = pol.whip_power;
                    if (pol.grip_cap) wp = std::min(wp, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
                    a.whip_power = wp;
                }
            }
            break;
        }

        case PM_WHIP_FIXED: {
            if (!can_whip_burst) break;
            a.whip_x = pol.fixed_whip.x;
            a.whip_y = pol.fixed_whip.y;
            double wp = pol.whip_power;
            if (pol.grip_cap) wp = std::min(wp, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
            a.whip_power = wp;
            break;
        }

        case PM_WAIT_THEN_WHIP: {
            if (step_k < pol.wait_ticks || me.stamina < 3.0) break;
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR) {
                Vec2 steer = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.0);
                a.whip_x = steer.x;
                a.whip_y = steer.y;
                double wp = pol.whip_power;
                if (pol.grip_cap) wp = std::min(wp, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
                a.whip_power = wp;
            }
            break;
        }

        case PM_WHIP_TRACK: {
            if (!can_whip_burst) break;
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR) {
                Vec2 steer = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.0);
                a.whip_x = steer.x;
                a.whip_y = steer.y;
                double wp = pol.whip_power;
                if (pol.grip_cap) wp = std::min(wp, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
                a.whip_power = wp;
            }
            break;
        }

        case PM_WALL_CRUSH_DRIVE: {
            if (!can_whip_emerg) break;
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR) {
                Vec2 steer = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.24);
                a.whip_x = steer.x;
                a.whip_y = steer.y;
                double wp = pol.whip_power;
                if (pol.grip_cap) wp = std::min(wp, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
                a.whip_power = wp;
            }
            break;
        }

        case PM_SOL_RAILGUN: {
            // Sol's signature 3-stage Railgun:
            //   Stage 1   (ball behind & slow): cheap reel=0.90 (1.1 stm/t) launches ball to ~10.5 m/s
            //   Stage 1.5 (orbit_sign==1, coast-regen): glide past shoulder at 9-14 m/s while regenerating +1.7 stm/t!
            //   Stage 2   (crossed shoulder or close): FULL whip=1.0 dead-center afterburner -> 22-30 m/s!
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR) {
                const auto& tgt = sim.players[pol.target_seat];
                Vec2 to_tgt = normalize(tgt.pos - me.pos, {1.0, 0.0});
                Vec2 rel_b = me.ball_pos - me.pos;
                double bL = length(rel_b);
                double proj = dot(rel_b, to_tgt);
                double bspd = length(me.ball_vel);
                double fwd_spd = dot(me.ball_vel, to_tgt);
                double d_bt = length(tgt.pos - me.ball_pos);
                if (proj < -0.55 && bL > 1.3 && bspd < 10.5) {
                    a.stance = 1.0;
                    if (me.stamina >= 1.1) {
                        double rp = 0.90;
                        if (pol.grip_cap) rp = std::min(rp, std::max(0.0, (grip_est - 2.0) / rules.reel_max_impulse));
                        a.reel_power = rp;
                    }
                } else if (pol.orbit_sign == 1 && proj < -0.15 && fwd_spd >= 9.0 && bspd <= 14.5 &&
                           d_bt > 3.6 && me.ball_z > 0.18 && me.stamina < 65.0) {
                    // Stage 1.5: FREE COAST-REGEN! Air drag is only 0.25/s while stamina regens +1.7/tick!
                    a.stance = 1.0;
                } else if (can_whip_burst) {
                    Vec2 steer = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.0);
                    a.stance = 1.0;
                    a.whip_x = steer.x;
                    a.whip_y = steer.y;
                    double wp = pol.whip_power;
                    if (pol.grip_cap) wp = std::min(wp, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
                    a.whip_power = wp;
                }
            }
            break;
        }

        case PM_LOAD_BEHIND: {
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR) {
                const auto& tgt = sim.players[pol.target_seat];
                if (step_k < pol.wait_ticks) {
                    Vec2 away_tgt = normalize(me.pos - tgt.pos, {1.0, 0.0});
                    Vec2 wdir = rot2(away_tgt, pol.orbit_sign * 0.58);
                    double bdist = length(me.ball_pos - me.pos);
                    if (bdist > 2.4 && dot(me.ball_pos - me.pos, -away_tgt) > 0.5) {
                        if (me.stamina >= 1.1) a.reel_power = 0.95;
                    } else if (can_whip_burst) {
                        a.whip_x = wdir.x;
                        a.whip_y = wdir.y;
                        a.whip_power = std::min(0.95, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
                    }
                } else {
                    Vec2 to_tgt = normalize(tgt.pos - me.pos, {1.0, 0.0});
                    Vec2 rel_b = me.ball_pos - me.pos;
                    if (dot(rel_b, to_tgt) < -0.5 && length(rel_b) > 1.3 && length(me.ball_vel) < 10.5) {
                        if (me.stamina >= 1.1) a.reel_power = 0.90;
                    } else if (me.stamina >= 3.0) {
                        Vec2 steer = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.0);
                        a.whip_x = steer.x;
                        a.whip_y = steer.y;
                        a.whip_power = std::min(1.0, std::max(0.0, (grip_est - 2.0) / rules.whip_max_impulse));
                    }
                }
            }
            break;
        }

        case PM_SD_TIGHT_SWEEP: {
            if (me.embed == EMB_AIR) {
                double br = length(me.ball_pos);
                double bdist = length(me.ball_pos - me.pos);
                if (br > sim.arena.arena_radius - 0.45 || bdist > std::max(1.6, sim.arena.arena_radius * 0.80)) {
                    if (me.stamina >= 1.1) {
                        a.reel_power = std::min(0.90, std::max(0.0, (grip_est - 4.0) / rules.reel_max_impulse));
                    }
                } else if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && can_whip_burst) {
                    Vec2 steer = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.0);
                    a.whip_x = steer.x;
                    a.whip_y = steer.y;
                    double wp = pol.whip_power;
                    double rp = pol.reel_power;
                    Vec2 dir_p = normalize(me.ball_pos - me.pos, {1.0, 0.0});
                    Vec2 net_f = -steer * (rules.whip_max_impulse * wp) + dir_p * (rules.reel_max_impulse * rp);
                    double fn = length(net_f);
                    double lim = std::max(0.0, grip_est - 3.0);
                    if (fn > lim && fn > 1e-6) { wp *= lim / fn; rp *= lim / fn; }
                    a.whip_power = wp;
                    a.reel_power = rp;
                }
            }
            break;
        }

        case PM_REEL_SNIPE: {
            if (me.stamina >= 1.1) {
                double rp = pol.reel_power;
                if (pol.grip_cap) rp = std::min(rp, std::max(0.0, (grip_est - 2.0) / rules.reel_max_impulse));
                a.reel_power = rp;
            }
            break;
        }

        case PM_TURBO_COMBO: {
            if (!can_whip_burst) break;
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR) {
                Vec2 wdir = compute_track_whip(pol.target_seat, pol.kill_push_dir, pol.aim_angle_offset, 0.0);
                double wp = pol.whip_power;
                double rp = pol.reel_power;
                if (pol.grip_cap) {
                    Vec2 dir_p = normalize(me.ball_pos - me.pos, {1.0, 0.0});
                    Vec2 net_f = -wdir * (rules.whip_max_impulse * wp) + dir_p * (rules.reel_max_impulse * rp);
                    double fn = length(net_f);
                    double lim = std::max(0.0, grip_est - 2.5);
                    if (fn > lim && fn > 1e-6) { wp *= lim / fn; rp *= lim / fn; }
                }
                a.whip_x = wdir.x;
                a.whip_y = wdir.y;
                a.whip_power = wp;
                a.reel_power = rp;
            }
            break;
        }

        case PM_PARRY: {
            if (pol.target_seat >= 0 && sim.players[pol.target_seat].alive && me.embed == EMB_AIR) {
                const auto& foe = sim.players[pol.target_seat];
                double d_bb = length(foe.ball_pos - me.ball_pos);
                double t_int = clamp_val(d_bb / std::max(11.0, length(foe.ball_vel) + 11.0), 0.03, 0.28);
                Vec2 intercept = foe.ball_pos + foe.ball_vel * t_int;
                Vec2 wdir = normalize((intercept - me.ball_pos) - me.ball_vel * 0.22, normalize(intercept - me.ball_pos));
                if (me.stamina >= 2.0) {
                    a.whip_x = wdir.x;
                    a.whip_y = wdir.y;
                    a.whip_power = pol.whip_power;
                }
                Vec2 to_me = normalize(me.pos - me.ball_pos, {1.0, 0.0});
                if (dot(wdir, to_me) > 0.45 && me.stamina >= 1.1) a.reel_power = pol.reel_power;
            }
            break;
        }
    }
    return a;
}

// =========================================================================
// Best Kill Push Direction (Wall-Crush & Cliff/Pit Priority)
// =========================================================================
Vec2 find_kill_push_dir(const FastSim& sim, int foe_seat, const NavField& nav,
                        double& out_hazard_urgency, bool& out_wall_crush_opp) {
    const auto& foe = sim.players[foe_seat];
    out_hazard_urgency = 0.0;
    out_wall_crush_opp = false;
    Vec2 best_dir = {0.0, 0.0};
    double best_score = 0.0;

    double foe_margin = nav.query_cliff_dist(foe.pos, sim.arena);
    if (foe_margin < 4.5) {
        Vec2 cliff_dir = -nav.query_safe_dir(foe.pos, sim.arena);
        double sc = (4.5 - foe_margin) * 3.0;
        if (foe.slipping) sc *= 1.65;
        if (sc > best_score) { best_score = sc; best_dir = cliff_dir; }
    }

    Vec2 obs_pt;
    double obs_r = 0.0;
    double obs_dist = sim.arena.nearest_obstacle_info(foe.pos, obs_pt, obs_r) - 0.82;
    if (obs_dist < 2.8) {
        Vec2 wall_dir = normalize(obs_pt - foe.pos, {1.0, 0.0});
        double sc = (2.8 - obs_dist) * 6.5;
        if (sc > best_score) {
            best_score = sc;
            best_dir = wall_dir;
            out_wall_crush_opp = true;
        }
    }

    out_hazard_urgency = best_score;
    return best_dir;
}

// =========================================================================
// Rollout Evaluation (v6: Zero-Embed, Guard-Break Convex Damage, Fast Center Rush)
// =========================================================================
double evaluate_rollout(const FastSim& init_sim, const FastSim& end_sim, const StepStats& st,
                        int my_seat, int primary_target, const Rules& rules, const NavField& nav,
                        int horizon, int first_ko_tick, int me_death_tick, int slip_ticks,
                        double future_r_4s) {
    double score = 0.0;

    const auto& me0 = init_sim.players[my_seat];
    const auto& me = end_sim.players[my_seat];

    int init_alive_enemies = 0;
    for (int j = 0; j < init_sim.n; ++j) {
        if (j != my_seat && init_sim.players[j].alive && init_sim.players[j].team != me0.team) {
            ++init_alive_enemies;
        }
    }
    bool is_ffa = (init_alive_enemies >= 2);
    bool on_bridge_end = end_sim.arena.is_on_bridge(me.pos);

    // 1. Survival
    if (st.me_died || !me.alive) {
        score -= 15500.0;
        if (me_death_tick >= 0) score += static_cast<double>(me_death_tick - init_sim.tick) * 70.0;
        if (st.me_self_cliff) score -= 4500.0;
        if (st.me_wall_crushed) score -= 2200.0;
    } else {
        double base_hp_pen = is_ffa ? 14.5 : 13.0;
        double hp_mult = base_hp_pen * (1.0 + 1.65 * std::max(0.0, 1.0 - me.hp / rules.max_hp));
        score -= st.dmg_taken * hp_mult;

        double min_m = st.min_me_margin;
        double warn_thresh = st.min_margin_on_bridge ? 0.68 : 1.30;
        if (min_m < warn_thresh) {
            double d = warn_thresh - std::max(0.0, min_m);
            score -= 80.0 * d * d;
        }
        if (min_m < 0.52) {
            double d = 0.52 - std::max(0.0, min_m);
            score -= 540.0 * d * d;
        }

        // Shrink-aware braking stopping check (ensures rocket boosts are 100% cliff-safe!)
        Vec2 sdir = nav.query_safe_dir(me.pos, end_sim.arena);
        Vec2 brake_dir = (length(me.vel) > 0.6) ? normalize(-me.vel * 0.6 + sdir * 0.4, sdir) : sdir;
        Vec2 stop_pos = estimate_stop_pos(me, rules, brake_dir);
        double stop_r = future_radius(rules, end_sim.tick, end_sim.arena.arena_radius, 6);
        double stop_m = std::min(nav.query_cliff_dist(stop_pos, end_sim.arena), stop_r - length(stop_pos));
        if (stop_m <= 0.0 || !end_sim.arena.is_on_ground_at_r(stop_pos, stop_r)) {
            score -= 5800.0 + std::abs(stop_m) * 800.0;
        } else if (stop_m < (end_sim.arena.is_on_bridge(stop_pos) ? 0.50 : 0.85)) {
            double d = (end_sim.arena.is_on_bridge(stop_pos) ? 0.50 : 0.85) - stop_m;
            score -= 380.0 * d * d;
        }

        double end_m = nav.query_cliff_dist(me.pos, end_sim.arena);
        if (!on_bridge_end) score += std::min(end_m, 2.0) * 7.5;
        else score += std::min(end_m, 1.0) * 14.0;

        // Allow controlled slipping during safe rocket boosts on wide ground (stop_m >= 1.3)!
        if (slip_ticks > 0) {
            double slip_w = (stop_m < 1.4 || min_m < 1.1) ? 75.0 : 1.5;
            score -= slip_ticks * slip_w;
        }
        if (me.slipping && stop_m < 1.5) score -= 115.0;

        // Trajectory-wide Anti-Wall-Crush penalty
        if (st.max_wall_risk > 0.0) {
            score -= std::min(1350.0, 180.0 * st.max_wall_risk);
        }

        // Immediate Over-Void Ball Penalty
        double void_mult = (end_sim.arena.arena_radius <= 5.5) ? 2.2 : 1.0;
        if (st.ball_void_ticks > 0) score -= void_mult * st.ball_void_ticks * 12.0;
        if (st.min_ball_z_void < 0.20) {
            double depth = 0.20 - st.min_ball_z_void;
            score -= void_mult * (160.0 * depth + 220.0 * depth * depth);
        }
        if (me.embed == EMB_AIR && !end_sim.arena.is_on_ground(me.ball_pos)) {
            if (me.ball_z < 0.45) score -= void_mult * (0.45 - me.ball_z) * 180.0;
            if (me.ball_vz < -0.8) score -= void_mult * (-me.ball_vz) * 24.0;
        }

        // ZERO-EMBED DISCIPLINE + NON-STALLING EXTRACTION (Fixes 5/7 deaths in P2!)
        if (me0.embed == EMB_AIR && (st.me_new_embed || me.embed != EMB_AIR)) {
            score -= 650.0;  // Getting embedded against Astra/Sol is lethal!
        } else if (me0.embed != EMB_AIR) {
            score -= st.embed_ticks * 42.0;  // Extract ASAP!
            if (me.embed == EMB_AIR) {
                score += 950.0;  // HUGE reward for freeing our weapon!
            } else {
                score += me.extract_progress * 420.0;
                if (me.extract_progress < 0.15) score -= 450.0;  // NEVER stall at 0% extraction!
            }
        } else if (me.embed == EMB_AIR) {
            double bdist = length(me.ball_pos - me.pos);
            if (bdist >= rules.embed_min_dist - 0.05 && end_sim.arena.is_on_ground(me.ball_pos) &&
                me.ball_z <= 0.06 && length(me.ball_vel) < rules.ground_embed_speed &&
                me.reel_power_eff <= 0.01 && me.whip_power_eff <= 0.01) {
                score -= 45.0;  // Only warn when truly idle & on the exact verge of ground-embed!
            }
        }
    }

    // 2. Kills, Guard-Break High-Velocity Hits, Wall Crushes & Credit-Stealing
    int alive_enemies = 0;
    for (int j = 0; j < end_sim.n; ++j) {
        if (j == my_seat || init_sim.players[j].team == me0.team) continue;
        if (!init_sim.players[j].alive) continue;

        if (st.enemy_killed_by_me[j]) {
            score += 2200.0;
            if (first_ko_tick >= 0) score += static_cast<double>(init_sim.tick + horizon - first_ko_tick) * 30.0;
        } else if (st.enemy_died[j]) {
            score += 150.0;
        }

        // Strongly convex hit-speed valuation: punish < 7 dmg cooldown-wasting grazes, massively reward 14-35 dmg guard-breakers!
        if (st.dmg_dealt[j] > 0.0) {
            double finish_boost = (init_sim.players[j].hp < 50.0) ? 1.80 : 1.0;
            double msh = st.max_single_hit[j];
            if (msh < 7.0 && !st.enemy_killed_by_me[j] && !st.extract_interrupted[j]) {
                // Weak graze on healthy inland foe wastes 6-tick hit_cooldown & bounces our ball back!
                bool healthy_inland = (init_sim.players[j].hp >= 35.0 &&
                                       nav.query_cliff_dist(init_sim.players[j].pos, init_sim.arena) >= 1.8 &&
                                       !init_sim.players[j].slipping);
                double graze_w = healthy_inland ? 0.8 : 2.8;
                score += st.dmg_dealt[j] * graze_w * finish_boost;
            } else {
                double eff_rate = (msh < 11.0) ? 9.5 : (is_ffa ? 14.5 : 16.0);
                score += st.dmg_dealt[j] * eff_rate * finish_boost;
                if (msh > 11.0) {
                    score += (msh - 11.0) * 18.0 * finish_boost;  // Massive reward for breaking stance=1.0 guard!
                }
                if (msh > 18.0) {
                    score += (msh - 18.0) * 12.0 * finish_boost;  // Sol-tier 20-35 dmg cannon finisher bonus!
                }
            }
        }

        if (st.extract_interrupted[j]) score += 260.0;

        if (st.clash_with[j]) {
            const auto& foe0 = init_sim.players[j];
            Vec2 to_me = normalize(me0.pos - foe0.ball_pos, {1.0, 0.0});
            double incoming = dot(foe0.ball_vel, to_me);
            if (incoming > 5.0 && length(foe0.ball_pos - me0.pos) < 9.5) {
                score += 190.0 + incoming * 10.5;
            } else {
                score += 14.0;
            }
        }

        if (end_sim.players[j].alive) {
            ++alive_enemies;
            const auto& foe0 = init_sim.players[j];
            const auto& foe = end_sim.players[j];
            bool we_had_credit = (foe0.last_attacker == my_seat && (init_sim.tick - foe0.last_hit_tick) <= rules.kill_credit_ticks - 15) ||
                                 (foe0.last_toucher == my_seat && (init_sim.tick - foe0.last_touch_tick) <= rules.touch_credit_ticks - 10);
            bool we_now_credit = (foe.last_attacker == my_seat && (end_sim.tick - foe.last_hit_tick) <= rules.kill_credit_ticks) ||
                                 (foe.last_toucher == my_seat && (end_sim.tick - foe.last_touch_tick) <= rules.touch_credit_ticks);

            double fm0 = nav.query_cliff_dist(foe0.pos, init_sim.arena);
            double fm1 = nav.query_cliff_dist(foe.pos, end_sim.arena);
            if (st.touch_dealt[j] || st.dmg_dealt[j] > 0.0) {
                Vec2 fsdir = nav.query_safe_dir(foe.pos, end_sim.arena);
                Vec2 fstop = estimate_stop_pos(foe, rules, fsdir);
                double fstop_r = future_radius(rules, end_sim.tick, end_sim.arena.arena_radius, 6);
                if (!end_sim.arena.is_on_ground_at_r(fstop, fstop_r) && we_now_credit) {
                    score += 1000.0;
                }
                if (fm1 < fm0 && fm1 < 2.6 && st.max_single_hit[j] >= 8.0) score += (fm0 - fm1) * 130.0;
                if (foe.slipping && !foe0.slipping && st.max_single_hit[j] >= 8.0) score += 115.0 + (fm1 < 2.4 ? 135.0 : 0.0);
                if ((fm1 < 1.6 || foe.slipping || foe.hp < 28.0) && !we_had_credit) {
                    score += 185.0;
                }
            }
            // High-speed kinetic momentum shaping (ONLY for truly fast >= 12 m/s balls in reach!)
            if (j == primary_target && me.alive && me.embed == EMB_AIR) {
                double d_pm = length(foe.pos - me.pos);
                double bspd = length(me.ball_vel);
                if (d_pm <= rules.chain_length + 1.2 && bspd >= 11.0 && length(me.ball_pos - me.pos) < rules.chain_length - 0.35) {
                    Vec2 to_foe = normalize(foe.pos - me.ball_pos, {1.0, 0.0});
                    double closing = dot(me.ball_vel - foe.vel, to_foe);
                    if (closing > 10.0) {
                        score += std::min(closing - 8.0, 20.0) * 1.4;
                    }
                }
            }
        }
    }

    if (!me.alive) return score;

    // 3. King-of-the-Hill Bridge Center Ownership & Sudden Death Origin Dominance
    double nav_d = nav.query_nav_dist(me.pos);
    double r_dist = length(me.pos);
    bool sudden_death_prep = (end_sim.tick >= rules.sudden_death_tick - 110) || (end_sim.arena.arena_radius <= 5.2);
    bool opening_rush = (init_sim.tick < 60 && nav_d > 4.2);

    if (sudden_death_prep) {
        bool sd_tight = (end_sim.arena.arena_radius < 3.0);
        double sd_urgency = sd_tight ? 210.0 : 75.0;
        score -= r_dist * sd_urgency;
        score += me.stance * (sd_tight ? 62.0 : 38.0);
        for (int j = 0; j < end_sim.n; ++j) {
            if (j == my_seat || !end_sim.players[j].alive || end_sim.players[j].team == me.team) continue;
            double foe_r = length(end_sim.players[j].pos);
            score += clamp_val(foe_r - r_dist, -2.5, 2.5) * 32.0;
        }
    } else if (end_sim.arena.has_bridges) {
        // King-of-the-Hill on lake_isles / snow_peaks: sprint onto center island (nav_d <= 3.0) and NEVER leave it!
        double outer_nav = std::max(0.0, nav_d - 3.0);
        double outer_w = opening_rush ? 42.0 : 34.0;
        score -= outer_nav * outer_w + std::min(nav_d, 3.0) * 3.0;
        if (on_bridge_end && nav_d > 3.2) score -= 22.0;  // Cross bridges decisively; never camp on them!
        if (r_dist > future_r_4s - 1.6) {
            double excess = r_dist - (future_r_4s - 1.6);
            score -= 68.0 * excess + 34.0 * excess * excess;
        }
    } else {
        double outer_nav = std::max(0.0, nav_d - 3.8);
        double outer_w = opening_rush ? 22.0 : 9.5;
        score -= outer_nav * outer_w + std::min(nav_d, 3.8) * 1.6;
        if (r_dist > future_r_4s - 1.6) {
            double excess = r_dist - (future_r_4s - 1.6);
            score -= 68.0 * excess + 34.0 * excess * excess;
        }
    }

    // 4. FFA Anti-Sandwich & Predatory Hunting
    if (alive_enemies >= 2) {
        Vec2 dirs[MAX_P];
        int near_cnt = 0;
        for (int j = 0; j < end_sim.n; ++j) {
            if (j == my_seat || !end_sim.players[j].alive || end_sim.players[j].team == me.team) continue;
            if (length(end_sim.players[j].pos - me.pos) < 8.0) {
                dirs[near_cnt++] = normalize(end_sim.players[j].pos - me.pos);
            }
        }
        // Never evacuate the center island of a bridge map just because foes sit on opposite bridges!
        double sand_scale = (end_sim.arena.has_bridges && nav_d < 4.2) ? 0.25 : 1.0;
        for (int a = 0; a < near_cnt; ++a) {
            for (int b = a + 1; b < near_cnt; ++b) {
                double dp = dot(dirs[a], dirs[b]);
                if (dp < -0.25) score -= (-dp - 0.25) * 135.0 * sand_scale;
            }
        }
    }

    if (primary_target >= 0 && end_sim.players[primary_target].alive && !sudden_death_prep) {
        const auto& foe = end_sim.players[primary_target];
        double d_foe = length(foe.pos - me.pos);
        double hunt_mult = (me.hp > 35.0 && me.stamina > 20.0) ? ((alive_enemies == 1) ? 14.5 : 13.0) : 5.5;
        // On bridge maps, hold center island and snipe bridge-crossers instead of chasing onto outer islands!
        if (end_sim.arena.has_bridges && nav_d < 4.0 && nav.query_nav_dist(foe.pos) > 4.5) {
            hunt_mult *= 0.30;
        }
        if (d_foe > 5.0) score -= (d_foe - 5.0) * hunt_mult;
        else if (d_foe < 2.6) score -= (2.6 - d_foe) * 9.0;

        double me_m = nav.query_cliff_dist(me.pos, end_sim.arena);
        double foe_m = nav.query_cliff_dist(foe.pos, end_sim.arena);
        score += clamp_val(me_m - foe_m, -3.0, 3.0) * 7.0;

        // Runway / Orbital Energy Bonus: reward having fast ball (>= 11 m/s) OR cocked behind shoulder!
        if (me.embed == EMB_AIR && end_sim.arena.is_on_ground(me.ball_pos) && d_foe <= 8.2) {
            double bspd = length(me.ball_vel);
            if (bspd >= 11.0 && me.ball_z >= 0.20) score += std::min(bspd - 9.0, 14.0) * 1.5;
            Vec2 to_foe = normalize(foe.pos - me.pos, {1.0, 0.0});
            double b_proj = dot(me.ball_pos - me.pos, to_foe);
            if (b_proj < -1.2 && b_proj > -5.6 && length(me.ball_pos - me.pos) < 5.9) {
                score += 12.0;
            }
        }
    }

    // 5. Sol-Style High-Reserve Stamina Discipline (keep 40-65 stamina without over-hoarding!)
    auto stam_val = [](double s) -> double {
        double v = 0.0;
        v += std::min(s, 30.0) * 4.8;
        if (s > 30.0) v += std::min(s - 30.0, 35.0) * 2.55;
        if (s > 65.0) v += std::min(s - 65.0, 25.0) * 1.05;
        if (s > 90.0) v += (s - 90.0) * 0.25;
        return v;
    };
    score += stam_val(me.stamina) - stam_val(me0.stamina);
    if (me.stamina < 12.0 && me0.stamina < 20.0 && me0.embed == EMB_AIR) {
        score -= (12.0 - me.stamina) * 6.0;
    }

    // 6. Ball readiness (safe close park < 2.25m when slow, or aloft!)
    if (me.embed == EMB_AIR && end_sim.arena.is_on_ground(me.ball_pos)) {
        if (length(me.ball_pos - me.pos) < 2.25 && length(me.ball_vel) < 9.5) score += 7.0;
        else if (me.ball_z >= 0.25) score += 3.5;
    }

    // 7. Defensive stance readiness against close fast enemy ball
    for (int j = 0; j < end_sim.n; ++j) {
        if (j == my_seat || !end_sim.players[j].alive || end_sim.players[j].team == me.team) continue;
        const auto& foe = end_sim.players[j];
        if (foe.embed == EMB_AIR && length(foe.ball_pos - me.pos) < 6.0 && length(foe.ball_vel) > 8.5) {
            score += me.stance * 14.0;
            break;
        }
    }

    return score;
}

// =========================================================================
// Run Multi-Tick Rollout
// =========================================================================
double run_rollout(const FastSim& base_sim, const CandidatePolicy& pol, int my_seat, int primary_target,
                   const Rules& rules, const NavField& nav, const MatchTracker& tracker,
                   int horizon, bool hostile, double future_r_4s, bool burst_continuing,
                   Action* out_first_action = nullptr) {
    FastSim sim = base_sim;
    StepStats total_st;
    int first_ko_tick = -1;
    int me_death_tick = -1;
    int slip_ticks = 0;

    for (int k = 0; k < horizon; ++k) {
        Action acts[MAX_P];
        for (int i = 0; i < sim.n; ++i) {
            if (!sim.players[i].alive) continue;
            if (i == my_seat) {
                acts[i] = eval_policy_action(pol, sim, my_seat, k, rules, nav, burst_continuing);
                if (k == 0 && out_first_action) *out_first_action = acts[i];
            } else {
                acts[i] = predict_opponent_action(sim, i, my_seat, k, rules, nav, tracker, hostile);
            }
        }

        StepStats st;
        sim.step(acts, rules, my_seat, &st);

        total_st.dmg_taken += st.dmg_taken;
        total_st.ball_void_ticks += st.ball_void_ticks;
        total_st.embed_ticks += st.embed_ticks;
        if (st.max_wall_risk > total_st.max_wall_risk) total_st.max_wall_risk = st.max_wall_risk;
        if (st.min_me_margin < total_st.min_me_margin) {
            total_st.min_me_margin = st.min_me_margin;
            total_st.min_margin_on_bridge = st.min_margin_on_bridge;
        }
        if (st.min_ball_z_void < total_st.min_ball_z_void) total_st.min_ball_z_void = st.min_ball_z_void;
        if (st.me_died && !total_st.me_died) {
            total_st.me_died = true;
            me_death_tick = sim.tick;
        }
        if (st.me_self_cliff) total_st.me_self_cliff = true;
        if (st.me_wall_crushed) total_st.me_wall_crushed = true;
        if (st.me_new_embed) total_st.me_new_embed = true;
        if (sim.players[my_seat].alive && sim.players[my_seat].slipping) ++slip_ticks;

        for (int j = 0; j < sim.n; ++j) {
            total_st.dmg_dealt[j] += st.dmg_dealt[j];
            if (st.max_single_hit[j] > total_st.max_single_hit[j]) total_st.max_single_hit[j] = st.max_single_hit[j];
            if (st.touch_dealt[j]) total_st.touch_dealt[j] = true;
            if (st.clash_with[j]) total_st.clash_with[j] = true;
            if (st.extract_interrupted[j]) total_st.extract_interrupted[j] = true;
            if (st.enemy_died[j]) total_st.enemy_died[j] = true;
            if (st.enemy_killed_by_me[j]) {
                total_st.enemy_killed_by_me[j] = true;
                if (first_ko_tick < 0) first_ko_tick = sim.tick;
            }
        }
        if (total_st.me_died) break;
    }

    return evaluate_rollout(base_sim, sim, total_st, my_seat, primary_target, rules, nav,
                            horizon, first_ko_tick, me_death_tick, slip_ticks, future_r_4s);
}

// =========================================================================
// Main Decision Planner
// =========================================================================
struct BotBrain {
    Rules rules;
    NavField nav;
    MatchTracker tracker;
    bool burst_active = false;
    int burst_idle_ticks = 0;

    struct TargetInfo {
        int seat = -1;
        double priority = -1e9;
        double dist = 1e9;
        Vec2 kill_dir = {0.0, 0.0};
        double hazard_urg = 0.0;
        bool wall_crush_opp = false;
    };
    struct ScoredCand { int idx; double score; };

    std::vector<TargetInfo> targets;
    std::vector<CandidatePolicy> cands;
    std::vector<ScoredCand> scored;
    std::vector<CandidatePolicy> finalists;

    BotBrain() {
        targets.reserve(MAX_P);
        cands.reserve(150);
        scored.reserve(150);
        finalists.reserve(32);
    }

    Action decide(const FastSim& obs_sim, int my_seat) {
        double t_start = cpu_time_ms();
        double cpu_budget_ms = (obs_sim.tick == 0) ? 55.0 : 14.5;

        FastSim sim = obs_sim;
        tracker.update(sim, rules);
        nav.maybe_rebuild(sim.arena, rules.player_radius);

        const FastPlayer& me = sim.players[my_seat];
        if (obs_sim.tick == 0) {
            burst_active = false;
            burst_idle_ticks = 0;
        }
        if (!me.alive) return Action{};

        double future_r_4s = future_radius(rules, sim.tick, sim.arena.arena_radius, 80);

        // 1. Target ranking + Long-Range Ballistic Threat Detection
        targets.clear();
        int incoming_threat_seat = -1;
        double max_threat = 0.0;
        bool fast_missile_alert = false;

        for (int j = 0; j < sim.n; ++j) {
            if (j == my_seat || !sim.players[j].alive || sim.players[j].team == me.team) continue;
            const auto& foe = sim.players[j];
            TargetInfo ti;
            ti.seat = j;
            ti.dist = length(foe.pos - me.pos);
            ti.kill_dir = find_kill_push_dir(sim, j, nav, ti.hazard_urg, ti.wall_crush_opp);

            double prio = 24.0 - ti.dist * 1.8;
            prio += ti.hazard_urg * 3.2;
            if (ti.wall_crush_opp) prio += 16.0;
            if (foe.embed != EMB_AIR) prio += 24.0;
            if (foe.slipping) prio += 16.0;
            if (foe.hp < 55.0) prio += (55.0 - foe.hp) * 0.48;
            if (ti.dist <= rules.chain_length + 1.5) prio += 12.0;

            bool we_have_credit = (foe.last_attacker == my_seat && (sim.tick - foe.last_hit_tick) <= rules.kill_credit_ticks - 15) ||
                                  (foe.last_toucher == my_seat && (sim.tick - foe.last_touch_tick) <= rules.touch_credit_ticks - 10);
            if (!we_have_credit && (nav.query_cliff_dist(foe.pos, sim.arena) < 1.8 || foe.hp < 30.0)) {
                prio += 22.0;
            }
            for (int k = 0; k < sim.n; ++k) {
                if (k == my_seat || k == j || !sim.players[k].alive) continue;
                if (length(sim.players[k].pos - foe.pos) < 6.0) { prio += 8.0; break; }
            }
            ti.priority = prio;
            targets.push_back(ti);

            if (foe.embed == EMB_AIR && foe.ball_z >= -0.65) {
                Vec2 rel = me.pos - foe.ball_pos;
                double bd = length(rel);
                Vec2 rvel = foe.ball_vel - me.vel;
                double rspd2 = len2(rvel);
                double bspd = length(foe.ball_vel);
                double closing = dot(rvel, normalize(rel, {1.0, 0.0}));
                double t_ca = (rspd2 > 1e-4) ? clamp_val(dot(rel, rvel) / rspd2, 0.0, 0.70) : 0.0;
                double d_miss = length(rel - rvel * t_ca);

                bool ballistic_hit = (bd < 13.0 && bspd > 7.5 && t_ca > 0.01 && t_ca < 0.65 && d_miss < 2.65);
                bool close_threat = (bd < 6.5 && (closing > 3.5 || (bd < 3.6 && foe.stamina > 18.0)));
                if (ballistic_hit || close_threat) {
                    double thr = (13.0 - std::min(bd, 13.0)) * 1.5 + std::max(0.0, closing) * 1.4;
                    if (ballistic_hit && bspd > 13.5) { thr += 20.0; fast_missile_alert = true; }
                    if (thr > max_threat) { max_threat = thr; incoming_threat_seat = j; }
                }
            }
        }
        std::sort(targets.begin(), targets.end(), [](const TargetInfo& a, const TargetInfo& b) {
            return a.priority > b.priority;
        });
        int primary = targets.empty() ? -1 : targets[0].seat;

        // 2. Structured Tactical Candidate Generation
        cands.clear();
        Vec2 safe_d = nav.query_safe_dir(me.pos, sim.arena);
        Vec2 nav_d = nav.query_nav_dir(me.pos);
        double me_margin = nav.query_cliff_dist(me.pos, sim.arena);
        Vec2 near_obs_pt;
        double near_obs_r = 0.0;
        double me_obs_d = sim.arena.nearest_obstacle_info(me.pos, near_obs_pt, near_obs_r) - rules.player_radius;
        bool wall_near = (me_obs_d < 2.0);

        bool ball_over_void = (me.embed == EMB_AIR) && !sim.arena.is_on_ground(me.ball_pos);
        bool ball_near_sd_rim = (me.embed == EMB_AIR) && (sim.arena.arena_radius <= 5.5) &&
                                (length(me.ball_pos) > sim.arena.arena_radius - 0.55);
        bool ball_void_risk = (me.embed == EMB_AIR) && (me.ball_z < 0.05 || ball_over_void || ball_near_sd_rim);

        bool on_bridge = sim.arena.is_on_bridge(me.pos);
        bool edge_risk = (me_margin < 1.7 && !on_bridge) || (on_bridge && me_margin < 0.68) ||
                         me.slipping || (length(me.pos) > future_r_4s - 1.5);
        bool sudden_death_prep = (sim.tick >= rules.sudden_death_tick - 110) || (sim.arena.arena_radius <= 5.2);

        auto add = [&](const CandidatePolicy& p) { cands.push_back(p); };

        // A. Embedded states (NEVER stall extraction!)
        if (me.embed != EMB_AIR) {
            MoveMode mms[] = {MM_SAFE, MM_NAV, MM_BRAKE, MM_AWAY_WALL, MM_DODGE_BALL};
            for (MoveMode mm : mms) {
                if (mm == MM_AWAY_WALL && !wall_near) continue;
                CandidatePolicy p;
                p.mode = PM_EXTRACT;
                p.move_mode = mm;
                p.stance = 1.0;
                p.reel_power = 1.0;
                p.active_ticks = 14;
                p.target_seat = (incoming_threat_seat >= 0) ? incoming_threat_seat : primary;
                p.orbit_sign = 1;
                add(p);
                if (mm == MM_DODGE_BALL) { p.orbit_sign = -1; add(p); }
            }
            // ONLY grapple when genuinely near a cliff/pit AND ball is anchored safely inland (NEVER abort inland extraction!)
            if (me_margin < 1.6 && sim.arena.ground_margin(me.ball_pos) > me_margin + 0.8) {
                for (double rp : {0.75, 1.0}) {
                    CandidatePolicy p;
                    p.mode = PM_GRAPPLE;
                    p.move_mode = MM_NAV;
                    p.stance = 0.0;
                    p.reel_power = rp;
                    p.active_ticks = 4; add(p);
                }
            }
            if (incoming_threat_seat >= 0 && (fast_missile_alert || me.extract_progress < 0.05)) {
                for (int sgn : {-1, 1}) {
                    CandidatePolicy p;
                    p.mode = PM_NONE;
                    p.move_mode = MM_DODGE_BALL;
                    p.stance = 0.0;
                    p.target_seat = incoming_threat_seat;
                    p.orbit_sign = sgn;
                    add(p);
                }
            }
        } else {
            // B. Survival, Full-Speed Sprint-Tow (ZERO ground-embed at 7.1 m/s!), Anti-Wall Escape & Recovery
            bool sd_endgame = (sim.arena.arena_radius <= 3.5);
            {
                CandidatePolicy p;
                p.mode = PM_NONE;
                p.move_mode = MM_BRAKE;
                p.stance = 1.0; add(p);

                p.move_mode = MM_NAV;
                p.stance = 1.0; add(p);
                if (!sd_endgame) {
                    p.stance = 0.0; add(p);
                    p.mode = PM_SPRINT_TOW; p.active_ticks = 14; add(p);  // 7.1 m/s sprint to center with 0 embeds!
                }

                p.mode = PM_NONE;
                p.move_mode = MM_SAFE;
                p.stance = 1.0; add(p);
                if (!sd_endgame) {
                    p.mode = PM_SPRINT_TOW; p.stance = 0.0; add(p);
                }

                if (wall_near) {
                    if (!sd_endgame) {
                        p.mode = PM_SPRINT_TOW;
                        p.move_mode = MM_AWAY_WALL;
                        p.stance = 0.0; add(p);
                    }
                    p.mode = PM_NONE; p.move_mode = MM_AWAY_WALL; p.stance = 1.0; add(p);
                }

                if (primary >= 0) {
                    p.target_seat = primary;
                    if (!sd_endgame) {
                        p.mode = PM_SPRINT_TOW;
                        p.move_mode = MM_INLAND_FLANK;
                        p.stance = 0.0; add(p);
                        p.move_mode = MM_APPROACH;
                        p.stance = 0.0; add(p);
                    }
                    if (!sudden_death_prep && targets[0].dist < 3.6) {
                        p.mode = PM_SPRINT_TOW;
                        p.move_mode = MM_KITE_BACK;
                        p.stance = 0.0; add(p);
                        p.mode = PM_NONE; p.stance = 1.0; add(p);
                    }
                    if (sudden_death_prep) {
                        p.mode = PM_NONE; p.move_mode = MM_APPROACH; p.stance = 1.0; add(p);
                    }
                }

                if (sudden_death_prep) {
                    p.mode = PM_NONE;
                    p.move_mode = MM_ORIGIN;
                    p.stance = 1.0; add(p);
                    if (!sd_endgame) {
                        p.mode = PM_SPRINT_TOW; p.stance = 0.0; add(p);
                    }
                    p.mode = PM_NONE;
                    p.move_mode = MM_SD_ANCHOR;
                    p.target_seat = primary;
                    p.stance = 1.0; add(p);
                    // Sol's Sudden-Death Outward-Whip Recoil Push: whip AWAY from origin at stance=1.0 ->
                    // Newton's 3rd Law drives our body straight into (0,0) with +72N zero-slip thrust!
                    if (sd_endgame && length(me.pos) > 0.30 && me.stamina >= 4.0) {
                        Vec2 out_orig = normalize(me.pos, {1.0, 0.0});
                        for (int dur : {2, 5}) {
                            CandidatePolicy rp;
                            rp.mode = PM_JETPACK_SAVE;
                            rp.move_mode = MM_ORIGIN;
                            rp.fixed_whip = out_orig;
                            rp.whip_power = 0.90;
                            rp.stance = 1.0;
                            rp.active_ticks = dur;
                            add(rp);
                        }
                    }
                }
            }

            // 8 directional movement probes (NEVER drop stance to 0.0 in Sudden Death endgame!)
            for (int i = 0; i < 8; ++i) {
                double ang = (2.0 * PI * i) / 8.0;
                CandidatePolicy p;
                p.mode = (edge_risk || sd_endgame) ? PM_NONE : PM_SPRINT_TOW;
                p.move_mode = MM_FIXED;
                p.fixed_move = {std::cos(ang), std::sin(ang)};
                p.stance = (edge_risk || sd_endgame) ? 1.0 : 0.0;
                p.active_ticks = 14;
                add(p);
            }

            // PROACTIVE CLOSE PARK (Prevents ground-embeds on slow balls; NEVER brakes a fast >= 8.5 m/s live shot!)
            double bdist_now = length(me.ball_pos - me.pos);
            if (bdist_now >= 2.25 && length(me.ball_vel) < 8.5 && (me.ball_z < 0.50 || length(me.ball_vel) < 6.0)) {
                for (double rp : {0.65, 1.0}) {
                    CandidatePolicy p;
                    p.mode = PM_PARK_CLOSE;
                    p.move_mode = sudden_death_prep ? MM_ORIGIN : (edge_risk ? MM_SAFE : MM_NAV);
                    p.stance = 0.90;
                    p.reel_power = rp;
                    p.active_ticks = 4;
                    add(p);
                }
                if (incoming_threat_seat >= 0 || me.ball_z < 0.16) {
                    CandidatePolicy p;
                    p.mode = PM_PARK_CLOSE;
                    p.move_mode = (incoming_threat_seat >= 0) ? MM_DODGE_BALL : MM_SAFE;
                    p.target_seat = (incoming_threat_seat >= 0) ? incoming_threat_seat : primary;
                    p.orbit_sign = 1;
                    p.stance = 0.90;
                    p.reel_power = 0.95;
                    p.active_ticks = 4;
                    add(p);
                }
            }

            // ASTRA ROCKET-BOOST RECOIL DASH (12-15 m/s opening center rush / chase + cocks ball behind us!)
            if (!sudden_death_prep && me.stamina >= 25.0) {
                Vec2 rdirs[2];
                int n_rd = 0;
                if (nav.query_nav_dist(me.pos) > 4.2) rdirs[n_rd++] = nav_d;
                if (primary >= 0 && targets[0].dist > 5.0 && targets[0].dist < 11.5) {
                    rdirs[n_rd++] = normalize(sim.players[primary].pos - me.pos);
                }
                for (int ri = 0; ri < n_rd; ++ri) {
                    if (sim.arena.is_on_ground(me.pos + rdirs[ri] * 2.5) &&
                        sim.arena.is_on_ground(me.ball_pos - rdirs[ri] * 2.5)) {
                        for (int dur : {2, 4}) {
                            CandidatePolicy p;
                            p.mode = PM_ROCKET_BOOST;
                            p.move_mode = MM_FIXED;
                            p.fixed_move = rdirs[ri];
                            p.whip_power = 0.85;
                            p.stance = 0.0;
                            p.active_ticks = dur;
                            add(p);
                        }
                    }
                }
            }

            // C. Immediate Over-Void Ball Rescue (pure reel!)
            if (ball_void_risk) {
                for (double rp : {0.40, 0.68, 0.95}) {
                    CandidatePolicy p;
                    p.mode = PM_VOID_RESCUE;
                    p.move_mode = sudden_death_prep ? MM_ORIGIN : MM_AWAY_BALL;
                    p.stance = 1.0;
                    p.reel_power = rp;
                    p.active_ticks = 10;
                    add(p);
                    if (rp > 0.5) { p.move_mode = MM_SAFE; add(p); }
                }
            }

            // D. Emergency jetpack recoil save
            if (edge_risk && me.stamina >= 3.0) {
                Vec2 out_vel = (length(me.vel) > 1.0) ? normalize(me.vel) : -safe_d;
                Vec2 jdirs[2] = {out_vel, -safe_d};
                for (const auto& jd : jdirs) {
                    for (int k : {1, 2}) {
                        CandidatePolicy p;
                        p.mode = PM_JETPACK_SAVE;
                        p.move_mode = sudden_death_prep ? MM_ORIGIN : MM_BRAKE;
                        p.fixed_whip = jd;
                        p.whip_power = 1.0;
                        p.stance = 1.0;
                        p.active_ticks = k;
                        add(p);
                    }
                }
            }

            // E. Defensive Parry, Sidestep Dodge, Roll-With-Punch Retreat & Jetpack Sidestep
            if (incoming_threat_seat >= 0) {
                const auto& tfoe = sim.players[incoming_threat_seat];
                Vec2 bdir = (length(tfoe.ball_vel) > 1.5) ? normalize(tfoe.ball_vel)
                                                          : normalize(me.pos - tfoe.ball_pos);
                for (int k : {2, 4}) {
                    CandidatePolicy p;
                    p.mode = PM_PARRY;
                    p.move_mode = wall_near ? MM_AWAY_WALL : MM_BRAKE;
                    p.target_seat = incoming_threat_seat;
                    p.whip_power = 1.0;
                    p.reel_power = 0.80;
                    p.stance = 1.0;
                    p.active_ticks = k;
                    add(p);

                    p.move_mode = MM_DODGE_BALL;
                    p.orbit_sign = 1; add(p);
                    p.orbit_sign = -1; add(p);
                }
                for (double st : {0.0, 1.0}) {
                    CandidatePolicy p;
                    p.mode = PM_NONE;
                    p.move_mode = MM_RETREAT_BALL;
                    p.target_seat = incoming_threat_seat;
                    p.stance = st;
                    add(p);
                }
                for (int sgn : {-1, 1}) {
                    for (double st : {0.0, 1.0}) {
                        CandidatePolicy p;
                        p.mode = PM_NONE;
                        p.move_mode = MM_DODGE_BALL;
                        p.target_seat = incoming_threat_seat;
                        p.orbit_sign = sgn;
                        p.stance = st;
                        add(p);
                    }
                    if (fast_missile_alert && me.stamina >= 6.0) {
                        Vec2 dodge_d = (sgn > 0) ? Vec2{-bdir.y, bdir.x} : Vec2{bdir.y, -bdir.x};
                        CandidatePolicy p;
                        p.mode = PM_JETPACK_SAVE;
                        p.move_mode = MM_DODGE_BALL;
                        p.target_seat = incoming_threat_seat;
                        p.orbit_sign = sgn;
                        p.fixed_whip = -dodge_d;
                        p.whip_power = 1.0;
                        p.stance = 0.0;
                        p.active_ticks = 2;
                        add(p);
                    }
                }
            }

            // F. High-Lethality Offensive Kill-Shot Suite (Railgun + Olympic Hammer Orbit + Wall Crush!)
            int max_t = std::min(static_cast<int>(targets.size()), 2);
            for (int ti = 0; ti < max_t; ++ti) {
                int tseat = targets[ti].seat;
                const auto& foe = sim.players[tseat];
                Vec2 kdir = targets[ti].kill_dir;
                double d_foe = targets[ti].dist;
                bool wcrush = targets[ti].wall_crush_opp;

                if (d_foe <= rules.chain_length + 1.9) {
                    Vec2 to_foe = normalize(foe.pos - me.pos, {1.0, 0.0});
                    double b_proj = dot(me.ball_pos - me.pos, to_foe);

                    // 1. OLYMPIC HAMMER-THROW ORBITAL SWING (18-26 m/s full-radius arc sweep + snap!)
                    if (ti == 0 || d_foe <= rules.chain_length + 1.5) {
                        int nat_spin = (cross2(me.ball_pos - me.pos, foe.pos - me.pos) >= 0.0) ? 1 : -1;
                        int spins[2] = {nat_spin, -nat_spin};
                        int n_sp = (ti == 0) ? 2 : 1;
                        for (int si = 0; si < n_sp; ++si) {
                            for (int dur : {6, 10}) {
                                CandidatePolicy p;
                                p.mode = PM_HAMMER_ORBIT;
                                p.move_mode = sudden_death_prep ? MM_SD_ANCHOR : (wall_near ? MM_AWAY_WALL : (edge_risk ? MM_SAFE : (d_foe < 3.0 ? MM_KITE_BACK : MM_APPROACH)));
                                p.target_seat = tseat;
                                p.kill_push_dir = kdir;
                                p.orbit_sign = spins[si];
                                p.whip_power = 1.0;
                                p.reel_power = 0.55;
                                p.stance = 1.0;
                                p.active_ticks = dur;
                                p.grip_cap = true;
                                add(p);
                            }
                        }
                    }

                    // 2. SOL 3-STAGE RAILGUN (Immediate Afterburner + Coast-Regen Afterburner!)
                    if (b_proj < 1.5) {
                        MoveMode rg_mv = sudden_death_prep ? MM_SD_ANCHOR : (edge_risk ? MM_SAFE : (d_foe < 3.0 ? MM_KITE_BACK : MM_APPROACH));
                        for (int dur : {8, 12}) {
                            CandidatePolicy p;
                            p.mode = PM_SOL_RAILGUN;
                            p.move_mode = rg_mv;
                            p.target_seat = tseat;
                            p.kill_push_dir = kdir;
                            p.orbit_sign = 0;  // Immediate full afterburner
                            p.whip_power = 1.0;
                            p.stance = 1.0;
                            p.active_ticks = dur;
                            p.grip_cap = true;
                            add(p);
                        }
                        {
                            CandidatePolicy p;
                            p.mode = PM_SOL_RAILGUN;
                            p.move_mode = rg_mv;
                            p.target_seat = tseat;
                            p.kill_push_dir = kdir;
                            p.orbit_sign = 1;  // Sol Coast-Regen -> 6-tick Afterburner!
                            p.whip_power = 1.0;
                            p.stance = 1.0;
                            p.active_ticks = 13;
                            p.grip_cap = true;
                            add(p);
                        }
                        if (ti == 0) {
                            CandidatePolicy p;
                            p.mode = PM_SOL_RAILGUN;
                            p.move_mode = wall_near ? MM_AWAY_WALL : MM_INLAND_FLANK;
                            p.target_seat = tseat;
                            p.kill_push_dir = kdir;
                            p.orbit_sign = 1;
                            p.whip_power = 1.0;
                            p.stance = 1.0;
                            p.active_ticks = 12;
                            p.grip_cap = true;
                            add(p);
                        }
                    }

                    // 3. LOAD-BEHIND / POINT-BLANK BACKSWING -> RAILGUN (Breaks chest-to-chest clinches!)
                    if (ti == 0 && (b_proj >= 0.6 || d_foe < 3.8) && length(me.ball_vel) < 10.0 && me.stamina >= 25.0 && !sudden_death_prep) {
                        for (int sgn : {-1, 1}) {
                            CandidatePolicy p;
                            p.mode = PM_LOAD_BEHIND;
                            p.move_mode = edge_risk ? MM_SAFE : (d_foe < 3.5 ? MM_KITE_BACK : MM_INLAND_FLANK);
                            p.target_seat = tseat;
                            p.kill_push_dir = kdir;
                            p.orbit_sign = sgn;
                            p.wait_ticks = (d_foe < 3.2) ? 2 : 3;
                            p.whip_power = 1.0;
                            p.stance = 1.0;
                            p.active_ticks = 13;
                            p.grip_cap = true;
                            add(p);
                        }
                    }

                    // 4. ACTIVE WALL-CRUSH DRIVE
                    if (wcrush && d_foe <= rules.chain_length + 1.4) {
                        for (int dur : {6, 10}) {
                            CandidatePolicy p;
                            p.mode = PM_WALL_CRUSH_DRIVE;
                            p.move_mode = edge_risk ? MM_SAFE : MM_APPROACH;
                            p.target_seat = tseat;
                            p.kill_push_dir = kdir;
                            p.whip_power = 1.0;
                            p.stance = 1.0;
                            p.active_ticks = dur;
                            p.grip_cap = true;
                            add(p);
                        }
                    }

                    // 5. Direct Lead Whip (within true strike reach <= 7.5m)
                    if (d_foe <= rules.chain_length + 1.0) {
                        MoveMode atk_moves[2] = {
                            sudden_death_prep ? MM_SD_ANCHOR : (wall_near ? MM_AWAY_WALL : (edge_risk ? MM_SAFE : MM_APPROACH)),
                            MM_INLAND_FLANK
                        };
                        int n_am = (ti == 0) ? 2 : 1;
                        for (int mi = 0; mi < n_am; ++mi) {
                            for (int dur : {4, 8}) {
                                CandidatePolicy p;
                                p.mode = PM_WHIP_TRACK;
                                p.move_mode = atk_moves[mi];
                                p.target_seat = tseat;
                                p.kill_push_dir = kdir;
                                p.whip_power = 1.0;
                                p.stance = 1.0;
                                p.active_ticks = dur;
                                p.grip_cap = true;
                                add(p);
                            }
                        }
                        if (ti == 0) {
                            for (double aoff : {-0.26, 0.26}) {
                                CandidatePolicy p;
                                p.mode = PM_WHIP_TRACK;
                                p.move_mode = sudden_death_prep ? MM_SD_ANCHOR : (edge_risk ? MM_SAFE : MM_NAV);
                                p.target_seat = tseat;
                                p.kill_push_dir = kdir;
                                p.aim_angle_offset = aoff;
                                p.whip_power = 1.0;
                                p.stance = 1.0;
                                p.active_ticks = 6;
                                p.grip_cap = true;
                                add(p);
                            }
                        }
                    }

                    // 6. ULTRA-CHEAP REEL-THROUGH SNIPE (Works BOTH behind foe & behind us!)
                    Vec2 b_to_me = normalize(me.pos - me.ball_pos, {1.0, 0.0});
                    Vec2 b_to_foe = normalize(foe.pos - me.ball_pos, {1.0, 0.0});
                    bool ball_behind_foe = (dot(b_to_me, b_to_foe) > 0.30);
                    bool ball_behind_me = (dot(b_to_me, to_foe) > 0.45 && bdist_now > 1.2);
                    if (ball_behind_foe || ball_behind_me) {
                        for (int dur : {3, 6}) {
                            CandidatePolicy p;
                            p.mode = PM_REEL_SNIPE;
                            p.move_mode = sudden_death_prep ? MM_ORIGIN : (edge_risk ? MM_SAFE : MM_APPROACH);
                            p.target_seat = tseat;
                            p.reel_power = 1.0;
                            p.stance = (d_foe < 4.8 && me.stamina < 15.0) ? 0.65 : 1.0;
                            p.active_ticks = dur;
                            p.grip_cap = true;
                            add(p);
                        }
                        if (ball_behind_foe && d_foe <= rules.chain_length + 1.2) {
                            CandidatePolicy p;
                            p.mode = PM_TURBO_COMBO;
                            p.move_mode = sudden_death_prep ? MM_ORIGIN : (edge_risk ? MM_SAFE : MM_NAV);
                            p.target_seat = tseat;
                            p.kill_push_dir = kdir;
                            p.whip_power = 1.0;
                            p.reel_power = 1.0;
                            p.stance = 1.0;
                            p.active_ticks = 5;
                            p.grip_cap = true;
                            add(p);
                        }
                    }

                    // 7. Sudden Death Tight Short-Chain Sweep
                    if (sudden_death_prep && ti == 0) {
                        for (double rp : {0.35, 0.72}) {
                            CandidatePolicy p;
                            p.mode = PM_SD_TIGHT_SWEEP;
                            p.move_mode = MM_SD_ANCHOR;
                            p.target_seat = tseat;
                            p.kill_push_dir = normalize(foe.pos, kdir);
                            p.whip_power = 0.95;
                            p.reel_power = rp;
                            p.stance = 1.0;
                            p.active_ticks = 6;
                            p.grip_cap = true;
                            add(p);
                        }
                    }

                    // 8. Wait-Regen-Then-Burst
                    if (ti == 0 && me.stamina < 25.0) {
                        CandidatePolicy p;
                        p.mode = PM_WAIT_THEN_WHIP;
                        p.move_mode = sudden_death_prep ? MM_ORIGIN : (edge_risk ? MM_SAFE : MM_INLAND_FLANK);
                        p.target_seat = tseat;
                        p.kill_push_dir = kdir;
                        p.wait_ticks = 4;
                        p.whip_power = 1.0;
                        p.stance = 1.0;
                        p.active_ticks = 11;
                        p.grip_cap = true;
                        add(p);
                    }
                }
            }
        }

        // 3. Phase 1 Screening (H_SCREEN = 12 ticks -> sees full 28 m/s Sol railguns & orbital arcs!)
        scored.clear();
        const int H_SCREEN = 12;
        const int H_VERIFY = (fast_missile_alert || sudden_death_prep) ? 14 : 13;

        for (int i = 0; i < static_cast<int>(cands.size()); ++i) {
            if (i > 16 && (i & 3) == 0 && (cpu_time_ms() - t_start) > cpu_budget_ms * 0.58) break;
            double sc = run_rollout(sim, cands[i], my_seat, primary, rules, nav, tracker, H_SCREEN, false, future_r_4s, burst_active);
            scored.push_back({i, sc});
        }

        std::sort(scored.begin(), scored.end(), [](const ScoredCand& a, const ScoredCand& b) {
            return a.score > b.score;
        });

        // 4. Phase 2: Joint Weapon x Footwork Refinement + Dual-Scenario Verification
        finalists.clear();
        int n_top = std::min(static_cast<int>(scored.size()), 9);
        for (int i = 0; i < n_top; ++i) finalists.push_back(cands[scored[i].idx]);

        if ((cpu_time_ms() - t_start) < cpu_budget_ms * 0.72) {
            int n_ref = std::min(static_cast<int>(scored.size()), 2);
            for (int i = 0; i < n_ref; ++i) {
                const CandidatePolicy& base = cands[scored[i].idx];
                if (base.mode == PM_WHIP_TRACK || base.mode == PM_TURBO_COMBO ||
                    base.mode == PM_SOL_RAILGUN || base.mode == PM_HAMMER_ORBIT ||
                    base.mode == PM_WALL_CRUSH_DRIVE || base.mode == PM_SD_TIGHT_SWEEP) {
                    for (double da : {-0.10, 0.10}) {
                        CandidatePolicy q = base;
                        q.aim_angle_offset += da;
                        finalists.push_back(q);
                    }
                }
            }
            if (!scored.empty()) {
                const CandidatePolicy& top1 = cands[scored[0].idx];
                if (top1.mode != PM_NONE && top1.mode != PM_EXTRACT && top1.mode != PM_ROCKET_BOOST) {
                    MoveMode alt_mvs[5] = {
                        MM_BRAKE,
                        wall_near ? MM_AWAY_WALL : MM_SAFE,
                        MM_STRAFE_R,
                        (incoming_threat_seat >= 0) ? MM_RETREAT_BALL : MM_INLAND_FLANK,
                        sudden_death_prep ? MM_ORIGIN : ((primary >= 0 && targets[0].dist < 3.6) ? MM_KITE_BACK : MM_APPROACH)
                    };
                    for (MoveMode am : alt_mvs) {
                        if (am == top1.move_mode) continue;
                        CandidatePolicy q = top1;
                        q.move_mode = am;
                        if (am == MM_RETREAT_BALL && incoming_threat_seat >= 0) q.target_seat = incoming_threat_seat;
                        finalists.push_back(q);
                    }
                }
            }
        }

        double best_total = -1e18;
        Action best_act;
        bool has_best = false;
        double hostile_w = (fast_missile_alert || wall_near) ? 0.44 : 0.32;

        for (int i = 0; i < static_cast<int>(finalists.size()); ++i) {
            if (has_best && (cpu_time_ms() - t_start) > cpu_budget_ms) break;
            Action first_a;
            double sc_real = run_rollout(sim, finalists[i], my_seat, primary, rules, nav, tracker, H_VERIFY, false, future_r_4s, burst_active, &first_a);
            double sc_host = sc_real;
            if ((cpu_time_ms() - t_start) < cpu_budget_ms * 0.94) {
                sc_host = run_rollout(sim, finalists[i], my_seat, primary, rules, nav, tracker, H_VERIFY, true, future_r_4s, burst_active);
            }
            double total = (1.0 - hostile_w) * sc_real + hostile_w * sc_host;
            if (!has_best || total > best_total) {
                best_total = total;
                best_act = first_a;
                has_best = true;
            }
        }

        if (!has_best && !scored.empty()) {
            best_act = eval_policy_action(cands[scored[0].idx], sim, my_seat, 0, rules, nav, burst_active);
        }

        // Exact 1-tick Anti-Ground-Embed Safety Net:
        // If our chosen action has whip<=0.01 & reel<=0.01 and would trigger an accidental ground-embed THIS tick,
        // apply a tiny zero-slip reel tap (0.03-0.45) to guarantee 0 unintended ground-embeds!
        if (me.embed == EMB_AIR && best_act.whip_power <= 0.01 && best_act.reel_power <= 0.01 &&
            me.stamina >= 0.05 && me.ball_z <= 0.16 &&
            length(me.ball_pos - me.pos) >= rules.embed_min_dist - 0.25 &&
            length(me.ball_vel) < rules.ground_embed_speed + 2.2) {
            FastSim probe = sim;
            Action pacts[MAX_P];
            for (int i = 0; i < sim.n; ++i) {
                if (!sim.players[i].alive) continue;
                pacts[i] = (i == my_seat) ? best_act : predict_opponent_action(sim, i, my_seat, 0, rules, nav, tracker, false);
            }
            probe.step(pacts, rules, my_seat, nullptr);
            if (probe.players[my_seat].alive && probe.players[my_seat].embed == EMB_GROUND) {
                double dt_s = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
                double next_st = clamp_val(me.stance + clamp_val(best_act.stance - me.stance,
                                                                 -rules.stance_change_rate_per_sec * dt_s,
                                                                 rules.stance_change_rate_per_sec * dt_s), 0.0, 1.0);
                double grip_s = lerp(rules.grip_light, rules.grip_braced, next_st);
                if (me.stamina >= 1.5 && next_st >= 0.50 && !me.slipping) {
                    best_act.reel_power = clamp_val((grip_s - 6.0) / rules.reel_max_impulse, 0.03, 0.55);
                } else {
                    best_act.reel_power = 0.03;
                }
            }
        }

        // Update stateful burst hysteresis
        if (best_act.whip_power > 0.05 && me.stamina >= 3.4) {
            burst_active = true;
            burst_idle_ticks = 0;
        } else if (me.stamina < 3.4 || me.embed != EMB_AIR) {
            burst_active = false;
            burst_idle_ticks = 2;
        } else {
            ++burst_idle_ticks;
            if (burst_idle_ticks >= 2) burst_active = false;
        }

        return Action::sanitized(best_act);
    }
};

// =========================================================================
// Fast JSON Obs Parser into FastSim
// =========================================================================
FastSim parse_obs_to_sim(const chain_json::Value& o, int& out_seat) {
    FastSim sim;
    sim.clear_cooldowns();
    sim.tick = static_cast<int>(o.get_int("tick", 0));
    out_seat = static_cast<int>(o.get_int("seat", 0));
    sim.arena.arena_radius = o.get_number("arena_radius", 14.0);
    sim.arena.has_bridges = false;

    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object() || sim.arena.n_pf >= MAX_PF) continue;
            FastPlatform& fp = sim.arena.platforms[sim.arena.n_pf++];
            fp.is_rect = (pv.get_string("kind", "circle") == "rect");
            fp.is_bridge = (pv.get_string("role", "island") == "bridge");
            if (fp.is_bridge) sim.arena.has_bridges = true;
            fp.x = pv.get_number("x");
            fp.y = pv.get_number("y");
            fp.r = pv.get_number("r");
            fp.hx = pv.get_number("hx");
            fp.hy = pv.get_number("hy");
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            fp.ux = u.x;
            fp.uy = u.y;
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object() || sim.arena.n_pit >= MAX_PIT) continue;
            FastPlatform& fp = sim.arena.pits[sim.arena.n_pit++];
            fp.is_rect = (pv.get_string("kind", "circle") == "rect");
            fp.is_bridge = false;
            fp.x = pv.get_number("x");
            fp.y = pv.get_number("y");
            fp.r = pv.get_number("r");
            fp.hx = pv.get_number("hx");
            fp.hy = pv.get_number("hy");
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            fp.ux = u.x;
            fp.uy = u.y;
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (!p.is_object() || sim.arena.n_pil >= MAX_OBS_PIL) continue;
            sim.arena.pillars[sim.arena.n_pil++] = {p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)};
        }
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& w : a->arr_val) {
            if (!w.is_object() || sim.arena.n_wall >= MAX_OBS_WALL) continue;
            sim.arena.walls[sim.arena.n_wall++] = {w.get_number("x1"), w.get_number("y1"),
                                                   w.get_number("x2"), w.get_number("y2"), w.get_number("r", 0.8)};
        }
    }
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (!p.is_object()) continue;
            int seat = static_cast<int>(p.get_int("seat", sim.n));
            if (seat < 0 || seat >= MAX_P) continue;
            sim.n = std::max(sim.n, seat + 1);
            FastPlayer& st = sim.players[seat];
            st.seat = seat;
            st.team = static_cast<int>(p.get_int("team", seat));
            st.alive = p.get_bool("alive", true);
            st.pos = {p.get_number("x"), p.get_number("y")};
            st.vel = {p.get_number("vx"), p.get_number("vy")};
            st.hp = p.get_number("hp", 100.0);
            st.stamina = p.get_number("stamina", 100.0);
            st.stance = p.get_number("stance", 0.5);
            st.slipping = p.get_bool("slipping", false);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            if (owner < 0 || owner >= sim.n) continue;
            FastPlayer& pl = sim.players[owner];
            pl.ball_pos = {b.get_number("x"), b.get_number("y")};
            pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
            pl.ball_z = b.get_number("z", 0.65);
            pl.ball_vz = b.get_number("vz", 0.0);
            std::string emb = b.get_string("embed", "air");
            if (emb == "ground") pl.embed = EMB_GROUND;
            else if (emb == "pillar") pl.embed = EMB_PILLAR;
            else if (emb == "wall") pl.embed = EMB_WALL;
            else pl.embed = EMB_AIR;
            pl.extract_progress = b.get_number("extract", 0.0);
            pl.wrap.count = 0;
            if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                for (const auto& wp : wr->arr_val) {
                    if (pl.wrap.count >= MAX_WRAP) break;
                    if (wp.is_array() && wp.arr_val.size() >= 2 &&
                        wp.arr_val[0].is_number() && wp.arr_val[1].is_number()) {
                        pl.wrap.pts[pl.wrap.count++] = {wp.arr_val[0].num_val, wp.arr_val[1].num_val};
                    }
                }
            }
        }
    }
    return sim;
}

}  // namespace bot

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    bot::BotBrain brain;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty()) {
                brain.rules = Rules::from_json(*rv);
            }
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                int seat = 0;
                bot::FastSim sim = bot::parse_obs_to_sim(*obs, seat);
                act = brain.decide(sim, seat);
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
