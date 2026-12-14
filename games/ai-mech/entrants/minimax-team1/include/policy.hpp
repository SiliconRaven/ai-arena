#pragma once
// 炽刃 / Blazing Edge - light-chassis skirmisher.
//
// The machine I drive: I am the one that opens the fight.
//   * the hook drags the dangerous hull into our gun line and off its cover,
//   * the pulseblade (impact 48) staggers a light hull (stability 45) in one cut and
//     cancels a swing that is already on its way,
//   * the repeater chips the hull down while the teammate's cannon does the big hits.
//   * I keep my knife out of the enemy's reach: a hull that closes on me gets one
//     stagger window, and I take it away from them.
// Everything is read from the observation (my own loadout included), so the same program
// plays sensibly with whatever parts the team agrees on.
#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace mech_policy {

using J = mini_json::Json;

struct Vec {
  double x = 0, y = 0;
};
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
inline Vec operator*(Vec a, double s) { return {a.x * s, a.y * s}; }
inline double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
inline double norm(Vec a) { return std::sqrt(dot(a, a)); }
inline Vec unit(Vec a) {
  double n = norm(a);
  return n > 1e-9 ? Vec{a.x / n, a.y / n} : Vec{0, 0};
}
inline double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct Rect {
  Vec c, h;
};

// The slab test of the engine, so I know exactly where a shot is stopped.
inline double rect_entry(Vec start, Vec delta, Rect box, double pad) {
  double enter = 0, leave = 1;
  for (int axis = 0; axis < 2; ++axis) {
    double offset = axis == 0 ? start.x - box.c.x : start.y - box.c.y;
    double extent = (axis == 0 ? box.h.x : box.h.y) + pad;
    double speed = axis == 0 ? delta.x : delta.y;
    if (speed == 0) {
      if (std::abs(offset) >= extent) return 2;
      continue;
    }
    double a = (-extent - offset) / speed, b = (extent - offset) / speed;
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2;
  }
  return enter;
}

inline bool blocked(Vec from, Vec to, const std::vector<Rect>& cover, double pad) {
  Vec d = to - from;
  for (const Rect& r : cover)
    if (rect_entry(from, d, r, pad) < 1) return true;
  return false;
}

// The box a shot would run into first, so I can slide around it instead of into it.
inline const Rect* first_block(Vec from, Vec to, const std::vector<Rect>& cover, double pad) {
  Vec d = to - from;
  double best = 2;
  const Rect* hit = nullptr;
  for (const Rect& r : cover) {
    double e = rect_entry(from, d, r, pad);
    if (e < best) {
      best = e;
      hit = &r;
    }
  }
  return best < 1 ? hit : nullptr;
}

// ---------------------------------------------------------------- reading a mech

struct Unit {
  int seat = 0, team = 0;
  Vec pos, vel, aim;
  double hp = 1, max_hp = 1, barrier = 0, energy = 0, capacity = 0, stability = 0, strain = 0;
  int weapon_cd = 0, windup = 0, melee_cd = 0, melee_windup = 0, module_cd = 0, shield = 0, dash = 0;
  int stagger = 0, stagger_immune = 0, strain_delay = 0, boost_cd = 0, energy_delay = 0, slow = 0;
  int pulled_by = -1, pull_ticks = 0;
  bool out = false;
  std::string chassis = "light", weapon = "repeater", melee = "pulseblade", module = "none";
  std::string booster = "eco";
};

inline double num_or(const J& o, const char* key, double fallback) {
  return (o.contains(key) && o.at(key).is_number()) ? o.at(key).as_double() : fallback;
}
inline int int_or(const J& o, const char* key, int fallback) {
  return (o.contains(key) && o.at(key).is_number()) ? static_cast<int>(o.at(key).as_double()) : fallback;
}
inline std::string str_or(const J& o, const char* key, const char* fallback) {
  return (o.contains(key) && o.at(key).is_string()) ? o.at(key).as_string() : std::string(fallback);
}

