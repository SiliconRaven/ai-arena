// AI Mech team bot. Light skirmisher / heavy anchor, deterministic focus fire, aiming with projectile lead,
// cover-aware pathing, shield reaction to cannon/laser, hook opens cover, blade finishes staggered targets.
#include "include/json.hpp"
#include "include/step_worker.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace mechbot {
using J = mini_json::Json;

static constexpr double PI = 3.14159265358979323846;

struct V {
  double x = 0, y = 0;
};
static inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y}; }
static inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y}; }
static inline V operator*(V a, double s) { return {a.x * s, a.y * s}; }
static inline double dot(V a, V b) { return a.x * b.x + a.y * b.y; }
static inline double cross(V a, V b) { return a.x * b.y - a.y * b.x; }
static inline double length(V a) { return std::sqrt(a.x * a.x + a.y * a.y); }
static inline V unit(V a) {
  double l = length(a);
  return l > 1e-9 ? V{a.x / l, a.y / l} : V{};
}
static inline V perp(V a) { return {-a.y, a.x}; }
static inline V rot(V a, double ang) {
  double c = std::cos(ang), s = std::sin(ang);
  return {a.x * c - a.y * s, a.x * s + a.y * c};
}
static inline double clampd(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }
static inline int sign_of(double v) { return v > 1e-9 ? 1 : (v < -1e-9 ? -1 : 0); }

struct Rect {
  V c;
  double hx = 0, hy = 0;
};

struct Player {
  int seat = 0, team = 0;
  bool out = false;
  V pos, vel, aim;
  double hp = 0, max_hp = 0, barrier = 0, energy = 0, capacity = 0, stability = 0, radius = 0.62;
  int weapon_cd = 0, melee_cd = 0, module_cd = 0, boost_cd = 0;
  int windup = 0, melee_windup = 0, shield = 0, dash = 0, stagger = 0, stagger_immune = 0;
  int slow = 0, pull_ticks = 0, pulled_by = -1;
  std::string chassis, weapon, melee, module, booster, generator;
};

struct Shot {
  V pos, vel;
  std::string kind;
  int owner = -1, ttl = 0;
};

struct Field {
  V pos;
  double radius = 0;
  int ttl = 0, team = -1;
};

struct Pickup {
  V pos;
  std::string kind;
  bool ready = false;
  int next_tick = -1;
};

static Player read_player(const J &j) {
  Player p;
  p.seat = j.at("seat").get<int>();
  p.team = j.at("team").get<int>();
  p.out = j.at("out").as_bool();
  p.pos = {j.at("x").as_double(), j.at("y").as_double()};
  p.vel = {j.at("vx").as_double(), j.at("vy").as_double()};
  p.aim = {j.at("dx").as_double(), j.at("dy").as_double()};
  p.hp = j.at("hp").as_double();
  p.max_hp = j.at("max_hp").as_double();
  p.weapon_cd = j.at("weapon_cd").get<int>();
  p.windup = j.at("windup").get<int>();
  p.module_cd = j.at("module_cd").get<int>();
  p.shield = j.at("shield").get<int>();
  p.dash = j.at("dash").get<int>();
  p.pull_ticks = j.at("pull_ticks").get<int>();
  if (j.contains("pulled_by") && !j.at("pulled_by").is_null()) p.pulled_by = j.at("pulled_by").get<int>();
  if (j.contains("barrier")) p.barrier = j.at("barrier").as_double();
  if (j.contains("stability")) p.stability = j.at("stability").as_double();
  if (j.contains("energy")) p.energy = j.at("energy").as_double();
  if (j.contains("capacity")) p.capacity = j.at("capacity").as_double();
  if (j.contains("boost_cd")) p.boost_cd = j.at("boost_cd").get<int>();
  if (j.contains("melee_cd")) p.melee_cd = j.at("melee_cd").get<int>();
  if (j.contains("melee_windup")) p.melee_windup = j.at("melee_windup").get<int>();
  if (j.contains("stagger")) p.stagger = j.at("stagger").get<int>();
  if (j.contains("stagger_immune")) p.stagger_immune = j.at("stagger_immune").get<int>();
  if (j.contains("slow")) p.slow = j.at("slow").get<int>();
  const J &lo = j.at("loadout");
  p.chassis = lo.at("chassis").as_string();
  p.weapon = lo.at("weapon").as_string();
  p.melee = lo.at("melee").as_string();
  p.module = lo.at("module").as_string();
  p.booster = lo.at("booster").as_string();
  p.generator = lo.at("generator").as_string();
  return p;
}

struct World {
  J obs, rules;
  int seat = 0, turn = 1, tick = 0;
  std::vector<Player> players;
  Player me, mate;
  std::vector<int> enemies;
  std::vector<Rect> cover;
  std::vector<Shot> shots;
  std::vector<Field> fields;
  std::vector<Pickup> pickups;
  double half_w = 18, half_h = 12, zone_w = 18, zone_h = 12;

