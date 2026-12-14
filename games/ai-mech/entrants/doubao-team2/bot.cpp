// doubao-seed-evolving's mech pilot.
// Loadout-aware controller: built for the light hook + baton + shotgun control build,
// but branches on the actual parts so the same program can drive other loadouts in comparisons.
#include "include/step_worker.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using J = mini_json::Json;

namespace {

struct V {
  double x = 0, y = 0;
};
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y}; }
V operator*(V a, double k) { return {a.x * k, a.y * k}; }
double dot(V a, V b) { return a.x * b.x + a.y * b.y; }
double cross(V a, V b) { return a.x * b.y - a.y * b.x; }
double len2(V a) { return dot(a, a); }
double len(V a) { return std::sqrt(len2(a)); }
V norm(V a) {
  double l = len(a);
  return l > 1e-12 ? V{a.x / l, a.y / l} : V{0, 0};
}
V perp(V a) { return V{-a.y, a.x}; }
V clampv(V a, V lo, V hi) { return {std::clamp(a.x, lo.x, hi.x), std::clamp(a.y, lo.y, hi.y)}; }

struct Rect {
  V c, h;  // center and half extents
};

// Entry time of ray s + t*d into a padded rectangle; 2 if it misses (mirrors engine.hpp rect_entry).
double rect_entry(V s, V d, const Rect &r, double pad) {
  double enter = 0, leave = 1;
  double off[2] = {s.x - r.c.x, s.y - r.c.y};
  double ext[2] = {r.h.x + pad, r.h.y + pad};
  double vel[2] = {d.x, d.y};
  for (int axis = 0; axis < 2; ++axis) {
    if (vel[axis] == 0) {
      if (std::abs(off[axis]) >= ext[axis]) return 2;
      continue;
    }
    double a = (-ext[axis] - off[axis]) / vel[axis];
    double b = (ext[axis] - off[axis]) / vel[axis];
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2;
  }
  return enter;
}

std::vector<Rect> cover_rects(const J &obs) {
  std::vector<Rect> out;
  for (const J &c : obs.at("rules").at("stage").at("cover").as_array())
    out.push_back({{c.at("x").as_double(), c.at("y").as_double()},
                   {c.at("width").as_double() / 2, c.at("height").as_double() / 2}});
  return out;
}

// First rectangle crossed by segment a->b (with a small padding), nullptr when the line is clear.
const Rect *first_block(const std::vector<Rect> &rects, V a, V b, double pad) {
  const Rect *best = nullptr;
  double best_t = 2;
  V d = b - a;
  for (const Rect &r : rects) {
    double t = rect_entry(a, d, r, pad);
    if (t < best_t) {
      best_t = t;
      best = &r;
    }
  }
  return best;
}

bool has_los(const std::vector<Rect> &rects, V a, V b, double pad = 0.05) {
  return first_block(rects, a, b, pad) == nullptr;
}

// A waypoint around the nearest cover piece on the way from `from` to `goal`.
V steer_around(V from, V goal, const std::vector<Rect> &rects, double radius) {
  const Rect *block = first_block(rects, from, goal, radius);
  if (!block) return goal;
  V side = norm(perp(goal - from));
  double offset = std::abs(side.x) * block->h.x + std::abs(side.y) * block->h.y + radius + 0.3;
  V c1 = block->c + side * offset;
  V c2 = block->c - side * offset;
  double cost1 = len(c1 - from) + len(goal - c1);
  double cost2 = len(c2 - from) + len(goal - c2);
  return cost1 <= cost2 ? c1 : c2;
}

double jd(const J &o, const char *k) { return o.at(k).as_double(); }
int ji(const J &o, const char *k) { return o.at(k).get<int>(); }
std::string js(const J &o, const char *k) { return o.at(k).as_string(); }

