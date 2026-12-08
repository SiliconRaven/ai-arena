#pragma once
// Fast reusable 8-neighborhood Oktile A* grid pathfinding + string pulling for AI Escort bots.

#include "../include/engine.hpp"

#include <algorithm>
#include <cmath>
#include <queue>
#include <utility>
#include <vector>

namespace escort {

struct NavGrid {
    int w = 60, h = 60;
    const MapData* map = nullptr;
    mutable std::vector<int> seen;
    mutable std::vector<int> prev;
    mutable std::vector<double> gcost;
    mutable int stamp = 0;
    // Straight-line shortcuts and the walkable-line test; game/rules.json "nav" (init with rules to load them;
    // the defaults equal rules.json and engine_test checks that they stay equal).
    double direct_near = 1.1, direct_max = 24.0, line_step = 0.35, line_clearance = 0.32;

    void init(const MapData* m, const Rules& r) {
        init(m);
        direct_near = r.nav_direct_near; direct_max = r.nav_direct_max;
        line_step = r.nav_line_step; line_clearance = r.nav_line_clearance;
    }

    void init(const MapData* m) {
        map = m;
        w = m ? m->width : 60;
        h = m ? m->height : 60;
        seen.assign(w * h, 0);
        prev.assign(w * h, -1);
        gcost.assign(w * h, 1e9);
        stamp = 0;
    }

    bool line_walkable(double sx, double sy, double gx, double gy) const {
        if (!map) return true;
        double d = dist(sx, sy, gx, gy);
        if (d > direct_max) return false;
        int steps = std::max(2, static_cast<int>(std::ceil(d / line_step)));
        for (int i = 1; i <= steps; ++i) {
            double f = static_cast<double>(i) / static_cast<double>(steps);
            double px = sx + (gx - sx) * f;
            double py = sy + (gy - sy) * f;
            int ix = static_cast<int>(px);
            int iy = static_cast<int>(py);
            if (map->is_blocked(ix, iy)) return false;
            // Small radius check so bots do not snag on wall corners
            if (map->is_blocked(static_cast<int>(px + line_clearance), static_cast<int>(py)) ||
                map->is_blocked(static_cast<int>(px - line_clearance), static_cast<int>(py)) ||
                map->is_blocked(static_cast<int>(px), static_cast<int>(py + line_clearance)) ||
                map->is_blocked(static_cast<int>(px), static_cast<int>(py - line_clearance))) {
                return false;
            }
        }
        return true;
    }