  explicit World(const J &o) : obs(o), rules(o.at("rules")) {
    seat = o.at("seat").get<int>();
    turn = o.at("turn").get<int>();
    tick = o.at("tick").get<int>();
    for (const J &p : o.at("players").as_array()) players.push_back(read_player(p));
    me = players.at(static_cast<size_t>(seat));
    for (const Player &p : players)
      if (p.team == me.team && p.seat != me.seat) mate = p;
    for (const Player &p : players)
      if (p.team != me.team && !p.out) enemies.push_back(p.seat);
    const J &stage = rules.at("stage");
    half_w = stage.at("width").as_double() / 2;
    half_h = stage.at("height").as_double() / 2;
    for (const J &c : stage.at("cover").as_array())
      cover.push_back({{c.at("x").as_double(), c.at("y").as_double()}, c.at("width").as_double() / 2,
                       c.at("height").as_double() / 2});
    for (const J &s : o.at("shots").as_array())
      shots.push_back({{s.at("x").as_double(), s.at("y").as_double()},
                       {s.at("vx").as_double(), s.at("vy").as_double()}, s.at("kind").as_string(),
                       s.at("owner").get<int>(), s.at("ttl").get<int>()});
    if (o.contains("fields")) {
      for (const J &f : o.at("fields").as_array())
        fields.push_back({{f.at("x").as_double(), f.at("y").as_double()}, f.at("radius").as_double(),
                          f.at("ttl").get<int>(), f.at("team").get<int>()});
    }
    if (o.contains("pickups")) {
      for (const J &p : o.at("pickups").as_array()) {
        Pickup pk;
        pk.pos = {p.at("x").as_double(), p.at("y").as_double()};
        pk.kind = p.at("kind").as_string();
        pk.ready = p.at("ready").as_bool();
        if (p.contains("next_tick") && !p.at("next_tick").is_null()) pk.next_tick = p.at("next_tick").get<int>();
        pickups.push_back(pk);
      }
    }
    if (o.contains("zone")) {
      zone_w = o.at("zone").at("half_width").as_double();
      zone_h = o.at("zone").at("half_height").as_double();
    } else {
      zone_w = half_w;
      zone_h = half_h;
    }
  }

  const J &part(const char *category, const std::string &id) const {
    return rules.at("parts").at(category).at(id);
  }
  const J &my(const char *category) const {
    static const char *slot_name[] = {"chassis", "weapon", "melee", "module", "booster", "generator"};
    (void)slot_name;
    if (std::string(category) == "chassis") return part("chassis", me.chassis);
    if (std::string(category) == "weapon") return part("weapon", me.weapon);
    if (std::string(category) == "melee") return part("melee", me.melee);
    if (std::string(category) == "module") return part("module", me.module);
    if (std::string(category) == "booster") return part("booster", me.booster);
    return part("generator", me.generator);
  }
  double part_num(const J &j, const char *k) const { return j.at(k).as_double(); }
  double part_int(const J &j, const char *k) const { return double(j.at(k).as_int()); }
};

// ------------------------------------------------------------------ geometry
static double rect_entry(V start, V delta, const Rect &r, double pad) {
  double enter = 0, leave = 1;
  double off[2] = {start.x - r.c.x, start.y - r.c.y};
  double half[2] = {r.hx + pad, r.hy + pad};
  double d[2] = {delta.x, delta.y};
  for (int a = 0; a < 2; ++a) {
    if (d[a] == 0) {
      if (std::fabs(off[a]) >= half[a]) return 2;
      continue;
    }
    double t1 = (-half[a] - off[a]) / d[a], t2 = (half[a] - off[a]) / d[a];
    enter = std::max(enter, std::min(t1, t2));
    leave = std::min(leave, std::max(t1, t2));
    if (enter >= leave) return 2;
  }
  return enter < leave ? enter : 2;
}

static bool blocked_path(const World &w, V a, V b, double pad) {
  V d = b - a;
  for (const Rect &r : w.cover)
    if (rect_entry(a, d, r, pad) < 1) return true;
  return false;
}

static bool clear_los(const World &w, V a, V b) { return !blocked_path(w, a, b, 0.0); }

static double circle_entry(V start, V delta, V center, double radius) {
  V off = start - center;
  double c = dot(off, off) - radius * radius;
  if (c < 0) return 0;
  double a = dot(delta, delta), b = dot(off, delta);
  if (a == 0 || b >= 0) return 2;
  double disc = b * b - a * c;
  if (disc < 0) return 2;
  double t = (-b - std::sqrt(disc)) / a;
  return t <= 1 ? t : 2;
}

// Another mech's body is solid: avoid aiming our path through it.
static bool mech_blocked(const World &w, V a, V b) {
  for (const Player &p : w.players) {
    if (p.out || p.seat == w.me.seat) continue;
    if (circle_entry(a, b - a, p.pos, p.radius + w.me.radius + 0.05) < 1) return true;
  }
  return false;
}

static bool inside_arena(const World &w, V p, double margin) {
  return std::fabs(p.x) <= w.half_w - margin && std::fabs(p.y) <= w.half_h - margin;
}

// The point is inside the currently safe part of the shrinking zone.
static bool inside_zone(const World &w, V p, double margin) {
  return std::fabs(p.x) <= w.zone_w - margin && std::fabs(p.y) <= w.zone_h - margin;
}

