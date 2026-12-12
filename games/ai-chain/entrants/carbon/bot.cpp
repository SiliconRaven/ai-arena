// AI Chain Arena - Forward-Simulation Tactical Bot v9 (C++17, protocol: aae-step-1)
// Second-Half Architecture ("Sol-Discipline Back-Cocked Railgun + Inner-Core Anti-Sandwich"):
// - Strict non-slip traction discipline (grip-calibrated whip & 0.50-0.85 medium reel)
// - Back-cocked runway potential: actively parks hammer 1.2-1.8m BEHIND body opposite primary
//   target to load a 7.5-8.3m straight-line acceleration runway through own body
// - Convex damage evaluation: suppresses premature low-speed pokes (<12 dmg) that waste cooldown
//   and bounce ball to rest; heavily rewards 20-55+ dmg full-runway railgun smashes
// - Bridge-runner smooth bilinear geodesic navigation + inner-core anti-sandwich positioning.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

inline double cpu_time_ms() {
    struct timespec ts {};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) * 1e-6;
}

inline double sqr(double x) { return x * x; }

inline Vec2 rot_vec(const Vec2& v, double c, double s) {
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

inline Vec2 dir_from_angle(double ang) {
    return {std::cos(ang), std::sin(ang)};
}

inline bool has_my_kill_credit(const PlayerState& e, int my_seat, int cur_tick, const Rules& rules, int margin = 0) {
    bool dmg_ok = (e.last_attacker == my_seat && (cur_tick - e.last_hit_tick) <= rules.kill_credit_ticks - margin);
    bool touch_ok = (e.last_toucher == my_seat && (cur_tick - e.last_touch_tick) <= rules.touch_credit_ticks - margin);
    if (dmg_ok && touch_ok) return true;
    if (dmg_ok) {
        bool other_recent_touch = (e.last_toucher >= 0 && e.last_toucher != my_seat &&
                                   (cur_tick - e.last_touch_tick) <= rules.touch_credit_ticks &&
                                   e.last_touch_tick > e.last_hit_tick);
        return !other_recent_touch;
    }
    if (touch_ok) {
        bool other_newer_dmg = (e.last_attacker >= 0 && e.last_attacker != my_seat &&
                                (cur_tick - e.last_hit_tick) <= rules.kill_credit_ticks &&
                                e.last_hit_tick > e.last_touch_tick);
        return !other_newer_dmg;
    }
    return false;
}

// ============================================================================
// Spatial Distance & Smooth Bilinear Geodesic Navigation Field
// ============================================================================
struct ObstacleHit {
    double clearance = 1e9;
    Vec2 normal = {1.0, 0.0};
};

struct ArenaField {
    static constexpr int kVoidN = 129;
    static constexpr double kVoidMin = -16.0;
    static constexpr double kVoidStep = 0.25;

    static constexpr int kNavN = 65;
    static constexpr double kNavMin = -16.0;
    static constexpr double kNavStep = 0.50;

    std::array<uint8_t, kVoidN * kVoidN> on_gnd{};
    std::array<float, kVoidN * kVoidN> void_dist{};
    std::array<float, kNavN * kNavN> nav_dist{};
    std::array<Vec2, kNavN * kNavN> nav_dir_lut{};
    bool has_bridges = false;

    void build(const Engine& eng) {
        has_bridges = false;
        for (const auto& pf : eng.platforms) {
            if (pf.role == "bridge") {
                has_bridges = true;
                break;
            }
        }

        const double r2_max = sqr(eng.arena_radius);
        for (int iy = 0; iy < kVoidN; ++iy) {
            double y = kVoidMin + iy * kVoidStep;
            for (int ix = 0; ix < kVoidN; ++ix) {
                double x = kVoidMin + ix * kVoidStep;
                int idx = iy * kVoidN + ix;
                bool g = (x * x + y * y <= r2_max) && eng.is_on_ground({x, y});
                on_gnd[idx] = g ? 1 : 0;
                void_dist[idx] = g ? 1e6f : 0.0f;
            }
        }

        constexpr float d1 = 0.25f;
        constexpr float d2 = 0.35355339f;
        constexpr float d3 = 0.55901699f;
        for (int iy = 0; iy < kVoidN; ++iy) {
            for (int ix = 0; ix < kVoidN; ++ix) {
                int idx = iy * kVoidN + ix;
                float v = void_dist[idx];
                if (v == 0.0f) continue;
                if (ix > 0) v = std::min(v, void_dist[idx - 1] + d1);
                if (iy > 0) {
                    v = std::min(v, void_dist[idx - kVoidN] + d1);
                    if (ix > 0) v = std::min(v, void_dist[idx - kVoidN - 1] + d2);
                    if (ix + 1 < kVoidN) v = std::min(v, void_dist[idx - kVoidN + 1] + d2);
                    if (ix > 1) v = std::min(v, void_dist[idx - kVoidN - 2] + d3);
                    if (ix + 2 < kVoidN) v = std::min(v, void_dist[idx - kVoidN + 2] + d3);
                }
                if (iy > 1) {
                    if (ix > 0) v = std::min(v, void_dist[idx - 2 * kVoidN - 1] + d3);
                    if (ix + 1 < kVoidN) v = std::min(v, void_dist[idx - 2 * kVoidN + 1] + d3);
                }
                void_dist[idx] = v;
            }
        }
        for (int iy = kVoidN - 1; iy >= 0; --iy) {
            for (int ix = kVoidN - 1; ix >= 0; --ix) {
                int idx = iy * kVoidN + ix;
                float v = void_dist[idx];
                if (v == 0.0f) continue;
                if (ix + 1 < kVoidN) v = std::min(v, void_dist[idx + 1] + d1);
                if (iy + 1 < kVoidN) {
                    v = std::min(v, void_dist[idx + kVoidN] + d1);
                    if (ix + 1 < kVoidN) v = std::min(v, void_dist[idx + kVoidN + 1] + d2);
                    if (ix > 0) v = std::min(v, void_dist[idx + kVoidN - 1] + d2);
                    if (ix + 2 < kVoidN) v = std::min(v, void_dist[idx + kVoidN + 2] + d3);
                    if (ix > 1) v = std::min(v, void_dist[idx + kVoidN - 2] + d3);
                }
                if (iy + 2 < kVoidN) {
                    if (ix + 1 < kVoidN) v = std::min(v, void_dist[idx + 2 * kVoidN + 1] + d3);
                    if (ix > 0) v = std::min(v, void_dist[idx + 2 * kVoidN - 1] + d3);
                }
                void_dist[idx] = v;
            }
        }

        nav_dist.fill(1e6f);
        std::array<uint8_t, kNavN * kNavN> nav_blocked{};
        const double body_pad = eng.rules.player_radius * 0.80;
        for (int iy = 0; iy < kNavN; ++iy) {
            double y = kNavMin + iy * kNavStep;
            for (int ix = 0; ix < kNavN; ++ix) {
                double x = kNavMin + ix * kNavStep;
                int nidx = iy * kNavN + ix;
                int vidx = (iy * 2) * kVoidN + (ix * 2);
                if (!on_gnd[vidx]) {
                    nav_blocked[nidx] = 1;
                    continue;
                }
                bool blk = false;
                Vec2 pt{x, y};
                for (const auto& pil : eng.pillars) {
                    if (len2(pt - Vec2{pil.x, pil.y}) < sqr(pil.r + body_pad)) {
                        blk = true;
                        break;
                    }
                }
                if (!blk) {
                    for (const auto& w : eng.walls) {
                        Vec2 q = closest_on_segment(pt, {w.x1, w.y1}, {w.x2, w.y2});
                        if (len2(pt - q) < sqr(w.r + body_pad)) {
                            blk = true;
                            break;
                        }
                    }
                }
                nav_blocked[nidx] = blk ? 1 : 0;
            }
        }

        struct Node {
            float d;
            int idx;
            bool operator>(const Node& o) const { return d > o.d; }
        };
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;
        int cx = kNavN / 2;
        int cy = kNavN / 2;
        bool seeded = false;
        for (int rad = 0; rad <= 4 && !seeded; ++rad) {
            for (int dy = -rad; dy <= rad; ++dy) {
                for (int dx = -rad; dx <= rad; ++dx) {
                    int sx = cx + dx;
                    int sy = cy + dy;
                    if (sx < 0 || sx >= kNavN || sy < 0 || sy >= kNavN) continue;
                    int sidx = sy * kNavN + sx;
                    if (!nav_blocked[sidx]) {
                        nav_dist[sidx] = 0.0f;
                        pq.push({0.0f, sidx});
                        seeded = true;
                    }
                }
            }
        }

        static constexpr int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        static constexpr int kDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        static constexpr float kStep[8] = {0.5f, 0.5f, 0.5f, 0.5f, 0.70710678f, 0.70710678f, 0.70710678f, 0.70710678f};

        while (!pq.empty()) {
            Node cur = pq.top();
            pq.pop();
            if (cur.d > nav_dist[cur.idx] + 1e-5f) continue;
            int ux = cur.idx % kNavN;
            int uy = cur.idx / kNavN;
            for (int dir = 0; dir < 8; ++dir) {
                int vx = ux + kDx[dir];
                int vy = uy + kDy[dir];
                if (vx < 0 || vx >= kNavN || vy < 0 || vy >= kNavN) continue;
                int vidx = vy * kNavN + vx;
                if (nav_blocked[vidx]) continue;
                float vd = void_dist[(vy * 2) * kVoidN + (vx * 2)];
                float edge_pen = 1.0f + 1.35f / std::max(0.22f, vd);
                float nd = cur.d + kStep[dir] * edge_pen;
                if (nd < nav_dist[vidx]) {
                    nav_dist[vidx] = nd;
                    pq.push({nd, vidx});
                }
            }
        }

        for (int iy = 0; iy < kNavN; ++iy) {
            double y = kNavMin + iy * kNavStep;
            for (int ix = 0; ix < kNavN; ++ix) {
                double x = kNavMin + ix * kNavStep;
                Vec2 p{x, y};
                Vec2 best_dir = normalize(-p, {1.0, 0.0});
                float best_d = 1e6f;
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        int nx = ix + dx;
                        int ny = iy + dy;
                        if (nx < 0 || nx >= kNavN || ny < 0 || ny >= kNavN) continue;
                        float nd = nav_dist[ny * kNavN + nx];
                        if (nd < best_d) {
                            Vec2 cand_pt{kNavMin + nx * kNavStep, kNavMin + ny * kNavStep};
                            best_d = nd;
                            best_dir = normalize(cand_pt - p, best_dir);
                        }
                    }
                }
                nav_dir_lut[iy * kNavN + ix] = best_dir;
            }
        }
    }

    inline bool is_on_bridge(const Engine& eng, const Vec2& p) const {
        if (!has_bridges) return false;
        for (const auto& pf : eng.platforms) {
            if (pf.role == "bridge" && point_on_platform(p, pf)) return true;
        }
        return false;
    }

    inline double fast_grid_vd(const Vec2& p) const {
        double gx = (p.x - kVoidMin) * (1.0 / kVoidStep);
        double gy = (p.y - kVoidMin) * (1.0 / kVoidStep);
        int ix = static_cast<int>(std::floor(gx));
        int iy = static_cast<int>(std::floor(gy));
        if (ix < 0 || iy < 0 || ix + 1 >= kVoidN || iy + 1 >= kVoidN) return 0.0;
        double fx = gx - ix;
        double fy = gy - iy;
        int base = iy * kVoidN + ix;
        double v00 = void_dist[base];
        double v10 = void_dist[base + 1];
        double v01 = void_dist[base + kVoidN];
        double v11 = void_dist[base + kVoidN + 1];
        return lerp(lerp(v00, v10, fx), lerp(v01, v11, fx), fy);
    }

    inline Vec2 fast_safe_grad(const Vec2& p) const {
        constexpr double h = 0.30;
        double dx = fast_grid_vd({p.x + h, p.y}) - fast_grid_vd({p.x - h, p.y});
        double dy = fast_grid_vd({p.x, p.y + h}) - fast_grid_vd({p.x, p.y - h});
        Vec2 g{dx, dy};
        if (len2(g) < 1e-6) return normalize(-p, {1.0, 0.0});
        return normalize(g);
    }

    double query_void_dist(const Engine& eng, const Vec2& p) const {
        if (!eng.is_on_ground(p)) {
            return std::min(-0.02, eng.ground_margin(p));
        }
        double d_exact = eng.arena_radius - length(p);
        if (!eng.pits.empty() && !is_on_bridge(eng, p)) {
            for (const auto& pit : eng.pits) {
                d_exact = std::min(d_exact, -platform_signed_dist(pit, p));
            }
        }
        double d_grid = fast_grid_vd(p);
        return std::max(0.01, std::min(d_exact, d_grid));
    }

    Vec2 query_safe_grad(const Engine& eng, const Vec2& p) const {
        constexpr double h = 0.30;
        double dx = query_void_dist(eng, {p.x + h, p.y}) - query_void_dist(eng, {p.x - h, p.y});
        double dy = query_void_dist(eng, {p.x, p.y + h}) - query_void_dist(eng, {p.x, p.y - h});
        Vec2 g{dx, dy};
        if (len2(g) < 1e-6) return normalize(-p, {1.0, 0.0});
        return normalize(g);
    }

    double query_nav_dist(const Vec2& p) const {
        double gx = (p.x - kNavMin) * (1.0 / kNavStep);
        double gy = (p.y - kNavMin) * (1.0 / kNavStep);
        int ix = static_cast<int>(std::floor(gx));
        int iy = static_cast<int>(std::floor(gy));
        if (ix >= 0 && iy >= 0 && ix + 1 < kNavN && iy + 1 < kNavN) {
            int base = iy * kNavN + ix;
            float d00 = nav_dist[base];
            float d10 = nav_dist[base + 1];
            float d01 = nav_dist[base + kNavN];
            float d11 = nav_dist[base + kNavN + 1];
            float max_v = -1.0f;
            if (d00 < 1e5f) max_v = std::max(max_v, d00);
            if (d10 < 1e5f) max_v = std::max(max_v, d10);
            if (d01 < 1e5f) max_v = std::max(max_v, d01);
            if (d11 < 1e5f) max_v = std::max(max_v, d11);
            if (max_v >= 0.0f) {
                float fill_v = max_v + 1.25f;
                if (d00 >= 1e5f) d00 = fill_v;
                if (d10 >= 1e5f) d10 = fill_v;
                if (d01 >= 1e5f) d01 = fill_v;
                if (d11 >= 1e5f) d11 = fill_v;
                double fx = gx - ix;
                double fy = gy - iy;
                double interp = lerp(lerp(d00, d10, fx), lerp(d01, d11, fx), fy);
                double r = length(p);
                if (r < 3.2 && interp < 6.0 && max_v < 6.0f) {
                    return 0.60 * interp + 0.40 * r;
                }
                return interp;
            }
        }
        int rx = static_cast<int>(clamp_val(std::round(gx), 0.0, kNavN - 1.0));
        int ry = static_cast<int>(clamp_val(std::round(gy), 0.0, kNavN - 1.0));
        float best = nav_dist[ry * kNavN + rx];
        if (best >= 1e5f) {
            float max_nb = -1.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    int nx = std::max(0, std::min(kNavN - 1, rx + dx));
                    int ny = std::max(0, std::min(kNavN - 1, ry + dy));
                    if (nav_dist[ny * kNavN + nx] < 1e5f) {
                        max_nb = std::max(max_nb, nav_dist[ny * kNavN + nx]);
                    }
                }
            }
            return (max_nb >= 0.0f) ? static_cast<double>(max_nb + 1.5f) : 1e6;
        }
        return static_cast<double>(best);
    }

    inline Vec2 query_nav_dir(const Vec2& p) const {
        int ix = static_cast<int>(clamp_val(std::round((p.x - kNavMin) * (1.0 / kNavStep)), 0.0, kNavN - 1.0));
        int iy = static_cast<int>(clamp_val(std::round((p.y - kNavMin) * (1.0 / kNavStep)), 0.0, kNavN - 1.0));
        return nav_dir_lut[iy * kNavN + ix];
    }

    ObstacleHit nearest_obstacle(const Engine& eng, const Vec2& p) const {
        ObstacleHit res;
        for (const auto& pil : eng.pillars) {
            Vec2 c{pil.x, pil.y};
            Vec2 d = p - c;
            double clr = length(d) - pil.r;
            if (clr < res.clearance) {
                res.clearance = clr;
                res.normal = normalize(d, {1.0, 0.0});
            }
        }
        for (const auto& w : eng.walls) {
            Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
            Vec2 d = p - q;
            double clr = length(d) - w.r;
            if (clr < res.clearance) {
                res.clearance = clr;
                res.normal = normalize(d, {1.0, 0.0});
            }
        }
        return res;
    }

    bool walkable_line(const Engine& eng, const Vec2& a, const Vec2& b, double min_vd = 0.30) const {
        double dist = length(b - a);
        int steps = std::max(2, static_cast<int>(std::ceil(dist / 0.50)));
        for (int s = 1; s <= steps; ++s) {
            double t = static_cast<double>(s) / static_cast<double>(steps);
            if (query_void_dist(eng, a + (b - a) * t) < min_vd) return false;
        }
        return true;
    }
};