    // Internal 8-neighborhood Oktile A* from goal back to start (so prev[start] walks toward goal).
    // Returns true if reachable and populates `out_dist` with grid path length.
    bool compute_astar(double sx, double sy, double gx, double gy, int& out_start, int& out_goal, double& out_dist) const {
        if (static_cast<int>(seen.size()) != w * h) {
            seen.assign(w * h, 0);
            prev.assign(w * h, -1);
            gcost.assign(w * h, 1e9);
            stamp = 0;
        }
        int ix0 = std::clamp(static_cast<int>(sx), 1, w - 2);
        int iy0 = std::clamp(static_cast<int>(sy), 1, h - 2);
        int gx0 = std::clamp(static_cast<int>(gx), 1, w - 2);
        int gy0 = std::clamp(static_cast<int>(gy), 1, h - 2);
        static const int D8[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{-1,1},{1,-1},{-1,-1}};
        if (map->is_blocked(gx0, gy0)) {
            for (const auto& d : D8) {
                if (!map->is_blocked(gx0 + d[0], gy0 + d[1])) {
                    gx0 += d[0];
                    gy0 += d[1];
                    break;
                }
            }
        }
        if (map->is_blocked(ix0, iy0)) {
            for (const auto& d : D8) {
                if (!map->is_blocked(ix0 + d[0], iy0 + d[1])) {
                    ix0 += d[0];
                    iy0 += d[1];
                    break;
                }
            }
        }
        out_start = iy0 * w + ix0;
        out_goal = gy0 * w + gx0;
        if (out_start == out_goal) {
            out_dist = dist(sx, sy, gx, gy);
            return true;
        }

        if (++stamp == 0) {
            std::fill(seen.begin(), seen.end(), 0);
            stamp = 1;
        }

        auto octile = [&](int x, int y) -> double {
            double dx = std::abs(x - ix0);
            double dy = std::abs(y - iy0);
            return std::max(dx, dy) + 0.4142135623730951 * std::min(dx, dy);
        };

        using QNode = std::pair<double, int>;
        std::priority_queue<QNode, std::vector<QNode>, std::greater<QNode>> pq;
        seen[out_goal] = stamp;
        gcost[out_goal] = 0.0;
        prev[out_goal] = out_goal;
        pq.push({octile(gx0, gy0), out_goal});

        while (!pq.empty()) {
            auto [fcur, cur] = pq.top();
            pq.pop();
            if (cur == out_start) {
                out_dist = gcost[out_start];
                return true;
            }
            int cx = cur % w, cy = cur / w;
            double gc = gcost[cur];
            if (fcur - octile(cx, cy) > gc + 1e-6) continue;

            for (int k = 0; k < 8; ++k) {
                int dx = D8[k][0], dy = D8[k][1];
                int nx = cx + dx, ny = cy + dy;
                if (nx < 1 || ny < 1 || nx >= w - 1 || ny >= h - 1) continue;
                if (map->is_blocked(nx, ny)) continue;
                // Prevent diagonal corner clipping through solid/glass wall corners
                if (dx != 0 && dy != 0) {
                    if (map->is_blocked(cx + dx, cy) || map->is_blocked(cx, cy + dy)) continue;
                }
                int ni = ny * w + nx;
                double step_c = (dx != 0 && dy != 0) ? 1.4142135623730951 : 1.0;
                double ng = gc + step_c;
                if (seen[ni] != stamp || ng + 1e-9 < gcost[ni]) {
                    seen[ni] = stamp;
                    gcost[ni] = ng;
                    prev[ni] = cur;
                    pq.push({ng + octile(nx, ny), ni});
                }
            }
        }
        out_dist = 1e9;
        return false;
    }

    // Shortest walkable 8-neighborhood path distance in tiles (returns Euclidean if line_walkable, 1e9 if unreachable).
    double path_dist(double sx, double sy, double gx, double gy) const {
        if (!map) return dist(sx, sy, gx, gy);
        double d = dist(sx, sy, gx, gy);
        if (d < direct_near || line_walkable(sx, sy, gx, gy)) return d;
        int s_idx = 0, g_idx = 0;
        double pd = 1e9;
        if (!compute_astar(sx, sy, gx, gy, s_idx, g_idx, pd)) return 1e9;
        return pd;
    }

    Vec2 step_toward(double sx, double sy, double gx, double gy) const {
        if (!map) return norm_vec(gx - sx, gy - sy);
        if (dist(sx, sy, gx, gy) < direct_near || line_walkable(sx, sy, gx, gy)) {
            return norm_vec(gx - sx, gy - sy);
        }
        int start_idx = 0, goal_idx = 0;
        double pd = 1e9;
        if (!compute_astar(sx, sy, gx, gy, start_idx, goal_idx, pd)) {
            return norm_vec(gx - sx, gy - sy);
        }
        if (start_idx == goal_idx) return norm_vec(gx - sx, gy - sy);

        // String-pull forward up to 8 hops along the A* path for smooth non-zigzag travel
        int cur = prev[start_idx];
        double tx = (cur % w) + 0.5, ty = (cur / w) + 0.5;
        int probe = cur;
        for (int hops = 0; hops < 8 && probe >= 0 && probe != goal_idx; ++hops) {
            int nxt = prev[probe];
            if (nxt < 0 || nxt == probe) break;
            double cand_x = (nxt % w) + 0.5, cand_y = (nxt / w) + 0.5;
            if (line_walkable(sx, sy, cand_x, cand_y)) {
                tx = cand_x;
                ty = cand_y;
            }
            probe = nxt;
        }
        return norm_vec(tx - sx, ty - sy);
    }
};

}  // namespace escort