// ------------------------------------------------------------------ prediction
static V pulled_position(const World &w, const Player &e, double t) {
  if (e.pull_ticks > 0 && e.pulled_by >= 0 && e.pulled_by < static_cast<int>(w.players.size()) &&
      !w.players[static_cast<size_t>(e.pulled_by)].out) {
    V src = w.players[static_cast<size_t>(e.pulled_by)].pos;
    V d = src - e.pos;
    double dd = length(d);
    if (dd < 1e-6) return e.pos;
    double step = std::min(dd, 0.42 * t);
    return e.pos + unit(d) * step;
  }
  return e.pos + e.vel * t;
}

// Time for a projectile of `speed` to catch a target at `tp` moving with `tv`.
static double intercept_time(V from, V tp, V tv, double speed, double cap) {
  V off = tp - from;
  double a = dot(tv, tv) - speed * speed;
  double b = 2 * dot(off, tv);
  double c = dot(off, off);
  double best = -1;
  if (std::fabs(a) < 1e-9) {
    if (std::fabs(b) > 1e-9) {
      double t = -c / b;
      if (t > 0) best = t;
    }
  } else {
    double disc = b * b - 4 * a * c;
    if (disc >= 0) {
      double sq = std::sqrt(disc);
      double t1 = (-b - sq) / (2 * a), t2 = (-b + sq) / (2 * a);
      if (t1 > 0) best = t1;
      if (t2 > 0 && (best < 0 || t2 < best)) best = t2;
    }
  }
  if (best < 0) best = std::sqrt(c) / std::max(1e-6, speed);
  return clampd(best, 0.0, cap);
}

// ------------------------------------------------------------------ selection
static int choose_primary(const World &w) {
  int best = -1;
  double best_hp = 1e18;
  int best_seat = 1 << 30;
  for (int i : w.enemies) {
    const Player &e = w.players.at(static_cast<size_t>(i));
    if (e.out) continue;
    double effective = e.hp + e.barrier;
    if (effective < best_hp - 1e-9 || (std::fabs(effective - best_hp) <= 1e-9 && e.seat < best_seat)) {
      best = i;
      best_hp = effective;
      best_seat = e.seat;
    }
  }
  return best;
}

static double weapon_range(const World &w) {
  const J &sp = w.my("weapon");
  if (w.me.weapon == "laser") return sp.at("range").as_double();
  return sp.at("speed").as_double() * sp.at("ttl").as_double() * 0.985;
}

static double weapon_speed(const World &w) {
  const J &sp = w.my("weapon");
  if (w.me.weapon == "laser") return 0;
  return sp.at("speed").as_double();
}

static V shot_prediction(const World &w, const Player &e, double projectile_speed, double cap) {
  if (w.me.weapon == "laser") return pulled_position(w, e, 3.0);
  double t = intercept_time(w.me.pos, e.pos, e.vel, projectile_speed, cap);
  return pulled_position(w, e, t);
}

// A shield facing us blocks a projectile weapon.
static bool shield_blocks_shot(const World &w, const Player &e) {
  if (e.shield <= 0) return false;
  V to_me = w.me.pos - e.pos;
  if (length(to_me) < 1e-6) return true;
  V a = unit(to_me);
  return dot(a, unit(e.aim)) >= 0.45;
}

static bool shootable_enemy(const World &w, int idx, V *aim_point, double *out_dist) {
  const Player &e = w.players.at(static_cast<size_t>(idx));
  if (e.out) return false;
  double d = length(e.pos - w.me.pos);
  if (d > weapon_range(w) - 0.2) return false;
  if (w.me.weapon == "shotgun" && d > 6.0) return false;
  V pred = shot_prediction(w, e, weapon_speed(w), 26.0);
  if (!clear_los(w, w.me.pos, pred)) return false;
  if (shield_blocks_shot(w, e)) return false;
  if (aim_point) *aim_point = pred;
  if (out_dist) *out_dist = d;
  return true;
}

// ------------------------------------------------------------------ threat
struct Threat {
  bool danger = false;
  bool definite = false;  // projectile already in the air / shot resolves this turn
  V face;
  V dodge;
  int source = -1;
};