// ============================================================================
// Cross-Tick State & Opponent Intent Tracker
// ============================================================================
struct InferredIntent {
    Vec2 move_dir = {0.0, 0.0};
    Vec2 whip_dir = {0.0, 0.0};
    double whip_power = 0.0;
};

struct MatchTracker {
    Rules sim_rules;
    uint64_t seed = 1;
    int first_cpu_ms = 1000;
    int step_cpu_ms = 40;

    bool has_prev = false;
    int prev_tick = -1;
    std::vector<PlayerState> prev_players;
    std::vector<std::vector<int>> hit_cooldowns;
    std::vector<int> slip_timers;
    std::vector<int> last_attacker;
    std::vector<int> last_hit_tick;
    std::vector<int> last_toucher;
    std::vector<int> last_touch_tick;
    std::vector<InferredIntent> inferred;

    void on_init(const chain_json::Value& msg) {
        seed = static_cast<uint64_t>(msg.get_int("seed", 1));
        if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty()) {
            sim_rules = Rules::from_json(*rv);
        }
        sim_rules.map_pillars.clear();
        sim_rules.map_walls.clear();
        sim_rules.map_platforms.clear();
        sim_rules.map_pits.clear();
        sim_rules.map_spawns.clear();
        sim_rules.map_spawns_3.clear();

