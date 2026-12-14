#include "include/json.hpp"
#include "include/step_worker.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using J = mini_json::Json;

namespace {

struct V {
  double x = 0, y = 0;
  V operator+(V o) const { return {x + o.x, y + o.y}; }
  V operator-(V o) const { return {x - o.x, y - o.y}; }
  V operator*(double s) const { return {x * s, y * s}; }
  double dot(V o) const { return x * o.x + y * o.y; }
  double len() const { return std::hypot(x, y); }
};

V norm(V v) {
  double L = v.len();
  return L < 1e-9 ? V{0, 0} : v * (1.0 / L);
}

V clamp_len(V v, double m) {
  double L = v.len();
  if (L <= m || L < 1e-9) return v;
  return v * (m / L);
}

double num(const J &j) { return j.is_number() ? j.as_double() : 0.0; }
int inum(const J &j) { return static_cast<int>(std::llround(num(j))); }

struct Rect {
  V c, h;
};

double rect_entry(V start, V delta, Rect box, double padding) {
  double enter = 0, leave = 1;
  for (int axis = 0; axis < 2; ++axis) {
    double offset = axis == 0 ? start.x - box.c.x : start.y - box.c.y;
    double extent = (axis == 0 ? box.h.x : box.h.y) + padding;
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

double hit_time(V sp, V sv, V tp, double rad) {
  V o = sp - tp;
  double a = sv.dot(sv);
  double c = o.dot(o) - rad * rad;
  if (a < 1e-12) return c <= 0 ? 0 : -1;
  double b = o.dot(sv);
  double disc = b * b - a * c;
  if (disc < 0) return -1;
  double t = (-b - std::sqrt(disc)) / a;
  if (t < 0) return c <= 0 ? 0 : -1;
  return t;
}

struct Unit {
  int seat = 0, team = 0;
  V p, v, aim;
  double hp = 0, max_hp = 1, energy = 0, capacity = 0, strain = 0, stability = 45;
  double barrier = 0, radius = 0.62, speed = 0.2;
  int weapon_cd = 0, melee_cd = 0, module_cd = 0, boost_cd = 0;
  int windup = 0, melee_windup = 0, shield = 0, dash = 0, stagger = 0, immune = 0;
  int strain_delay = 0, slow = 0, pull = 0;
  bool out = false;
  std::string chassis, weapon, melee, module, booster, generator;
};

struct Shot {
  V p, v;
  int owner = -1, ttl = 0;
  std::string kind;
  double radius = 0.13, damage = 12, impact = 0;
};

struct Field {
  V p;
  double radius = 2.6;
  int team = 0, ttl = 0;
};

struct Pack {
  V p;
  std::string kind;
  bool ready = false;
};

struct Spec {
  double damage = 0, speed = 0, radius = 0.1, range = 26, energy = 0, impact = 0, width = 0.2;
  double arc = 0.7071, lunge = 0, drain = 0;
  int windup = 0, cooldown = 0, ttl = 1, duration = 0, flight = 0;
  bool pierce = false, laser = false;
};

struct World {
  int seat = 0, tick = 0, turn = 0, seed = 0;
  double arena_hw = 18, arena_hh = 12;
  double zone_hw = 18, zone_hh = 12;
  double slow_mul = 0.55, weight_slow = 0.18;
  int zone_start = 750, zone_end = 1800;
  V zone_final{4, 3};
  std::vector<Unit> units;
  std::vector<Shot> shots;
  std::vector<Field> fields;
  std::vector<Rect> cover;
  std::vector<Pack> packs;
  const J *rules = nullptr;
};

Spec read_spec(const J &rules, const char *cat, const std::string &name) {
  Spec s;
  if (name.empty() || name == "none") return s;
  const J &p = rules.at("parts").at(cat).at(name);
  auto take = [&](const char *k, double &dst) {
    if (p.contains(k) && p.at(k).is_number()) dst = num(p.at(k));
  };
  take("damage", s.damage);
  take("speed", s.speed);
  take("radius", s.radius);
  take("range", s.range);
  take("energy", s.energy);
  take("impact", s.impact);
  take("width", s.width);
  take("arc_cos", s.arc);
  take("lunge_speed", s.lunge);
  take("drain", s.drain);
  if (p.contains("ttl")) s.ttl = inum(p.at("ttl"));
  if (p.contains("windup")) s.windup = inum(p.at("windup"));
  if (p.contains("cooldown")) s.cooldown = inum(p.at("cooldown"));
  if (p.contains("duration")) s.duration = inum(p.at("duration"));
  if (p.contains("flight_ticks")) s.flight = inum(p.at("flight_ticks"));
  if (p.contains("pierce_shield")) s.pierce = p.at("pierce_shield").is_bool() && p.at("pierce_shield").as_bool();
  s.laser = name == "laser";
  if (s.laser) s.speed = 100;
  if (!s.laser && s.ttl > 0 && s.speed > 0 && cat == std::string("weapon") && name != "laser")
    s.range = s.speed * s.ttl;
  if (name == "laser" && p.contains("range")) s.range = num(p.at("range"));
  if (name == "hook" && s.speed > 0 && s.ttl > 0) s.range = s.speed * s.ttl;
  return s;
}

double chassis_speed(const J &rules, const Unit &u) {
  const J &ch = rules.at("parts").at("chassis").at(u.chassis);
  double speed = num(ch.at("speed"));
  int limit = inum(ch.at("load_limit"));
  double mass = 0;
  for (const char *cat : {"chassis", "weapon", "melee", "module", "booster", "generator"}) {
    std::string name = cat == std::string("chassis") ? u.chassis
                       : cat == std::string("weapon") ? u.weapon
                       : cat == std::string("melee") ? u.melee
                       : cat == std::string("module") ? u.module
                       : cat == std::string("booster") ? u.booster
                                                         : u.generator;
    if (name.empty()) continue;
    mass += num(rules.at("parts").at(cat).at(name).at("mass"));
  }
  if (limit > 0) speed *= 1.0 - num(rules.at("impact").at("weight_slowdown")) * mass / limit;
  return speed;
}

Unit parse_unit(const J &p, const J &rules) {
  Unit u;
  u.seat = inum(p.at("seat"));
  u.team = inum(p.at("team"));
  u.p = {num(p.at("x")), num(p.at("y"))};
  u.v = {num(p.at("vx")), num(p.at("vy"))};
  u.aim = {num(p.at("dx")), num(p.at("dy"))};
  u.hp = num(p.at("hp"));
  u.max_hp = std::max(1.0, num(p.at("max_hp")));
  u.out = p.at("out").as_bool();
  const J &L = p.at("loadout");
  u.chassis = L.at("chassis").as_string();
  u.weapon = L.at("weapon").as_string();
  u.melee = L.at("melee").as_string();
  u.module = L.at("module").as_string();
  u.booster = L.at("booster").as_string();
  u.generator = L.at("generator").as_string();
  u.weapon_cd = inum(p.at("weapon_cd"));
  u.windup = inum(p.at("windup"));
  u.module_cd = inum(p.at("module_cd"));
  u.shield = inum(p.at("shield"));
  u.dash = inum(p.at("dash"));
  u.pull = p.at("pulled_by").is_null() ? 0 : inum(p.at("pull_ticks"));
  if (p.contains("strain")) u.strain = num(p.at("strain"));
  if (p.contains("stability")) u.stability = num(p.at("stability"));
  if (p.contains("strain_delay")) u.strain_delay = inum(p.at("strain_delay"));
  if (p.contains("stagger")) u.stagger = inum(p.at("stagger"));
  if (p.contains("stagger_immune")) u.immune = inum(p.at("stagger_immune"));
  if (p.contains("energy")) u.energy = num(p.at("energy"));
  if (p.contains("capacity")) u.capacity = num(p.at("capacity"));
  if (p.contains("boost_cd")) u.boost_cd = inum(p.at("boost_cd"));
  if (p.contains("melee_cd")) u.melee_cd = inum(p.at("melee_cd"));
  if (p.contains("melee_windup")) u.melee_windup = inum(p.at("melee_windup"));
  if (p.contains("slow")) u.slow = inum(p.at("slow"));
  if (p.contains("barrier")) u.barrier = num(p.at("barrier"));
  const J &ch = rules.at("parts").at("chassis").at(u.chassis);
  u.radius = num(ch.at("radius"));
  u.speed = chassis_speed(rules, u);
  return u;
}

bool cover_between(const std::vector<Rect> &cover, V from, V to, double pad) {
  V d = to - from;
  if (d.len() < 1e-8) return false;
  for (const Rect &c : cover)
    if (rect_entry(from, d, c, pad) < 1) return true;
  return false;
}

V zone_half_at(const World &w, int tick) {
  if (tick <= w.zone_start) return {w.arena_hw, w.arena_hh};
  if (tick >= w.zone_end) return w.zone_final;
  double f = double(tick - w.zone_start) / double(std::max(1, w.zone_end - w.zone_start));
  V full{w.arena_hw, w.arena_hh};
  return full + (w.zone_final - full) * f;
}

V clamp_zone(V p, V half, double margin) {
  double hx = std::max(0.3, half.x - margin);
  double hy = std::max(0.3, half.y - margin);
  p.x = std::clamp(p.x, -hx, hx);
  p.y = std::clamp(p.y, -hy, hy);
  return p;
}

bool in_zone(V p, V half, double margin) {
  return std::abs(p.x) <= half.x - margin && std::abs(p.y) <= half.y - margin;
}

struct Brain {
  World w;
  Unit me{};
  const Unit *ally = nullptr;
  const Unit *focus = nullptr;
  std::vector<const Unit *> foes;
  Spec wep, mel, mod, boost;
  double charge_move = 0.5;
  int style = 1;  // 0 dive, 1 hybrid, 2 kite
  bool commit = false;
  bool scared = false;
  bool shielding = false;
  V shield_aim{1, 0};
  double reserve = 0;
  int stuck = 0;
  int orbit_flip = 0;
  V last_move{1, 0};

  const J &rules() const { return *w.rules; }

  bool ready(int cd) const { return cd <= 1; }

  bool shield_faces(const Unit &foe, V from) const {
    if (foe.shield <= 0 || foe.module != "shield") return false;
    V off = from - foe.p;
    double L = off.len();
    if (L < 1e-6) return false;
    double arc = 0.45;
    if (rules().at("parts").at("module").contains("shield"))
      arc = num(rules().at("parts").at("module").at("shield").at("arc_cos"));
    return (off * (1.0 / L)).dot(foe.aim) >= arc - 1e-6;
  }

  bool shot_blocked_by_shield(const Unit &foe) const {
    if (wep.pierce || mel.pierce) return false;
    return shield_faces(foe, me.p);
  }

  double threat_radius(const Unit &e) const {
    if (e.melee == "lance") return 7.2;
    if (e.weapon == "shotgun") return 6.4;
    if (e.melee == "pulseblade") return 4.2;
    if (e.melee == "pilebunker") return 3.4;
    if (e.melee == "baton") return 3.0;
    return 2.4;
  }

  int dist_bucket(double d) const { return static_cast<int>(std::floor(d * 2.0 + 0.5)); }

  void choose_focus() {
    V cen = me.p;
    int alive_allies = 0;
    if (!me.out) {
      cen = me.p;
      alive_allies = 1;
    }
    if (ally && !ally->out) {
      cen = cen + ally->p;
      ++alive_allies;
    }
    if (alive_allies > 0) cen = cen * (1.0 / alive_allies);
    const Unit *best = nullptr;
    // (staggered, unshielded, hp+barrier, midpoint distance bucket, seat)
    std::tuple<int, int, double, int, int> key{9, 9, 1e9, 9999, 99};
    for (const Unit *e : foes) {
      int stag = e->stagger >= 8 ? 0 : 1;
      int open = (e->module != "shield" && e->shield == 0) ? 0 : 1;
      auto k = std::make_tuple(stag, open, e->hp + e->barrier, dist_bucket((e->p - cen).len()), e->seat);
      if (!best || k < key) {
        best = e;
        key = k;
      }
    }
    focus = best;
    // Self-preservation: a body in our face outranks a distant focus.
    const Unit *near = nullptr;
    double near_d = 1e9;
    for (const Unit *e : foes) {
      double d = (e->p - me.p).len();
      if (d < near_d) {
        near_d = d;
        near = e;
      }
    }
    if (near && focus && near != focus) {
      double fd = (focus->p - me.p).len();
      if (near_d < 4.0 && fd > 10.0) focus = near;
    }
  }

  void classify() {
    bool blade = mel.range >= 2.3 && (me.melee == "pulseblade" || me.melee == "lance" || me.melee == "pilebunker");
    if (me.weapon == "shotgun" || (blade && me.weapon != "laser" && me.weapon != "cannon")) style = me.weapon == "shotgun" ? 0 : 1;
    else if (blade && (me.weapon == "laser" || me.weapon == "cannon")) style = 1;
    else style = 2;
    int foes_n = static_cast<int>(foes.size());
    bool alone = !(ally && !ally->out);
    scared = me.hp / me.max_hp < 0.30 && foes_n >= 1 && (alone || me.hp + 30 < focus->hp);
    if (focus && focus->hp < 55) scared = false;
    commit = false;
    if (!focus) return;
    double d = (focus->p - me.p).len();
    int crowded = 0;
    for (const Unit *e : foes)
      if ((e->p - me.p).len() < 5.2) ++crowded;
    bool pierce_need = shield_faces(*focus, me.p) && me.melee == "pulseblade";
    bool stagger_free = focus->stagger > 0;
    bool melee_down = focus->melee_cd > 12 || focus->melee_windup > 0;
    bool killshot = focus->hp <= std::max(40.0, mel.damage + 8);
    // Hugging a repeater bot loses: their blade connects for 32 while we eat a second enemy for free.
    // Step in only to finish, to pierce a shield, or when the target cannot swing back.
    if (style == 0) commit = crowded <= 1 && (!scared || killshot || stagger_free);
    if (style == 1)
      commit = crowded <= 1 && (pierce_need || stagger_free || killshot || (melee_down && d < 6.5 && focus->hp + 40 < me.hp));
    if (style == 2) commit = killshot || (stagger_free && d < mel.range + 1.0 && crowded <= 1);
    if (scared && !killshot && !stagger_free) commit = false;
    if (alone && foes_n >= 2 && !killshot && !stagger_free) commit = false;
    if (me.melee == "pilebunker") commit = focus->stagger >= 8 || (killshot && d < 3.0 && crowded <= 1);
    // A laser already kills a wounded target in two or three beams. Diving in just to lance
// them walks into the blade that was never going to reach us.
    if (me.weapon == "laser" || me.weapon == "cannon") {
      bool ranged_enough = focus->hp <= wep.damage * 3.0;
      double reach = mel.range + (me.melee == "lance" ? 1.5 : 0.3);
      commit = !ranged_enough && d <= reach && crowded <= 1 && (stagger_free || pierce_need || d < 2.8);
      if (d < 2.8 && crowded <= 1 && focus->hp <= mel.damage + 6 && focus->melee_cd > 8) commit = true;
      if (scared && focus->hp > mel.damage) commit = false;
    }
  }

  double desired_range() const {
    if (!focus) return 8;
    if (commit && me.melee == "lance") return 4.6;
    if (commit && mel.range > 0) return std::max(1.7, mel.range * 0.72);
    if (me.weapon == "laser") return scared ? 16.0 : 13.2;
    if (me.weapon == "cannon") return 9.2;
    if (style == 0) return 3.3;
    // Heavy repeater is the anchor: shoot from outside a blade step, step in only on commit.
    if (me.chassis == "heavy" && me.weapon == "repeater") return 8.2;
    if (style == 1) return 7.4;
    return 9.5;
  }

  V fight_goal() const {
    if (!focus) return {0, 0};
    double desired = desired_range();
    if (scared) desired = std::max(desired, 12.0);
    if (foes.size() == 1 && !scared && me.weapon != "laser") desired = std::max(1.4, desired - 1.2);
    // If they are already running at us, the orbit point at 13 is where we collide.
    if (me.weapon == "laser" && focus) {
      V toward = norm(me.p - focus->p);
      double approach = focus->v.dot(toward);
      if (approach > 0.04) desired = std::min(18.0, desired + approach * 22.0);
    }
    V rel = me.p - focus->p;
    if (rel.len() < 0.2) rel = V{1, 0};
    bool clockwise = (me.seat % 2 == 0) ^ (orbit_flip != 0);
    V tang = clockwise ? V{rel.y, -rel.x} : V{-rel.y, rel.x};
    double side = std::clamp(desired * 0.55, 1.6, 4.0);
    if (me.melee_windup > 0) side = 0.2;
    V dir = norm(norm(rel) * desired + norm(tang) * side);
    V goal = focus->p + dir * desired;
    // A laser or cannon that is about to fire is dodged sideways, not by backing along the beam.
    for (const Unit *e : foes) {
      if (e->windup <= 0 || e->windup > 2) continue;
      if (e->weapon != "laser" && e->weapon != "cannon") continue;
      V beam = norm(e->aim);
      if (beam.len() < 0.5) continue;
      double t = hit_time(e->p, beam * (e->weapon == "cannon" ? 3.0 : 10.0), me.p, me.radius + 0.55);
      if (t < 0 || t > 6) continue;
      if (cover_between(w.cover, e->p, me.p, 0.15)) continue;
      V side{-beam.y, beam.x};
      if (side.dot(tang) < 0) side = side * -1;
      goal = me.p + side * 4.2;
      break;
    }
    // Slide the anchor point away from any second body so we are not the middle of a mosh.
    for (const Unit *e : foes) {
      if (e == focus) continue;
      double d = (e->p - me.p).len();
      V away = norm(me.p - e->p);
      if (away.len() < 0.5) away = norm(tang);
      double w = 0;
      if (me.weapon == "laser") {
        // Keep a second gun off the kite without dropping the shared focus.
        if (d > 11) continue;
        w = (11.0 - d) * 0.85;
        if (e->weapon == "repeater" || e->weapon == "laser" || e->module == "missile" || e->weapon == "shotgun")
          w *= 1.45;
      } else if (d < 9) {
        w = (9.0 - d) * 0.45;
      }
      goal = goal + away * w;
    }
    return goal;
  }

  bool i_claim_pack(const Pack &pack) const {
    double my_d = (pack.p - me.p).len();
    double my_need = pack.kind == "repair" ? (me.max_hp - me.hp) / me.max_hp : (70.0 - me.barrier) / 70.0;
    if (ally && !ally->out) {
      double ad = (pack.p - ally->p).len();
      double an = pack.kind == "repair" ? (ally->max_hp - ally->hp) / ally->max_hp : (70.0 - ally->barrier) / 70.0;
      if (an > my_need + 0.05) return false;
      if (my_need <= an + 0.05 && ad + 0.3 < my_d) return false;
    }
    return true;
  }

  V pick_goal() {
    V goal = fight_goal();
    V future = zone_half_at(w, w.tick + 50);
    const Pack *best = nullptr;
    double best_s = 0.8;
    for (const Pack &pack : w.packs) {
      if (!pack.ready) continue;
      if (!in_zone(pack.p, future, me.radius + 0.4) && w.tick > w.zone_start - 80) continue;
      if (!i_claim_pack(pack)) continue;
      double d = (pack.p - me.p).len();
      if (d > 13) continue;
      double need = pack.kind == "repair" ? (me.max_hp - me.hp) : (70.0 - me.barrier);
      if (pack.kind == "repair" && need < 40 && me.hp / me.max_hp > 0.82) {
        // Deny only when an enemy is hurt and we are closer.
        bool deny = false;
        for (const Unit *e : foes)
          if (e->max_hp - e->hp > 50 && (e->p - pack.p).len() > d - 1) deny = true;
        if (!deny) continue;
      }
      if (pack.kind == "shield" && me.barrier > 25 && me.hp / me.max_hp > 0.7) continue;
      double value = (pack.kind == "repair" ? need / 90.0 : need / 70.0) - d * 0.03;
      if (scared && pack.kind == "repair") value += 0.4;
      if (value > best_s) {
        best_s = value;
        best = &pack;
      }
    }
    if (best && !(focus && focus->hp < 40 && (focus->p - me.p).len() < 6)) goal = best->p;
    if (scared && ally && !ally->out && me.hp / me.max_hp < 0.28) goal = ally->p * 0.65 + goal * 0.35;
    // Do not orbit the map edge at full health while the anchor is the one getting hit.
    if (me.weapon == "laser" && ally && !ally->out) {
      double ar = ally->hp / std::max(1.0, ally->max_hp);
      double mr = me.hp / std::max(1.0, me.max_hp);
      if (ar + 0.18 < mr && (me.p - ally->p).len() > 9.5) goal = ally->p * 0.62 + goal * 0.38;
    }
    V margin_zone = zone_half_at(w, w.tick + (w.tick > w.zone_start ? 30 : 0));
    goal = clamp_zone(goal, margin_zone, me.radius + 0.7);
    // Corners are a kill box: bodies plug the only exit and every shot lands.
    double wall_x = w.arena_hw - me.radius - std::abs(me.p.x);
    double wall_y = w.arena_hh - me.radius - std::abs(me.p.y);
    if (wall_x < 3.2 && wall_y < 3.2) goal = goal * 0.25 + V{0, 0};
    goal.x = std::clamp(goal.x, -w.arena_hw + me.radius, w.arena_hw - me.radius);
    goal.y = std::clamp(goal.y, -w.arena_hh + me.radius, w.arena_hh - me.radius);
    return goal;
  }

  V simulate(V pos, V delta) const {
    auto axis = [&](V p, V d) {
      double travel = std::max(std::abs(d.x), std::abs(d.y));
      if (travel < 1e-8) return p;
      double collision = 2;
      for (const Rect &c : w.cover) collision = std::min(collision, rect_entry(p, d, c, me.radius));
      for (const Unit &o : w.units) {
        if (o.seat == me.seat || o.out) continue;
        V off = p - o.p;
        double c = off.dot(off) - std::pow(me.radius + o.radius, 2);
        if (c < 0) {
          collision = 0;
          continue;
        }
        double a = d.dot(d), b = off.dot(d);
        if (a == 0 || b >= 0) continue;
        double disc = b * b - a * c;
        if (disc < 0) continue;
        double entry = (-b - std::sqrt(disc)) / a;
        if (entry <= 1) collision = std::min(collision, entry);
      }
      double fraction = collision <= 1 ? std::max(0.0, collision - 0.04) : 1;
      return p + d * fraction;
    };
    pos = axis(pos, {delta.x, 0});
    pos = axis(pos, {0, delta.y});
    pos.x = std::clamp(pos.x, -w.arena_hw + me.radius, w.arena_hw - me.radius);
    pos.y = std::clamp(pos.y, -w.arena_hh + me.radius, w.arena_hh - me.radius);
    return pos;
  }

  double shot_weight(const Shot &s) const {
    if (s.kind == "cannon") return 9;
    if (s.kind == "hook") return 7;
    if (s.kind == "missile") return 5;
    if (s.kind == "laser") return 6;
    if (s.kind == "shotgun") return 2.2;
    return 2.4;
  }

  double danger_at(V pos, V vel) const {
    double pen = 0;
    for (const Shot &s : w.shots) {
      if (s.kind == "slowfield" || s.kind == "grenade") {
        // Lobbed fields sit on their landing point while ttl counts down. Leave the circle.
        if (s.owner >= 0 && s.owner < static_cast<int>(w.units.size()) && w.units[s.owner].team != me.team) {
          double d = (pos - s.p).len();
          if (d < s.radius + 0.8) pen += 4.0 + (s.radius - d);
        }
        continue;
      }
      if (s.owner < 0 || s.owner >= static_cast<int>(w.units.size())) continue;
      if (w.units[s.owner].team == me.team) continue;
      V rel = s.v - vel;
      double rad = me.radius + s.radius + 0.08;
      double t = hit_time(s.p, rel, pos, rad);
      if (t < 0 || t > s.ttl + 0.2) continue;
      if (cover_between(w.cover, s.p, s.p + s.v * std::max(0.1, t), s.radius)) continue;
      bool blocked = false;
      if (shielding && s.kind != "pulseblade") {
        V hit = s.p + s.v * t;
        V off = hit - pos;
        if (off.len() > 0.05 && norm(off).dot(norm(shield_aim)) >= 0.35) blocked = true;
      }
      double mag = (9.0 - std::min(t, 9.0)) * shot_weight(s);
      if (blocked) mag *= 0.2;
      pen += mag;
    }
    // Armed hitscan / fast gun still on the rail.
    for (const Unit *e : foes) {
      if (e->windup <= 0) continue;
      if (e->weapon != "laser" && e->weapon != "cannon") continue;
      V dir = norm(e->aim);
      if (dir.len() < 0.5) continue;
      V rel = dir * (e->weapon == "cannon" ? 3.0 : 8.0) - vel;
      double t = hit_time(e->p, rel, pos, me.radius + 0.35);
      if (t < 0 || t > 8) continue;
      if (cover_between(w.cover, e->p, pos, 0.15)) continue;
      double mag = (10.0 - t) * (e->weapon == "cannon" ? 6.5 : 5.0);
      if (shielding) mag *= 0.25;
      pen += mag;
    }
    for (const Field &f : w.fields) {
      if (f.team == me.team) continue;
      double d = (pos - f.p).len();
      if (d < f.radius + 0.2) pen += 2.2 + (f.radius - d);
    }
    return pen;
  }

  V choose_move(V goal, bool &do_boost) {
    double walk = me.speed * (me.slow > 0 ? w.slow_mul : 1.0);
    if (me.windup > 0) walk *= charge_move;
    bool can_boost = ready(me.boost_cd) && me.pull <= 0 && me.stagger <= 1 && me.energy >= boost.energy + reserve &&
                     boost.speed > 0 && !(commit && me.melee == "lance");
    // A lance lunge replaces the dash; spending both wastes the dash.
    if (me.melee_windup > 0 && me.melee == "lance") can_boost = false;
    double gap = (goal - me.p).len();
    bool squeezed = false;
    if (me.weapon == "laser") {
      if (focus) {
        double d = (focus->p - me.p).len();
        double approach = focus->v.dot(norm(me.p - focus->p));
        if (d < 9.0 && approach > 0.02) squeezed = true;
      }
      // Dash ignores slow. A field plus a body inside 11 is how the kite gets ground down.
      if (me.slow > 0) {
        for (const Unit *e : foes)
          if ((e->p - me.p).len() < 11) squeezed = true;
      }
    }
    bool outside = !in_zone(me.p, zone_half_at(w, w.tick), me.radius + 0.5);
    bool urgent = danger_at(me.p, {0, 0}) > 8 || scared || squeezed || outside;

    std::vector<V> dirs;
    dirs.push_back({0, 0});
    for (int i = 0; i < 16; ++i) {
      double a = i * 3.14159265358979323846 / 8.0;
      dirs.push_back({std::cos(a), std::sin(a)});
      if (i % 2 == 0) dirs.push_back({std::cos(a) * 0.45, std::sin(a) * 0.45});
    }
    dirs.push_back(norm(goal - me.p));
    dirs.push_back(norm(goal - me.p) * 0.45);
    if (focus) {
      V rel = focus->p - me.p;
      V side{-rel.y, rel.x};
      dirs.push_back(norm(side));
      dirs.push_back(norm(side) * -1);
      dirs.push_back(norm(rel * -1));
    }
    if (last_move.len() > 0.2) dirs.push_back(norm(last_move));

    double best = -1e300;
    V best_dir{};
    bool best_boost = false;
    auto consider = [&](V dir, bool boosting) {
      dir = clamp_len(dir, 1);
      double spd = boosting ? boost.speed : walk;
      if (me.pull > 0) spd = 0;
      V pos = me.p;
      V vel = dir * spd;
      double s = 0;
      V zone_now = zone_half_at(w, w.tick);
      for (int t = 0; t < 3; ++t) {
        pos = simulate(pos, vel);
        if (!in_zone(pos, zone_now, me.radius + 0.15)) s -= 48 + 16 * t;
        for (const Field &f : w.fields)
          if (f.team != me.team && (pos - f.p).len() < f.radius) s -= 1.5;
      }
      V to_goal = goal - me.p;
      double progressed = vel.dot(norm(to_goal)) * 3.0;
      if (to_goal.len() < 0.45) progressed = -vel.len() * 0.4;
      s += progressed * 1.15;
      s -= danger_at(me.p, vel) ;
      s -= danger_at(pos, vel) * 0.85;
      if (ally && !ally->out) {
        double gap = me.weapon == "laser" ? 3.6 : 2.15;
        double d = (pos - ally->p).len();
        if (d < gap) s -= (gap - d) * 3.2;
      }
      if (focus) {
        double nd = (pos - focus->p).len();
        double want = desired_range();
        s -= std::abs(nd - want) * 0.85;
        if (!commit && nd < want - 0.8) s -= (want - nd) * 1.4;
        bool visible = !cover_between(w.cover, pos, focus->p, wep.laser ? wep.width * 0.5 : std::max(0.08, wep.radius));
        if (visible) s += 1.35;
        if (focus->windup > 0 && (focus->weapon == "laser" || focus->weapon == "cannon")) {
          bool hidden = cover_between(w.cover, focus->p, pos, 0.2);
          if (hidden && !shielding) s += 5.5;
          if (!hidden && !shielding) s -= 1.5;
        }
      }
      if (dir.len() > 0.2 && (pos - me.p).len() < 0.08) s -= 4.0;
      for (const Unit *e : foes) {
        double d = (pos - e->p).len();
        double tr = e == focus && commit ? mel.range * 0.85 : threat_radius(*e);
        bool swinging = e->melee_cd <= 6 || e->melee_windup > 0;
        if (d < tr) s -= (tr - d) * (swinging ? 3.2 : (e == focus ? 0.7 : 1.8));
      }
      // Keep a little wall clearance so a strafe does not glue us to the border.
      double wall_x = w.arena_hw - me.radius - std::abs(pos.x);
      double wall_y = w.arena_hh - me.radius - std::abs(pos.y);
      if (wall_x < 1.4) s -= (1.4 - wall_x) * 4.0;
      if (wall_y < 1.4) s -= (1.4 - wall_y) * 4.0;
      if (wall_x < 3.0 && wall_y < 3.0) s -= (3.0 - wall_x + 3.0 - wall_y) * 1.6;
      if (last_move.len() > 0.2 && dir.len() > 0.2) s += norm(last_move).dot(norm(dir)) * 0.25;
      if (boosting) {
        double pen = gap > 4.0 ? 0.45 : 2.6;
        if (urgent) pen = 0.15;
        if (style == 2 && focus && (focus->p - me.p).len() < desired_range() + 1.0 && !scared) pen += 1.2;
        s -= pen;
      }
      if (s > best) {
        best = s;
        best_dir = dir;
        best_boost = boosting;
      }
    };
    consider({0, 0}, false);
    for (V d : dirs) consider(d, false);
    if (can_boost)
      for (V d : dirs)
        if (d.len() > 0.3) consider(norm(d), true);
    do_boost = best_boost;
    return best_dir;
  }

  V foe_future(const Unit &e, int ticks) const {
    int frozen = std::max(0, e.stagger - 1);
    int moving = std::max(0, ticks - frozen);
    V vel = e.v;
    if (e.dash <= 0) vel = e.v;
    if (e.dash > 0 && ticks > e.dash) {
      // Dash velocity dies off; blend back toward a short walk.
      vel = e.v * (double(std::min(ticks, e.dash)) / std::max(1, ticks));
    }
    return e.p + vel * double(moving) * 0.85;
  }

  V me_future(V move, bool boosting, int ticks, V forced_dir, bool along_dir) const {
    V pos = me.p;
    double walk = me.speed * (me.slow > 0 ? w.slow_mul : 1.0);
    for (int t = 0; t < ticks; ++t) {
      V step;
      if (along_dir) step = forced_dir * (me.melee == "lance" ? mel.lunge : walk);
      else if (boosting && t < boost.duration) step = norm(move.len() > 0.05 ? move : forced_dir) * boost.speed;
      else step = move * walk;
      if (me.pull > 0) step = {0, 0};
      pos = simulate(pos, step);
    }
    return pos;
  }

  bool melee_hits(const Unit &e, V move, bool boosting, V &aim) const {
    if (!ready(me.melee_cd) || me.melee_windup > 0 || me.windup > 0) return false;
    if (mel.energy > me.energy - reserve) return false;
    int W = std::max(1, mel.windup);
    // Swing lands W ticks after the start tick. See engine control order.
    if (me.melee == "pilebunker" && e.stagger > 0 && e.stagger < W + 2) return false;
    V future_e = foe_future(e, W);
    bool lance = me.melee == "lance";
    V dir = norm(future_e - me.p);
    if (dir.len() < 0.5) dir = norm(e.aim.len() > 0 ? e.p - me.p : V{1, 0});
    V future_me = me_future(move, boosting && !lance, W, dir, lance);
    // Re-aim once with the updated intercept.
    dir = norm(future_e - (lance ? me.p : future_me));
    if (lance) future_me = me_future(move, false, W, dir, true);
    double d = (future_e - future_me).len();
    double slack = e.v.len() > 0.25 ? 0.88 : 0.96;
    if (d > mel.range * slack) return false;
    if (cover_between(w.cover, future_me, future_e, 0)) return false;
    if (!mel.pierce && shield_faces(e, future_me)) return false;
    aim = dir.len() > 0.5 ? future_e - me.p : e.p - me.p;
    return true;
  }

  // `point` is where the enemy will be. Leading must be tested against that point, not against
// where they stand now, or a correct lead looks like a miss and the shot is held.
  bool shot_clear_to(V point, double target_r, double pad, double max_range) const {
    V d = point - me.p;
    double dist = d.len();
    if (dist < 0.05) return true;
    if (dist > max_range + target_r) return false;
    double stop = std::max(0.12, dist - target_r);
    V end = me.p + d * (stop / dist);
    return !cover_between(w.cover, me.p, end, pad);
  }

  V lead_at(const Unit &e, double shot_speed, int ttl) const {
    V rel = e.p - me.p;
    double t = rel.len() / std::max(0.05, shot_speed);
    for (int i = 0; i < 4; ++i) {
      V pred = foe_future(e, static_cast<int>(std::ceil(t)));
      rel = pred - me.p;
      t = rel.len() / std::max(0.05, shot_speed);
    }
    if (ttl > 0) t = std::min(t, double(ttl));
    return foe_future(e, static_cast<int>(std::ceil(t))) - me.p;
  }

  bool should_shield() {
    if (me.module != "shield" || !ready(me.module_cd)) return false;
    if (mod.energy > me.energy) return false;
    if (me.shield > 8) return false;
    const Unit *threat = nullptr;
    double best = 0;
    auto consider = [&](const Unit &e, double weight) {
      if (weight > best) {
        best = weight;
        threat = &e;
      }
    };
    for (const Unit *e : foes) {
      if (e->windup <= 0) continue;
      if (e->weapon != "laser" && e->weapon != "cannon") continue;
      V dir = norm(e->aim);
      if (dir.len() < 0.5) continue;
      double t = hit_time(e->p, dir * (e->weapon == "cannon" ? 3.0 : 12.0), me.p, me.radius + 0.45);
      if (t < 0 || t > 10) continue;
      if (cover_between(w.cover, e->p, me.p, 0.1)) continue;
      consider(*e, e->weapon == "cannon" ? 5 : 4);
    }
    for (const Shot &s : w.shots) {
      if (s.owner < 0 || s.owner >= static_cast<int>(w.units.size())) continue;
      if (w.units[s.owner].team == me.team) continue;
      if (s.kind == "slowfield" || s.kind == "shotgun" || s.kind == "repeater") continue;
      double t = hit_time(s.p, s.v, me.p, me.radius + s.radius + 0.1);
      if (t < 0 || t > 7 || t > s.ttl) continue;
      if (cover_between(w.cover, s.p, me.p, s.radius)) continue;
      consider(w.units[s.owner], shot_weight(s));
    }
    // A repeater at critical health is worth a shield too.
    if (me.hp < me.max_hp * 0.28) {
      for (const Shot &s : w.shots) {
        if (s.owner < 0 || w.units[s.owner].team == me.team) continue;
        double t = hit_time(s.p, s.v, me.p, me.radius + s.radius);
        if (t >= 0 && t < 5 && t <= s.ttl) consider(w.units[s.owner], 3);
      }
    }
    if (!threat || best < 3) return false;
    shield_aim = threat->p - me.p;
    if (shield_aim.len() < 0.2) shield_aim = me.aim.len() > 0.2 ? me.aim : V{1, 0};
    return true;
  }

  void set_reserve() {
    reserve = 0;
    if (me.module != "shield" || me.module_cd > 6) return;
    bool heavy = false;
    for (const Unit *e : foes) {
      if (e->weapon != "laser" && e->weapon != "cannon") continue;
      if (e->windup > 0 || e->weapon_cd <= 8) heavy = true;
    }
    if (heavy && me.energy >= mod.energy) reserve = mod.energy;
  }

  J act(J &mem) {
    if (mem.is_object()) {
      stuck = mem.contains("stuck") ? inum(mem.at("stuck")) : 0;
      orbit_flip = mem.contains("flip") ? inum(mem.at("flip")) : 0;
      if (mem.contains("mx")) last_move = {num(mem.at("mx")), num(mem.at("my"))};
    }
    if (me.out || me.stagger >= 2) {
      mem = J::object{};
      mem["stuck"] = stuck;
      return J::object{};
    }
    choose_focus();
    classify();
    set_reserve();
    shielding = should_shield();
    if (shielding) reserve = std::max(reserve, mod.energy);

    V goal = pick_goal();
    // If we already started a swing, finish the step by walking into the target.
    if (me.melee_windup > 0 && focus && me.melee != "lance" && me.melee != "baton") {
      // Stay on the ring of the swing. Walking into their centre is how four mechs lock together.
      double keep = std::max(1.6, mel.range * 0.7);
      goal = focus->p + norm(me.p - focus->p) * keep;
    }

    bool do_boost = false;
    V move = choose_move(goal, do_boost);
    if (do_boost && me.energy < boost.energy + (shielding ? mod.energy : 0)) do_boost = false;

    V aim = focus ? focus->p - me.p : V{1, 0};
    bool do_melee = false;
    const Unit *melee_target = nullptr;
    auto swing_ok = [&](const Unit &e) {
      int close = 0;
      for (const Unit *o : foes)
        if ((o->p - me.p).len() < 4.6) ++close;
      bool killshot = e.hp <= std::max(42.0, mel.damage + 6);
      bool safe = e.stagger > 0 || e.melee_cd > 14 || killshot;
      if (me.melee == "pilebunker" && e.stagger > 0 && e.stagger < 8) return false;
      // Baton is a drain, not a gap-closer. Swing only when they are already in the arc.
      if (me.melee == "baton") {
        if (e.melee_windup > 0 && (e.melee == "pulseblade" || e.melee == "pilebunker" || e.melee == "lance"))
          return false;
        return close <= 2;
      }
      return safe && (close <= 1 || killshot || e.stagger >= 4);
    };
    if (focus && swing_ok(*focus) && melee_hits(*focus, move, do_boost, aim)) {
      do_melee = true;
      melee_target = focus;
    } else {
      for (const Unit *e : foes) {
        V a;
        if (!swing_ok(*e) || !melee_hits(*e, move, do_boost, a)) continue;
        if (!melee_target || e->hp < melee_target->hp) {
          melee_target = e;
          aim = a;
        }
      }
      if (melee_target) do_melee = true;
    }
    if (do_melee && do_boost && me.melee == "lance") do_boost = false;
    // Boosting through a point-blank target makes the swing whiff. Re-check.
    if (do_melee && do_boost && melee_target) {
      V a2;
      if (!melee_hits(*melee_target, move, true, a2)) do_boost = false;
      else aim = a2;
    }

    bool do_fire = false;
    if (!do_melee && focus && me.windup <= 0 && me.melee_windup <= 0 && ready(me.weapon_cd) &&
        wep.energy <= me.energy - reserve) {
      bool shielded = shield_faces(*focus, me.p) && !wep.pierce;
      int shield_left = focus->shield;
      V lead = wep.laser ? (foe_future(*focus, std::max(1, wep.windup)) - me.p) : lead_at(*focus, std::max(0.2, wep.speed), wep.ttl);
      double pad = wep.laser ? wep.width * 0.5 : std::max(0.05, wep.radius);
      double reach = wep.laser ? wep.range : wep.speed * std::max(1, wep.ttl);
      bool clear = shot_clear_to(me.p + lead, focus->radius, pad, reach);
      if (wep.laser || me.weapon == "cannon") {
        // Do not spend the windup into a shield that will still be up.
        if (shielded && shield_left > wep.windup + 2) clear = false;
      } else if (shielded && shield_left > 4) {
        clear = false;
      }
      if (me.weapon == "shotgun") {
        double d = (focus->p - me.p).len();
        if (d > 5.6) clear = false;
      }
      if (clear) {
        do_fire = true;
        aim = lead;
      } else {
        // A different enemy may be exposed even when the focus is behind cover.
        for (const Unit *e : foes) {
          if (e == focus) continue;
          if (shield_faces(*e, me.p) && !wep.pierce && e->shield > 4) continue;
          V lead2 = wep.laser ? (foe_future(*e, std::max(1, wep.windup)) - me.p) : lead_at(*e, std::max(0.2, wep.speed), wep.ttl);
          if (shot_clear_to(me.p + lead2, e->radius, pad, reach)) {
            do_fire = true;
            aim = lead2;
            break;
          }
        }
      }
    }

    bool do_act = false;
    V target = focus ? focus->p : V{0, 0};
    double energy_left = me.energy - reserve;
    if (do_melee) energy_left -= mel.energy;
    else if (do_fire) energy_left -= wep.energy;
    if (do_boost) energy_left -= boost.energy;
    if (!shielding && focus && ready(me.module_cd) && energy_left >= mod.energy && me.module != "none" && me.module != "shield") {
      double d = (focus->p - me.p).len();
      if (me.module == "missile" && d < 16 && d > 2.2) {
        V lead = lead_at(*focus, std::max(0.2, mod.speed), 40);
        if (!shield_faces(*focus, me.p) && lead.dot(focus->p - me.p) > 0) {
          do_act = true;
          aim = lead;
        }
      } else if (me.module == "hook" && d > 3.2 && d < mod.range - 0.4 && !shield_faces(*focus, me.p)) {
        V lead = lead_at(*focus, std::max(0.2, mod.speed), 19);
        if (!cover_between(w.cover, me.p, me.p + lead, mod.radius)) {
          do_act = true;
          aim = lead;
        }
      } else if (me.module == "slowfield") {
        int flight = std::max(1, mod.flight);
        V land = foe_future(*focus, flight);
        bool chasing = focus->v.dot(me.p - focus->p) > 0.03;
        if (chasing) land = land * 0.65 + me.p * 0.35;
        if ((land - me.p).len() < 2.4) land = me.p + norm(focus->p - me.p) * std::min(mod.range - 0.5, std::max(3.0, d));
        land = clamp_zone(land, {w.arena_hw, w.arena_hh}, 0.2);
        land.x = std::clamp(land.x, -w.arena_hw, w.arena_hw);
        land.y = std::clamp(land.y, -w.arena_hh, w.arena_hh);
        int caught = 0;
        for (const Unit *e : foes)
          if ((e->p - land).len() < (mod.radius > 0.4 ? mod.radius : 2.6) + 0.8) ++caught;
        bool ally_safe = !(ally && !ally->out && (land - ally->p).len() < (mod.radius > 0.4 ? mod.radius : 2.6) + 1.1);
        bool self_safe = (land - me.p).len() > 2.2;
        bool worth = chasing || caught >= 2 || focus->chassis == "heavy" || focus->weapon == "shotgun" ||
                     focus->melee == "pulseblade" || focus->melee == "pilebunker" || d < 10.5 || focus->hp < 240;
        if (ally_safe && self_safe && worth && (land - me.p).len() <= mod.range - 0.2 && d <= mod.range + 1.0 &&
            energy_left >= mod.energy) {
          do_act = true;
          target = land;
        }
      }
    }
    if (shielding) {
      do_act = true;
      aim = shield_aim;
      // Firing a different direction would turn the shield away from the shell.
      if (do_fire && focus) {
        V to_f = norm(focus->p - me.p);
        if (norm(aim).dot(to_f) < 0.82) do_fire = false;
      }
      if (do_melee && melee_target) {
        V to_m = norm(melee_target->p - me.p);
        if (norm(shield_aim).dot(to_m) < 0.75) do_melee = false;
      }
    }

    if (aim.len() < 1e-6) aim = {1, 0};

    double moved = 0;
    if (mem.is_object() && mem.contains("x")) {
      V prev{num(mem.at("x")), num(mem.at("y"))};
      moved = (me.p - prev).len();
    }
    if (move.len() > 0.25 && moved < 0.06 && w.turn > 1) ++stuck;
    else stuck = std::max(0, stuck - 1);
    if (stuck >= 4) orbit_flip = (orbit_flip + 1) % 2, stuck = 0;

    J out = J::object{};
    out["move"] = J::array{move.x, move.y};
    out["aim"] = J::array{aim.x, aim.y};
    out["fire"] = do_fire;
    out["melee"] = do_melee;
    out["boost"] = do_boost;
    out["activate"] = do_act;
    if (do_act && me.module == "slowfield") out["target"] = J::array{target.x, target.y};

    mem = J::object{};
    mem["x"] = me.p.x;
    mem["y"] = me.p.y;
    mem["mx"] = move.x;
    mem["my"] = move.y;
    mem["stuck"] = stuck;
    mem["flip"] = orbit_flip;
    return out;
  }
};

World parse_world(const J &obs) {
  World w;
  w.seat = inum(obs.at("seat"));
  w.tick = inum(obs.at("tick"));
  w.turn = inum(obs.at("turn"));
  w.seed = inum(obs.at("seed"));
  w.rules = &obs.at("rules");
  const J &stage = w.rules->at("stage");
  w.arena_hw = num(stage.at("width")) / 2.0;
  w.arena_hh = num(stage.at("height")) / 2.0;
  if (stage.contains("cover")) {
    for (const J &c : stage.at("cover").as_array())
      w.cover.push_back(Rect{{num(c.at("x")), num(c.at("y"))}, {num(c.at("width")) / 2.0, num(c.at("height")) / 2.0}});
  }
  if (obs.contains("zone")) {
    w.zone_hw = num(obs.at("zone").at("half_width"));
    w.zone_hh = num(obs.at("zone").at("half_height"));
  } else {
    w.zone_hw = w.arena_hw;
    w.zone_hh = w.arena_hh;
  }
  if (w.rules->contains("zone")) {
    const J &z = w.rules->at("zone");
    w.zone_start = inum(z.at("start_tick"));
    w.zone_end = inum(z.at("end_tick"));
    w.zone_final = {num(z.at("width")) / 2.0, num(z.at("height")) / 2.0};
  }
  if (w.rules->at("parts").at("module").contains("slowfield"))
    w.slow_mul = num(w.rules->at("parts").at("module").at("slowfield").at("speed_multiplier"));
  for (const J &p : obs.at("players").as_array()) w.units.push_back(parse_unit(p, *w.rules));
  auto shot_spec = [&](const Unit &owner, const std::string &kind) {
    const char *cat = (kind == "hook" || kind == "missile") ? "module" : "weapon";
    std::string name = cat == std::string("module") ? owner.module : owner.weapon;
    if (kind == "shotgun" || kind == "repeater" || kind == "cannon" || kind == "laser") name = kind == owner.weapon ? owner.weapon : kind;
    return read_spec(*w.rules, cat, name == kind ? name : owner.weapon);
  };
  if (obs.contains("shots")) {
    for (const J &s : obs.at("shots").as_array()) {
      Shot sh;
      sh.p = {num(s.at("x")), num(s.at("y"))};
      sh.v = {num(s.at("vx")), num(s.at("vy"))};
      sh.owner = inum(s.at("owner"));
      sh.ttl = inum(s.at("ttl"));
      sh.kind = s.at("kind").as_string();
      if (sh.owner >= 0 && sh.owner < static_cast<int>(w.units.size())) {
        Spec sp = shot_spec(w.units[sh.owner], sh.kind);
        sh.radius = sp.radius > 0 ? sp.radius : 0.15;
        sh.damage = sp.damage;
        sh.impact = sp.impact;
        if (sh.kind == "slowfield") sh.radius = sp.radius > 0 ? sp.radius : 2.6;
      }
      w.shots.push_back(sh);
    }
  }
  if (obs.contains("fields")) {
    for (const J &f : obs.at("fields").as_array()) {
      Field fd;
      fd.p = {num(f.at("x")), num(f.at("y"))};
      fd.radius = num(f.at("radius"));
      fd.team = inum(f.at("team"));
      fd.ttl = inum(f.at("ttl"));
      w.fields.push_back(fd);
    }
  }
  if (obs.contains("pickups")) {
    for (const J &p : obs.at("pickups").as_array()) {
      Pack pk;
      pk.p = {num(p.at("x")), num(p.at("y"))};
      pk.kind = p.at("kind").as_string();
      pk.ready = p.at("ready").as_bool();
      w.packs.push_back(pk);
    }
  }
  return w;
}

J think(const J &obs, J &mem) {
  Brain b;
  b.w = parse_world(obs);
  for (const Unit &u : b.w.units) {
    if (u.seat == b.w.seat) b.me = u;
  }
  // parse_world stored units by value; ally/focus pointers must refer to b.w.units, and me is a copy.
  for (Unit &u : b.w.units) {
    if (u.seat == b.me.seat) continue;
    if (u.team == b.me.team) {
      if (!u.out) b.ally = &u;
    } else if (!u.out) {
      b.foes.push_back(&u);
    }
  }
  // Recompute me from the stored unit so speed/radius match.
  for (const Unit &u : b.w.units)
    if (u.seat == b.w.seat) b.me = u;
  b.wep = read_spec(*b.w.rules, "weapon", b.me.weapon);
  b.mel = read_spec(*b.w.rules, "melee", b.me.melee);
  b.mod = read_spec(*b.w.rules, "module", b.me.module);
  b.boost = read_spec(*b.w.rules, "booster", b.me.booster);
  if (b.me.weapon == "laser") {
    b.wep.laser = true;
    b.wep.range = num(b.w.rules->at("parts").at("weapon").at("laser").at("range"));
    b.wep.speed = 30;
  }
  if (b.me.weapon == "shotgun") b.wep.range = b.wep.speed * std::max(1, b.wep.ttl);
  const J &ch = b.w.rules->at("parts").at("chassis").at(b.me.chassis);
  if (ch.contains("charge_move")) b.charge_move = num(ch.at("charge_move"));
  if (b.me.module == "shield") b.mod.energy = num(b.w.rules->at("parts").at("module").at("shield").at("energy"));
  return b.act(mem);
}

}  // namespace

int main() {
  return me_step_worker::run([](const J &obs, J &memory) {
    try {
      J order = think(obs, memory);
      return std::make_pair(order, memory);
    } catch (const std::exception &) {
      return std::make_pair(J(J::object{}), memory);
    }
  });
}
