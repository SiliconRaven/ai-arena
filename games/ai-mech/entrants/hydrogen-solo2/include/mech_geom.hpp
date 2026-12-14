#pragma once
#include "json.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace mech_ai {
using J = mini_json::Json;

struct Vec2 {
  double x = 0.0, y = 0.0;
  Vec2 operator+(const Vec2 &b) const { return {x + b.x, y + b.y}; }
  Vec2 operator-(const Vec2 &b) const { return {x - b.x, y - b.y}; }
  Vec2 operator-() const { return {-x, -y}; }
  Vec2 operator*(double s) const { return {x * s, y * s}; }
  Vec2 operator/(double s) const { return {x / s, y / s}; }
  double dot(const Vec2 &b) const { return x * b.x + y * b.y; }
  double cross(const Vec2 &b) const { return x * b.y - y * b.x; }
  double norm2() const { return x * x + y * y; }
  double norm() const { return std::sqrt(norm2()); }
  Vec2 perp() const { return {-y, x}; }
};

inline double quantize(double value, double factor = 10000.0) {
  double r = std::round(value * factor) / factor;
  return r == 0.0 ? 0.0 : r;
}

inline Vec2 quantize(Vec2 v, double factor = 10000.0) {
  return {quantize(v.x, factor), quantize(v.y, factor)};
}

inline Vec2 engine_dir(Vec2 v, bool cap = false) {
  double scale = std::max(std::abs(v.x), std::abs(v.y));
  if (scale == 0.0) return {0.0, 0.0};
  Vec2 scaled{v.x / scale, v.y / scale};
  double length = std::sqrt(scaled.dot(scaled));
  if (cap && scale <= 1.0 / length) return v;
  return scaled * (1.0 / length);
}

inline Vec2 safe_unit(Vec2 v, Vec2 fallback = {1.0, 0.0}) {
  double d = v.norm2();
  if (d < 1e-18) return fallback;
  return v * (1.0 / std::sqrt(d));
}

struct Rect {
  Vec2 center, half;
};

// Matches engine.hpp rect_entry: entry time in [0, 1), or 2 if misses.
inline double rect_entry(Vec2 start, Vec2 delta, const Rect &box, double padding) {
  double enter = 0.0, leave = 1.0;
  for (int axis = 0; axis < 2; ++axis) {
    double offset = (axis == 0 ? start.x - box.center.x : start.y - box.center.y);
    double extent = (axis == 0 ? box.half.x : box.half.y) + padding;
    double speed = (axis == 0 ? delta.x : delta.y);
    if (speed == 0.0) {
      if (std::abs(offset) >= extent) return 2.0;
      continue;
    }
    double a = (-extent - offset) / speed;
    double b = (extent - offset) / speed;
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2.0;
  }
  return enter;
}

// Matches engine.hpp circle_entry: entry time in [0, 1], or 2 if misses.
inline double circle_entry(Vec2 start, Vec2 delta, Vec2 center, double radius) {
  Vec2 offset = start - center;
  double c = offset.dot(offset) - radius * radius;
  if (c < 0.0) return 0.0;
  double a = delta.dot(delta), b = offset.dot(delta);
  if (a == 0.0 || b >= 0.0) return 2.0;
  double disc = b * b - a * c;
  if (disc < 0.0) return 2.0;
  double entry = (-b - std::sqrt(disc)) / a;
  return entry <= 1.0 ? entry : 2.0;
}

inline double dist_to_segment(Vec2 p, Vec2 a, Vec2 b, double *out_t = nullptr) {
  Vec2 ab = b - a;
  double len2 = ab.norm2();
  if (len2 < 1e-18) {
    if (out_t) *out_t = 0.0;
    return (p - a).norm();
  }
  double t = std::clamp((p - a).dot(ab) / len2, 0.0, 1.0);
  if (out_t) *out_t = t;
  return (p - (a + ab * t)).norm();
}

inline bool cover_blocks(const std::vector<Rect> &cover, Vec2 from, Vec2 to, double padding = 0.0) {
  Vec2 delta = to - from;
  for (const Rect &r : cover) {
    if (rect_entry(from, delta, r, padding) < 1.0) return true;
  }
  return false;
}

inline double first_cover_t(const std::vector<Rect> &cover, Vec2 from, Vec2 delta, double padding = 0.0) {
  double best = 2.0;
  for (const Rect &r : cover) {
    best = std::min(best, rect_entry(from, delta, r, padding));
  }
  return best;
}

inline bool inside_cover(const std::vector<Rect> &cover, Vec2 p, double padding) {
  for (const Rect &r : cover) {
    if (std::abs(p.x - r.center.x) < r.half.x + padding &&
        std::abs(p.y - r.center.y) < r.half.y + padding) {
      return true;
    }
  }
  return false;
}

inline Vec2 zone_half_at(int tick, const J &rules) {
  const J &stage = rules.at("stage");
  Vec2 half_arena{stage.at("width").as_double() * 0.5, stage.at("height").as_double() * 0.5};
  if (!rules.contains("zone")) return half_arena;
  const J &z = rules.at("zone");
  int start = int(std::round(z.at("start_tick").as_double()));
  int end = int(std::round(z.at("end_tick").as_double()));
  Vec2 last{z.at("width").as_double() * 0.5, z.at("height").as_double() * 0.5};
  if (tick <= start) return half_arena;
  if (tick >= end) return last;
  double f = double(tick - start) / double(end - start);
  return quantize(half_arena + (last - half_arena) * f);
}

inline Vec2 sim_move_axis(Vec2 pos, Vec2 delta, double radius, Vec2 half_arena,
                          const std::vector<Rect> &cover,
                          const std::vector<std::pair<Vec2, double>> &other_mechs) {
  Vec2 target = pos + delta;
  target.x = std::clamp(target.x, -half_arena.x + radius, half_arena.x - radius);
  target.y = std::clamp(target.y, -half_arena.y + radius, half_arena.y - radius);
  Vec2 d = target - pos;
  double travel = std::max(std::abs(d.x), std::abs(d.y));
  if (travel == 0.0) return pos;
  double collision = 2.0;
  for (const Rect &r : cover) {
    collision = std::min(collision, rect_entry(pos, d, r, radius));
  }
  for (const auto &[opos, orad] : other_mechs) {
    collision = std::min(collision, circle_entry(pos, d, opos, radius + orad));
  }
  double fraction = collision <= 1.0 ? std::max(0.0, collision - 1.0 / (10000.0 * travel)) : 1.0;
  return quantize(pos + d * fraction);
}

inline Vec2 sim_move(Vec2 pos, Vec2 desired, double radius, Vec2 half_arena,
                     const std::vector<Rect> &cover,
                     const std::vector<std::pair<Vec2, double>> &other_mechs) {
  pos = sim_move_axis(pos, {desired.x, 0.0}, radius, half_arena, cover, other_mechs);
  pos = sim_move_axis(pos, {0.0, desired.y}, radius, half_arena, cover, other_mechs);
  return pos;
}

} // namespace mech_ai
