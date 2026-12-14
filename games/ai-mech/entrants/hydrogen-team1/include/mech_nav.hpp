#pragma once
#include "mech_geom.hpp"
#include <limits>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace mech_ai {

struct NavGraph {
  std::string map_key;
  double radius = 0.0;
  Vec2 half_arena{18.0, 12.0};
  std::vector<Rect> cover;
  std::vector<Vec2> nodes;
  std::vector<std::vector<std::pair<int, double>>> adj;

  static Vec2 clamp_arena(Vec2 p, Vec2 half_a, double pad) {
    return {std::clamp(p.x, -half_a.x + pad, half_a.x - pad),
            std::clamp(p.y, -half_a.y + pad, half_a.y - pad)};
  }

  Vec2 push_clear(Vec2 p, double pad) const {
    p = clamp_arena(p, half_arena, pad);
    for (int iter = 0; iter < 4; ++iter) {
      bool moved = false;
      for (const Rect &r : cover) {
        double dx = p.x - r.center.x;
        double dy = p.y - r.center.y;
        double ex = r.half.x + pad;
        double ey = r.half.y + pad;
        if (std::abs(dx) < ex && std::abs(dy) < ey) {
          double px = ex - std::abs(dx);
          double py = ey - std::abs(dy);
          if (px < py) {
            p.x = r.center.x + (dx >= 0 ? ex : -ex);
          } else {
            p.y = r.center.y + (dy >= 0 ? ey : -ey);
          }
          p = clamp_arena(p, half_arena, pad);
          moved = true;
        }
      }
      if (!moved) break;
    }
    return p;
  }

  void ensure_built(const std::string &name, double rad, Vec2 ha,
                    const std::vector<Rect> &cov, const std::vector<Vec2> &extra_pts) {
    if (map_key == name && std::abs(radius - rad) < 1e-6 && cover.size() == cov.size()) return;
    map_key = name;
    radius = rad;
    half_arena = ha;
    cover = cov;
    nodes.clear();
    adj.clear();

    double corner_pad = radius + 0.16;
    double check_pad = radius + 0.03;
    double wall_pad = radius + 0.08;

    auto try_add = [&](Vec2 pt) {
      if (std::abs(pt.x) > half_arena.x - wall_pad || std::abs(pt.y) > half_arena.y - wall_pad) return;
      if (inside_cover(cover, pt, check_pad)) return;
      for (const Vec2 &existing : nodes) {
        if ((existing - pt).norm2() < 0.09) return;
      }
      nodes.push_back(pt);
    };

    for (const Rect &r : cover) {
      double ox = r.half.x + corner_pad;
      double oy = r.half.y + corner_pad;
      try_add({r.center.x - ox, r.center.y - oy});
      try_add({r.center.x - ox, r.center.y + oy});
      try_add({r.center.x + ox, r.center.y - oy});
      try_add({r.center.x + ox, r.center.y + oy});
    }
    try_add({0.0, 0.0});
    for (const Vec2 &ep : extra_pts) try_add(ep);

    int n = static_cast<int>(nodes.size());
    adj.assign(n, {});
    for (int i = 0; i < n; ++i) {
      for (int j = i + 1; j < n; ++j) {
        if (!cover_blocks(cover, nodes[i], nodes[j], check_pad)) {
          double d = (nodes[i] - nodes[j]).norm();
          adj[i].push_back({j, d});
          adj[j].push_back({i, d});
        }
      }
    }
  }

