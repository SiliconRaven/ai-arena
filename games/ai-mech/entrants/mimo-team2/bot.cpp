// AI Mech entry: heavy cannon anchor ("81 coin" build by default, works with any loadout).
// Plays the ranged anchor: keep the agreed distance band, lead every shot, circle to the enemy's
// flank so their front shield cannot block, pop the front shield when a cannon/laser/hook/missile
// is coming, punish staggered targets with the melee slot, grab assigned packs, respect the zone.
#include "include/step_worker.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using J = mini_json::Json;

namespace anchor {

constexpr double PI = 3.141592653589793;

struct V {
  double x = 0, y = 0;
  V operator+(V o) const { return {x + o.x, y + o.y}; }
  V operator-(V o) const { return {x - o.x, y - o.y}; }
  V operator*(double s) const { return {x * s, y * s}; }
  double dot(V o) const { return x * o.x + y * o.y; }
  double len2() const { return x * x + y * y; }
  double len() const { return std::sqrt(len2()); }
  V norm() const { double l = len(); return l > 1e-9 ? V{x / l, y / l} : V{1, 0}; }
  V perp() const { return {-y, x}; }
};

double clampd(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }

struct Rect { V c, h; };

// Entry fraction of segment s + t*d into the rectangle (t in [0,1]), or 2 when it misses.
double rect_entry(V s, V d, const Rect &r, double pad) {
  double enter = 0, leave = 1;
  for (int axis = 0; axis < 2; ++axis) {
    double off = axis ? s.y - r.c.y : s.x - r.c.x;
    double ext = (axis ? r.h.y : r.h.x) + pad;
    double sp = axis ? d.y : d.x;
    if (sp == 0) {
      if (std::fabs(off) >= ext) return 2;
      continue;
    }
    double a = (-ext - off) / sp, b = (ext - off) / sp;
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2;
  }
  return enter;
}

bool cover_blocks(const std::vector<Rect> &cover, V from, V to, double pad = 0) {
  V d = to - from;
  for (const Rect &r : cover)
    if (rect_entry(from, d, r, pad) < 1) return true;
  return false;
}

struct Unit {
  int seat = 0, team = 0;
  bool out = false;
  V pos, vel, aim{1, 0};
  double hp = 0, max_hp = 0, barrier = 0, radius = 0.6, speed = 0.15, strain = 0, stability = 45;
  double energy = 0, capacity = 0;
  int weapon_cd = 0, windup = 0, melee_cd = 0, melee_windup = 0, module_cd = 0, shield = 0, dash = 0;
  int stagger = 0, stagger_immune = 0, boost_cd = 0, pull_ticks = 0;
  std::string weapon, melee, module, booster, chassis;
};

Unit parse_unit(const J &p, const J &rules) {
  Unit u;
  u.seat = p.at("seat").get<int>();
  u.team = p.at("team").get<int>();
  u.out = p.value("out", false);
  u.pos = {p.at("x").as_double(), p.at("y").as_double()};
  u.vel = {p.at("vx").as_double(), p.at("vy").as_double()};
  u.aim = {p.at("dx").as_double(), p.at("dy").as_double()};
  u.hp = p.at("hp").as_double();
  u.max_hp = p.at("max_hp").as_double();
  u.barrier = p.value("barrier", 0.0);
  u.weapon_cd = p.value("weapon_cd", 0);
  u.windup = p.value("windup", 0);
  u.melee_cd = p.value("melee_cd", 0);
  u.melee_windup = p.value("melee_windup", 0);
  u.module_cd = p.value("module_cd", 0);
  u.shield = p.value("shield", 0);
  u.dash = p.value("dash", 0);
  u.stagger = p.value("stagger", 0);
  u.stagger_immune = p.value("stagger_immune", 0);
  u.boost_cd = p.value("boost_cd", 0);
  u.strain = p.value("strain", 0.0);
  u.stability = p.value("stability", 45.0);
  u.energy = p.value("energy", 0.0);
  u.capacity = p.value("capacity", 0.0);
  u.pull_ticks = p.value("pull_ticks", 0);
  const J &lo = p.at("loadout");
  u.weapon = lo.at("weapon").as_string();
  u.melee = lo.at("melee").as_string();
  u.module = lo.at("module").as_string();
  u.booster = lo.at("booster").as_string();
  u.chassis = lo.at("chassis").as_string();
  const J &parts = rules.at("parts");
  const J &ch = parts.at("chassis").at(u.chassis);
  u.radius = ch.at("radius").as_double();
  double mass = 0;
  for (const char *cat : {"chassis", "weapon", "melee", "module", "booster", "generator"})
    mass += parts.at(cat).at(lo.at(cat).as_string()).at("mass").as_double();
  u.speed = ch.at("speed").as_double() * (1 - 0.18 * mass / ch.at("load_limit").as_double());
  return u;
}

struct Spec {
  double damage = 0, speed = 0, radius = 0.1, range = 0, arc_cos = 0.7, energy = 0;
  int windup = 0, cooldown = 0, ttl = 0;
  bool pierce = false, beam = false, projectile = false;
};

Spec parse_spec(const J &rules, const char *category, const std::string &id) {
  const J &p = rules.at("parts").at(category).at(id);
  Spec s;
  s.damage = p.value("damage", 0.0);
  s.speed = p.value("speed", 0.0);
  s.radius = p.value("radius", 0.1);
  s.range = p.value("range", 0.0);
  s.arc_cos = p.value("arc_cos", 0.7);
  s.energy = p.value("energy", 0.0);
  s.windup = p.value("windup", 0);
  s.cooldown = p.value("cooldown", 0);
  s.ttl = p.value("ttl", 0);
  s.pierce = p.value("pierce_shield", false);
  if (std::string(category) == "weapon")
    s.beam = id == "laser", s.projectile = id == "repeater" || id == "cannon" || id == "shotgun";
  return s;
}

// The enemy's forward shield eats shots and swings coming from inside its arc.
bool shield_blocks(const Unit &t, V from, double arc_cos) {
  if (t.shield <= 0) return false;
  V off = from - t.pos;
  return off.len2() > 1e-9 && off.norm().dot(t.aim) >= arc_cos;
}

// Where to aim so a shot leaving `me` after `windup` ticks at `speed` meets the target.
V projectile_lead(const Unit &me, const Unit &t, double speed, int windup) {
  double ticks = windup;
  for (int i = 0; i < 4; ++i) {
    V future = t.pos + t.vel * ticks;
    ticks = windup + (future - me.pos).len() / std::max(0.3, speed);
  }
  return t.pos + t.vel * ticks;
}

// Aim key for the shared focus protocol: staggered enemies first, then lowest effective hp, then seat.
bool better_focus(const Unit &cand, double cand_ehp, const Unit &best, double best_ehp) {
  int ck = cand.stagger > 0 ? 0 : 1, bk = best.stagger > 0 ? 0 : 1;
  if (ck != bk) return ck < bk;
  if (cand_ehp != best_ehp) return cand_ehp < best_ehp;
  return cand.seat < best.seat;
}

struct ShotInfo {
  V pos, vel;
  double eta = 1e9, radius = 0.3;
  int owner = -1;
  std::string kind;
};

J step(const J &obs) {
  const J &rules = obs.at("rules");
  const int seat = obs.at("seat").get<int>();
  const J::array &players = obs.at("players").as_array();
  std::vector<Unit> units;
  for (const J &p : players) units.push_back(parse_unit(p, rules));
  const Unit me = units[seat];

  std::vector<Rect> cover;
  for (const J &c : obs.at("rules").at("stage").at("cover").as_array())
    cover.push_back({{c.at("x").as_double(), c.at("y").as_double()},
                     {c.at("width").as_double() / 2, c.at("height").as_double() / 2}});

  std::vector<const Unit *> enemies, allies;
  for (const Unit &u : units) {
    if (u.out) continue;
    if (u.team != me.team) enemies.push_back(&u);
    else if (u.seat != seat) allies.push_back(&u);
  }
  if (enemies.empty()) return J::object{};

  // Shared focus protocol: (stagger>0 ? 0 : 1, hp+barrier, seat) ascending.
  const Unit *focus = nullptr;
  double focus_ehp = 0;
  for (const Unit *e : enemies) {
    double ehp = e->hp + e->barrier;
    if (!focus || better_focus(*e, ehp, *focus, focus_ehp)) focus = e, focus_ehp = ehp;
  }

  const J &parts = rules.at("parts");
  const Spec wspec = parse_spec(rules, "weapon", me.weapon);
  const Spec mspec = parse_spec(rules, "melee", me.melee);
  const double shield_arc = parts.at("module").at("shield").at("arc_cos").as_double();
  const bool has_shield = me.module == "shield";
  const double shield_energy = parts.at("module").at("shield").at("energy").as_double();
  const double boost_cost = parts.at("booster").at(me.booster).at("energy").as_double();
  const double reserve = has_shield ? shield_energy : 0;

  // --- threat scan: who is winding up on me, what is flying at me -------------------------
  const Unit *charger = nullptr;
  double charger_eta = 1e9;
  for (const Unit *e : enemies) {
    if (e->windup <= 0 || e->stagger > 0) continue;
    V to_me = me.pos - e->pos;
    bool pointing = to_me.len2() > 1e-9 && e->aim.dot(to_me.norm()) > 0.35;
    double eta = e->windup + (e->weapon == "laser" ? 0.0 : to_me.len() / std::max(0.5, wspec.speed));
    if ((pointing || e->weapon == "laser") && eta < charger_eta) charger = e, charger_eta = eta;
  }
  ShotInfo threat;
  for (const J &s : obs.at("shots").as_array()) {
    Unit dummy;  // only enemy fire matters
    (void)dummy;
    int owner = s.at("owner").get<int>();
    if (owner < 0 || owner >= (int)units.size() || units[owner].team == me.team || units[owner].out) continue;
    std::string kind = s.at("kind").as_string();
    if (kind == "slowfield") continue;
    V pos{s.at("x").as_double(), s.at("y").as_double()};
    V vel{s.at("vx").as_double(), s.at("vy").as_double()};
    double v2 = vel.len2();
    if (v2 < 1e-6) continue;
    V to_me = me.pos - pos;
    double along = to_me.dot(vel) / v2;  // ticks until closest approach
    if (along <= 0 || along > 14) continue;
    V closest = pos + vel * along;
    double miss = (closest - me.pos).len();
    if (miss <= me.radius + 0.45 && along < threat.eta) {
      threat.pos = pos;
      threat.vel = vel;
      threat.eta = along;
      threat.owner = owner;
      threat.kind = kind;
    }
  }
  bool rusher_close = false;
  V rusher_dir{0, 0};
  for (const Unit *e : enemies) {
    V d = me.pos - e->pos;
    double dist = d.len();
    bool menacing = e->melee_cd <= 6 || e->melee_windup > 0;
    if (dist < 6.0 && menacing && e->stagger == 0) {
      rusher_close = true;
      rusher_dir = rusher_dir + d.norm();
    }
  }

  // --- melee: swing at a staggered window (double damage) or when the cannon is busy ------
  bool melee_now = false, fire_now = false;
  V aim{focus->pos.x - me.pos.x, focus->pos.y - me.pos.y};
  if (aim.len2() < 1e-9) aim = {1, 0};
  aim = aim.norm();

  auto melee_on = [&](const Unit &t) -> bool {
    if (me.melee_cd > 0 || me.windup > 0 || me.melee_windup > 0) return false;
    if (me.energy < mspec.energy) return false;
    int w = mspec.windup;
    V lead = t.pos + t.vel * w;
    double d = (lead - me.pos).len();
    if (d > mspec.range + me.speed * w + 0.35) return false;
    if (cover_blocks(cover, me.pos, lead)) return false;
    bool pierced = mspec.pierce || t.stagger > 0;
    if (!pierced && shield_blocks(t, me.pos, mspec.arc_cos)) return false;
    bool window = t.stagger >= w + 2;
    bool free_slot = me.weapon_cd > w + 3 || me.energy < wspec.energy;
    if (!(window || (free_slot && d <= mspec.range + 0.25))) return false;
    melee_now = true;
    aim = (lead - me.pos).norm();
    return true;
  };

  if (focus->stagger >= mspec.windup + 2 && melee_on(*focus)) {
    // burst window on the focus target
  } else {
    bool done = melee_on(*focus);
    for (const Unit *e : enemies)
      if (!done && e != focus && e->stagger >= mspec.windup + 2 && melee_on(*e)) done = true;
    if (!done)
      for (const Unit *e : enemies)
        if (e != focus && melee_on(*e)) done = true;
  }

  // --- shield activation and blocking aim ------------------------------------------------
  bool activate_shield = false;
  V block_dir{0, 0};
  bool block_mode = false;
  if (has_shield && !melee_now) {
    bool threatened = (charger && charger_eta <= 12) || (threat.owner >= 0 && threat.eta <= 12);
    if (threatened) {
      const Unit *src = charger;
      if (threat.owner >= 0 && threat.eta < charger_eta) src = &units[threat.owner];
      if (src) block_dir = (src->pos - me.pos).norm(), block_mode = true;
    }
    if (!block_mode && me.hp + me.barrier < 110 && charger) {
      block_dir = (charger->pos - me.pos).norm();
      block_mode = true;
    }
    if (block_mode && me.shield == 0 && me.module_cd == 0 && me.energy >= shield_energy && me.windup == 0 &&
        me.melee_windup == 0)
      activate_shield = true;
    if (me.shield > 0 && block_mode) aim = block_dir;
    else if (me.shield > 0 && charger) aim = (charger->pos - me.pos).norm(), block_mode = true;
    else if (me.shield > 0 && threat.owner >= 0) aim = (units[threat.owner].pos - me.pos).norm(), block_mode = true;
  }

  // --- fire: lead the shot, only through a clear lane, never into a raised front shield ---
  const Unit *fire_target = nullptr;
  if (!melee_now && !block_mode) {
    bool wanted = me.weapon_cd <= 0 && me.windup == 0 && me.energy >= wspec.energy;
    if (wanted) {
      auto try_target = [&](const Unit &t) -> bool {
        if (t.stagger == 0 && shield_blocks(t, me.pos, shield_arc)) return false;
        V lead = wspec.beam ? t.pos + t.vel * wspec.windup : projectile_lead(me, t, wspec.speed, wspec.windup);
        double reach = wspec.beam ? wspec.range : wspec.speed * std::max(1, wspec.ttl);
        if ((lead - me.pos).len() > reach * 0.92) return false;
        if (cover_blocks(cover, me.pos, lead, wspec.radius * 0.5)) return false;
        aim = (lead - me.pos).norm();
        return true;
      };
      fire_now = try_target(*focus);
      if (fire_now) fire_target = focus;
      else
        for (const Unit *e : enemies)
          if (e != focus && try_target(*e)) {
            fire_now = true;
            fire_target = e;
            break;
          }
    }
  }

  // --- module: hook the target out of cover into the kill line (missiles/slow field too) --
  bool activate_module = activate_shield;
  bool slowfield_drop = false;
  V drop_point{0, 0};
  if (!activate_module && !melee_now && !block_mode && me.module != "none" && me.module != "shield" &&
      me.module_cd <= 0) {
    if (me.module == "hook") {
      const Spec hspec = parse_spec(rules, "module", "hook");
      if (me.energy >= hspec.energy && !fire_now) {
        const Unit *grab = fire_target ? fire_target : focus;
        for (int pass = 0; pass < 2 && !activate_module; ++pass) {
          const Unit &t = pass == 0 ? *grab : *focus;
          if (t.pull_ticks > 0) continue;
          // Only drag targets that are far enough: pulling a melee rusher into my own lap is a gift to them.
          if ((t.pos - me.pos).len() < 7.5) continue;
          V lead = projectile_lead(me, t, hspec.speed, 0);
          double reach = hspec.speed * std::max(1, hspec.ttl);
          if ((lead - me.pos).len() > reach * 0.88) continue;
          if (t.stagger == 0 && shield_blocks(t, me.pos, shield_arc)) continue;
          if (cover_blocks(cover, me.pos, lead, hspec.radius)) continue;
          activate_module = true;
          aim = (lead - me.pos).norm();
        }
      }
    } else if (me.module == "missile") {
      const Spec mspec2 = parse_spec(rules, "module", "missile");
      if (me.energy >= mspec2.energy && !fire_now && !melee_now) {
        const Unit &t = *focus;
        V lead = projectile_lead(me, t, mspec2.speed, 0);
        double reach = mspec2.range > 0 ? mspec2.range : 17.0;
        if ((lead - me.pos).len() <= reach * 0.95 && !cover_blocks(cover, me.pos, lead, 0.1)) {
          activate_module = true;
          aim = (lead - me.pos).norm();
        }
      }
    } else if (me.module == "slowfield") {
      const Spec sfspec = parse_spec(rules, "module", "slowfield");
      if (me.energy >= sfspec.energy) {
        V landing = focus->pos + focus->vel * 12.0;
        landing.x = clampd(landing.x, -17.5, 17.5);
        landing.y = clampd(landing.y, -11.5, 11.5);
        if ((landing - me.pos).len() <= sfspec.range * 0.95) {
          activate_module = true;
          slowfield_drop = true;
          drop_point = landing;
        }
      }
    }
  }

  // --- movement --------------------------------------------------------------------------
  double half_w = 18, half_h = 12;
  if (obs.contains("zone")) {
    half_w = obs.at("zone").at("half_width").as_double();
    half_h = obs.at("zone").at("half_height").as_double();
  }
  auto inside = [&](V p, double margin) {
    return std::fabs(p.x) <= std::max(0.6, half_w - margin) && std::fabs(p.y) <= std::max(0.5, half_h - margin);
  };

  bool assigned_pack = false;
  V pack_pos{0, 0};
  if (obs.contains("pickups")) {
    for (const J &pk : obs.at("pickups").as_array()) {
      if (!pk.value("ready", false)) continue;
      V p{pk.at("x").as_double(), pk.at("y").as_double()};
      double d_me = (p - me.pos).len();
      bool mine = true;
      for (const Unit *a : allies) {
        double d_ally = (p - a->pos).len();
        if (d_ally < d_me - 1e-9 || (std::fabs(d_ally - d_me) < 1e-9 && a->seat < me.seat)) mine = false;
      }
      if (!mine) continue;
      std::string kind = pk.at("kind").as_string();
      bool need = kind == "repair" ? me.hp < me.max_hp - 45 : me.barrier < 35;
      if (!need) continue;
      bool contested = false;
      for (const Unit *e : enemies)
        if ((e->pos - p).len() < 5.0) contested = true;
      if (contested) continue;
      if (!assigned_pack || d_me < (pack_pos - me.pos).len()) assigned_pack = true, pack_pos = p;
    }
  }

  V goal;
  bool goal_set = false;
  if (rusher_close && !(melee_now)) {
    V away = me.pos + rusher_dir.norm() * 3.0;
    goal = away;
    // Run toward the ally when that does not lead back into the rushers: dying alone is how we lost before.
    for (const Unit *a : allies) {
      V ally_dir = (a->pos - me.pos).norm();
      if ((a->pos - me.pos).len() > 8.0 && ally_dir.dot(rusher_dir.norm()) > -0.2)
        goal = away * 0.55 + a->pos * 0.45;
    }
    goal_set = true;
  } else if (melee_now) {
    goal = me.pos + aim * 3.0;
    goal_set = true;
  } else if (assigned_pack) {
    goal = pack_pos;
    goal_set = true;
  } else {
    double band = focus->module == "hook" ? 15.5 : 11.0;
    if (half_w < 9) band = std::min(band, std::max(4.5, half_w * 0.8));
    if (focus->stagger > 0 && mspec.range > 1.5) band = std::min(band, 3.0);  // close for the punish
    double phase = ((obs.at("seed").as_int() + obs.at("turn").as_int()) % 2) * PI / 12.0 + (seat % 2) * 2.1;
    double best_score = 1e18;
    for (int a = 0; a < 12; ++a) {
      double ang = phase + a * PI / 6.0;
      V p = focus->pos + V{std::cos(ang), std::sin(ang)} * band;
      double score = (p - me.pos).len();
      if (cover_blocks(cover, p, focus->pos)) score += 30;
      if (!inside(p, 1.2)) score += 24;
      // Circle outside the target's front shield arc: a flank shot is never blocked.
      if (focus->shield > 0) {
        V out_dir = (p - focus->pos).norm();
        if (out_dir.dot(focus->aim) > 0.15) score += 9.0;
      }
      for (const Unit *e : enemies)
        if (e != focus) score += std::max(0.0, 7.0 - (p - e->pos).len()) * 2.5;
      for (const Unit *a : allies) {
        double da = (p - a->pos).len();
        if (da < 2.4) score += (2.4 - da) * 3.0;
      }
      if (score < best_score) best_score = score, goal = p;
    }
    goal_set = true;
  }

  // Out of the zone: the burn forces us home first.
  bool out_of_zone = std::fabs(me.pos.x) > half_w - 0.4 || std::fabs(me.pos.y) > half_h - 0.4;
  if (out_of_zone) {
    goal = V{clampd(me.pos.x, -half_w * 0.55, half_w * 0.55), clampd(me.pos.y, -half_h * 0.55, half_h * 0.55)};
    goal_set = true;
  }

  V move = goal_set ? (goal - me.pos) : V{0, 0};
  if (move.len() > 1.0) move = move.norm();
  // Sidestep anything flying at me: a hook or missile only lands along its line.
  if (threat.owner >= 0 && threat.eta <= 11 && threat.vel.len2() > 1e-6) {
    V dodge = threat.vel.perp().norm();
    if (dodge.dot(move) < 0) dodge = dodge * -1.0;
    move = (move + dodge * 1.3).norm();
  }
  // Keep the goal point inside the shrinking ring so the walk bends back early.
  V head = me.pos + move * 2.5;
  head.x = clampd(head.x, -std::max(0.6, half_w - 1.1), std::max(0.6, half_w - 1.1));
  head.y = clampd(head.y, -std::max(0.5, half_h - 1.1), std::max(0.5, half_h - 1.1));
  V corrected = head - me.pos;
  if (corrected.len() > 1e-9) move = corrected.len() > 1.0 ? corrected.norm() : corrected;

  // --- boost -----------------------------------------------------------------------------
  bool boost_now = false;
  if (me.boost_cd <= 0 && me.energy >= boost_cost + reserve && me.stagger == 0 && me.pull_ticks == 0) {
    if (out_of_zone) boost_now = true;
    else if (threat.owner >= 0 && threat.eta <= 8) boost_now = true;
    else if (rusher_close) boost_now = true;
    else if (assigned_pack && (pack_pos - me.pos).len() > 8.0) boost_now = true;
    else if ((focus->pos - me.pos).len() > 21.0 && !melee_now) boost_now = true;
    // A lance lunge replaces the dash: don't burn energy on a boost that would be thrown away.
    if (melee_now && me.melee == "lance") boost_now = false;
    if (activate_shield && me.energy < shield_energy + boost_cost + 4) boost_now = false;
  }

  J order = J::object{};
  order["move"] = J::array{move.x, move.y};
  order["aim"] = J::array{aim.x, aim.y};
  if (fire_now) order["fire"] = true;
  if (melee_now) order["melee"] = true;
  if (activate_module) order["activate"] = true;
  if (slowfield_drop) order["target"] = J::array{drop_point.x, drop_point.y};
  if (boost_now) order["boost"] = true;
  return order;
}

}  // namespace anchor

int main() { return me_step_worker::run_policy(anchor::step); }
