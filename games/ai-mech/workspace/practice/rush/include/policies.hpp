#pragma once
// Browser sparring bots, built on the public AI Mech starter. No tournament submissions.
#include "baseline_policy.hpp"
#include <algorithm>
#include <cmath>

namespace web_bot {
using J = mini_json::Json;

inline J parts(const std::string& style, J defaults) {
  if (style == "rush") {
    defaults["weapon"] = "shotgun";
    defaults["melee"] = "lance";
    defaults["module"] = "hook";
  } else if (style == "orbit") {
    defaults["weapon"] = "laser";
    defaults["melee"] = "baton";
    defaults["module"] = "missile";
  } else if (style == "anchor") {
    defaults["chassis"] = "heavy";
    defaults["melee"] = "baton";
    defaults["module"] = "hook";
  } else if (style != "baseline") throw std::runtime_error("Unknown bot");
  return defaults;
}

inline J decide(const std::string& style, const J& obs) {
  J order = mech_baseline::step(obs);
  if (style == "baseline" || !order.contains("aim")) return order;
  const auto& me = obs.at("players").at(obs.at("seat").get<int>());
  const auto& dir = order.at("aim");
  const double dx = dir.at(0).as_double(), dy = dir.at(1).as_double();
  const double range = std::hypot(dx, dy);
  const double x = me.at("x").as_double(), y = me.at("y").as_double();
  const auto& zone = obs.at("zone");
  const bool safe = std::abs(x) < zone.at("half_width").as_double() - 2
                 && std::abs(y) < zone.at("half_height").as_double() - 2;
  const bool clear = !mech_baseline::cover_between(obs, x, y, dx, dy);
  const bool mobile = safe && clear && range > 0;
  if (style == "rush") {
    bool lunge = clear && range < 4.5 && me.at("melee_cd").as_int() <= 1;
    order["activate"] = clear && range > 4 && range < 10;
    order["melee"] = lunge;
    order["fire"] = !lunge && range < 8;
    order["boost"] = range > 10 || !safe;
  } else if (style == "orbit") {
    if (mobile) {
      double side = me.at("seat").as_int() % 2 ? 1 : -1;
      double chase = std::clamp((range - 9) / 2.0, -1.0, 1.0);
      order["move"] = J::array{chase * dx - side * dy, chase * dy + side * dx};
    }
    order["activate"] = clear && range < 13;
    order["boost"] = !safe || (mobile && range < 4);
    order["fire"] = clear && range < 18;
  } else {
    order["activate"] = clear && range > 3 && range < 11;
    order["boost"] = !safe || range > 16;
    if (mobile && range > 3 && range < 7)
      order["move"] = J::array{-dy / range, dx / range};
  }
  return order;
}
}
