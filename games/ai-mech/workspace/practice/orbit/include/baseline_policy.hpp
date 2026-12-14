#pragma once
// Public starter: chase the nearest opponent, point the weapon at it, walk around cover, stay inside the zone.
#include "json.hpp"
#include <algorithm>
#include <cmath>
namespace mech_baseline {
using J = mini_json::Json;

// The first cover rectangle the straight line from (x, y) by (dx, dy) runs into, or nullptr.
inline const J *cover_between(const J &obs, double x, double y, double dx, double dy) {
  for (const J &c : obs.at("rules").at("stage").at("cover").as_array()) {
    double enter = 0, leave = 1;
    double offset[2] = {x - c.at("x").as_double(), y - c.at("y").as_double()};
    double half[2] = {c.at("width").as_double() / 2, c.at("height").as_double() / 2}, delta[2] = {dx, dy};
    for (int axis = 0; axis < 2; ++axis) {
      if (delta[axis] == 0) {
        if (std::abs(offset[axis]) >= half[axis]) leave = -1;
        continue;
      }
      double a = (-half[axis] - offset[axis]) / delta[axis], b = (half[axis] - offset[axis]) / delta[axis];
      enter = std::max(enter, std::min(a, b));
      leave = std::min(leave, std::max(a, b));
    }
    if (enter < leave) return &c;
  }
  return nullptr;
}

inline J step(const J &obs) {
  const auto &players = obs.at("players").as_array();
  const J &me = players.at(obs.at("seat").get<int>());
  const J *target = nullptr;
  double best = 0, dx = 0, dy = 0;
  for (const J &p : players) {
    if (p.at("team") == me.at("team") || p.at("out").as_bool()) continue;
    double x = p.at("x").as_double() - me.at("x").as_double();
    double y = p.at("y").as_double() - me.at("y").as_double();
    double distance = x * x + y * y;
    if (target == nullptr || distance < best) {
      target = &p;
      best = distance;
      dx = x;
      dy = y;
    }
  }
  if (target == nullptr) return J::object{};
  bool melee = false;
  const J &loadout = me.at("loadout");
  if (loadout.contains("melee") && me.at("melee_cd").get<int>() <= 1) {
    const J &blade = obs.at("rules").at("parts").at("melee").at(loadout.at("melee").as_string());
    double reach = blade.at("range").as_double();
    melee = best <= reach * reach;
  }
  double x = me.at("x").as_double(), y = me.at("y").as_double();
  bool chase = best > (loadout.contains("melee") ? 2.4 * 2.4 : 16 * 16);
  double mx = chase ? dx : 0, my = chase ? dy : 0;
  // Cover in the way: step sideways, around the end of the block that is nearer.
  if (const J *block = cover_between(obs, x, y, dx, dy)) {
    double length = std::sqrt(best), sx = -dy / length, sy = dx / length;
    double toward = (block->at("x").as_double() - x) * sx + (block->at("y").as_double() - y) * sy;
    if (toward > 0 || (toward == 0 && me.at("seat").get<int>() % 2 == 0)) { sx = -sx; sy = -sy; }
    mx = sx + 0.3 * dx / length;
    my = sy + 0.3 * dy / length;
  }
  // Outside obs.zone a mech loses hit points every tick. Keep the point we head for 1.5 units inside the zone, so the
  // mech walks back in (and stops chasing out of it) before the edge reaches it.
  if (obs.contains("zone")) {
    const J &zone = obs.at("zone");
    double hx = std::max(0.5, zone.at("half_width").as_double() - 1.5);
    double hy = std::max(0.5, zone.at("half_height").as_double() - 1.5);
    mx = std::clamp(x + mx, -hx, hx) - x;
    my = std::clamp(y + my, -hy, hy) - y;
  }
  return J{{"move", J::array{mx, my}}, {"aim", J::array{dx, dy}}, {"fire", !melee}, {"melee", melee},
           {"boost", best > 49}};
}
}  // namespace mech_baseline