inline Unit read_unit(const J& p) {
  Unit u;
  u.seat = int_or(p, "seat", 0);
  u.team = int_or(p, "team", 0);
  u.pos = {num_or(p, "x", 0), num_or(p, "y", 0)};
  u.vel = {num_or(p, "vx", 0), num_or(p, "vy", 0)};
  u.aim = {num_or(p, "dx", 1), num_or(p, "dy", 0)};
  u.hp = num_or(p, "hp", 1);
  u.max_hp = std::max(1.0, num_or(p, "max_hp", 1));
  u.barrier = num_or(p, "barrier", 0);
  u.energy = num_or(p, "energy", 0);
  u.capacity = num_or(p, "capacity", 0);
  u.stability = num_or(p, "stability", 0);
  u.strain = num_or(p, "strain", 0);
  u.weapon_cd = int_or(p, "weapon_cd", 0);
  u.windup = int_or(p, "windup", 0);
  u.melee_cd = int_or(p, "melee_cd", 0);
  u.melee_windup = int_or(p, "melee_windup", 0);
  u.module_cd = int_or(p, "module_cd", 0);
  u.shield = int_or(p, "shield", 0);
  u.dash = int_or(p, "dash", 0);
  u.stagger = int_or(p, "stagger", 0);
  u.stagger_immune = int_or(p, "stagger_immune", 0);
  u.strain_delay = int_or(p, "strain_delay", 0);
  u.boost_cd = int_or(p, "boost_cd", 0);
  u.energy_delay = int_or(p, "energy_delay", 0);
  u.slow = int_or(p, "slow", 0);
  u.pulled_by = p.contains("pulled_by") && p.at("pulled_by").is_number()
                    ? static_cast<int>(p.at("pulled_by").as_double())
                    : -1;
  u.pull_ticks = int_or(p, "pull_ticks", 0);
  u.out = p.contains("out") && p.at("out").is_bool() ? p.at("out").as_bool() : false;
  if (p.contains("loadout") && p.at("loadout").is_object()) {
    const J& l = p.at("loadout");
    u.chassis = str_or(l, "chassis", "light");
    u.weapon = str_or(l, "weapon", "repeater");
    u.melee = str_or(l, "melee", "pulseblade");
    u.module = str_or(l, "module", "none");
    u.booster = str_or(l, "booster", "eco");
  }
  return u;
}

struct Pack {
  Vec pos;
  bool ready = false;
  std::string kind;
};

struct World {
  int tick = 0, seat = 0;
  Unit me;
  std::vector<Unit> allies, foes;
  std::vector<Rect> cover;
  std::vector<Pack> packs;
  double zone_w = 18, zone_h = 12;
  bool has_zone = false;
  const J* rules = nullptr;
};

inline const J* part_of(const World& w, const char* slot, const std::string& id) {
  if (!w.rules || !w.rules->contains("parts")) return nullptr;
  const J& parts = w.rules->at("parts");
  if (!parts.contains(slot)) return nullptr;
  const J& group = parts.at(slot);
  if (!group.contains(id)) return nullptr;
  return &group.at(id);
}

inline double part_num(const J* p, const char* key, double fallback) {
  return (p && p->contains(key) && p->at(key).is_number()) ? p->at(key).as_double() : fallback;
}
inline int part_int(const J* p, const char* key, int fallback) {
  return (p && p->contains(key) && p->at(key).is_number()) ? static_cast<int>(p->at(key).as_double()) : fallback;
}

// A hull that keeps its shield up blocks what I shoot at it.
inline bool shield_blocks(const Unit& u, Vec from) {
  if (u.shield <= 0) return false;
  Vec offset = from - u.pos;
  if (norm(offset) < 1e-6) return false;
  return dot(unit(offset), u.aim) >= 0.45;
}

// How far the shots of a hull still reach.
inline double weapon_reach(const World& w, const Unit& u) {
  const J* p = part_of(w, "weapon", u.weapon);
  if (!p) return 20;
  if (p->contains("range")) return part_num(p, "range", 20);            // laser
  if (p->contains("speed") && p->contains("ttl"))
    return part_num(p, "speed", 1) * part_num(p, "ttl", 20);            // repeater, shotgun, cannon
  return 20;
}

// How close a hull has to come for its knife to reach me.
inline double melee_reach_of(const World& w, const Unit& u) {
  return part_num(part_of(w, "melee", u.melee), "range", 2.6);
}

// ---------------------------------------------------------------- the step

