#pragma once
#include "mech_geom.hpp"
#include <array>
#include <string>
#include <vector>

namespace mech_ai {

struct WeaponSpec {
  std::string name;
  double damage = 0, impact = 0, speed = 0, radius = 0, range = 0, width = 0, energy = 0;
  int ttl = 0, windup = 0, cooldown = 0;
};

struct MeleeSpec {
  std::string name;
  double damage = 0, impact = 0, range = 0, arc_cos = 0.7071, energy = 0, lunge_speed = 0, stagger_mult = 1.25;
  int windup = 0, cooldown = 0;
  bool pierce_shield = false;
  double drain = 0;
  int drain_ticks = 0;
};

struct ModuleSpec {
  std::string name;
  double energy = 0, speed = 0, radius = 0, range = 0, arc_cos = 0.45, damage = 0, impact = 0, steer = 0, lock_range = 0, pull_speed = 0;
  double speed_mult = 0.55, burn_dmg = 0.6;
  int cooldown = 0, ttl = 0, duration = 0, flight_ticks = 0, pull_ticks = 0, linger_ticks = 0;
};

struct BoosterSpec {
  std::string name;
  double energy = 0, speed = 0;
  int duration = 0, cooldown = 0;
};

struct Mech {
  int seat = 0, team = 0;
  Vec2 pos, vel, aim;
  double hp = 0, max_hp = 0, barrier = 0, radius = 0.62, base_speed = 0.2, move_speed = 0.2, charge_move = 0.5;
  double stability = 45, strain = 0, energy = 0, capacity = 64, recharge = 1.15;
  int weapon_cd = 0, windup = 0, melee_cd = 0, melee_windup = 0, module_cd = 0;
  int shield = 0, dash = 0, pulled_by = -1, pull_ticks = 0;
  int strain_delay = 0, stagger = 0, stagger_immune = 0, boost_cd = 0, energy_delay = 0, slow = 0;
  bool out = false;
  WeaponSpec weapon;
  MeleeSpec melee;
  ModuleSpec module;
  BoosterSpec booster;
  int spare_power = 0;
  double eff_hp() const { return hp + barrier; }
};

struct ShotInfo {
  int id = 0, owner = 0, team = 0, ttl = 0;
  std::string kind;
  Vec2 pos, vel;
  double radius = 0.15, damage = 0, impact = 0;
};

struct FieldInfo {
  int id = 0, owner = 0, team = 0, ttl = 0;
  Vec2 pos;
  double radius = 2.6;
};

struct PickupInfo {
  std::string kind;
  Vec2 pos;
  bool ready = false;
  int next_tick = -1;
};

inline int j_int(const J &j, const char *k, int def = 0) {
  if (!j.contains(k) || j.at(k).is_null()) return def;
  const J &v = j.at(k);
  return v.is_int() ? v.get<int>() : int(std::round(v.as_double()));
}

inline double j_num(const J &j, const char *k, double def = 0.0) {
  if (!j.contains(k) || j.at(k).is_null()) return def;
  return j.at(k).as_double();
}

inline bool j_bool(const J &j, const char *k, bool def = false) {
  if (!j.contains(k) || j.at(k).is_null()) return def;
  return j.at(k).as_bool();
}

struct GameState {
  int turn = 0, tick = 0, my_seat = 0, my_team = 0;
  double turn_limit = 2.0;
  Vec2 half_arena{18.0, 12.0};
  Vec2 zone_half{18.0, 12.0};
  Vec2 zone_future{18.0, 12.0};
  double zone_dmg = 2.0;
  std::string map_name;
  std::vector<Rect> cover;
  std::array<Mech, 4> mechs;
  std::vector<ShotInfo> shots;
  std::vector<FieldInfo> fields;
  std::vector<PickupInfo> pickups;

  const Mech &me() const { return mechs[my_seat]; }
  const Mech &ally() const { return mechs[my_seat ^ 1]; }