static Threat assess_threat(const World &w) {
  Threat th;
  double my_r = w.me.radius;
  for (int i : w.enemies) {
    const Player &e = w.players.at(static_cast<size_t>(i));
    if (e.out) continue;
    if (e.windup > 0) {
      V off = w.me.pos - e.pos;
      double along = dot(off, unit(e.aim));
      double lateral = std::fabs(cross(unit(e.aim), off));
      if (e.weapon == "laser" && along > 0 && along < 25 && lateral < 1.35 + my_r) {
        th.danger = true;
        th.face = unit(e.pos - w.me.pos);
        th.source = i;
        V toward = unit(e.pos - w.me.pos);
        th.dodge = perp(toward) * (sign_of(cross(toward, e.aim)) >= 0 ? 1.0 : -1.0);
      } else if (e.weapon == "cannon" && along > 0 && along < 45 && lateral < 1.7 + my_r) {
        th.danger = true;
        th.face = unit(e.pos - w.me.pos);
        th.source = i;
        V toward = unit(e.pos - w.me.pos);
        th.dodge = perp(toward) * (sign_of(cross(toward, e.aim)) >= 0 ? 1.0 : -1.0);
      }
    }
    if (e.melee_windup > 0 && length(e.pos - w.me.pos) < 4.2 && e.melee != "pulseblade") {
      th.danger = true;
      th.face = unit(e.pos - w.me.pos);
      th.source = i;
    }
    double ed = length(e.pos - w.me.pos);
    if (e.module == "hook" && e.module_cd <= 1 && ed < 14.0 && clear_los(w, e.pos, w.me.pos)) {
      th.danger = true;
      th.face = unit(e.pos - w.me.pos);
      th.source = i;
      V toward = unit(e.pos - w.me.pos);
      th.dodge = perp(toward) * (((w.tick / 17) & 1) ? 1.0 : -1.0);
    }
    if (e.weapon == "shotgun" && e.windup == 0 && e.weapon_cd <= 1 && ed < 6.5 &&
        clear_los(w, e.pos, w.me.pos)) {
      th.danger = true;
      th.face = unit(e.pos - w.me.pos);
      th.source = i;
    }
    if (e.weapon == "laser" && e.windup == 0 && e.weapon_cd <= 1 && ed < 24.0 &&
        clear_los(w, e.pos, w.me.pos)) {
      th.danger = true;
      th.face = unit(e.pos - w.me.pos);
      th.source = i;
      V toward = unit(e.pos - w.me.pos);
      th.dodge = perp(toward) * (((w.tick / 17) & 1) ? 1.0 : -1.0);
    }
  }
  for (const Shot &s : w.shots) {
    if (s.owner < 0 || s.owner >= static_cast<int>(w.players.size())) continue;
    if (w.players[static_cast<size_t>(s.owner)].team == w.me.team) continue;
    if (s.kind == "grenade" || s.kind == "slowfield") continue;
    V rel = s.pos - w.me.pos;
    double vv = dot(s.vel, s.vel);
    if (vv < 1e-9) continue;
    double t = -dot(rel, s.vel) / vv;
    if (t < -0.2) continue;
    double tc = clampd(t, 0.0, 3.0);
    V closest = rel + s.vel * tc;
    double hit_r = my_r + (s.kind == "cannon" ? 0.24 : (s.kind == "missile" ? 0.19 : 0.15)) + 0.28;
    if (length(closest) < hit_r && length(rel) < 26) {
      th.danger = true;
      th.definite = true;
      th.face = unit(s.pos - w.me.pos);
      th.source = s.owner;
      th.dodge = unit(perp(s.vel));
      if (dot(th.dodge, rel) > 0) th.dodge = th.dodge * -1;
    }
  }
  return th;
}

// ------------------------------------------------------------------ obstacle steering
static V steer_around(const World &w, V pos, V want, V last_move, double last_age) {
  if (length(want) < 1e-6) return {};
  V wn = unit(want);
  double cap = std::min(1.0, length(want));
  auto open = [&](V d) {
    V p = pos + d * 2.3;
    if (std::fabs(p.x) > w.half_w - w.me.radius - 0.03 ||
        std::fabs(p.y) > w.half_h - w.me.radius - 0.03)
      return false;
    if (inside_zone(w, pos, 0.1) && !inside_zone(w, p, 0.1)) return false;
    if (blocked_path(w, pos, p, w.me.radius + 0.02)) return false;
    if (mech_blocked(w, pos, p)) return false;
    return true;
  };
  if (open(wn)) return wn * cap;
  double best = -1e18;
  V best_dir = wn;
  for (int k = -12; k <= 12; ++k) {
    double ang = k * (PI / 12.0);
    V d = rot(wn, ang);
    if (!open(d)) continue;
    double score = dot(d, wn) - 0.06 * std::fabs(ang);
    if (last_age < 7.0) score += 0.30 * dot(d, last_move);
    if (score > best) {
      best = score;
      best_dir = d;
    }
  }
  if (best < -1e17) {
    // Completely boxed in: slide along the wall toward the more open side.
    V side = perp(wn);
    if (!open(side)) side = side * -1;
    if (!open(side)) side = perp(side);
    return unit(side) * cap;
  }
  return unit(best_dir) * cap;
}