        if (const auto* bv = msg.find("budgets"); bv && bv->is_object()) {
            first_cpu_ms = static_cast<int>(bv->get_int("firstCpuMs", first_cpu_ms));
            step_cpu_ms = static_cast<int>(bv->get_int("stepCpuMs", step_cpu_ms));
        }
        has_prev = false;
    }

    Engine build_engine_from_obs(const chain_json::Value& o, int& out_my_seat) {
        Engine eng;
        eng.rules = sim_rules;
        eng.seed = seed;
        eng.tick = static_cast<int>(o.get_int("tick", 0));
        eng.finished = false;
        out_my_seat = static_cast<int>(o.get_int("seat", 0));
        eng.arena_radius = o.get_number("arena_radius", sim_rules.initial_radius);

        if (const auto* a = o.find("platforms"); a && a->is_array()) {
            eng.platforms.reserve(a->arr_val.size());
            for (const auto& pv : a->arr_val) {
                if (!pv.is_object()) continue;
                Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
                eng.platforms.push_back({pv.get_string("kind", "circle"), pv.get_string("role", "island"),
                                         pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                                         pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
            }
        }
        if (const auto* a = o.find("pits"); a && a->is_array()) {
            eng.pits.reserve(a->arr_val.size());
            for (const auto& pv : a->arr_val) {
                if (!pv.is_object()) continue;
                Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
                eng.pits.push_back({pv.get_string("kind", "circle"), "pit",
                                    pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                                    pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
            }
        }
        if (const auto* a = o.find("pillars"); a && a->is_array()) {
            eng.pillars.reserve(a->arr_val.size());
            for (const auto& p : a->arr_val) {
                if (p.is_object()) {
                    eng.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
                }
            }
        }
        if (const auto* a = o.find("walls"); a && a->is_array()) {
            eng.walls.reserve(a->arr_val.size());
            for (const auto& w : a->arr_val) {
                if (w.is_object()) {
                    eng.walls.push_back({w.get_number("x1"), w.get_number("y1"),
                                         w.get_number("x2"), w.get_number("y2"), w.get_number("r", 0.8)});
                }
            }
        }

        int max_seat = out_my_seat;
        if (const auto* a = o.find("players"); a && a->is_array()) {
            for (const auto& p : a->arr_val) {
                if (p.is_object()) {
                    max_seat = std::max(max_seat, static_cast<int>(p.get_int("seat", 0)));
                }
            }
            const int n = max_seat + 1;
            eng.players.resize(n);
            for (int i = 0; i < n; ++i) {
                eng.players[i].seat = i;
                eng.players[i].team = i;
                eng.players[i].alive = false;
            }
            for (const auto& p : a->arr_val) {
                if (!p.is_object()) continue;
                int s = static_cast<int>(p.get_int("seat", -1));
                if (s < 0 || s >= n) continue;
                PlayerState& st = eng.players[s];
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

        const int n = static_cast<int>(eng.players.size());
        if (const auto* a = o.find("balls"); a && a->is_array()) {
            for (const auto& b : a->arr_val) {
                if (!b.is_object()) continue;
                int owner = static_cast<int>(b.get_int("owner_seat", -1));
                if (owner < 0 || owner >= n) continue;
                PlayerState& pl = eng.players[owner];
                bool balive = b.get_bool("alive", pl.alive);
                if (!pl.alive || !balive) {
                    pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                    pl.ball_vel = {0.0, 0.0};
                    pl.ball_z = 0.0;
                    pl.ball_vz = 0.0;
                    pl.embed_state = "air";
                    pl.extract_progress = 0.0;
                    pl.chain_wrap.clear();
                    continue;
                }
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
            }
        }

        update_tracking(eng);

        eng.hit_cooldowns = hit_cooldowns;
        for (int i = 0; i < n; ++i) {
            eng.players[i].slip_timer = eng.players[i].slipping ? std::max(1, slip_timers[i]) : 0;
            eng.players[i].last_attacker = last_attacker[i];
            eng.players[i].last_hit_tick = last_hit_tick[i];
            eng.players[i].last_toucher = last_toucher[i];
            eng.players[i].last_touch_tick = last_touch_tick[i];
        }
        return eng;
    }

    void update_tracking(const Engine& eng) {
        const int n = static_cast<int>(eng.players.size());
        if (!has_prev || static_cast<int>(prev_players.size()) != n) {
            hit_cooldowns.assign(n, std::vector<int>(n, 0));
            slip_timers.assign(n, 0);
            last_attacker.assign(n, -1);
            last_hit_tick.assign(n, -9999);
            last_toucher.assign(n, -1);
            last_touch_tick.assign(n, -9999);
            inferred.assign(n, InferredIntent{});
            for (int i = 0; i < n; ++i) {
                slip_timers[i] = eng.players[i].slipping ? sim_rules.slip_recovery_ticks : 0;
            }
            prev_players = eng.players;
            prev_tick = eng.tick;
            has_prev = true;
            return;
        }

        int dt_ticks = std::max(1, eng.tick - prev_tick);
        const double dt = 1.0 / static_cast<double>(std::max(1, sim_rules.tick_hz));
        const double m_b = std::max(0.1, sim_rules.ball_mass + 0.5 * sim_rules.chain_mass);

        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                hit_cooldowns[i][j] = std::max(0, hit_cooldowns[i][j] - dt_ticks);
            }
        }

        for (int j = 0; j < n; ++j) {
            const auto& cur_j = eng.players[j];
            const auto& prv_j = prev_players[j];
            if (!prv_j.alive) continue;

            double hp_drop = prv_j.hp - cur_j.hp;
            int best_hitter = -1;
            double best_hit_score = 0.0;
            for (int i = 0; i < n; ++i) {
                if (i == j || !prev_players[i].alive || prev_players[i].team == prv_j.team) continue;
                if (prev_players[i].embed_state != "air") continue;
                Vec2 mid_b = (prev_players[i].ball_pos + eng.players[i].ball_pos) * 0.5;
                Vec2 mid_p = (prv_j.pos + cur_j.pos) * 0.5;
                double min_d = std::min({length(prv_j.pos - prev_players[i].ball_pos),
                                         length(mid_p - mid_b),
                                         length(cur_j.pos - eng.players[i].ball_pos)});
                if (min_d <= sim_rules.ball_radius + sim_rules.player_radius + 0.65) {
                    Vec2 nrm = normalize(prv_j.pos - prev_players[i].ball_pos, {1.0, 0.0});
                    double v_rel = dot(prev_players[i].ball_vel - prv_j.vel, nrm);
                    if (v_rel > best_hit_score) {
                        best_hit_score = v_rel;
                        best_hitter = i;
                    }
                }
            }

            bool got_hammer_hit = false;
            if (hp_drop > 0.05 && best_hitter >= 0 && best_hit_score >= sim_rules.hit_min_speed * 0.75) {
                last_attacker[j] = best_hitter;
                last_hit_tick[j] = eng.tick;
                hit_cooldowns[best_hitter][j] = sim_rules.hit_cooldown_ticks;
                got_hammer_hit = true;
            }

            int best_touch = -1;
            double best_touch_imp = 0.0;
            for (int i = 0; i < n; ++i) {
                if (i == j || !prev_players[i].alive || prev_players[i].team == prv_j.team) continue;
                if (prev_players[i].embed_state == "air") {
                    double d_bb = std::min(length(prv_j.pos - prev_players[i].ball_pos),
                                           length(cur_j.pos - eng.players[i].ball_pos));
                    if (d_bb <= sim_rules.ball_radius + sim_rules.player_radius + 0.40) {
                        Vec2 nrm = normalize(prv_j.pos - prev_players[i].ball_pos, {1.0, 0.0});
                        double vr = dot(prev_players[i].ball_vel - prv_j.vel, nrm);
                        if (vr > best_touch_imp) {
                            best_touch_imp = vr;
                            best_touch = i;
                        }
                    }
                }
                if (!(prev_players[i].embed_state != "air" && prv_j.embed_state != "air")) {
                    double d_clash = std::min(length(prv_j.ball_pos - prev_players[i].ball_pos),
                                              length(cur_j.ball_pos - eng.players[i].ball_pos));
                    if (d_clash <= sim_rules.ball_radius * 2.0 + 0.45) {
                        Vec2 nrm = normalize(prv_j.ball_pos - prev_players[i].ball_pos, {1.0, 0.0});
                        double vr = dot(prev_players[i].ball_vel - prv_j.ball_vel, nrm);
                        if (vr > best_touch_imp) {
                            best_touch_imp = vr;
                            best_touch = i;
                        }
                    }
                }
                double d_body = std::min(length(prv_j.pos - prev_players[i].pos),
                                         length(cur_j.pos - eng.players[i].pos));
                if (d_body <= sim_rules.player_radius * 2.0 + 0.30) {
                    Vec2 nrm = normalize(prv_j.pos - prev_players[i].pos, {1.0, 0.0});
                    double vr = dot(prev_players[i].vel - prv_j.vel, nrm);
                    if (vr > best_touch_imp) {
                        best_touch_imp = vr;
                        best_touch = i;
                    }
                }
            }
            if (best_touch >= 0 && best_touch_imp > 0.2) {
                last_toucher[j] = best_touch;
                last_touch_tick[j] = eng.tick;
            }

            if (!cur_j.slipping) {
                slip_timers[j] = 0;
            } else if (!prv_j.slipping) {
                slip_timers[j] = got_hammer_hit ? sim_rules.hit_slip_ticks : sim_rules.slip_recovery_ticks;
            } else {
                slip_timers[j] = got_hammer_hit
                                     ? sim_rules.hit_slip_ticks
                                     : std::max(1, slip_timers[j] - dt_ticks);
            }

            InferredIntent intent;
            if (cur_j.alive && prv_j.alive && dt_ticks == 1) {
                Vec2 dv_p = cur_j.vel - prv_j.vel;
                if (len2(dv_p) > 0.04) intent.move_dir = normalize(dv_p);
                double stam_spent = prv_j.stamina - cur_j.stamina;
                if (prv_j.embed_state == "air" && cur_j.embed_state == "air" && stam_spent > 0.1) {
                    double bdrag = (prv_j.ball_z <= 0.04 && prv_j.ball_z >= -0.30)
                                       ? sim_rules.ball_ground_drag
                                       : sim_rules.ball_air_drag;
                    Vec2 expected_bv = prv_j.ball_vel * std::max(0.0, 1.0 - bdrag * dt);
                    Vec2 dv_b = cur_j.ball_vel - expected_bv;
                    double max_whip_dv = (sim_rules.whip_max_impulse * dt) / m_b;
                    if (length(dv_b) > 0.35 && max_whip_dv > 1e-6) {
                        intent.whip_dir = normalize(dv_b);
                        intent.whip_power = clamp_val(length(dv_b) / max_whip_dv, 0.0, 1.0);
                    }
                }
            }
            inferred[j] = intent;
        }

        prev_players = eng.players;
        prev_tick = eng.tick;
    }
};

// ============================================================================
// Dual Opponent Action Models (Astra Turbo-Catapult & Sol Railgun Aware!)
// ============================================================================
enum class OppModel { Aggressive, Inertial };

Action predict_enemy_action(const Engine& sim, const ArenaField& field, int seat, int my_seat,
                            int step_idx, const InferredIntent& inf, OppModel model) {
    Action a;
    const PlayerState& ps = sim.players[seat];
    if (!ps.alive) return a;
    const Rules& rules = sim.rules;
    const double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));

    if (ps.embed_state != "air") {
        Vec2 sg = field.fast_safe_grad(ps.pos);
        a.move_x = sg.x;
        a.move_y = sg.y;
        a.stance = 1.0;
        a.reel_power = 1.0;
        return a;
    }

    bool ball_void = (ps.ball_z < -0.05) ||
                     (field.fast_grid_vd(ps.ball_pos) < 0.05 && ps.ball_z < 0.20 && ps.ball_vz < -1.0);
    if (ball_void) {
        Vec2 away = normalize(ps.pos - ps.ball_pos, field.fast_safe_grad(ps.pos));
        a.move_x = away.x;
        a.move_y = away.y;
        a.stance = 1.0;
        a.reel_power = ps.slipping ? 0.0 : 0.45;
        return a;
    }

    Vec2 fut = ps.pos + ps.vel * 0.28;
    if (field.fast_grid_vd(fut) < 0.65 || length(fut) > sim.arena_radius - 0.5) {
        Vec2 sg = field.fast_safe_grad(ps.pos);
        a.move_x = sg.x;
        a.move_y = sg.y;
        a.stance = 1.0;
        return a;
    }

    int inertial_window = (inf.whip_power > 0.50) ? 6 : 3;
    if (model == OppModel::Inertial && step_idx < inertial_window) {
        a.move_x = inf.move_dir.x;
        a.move_y = inf.move_dir.y;
        a.stance = std::max(ps.stance, 0.85);
        if (inf.whip_power > 0.15 && ps.stamina > 6.0) {
            a.whip_x = inf.whip_dir.x;
            a.whip_y = inf.whip_dir.y;
            a.whip_power = inf.whip_power;
            if (dot(ps.ball_pos - ps.pos, inf.whip_dir) < -0.25) {
                a.reel_power = 0.85;
            }
        }
        return a;
    }

    const PlayerState* tgt = nullptr;
    bool incoming_railgun_on_me = false;
    if (sim.players[my_seat].alive) {
        Vec2 b_to_me = sim.players[my_seat].pos - ps.ball_pos;
        double dbm = length(b_to_me);
        if (dbm < 9.2 && dot(ps.ball_vel, normalize(b_to_me, {1.0, 0.0})) > 6.0) {
            tgt = &sim.players[my_seat];
            incoming_railgun_on_me = true;
        }
    }
    if (!tgt) {
        double best_d2 = 1e18;
        for (const auto& other : sim.players) {
            if (!other.alive || other.seat == ps.seat || other.team == ps.team) continue;
            double d2 = len2(other.pos - ps.pos);
            if (other.seat == my_seat && d2 <= sqr(rules.chain_length + 3.0)) {
                d2 *= 0.50;
            }
            if (d2 < best_d2) {
                best_d2 = d2;
                tgt = &other;
            }
        }
    }

    if (!tgt) {
        Vec2 nd = field.query_nav_dir(ps.pos);
        a.move_x = nd.x;
        a.move_y = nd.y;
        a.stance = 0.6;
        return a;
    }

    Vec2 to_tgt = tgt->pos - ps.pos;
    double dist = length(to_tgt);
    Vec2 dir_t = normalize(to_tgt, {1.0, 0.0});
    Vec2 nav_d = field.query_nav_dir(ps.pos);
    Vec2 move_want = (length(ps.pos) > 4.4) ? nav_d : ((dist > 5.8) ? dir_t : Vec2{-dir_t.y, dir_t.x});
    a.move_x = move_want.x;
    a.move_y = move_want.y;

    double bdist = length(ps.ball_pos - ps.pos);
    if (model == OppModel::Inertial) {
        a.stance = 0.95;
        if (bdist > 2.3 && !ps.slipping && ps.stamina > 20.0 && !incoming_railgun_on_me) {
            a.reel_power = 0.65;
        }
        return a;
    }

    if ((dist <= rules.chain_length + 3.2 || incoming_railgun_on_me) && ps.stamina >= 8.0) {
        a.stance = 1.0;
        double closing = dot(ps.ball_vel, normalize(tgt->pos - ps.ball_pos, dir_t));
        if (!incoming_railgun_on_me && bdist > 4.6 && closing < 3.0 && !ps.slipping) {
            a.reel_power = 0.78;
            return a;
        }
        double next_s = std::min(1.0, ps.stance + rules.stance_change_rate_per_sec * dt);
        double grip = lerp(rules.grip_light, rules.grip_braced, next_s);
        double safe_wp = clamp_val((grip - 2.0) / std::max(1.0, rules.whip_max_impulse), 0.55, 1.0);

        double d_bf = length(tgt->pos - ps.ball_pos);
        double lead_t = clamp_val(d_bf / 18.0, 0.08, 0.38);
        Vec2 aim = (tgt->pos + tgt->vel * lead_t) - ps.ball_pos;
        Vec2 wdir = normalize(aim - ps.ball_vel * 0.14, normalize(aim));
        if (step_idx == 0 && inf.whip_power > 0.35) {
            wdir = normalize(wdir * 0.65 + inf.whip_dir * 0.35, wdir);
        }
        a.whip_x = wdir.x;
        a.whip_y = wdir.y;
        a.whip_power = safe_wp;
        if (dot(ps.ball_pos - ps.pos, wdir) < -0.25 && field.fast_grid_vd(ps.pos - wdir * 2.0) > 2.4) {
            a.whip_power = 1.0;
            a.reel_power = 0.90;
        }
    } else {
        a.stance = (length(ps.pos) > 6.5) ? 0.25 : 0.85;
        if (bdist > 2.2 && !ps.slipping && ps.stamina > 25.0) {
            a.stance = 0.95;
            a.reel_power = 0.65;
        }
    }
    return a;
}

// ============================================================================
// 3-Phase Macro-Action & Sol-Discipline Tactical Candidate Generator
// ============================================================================
struct MacroAction {
    Action phase1;
    Action phase2;
    Action phase3;
    int split1 = 12;
    int split2 = 12;
};

double safe_whip_for_stance(const Rules& rules, double cur_stance, double target_stance, double margin = 5.0) {
    double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
    double max_ds = rules.stance_change_rate_per_sec * dt;
    double next_s = clamp_val(cur_stance + clamp_val(target_stance - cur_stance, -max_ds, max_ds), 0.0, 1.0);
    double grip = lerp(rules.grip_light, rules.grip_braced, next_s);
    return clamp_val((grip - margin) / std::max(1.0, rules.whip_max_impulse), 0.0, 1.0);
}

double safe_reel_for_stance(const Rules& rules, double cur_stance, double target_stance, double margin = 12.0) {
    double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
    double max_ds = rules.stance_change_rate_per_sec * dt;
    double next_s = clamp_val(cur_stance + clamp_val(target_stance - cur_stance, -max_ds, max_ds), 0.0, 1.0);
    double grip = lerp(rules.grip_light, rules.grip_braced, next_s);
    return clamp_val((grip - margin) / std::max(1.0, rules.reel_max_impulse), 0.0, 0.88);
}

struct TargetInfo {
    int seat = -1;
    double priority = -1e9;
    Vec2 push_dir = {1.0, 0.0};
    bool wall_pin = false;
    bool steal_opportunity = false;
};

std::vector<TargetInfo> rank_targets(const Engine& eng, const ArenaField& field, int my_seat) {
    std::vector<TargetInfo> list;
    const PlayerState& me = eng.players[my_seat];
    const Rules& rules = eng.rules;

    int alive_enemies = 0;
    for (const auto& p : eng.players) {
        if (p.alive && p.seat != my_seat && p.team != me.team) ++alive_enemies;
    }

    for (const auto& e : eng.players) {
        if (!e.alive || e.seat == my_seat || e.team == me.team) continue;
        TargetInfo ti;
        ti.seat = e.seat;

        double d = length(e.pos - me.pos);
        double vd = field.query_void_dist(eng, e.pos);
        Vec2 e_fut = e.pos + e.vel * 0.30;
        double vd_fut = field.query_void_dist(eng, e_fut);
        Vec2 to_cliff = -field.query_safe_grad(eng, e.pos);

        ObstacleHit oh = field.nearest_obstacle(eng, e.pos);
        Vec2 to_obs = -oh.normal;
        double obs_gap = oh.clearance - rules.player_radius;

        if (obs_gap < 0.85 && vd > 1.3 && dot(normalize(e.pos - me.ball_pos, to_obs), to_obs) > 0.15) {
            ti.push_dir = to_obs;
            ti.wall_pin = true;
        } else {
            ti.push_dir = to_cliff;
        }

        bool my_credit = has_my_kill_credit(e, my_seat, eng.tick, rules, 12);

        double score = 105.0 - 6.8 * d;
        if (!field.walkable_line(eng, me.pos, e.pos, 0.15) && d > rules.chain_length + 1.4) {
            score -= 35.0;
        }
        if (e.embed_state != "air") score += 72.0;
        if (e.slipping) score += 45.0;
        score += (100.0 - e.hp) * 0.54;
        score += std::max(0.0, 2.8 - vd) * 24.0;
        score += std::max(0.0, 2.2 - vd_fut) * 32.0;
        if (ti.wall_pin) score += 34.0;

        if (!my_credit && (vd_fut < 1.2 || e.hp < 32.0)) {
            score += 85.0;
            ti.steal_opportunity = true;
        } else if (my_credit && vd_fut < 0.3 && !eng.is_on_ground(e_fut)) {
            score -= 45.0;
        }

        if (alive_enemies >= 2) {
            for (const auto& o2 : eng.players) {
                if (!o2.alive || o2.seat == my_seat || o2.seat == e.seat || o2.team == me.team) continue;
                Vec2 mid = me.pos + normalize(e.pos - me.pos) * std::min(d * 0.5, 3.0);
                if (length(o2.pos - mid) < 5.5) score -= 24.0;
            }
        }

        ti.priority = score;
        list.push_back(ti);
    }

    std::sort(list.begin(), list.end(), [](const TargetInfo& a, const TargetInfo& b) {
        return a.priority > b.priority;
    });
    return list;
}

std::vector<MacroAction> generate_candidates(const Engine& eng, const ArenaField& field, int my_seat,
                                             const std::vector<TargetInfo>& targets) {
    std::vector<MacroAction> cands;
    cands.reserve(80);

    const PlayerState& me = eng.players[my_seat];
    const Rules& rules = eng.rules;

    Vec2 nav_dir = field.query_nav_dir(me.pos);
    Vec2 safe_grad = field.query_safe_grad(eng, me.pos);
    ObstacleHit my_obs = field.nearest_obstacle(eng, me.pos);
    double my_obs_gap = my_obs.clearance - rules.player_radius;
    double my_vd = field.query_void_dist(eng, me.pos);
    double my_nav_d = field.query_nav_dist(me.pos);
    double my_speed = length(me.vel);
    double bdist = length(me.ball_pos - me.pos);

    auto add_const = [&](const Action& a) {
        cands.push_back({a, a, a, 12, 12});
    };
    auto add_two = [&](const Action& a1, const Action& a2, int split) {
        cands.push_back({a1, a2, a2, split, 12});
    };
    auto add_three = [&](const Action& a1, const Action& a2, const Action& a3, int s1, int s2) {
        cands.push_back({a1, a2, a3, s1, s2});
    };

    const PlayerState* threat = nullptr;
    double best_threat = 0.0;
    bool imminent_ball_hit = false;
    int alive_enemies = 0;
    double min_enemy_dist = 1e9;
    double min_eball_dist = 1e9;
    Vec2 enemy_repel{0.0, 0.0};
    for (const auto& e : eng.players) {
        if (!e.alive || e.seat == my_seat || e.team == me.team) continue;
        ++alive_enemies;
        double de_body = std::max(0.8, length(me.pos - e.pos));
        min_enemy_dist = std::min(min_enemy_dist, de_body);
        if (de_body < 9.0) {
            enemy_repel += normalize(me.pos - e.pos, {1.0, 0.0}) * (1.0 / (de_body * de_body));
        }
        if (e.embed_state != "air") continue;
        Vec2 to_me = me.pos - e.ball_pos;
        double d = length(to_me);
        min_eball_dist = std::min(min_eball_dist, d);
        if (d > 10.5) continue;
        double closing = dot(e.ball_vel - me.vel, normalize(to_me, {1.0, 0.0}));
        if (d < 3.6 && closing >= 5.5) imminent_ball_hit = true;
        double sc = (10.5 - d) + std::max(0.0, closing) * 0.80;
        if (de_body <= rules.chain_length + 1.9) sc += 3.0;
        if (sc > best_threat) {
            best_threat = sc;
            threat = &e;
        }
    }
    bool combat_zone = (min_enemy_dist < 9.6 || min_eball_dist < 8.6);
    double safe_move_stance = combat_zone ? 0.92 : 0.15;

    // ------------------------------------------------------------------------
    // Case 1: Embedded ball
    // ------------------------------------------------------------------------
    if (me.embed_state != "air") {
        add_const({0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0});
        for (int k = 0; k < 8; ++k) {
            Vec2 d = dir_from_angle(kTwoPi * k / 8.0);
            add_const({d.x, d.y, 1.0, 0.0, 0.0, 0.0, 1.0});
        }
        if (field.walkable_line(eng, me.pos, me.ball_pos, 0.45) && field.query_void_dist(eng, me.ball_pos) > 1.2) {
            Vec2 to_anchor = normalize(me.ball_pos - me.pos, safe_grad);
            Action grap{to_anchor.x, to_anchor.y, 0.0, 0.0, 0.0, 0.0, 1.0};
            Action brace{safe_grad.x, safe_grad.y, 1.0, 0.0, 0.0, 0.0, 1.0};
            add_two(grap, brace, 2);
            add_two(grap, brace, 4);
        }
        if (me.extract_progress < 0.22 || imminent_ball_hit) {
            for (int k = 0; k < 4; ++k) {
                Vec2 d = rot_vec(safe_grad, std::cos(kPi * 0.5 * k), std::sin(kPi * 0.5 * k));
                Action dodge{d.x, d.y, 0.25, 0.0, 0.0, 0.0, 0.0};
                Action ext{safe_grad.x, safe_grad.y, 1.0, 0.0, 0.0, 0.0, 1.0};
                add_two(dodge, ext, 2);
            }
        }
        return cands;
    }

    double sw_p1 = safe_whip_for_stance(rules, me.stance, 1.0, 5.0);
    double sr_p1 = safe_reel_for_stance(rules, me.stance, 1.0, 12.0);
    bool sd_mode = (eng.arena_radius < 4.4 || eng.tick >= rules.sudden_death_tick - 15);
    Vec2 center_dir = (sd_mode && len2(me.pos) > 0.01 && eng.pillars.empty() && eng.walls.empty())
                          ? normalize(-me.pos)
                          : nav_dir;

    // Inner-Core Anti-Sandwich Direction: stay inside r ~ 2.0..3.6m on the safe side of (0,0) away from crowd!
    Vec2 core_dir = center_dir;
    if (alive_enemies >= 2 && !sd_mode && my_nav_d < 3.6 && my_vd > 2.6 && len2(enemy_repel) > 1e-6) {
        core_dir = normalize(normalize(enemy_repel) * 0.65 + center_dir * 0.55, center_dir);
    }

    // ------------------------------------------------------------------------
    // Family A: Bridge Migration, Inner-Core Anchor, Sol Medium-Reel Re-Cock & Back-Cock!
    // ------------------------------------------------------------------------
    Vec2 brake_dir = (my_speed > 2.0) ? normalize(safe_grad * 0.65 - normalize(me.vel) * 0.75, safe_grad) : core_dir;
    add_const({center_dir.x, center_dir.y, safe_move_stance, 0.0, 0.0, 0.0, 0.0});
    add_const({core_dir.x, core_dir.y, 0.92, 0.0, 0.0, 0.0, 0.0});
    add_const({safe_grad.x, safe_grad.y, 1.0, 0.0, 0.0, 0.0, 0.0});
    add_const({brake_dir.x, brake_dir.y, 1.0, 0.0, 0.0, 0.0, 0.0});
    add_const({0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0});

    // Sol Grip-Safe Medium-Reel Re-Cock (0.55..0.78 reel -> ZERO self-slip, snaps extended ball to hand!)
    if (bdist > 1.5 && !me.slipping && me.stamina > 12.0) {
        int r_ticks = clamp_val(static_cast<int>(std::round(bdist * 1.2)), 2, 7);
        Action cock1{core_dir.x, core_dir.y, 1.0, 0.0, 0.0, 0.0, std::min(0.68, sr_p1)};
        Action cock2{core_dir.x, core_dir.y, 1.0, 0.0, 0.0, 0.0, 0.76};
        Action coast{core_dir.x, core_dir.y, (my_nav_d > 5.5 ? safe_move_stance : 0.92), 0.0, 0.0, 0.0, 0.0};
        add_three(cock1, cock2, coast, 2, r_ticks);
    }

    if (my_obs_gap < 1.35) {
        Vec2 unpin = normalize(my_obs.normal * 0.8 + safe_grad * 0.4, my_obs.normal);
        add_const({unpin.x, unpin.y, 0.30, 0.0, 0.0, 0.0, 0.0});
        add_const({unpin.x, unpin.y, 1.0, 0.0, 0.0, 0.0, 0.0});
    }

    // ------------------------------------------------------------------------
    // Family B: Unconditional Void-Ball Rescue & Emergency-Only Cliff Thrusters
    // ------------------------------------------------------------------------
    bool ball_void_risk = (!eng.is_on_ground(me.ball_pos) && me.ball_z < 0.45) || (me.ball_z < -0.02);
    if (ball_void_risk) {
        Vec2 pull_away = normalize(safe_grad * 0.75 + normalize(me.pos - me.ball_pos, safe_grad) * 0.65, safe_grad);
        for (double rp : {0.32, 0.52, 0.72}) {
            double r_use = me.slipping ? 0.0 : std::min(rp, sr_p1);
            Action resc1{pull_away.x, pull_away.y, 1.0, 0.0, 0.0, 0.0, r_use};
            Action resc2{pull_away.x, pull_away.y, 1.0, 0.0, 0.0, 0.0, rp};
            add_two(resc1, resc2, 2);
        }
        Vec2 out_b = normalize(me.ball_pos - me.pos, -safe_grad);
        Action dlift1{pull_away.x, pull_away.y, 1.0, out_b.x, out_b.y, 0.58, 0.52};
        Action dlift2{pull_away.x, pull_away.y, 1.0, 0.0, 0.0, 0.0, std::min(0.72, sr_p1)};
        add_two(dlift1, dlift2, 2);
    }

    bool cliff_crisis = me.slipping || !eng.is_on_ground(me.pos + me.vel * 0.32) ||
                        (my_vd < 0.90 && dot(me.vel, -safe_grad) > 1.2);
    if (cliff_crisis) {
        Vec2 thrust_whip = -safe_grad;
        if (my_speed > 3.5 && dot(me.vel, -safe_grad) > 1.0) {
            thrust_whip = normalize(me.vel);
        }
        Action thr1{safe_grad.x, safe_grad.y, 1.0, thrust_whip.x, thrust_whip.y, 1.0, 0.0};
        Action recov{safe_grad.x, safe_grad.y, 1.0, 0.0, 0.0, 0.0, 0.50};
        add_two(thr1, recov, 1);
        add_two(thr1, recov, 2);
    }

    // ------------------------------------------------------------------------
    // Family C: Grip-Safe Lateral Recoil-Sidestep-Parry & Active Ball-Clash
    // ------------------------------------------------------------------------
    if (threat) {
        Vec2 inc = threat->ball_vel;
        Vec2 to_me = normalize(me.pos - threat->ball_pos, {1.0, 0.0});
        Vec2 axis = (len2(inc) > 4.0) ? normalize(inc) : to_me;
        Vec2 dodge_l = {-axis.y, axis.x};
        Vec2 dodge_r = {axis.y, -axis.x};
        add_const({dodge_l.x, dodge_l.y, 1.0, 0.0, 0.0, 0.0, 0.0});
        add_const({dodge_r.x, dodge_r.y, 1.0, 0.0, 0.0, 0.0, 0.0});
        add_const({dodge_l.x, dodge_l.y, combat_zone ? 0.85 : 0.25, 0.0, 0.0, 0.0, 0.0});
        add_const({dodge_r.x, dodge_r.y, combat_zone ? 0.85 : 0.25, 0.0, 0.0, 0.0, 0.0});

        for (const Vec2& dg : {dodge_l, dodge_r}) {
            Vec2 counter_w = normalize((-dg) * 0.65 + (-to_me) * 0.60, -dg);
            Action rp1{dg.x, dg.y, 1.0, counter_w.x, counter_w.y, sw_p1, 0.0};
            Action rp2{dg.x, dg.y, 1.0, counter_w.x, counter_w.y, 0.96, 0.0};
            Action rp3{dg.x, dg.y, 1.0, 0.0, 0.0, 0.0, 0.65};
            add_three(rp1, rp2, rp3, 2, 5);
        }

        Vec2 best_dodge = (field.query_void_dist(eng, me.pos + dodge_l) >= field.query_void_dist(eng, me.pos + dodge_r))
                              ? dodge_l
                              : dodge_r;
        if (my_obs_gap < 1.1) {
            best_dodge = normalize(best_dodge * 0.6 + my_obs.normal * 0.7, best_dodge);
        }
        for (double lt : {0.08, 0.18}) {
            Vec2 intercept = threat->ball_pos + threat->ball_vel * lt;
            Vec2 parry_w = normalize((intercept - me.ball_pos) - me.ball_vel * 0.12, normalize(intercept - me.ball_pos));
            Action p1{best_dodge.x, best_dodge.y, 1.0, parry_w.x, parry_w.y, sw_p1, 0.0};
            Action p2{best_dodge.x, best_dodge.y, 1.0, parry_w.x, parry_w.y, 0.96, 0.0};
            Action p_recock{best_dodge.x, best_dodge.y, 1.0, 0.0, 0.0, 0.0, 0.65};
            add_three(p1, p2, p_recock, 2, 6);
        }
    }

    // ------------------------------------------------------------------------
    // Family D: Sol Back-Cocked Full-Runway Railgun (Grip-Safe, Zero Self-Slip!)
    // ------------------------------------------------------------------------
    int max_tgts = std::min(static_cast<int>(targets.size()), 2);
    for (int ti = 0; ti < max_tgts; ++ti) {
        const TargetInfo& tinfo = targets[ti];
        const PlayerState& foe = eng.players[tinfo.seat];
        Vec2 to_foe = foe.pos - me.pos;
        double d_foe = length(to_foe);
        Vec2 dir_foe = normalize(to_foe, {1.0, 0.0});

        Vec2 strafe_l = {-dir_foe.y, dir_foe.x};
        Vec2 strafe_r = {dir_foe.y, -dir_foe.x};
        Vec2 best_strafe = (field.query_void_dist(eng, me.pos + strafe_l * 1.2) >=
                            field.query_void_dist(eng, me.pos + strafe_r * 1.2))
                               ? strafe_l
                               : strafe_r;

        Vec2 combat_move = core_dir;
        if (!sd_mode) {
            if (my_nav_d > 3.6) {
                combat_move = normalize(center_dir * 0.78 + best_strafe * 0.32, center_dir);
            } else if (d_foe > 6.8) {
                combat_move = field.walkable_line(eng, me.pos, foe.pos, 0.40) ? dir_foe : core_dir;
            } else if (d_foe < 3.6) {
                combat_move = normalize(-dir_foe * 0.55 + core_dir * 0.65, core_dir);
            } else {
                combat_move = normalize(best_strafe * 0.55 + core_dir * 0.60, best_strafe);
            }
            if (my_obs_gap < 1.05) {
                combat_move = normalize(combat_move * 0.5 + my_obs.normal * 0.8, my_obs.normal);
            }
        }

        double d_bf = length(foe.pos - me.ball_pos);
        double v0 = std::max(0.0, dot(me.ball_vel, normalize(foe.pos - me.ball_pos, dir_foe)));
        double t_imp = clamp_val((std::sqrt(v0 * v0 + 120.0 * d_bf) - v0) / 60.0, 0.08, 0.43);
        std::array<double, 3> leads = {std::max(0.06, t_imp * 0.65), t_imp, std::min(0.45, t_imp * 1.25)};

        int whip_end = clamp_val(static_cast<int>(std::ceil(t_imp * 20.0)) + 2, 6, 10);
        Action recock_act{combat_move.x, combat_move.y, 1.0, 0.0, 0.0, 0.0, 0.65};

        for (double lead_t : leads) {
            Vec2 foe_pred = foe.pos + foe.vel * lead_t;
            Vec2 hazard_aim_pt = foe_pred - tinfo.push_dir * 0.42;

            for (int use_hazard = 0; use_hazard <= (ti == 0 ? 1 : 0); ++use_hazard) {
                Vec2 target_pt = use_hazard ? hazard_aim_pt : foe_pred;
                Vec2 raw_aim = target_pt - me.ball_pos;
                Vec2 wdir = normalize(raw_aim - me.ball_vel * 0.14, normalize(raw_aim));

                Action s1{combat_move.x, combat_move.y, 1.0, wdir.x, wdir.y, std::max(0.35, sw_p1), 0.0};
                Action s2{combat_move.x, combat_move.y, 1.0, wdir.x, wdir.y, sd_mode ? 0.80 : 1.0, 0.0};

                // Full-runway grip-safe Railgun Smash -> Medium-reel Re-Cock!
                add_three(s1, s2, recock_act, 2, whip_end);
            }
        }

        // Ball-clash intercept (parry + kill-steal!)
        if (foe.embed_state == "air" && (ti == 0 || tinfo.steal_opportunity) && length(foe.ball_pos - me.ball_pos) < 8.5) {
            Vec2 b_aim = (foe.ball_pos + foe.ball_vel * 0.14) - me.ball_pos;
            Vec2 bw = normalize(b_aim - me.ball_vel * 0.14, normalize(b_aim));
            Action c1{combat_move.x, combat_move.y, 1.0, bw.x, bw.y, std::max(0.40, sw_p1), 0.0};
            Action c2{combat_move.x, combat_move.y, 1.0, bw.x, bw.y, 0.96, 0.0};
            add_three(c1, c2, recock_act, 2, 7);
        }

        if (ti == 0) {
            // Sol 160-180 deg Back-Swing Cocking:
            // Pulls ball 1.6m BEHIND our body opposite foe (loading an 8.1m runway!), either holding or immediately firing!
            if (me.stamina > 28.0 && !me.slipping) {
                Vec2 back_pt = me.pos - dir_foe * 1.65;
                Vec2 back_w = normalize((back_pt - me.ball_pos) - me.ball_vel * 0.14, -dir_foe);
                Vec2 fire_w = normalize((foe.pos + foe.vel * 0.34) - back_pt, dir_foe);

                // Variant 1: 3-tick grip-safe Back-Swing -> Coast & Hold cocked behind back!
                Action bs1{combat_move.x, combat_move.y, 1.0, back_w.x, back_w.y, std::min(0.72, sw_p1), 0.0};
                Action bs2{combat_move.x, combat_move.y, 1.0, back_w.x, back_w.y, 0.72, 0.0};
                Action hold{combat_move.x, combat_move.y, 0.95, 0.0, 0.0, 0.0, 0.0};
                add_three(bs1, bs2, hold, 1, 3);

                // Variant 2: 3-tick Back-Swing -> 8-tick Full-Runway Railgun Fire through own body!
                Action fire2{combat_move.x, combat_move.y, 1.0, fire_w.x, fire_w.y, 1.0, 0.0};
                add_three(bs1, fire2, recock_act, 3, 11);
            }

            // Medium-Reel Re-Cock -> Full-Runway Railgun Fire (when ball is currently extended > 1.9m)
            if (bdist > 1.9 && !me.slipping) {
                Vec2 fire_w = normalize((foe.pos + foe.vel * 0.34) - me.pos, dir_foe);
                Action ck1{combat_move.x, combat_move.y, 1.0, 0.0, 0.0, 0.0, std::min(0.78, sr_p1)};
                Action ck2{combat_move.x, combat_move.y, 1.0, 0.0, 0.0, 0.0, 0.85};
                Action fire3{combat_move.x, combat_move.y, 1.0, fire_w.x, fire_w.y, 1.0, 0.0};
                add_three(ck1, ck2, fire3, 2, 4);
            }

            // Flank-Around-Shield Aiming (+-0.66m offset to bypass guarding hammer)
            Vec2 foe_pred = foe.pos + foe.vel * t_imp;
            Vec2 lof = normalize(foe_pred - me.ball_pos, dir_foe);
            Vec2 lof_perp = {-lof.y, lof.x};
            for (double side : {0.66, -0.66}) {
                Vec2 flank_pt = foe_pred + lof_perp * side;
                Vec2 fw = normalize((flank_pt - me.ball_pos) - me.ball_vel * 0.14, lof);
                Action f1{combat_move.x, combat_move.y, 1.0, fw.x, fw.y, std::max(0.40, sw_p1), 0.0};
                Action f2{combat_move.x, combat_move.y, 1.0, fw.x, fw.y, 1.0, 0.0};
                add_three(f1, f2, recock_act, 2, whip_end);
            }

            // Orbital Arc-to-Snap Curved Strikes
            Vec2 rel_b = me.ball_pos - me.pos;
            Vec2 tang_ccw = normalize({-rel_b.y, rel_b.x}, {0.0, 1.0});
            Vec2 tang_cw = -tang_ccw;
            Vec2 snap_aim = normalize((foe.pos + foe.vel * 0.24) - me.ball_pos, dir_foe);
            for (const Vec2& tg : {tang_ccw, tang_cw}) {
                Vec2 spiral = normalize(tg * 0.78 + dir_foe * 0.42, tg);
                Action orb1{combat_move.x, combat_move.y, 1.0, spiral.x, spiral.y, std::max(0.40, sw_p1), 0.0};
                Action snap2{combat_move.x, combat_move.y, 1.0, snap_aim.x, snap_aim.y, 1.0, 0.0};
                add_three(orb1, snap2, recock_act, 3, 9);
            }

            // Pull-Through Backstrike when ball is already beyond foe
            if (bdist > 2.8 && !me.slipping && dot(me.ball_pos - foe.pos, dir_foe) > 0.2) {
                Vec2 b_to_foe = normalize((foe.pos + foe.vel * 0.10) - me.ball_pos, -dir_foe);
                Action back1{combat_move.x, combat_move.y, 1.0, b_to_foe.x, b_to_foe.y,
                             std::min(0.48, sw_p1 * 0.55), std::min(0.50, sr_p1 * 0.6)};
                Action back2{combat_move.x, combat_move.y, 1.0, b_to_foe.x, b_to_foe.y, 0.50, 0.52};
                add_three(back1, back2, recock_act, 2, 7);
            }
        }
    }

    // ------------------------------------------------------------------------
    // Family E: 8-Direction Emergency / Micro-Positioning Coverage
    // ------------------------------------------------------------------------
    double e_stance = (combat_zone || my_vd < 2.0 || best_threat > 5.5 || my_obs_gap < 0.9) ? 0.95 : 0.30;
    for (int k = 0; k < 8; ++k) {
        Vec2 d = dir_from_angle(kTwoPi * k / 8.0);
        add_const({d.x, d.y, e_stance, 0.0, 0.0, 0.0, 0.0});
    }

    return cands;
}

// ============================================================================
// Rollout Simulation & Trajectory State Evaluation
// ============================================================================
struct RolloutContext {
    int my_seat = 0;
    int start_kills = 0;
    bool started_embedded = false;
    int alive_enemies_start = 0;
    int primary_target = -1;
    Vec2 primary_push_dir = {1.0, 0.0};
    std::vector<double> start_hp;
    std::vector<uint8_t> start_alive;
    std::vector<uint8_t> start_slip;
    std::vector<uint8_t> start_credit;
    std::vector<double> start_extract;
};

RolloutContext make_rollout_ctx(const Engine& eng, int my_seat, const std::vector<TargetInfo>& targets) {
    RolloutContext ctx;
    ctx.my_seat = my_seat;
    ctx.start_kills = eng.players[my_seat].kills;
    ctx.started_embedded = (eng.players[my_seat].embed_state != "air");
    if (!targets.empty()) {
        ctx.primary_target = targets[0].seat;
        ctx.primary_push_dir = targets[0].push_dir;
    }
    const int n = static_cast<int>(eng.players.size());
    ctx.start_hp.resize(n, 0.0);
    ctx.start_alive.resize(n, 0);
    ctx.start_slip.resize(n, 0);
    ctx.start_credit.resize(n, 0);
    ctx.start_extract.resize(n, 0.0);
    for (int i = 0; i < n; ++i) {
        ctx.start_hp[i] = eng.players[i].hp;
        ctx.start_alive[i] = eng.players[i].alive ? 1 : 0;
        ctx.start_slip[i] = eng.players[i].slipping ? 1 : 0;
        ctx.start_credit[i] = has_my_kill_credit(eng.players[i], my_seat, eng.tick, eng.rules, 6) ? 1 : 0;
        ctx.start_extract[i] = eng.players[i].extract_progress;
        if (eng.players[i].alive && i != my_seat && eng.players[i].team != eng.players[my_seat].team) {
            ++ctx.alive_enemies_start;
        }
    }
    return ctx;
}

struct SimTrace {
    Engine sim;
    double min_my_vd = 1e9;
    bool ever_embedded_from_air = false;
    bool ever_slipped = false;
    int ticks_air = 0;
    double closest_ball_to_tgt = 1e9;
};

void step_rollout(SimTrace& tr, const ArenaField& field, const MatchTracker& tracker,
                  const RolloutContext& ctx, const MacroAction& mac,
                  int start_h, int end_h, OppModel model, std::vector<Action>& acts_buf) {
    const int n = static_cast<int>(tr.sim.players.size());
    acts_buf.assign(n, Action{});
    for (int h = start_h; h < end_h && !tr.sim.finished; ++h) {
        if (!tr.sim.players[ctx.my_seat].alive) break;
        for (int i = 0; i < n; ++i) {
            if (!tr.sim.players[i].alive) continue;
            if (i == ctx.my_seat) {
                Action ma = (h < mac.split1) ? mac.phase1 : ((h < mac.split2) ? mac.phase2 : mac.phase3);
                const PlayerState& mp = tr.sim.players[ctx.my_seat];
                bool iw = (ma.whip_power <= 0.01) || (ma.whip_x * ma.whip_x + ma.whip_y * ma.whip_y <= 1e-10);
                if (mp.embed_state == "air" && iw && ma.reel_power <= 0.01 && mp.stamina > 0.5 &&
                    length(mp.ball_pos - mp.pos) >= tr.sim.rules.embed_min_dist - 0.18 &&
                    mp.ball_z <= 0.16 && mp.ball_z >= -0.08 &&
                    length(mp.ball_vel) < tr.sim.rules.ground_embed_speed + 1.0) {
                    ma.reel_power = 0.03;
                }
                acts_buf[i] = ma;
            } else {
                acts_buf[i] = predict_enemy_action(tr.sim, field, i, ctx.my_seat, h, tracker.inferred[i], model);
            }
        }
        tr.sim.step(acts_buf);

        const PlayerState& me = tr.sim.players[ctx.my_seat];
        if (me.alive) {
            double vd = field.query_void_dist(tr.sim, me.pos);
            if (field.is_on_bridge(tr.sim, me.pos)) vd = std::max(vd, std::min(1.15, vd + 0.35));
            tr.min_my_vd = std::min(tr.min_my_vd, vd);
            if (me.embed_state == "air") {
                ++tr.ticks_air;
            } else if (!ctx.started_embedded) {
                tr.ever_embedded_from_air = true;
            }
            if (me.slipping) tr.ever_slipped = true;
            if (ctx.primary_target >= 0 && tr.sim.players[ctx.primary_target].alive) {
                double bd = length(tr.sim.players[ctx.primary_target].pos - me.ball_pos);
                tr.closest_ball_to_tgt = std::min(tr.closest_ball_to_tgt, bd);
            }
        } else {
            tr.min_my_vd = -1.0;
        }
    }
}

double evaluate_trace(const SimTrace& tr, const ArenaField& field, const RolloutContext& ctx) {
    const Engine& sim = tr.sim;
    const Rules& rules = sim.rules;
    const PlayerState& me = sim.players[ctx.my_seat];

    double score = 0.0;

    // 1. Kills & enemy eliminations
    int kills_gained = me.kills - ctx.start_kills;
    score += 1600.0 * static_cast<double>(kills_gained);

    int enemies_ko = 0;
    int alive_enemies_now = 0;
    const int n = static_cast<int>(sim.players.size());
    for (int i = 0; i < n; ++i) {
        if (i == ctx.my_seat || sim.players[i].team == me.team) continue;
        if (ctx.start_alive[i] && !sim.players[i].alive) ++enemies_ko;
        if (sim.players[i].alive) ++alive_enemies_now;
    }
    if (ctx.alive_enemies_start > 0) {
        score += 480.0 * static_cast<double>(enemies_ko) / static_cast<double>(ctx.alive_enemies_start);
    }

    // 2. Self death check
    if (!me.alive) {
        return score - 32000.0 + 120.0 * static_cast<double>(me.elim_tick);
    }

    // 3. Bridge-Aware Self Ground Margin & Braking Foresight
    double nav_d = field.query_nav_dist(me.pos);
    bool on_bridge = field.is_on_bridge(sim, me.pos);
    double vd_now = field.query_void_dist(sim, me.pos);
    double stop_t = me.slipping ? 0.36 : lerp(0.23, 0.15, me.stance);
    Vec2 p_mid = me.pos + me.vel * (stop_t * 0.55);
    Vec2 p_stop = me.pos + me.vel * stop_t;
    if (me.embed_state == "air" && !sim.is_on_ground(me.ball_pos) && me.ball_z < 0.05) {
        Vec2 pull_d = normalize(me.ball_pos - me.pos, {0.0, 0.0});
        p_stop += pull_d * (me.slipping ? 0.90 : 0.32);
    }
    double vd_mid = field.query_void_dist(sim, p_mid);
    double vd_stop = field.query_void_dist(sim, p_stop);
    bool stop_bridge = field.is_on_bridge(sim, p_stop);

    if (!sim.is_on_ground(p_mid) || !sim.is_on_ground(p_stop)) {
        score -= 8500.0 + 1200.0 * std::min(vd_mid, vd_stop);
    }

    double safe_thresh_now = on_bridge ? 0.88 : 2.05;
    double safe_thresh_stop = stop_bridge ? 0.85 : 1.85;
    if (vd_now < safe_thresh_now) score -= 280.0 * sqr(safe_thresh_now - vd_now);
    if (vd_now < (on_bridge ? 0.62 : 1.05)) score -= 2100.0 * sqr((on_bridge ? 0.62 : 1.05) - vd_now);
    if (vd_stop < safe_thresh_stop) score -= 380.0 * sqr(safe_thresh_stop - vd_stop);
    if (vd_stop < (stop_bridge ? 0.58 : 0.95)) score -= 2300.0 * sqr((stop_bridge ? 0.58 : 0.95) - vd_stop);
    if (tr.min_my_vd < 0.85) score -= 850.0 * sqr(0.85 - tr.min_my_vd);

    double comfort_cap = (nav_d > 5.2) ? 1.25 : 3.40;
    score += 82.0 * std::min(vd_now, comfort_cap);

    // 4. Anti-Wall-Crush / Anti-Slam-KO Defense
    if (alive_enemies_now > 0 && (!sim.pillars.empty() || !sim.walls.empty())) {
        ObstacleHit oh = field.nearest_obstacle(sim, me.pos);
        double obs_gap = oh.clearance - rules.player_radius;
        if (obs_gap < 1.35) {
            double max_pin_threat = 0.0;
            for (int i = 0; i < n; ++i) {
                if (i == ctx.my_seat || !sim.players[i].alive || sim.players[i].team == me.team) continue;
                const auto& e = sim.players[i];
                double de = length(e.pos - me.pos);
                if (de > 9.5) continue;
                double body_align = dot(normalize(me.pos - e.pos, -oh.normal), -oh.normal);
                double ball_align = dot(normalize(me.pos - e.ball_pos, -oh.normal), -oh.normal);
                double align = std::max(body_align, ball_align);
                if (align > -0.15) {
                    double prox = clamp_val((9.5 - de) / 5.0, 0.25, 1.40);
                    max_pin_threat = std::max(max_pin_threat, prox * (0.4 + 0.6 * std::max(0.0, align)));
                }
            }
            if (max_pin_threat > 0.0) {
                score -= max_pin_threat * 420.0 * sqr(1.35 - obs_gap);
                if (obs_gap < 0.60) {
                    score -= max_pin_threat * 2500.0 * sqr(0.60 - obs_gap);
                }
            }
        }
    }

    // 5. Inner-Core Navigation (stays safely clear of outer walls/cliffs while avoiding dead-center crossfire!)
    double r_dist = length(me.pos);
    bool sd_eval = (sim.arena_radius < 4.4 || sim.tick >= rules.sudden_death_tick - 15);
    if (nav_d > 1e5) {
        score -= 5200.0 - 90.0 * r_dist;
    } else {
        double w_nav = (alive_enemies_now == 1) ? 46.0 : 30.0;
        if (sd_eval) {
            w_nav = 210.0;
        } else if (nav_d > 5.4) {
            w_nav = 135.0;  // rush across bridges off outer islands immediately!
        } else if (r_dist > sim.arena_radius - 3.8) {
            w_nav = 105.0;
        } else if (alive_enemies_now >= 2 && nav_d < 2.8) {
            w_nav = 8.0;    // free to offset 1.5-2.8m from (0,0) to avoid 3-way sandwich!
        }
        score -= w_nav * nav_d;
        if (sd_eval) {
            score -= 160.0 * r_dist;
        }
    }

    // 6. HP, Anti-Thrash Stamina Floor, Strict Sol Non-Slip Discipline & Embed
    double hp_weight = (me.hp < 55.0 || sim.tick > 650) ? 25.5 : 18.0;
    score += hp_weight * me.hp;

    score += 2.6 * me.stamina;
    if (me.stamina < 38.0) {
        score -= 190.0 * sqr((38.0 - me.stamina) / 38.0);
    }
    if (me.stamina < 22.0) {
        score -= 360.0 * sqr((22.0 - me.stamina) / 22.0);
    }

    if (me.slipping) {
        score -= 185.0 + 300.0 * std::max(0.0, 2.4 - vd_now);
    } else if (tr.ever_slipped) {
        score -= (vd_now < 2.2 || on_bridge) ? 160.0 : 90.0;
    }

    if (!ctx.started_embedded) {
        if (me.embed_state != "air") {
            score -= (alive_enemies_now > 0) ? 1480.0 : 400.0;
        } else if (tr.ever_embedded_from_air) {
            score -= (alive_enemies_now > 0) ? 880.0 : 200.0;
        }
    } else {
        if (me.embed_state == "air") {
            score += 620.0 + 55.0 * static_cast<double>(tr.ticks_air);
        } else {
            score += 480.0 * me.extract_progress;
        }
    }

    double total_dmg_dealt = 0.0;
    for (int i = 0; i < n; ++i) {
        if (i == ctx.my_seat || sim.players[i].team == me.team) continue;
        if (ctx.start_alive[i]) {
            total_dmg_dealt += std::max(0.0, ctx.start_hp[i] - sim.players[i].hp);
        }
    }
    bool duel_mode = (alive_enemies_now <= 1);

    // 7. Quadratic Void-Ball Hang Discipline & Phase-Switched Aegis/Executioner Ball Control!
    if (me.embed_state == "air") {
        bool b_on_gnd = sim.is_on_ground(me.ball_pos);
        Vec2 b_fut = me.ball_pos + me.ball_vel * 0.16;
        bool b_fut_gnd = sim.is_on_ground(b_fut);
        if (!b_on_gnd) {
            double sink = std::max(0.0, -me.ball_z);
            score -= 95.0 + 340.0 * std::max(0.0, 0.35 - me.ball_z) + 550.0 * sink + 1450.0 * sqr(sink);
        } else if (!b_fut_gnd && (sim.arena_radius < 6.8 || on_bridge)) {
            score -= 90.0;
        }
        if (me.ball_z < -0.15) {
            double sink = -me.ball_z;
            score -= 420.0 * sink + 1100.0 * sqr(sink);
        }

        double bdist = length(me.ball_pos - me.pos);
        double max_closing_foe = 0.0;
        for (int i = 0; i < n; ++i) {
            if (i == ctx.my_seat || !sim.players[i].alive || sim.players[i].team == me.team) continue;
            Vec2 bf = sim.players[i].pos - me.ball_pos;
            if (len2(bf) < sqr(5.4)) {
                max_closing_foe = std::max(max_closing_foe, dot(me.ball_vel, normalize(bf, {1.0, 0.0})));
            }
        }
        // In 3p/4p FFA: keep Aegis Shield tucked close unless landing a heavy (>=20 dmg) or KO blow!
        // In 1v1 Duel: unleash full Railgun freely whenever any hit (>=5 dmg) lands!
        bool unleash_hit = duel_mode ? (total_dmg_dealt >= 5.0 || enemies_ko > 0)
                                     : (total_dmg_dealt >= 20.0 || enemies_ko > 0);
        if (!unleash_hit && max_closing_foe < (duel_mode ? 9.5 : 11.0)) {
            double proj = 0.0;
            if (ctx.primary_target >= 0 && sim.players[ctx.primary_target].alive) {
                Vec2 dir_t = normalize(sim.players[ctx.primary_target].pos - me.pos, {1.0, 0.0});
                proj = dot(me.ball_pos - me.pos, dir_t);
            }
            double w_shield = duel_mode ? 0.55 : 1.0;
            if (bdist <= 2.25 && b_on_gnd) {
                if (proj <= 0.15) {
                    score += w_shield * (82.0 + 30.0 * clamp_val(-proj, 0.0, 1.75));
                } else {
                    score += w_shield * (32.0 - 22.0 * proj);
                }
            } else if (bdist > 2.25) {
                score -= w_shield * (38.0 * (bdist - 2.25) + 65.0 * std::max(0.0, bdist - 4.0));
            }
        }
    }

    // 8. Phase-Switched Damage Evaluation
    for (int i = 0; i < n; ++i) {
        if (i == ctx.my_seat || !sim.players[i].alive || sim.players[i].team == me.team) continue;
        const PlayerState& e = sim.players[i];

        double e_stop_t = e.slipping ? 0.36 : 0.21;
        Vec2 e_fut = e.pos + e.vel * e_stop_t;
        double e_vd = field.query_void_dist(sim, e_fut);
        bool high_value_poke = (ctx.start_extract[i] > 0.05 || e.hp <= 20.0 || e_vd < 1.75 || !sim.is_on_ground(e_fut));

        double dmg = std::max(0.0, ctx.start_hp[i] - e.hp);
        if (dmg > 0.0) {
            double thresh = duel_mode ? 8.5 : 13.0;
            if (high_value_poke) {
                score += 18.5 * dmg + 125.0;
            } else if (dmg < thresh) {
                score += (duel_mode ? 8.0 : 5.5) * dmg;
            } else {
                score += 70.0 + 21.0 * (dmg - thresh) + (dmg >= 22.0 ? 110.0 : 0.0);
            }
        }

        bool my_credit = has_my_kill_credit(e, ctx.my_seat, sim.tick, rules, 0);

        if (!sim.is_on_ground(e_fut)) {
            score += my_credit ? 1350.0 : 460.0;
        } else {
            double edge_press = sqr(std::max(0.0, 2.5 - e_vd));
            score += (my_credit ? 88.0 : 30.0) * edge_press;
        }

        if (!sim.pillars.empty() || !sim.walls.empty()) {
            ObstacleHit eoh = field.nearest_obstacle(sim, e.pos);
            double e_gap = eoh.clearance - rules.player_radius;
            if (e_gap < 0.95) {
                score += 65.0 * sqr(0.95 - e_gap);
            }
        }

        // Only reward holding kill-credit when enemy is ACTUALLY precarious (not on safe 100-HP center enemies!)
        if (my_credit && (e_vd < 2.1 || e.hp < 36.0)) {
            score += 75.0;
            if (!ctx.start_credit[i]) {
                score += 175.0;
            }
        }
        if (e.slipping && !ctx.start_slip[i] && (dmg >= 14.0 || e_vd < 2.4)) score += 135.0;
        if (ctx.start_extract[i] > 0.08 && e.embed_state != "air" && e.extract_progress < 1e-4) {
            score += 210.0;
        }
    }

    // 9. Flexible Railgun Spacing Band [4.3 .. 6.8m] & Inner-Core Anti-Sandwich
    if (ctx.primary_target >= 0 && sim.players[ctx.primary_target].alive && vd_now > 1.2 && nav_d < 5.5) {
        const PlayerState& tgt = sim.players[ctx.primary_target];
        double d_tgt = length(tgt.pos - me.pos);
        if (!sd_eval) {
            if (d_tgt < 4.3) score -= 7.2 * (4.3 - d_tgt);
            else if (d_tgt > 6.8) score -= 6.5 * (d_tgt - 6.8);
            Vec2 me_to_tgt = normalize(tgt.pos - me.pos, {1.0, 0.0});
            score += 42.0 * dot(me_to_tgt, ctx.primary_push_dir);
        } else {
            score += 45.0 * length(tgt.pos);
        }
    }

    if (alive_enemies_now >= 2) {
        for (int i = 0; i < n; ++i) {
            if (i == ctx.my_seat || !sim.players[i].alive || sim.players[i].team == me.team) continue;
            Vec2 v1 = sim.players[i].pos - me.pos;
            double d1 = length(v1);
            if (d1 > 9.0 || d1 < 1e-4) continue;
            for (int j = i + 1; j < n; ++j) {
                if (j == ctx.my_seat || !sim.players[j].alive || sim.players[j].team == me.team) continue;
                Vec2 v2 = sim.players[j].pos - me.pos;
                double d2 = length(v2);
                if (d2 > 9.0 || d2 < 1e-4) continue;
                double c = dot(v1 / d1, v2 / d2);
                if (c < -0.20) {
                    score -= 235.0 * (-c - 0.20);
                }
            }
        }
    }

    return score;
}

// ============================================================================
// Master Decision Controller
// ============================================================================
Action decide_turn(const Engine& eng, MatchTracker& tracker, int my_seat, int64_t turn) {
    double t_start = cpu_time_ms();
    double max_budget_ms = (turn == 0)
                               ? std::min(220.0, tracker.first_cpu_ms * 0.28)
                               : std::min(17.5, tracker.step_cpu_ms * 0.44);

    if (my_seat < 0 || my_seat >= static_cast<int>(eng.players.size()) || !eng.players[my_seat].alive) {
        return Action{};
    }

    ArenaField field;
    field.build(eng);

    auto targets = rank_targets(eng, field, my_seat);
    auto cands = generate_candidates(eng, field, my_seat, targets);
    if (cands.empty()) return Action{};

    RolloutContext ctx = make_rollout_ctx(eng, my_seat, targets);
    std::vector<Action> acts_buf;

    constexpr int kH1 = 8;
    constexpr int kH2 = 12;
    constexpr int kHB = 9;

    struct ScoredCand {
        int idx = 0;
        double s1 = -1e18;
        double final_score = -1e18;
        SimTrace trace_a;
    };
    std::vector<ScoredCand> results(cands.size());

    for (size_t idx = 0; idx < cands.size(); ++idx) {
        results[idx].idx = static_cast<int>(idx);
        results[idx].trace_a.sim = eng;
        results[idx].trace_a.min_my_vd = field.query_void_dist(eng, eng.players[my_seat].pos);
        step_rollout(results[idx].trace_a, field, tracker, ctx, cands[idx], 0, kH1, OppModel::Aggressive, acts_buf);
        results[idx].s1 = evaluate_trace(results[idx].trace_a, field, ctx);
        results[idx].final_score = results[idx].s1;

        if (idx >= 24 && (cpu_time_ms() - t_start) > max_budget_ms * 0.68) {
            results.resize(idx + 1);
            break;
        }
    }

    std::sort(results.begin(), results.end(), [](const ScoredCand& a, const ScoredCand& b) {
        return a.s1 > b.s1;
    });

    int top_k = std::min(static_cast<int>(results.size()), 12);
    int best_slot = 0;
    double best_combined = -1e18;

    for (int k = 0; k < top_k; ++k) {
        if (k >= 3 && (cpu_time_ms() - t_start) > max_budget_ms * 0.88) break;

        ScoredCand& sc = results[k];
        const MacroAction& mac = cands[sc.idx];

        step_rollout(sc.trace_a, field, tracker, ctx, mac, kH1, kH2, OppModel::Aggressive, acts_buf);
        double score_a12 = evaluate_trace(sc.trace_a, field, ctx);

        SimTrace trace_b;
        trace_b.sim = eng;
        trace_b.min_my_vd = field.query_void_dist(eng, eng.players[my_seat].pos);
        step_rollout(trace_b, field, tracker, ctx, mac, 0, kHB, OppModel::Inertial, acts_buf);
        double score_b9 = evaluate_trace(trace_b, field, ctx);

        double comb = 0.64 * score_a12 + 0.36 * score_b9;
        if (!sc.trace_a.sim.players[my_seat].alive || !trace_b.sim.players[my_seat].alive) {
            comb = std::min(comb, 0.50 * score_a12 + 0.50 * score_b9 - 4800.0);
        }
        sc.final_score = comb;
        if (comb > best_combined) {
            best_combined = comb;
            best_slot = k;
        }
    }

    MacroAction best_mac = cands[results[best_slot].idx];

    static constexpr double kPerturbAngles[4] = {0.18, -0.18, 0.35, -0.35};
    for (int pi = 0; pi < 4; ++pi) {
        if ((cpu_time_ms() - t_start) > max_budget_ms * 0.93) break;
        MacroAction pert = best_mac;
        double ca = std::cos(kPerturbAngles[pi]);
        double sa = std::sin(kPerturbAngles[pi]);
        if (pert.phase1.whip_power > 0.05) {
            Vec2 w1 = rot_vec({pert.phase1.whip_x, pert.phase1.whip_y}, ca, sa);
            pert.phase1.whip_x = w1.x;
            pert.phase1.whip_y = w1.y;
            if (pert.phase2.whip_power > 0.05) {
                Vec2 w2 = rot_vec({pert.phase2.whip_x, pert.phase2.whip_y}, ca, sa);
                pert.phase2.whip_x = w2.x;
                pert.phase2.whip_y = w2.y;
            }
        } else {
            Vec2 m1 = rot_vec({pert.phase1.move_x, pert.phase1.move_y}, ca, sa);
            pert.phase1.move_x = m1.x;
            pert.phase1.move_y = m1.y;
            Vec2 m2 = rot_vec({pert.phase2.move_x, pert.phase2.move_y}, ca, sa);
            pert.phase2.move_x = m2.x;
            pert.phase2.move_y = m2.y;
        }

        SimTrace ta;
        ta.sim = eng;
        ta.min_my_vd = field.query_void_dist(eng, eng.players[my_seat].pos);
        step_rollout(ta, field, tracker, ctx, pert, 0, kH2, OppModel::Aggressive, acts_buf);
        double sa12 = evaluate_trace(ta, field, ctx);

        SimTrace tb;
        tb.sim = eng;
        tb.min_my_vd = field.query_void_dist(eng, eng.players[my_seat].pos);
        step_rollout(tb, field, tracker, ctx, pert, 0, kHB, OppModel::Inertial, acts_buf);
        double sb9 = evaluate_trace(tb, field, ctx);

        double comb = 0.64 * sa12 + 0.36 * sb9;
        if (!ta.sim.players[my_seat].alive || !tb.sim.players[my_seat].alive) {
            comb = std::min(comb, 0.50 * sa12 + 0.50 * sb9 - 4800.0);
        }
        if (comb > best_combined + 1.0) {
            best_combined = comb;
            best_mac = pert;
        }
    }

    Action final_act = Action::sanitized(best_mac.phase1);

    // Opponent-independent + exact 1-tick Ground-Embed Prevention Guard
    const PlayerState& me = eng.players[my_seat];
    bool idle_whip = (final_act.whip_power <= 0.01) ||
                     (final_act.whip_x * final_act.whip_x + final_act.whip_y * final_act.whip_y <= 1e-10);
    bool idle_reel = (final_act.reel_power <= 0.01);
    if (me.embed_state == "air" && idle_whip && idle_reel && me.stamina > 0.5) {
        bool near_stall = (length(me.ball_pos - me.pos) >= eng.rules.embed_min_dist - 0.25 &&
                           me.ball_z <= 0.22 && me.ball_z >= -0.10 &&
                           length(me.ball_vel) < eng.rules.ground_embed_speed + 1.4);
        if (near_stall) {
            final_act.reel_power = 0.03;
        } else {
            Engine sim1 = eng;
            const int n = static_cast<int>(sim1.players.size());
            acts_buf.assign(n, Action{});
            acts_buf[my_seat] = final_act;
            sim1.step(acts_buf);
            if (sim1.players[my_seat].alive && sim1.players[my_seat].embed_state == "ground") {
                final_act.reel_power = 0.03;
            }
        }
    }

    return Action::sanitized(final_act);
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    MatchTracker tracker;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg;
        try {
            msg = chain_json::parse(line);
        } catch (...) {
            continue;
        }
        std::string t = msg.get_string("t");
        if (t == "init") {
            tracker.on_init(msg);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                try {
                    int my_seat = 0;
                    Engine eng = tracker.build_engine_from_obs(*obs, my_seat);
                    act = decide_turn(eng, tracker, my_seat, turn);
                } catch (...) {
                    act = Action{};
                }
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