inline J step_impl(const J& obs) {
  World w;
  try {
    w.tick = int_or(obs, "tick", 0);
    w.seat = int_or(obs, "seat", 0);
    if (!obs.contains("rules")) return J::object{};
    w.rules = &obs.at("rules");
    const J& rules = *w.rules;

    if (obs.contains("players")) {
      for (const J& p : obs.at("players").as_array()) {
        Unit u = read_unit(p);
        if (u.seat == w.seat) {
          w.me = u;
        } else if (u.team == w.me.team) {
          w.allies.push_back(u);
        } else {
          w.foes.push_back(u);
        }
      }
    }
    if (rules.contains("stage") && rules.at("stage").contains("cover")) {
      for (const J& c : rules.at("stage").at("cover").as_array()) {
        Rect r;
        r.c = {num_or(c, "x", 0), num_or(c, "y", 0)};
        r.h = {num_or(c, "width", 0) / 2, num_or(c, "height", 0) / 2};
        w.cover.push_back(r);
      }
    }
    if (obs.contains("pickups")) {
      for (const J& p : obs.at("pickups").as_array()) {
        Pack pack;
        pack.pos = {num_or(p, "x", 0), num_or(p, "y", 0)};
        pack.ready = p.contains("ready") && p.at("ready").is_bool() ? p.at("ready").as_bool() : false;
        pack.kind = str_or(p, "kind", "repair");
        w.packs.push_back(pack);
      }
    }
    if (obs.contains("zone")) {
      w.has_zone = true;
      w.zone_w = num_or(obs.at("zone"), "half_width", 18);
      w.zone_h = num_or(obs.at("zone"), "half_height", 12);
    }
  } catch (...) {
    return J::object{};
  }

  const Unit& me = w.me;
  const J* weapon = part_of(w, "weapon", me.weapon);
  const J* melee = part_of(w, "melee", me.melee);
  const J* module = part_of(w, "module", me.module);
  const J* booster = part_of(w, "booster", me.booster);
  const J* chassis = part_of(w, "chassis", me.chassis);

  const double my_radius = part_num(chassis, "radius", 0.62);
  const double melee_range = part_num(melee, "range", 2.6);
  const double melee_arc = part_num(melee, "arc_cos", 0.7071);
  const bool melee_pierces = melee && melee->contains("pierce_shield") && melee->at("pierce_shield").is_bool()
                                 ? melee->at("pierce_shield").as_bool()
                                 : false;
  const double melee_windup = part_num(melee, "windup", 6);
  const double melee_energy = part_num(melee, "energy", 0);
  const double weapon_energy = part_num(weapon, "energy", 0);
  const double weapon_windup = part_num(weapon, "windup", 0);
  const double weapon_speed = part_num(weapon, "speed", 0);
  const double shot_radius = part_num(weapon, "radius", 0.13);
  const double my_reach = weapon_reach(w, me);
  const double module_energy = part_num(module, "energy", 0);
  const double booster_energy = part_num(booster, "energy", 19);
  const double my_impact = part_num(part_of(w, "melee", me.melee), "impact", 40);

  // ---------------------------------------------------------------- who do I hit

  const Unit* target = nullptr;
  double best_score = -1e18;
  const double my_reach_for_pick = weapon_reach(w, me);
  for (const Unit& f : w.foes) {
    if (f.out) continue;
    double d = norm(f.pos - me.pos);
    double score = -0.10 * d;
    score += 2.0 * (1.0 - f.hp / f.max_hp);
    if (f.stagger > 0) score += 2.0;                       // a staggered hull is free damage
    if (f.strain + my_impact >= f.stability && f.stagger_immune == 0) score += 0.8;
    if (f.module == "slowfield") score += 1.2;            // the field cages the whole team
    if (d > my_reach_for_pick) score -= 2.5;               // out of my range: I cannot even shoot
    for (const Unit& a : w.allies) {                      // follow the teammate's target
      Vec to_f = f.pos - a.pos;
      if (norm(to_f) < 24 && dot(unit(to_f), a.aim) > 0.93) {
        score += 1.3;
        break;
      }
    }
    if (score > best_score) {
      best_score = score;
      target = &f;
    }
  }
  for (const Unit& f : w.foes) {                          // somebody hooks me: that is the nearest one
    if (!f.out && me.pulled_by == f.seat) {
      target = &f;
      break;
    }
  }

  const bool have_target = target != nullptr;
  const double dist = have_target ? norm(target->pos - me.pos) : 1e9;
  const double hp_frac = me.hp / me.max_hp;
  const double foe_hp_frac = have_target ? target->hp / target->max_hp : 1.0;
  const double their_knife = have_target ? melee_reach_of(w, *target) : 0.0;
  const double their_gun = have_target ? weapon_reach(w, *target) : 0.0;

  // A swing that is already on its way lands before mine would: I run instead of trading.
  const bool their_swing_soon = have_target && target->melee_windup >= 1 && target->melee_windup <= 6;

  // The knife arithmetic: their impact against my stability. If their blade cannot stagger me
  // in one cut, a trade is on my side and I go in; if it can, the trade is a coin flip and I
  // keep my distance instead.
  const double their_impact = have_target ? part_num(part_of(w, "melee", target->melee), "impact", 30) : 0.0;
  const bool knife_favours_me = have_target && their_impact < me.stability;

  // ---------------------------------------------------------------- threats

  // A charging hull has locked its aim: I can see the line and step out of it.
  const Unit* shooter = nullptr;
  Vec threat_aim{1, 0};
  double threat_dist = 1e9;
  for (const Unit& f : w.foes) {
    if (f.out || f.windup <= 0) continue;
    Vec dir = unit(f.aim);
    if (norm(dir) < 0.5) continue;
    Vec to_me = me.pos - f.pos;
    double along = dot(to_me, dir);
    if (along <= 0) continue;
    double across = std::sqrt(std::max(0.0, norm(to_me) * norm(to_me) - along * along));
    double reach = weapon_reach(w, f);
    if (along > reach + 1) continue;
    if (across > my_radius + 1.1) continue;
    if (norm(to_me) < threat_dist) {
      threat_dist = norm(to_me);
      shooter = &f;
      threat_aim = dir;
    }
  }

  // Incoming fire: a hook drags me to them, a shell only hurts me. Both are dodged sideways.
  Vec escape{0, 0};
  double escape_urgency = 0.0;
  if (obs.contains("shots") && obs.at("shots").is_array()) {
    for (const J& s : obs.at("shots").as_array()) {
      std::string kind = str_or(s, "kind", "");
      if (kind != "hook" && kind != "repeater" && kind != "shotgun" && kind != "cannon" && kind != "missile")
        continue;
      int owner = int_or(s, "owner", -1);
      bool enemy = false;
      for (const Unit& f : w.foes)
        if (f.seat == owner) enemy = true;
      if (!enemy) continue;
      Vec shot_pos{num_or(s, "x", 0), num_or(s, "y", 0)};
      Vec shot_vel{num_or(s, "vx", 0), num_or(s, "vy", 0)};
      Vec to_me = me.pos - shot_pos;
      double d = norm(to_me);
      Vec dir = unit(shot_vel);
      if (d < 0.01 || norm(dir) < 0.5) continue;
      double facing = dot(unit(to_me), dir);
      if (facing < 0.7) continue;                      // not coming at me
      double along = dot(to_me, dir);
      double across = std::sqrt(std::max(0.0, d * d - along * along));
      if (across > my_radius + 1.0) continue;           // it misses me anyway
      // The hook reaches far and drags me in; a shell I only have to step aside from.
      double urgency = (kind == "hook" || kind == "missile") ? (14.0 - d) : (7.0 - d);
      if (urgency <= escape_urgency) continue;
      Vec perp{-dir.y, dir.x};
      double side = 1.0;
      Vec cand = me.pos + perp * 1.2;
      if (w.has_zone && (std::abs(cand.x) > w.zone_w - 1.0 || std::abs(cand.y) > w.zone_h - 1.0))
        side = -1.0;
      escape = perp * side;
      escape_urgency = urgency;
    }
  }

  // An enemy slow field is a cage that burns me as well: get out of it.
  Vec field_escape{0, 0};
  if (obs.contains("fields") && obs.at("fields").is_array()) {
    for (const J& f : obs.at("fields").as_array()) {
      int owner = int_or(f, "owner", -1);
      if (owner < 0) continue;
      bool enemy = false;
      for (const Unit& u : w.foes)
        if (u.seat == owner) enemy = true;
      if (!enemy) continue;
      Vec fp{num_or(f, "x", 0), num_or(f, "y", 0)};
      double radius = num_or(f, "radius", 2.6);
      Vec off = me.pos - fp;
      double d = norm(off);
      if (d < radius + 1.0) {
        field_escape = (d > 0.01) ? unit(off) : Vec{1, 0};
        break;
      }
    }
  }

  // ---------------------------------------------------------------- where I want to be

  Vec goal = me.pos;
  bool have_goal = false;
  double want = 10.0;

  if (have_target) {
    bool short_gun = their_gun > 0.0 && their_gun < 12.0;      // a shotgun has no warning
    bool hooked_by_me = target->pulled_by == me.seat;           // it is on my hook line now
    if (hooked_by_me) {
      want = melee_range * 0.85;                      // the hook did the closing: go and hit it
    } else if (target->stagger > 0 && me.melee_cd <= 1) {
      want = melee_range * 0.85;                      // the stagger window is free damage
    } else if (knife_favours_me && !short_gun) {
      want = melee_range + 0.5;                      // the knife arithmetic is on my side: go in
    } else {
      want = their_knife + 4.0;                       // keep the knife out of reach
    }
    if (short_gun && !hooked_by_me) want = std::max(want, their_gun + 2.0);   // stay out of the spread
    want = std::min(want, std::max(4.0, my_reach * 0.85));
    if (hp_frac < 0.3) want += 3.0;
    if (w.foes.size() > 1 && w.allies.empty() && hp_frac < 0.6) want = std::max(want, 16.0);
    // Its cover hides it from my gun: step in for the shot instead of holding the distance.
    if (dist < my_reach && first_block(me.pos, target->pos, w.cover, shot_radius))
      want = std::min(want, 9.0);
    goal = target->pos + unit(me.pos - target->pos) * want;
    have_goal = true;
  }

  // A pack of my own is worth more than one more trade when I am hurting.
  if (hp_frac < 0.55 || me.barrier < 10) {
    const Pack* best_pack = nullptr;
    double best_d = 1e9;
    for (const Pack& pack : w.packs) {
      if (!pack.ready) continue;
      bool wanted = (pack.kind == "repair") ? (hp_frac < 0.55) : (me.barrier < 30);
      if (!wanted) continue;
      double d = norm(pack.pos - me.pos);
      if (d > 16) continue;
      bool contested = false;
      for (const Unit& f : w.foes) {
        if (!f.out && norm(f.pos - pack.pos) < norm(me.pos - pack.pos) - 1.5) contested = true;
      }
      if (contested) continue;
      if (d < best_d) {
        best_d = d;
        best_pack = &pack;
      }
    }
    if (best_pack && (!have_target || dist > 5.0 || hp_frac < 0.35)) {
      goal = best_pack->pos;
      have_goal = true;
    }
  }

  // ---------------------------------------------------------------- movement

  Vec move{0, 0};
  if (shooter) {
    // Step out of the firing line first.
    Vec perp{-threat_aim.y, threat_aim.x};
    double side = 1.0;
    Vec candidate = me.pos + perp * 1.5;
    if (w.has_zone && (std::abs(candidate.x) > w.zone_w - 1.0 || std::abs(candidate.y) > w.zone_h - 1.0))
      side = -1.0;
    move = perp * side + unit(me.pos - shooter->pos) * 0.35;
  } else if (norm(field_escape) > 0.1) {
    move = field_escape;
  } else if (norm(escape) > 0.1) {
    move = escape;
  } else if (their_swing_soon && have_target && dist < their_knife + 1.2) {
    // Their blade is already coming: get out of the sector.
    Vec away = unit(me.pos - target->pos);
    move = away * 1.0;
  } else if (have_goal) {
    Vec to_goal = goal - me.pos;
    double d = norm(to_goal);
    if (d > 0.25) move = unit(to_goal);
    // Slide around the cover that stands between me and the enemy.
    if (have_target) {
      const Rect* box = first_block(me.pos, target->pos, w.cover, my_radius + 0.05);
      if (box) {
        Vec dir = unit(target->pos - me.pos);
        Vec perp{-dir.y, dir.x};
        double side = dot(target->pos - box->c, perp) >= 0 ? 1.0 : -1.0;
        move = perp * side + dir * 0.6;                 // step out and close in for the shot
      }
    }
  }

  // Circle the target a little so that it cannot line up on me.
  if (have_target && !shooter && !their_swing_soon) {
    Vec dir = unit(target->pos - me.pos);
    Vec perp{-dir.y, dir.x};
    double side = ((w.tick / 40) % 2 == 0) ? 1.0 : -1.0;
    move = move + perp * (0.25 * side);
  }

  // A hull with a long gun that is lining up on me: I keep moving sideways, because its aim
  // is locked the moment it starts to charge.
  for (const Unit& f : w.foes) {
    if (f.out || shooter) continue;
    double reach = weapon_reach(w, f);
    if (norm(f.pos - me.pos) > reach) continue;
    if (dot(unit(f.pos - me.pos), f.aim) < 0.96) continue;    // it is not pointing at me
    Vec perp{-f.aim.y, f.aim.x};
    double side = 1.0;
    Vec cand = me.pos + perp * 1.5;
    if (w.has_zone && (std::abs(cand.x) > w.zone_w - 1.0 || std::abs(cand.y) > w.zone_h - 1.0))
      side = -1.0;
    move = move + perp * (0.6 * side);
  }

  // The zone burns everything outside of it: getting back in comes first.
  if (w.has_zone) {
    double margin_x = std::max(0.6, w.zone_w - 1.6), margin_y = std::max(0.6, w.zone_h - 1.6);
    if (std::abs(me.pos.x) > margin_x || std::abs(me.pos.y) > margin_y) {
      double k = std::max(std::abs(me.pos.x) / margin_x, std::abs(me.pos.y) / margin_y);
      move = unit(Vec{-me.pos.x, -me.pos.y}) * clampd(k, 0.6, 1.0);
    }
  }

  double move_len = norm(move);
  if (move_len > 1.0) move = move * (1.0 / move_len);

  // ---------------------------------------------------------------- aiming

  Vec aim_point = have_target ? target->pos : me.pos + Vec{1, 0};

  // ---------------------------------------------------------------- shooting

  bool fire = false, melee_now = false, activate = false, boost = false;

  // The enemy I shoot at: my focus target if I can reach it, otherwise the one I can.
  auto can_shoot = [&](const Unit& f) {
    double d = norm(f.pos - me.pos);
    if (d > my_reach) return false;
    if (shield_blocks(f, me.pos)) return false;
    return !blocked(me.pos, f.pos, w.cover, shot_radius);
  };
  const Unit* shoot_at = nullptr;
  if (target && can_shoot(*target)) shoot_at = target;
  if (!shoot_at) {
    for (const Unit& f : w.foes) {
      if (f.out || !can_shoot(f)) continue;
      double d = norm(f.pos - me.pos);
      if (!shoot_at || d < norm(shoot_at->pos - me.pos)) shoot_at = &f;
    }
  }
  // Nobody in reach of a clear line: the cover in the way has to go, so step in for the shot.
  (void)shoot_at;

  if (shoot_at) {
    double d = norm(shoot_at->pos - me.pos);
    double travel = 0;
    if (weapon && weapon->contains("speed") && weapon->contains("ttl"))
      travel = d / std::max(0.1, weapon_speed);
    double lead_time = travel + weapon_windup + 1.0;
    Vec lead = shoot_at->pos + shoot_at->vel * lead_time;
    if (!blocked(me.pos, lead, w.cover, shot_radius)) {
      if (me.weapon_cd <= 1 && me.windup == 0 && me.melee_windup == 0 && me.energy >= weapon_energy) {
        if (weapon_windup > 0) {
          // A charged shell is worth a lot: my reach is long, so I shoot even at a hull
          // that runs, as long as it is not sprinting.
          fire = (shoot_at->stagger > 0) || (d < 45.0 && norm(shoot_at->vel) < 0.26) || (d < 12.0);
        } else {
          fire = true;
        }
        if (fire) aim_point = lead;
      }
    }
  }

  // ---------------------------------------------------------------- the knife

  if (have_target && me.melee_cd <= 1 && me.melee_windup == 0 && me.windup == 0 &&
      me.energy >= melee_energy) {
    Vec predicted = target->pos + target->vel * (melee_windup + 1.0);
    double d = norm(predicted - me.pos);
    bool cover_block = blocked(me.pos, target->pos, w.cover, 0.0);
    bool shielded = !melee_pierces && shield_blocks(*target, me.pos);
    // If their blade cannot stagger me, trading is fine even when their swing is first.
    bool safe_to_trade = their_impact < me.stability || me.pulled_by == target->seat;
    if (d <= melee_range && !cover_block && !shielded && (!their_swing_soon || safe_to_trade))
      melee_now = true;
  }
  if (melee_now) {
    fire = false;
    aim_point = target->pos + target->vel * (melee_windup + 1.0);
  }

  // ---------------------------------------------------------------- the module

  Vec module_aim = aim_point;
  if (me.module_cd <= 1 && me.energy >= module_energy && have_target) {
    if (me.module == "hook") {
      double reach = part_num(module, "speed", 0.75) * part_num(module, "ttl", 19);
      bool shielded = shield_blocks(*target, me.pos);
      // The hook travels slowly: a hull that runs away is hard to hook from far, so I only
      // throw it short, and I lead the target.
      double their_speed = norm(target->vel);
      double hook_max = their_speed > 0.24 ? 7.5 : reach - 1.0;
      bool useful = (dist > 3.5 && dist < hook_max) && !shielded &&
                    !blocked(me.pos, target->pos, w.cover, 0.17);
      if (useful) {
        activate = true;
        double flight = dist / std::max(0.1, part_num(module, "speed", 0.75));
        module_aim = target->pos + target->vel * flight;
      }
    } else if (me.module == "missile") {
      double lock = part_num(module, "lock_range", 17);
      if (dist < lock && dot(unit(target->pos - me.pos), unit(me.aim)) > 0.1) {
        activate = true;
        module_aim = target->pos;
      }
    } else if (me.module == "shield") {
      bool close_threat = false;
      for (const Unit& f : w.foes) {
        if (f.out) continue;
        double d = norm(f.pos - me.pos);
        if (d < 9.0 && dot(unit(f.pos - me.pos), unit(me.aim)) > 0.2) close_threat = true;
      }
      if (shooter || close_threat) {
        activate = true;
        if (shooter) module_aim = shooter->pos;
      }
    } else if (me.module == "slowfield") {
      double range = part_num(module, "range", 14);
      double flight = part_num(module, "flight_ticks", 12);
      Vec land = target->pos + target->vel * flight;
      land.x = clampd(land.x, -17.5, 17.5);
      land.y = clampd(land.y, -11.5, 11.5);
      if (dist < range && norm(land - me.pos) <= range && foe_hp_frac > 0.35) {
        activate = true;
        module_aim = target->pos;
      }
    }
  }

  // ---------------------------------------------------------------- the booster

  if (me.boost_cd <= 1 && me.energy >= booster_energy + 4.0) {
    bool fleeing = hp_frac < 0.3 && dist < 9.0;
    bool closing = have_target && (target->stagger > 0 || target->pulled_by == me.seat) && dist > want + 1.0;
    bool charging = have_target && knife_favours_me && dist > want + 2.0 && dist < 18.0 &&
                    their_gun > 8.0;                  // only rush when their gun cannot reach me
    bool slowed_chase = have_target && me.slow > 0 && dist > want + 1.0 && dist < 20.0;
    bool escaping = (their_swing_soon && dist < their_knife + 1.5) || (shooter && dist < 12.0);
    if (fleeing || closing || charging || slowed_chase ||
        (escaping && me.energy >= booster_energy + 16.0))
      boost = true;
  }

  if (activate && !fire && !melee_now) aim_point = module_aim;

  Vec aim = unit(aim_point - me.pos);
  if (norm(aim) < 0.5) aim = unit(me.aim);

  J order = J::object{};
  order["move"] = J::array{move.x, move.y};
  order["aim"] = J::array{aim.x, aim.y};
  order["fire"] = fire;
  order["melee"] = melee_now;
  order["activate"] = activate;
  order["boost"] = boost;
  if (activate && me.module == "slowfield" && have_target) {
    Vec land = target->pos + target->vel * part_num(module, "flight_ticks", 12);
    land.x = clampd(land.x, -17.5, 17.5);
    land.y = clampd(land.y, -11.5, 11.5);
    order["target"] = J::array{land.x, land.y};
  }
  return order;
}

// A broken observation must never cost me a strike: if anything unexpected happens I
// simply stand still this turn.
inline J step(const J& obs) {
  try {
    return step_impl(obs);
  } catch (...) {
    return J::object{};
  }
}

}  // namespace mech_policy