// ------------------------------------------------------------------ policy
static J policy(const J &obs, J &memory) {
  World w(obs);
  J order = J::object{};
  if (w.enemies.empty()) return order;
  if (w.me.stagger > 0) return order;

  V last_move{0, 0};
  double last_age = 100.0;
  if (memory.is_object()) {
    if (memory.contains("sx") && memory.contains("sy")) last_move = {memory.at("sx").as_double(), memory.at("sy").as_double()};
    if (memory.contains("sa")) last_age = memory.at("sa").as_double();
  }

  int primary = choose_primary(w);
  if (primary < 0) return order;
  const Player &pri = w.players.at(static_cast<size_t>(primary));
  Threat threat = assess_threat(w);
  bool melee_danger = false;
  int enemies_near6 = 0, enemies_near10 = 0, melee_threats_near = 0;
  for (int i : w.enemies) {
    const Player &e = w.players.at(static_cast<size_t>(i));
    double ed = length(e.pos - w.me.pos);
    if (ed < 6.0) ++enemies_near6;
    if (ed < 10.0) ++enemies_near10;
    bool blade_user = e.melee == "pulseblade" || e.melee == "pilebunker" || e.melee == "lance";
    if ((e.weapon == "shotgun" && ed < 10.0) || (blade_user && ed < 14.0)) ++melee_threats_near;
  }
  int melee_threat_seat = -1;
  double melee_threat_dist = 1e9;
  for (int i : w.enemies) {
    const Player &e = w.players.at(static_cast<size_t>(i));
    double d = length(e.pos - w.me.pos);
    if (e.melee_windup > 0 && d < 4.8 && d < melee_threat_dist) {
      melee_danger = true;
      melee_threat_seat = i;
      melee_threat_dist = d;
    }
  }

  bool melee_now = false, melee_boost = false, shield_now = false, hook_now = false, missile_now = false,
       slow_now = false, fire = false;
  V aim{1, 0}, move{0, 0}, slow_point{0, 0};
  V fire_aim{0, 0};
  bool have_fire_aim = false;

  // --- melee windup: keep closing, no new weapon action.
  if (w.me.melee_windup > 0) {
    V pred = pulled_position(w, pri, w.me.melee_windup);
    V to = pred - w.me.pos;
    if (length(to) > 1e-6) move = unit(to);
    int energy = static_cast<int>(w.me.energy);
    if (w.me.boost_cd <= 1 && length(to) > 1.7 && energy > 25) {
      order["boost"] = true;
    }
    order["move"] = J::array{move.x, move.y};
    order["aim"] = J::array{w.me.aim.x, w.me.aim.y};
    memory = J{{"sx", move.x}, {"sy", move.y}, {"sa", last_age > 7.0 ? 0.0 : last_age + 1.0}};
    return order;
  }

  // --- melee decision
  const J &melee_spec = w.my("melee");
  double melee_range = melee_spec.at("range").as_double();
  double melee_cost = melee_spec.at("energy").as_double();
  double boost_cost = w.my("booster").at("energy").as_double();
  int energy_now = static_cast<int>(w.me.energy);
  double reach = melee_range + 0.55;
  double dash_reach = reach + 2.5;
  bool can_dash = w.me.boost_cd <= 1 && energy_now >= static_cast<int>(melee_cost + boost_cost);
  if (w.me.melee_cd <= 1 && energy_now >= static_cast<int>(melee_cost)) {
    int mt = -1;
    V mt_pred;
    double best_melee = 1e18;
    for (int i : w.enemies) {
      const Player &e = w.players.at(static_cast<size_t>(i));
      if (e.out) continue;
      V pred = pulled_position(w, e, 6.0);
      double d = length(pred - w.me.pos);
      bool los_ok = clear_los(w, w.me.pos, pred) && clear_los(w, w.me.pos, e.pos);
      if (!los_ok) continue;
      bool in_reach = d <= reach;
      bool dash_reach_ok = can_dash && d <= dash_reach;
      if (!in_reach && !dash_reach_ok) continue;
      // Do not walk into a ready blade: wait for its cooldown, then counter.
      bool blade_user = e.melee == "pulseblade" || e.melee == "pilebunker" || e.melee == "lance";
      bool risky = e.melee_windup > 0;
      if (blade_user && e.stagger <= 0 && e.stagger_immune <= 0 && e.hp + e.barrier > 60 &&
          e.melee_cd <= 10 && d < 6.5)
        risky = true;
      if (risky) continue;
      // Two healthy enemies nearby: do not dive into a 2v1 blade/shotgun trade.
      if (enemies_near6 >= 2 && e.stagger <= 0 && e.hp + e.barrier > 60) continue;
      // A target running straight away is a bad blade bet unless we boost after it.
      V away = unit(e.pos - w.me.pos);
      bool fleeing = dot(e.vel, away) > 0.10;
      if (fleeing && d > melee_range + 0.2 && !dash_reach_ok) continue;
      double score = d + (i == primary ? 0.0 : 2.0) - (e.stagger > 0 ? 2.5 : 0.0) +
                     (e.melee == "pulseblade" ? 0.5 : 0.0);
      if (score < best_melee) {
        best_melee = score;
        mt = i;
        mt_pred = pred;
      }
    }
    if (mt >= 0) {
      melee_now = true;
      double d = length(mt_pred - w.me.pos);
      melee_boost = can_dash && d > reach;
      V to = mt_pred - w.me.pos;
      if (length(to) > 1e-6) {
        aim = unit(to);
        move = aim;
      }
    }
  }

  // --- module decision
  const std::string &module = w.me.module;
  if (w.me.module_cd <= 1) {
    if (module == "shield" && w.me.shield <= 0 && energy_now >= 19) {
      bool want_shield = threat.danger || (w.me.hp < w.me.max_hp * 0.34);
      if (want_shield) shield_now = true;
    } else if (module == "hook" && energy_now >= 15 && !melee_now) {
      // Pull a target out of cover or into our blade. Slow projectiles need a sluggish target.
      int hk = -1;
      double hk_score = 1e18;
      for (int i : w.enemies) {
        const Player &e = w.players.at(static_cast<size_t>(i));
        if (e.out) continue;
        double d = length(e.pos - w.me.pos);
        if (d < 2.8 || d > 13.9) continue;
        if (!clear_los(w, w.me.pos, e.pos)) continue;
        if (shield_blocks_shot(w, e)) continue;
        V to_me = w.me.pos - e.pos;
        if (e.shield > 0 && dot(unit(to_me), unit(e.aim)) >= 0.45) continue;
        bool easy = e.stagger > 0 || e.slow > 0 || e.pull_ticks > 0 || d < 6.8 || e.chassis == "heavy";
        if (!easy) continue;
        if (e.hp + e.barrier < hk_score) {
          hk_score = e.hp + e.barrier;
          hk = i;
        }
      }
      if (hk >= 0) {
        const Player &e = w.players.at(static_cast<size_t>(hk));
        double t = intercept_time(w.me.pos, e.pos, e.vel, 0.75, 24.0);
        V pred = pulled_position(w, e, t);
        V to = pred - w.me.pos;
        if (length(to) > 1e-6) {
          hook_now = true;
          if (!melee_now) {
            aim = unit(to);
            if (!have_fire_aim) {
              fire_aim = aim;
              have_fire_aim = true;
            }
          }
        }
      }
    } else if (module == "missile" && energy_now >= 13) {
      V pred = pulled_position(w, pri, 2.0);
      double d = length(pri.pos - w.me.pos);
      if (d < 16.5 && clear_los(w, w.me.pos, pred)) {
        missile_now = true;
        aim = unit(pred - w.me.pos);
      }
    } else if (module == "slowfield" && energy_now >= 18) {
      V pred = pulled_position(w, pri, 12.0);
      V from = w.me.pos;
      if (length(pred - from) <= 13.2 && std::fabs(pred.x) < w.half_w - 0.4 && std::fabs(pred.y) < w.half_h - 0.4) {
        slow_now = true;
        slow_point = pred;
      }
    }
  }

  // --- ranged fire target
  if (!melee_now) {
    V pred;
    if (shootable_enemy(w, primary, &pred, nullptr)) {
      have_fire_aim = true;
      fire_aim = pred;
    } else {
      double best_score = 1e18;
      for (int i : w.enemies) {
        V p2;
        double dd = 0;
        if (!shootable_enemy(w, i, &p2, &dd)) continue;
        const Player &e = w.players.at(static_cast<size_t>(i));
        double score = e.hp + e.barrier + dd * 0.05;
        if (score < best_score) {
          best_score = score;
          fire_aim = p2;
          have_fire_aim = true;
        }
      }
    }
  }

  // --- movement target
  double dist_pri = length(pri.pos - w.me.pos);
  double nearest_enemy = 1e9;
  for (int i : w.enemies) nearest_enemy = std::min(nearest_enemy, length(w.players.at(static_cast<size_t>(i)).pos - w.me.pos));

  // Preferred pickup: repair when hurt, barrier when thin, or pre-position right before the first spawn.
  int pick = -1;
  double pick_d = 1e18;
  for (size_t i = 0; i < w.pickups.size(); ++i) {
    const Pickup &p = w.pickups[i];
    double d = length(p.pos - w.me.pos);
    bool useful = (p.kind == "repair" && w.me.hp < w.me.max_hp - 52) ||
                  (p.kind == "shield" && w.me.barrier < 32);
    bool soon = !p.ready && p.next_tick >= w.tick && p.next_tick - w.tick <= 26 &&
                (p.kind == "shield" ? w.me.barrier < 50 : w.me.hp < w.me.max_hp - 30);
    if (!(p.ready && useful) && !soon) continue;
    if (d > 17) continue;
    if (p.kind == "repair" && p.ready && w.me.hp >= w.me.max_hp - 40) continue;
    // leave a repair for a much weaker teammate standing closer to it
    if (p.kind == "repair" && !w.mate.out && w.mate.hp + 70 < w.me.hp &&
        length(w.mate.pos - p.pos) < d)
      continue;
    if (d < pick_d) {
      pick_d = d;
      pick = static_cast<int>(i);
    }
  }

  bool retreat = w.me.hp < w.me.max_hp * 0.24 && nearest_enemy < 12 && !(pick >= 0 && pick_d < 6);
  if (melee_now) {
    move = aim;
  } else {
    V want{0, 0};
    if (!inside_zone(w, w.me.pos, 0.9)) {
      V target{w.me.pos.x * 0.2, w.me.pos.y * 0.2};
      target.x = clampd(target.x, -(w.zone_w - 0.8), w.zone_w - 0.8);
      target.y = clampd(target.y, -(w.zone_h - 0.8), w.zone_h - 0.8);
      V to = target - w.me.pos;
      if (length(to) < 0.4) to = V{-w.me.pos.x, -w.me.pos.y};
      want = unit(to);
      // strong inward pull
      want = want * 1.0;
    } else if (pick >= 0) {
      want = unit(w.pickups[static_cast<size_t>(pick)].pos - w.me.pos);
    } else if (retreat) {
      V away = unit(w.me.pos - pri.pos);
      V side = perp(away) * (((w.tick / 23) & 1) ? 0.7 : -0.7);
      want = unit(away + side);
      // prefer moving to our teammate for cover
      if (!w.mate.out && length(w.mate.pos - w.me.pos) > 3.0) {
        V to_mate = unit(w.mate.pos - w.me.pos);
        want = unit(want * 0.5 + to_mate * 0.7);
      }
    } else {
      V to = pri.pos - w.me.pos;
      double d = length(to);
      V u = length(to) > 1e-6 ? unit(to) : V{1, 0};
      double pref = 9.0;
      if (w.me.weapon == "laser") pref = 10.0;
      if (w.me.weapon == "cannon") pref = 11.0;
      if (w.me.weapon == "shotgun") pref = 3.6;
      if (pri.weapon == "shotgun" || pri.melee == "lance" || pri.melee == "pulseblade") pref = std::max(pref, 8.5);
      if (pri.weapon == "cannon" || pri.weapon == "laser") pref = std::min(pref, 8.0);
      if (w.me.hp < w.me.max_hp * 0.4) pref += 3.0;
      if (melee_threats_near >= 2) pref = std::max(pref, 11.5);
      double radial = clampd((d - pref) / 6.0, -1.0, 1.0);
      int phase = static_cast<int>((w.tick / 41 + (obs.at("seed").get<int>() & 1)) & 1);
      double strafe = phase ? 0.9 : -0.9;
      if (!clear_los(w, w.me.pos, pri.pos)) strafe *= 0.5;
      V st = perp(u) * strafe;
      want = unit(u * radial + st);
      if (dist_pri > 20) want = unit(want * 0.4 + u);
    }

    // Dodge incoming fire if we have no shield to hide behind.
    bool shield_up = w.me.shield > 0 || (module == "shield" && shield_now);
    if (threat.danger && !shield_up) {
      V dodge = threat.dodge;
      if (length(dodge) < 1e-6) dodge = perp(threat.face);
      want = unit(want * 0.55 + dodge * 1.15);
    } else if (threat.danger && shield_up) {
      // keep circling while the front shield faces the threat
      want = unit(want + perp(threat.face) * 0.5);
    }

    // Keep out of enemy slow fields (and their landing points).
    for (const Field &f : w.fields) {
      if (f.team == w.me.team) continue;
      V off = w.me.pos - f.pos;
      if (length(off) < f.radius + 0.5) {
        want = unit(want + unit(off) * 1.4);
      }
    }
    for (const Shot &s : w.shots) {
      if (s.kind != "slowfield") continue;
      if (s.owner < 0 || w.players[static_cast<size_t>(s.owner)].team == w.me.team) continue;
      V off = w.me.pos - s.pos;
      if (length(off) < 2.9) want = unit(want + unit(off) * 1.2);
    }

    // An enemy blade is winding up: get out of its reach instead of trading.
    if (melee_danger && melee_threat_seat >= 0 && !melee_now) {
      V away = unit(w.me.pos - w.players.at(static_cast<size_t>(melee_threat_seat)).pos);
      V side = perp(away) * (((w.tick / 19) & 1) ? 1.0 : -1.0);
      want = unit(away * 1.25 + side * 0.85);
    }

    // Repel from the teammate very slightly so the pair does not jam in a doorway.
    if (!w.mate.out) {
      V off = w.me.pos - w.mate.pos;
      double d = length(off);
      if (d < 1.5 && d > 1e-6) want = unit(want + unit(off) * 0.4);
    }

    // Close brawl: circle an adjacent enemy instead of shoving into its body.
    int near_e = -1;
    double near_d = 1e9;
    for (int i : w.enemies) {
      double d = length(w.players.at(static_cast<size_t>(i)).pos - w.me.pos);
      if (d < near_d) {
        near_d = d;
        near_e = i;
      }
    }
    if (near_e >= 0 && near_d < 3.1) {
      V u2 = unit(w.players.at(static_cast<size_t>(near_e)).pos - w.me.pos);
      V tangent = perp(u2);
      if (blocked_path(w, w.me.pos, w.me.pos + tangent * 2.0, w.me.radius) ||
          !inside_arena(w, w.me.pos + tangent * 2.0, w.me.radius + 0.1))
        tangent = tangent * -1;
      want = unit(tangent * 1.0 + u2 * -0.35);
    }
    if (!w.mate.out && enemies_near6 >= 2 && length(w.mate.pos - w.me.pos) > 3.0 &&
        length(w.mate.pos - w.me.pos) < 16.0) {
      want = unit(want * 0.8 + unit(w.mate.pos - w.me.pos) * 0.35);
    }
    // As the light, do not stand closer to two enemies than the heavy teammate: fall back beside him.
    if (w.me.chassis == "light" && !w.mate.out && w.enemies.size() >= 2 && !melee_now &&
        length(w.mate.pos - w.me.pos) < 14.0) {
      double my_nearest = 1e9, mate_nearest = 1e9;
      for (int i : w.enemies) {
        my_nearest = std::min(my_nearest, length(w.players.at(static_cast<size_t>(i)).pos - w.me.pos));
        mate_nearest = std::min(mate_nearest, length(w.players.at(static_cast<size_t>(i)).pos - w.mate.pos));
      }
      if (my_nearest + 1.2 < mate_nearest && my_nearest < 11.0) {
        want = unit(want * 0.78 + unit(w.mate.pos - w.me.pos) * 0.45);
      }
    }
    // Focused by two while already hurt: break contact toward the teammate instead of feeding a 1v2.
    bool pressured = enemies_near10 >= 2 && w.me.hp < w.me.max_hp * 0.58 && !melee_now &&
                     !(pick >= 0 && pick_d < 5.0);
    if (pressured) {
      V away{0, 0};
      for (int i : w.enemies) {
        V off = w.me.pos - w.players.at(static_cast<size_t>(i)).pos;
        if (length(off) < 12.5) away = away + unit(off);
      }
      away = unit(away);
      V mate_dir = w.mate.out ? V{0, 0} : unit(w.mate.pos - w.me.pos);
      want = unit(away * 1.0 + mate_dir * 0.9);
    }
    V steered = steer_around(w, w.me.pos, want, last_move, last_age);
    move = steered;

    // Do not walk out of the final zone.
    V next = w.me.pos + move * 0.30;
    if (!inside_zone(w, next, 0.35)) {
      V inner{clampd(w.me.pos.x, -(w.zone_w - 0.8), w.zone_w - 0.8),
              clampd(w.me.pos.y, -(w.zone_h - 0.8), w.zone_h - 0.8)};
      V to = inner - w.me.pos;
      if (length(to) > 1e-6) move = unit(to);
    }
  }

  // --- boost
  if (melee_boost) {
    order["boost"] = true;
  } else if (!melee_now && melee_danger && w.me.boost_cd <= 1 &&
             energy_now >= static_cast<int>(boost_cost) + 4) {
    order["boost"] = true;
  } else if (!melee_now && threat.danger && w.me.shield <= 0 && w.me.boost_cd <= 1 &&
             energy_now >= static_cast<int>(boost_cost) && w.me.hp < w.me.max_hp * 0.7) {
    order["boost"] = true;
  } else if (!melee_now && pick < 0 && w.me.hp > w.me.max_hp * 0.5 && dist_pri > 15.0 &&
             w.me.boost_cd <= 1 && energy_now >= static_cast<int>(boost_cost) + 4) {
    order["boost"] = true;
  }

  // --- aim: shield threat has priority, otherwise the firing solution.
  bool face_threat = threat.danger && (shield_now || (module == "shield" && w.me.shield > 0));
  if (shield_now) {
    order["activate"] = true;
    aim = threat.danger ? threat.face : aim;
  } else if (module == "shield" && w.me.shield > 0 && threat.danger) {
    aim = threat.face;
  } else if (have_fire_aim) {
    aim = unit(fire_aim - w.me.pos);
  } else if (!melee_now) {
    V to = pri.pos - w.me.pos;
    if (length(to) > 1e-6) aim = unit(to);
  }
  if (melee_now) aim = unit(pulled_position(w, pri, 6.0) - w.me.pos);
  if (module == "hook" && hook_now) order["activate"] = true;
  if (module == "missile" && missile_now) order["activate"] = true;
  if (module == "slowfield" && slow_now) {
    order["activate"] = true;
    order["target"] = J::array{slow_point.x, slow_point.y};
  }
  if (module == "shield" && shield_now) order["activate"] = true;

  // --- fire
  if (face_threat) {
    fire = false;
    aim = threat.face;
  }
  if (!melee_now && have_fire_aim && !face_threat) {
    int cost = 0;
    if (w.me.weapon == "laser") cost = 10;
    if (w.me.weapon == "cannon") cost = 14;
    if (w.me.weapon_cd <= 1 && energy_now >= cost) {
      bool blocked_by_shield = false;
      for (int i : w.enemies) {
        const Player &e = w.players.at(static_cast<size_t>(i));
        if (e.out) continue;
        if (shield_blocks_shot(w, e) && clear_los(w, w.me.pos, e.pos) &&
            length(e.pos - w.me.pos) < weapon_range(w)) {
          // If the firing solution points into this shield, skip this trigger pull.
          V d = unit(fire_aim - w.me.pos);
          V to = unit(e.pos - w.me.pos);
          if (dot(d, to) > 0.93) blocked_by_shield = true;
        }
      }
      if (!blocked_by_shield) {
        fire = true;
        aim = unit(fire_aim - w.me.pos);
      }
    }
  }

  // --- final order
  if (length(move) > 1.0) move = unit(move);
  if (length(aim) < 1e-6) aim = V{1, 0};
  order["move"] = J::array{move.x, move.y};
  order["aim"] = J::array{aim.x, aim.y};
  if (fire) order["fire"] = true;
  if (melee_now) order["melee"] = true;
  if (melee_boost || order.contains("boost")) {
    if (!order.contains("boost")) order["boost"] = true;
  }

  memory = J{{"sx", move.x}, {"sy", move.y}, {"sa", last_age > 7.0 ? 0.0 : last_age + 1.0}};
  return order;
}

static std::pair<J, J> step(const J &obs, J &memory) {
  J out = J::object{};
  try {
    out = policy(obs, memory);
  } catch (...) {
    // Never surface an exception as a program error: an empty order is a valid, safe turn.
    out = J::object{};
  }
  return {out, memory};
}

}  // namespace mechbot

int main() { return me_step_worker::run(mechbot::step); }