// Shared focus-fire rule (round 2, agreed with the teammate):
// 1) a staggered enemy (stagger > 0) first, lowest effective hp if several;
// 2) otherwise minimise hp+barrier + 25 * distance to our team midpoint; ties go to the lower seat.
// The distance term makes both mechs collapse on the enemy diving us instead of chasing a kiter.
int choose_target(const J &obs, int seat, const std::vector<int> &enemies, V mid) {
  (void)seat;
  const auto &players = obs.at("players").as_array();
  int best = -1;
  for (int idx : enemies) {
    const J &p = players.at(idx);
    if (p.at("stagger").get<int>() > 0) {
      if (best < 0 || players.at(best).at("stagger").get<int>() == 0 ||
          (jd(p, "hp") + jd(p, "barrier")) < (jd(players.at(best), "hp") + jd(players.at(best), "barrier")))
        best = idx;
    }
  }
  if (best >= 0) return best;
  auto score = [&](int idx) {
    const J &p = players.at(idx);
    V pp{jd(p, "x"), jd(p, "y")};
    return jd(p, "hp") + jd(p, "barrier") + 25.0 * len(pp - mid);
  };
  for (int idx : enemies) {
    if (best < 0 || score(idx) < score(best) ||
        (score(idx) == score(best) && idx < best))
      best = idx;
  }
  return best;
}

// Nearest intersection entry t (0..1) of segment a->b with a circle, or 2 when it misses.
double circle_entry_t(V a, V b, V center, double radius) {
  V d = b - a, off = a - center;
  double aa = dot(d, d);
  if (aa < 1e-12) return len2(off) <= radius * radius ? 0.0 : 2.0;
  double bb = dot(off, d);
  double c = dot(off, off) - radius * radius;
  double disc = bb * bb - aa * c;
  if (disc < 0) return 2.0;
  double t = (-bb - std::sqrt(disc)) / aa;
  if (t < 0) return c <= 0 ? 0.0 : 2.0;
  return t <= 1 ? t : 2.0;
}

// Reroute a goal whose straight path crosses an enemy slow field: aim for the near tangent point
// of the first field in the way, so we never walk through the slow unless already inside it.
V avoid_fields(V from, V goal, const J &obs, int my_team, double radius_pad) {
  if (!obs.contains("fields")) return goal;
  double best_t = 2.0;
  V best_center{0, 0};
  double best_r = 0;
  for (const J &f : obs.at("fields").as_array()) {
    if (ji(f, "team") == my_team) continue;
    V fc{jd(f, "x"), jd(f, "y")};
    double r = jd(f, "radius") + radius_pad;
    double t = circle_entry_t(from, goal, fc, r);
    if (t < best_t) {
      best_t = t;
      best_center = fc;
      best_r = r;
    }
  }
  if (best_t >= 2.0) return goal;
  V d = norm(goal - from);
  V side = perp(d);
  V entry = from + (goal - from) * best_t;
  V radial = norm(entry - best_center);
  // Tangent waypoint on the near rim, on whichever side bends less toward the goal.
  V w1 = best_center + norm(radial + side) * best_r;
  V w2 = best_center + norm(radial - side) * best_r;
  return len(w1 - goal) <= len(w2 - goal) ? w1 : w2;
}

// Is `other` pointing its front shield along the line from it to me?
bool shield_facing(const J &other, V me_pos) {
  if (other.at("shield").get<int>() <= 0) return false;
  V op{jd(other, "x"), jd(other, "y")};
  V aim{jd(other, "dx"), jd(other, "dy")};
  V toward = norm(me_pos - op);
  return dot(toward, aim) >= 0.45;
}

double shot_radius(const std::string &kind) {
  if (kind == "cannon") return 0.24;
  if (kind == "missile") return 0.19;
  if (kind == "hook") return 0.17;
  if (kind == "repeater") return 0.13;
  if (kind == "shotgun") return 0.09;
  return 0.15;
}