  void parse(const J &obs) {
    turn = j_int(obs, "turn");
    tick = j_int(obs, "tick");
    my_seat = j_int(obs, "seat");
    turn_limit = j_num(obs, "turn_limit", 2.0);
    const J &rules = obs.at("rules");
    const J &stage = rules.at("stage");
    half_arena = {stage.at("width").as_double() * 0.5, stage.at("height").as_double() * 0.5};
    map_name = stage.value("map", std::string("map"));

    cover.clear();
    for (const J &c : stage.at("cover").as_array()) {
      cover.push_back({{c.at("x").as_double(), c.at("y").as_double()},
                       {c.at("width").as_double() * 0.5, c.at("height").as_double() * 0.5}});
    }

    if (obs.contains("zone") && !obs.at("zone").is_null()) {
      const J &z = obs.at("zone");
      zone_half = {z.at("half_width").as_double(), z.at("half_height").as_double()};
      zone_future = zone_half_at(tick + 12, rules);
      zone_dmg = j_num(rules.at("zone"), "damage_per_tick", 2.0);
    } else {
      zone_half = half_arena;
      zone_future = half_arena;
    }

    const J &parts = rules.at("parts");
    double weight_slowdown = rules.contains("impact") ? j_num(rules.at("impact"), "weight_slowdown", 0.18) : 0.18;
    double spare_rate = rules.contains("power") ? j_num(rules.at("power"), "spare_recharge", 0.08) : 0.08;
    double default_stagger_mult = rules.contains("impact") ? j_num(rules.at("impact"), "damage_multiplier", 1.25) : 1.25;

    const auto &players = obs.at("players").as_array();
    for (int i = 0; i < 4; ++i) {
      const J &p = players.at(i);
      Mech &m = mechs[i];
      m.seat = j_int(p, "seat", i);
      m.team = j_int(p, "team", i / 2);
      m.pos = {p.at("x").as_double(), p.at("y").as_double()};
      m.vel = {p.at("vx").as_double(), p.at("vy").as_double()};
      m.aim = safe_unit({p.at("dx").as_double(), p.at("dy").as_double()}, {m.team == 0 ? 1.0 : -1.0, 0.0});
      m.hp = p.at("hp").as_double();
      m.max_hp = p.at("max_hp").as_double();
      m.out = j_bool(p, "out");
      m.weapon_cd = j_int(p, "weapon_cd");
      m.windup = j_int(p, "windup");
      m.melee_cd = j_int(p, "melee_cd");
      m.melee_windup = j_int(p, "melee_windup");
      m.module_cd = j_int(p, "module_cd");
      m.shield = j_int(p, "shield");
      m.dash = j_int(p, "dash");
      m.pulled_by = j_int(p, "pulled_by", -1);
      m.pull_ticks = j_int(p, "pull_ticks");
      m.strain = j_num(p, "strain");
      m.stability = j_num(p, "stability", 45.0);
      m.strain_delay = j_int(p, "strain_delay");
      m.stagger = j_int(p, "stagger");
      m.stagger_immune = j_int(p, "stagger_immune");
      m.energy = j_num(p, "energy", 100.0);
      m.capacity = j_num(p, "capacity", 100.0);
      m.energy_delay = j_int(p, "energy_delay");
      m.boost_cd = j_int(p, "boost_cd");
      m.slow = j_int(p, "slow");
      m.barrier = j_num(p, "barrier");

      const J &lo = p.at("loadout");
      double total_mass = 0.0, total_draw = 0.0;
      for (const auto &[cat, val] : lo.as_object()) {
        const J &spec = parts.at(cat).at(val.as_string());
        total_mass += j_num(spec, "mass");
        total_draw += j_num(spec, "draw");
      }
      const J &ch = parts.at("chassis").at(lo.at("chassis").as_string());
      m.radius = ch.at("radius").as_double();
      m.base_speed = ch.at("speed").as_double();
      double load_limit = j_num(ch, "load_limit", 100.0);
      m.move_speed = m.base_speed * (1.0 - weight_slowdown * total_mass / load_limit);
      m.charge_move = j_num(ch, "charge_move", 0.5);

      const J &gen = parts.at("generator").at(lo.at("generator").as_string());
      m.spare_power = int(std::round(j_num(gen, "output", 14.0) - total_draw));
      m.recharge = j_num(gen, "recharge", 1.15) + m.spare_power * spare_rate;

      // Weapon
      std::string wname = lo.at("weapon").as_string();
      const J &ws = parts.at("weapon").at(wname);
      m.weapon.name = wname;
      m.weapon.damage = j_num(ws, "damage");
      m.weapon.impact = j_num(ws, "impact");
      m.weapon.speed = j_num(ws, "speed");
      m.weapon.radius = ws.contains("width") ? ws.at("width").as_double() * 0.5 : j_num(ws, "radius", 0.13);
      m.weapon.ttl = j_int(ws, "ttl");
      m.weapon.windup = j_int(ws, "windup");
      m.weapon.cooldown = j_int(ws, "cooldown", 16);
      m.weapon.energy = j_num(ws, "energy");
      m.weapon.width = j_num(ws, "width");
      m.weapon.range = ws.contains("range") ? ws.at("range").as_double() : m.weapon.speed * m.weapon.ttl;

      // Melee
      std::string mlname = lo.at("melee").as_string();
      const J &mls = parts.at("melee").at(mlname);
      m.melee.name = mlname;
      m.melee.damage = j_num(mls, "damage");
      m.melee.impact = j_num(mls, "impact");
      m.melee.range = j_num(mls, "range", 2.0);
      m.melee.arc_cos = j_num(mls, "arc_cos", 0.7071);
      m.melee.energy = j_num(mls, "energy");
      m.melee.lunge_speed = j_num(mls, "lunge_speed");
      m.melee.stagger_mult = j_num(mls, "stagger_multiplier", default_stagger_mult);
      m.melee.windup = j_int(mls, "windup", 6);
      m.melee.cooldown = j_int(mls, "cooldown", 36);
      m.melee.pierce_shield = j_bool(mls, "pierce_shield");
      m.melee.drain = j_num(mls, "drain");
      m.melee.drain_ticks = j_int(mls, "drain_ticks");

      // Module
      std::string mdname = lo.at("module").as_string();
      const J &mds = parts.at("module").at(mdname);
      m.module.name = mdname;
      m.module.energy = j_num(mds, "energy");
      m.module.speed = j_num(mds, "speed");
      m.module.radius = j_num(mds, "radius", 0.17);
      m.module.range = j_num(mds, "range", 1.55);
      m.module.arc_cos = j_num(mds, "arc_cos", 0.45);
      m.module.damage = j_num(mds, "damage");
      m.module.impact = j_num(mds, "impact");
      m.module.steer = j_num(mds, "steer", 0.12);
      m.module.lock_range = j_num(mds, "lock_range", 17.0);
      m.module.pull_speed = j_num(mds, "pull_speed", 0.42);
      m.module.speed_mult = j_num(mds, "speed_multiplier", 0.55);
      m.module.burn_dmg = j_num(mds, "damage_per_tick", 0.6);
      m.module.cooldown = j_int(mds, "cooldown");
      m.module.ttl = j_int(mds, "ttl");
      m.module.duration = j_int(mds, "duration");
      m.module.flight_ticks = j_int(mds, "flight_ticks", 12);
      m.module.pull_ticks = j_int(mds, "pull_ticks", 12);
      m.module.linger_ticks = j_int(mds, "linger_ticks", 30);

      // Booster
      std::string bname = lo.at("booster").as_string();
      const J &bs = parts.at("booster").at(bname);
      m.booster.name = bname;
      m.booster.energy = j_num(bs, "energy", 19.0);
      m.booster.speed = j_num(bs, "speed", 0.56);
      m.booster.duration = j_int(bs, "duration", 6);
      m.booster.cooldown = j_int(bs, "cooldown", 36);
    }
    my_team = mechs[my_seat].team;

    shots.clear();
    for (const J &s : obs.at("shots").as_array()) {
      ShotInfo si;
      si.id = j_int(s, "id");
      si.owner = j_int(s, "owner");
      si.team = mechs[si.owner].team;
      si.kind = s.at("kind").as_string();
      si.pos = {s.at("x").as_double(), s.at("y").as_double()};
      si.vel = {s.at("vx").as_double(), s.at("vy").as_double()};
      si.ttl = j_int(s, "ttl");
      if (si.kind == "hook" || si.kind == "missile") {
        si.radius = mechs[si.owner].module.radius;
        si.damage = mechs[si.owner].module.damage;
        si.impact = mechs[si.owner].module.impact;
      } else if (si.kind == "slowfield") {
        si.radius = mechs[si.owner].module.radius;
      } else {
        si.radius = mechs[si.owner].weapon.radius;
        si.damage = mechs[si.owner].weapon.damage;
        si.impact = mechs[si.owner].weapon.impact;
      }
      shots.push_back(si);
    }

    fields.clear();
    if (obs.contains("fields")) {
      for (const J &f : obs.at("fields").as_array()) {
        fields.push_back({j_int(f, "id"), j_int(f, "owner"), j_int(f, "team"),
                          j_int(f, "ttl"), {f.at("x").as_double(), f.at("y").as_double()},
                          f.at("radius").as_double()});
      }
    }

    pickups.clear();
    if (obs.contains("pickups")) {
      for (const J &pk : obs.at("pickups").as_array()) {
        int nt = j_int(pk, "next_tick", -1);
        pickups.push_back({pk.at("kind").as_string(), {pk.at("x").as_double(), pk.at("y").as_double()},
                           j_bool(pk, "ready"), nt});
      }
    }
  }
};

} // namespace mech_ai