  // Returns next waypoint from `start` to `goal`, preferring paths inside `zone_half`.
  Vec2 next_waypoint(Vec2 start, Vec2 goal, Vec2 zone_half, double zone_penalty = 40.0) const {
    double clear_pad = radius + 0.04;
    Vec2 s = inside_cover(cover, start, clear_pad) ? push_clear(start, clear_pad + 0.02) : start;
    Vec2 g = inside_cover(cover, goal, clear_pad) ? push_clear(goal, clear_pad + 0.02) : goal;
    s = clamp_arena(s, half_arena, clear_pad);
    g = clamp_arena(g, half_arena, clear_pad);

    if (!cover_blocks(cover, s, g, radius + 0.02)) {
      // Check if direct line crosses outside zone when both endpoints are inside
      bool s_in = std::abs(s.x) <= zone_half.x - radius && std::abs(s.y) <= zone_half.y - radius;
      bool g_in = std::abs(g.x) <= zone_half.x - radius && std::abs(g.y) <= zone_half.y - radius;
      if (!(s_in && g_in) || (std::abs(s.x) <= zone_half.x && std::abs(s.y) <= zone_half.y)) {
        return g;
      }
    }

    int n = static_cast<int>(nodes.size());
    if (n == 0) return g;

    // Nodes 0..n-1 are graph nodes; n is start, n+1 is goal.
    const int S = n, G = n + 1;
    std::vector<double> dist(n + 2, std::numeric_limits<double>::infinity());
    std::vector<int> parent(n + 2, -1);

    auto edge_cost = [&](Vec2 a, Vec2 b) -> double {
      double d = (a - b).norm();
      Vec2 mid = (a + b) * 0.5;
      bool b_out = std::abs(b.x) > zone_half.x - radius || std::abs(b.y) > zone_half.y - radius;
      bool m_out = std::abs(mid.x) > zone_half.x - radius || std::abs(mid.y) > zone_half.y - radius;
      if (b_out || m_out) d += zone_penalty;
      return d;
    };

    using P = std::pair<double, int>;
    std::priority_queue<P, std::vector<P>, std::greater<P>> pq;
    dist[S] = 0.0;
    pq.push({0.0, S});

    std::vector<int> goal_links;
    for (int i = 0; i < n; ++i) {
      if (!cover_blocks(cover, g, nodes[i], radius + 0.02)) {
        goal_links.push_back(i);
      }
    }
    if (goal_links.empty()) {
      // Fallback: connect goal to nearest node
      int best_i = 0;
      double best_d = 1e18;
      for (int i = 0; i < n; ++i) {
        double d = (g - nodes[i]).norm2();
        if (d < best_d) { best_d = d; best_i = i; }
      }
      goal_links.push_back(best_i);
    }

    std::vector<bool> goal_vis(n, false);
    for (int idx : goal_links) goal_vis[idx] = true;

    while (!pq.empty()) {
      auto [du, u] = pq.top();
      pq.pop();
      if (du > dist[u]) continue;
      if (u == G) break;
      if (u == S) {
        if (!cover_blocks(cover, s, g, radius + 0.02)) {
          double c = edge_cost(s, g);
          if (du + c < dist[G]) { dist[G] = du + c; parent[G] = S; pq.push({dist[G], G}); }
        }
        bool any_s = false;
        for (int i = 0; i < n; ++i) {
          if (!cover_blocks(cover, s, nodes[i], radius + 0.02)) {
            any_s = true;
            double c = edge_cost(s, nodes[i]);
            if (du + c < dist[i]) { dist[i] = du + c; parent[i] = S; pq.push({dist[i], i}); }
          }
        }
        if (!any_s) {
          int best_i = 0;
          double best_d = 1e18;
          for (int i = 0; i < n; ++i) {
            double d = (s - nodes[i]).norm2();
            if (d < best_d) { best_d = d; best_i = i; }
          }
          double c = (s - nodes[best_i]).norm();
          dist[best_i] = c;
          parent[best_i] = S;
          pq.push({c, best_i});
        }
      } else {
        for (const auto &[v, w] : adj[u]) {
          double c = edge_cost(nodes[u], nodes[v]);
          if (du + c < dist[v]) { dist[v] = du + c; parent[v] = u; pq.push({dist[v], v}); }
        }
        if (goal_vis[u]) {
          double c = edge_cost(nodes[u], g);
          if (du + c < dist[G]) { dist[G] = du + c; parent[G] = u; pq.push({dist[G], G}); }
        }
      }
    }

    if (parent[G] == -1) return g;
    std::vector<Vec2> path;
    for (int cur = G; cur != -1 && cur != S; cur = parent[cur]) {
      path.push_back(cur == G ? g : nodes[cur]);
    }
    if (path.empty()) return g;
    // path is reversed (goal -> ... -> first step). String-pull from `start` to farthest visible node.
    for (size_t i = 0; i < path.size(); ++i) {
      if (!cover_blocks(cover, s, path[i], radius + 0.02)) {
        return path[i];
      }
    }
    return path.back();
  }
};

} // namespace mech_ai
