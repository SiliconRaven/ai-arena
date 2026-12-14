#include "include/json.hpp"
#include "include/step_worker.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using J = mini_json::Json;

struct V {
  double x = 0, y = 0;
  V operator+(V b) const { return {x + b.x, y + b.y}; }
  V operator-(V b) const { return {x - b.x, y - b.y}; }
  V operator*(double k) const { return {x * k, y * k}; }
  double dot(V b) const { return x * b.x + y * b.y; }
};
static double len(V a) { return std::sqrt(a.dot(a)); }
static V unit(V a) { double n = len(a); return n > 1e-9 ? a * (1.0 / n) : V{}; }
static double num(const J &j, const char *k) { return j.at(k).as_double(); }
static int integer(const J &j, const char *k) { return j.at(k).get<int>(); }
static V pos(const J &p) { return {num(p, "x"), num(p, "y")}; }
static V velocity(const J &p) { return {num(p, "vx"), num(p, "vy")}; }
static V aim(const J &p) { return {num(p, "dx"), num(p, "dy")}; }
static bool facing_shield(const J &p, V from) {
  if (integer(p, "shield") <= 0) return false;
  return unit(from - pos(p)).dot(aim(p)) >= 0.44;
}
static double rect_entry(V start, V delta, const J &c, double pad) {
  double enter = 0, leave = 1;
  double px[2] = {start.x - num(c, "x"), start.y - num(c, "y")};
  double d[2] = {delta.x, delta.y};
  double h[2] = {num(c, "width") / 2 + pad, num(c, "height") / 2 + pad};
  for (int a = 0; a < 2; ++a) {
    if (std::abs(d[a]) < 1e-10) {
      if (std::abs(px[a]) >= h[a]) return 2;
    } else {
      double u = (-h[a] - px[a]) / d[a], v = (h[a] - px[a]) / d[a];
      enter = std::max(enter, std::min(u, v));
      leave = std::min(leave, std::max(u, v));
      if (enter >= leave) return 2;
    }
  }
  return enter;
}
static bool blocked(const J &obs, V a, V b, double pad = 0.02) {
  for (const J &c : obs.at("rules").at("stage").at("cover").as_array())
    if (rect_entry(a, b - a, c, pad) < 1) return true;
  return false;
}
static bool inside_cover(const J &obs, V p, double pad) {
  for (const J &c : obs.at("rules").at("stage").at("cover").as_array())
    if (std::abs(p.x - num(c, "x")) < num(c, "width") / 2 + pad &&
        std::abs(p.y - num(c, "y")) < num(c, "height") / 2 + pad) return true;
  return false;
}
static V lead(V from, const J &target, double speed, int extra = 0) {
  V d = pos(target) - from, v = velocity(target);
  double a = v.dot(v) - speed * speed, b = 2 * d.dot(v), c = d.dot(d), t = 0;
  if (std::abs(a) < 1e-8) {
    if (std::abs(b) > 1e-8) t = -c / b;
  } else {
    double disc = b * b - 4 * a * c;
    if (disc >= 0) {
      double r1 = (-b - std::sqrt(disc)) / (2 * a), r2 = (-b + std::sqrt(disc)) / (2 * a);
      t = r1 > 0 ? r1 : r2;
      if (r1 > 0 && r2 > 0) t = std::min(r1, r2);
    }
  }
  if (t < 0 || !std::isfinite(t)) t = 0;
  t = std::min(t, 30.0);
  return d + v * (t + extra);
}
static const J &part(const J &obs, const J &p, const char *slot) {
  return obs.at("rules").at("parts").at(slot).at(p.at("loadout").at(slot).as_string());
}
static V route(const J &obs, V from, V goal, double radius) {
  const J *wall = nullptr;
  double first = 1;
  for (const J &c : obs.at("rules").at("stage").at("cover").as_array()) {
    double t = rect_entry(from, goal - from, c, radius + 0.12);
    if (t < first) { first = t; wall = &c; }
  }
  if (!wall) return goal;
  double cx = num(*wall, "x"), cy = num(*wall, "y");
  double hx = num(*wall, "width") / 2 + radius + 0.35;
  double hy = num(*wall, "height") / 2 + radius + 0.35;
  V best = goal;
  double score = 1e100;
  for (int sx : {-1, 1}) for (int sy : {-1, 1}) {
    V corner{cx + sx * hx, cy + sy * hy};
    if (std::abs(corner.x) > 17.2 || std::abs(corner.y) > 11.2 ||
        inside_cover(obs, corner, radius + 0.05) || blocked(obs, from, corner, radius + 0.05)) continue;
    double s = len(corner - from) + len(goal - corner);
    if (s < score) { score = s; best = corner; }
  }
  if (score < 1e99) return best;
  V d = unit(goal - from);
  return from + V{-d.y, d.x} * 3.0;
}
static V steer(const J &obs, int seat, V goal, double speed, double radius, V zone) {
  const auto &players = obs.at("players").as_array();
  V me = pos(players.at(seat));
  V waypoint = route(obs, me, goal, radius);
  std::vector<V> dirs{unit(waypoint - me), V{}};
  V direct = unit(waypoint - me), side{-direct.y, direct.x};
  dirs.push_back(unit(direct + side * 0.65));
  dirs.push_back(unit(direct - side * 0.65));
  dirs.push_back(side); dirs.push_back(side * -1);
  for (int i = 0; i < 16; ++i) {
    double a = i * 6.283185307179586 / 16;
    dirs.push_back({std::cos(a), std::sin(a)});
  }
  V best{};
  double best_score = 1e100;
  for (V d : dirs) {
    V next = me + d * (speed * 3.0);
    double score = len(goal - next);
    if (d.dot(d) == 0) score += 0.15;
    if (inside_cover(obs, next, radius + 0.025) || blocked(obs, me, next, radius + 0.025)) score += 1000;
    for (int i = 0; i < static_cast<int>(players.size()); ++i) {
      if (i == seat || players.at(i).at("out").as_bool()) continue;
      double other_radius = players.at(i).at("loadout").at("chassis").as_string() == "heavy" ? 0.84 : 0.62;
      double clearance = len(next - pos(players.at(i))) - radius - other_radius;
      clearance = len(next - pos(players.at(i))) - radius - other_radius;
      if (clearance < 0.08) score += 600 + (0.08 - clearance) * 100;
    }
    score += std::max(0.0, std::abs(next.x) - zone.x + 0.8) * 100;
    score += std::max(0.0, std::abs(next.y) - zone.y + 0.8) * 100;
    score += std::max(0.0, len(next - waypoint) - len(me - waypoint)) * 0.08;
    if (score < best_score) { best_score = score; best = d; }
  }
  return best;
}