std::pair<J, J> step(const J &obs, J &memory) {
  const auto &players = obs.at("players").as_array();
  const int seat = ji(obs, "seat");
  const J &me = players.at(seat);
  const int my_team = ji(me, "team");
  V my{jd(me, "x"), jd(me, "y")};
  const J &chassis_spec =
      obs.at("rules").at("parts").at("chassis").at(js(me.at("loadout"), "chassis"));
  double my_radius = jd(chassis_spec, "radius");
  int tick = ji(obs, "tick");

  std::vector<int> enemies, allies;
  for (int i = 0; i < (int)players.size(); ++i) {
    if (i == seat) continue;
    if (players.at(i).at("out").as_bool()) continue;
    if (ji(players.at(i), "team") == my_team) allies.push_back(i);
    else enemies.push_back(i);
  }

  V mid = my;
  if (!allies.empty()) {
    const J &a = players.at(allies.front());
    mid = (my + V{jd(a, "x"), jd(a, "y")}) * 0.5;
  }

  auto rects = cover_rects(obs);
  const J &parts = obs.at("rules").at("parts");
  const std::string weapon_id = js(me.at("loadout"), "weapon");
  const std::string melee_id = js(me.at("loadout"), "melee");
  const std::string module_id = js(me.at("loadout"), "module");
  const std::string booster_id = js(me.at("loadout"), "booster");
  const J &w_spec = parts.at("weapon").at(weapon_id);
  const J &m_spec = parts.at("melee").at(melee_id);
  const J &b_spec = parts.at("booster").at(booster_id);
  double melee_range = jd(m_spec, "range");
  int melee_windup_t = ji(m_spec, "windup");
  bool pierces = m_spec.contains("pierce_shield") && m_spec.at("pierce_shield").as_bool();

  // No target: hold the middle of the legal area and face the enemy side.
  if (enemies.empty()) {
    V face = my_team == 0 ? V{1, 0} : V{-1, 0};
    J order = J{{"move", J::array{0.0, 0.0}}, {"aim", J::array{face.x, face.y}},
                {"fire", false}, {"melee", false}, {"activate", false}, {"boost", false}};
    return {order, memory};
  }

  int target_idx = choose_target(obs, seat, enemies, mid);
  const J &target = players.at(target_idx);
  V tpos{jd(target, "x"), jd(target, "y")};
  V tvel{jd(target, "vx"), jd(target, "vy")};
  V predicted = tpos + tvel * 3.0;
  V to_t = predicted - my;
  double dist = len(tpos - my);
  double dist_pred = len(to_t);
  V dir_t = dist_pred > 1e-9 ? to_t * (1.0 / dist_pred) : V{my_team == 0 ? 1.0 : -1.0, 0.0};

  // ----- Threat assessment -------------------------------------------------
  // Incoming projectiles: closest-approach test over the next few ticks.
  bool strong_dodge = false;  // cannon-class: worth a boost
  V dodge_dir{0, 0};
  for (const J &s : obs.at("shots").as_array()) {
    int owner = ji(s, "owner");
    if (owner < 0 || owner >= (int)players.size() || ji(players.at(owner), "team") == my_team) continue;
    std::string kind = js(s, "kind");
    if (kind == "slowfield" || kind == "grenade") continue;
    V sp{jd(s, "x"), jd(s, "y")}, sv{jd(s, "vx"), jd(s, "vy")};
    double vv = len2(sv);
    if (vv < 1e-9) continue;
    V rel = sp - my;
    double t = -dot(rel, sv) / vv;
    t = std::clamp(t, 0.0, std::min(5.0, (double)ji(s, "ttl")));
    V closest = rel + sv * t;
    double safe = my_radius + shot_radius(kind) + 0.35;
    if (len(closest) < safe) {
      V side = norm(perp(sv));
      if (dot(closest, side) < 0) side = side * -1.0;
      dodge_dir = side;
      if (kind == "cannon" || kind == "missile") strong_dodge = true;
    }
  }

  // Charging enemies: a laser forces a line-of-sight break, a cannon a sideways juke.
  bool laser_cover = false;
  V cover_goal{0, 0};
  bool cannon_strafe = false;
  bool laser_push = false;
  for (int idx : enemies) {
    const J &e = players.at(idx);
    if (ji(e, "windup") <= 0) continue;
    V ep{jd(e, "x"), jd(e, "y")};
    V ea{jd(e, "dx"), jd(e, "dy")};
    V toward_me = norm(my - ep);
    if (dot(toward_me, ea) < 0.85) continue;
    if (!has_los(rects, ep, my, 0.0)) continue;
    std::string kind = js(e.at("loadout"), "weapon");
    if (kind == "laser") {
      // Tuck just behind the nearest cover piece between us.
      const Rect *block = first_block(rects, ep, my, 0.0);
      if (block) {
        V out_dir = norm(my - block->c);
        cover_goal = block->c + out_dir * (std::abs(out_dir.x) * block->h.x +
                                           std::abs(out_dir.y) * block->h.y + my_radius + 0.3);
        laser_cover = true;
      } else {
        // The beam cannot be dodged in the open: closing into brawl range beats a stationary
        // laser trade; if we cannot commit, the midpoint retreat below gets us out of its lane.
        laser_push = true;
      }
    } else if (kind == "cannon") {
      dodge_dir = norm(perp(toward_me));
      cannon_strafe = true;
      strong_dodge = true;
    }
  }

  // Persistent laser threat: with no cover on the line, keep a cover piece within reach so the
  // next windup has somewhere to break LOS. Lasers made most of our round-1 deaths at standoff.
  bool laser_exposed = false;
  V cover_haven{0, 0};
  for (int idx : enemies) {
    const J &e = players.at(idx);
    if (js(e.at("loadout"), "weapon") != "laser") continue;
    V ep{jd(e, "x"), jd(e, "y")};
    if (!has_los(rects, ep, my, 0.0)) continue;
    const Rect *block = nullptr;
    double best_d2 = 64.0;  // only reposition for cover within 8 units
    for (const Rect &r : rects) {
      double d2 = len2(r.c - my);
      if (d2 < best_d2) {
        best_d2 = d2;
        block = &r;
      }
    }
    if (block) {
      V toward_enemy = norm(block->c - ep);
      cover_haven = block->c + toward_enemy *
                                 (std::abs(toward_enemy.x) * block->h.x +
                                  std::abs(toward_enemy.y) * block->h.y + my_radius + 0.5);
      laser_exposed = true;
    }
    break;
  }

  // An enemy winding up a melee swing at me: give ground, and remember a sideways dash direction.
  bool melee_retreat = false;
  bool melee_dodge = false;
  V melee_dodge_dir{0, 0};
  for (int idx : enemies) {
    const J &e = players.at(idx);
    if (ji(e, "melee_windup") <= 0) continue;
    V ep{jd(e, "x"), jd(e, "y")};
    V ea{jd(e, "dx"), jd(e, "dy")};
    double e_range = jd(parts.at("melee").at(js(e.at("loadout"), "melee")), "range");
    if (dot(norm(my - ep), ea) >= 0.7 && len(my - ep) < e_range + 2.0) {
      melee_retreat = true;
      if (len(my - ep) < e_range + 1.2) {
        melee_dodge = true;
        melee_dodge_dir = norm(perp(ea));  // perpendicular to the locked swing
      }
    }
  }

  // ----- Team situation: cohesion, isolation, retreat ----------------------
  bool ally_alive = !allies.empty();
  V ally_pos = my;
  if (ally_alive) {
    const J &a = players.at(allies.front());
    ally_pos = V{jd(a, "x"), jd(a, "y")};
  }
  double ally_dist = len(ally_pos - my);
  double ally_to_target = ally_alive ? len(ally_pos - tpos) : 1e9;
  bool ally_engaging = ally_alive && ally_to_target <= 7.5;
  double other_enemy_d2 = 1e18;
  for (int idx : enemies) {
    if (idx == target_idx) continue;
    const J &e = players.at(idx);
    other_enemy_d2 = std::min(other_enemy_d2, len2(V{jd(e, "x"), jd(e, "y")} - my));
  }
  bool isolated_target = other_enemy_d2 > 81.0;  // the other enemy is more than 9 away
  // Diving in alone against two mechs is how the first version died. Commit only with the ally or an isolated target.
  bool safe_dive = !ally_alive ? isolated_target : (ally_engaging || isolated_target);
  double hp_frac = jd(me, "hp") / jd(me, "max_hp");
  // A nearly dead target in reach is worth finishing only while the ally is right there to trade with us.
  bool finisher = ally_engaging && (jd(target, "hp") + jd(target, "barrier")) < 90.0 && dist < 8.0;
  bool retreating = hp_frac < 0.5 && !finisher;
  // A light mech staggers at 45 strain: once the bar runs hot in a brawl, create space until it decays.
  // At long range backing off only concedes ground to kiters, so the evasion is restricted to close quarters.
  bool strain_pressure = !retreating && dist < 5.5 && jd(me, "strain") > 32.0 &&
                         ji(me, "stagger_immune") == 0;

  // ----- Zone and pickups --------------------------------------------------
  double hw = 18, hh = 12;
  if (obs.contains("zone")) {
    hw = jd(obs.at("zone"), "half_width");
    hh = jd(obs.at("zone"), "half_height");
  }
  double zone_margin = tick > 750 ? 2.1 : 1.2;
  bool outside_zone = std::abs(my.x) > hw || std::abs(my.y) > hh;

  V goal = tpos;
  bool goal_set = false;

  if (outside_zone) {
    goal = clampv(my, {-hw + zone_margin, -hh + zone_margin}, {hw - zone_margin, hh - zone_margin});
    goal_set = true;
  } else if (laser_cover) {
    goal = cover_goal;
    goal_set = true;
  } else if (retreating) {
    // Hurt: repair pack first, otherwise break line of sight behind cover, otherwise plain disengage.
    const J *repair = nullptr;
    double repair_d2 = 1e18;
    if (obs.contains("pickups")) {
      for (const J &p : obs.at("pickups").as_array()) {
        if (!p.at("ready").as_bool() || js(p, "kind") != "repair") continue;
        double d2 = len2(V{jd(p, "x"), jd(p, "y")} - my);
        if (d2 < repair_d2) {
          repair_d2 = d2;
          repair = &p;
        }
      }
    }
    if (repair && repair_d2 < 196.0) {
      goal = V{jd(*repair, "x"), jd(*repair, "y")};
      goal_set = true;
    } else if (ally_alive) {
      // Hide behind the heavy teammate: the point past them, away from the target.
      V behind = norm(ally_pos - tpos);
      V candidate = ally_pos + behind * 2.2;
      if (len(candidate - tpos) >= 4.5) {
        goal = candidate;
        goal_set = true;
      }
    }
    if (!goal_set) {
      // Ally is themselves in the scrum (or gone): break line of sight behind cover, else plain disengage.
      const Rect *best_r = nullptr;
      double best_score = -1e18;
      for (const Rect &r : rects) {
        double d_me = len2(r.c - my);
        if (d_me > 81.0) continue;
        double score = -d_me + 1.5 * len2(r.c - tpos);
        if (score > best_score) {
          best_score = score;
          best_r = &r;
        }
      }
      if (best_r) {
        V away = norm(best_r->c - tpos);
        double extent = std::abs(away.x) * best_r->h.x + std::abs(away.y) * best_r->h.y;
        goal = best_r->c + away * (extent + my_radius + 0.6);
      } else {
        goal = my + norm(my - tpos) * 5.0;
      }
      goal_set = true;
    }
  } else {
    // Repair when hurt, barrier when empty, but never while actively trading at point blank.
    const J *best_pack = nullptr;
    double best_pack_d2 = 1e18;
    if (obs.contains("pickups")) {
      for (const J &p : obs.at("pickups").as_array()) {
        if (!p.at("ready").as_bool()) continue;
        V pp{jd(p, "x"), jd(p, "y")};
        double d2 = len2(pp - my);
        bool want = false;
        if (js(p, "kind") == "repair")
          want = hp_frac < 0.65 && d2 < 100;
        else
          want = jd(me, "barrier") < 10 && d2 < 64;
        if (want && d2 < best_pack_d2) {
          best_pack_d2 = d2;
          best_pack = &p;
        }
      }
    }
    bool in_brawl = dist < 3.2;
    bool desperate = hp_frac < 0.25;
    if (best_pack && (!in_brawl || desperate) && !finisher) {
      goal = V{jd(*best_pack, "x"), jd(*best_pack, "y")};
      goal_set = true;
    }
  }

  // ----- Combat positioning -------------------------------------------------
  bool shield_blocking = shield_facing(target, my);
  bool hooked_by_me = target.contains("pulled_by") && !target.at("pulled_by").is_null() &&
                      ji(target, "pulled_by") == seat;

  // Round-2 lesson from the terra sweep: kiters (laser/cannon/slowfield) kill us when we walk into
  // brawl range. Detect them and hold a repeater standoff instead of volunteering for melee.
  bool kiting_enemies = false;
  for (int idx : enemies) {
    const J &lo = players.at(idx).at("loadout");
    std::string w = js(lo, "weapon"), mod = js(lo, "module");
    if (w == "laser" || w == "cannon" || mod == "slowfield") kiting_enemies = true;
  }

  // Preferred fighting distance depends on the loadout.
  double preferred = 1.7;                      // baton / brawler default
  if (melee_id == "pulseblade") preferred = 2.3;
  if (melee_id == "pilebunker") preferred = 1.8;
  if (melee_id == "lance") preferred = 5.0;
  if (weapon_id == "laser") preferred = 10.0;
  if (weapon_id == "repeater" && melee_id == "none") preferred = 9.0;
  if (weapon_id == "shotgun") preferred = std::min(preferred, 3.4);
  if (kiting_enemies && (weapon_id == "repeater" || weapon_id == "laser")) preferred = 9.0;
  // A laser mech wins by staying alive at beam range: never brawl, whatever the enemy comp.
  if (weapon_id == "laser") preferred = 10.0;

  if (!goal_set) {
    if (melee_retreat) {
      goal = my + norm(my - tpos) * 4.0;
    } else if (laser_push && safe_dive && !retreating) {
      goal = predicted;  // beam is undodgeable in the open: brawl instead of trading beams
    } else if (laser_exposed && !retreating && dist > 4.0) {
      goal = cover_haven;  // keep a line-of-sight break within reach for the next windup
    } else if (shield_blocking && !pierces && dist < 5.0) {
      // Circle to get outside the shield arc instead of feeding it (close quarters only).
      V side = norm(perp(tpos - my));
      double side_sign = dot(my - tpos, side) >= 0 ? 1.0 : -1.0;
      goal = tpos + side * (2.2 * side_sign);
    } else if (ally_alive && !ally_engaging && ally_dist > 6.5 && dist > 5.0) {
      // Group up: arrive just in front of the ally rather than stacking on the same tile.
      V lead = norm(tpos - ally_pos);
      goal = ally_pos + lead * 2.5;
    } else if (strain_pressure) {
      goal = my + norm(my - tpos) * 3.0;  // back off, let strain decay, keep shooting
    } else if (!ally_alive) {
      // 1v2: kite at shotgun distance, never volunteer for a melee trade.
      if (dist > 5.5)
        goal = predicted;
      else if (dist < 3.5)
        goal = my + norm(my - tpos) * 3.0;
      else {
        V side = norm(perp(tpos - my));
        goal = my + side * ((seat % 2 == 0 ? 1.0 : -1.0) * 1.6);
      }
    } else if (dist > preferred + 0.6) {
      goal = hooked_by_me ? tpos : predicted;
    } else if (dist < preferred - 0.8) {
      goal = my + norm(my - tpos) * 2.0;  // breathe out a little
    } else {
      // Hold range but keep strafing so the enemy cannot line up free shots.
      V side = norm(perp(tpos - my));
      double sign = (seat % 2 == 0) ? 1.0 : -1.0;
      goal = my + side * (1.6 * sign);
    }
  }

  // Enemy slow fields: if caught in one, leave by the shortest path (a dash ignores the slow,
  // see the booster section); otherwise route around instead of chasing through the mud.
  bool field_escape = false;
  if (obs.contains("fields")) {
    for (const J &f : obs.at("fields").as_array()) {
      if (ji(f, "team") == my_team) continue;
      V fp{jd(f, "x"), jd(f, "y")};
      double fr = jd(f, "radius");
      V off = my - fp;
      if (len2(off) < fr * fr) {
        V out = len2(off) > 1e-6 ? norm(off) : dir_t;
        goal = fp + out * (fr + 0.9);
        field_escape = true;
        break;
      }
    }
    if (!field_escape) goal = avoid_fields(my, goal, obs, my_team, my_radius + 0.4);
  }

  // Cover navigation, then zone / arena clamping.
  goal = steer_around(my, goal, rects, my_radius);
  V zone_lo{-hw + zone_margin, -hh + zone_margin}, zone_hi{hw - zone_margin, hh - zone_margin};
  goal = clampv(goal, zone_lo, zone_hi);
  double arena_hw = jd(obs.at("rules").at("stage"), "width") / 2 - my_radius;
  double arena_hh = jd(obs.at("rules").at("stage"), "height") / 2 - my_radius;
  goal = clampv(goal, {-arena_hw, -arena_hh}, {arena_hw, arena_hh});

  // Teammate separation: do not body-block each other in a brawl.
  V move_v = goal - my;
  if (!allies.empty()) {
    const J &a = players.at(allies.front());
    V ap{jd(a, "x"), jd(a, "y")};
    V off = my - ap;
    if (len2(off) < 1.5 * 1.5 && len2(off) > 1e-9) move_v = move_v + norm(off) * 1.2;
  }
  // Anti corner-trap: hugging the arena edge got us pinned and melted in round 1; drift inward.
  if (!field_escape && !outside_zone) {
    V inward{0, 0};
    if (std::abs(my.x) > arena_hw - 3.5) inward.x = (my.x > 0 ? -1.0 : 1.0);
    if (std::abs(my.y) > arena_hh - 3.5) inward.y = (my.y > 0 ? -1.0 : 1.0);
    if (len2(inward) > 0) move_v = move_v + norm(inward) * 1.1;
  }
  if (len2(move_v) > 1.0) move_v = norm(move_v);

  // ----- Actions ------------------------------------------------------------
  double energy = jd(me, "energy");
  bool busy = ji(me, "windup") > 0 || ji(me, "melee_windup") > 0;
  bool can_act = ji(me, "stagger") == 0;

  // Aim leads the target; while winding up the engine keeps the locked aim anyway.
  // A laser locks for 3 ticks (one decision turn): a shorter lead tracks dodging mechs better.
  V laser_aim_point = tpos + tvel * 2.2;
  V aim_v = (weapon_id == "laser" ? laser_aim_point : predicted) - my;
  if (len2(aim_v) < 1e-9) aim_v = dir_t;
  aim_v = norm(aim_v);

  bool do_melee = false, do_fire = false, do_activate = false, do_boost = false;
  V activate_target{0, 0};
  V hook_lead{0, 0};

  if (can_act && !busy) {
    // Melee. Baton wants to stick to the target; pilebunker waits for a guaranteed stagger window.
    // Skip new commitments while our own strain bar is about to tip (the windup would be cancelled).
    if (!strain_pressure && ji(me, "melee_cd") <= 1 && energy >= jd(m_spec, "energy") &&
        has_los(rects, my, predicted, 0.0)) {
      double swing_budget = melee_range + 0.6 + melee_windup_t * 0.2;
      if (melee_id == "lance") swing_budget = melee_range + 4.2;
      bool angle_ok = dot(dir_t, aim_v) > 0.5;
      bool shield_ok = pierces || !shield_blocking;
      bool bunker_window = melee_id != "pilebunker" || ji(target, "stagger") >= melee_windup_t + 2 ||
                           dist <= melee_range + 0.4;
      if (angle_ok && shield_ok && bunker_window && dist <= swing_budget) do_melee = true;
    }

    // Ranged weapon.
    if (!do_melee && ji(me, "weapon_cd") <= 1 && energy >= jd(w_spec, "energy")) {
      if (weapon_id == "shotgun") {
        if (dist <= 5.5 && has_los(rects, my, predicted, 0.1) &&
            (!shield_blocking || pierces))
          do_fire = true;
      } else if (weapon_id == "repeater") {
        if (dist <= 25 && has_los(rects, my, predicted, 0.1)) do_fire = true;
      } else if (weapon_id == "laser") {
        // The beam is instant and undodgeable: fire on LOS whenever no front shield covers the
        // target, keeping enough energy in reserve for one emergency dash (eco costs 19).
        bool dash_reserve = booster_id == "burst" ? 26.0 : 19.0;
        bool window = !shield_blocking &&
                      (ji(target, "stagger") > 0 || jd(target, "energy") < 19 || dist < 5.0 ||
                       energy >= jd(w_spec, "energy") + dash_reserve);
        if (dist <= 23 && window && has_los(rects, my, laser_aim_point, 0.1)) do_fire = true;
      } else if (weapon_id == "cannon") {
        bool window = ji(target, "stagger") > 0 || jd(target, "energy") < 19 ||
                      (ji(target, "shield") == 0 && dist < 8.0);
        if (dist <= 26 && window && has_los(rects, my, predicted, 0.1)) do_fire = true;
      }
    }

    // Module.
    if (ji(me, "module_cd") <= 1 && !do_melee) {
      if (module_id == "hook" && energy >= 15 + jd(b_spec, "energy")) {
        // The hook is slow (0.75/tick): lead the target fully and only take shots the target cannot sidestep.
        const J &hook_spec = parts.at("module").at("hook");
        double hook_speed = jd(hook_spec, "speed");
        double flight = dist / hook_speed;
        hook_lead = tpos + tvel * flight;
        V hook_dir_v = hook_lead - my;
        double lead_dist = len(hook_dir_v);
        bool in_ttl = lead_dist <= hook_speed * ji(hook_spec, "ttl") - 0.5;
        V hook_dir = norm(hook_dir_v);
        double sideways = std::abs(cross(tvel, hook_dir)) * flight;
        bool committed = ji(target, "windup") > 0 || ji(target, "melee_windup") > 0 ||
                         ji(target, "stagger") > 0 ||
                         (target.contains("pulled_by") && !target.at("pulled_by").is_null());
        bool easy_shot = dist <= 5.5 || sideways < 0.55 || committed;
        if (safe_dive && !retreating && dist > 3.2 && dist <= 9.5 && in_ttl && easy_shot &&
            has_los(rects, my, hook_lead, 0.1) && !shield_blocking)
          do_activate = true;
      } else if (module_id == "shield" && energy >= 19) {
        if (cannon_strafe || laser_cover ||
            std::any_of(enemies.begin(), enemies.end(), [&](int idx) {
              const J &e = players.at(idx);
              return ji(e, "windup") > 0 &&
                     dot(norm(my - V{jd(e, "x"), jd(e, "y")}), V{jd(e, "dx"), jd(e, "dy")}) > 0.85;
            }))
          do_activate = true;
      } else if (module_id == "missile" && energy >= 13) {
        if (dist <= 16 && has_los(rects, my, predicted, 0.1)) do_activate = true;
      } else if (module_id == "slowfield" && energy >= 18.0 + jd(b_spec, "energy")) {
        // The lob flies 12 ticks over cover: lead the target's feet. Keep a dash in reserve and
        // only zone an enemy who is actually closing in (energy starvation lost us dashing in b3).
        bool approaching = dot(tvel, norm(my - tpos)) < 0.0;
        if (dist <= 11.0 && (approaching || ji(target, "stagger") > 0 || ji(target, "slow") > 0)) {
          V lob = tpos + tvel * 9.0;
          activate_target = clampv(lob, my + V{-14, -14}, my + V{14, 14});
          do_activate = true;
        }
      }
    }
  }

  // Booster: emergency dodge first, slow-field escape (a dash ignores the slow), melee sidestep,
  // hook follow-up, engagement gap against brawlers, last-resort retreat.
  double boost_cost = jd(b_spec, "energy");
  if (can_act && ji(me, "boost_cd") <= 1) {
    bool low_hp = jd(me, "hp") / jd(me, "max_hp") < 0.35;
    if (strong_dodge && energy >= boost_cost) {
      do_boost = true;
      move_v = dodge_dir;
    } else if (field_escape && energy >= boost_cost) {
      do_boost = true;  // dash straight out: dash speed ignores the slow multiplier
    } else if (outside_zone && energy >= boost_cost) {
      do_boost = true;  // burn damage waits for nobody: dash back inside
    } else if (melee_dodge && energy >= boost_cost) {
      do_boost = true;
      move_v = melee_dodge_dir;
    } else if (!do_activate && hooked_by_me && dist > 2.5 && energy >= boost_cost + 5) {
      do_boost = true;
    } else if (!do_activate && laser_push && safe_dive && !retreating && dist > 4.0 &&
               energy >= boost_cost + 5) {
      do_boost = true;  // close the undodgeable-beam gap into pulseblade range
    } else if (!do_activate && !outside_zone && safe_dive && !retreating && !kiting_enemies &&
               dist > 7.0 && energy >= boost_cost + 8 && melee_id != "lance") {
      do_boost = true;
    } else if (weapon_id == "laser" && dist < 4.5 && energy >= boost_cost && !retreating) {
      do_boost = true;  // kiter's rule: the moment they close, dash the gap back open
      move_v = norm(my - tpos);
    } else if (low_hp && (int)enemies.size() >= 2 && energy >= boost_cost) {
      do_boost = true;
      move_v = norm(my - tpos);
    }
  }
  if (cannon_strafe && !do_boost) move_v = dodge_dir;

  // A fired hook needs the full intercept point, not the short combat lead.
  if (do_activate && module_id == "hook" && len2(hook_lead - my) > 1e-9) aim_v = norm(hook_lead - my);

  J order = J{{"move", J::array{move_v.x, move_v.y}}, {"aim", J::array{aim_v.x, aim_v.y}},
              {"fire", do_fire}, {"melee", do_melee}, {"activate", do_activate}, {"boost", do_boost}};
  if (do_activate && module_id == "slowfield")
    order["target"] = J::array{activate_target.x, activate_target.y};

  J new_memory = J{{"t", target_idx}, {"tick", tick}};
  return {order, new_memory};
}

}  // namespace

int main() { return me_step_worker::run(step); }