static std::pair<J, J> step(const J &obs, J &memory) {
  int seat = integer(obs, "seat");
  const auto &players = obs.at("players").as_array();
  const J &me = players.at(seat);
  V mp = pos(me);
  int team = integer(me, "team");
  const J *ally = nullptr, *target = nullptr;
  int ally_seat = -1, target_seat = -1;
  for (int i = 0; i < static_cast<int>(players.size()); ++i) {
    const J &p = players.at(i);
    if (i != seat && !p.at("out").as_bool() && integer(p, "team") == team) { ally = &p; ally_seat = i; }
  }
  double target_score = 1e100;
  for (int i = 0; i < static_cast<int>(players.size()); ++i) {
    const J &p = players.at(i);
    if (integer(p, "team") == team || p.at("out").as_bool()) continue;
    double d = len(pos(p) - mp), ad = ally ? len(pos(p) - pos(*ally)) : d;
    double hp = num(p, "hp") + (p.contains("barrier") ? num(p, "barrier") : 0);
    double score = hp * 3.0 + 0.8 * (d + ad);
    if (integer(p, "stagger") > 0) score -= 35;
    if (num(p, "strain") + 12 >= num(p, "stability") && integer(p, "stagger_immune") == 0) score -= 12;
    if (!p.at("pulled_by").is_null() && integer(p, "pulled_by") == ally_seat) score -= 80;
    if (ally && (integer(*ally, "melee_windup") > 0 || integer(*ally, "windup") > 0) &&
        aim(*ally).dot(unit(pos(p) - pos(*ally))) > 0.93) score -= 45;
    if (score < target_score) { target_score = score; target = &p; target_seat = i; }
  }
  if (!target) return {J::object{}, memory};
  memory["target"] = target_seat;
  V tp = pos(*target), delta = tp - mp;
  double dist = len(delta), toward = 0;
  V dir = unit(delta);
  std::string weapon = me.at("loadout").at("weapon").as_string();
  std::string melee_kind = me.at("loadout").at("melee").as_string();
  std::string module = me.at("loadout").at("module").as_string();
  const J &ws = part(obs, me, "weapon"), &ms = part(obs, me, "melee");
  double radius = me.at("loadout").at("chassis").as_string() == "heavy" ? 0.84 : 0.62;
  double speed = num(part(obs, me, "chassis"), "speed");
  int mass = 0;
  for (const char *slot : {"chassis", "weapon", "melee", "module", "booster", "generator"})
    mass += integer(part(obs, me, slot), "mass");
  speed *= 1 - 0.18 * mass / num(part(obs, me, "chassis"), "load_limit");
  if (integer(me, "slow") > 0) speed *= 0.55;
  bool melee_ready = integer(me, "melee_cd") <= 1 && integer(me, "melee_windup") == 0 &&
                     num(me, "energy") >= num(ms, "energy");
  bool clear = !blocked(obs, mp, tp, 0.03);
  bool do_melee = false;
  double melee_reach = num(ms, "range") + num(ms, "windup") * speed * 0.9;
  if (melee_kind == "lance") melee_reach = 6.15;
  if (melee_ready && clear && dist <= melee_reach && dist > 0.1) {
    if (melee_kind != "lance" || (dist > 2.0 && integer(me, "dash") == 0)) do_melee = true;
    if (melee_kind != "lance" && dist <= num(ms, "range") + 0.3) do_melee = true;
  }
  V aim_vec = weapon == "laser" ? delta + velocity(*target) * (integer(ws, "windup") + 1.0) :
              lead(mp, *target, num(ws, "speed"), integer(ws, "windup"));
  if (weapon == "shotgun") aim_vec = delta + velocity(*target) * 2.0;
  if (do_melee || integer(me, "melee_windup") > 0) {
    double ahead = melee_kind == "lance" ? std::max(0.0, dist - 3.8) / 0.7 : num(ms, "windup") * 0.65;
    aim_vec = delta + velocity(*target) * ahead;
  }
  double max_range = 26;
  if (weapon == "laser") max_range = 23.5;
  if (weapon == "cannon") max_range = 32;
  if (weapon == "shotgun") max_range = 5.9;
  double ideal = weapon == "shotgun" ? 3.2 : (weapon == "cannon" ? 8.5 : (weapon == "laser" ? 15.0 : 7.0));
  if (melee_ready && (melee_kind == "pulseblade" || melee_kind == "lance") && num(me, "hp") > num(me, "max_hp") * 0.3)
    ideal = melee_kind == "lance" ? 4.8 : 2.15;
  if (integer(me, "melee_windup") > 0) ideal = 0.5;
  bool low_hp = num(me, "hp") < num(me, "max_hp") * 0.28;
  if (low_hp && (weapon == "cannon" || weapon == "laser" || !melee_ready)) ideal = std::max(ideal, 12.0);
  V goal = tp + unit(mp - tp) * ideal;
  if (dist > ideal + 1.5) goal = tp + unit(mp - tp) * ideal;
  if (dist <= ideal + 1.5 && dist >= ideal - 1.0 && integer(me, "melee_windup") == 0) {
    int orbit = memory.value("orbit", seat % 2 == 0 ? 1 : -1);
    V tangent{-dir.y * orbit, dir.x * orbit};
    goal = mp + tangent * 3.0 + dir * std::clamp(dist - ideal, -1.0, 1.0);
  }
  if (weapon == "cannon" && ally && len(pos(*ally) - tp) + 1.0 < dist && len(pos(*ally) - mp) < 12)
    goal = pos(*ally) + unit(tp - pos(*ally)) * 2.0;
  if (ally && len(pos(*ally) - mp) > 9 && dist > 3 && integer(me, "melee_windup") == 0)
    goal = pos(*ally);
  else if (ally && len(pos(*ally) - mp) > 8 && dist > 5) goal = (goal + pos(*ally)) * 0.5;
  if (obs.contains("pickups")) {
    double best_pick = 1e100;
    V pick;
    for (const J &p : obs.at("pickups").as_array()) {
      if (!p.at("ready").as_bool()) continue;
      bool useful = p.at("kind").as_string() == "repair" ? num(me, "hp") < num(me, "max_hp") - 35 :
                    (me.contains("barrier") && num(me, "barrier") < 35);
      double d = len(pos(p) - mp);
      if (useful && d < 10 && d < best_pick && (dist > 5 || d < 4)) { best_pick = d; pick = pos(p); }
    }
    if (best_pick < 1e99) goal = pick;
  }
  if (obs.contains("fields")) {
    for (const J &f : obs.at("fields").as_array()) {
      if (integer(f, "team") == team) continue;
      V fp = pos(f), away = mp - fp;
      double r = num(f, "radius");
      if (len(away) < r + 0.8) goal = fp + unit(len(away) > 0.01 ? away : mp - tp) * (r + 2.0);
    }
  }
  V zone{18, 12};
  if (obs.contains("zone")) zone = {num(obs.at("zone"), "half_width"), num(obs.at("zone"), "half_height")};
  V safe{std::clamp(mp.x, -std::max(0.2, zone.x - 1.0), std::max(0.2, zone.x - 1.0)),
         std::clamp(mp.y, -std::max(0.2, zone.y - 1.0), std::max(0.2, zone.y - 1.0))};
  bool zone_urgent = std::abs(mp.x) > zone.x - 0.6 || std::abs(mp.y) > zone.y - 0.6;
  if (zone_urgent) goal = safe;
  goal.x = std::clamp(goal.x, -std::max(0.2, zone.x - 0.8), std::max(0.2, zone.x - 0.8));
  goal.y = std::clamp(goal.y, -std::max(0.2, zone.y - 0.8), std::max(0.2, zone.y - 0.8));
  V movement = steer(obs, seat, goal, std::max(0.03, speed), radius, zone);

  bool activate = false, boost = false;
  V field_target = tp;
  const J *danger = nullptr;
  for (const J &p : players) {
    if (integer(p, "team") == team || p.at("out").as_bool()) continue;
    bool at_me = aim(p).dot(unit(mp - pos(p))) > 0.45;
    bool at_ally = ally && len(mp - pos(p)) < 20 && aim(p).dot(unit(pos(*ally) - pos(p))) > 0.45;
    if (integer(p, "windup") > 0 && (at_me || at_ally)) { danger = &p; break; }
  }
  double shot_time = 99;
  V shot_from, shot_velocity;
  for (const J &s : obs.at("shots").as_array()) {
    if (integer(s, "owner") < 0 || integer(players.at(integer(s, "owner")), "team") == team ||
        s.at("kind").as_string() == "slowfield") continue;
    V sv{num(s, "vx"), num(s, "vy")};
    double vv = sv.dot(sv);
    if (vv < 1e-8) continue;
    V sp = pos(s);
    double t = (mp - sp).dot(sv) / vv;
    if (t < 0 || t > 12 || len(sp + sv * t - mp) > radius + 0.55 || t >= shot_time) continue;
    shot_time = t; shot_from = sp; shot_velocity = sv;
  }
  bool shield_ready = module == "shield" && integer(me, "module_cd") <= 1;
  if (shield_ready && num(me, "energy") >= 19) {
    if (danger || shot_time < 10 || (dist < 5.5 && (integer(*target, "melee_windup") > 0 || low_hp))) {
      activate = true;
      if (danger) aim_vec = pos(*danger) - mp;
      else if (shot_time < 10) aim_vec = shot_from - mp;
    }
  } else if (module == "hook" && integer(me, "module_cd") <= 1 && num(me, "energy") >= 15 &&
             dist < 13.5 && dist > 2.3 && clear && !facing_shield(*target, mp) && integer(*target, "stagger") == 0) {
    activate = true;
    aim_vec = lead(mp, *target, 0.75, 0);
  } else if (module == "missile" && integer(me, "module_cd") <= 1 && num(me, "energy") >= 13 && dist < 23 && clear) {
    activate = true;
    aim_vec = delta + velocity(*target) * std::min(12.0, dist / 0.6);
  } else if (module == "slowfield" && integer(me, "module_cd") <= 1 && num(me, "energy") >= 18 &&
             dist < 13.5 && integer(*target, "slow") == 0) {
    activate = true;
    field_target = tp + velocity(*target) * 10.0;
    field_target.x = std::clamp(field_target.x, -17.5, 17.5);
    field_target.y = std::clamp(field_target.y, -11.5, 11.5);
  }
  double fire_cost = num(ws, "energy"), energy = num(me, "energy");
  bool do_fire = !do_melee && integer(me, "weapon_cd") <= 1 && integer(me, "windup") == 0 &&
                 energy >= fire_cost + (activate ? 19.0 : 0.0) && dist <= max_range && clear &&
                 !facing_shield(*target, mp);
  if (do_fire && shield_ready && !activate && energy < fire_cost + 19 && integer(*target, "stagger") == 0) do_fire = false;
  if (weapon == "cannon" && integer(*target, "windup") > 0 && energy < 30) do_fire = false;
  if (integer(me, "boost_cd") <= 1 && integer(me, "dash") == 0 && integer(me, "stagger") == 0) {
    double cost = num(part(obs, me, "booster"), "energy");
    double reserved = (do_fire ? fire_cost : 0) + (do_melee ? num(ms, "energy") : 0) + (activate ? 19.0 : 0.0);
    bool enough = energy >= cost + reserved;
    if (enough && (zone_urgent || integer(me, "slow") > 0 || (dist > 8 && ideal < 6) || (low_hp && dist < 6))) boost = true;
    if (!zone_urgent && (danger || shot_time < 6) && !activate && enough && dist < 28) {
      V away = danger ? unit(mp - pos(*danger)) : unit(shot_velocity);
      V side{-away.y * (seat % 2 == 0 ? 1.0 : -1.0), away.x * (seat % 2 == 0 ? 1.0 : -1.0)};
      if (inside_cover(obs, mp + side * 2.5, radius + 0.1)) side = side * -1;
      movement = unit(side + away * 0.12);
      boost = true;
    }
    if (melee_kind == "lance" && do_melee) boost = false;
  }
  J order{{"move", J::array{movement.x, movement.y}}, {"aim", J::array{aim_vec.x, aim_vec.y}},
          {"fire", do_fire}, {"melee", do_melee}, {"activate", activate}, {"boost", boost}};
  if (module == "slowfield" && activate) order["target"] = J::array{field_target.x, field_target.y};
  (void)toward;
  return {order, memory};
}
int main() { return me_step_worker::run(step); }
