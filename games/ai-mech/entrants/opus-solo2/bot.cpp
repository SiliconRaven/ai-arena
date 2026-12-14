// Laser kiter: light chassis, laser rifle, missile, baton. Keeps 8-14 units from the enemy, fires the hitscan laser
// at the shared focus target whenever line of sight is clear, homing missile on cooldown, baton only in emergencies.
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
};
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y}; }
inline V operator*(V a, double k) { return {a.x * k, a.y * k}; }
inline double dot(V a, V b) { return a.x * b.x + a.y * b.y; }
inline double len(V a) { return std::sqrt(dot(a, a)); }
inline V unit(V a) {
  double l = len(a);
  return l > 1e-9 ? a * (1.0 / l) : V{0, 0};
}

struct Rect {
  double x, y, hw, hh;
};

struct Mech {
  int seat = 0, team = 0;
  bool out = true;
  V p, v, d;
  double hp = 0, maxhp = 1, barrier = 0, energy = 0, radius = 0.62, strain = 0, stability = 45;
  int weapon_cd = 0, melee_cd = 0, module_cd = 0, boost_cd = 0, windup = 0, melee_windup = 0, shield = 0, dash = 0,
      stagger = 0, stagger_immune = 0, slow = 0;
  std::string chassis, weapon, melee, module, booster;
};

double num(const J &o, const char *k, double fb = 0) {
  if (!o.contains(k)) return fb;
  const J &x = o.at(k);
  if (x.is_number()) return x.as_double();
  return fb;
}
int inum(const J &o, const char *k) { return (int)std::lround(num(o, k, 0)); }

std::vector<Rect> covers;
double half_w = 18, half_h = 12;

// Segment a->b (a swept circle of radius r) hits any cover rectangle?
bool blocked(V a, V b, double r) {
  V dl = b - a;
  for (const Rect &c : covers) {
    double enter = 0, leave = 1;
    double off[2] = {a.x - c.x, a.y - c.y};
    double half[2] = {c.hw + r, c.hh + r};
    double del[2] = {dl.x, dl.y};
    bool miss = false;
    for (int ax = 0; ax < 2; ++ax) {
      if (std::abs(del[ax]) < 1e-12) {
        if (std::abs(off[ax]) >= half[ax]) miss = true;
        continue;
      }
      double t1 = (-half[ax] - off[ax]) / del[ax], t2 = (half[ax] - off[ax]) / del[ax];
      enter = std::max(enter, std::min(t1, t2));
      leave = std::min(leave, std::max(t1, t2));
    }
    if (!miss && enter < leave) return true;
  }
  return false;
}

bool inside_cover(V p, double r) {
  for (const Rect &c : covers)
    if (std::abs(p.x - c.x) < c.hw + r && std::abs(p.y - c.y) < c.hh + r) return true;
  return false;
}

Mech read_mech(const J &p, int seat, const J &rules) {
  Mech m;
  m.seat = seat;
  m.team = inum(p, "team");
  m.out = p.at("out").as_bool();
  m.p = {num(p, "x"), num(p, "y")};
  m.v = {num(p, "vx"), num(p, "vy")};
  m.d = {num(p, "dx"), num(p, "dy")};
  m.hp = num(p, "hp");
  m.maxhp = std::max(1.0, num(p, "max_hp", 400));
  m.barrier = num(p, "barrier");
  m.energy = num(p, "energy");
  m.strain = num(p, "strain");
  m.stability = num(p, "stability", 45);
  m.weapon_cd = inum(p, "weapon_cd");
  m.melee_cd = inum(p, "melee_cd");
  m.module_cd = inum(p, "module_cd");
  m.boost_cd = inum(p, "boost_cd");
  m.windup = inum(p, "windup");
  m.melee_windup = inum(p, "melee_windup");
  m.shield = inum(p, "shield");
  m.dash = inum(p, "dash");
  m.stagger = inum(p, "stagger");
  m.stagger_immune = inum(p, "stagger_immune");
  m.slow = inum(p, "slow");
  if (p.contains("loadout") && p.at("loadout").is_object()) {
    const J &l = p.at("loadout");
    m.chassis = l.value("chassis", "light");
    m.weapon = l.value("weapon", "repeater");
    m.melee = l.value("melee", "pulseblade");
    m.module = l.value("module", "none");
    m.booster = l.value("booster", "eco");
  }
  try {
    m.radius = num(rules.at("parts").at("chassis").at(m.chassis), "radius", 0.62);
  } catch (...) {
    m.radius = 0.62;
  }
  return m;
}

// How close an enemy should be allowed to get, from its melee / module kit.
double threat_radius(const Mech &e) {
  double r = 6.0;
  if (e.melee == "lance") r = 7.6;
  else if (e.melee == "pulseblade") r = 6.0;
  else if (e.melee == "pilebunker") r = 5.6;
  else if (e.melee == "baton") r = 5.0;
  if (e.weapon == "shotgun") r = std::max(r, 7.0);
  if (e.module == "hook") r = std::max(r, 8.0);
  if (e.weapon == "laser" || e.weapon == "cannon") r = std::min(r, 6.0);
  return r;
}

J step(const J &obs, J &memory) {
  const J &rules = obs.at("rules");
  const J &stage = rules.at("stage");
  covers.clear();
  for (const J &c : stage.at("cover").as_array())
    covers.push_back({num(c, "x"), num(c, "y"), num(c, "width") / 2, num(c, "height") / 2});
  half_w = num(stage, "width", 36) / 2;
  half_h = num(stage, "height", 24) / 2;
  int tick = inum(obs, "tick");
  int my_seat = inum(obs, "seat");
  const auto &plist = obs.at("players").as_array();
  std::vector<Mech> ms;
  for (size_t i = 0; i < plist.size(); ++i) ms.push_back(read_mech(plist[i], (int)i, rules));
  const Mech &me = ms[my_seat];
  if (me.out) return J(nullptr);
  std::vector<const Mech *> enemies, allies;
  for (const Mech &m : ms) {
    if (m.out) continue;
    if (m.team == me.team) allies.push_back(&m);
    else enemies.push_back(&m);
  }
  if (enemies.empty()) return J(nullptr);

  const J &parts = rules.at("parts");
  double base_speed = num(parts.at("chassis").at(me.chassis), "speed", 0.23);
  double load = num(parts.at("chassis").at(me.chassis), "load_limit", 42);
  double mass = num(parts.at("chassis").at(me.chassis), "mass", 12);
  for (const char *slot : {"weapon", "melee", "module", "booster"}) {
    std::string name = slot == std::string("weapon") ? me.weapon
                       : slot == std::string("melee") ? me.melee
                       : slot == std::string("module") ? me.module
                                                        : me.booster;
    try {
      mass += num(parts.at(slot).at(name), "mass", 0);
    } catch (...) {
    }
  }
  try {
    mass += num(parts.at("generator").at(plist[my_seat].at("loadout").value("generator", "regen")), "mass", 5);
  } catch (...) {
  }
  double speed = base_speed * (1 - 0.18 * mass / load);
  if (me.slow > 0) speed *= 0.55;

  // Zone
  double zhw = half_w, zhh = half_h;
  if (obs.contains("zone") && obs.at("zone").is_object()) {
    zhw = num(obs.at("zone"), "half_width", half_w);
    zhh = num(obs.at("zone"), "half_height", half_h);
  }
  // Predict the zone a few turns ahead (it shrinks linearly from tick 750 to 1800).
  double future_hw = zhw, future_hh = zhh;
  if (rules.contains("zone")) {
    const J &z = rules.at("zone");
    double st = num(z, "start_tick", 750), et = num(z, "end_tick", 1800);
    double fw = num(z, "width", 8) / 2, fh = num(z, "height", 6) / 2;
    double t = tick + 30;
    if (t > st) {
      double f = std::min(1.0, (t - st) / std::max(1.0, et - st));
      future_hw = std::min(zhw, half_w + (fw - half_w) * f);
      future_hh = std::min(zhh, half_h + (fh - half_h) * f);
    }
  }

  // ---- Focus target (shared rule with teammate) ----
  V mid{0, 0};
  for (const Mech *a : allies) mid = mid + a->p;
  mid = mid * (1.0 / allies.size());
  const Mech *focus = nullptr;
  for (const Mech *e : enemies) {
    if (!focus) {
      focus = e;
      continue;
    }
    double he = e->hp + e->barrier, hf = focus->hp + focus->barrier;
    if (he < hf - 40) focus = e;
    else if (std::abs(he - hf) < 40) {
      double de = len(e->p - mid), df = len(focus->p - mid);
      if (de < df - 1e-9 || (std::abs(de - df) <= 1e-9 && e->seat < focus->seat)) {
        if (!(hf < he - 40)) focus = e;
      }
    }
  }

  // nearest enemy
  const Mech *nearest = enemies[0];
  for (const Mech *e : enemies)
    if (len(e->p - me.p) < len(nearest->p - me.p)) nearest = e;

  // ---- Movement: score candidate directions ----
  const auto &shots = obs.contains("shots") && obs.at("shots").is_array() ? obs.at("shots").as_array() : J::array{};
  const J::array empty_arr;
  const auto &fields = obs.contains("fields") && obs.at("fields").is_array() ? obs.at("fields").as_array() : empty_arr;
  const auto &pickups = obs.contains("pickups") && obs.at("pickups").is_array() ? obs.at("pickups").as_array() : empty_arr;

  bool can_fire_soon = me.weapon_cd <= 4;
  double hp_frac = (me.hp) / me.maxhp;
  double pref_lo = 8.5, pref_hi = 13.5;
  if (hp_frac < 0.35) {
    pref_lo = 10.5;
    pref_hi = 16;
  }
  {
    double room = std::max(future_hw, future_hh) * 1.2;
    pref_lo = std::min(pref_lo, std::max(3.5, room));
    pref_hi = std::max(pref_lo + 3, std::min(pref_hi, room + 4));
  }
  int last_fire = memory.is_object() && memory.contains("lf") ? (int)memory.at("lf").as_double() : 0;
  int hunger = std::max(0, (tick - last_fire) / 3);
  double los_w = (can_fire_soon ? 6 : 3) + std::min(hunger, 25) * 0.5;

  // Vantage point: nearest spot with line of sight to the focus, used when we have none now.
  bool have_los = !blocked(me.p, focus->p, 0.12) && len(focus->p - me.p) < 23;
  bool have_vantage = false;
  V vantage{0, 0};
  if (!have_los) {
    double best_cost = 1e18;
    double mzx = std::max(0.6, future_hw - 1.0), mzy = std::max(0.6, future_hh - 1.0);
    for (double r : {pref_lo, (pref_lo + pref_hi) / 2, 6.0, 4.5, 3.0}) {
      for (int k = 0; k < 32; ++k) {
        double a = 2 * M_PI * k / 32;
        V c = focus->p + V{std::cos(a), std::sin(a)} * r;
        if (std::abs(c.x) > std::min(mzx, half_w - 1.0) || std::abs(c.y) > std::min(mzy, half_h - 1.0)) continue;
        if (inside_cover(c, me.radius + 0.15)) continue;
        if (blocked(c, focus->p, 0.15)) continue;
        bool bad = false;
        for (const Mech *e : enemies)
          if (len(e->p - c) < threat_radius(*e) * 0.7) bad = true;
        double cost = len(c - me.p) + (blocked(me.p, c, me.radius) ? 4 : 0) + (bad ? 6 : 0);
        if (cost < best_cost) {
          best_cost = cost;
          vantage = c;
          have_vantage = true;
        }
      }
    }
  }

  bool chased = false;
  for (const Mech *e : enemies)
    if (len(e->p - me.p) < 6.5 && e->weapon != "laser" && e->weapon != "cannon") chased = true;
  auto score_pos = [&](V p, V dir) {
    double s = 0;
    // arena bounds clamp
    p.x = std::clamp(p.x, -half_w + me.radius, half_w - me.radius);
    p.y = std::clamp(p.y, -half_h + me.radius, half_h - me.radius);
    if (inside_cover(p, me.radius)) s -= 50;
    // zone
    double mzx = std::max(0.6, future_hw - 1.2), mzy = std::max(0.6, future_hh - 1.2);
    double ox = std::max(0.0, std::abs(p.x) - mzx), oy = std::max(0.0, std::abs(p.y) - mzy);
    s -= (ox + oy) * 40;
    double cx = std::max(0.0, std::abs(p.x) - (zhw - 0.3)), cy = std::max(0.0, std::abs(p.y) - (zhh - 0.3));
    if (cx + cy > 0) s -= 60 + (cx + cy) * 80;
    // edges (of the arena or the shrinking zone, whichever is tighter): corners are death traps when kiting
    double ex = std::min(half_w, future_hw) - std::abs(p.x), ey = std::min(half_h, future_hh) - std::abs(p.y);
    if (ex < 2.5) s -= (2.5 - ex) * (2.5 - ex) * 2.0;
    if (ey < 2.5) s -= (2.5 - ey) * (2.5 - ey) * 2.0;
    // enemies: keep away from threat range
    for (const Mech *e : enemies) {
      double d = len(e->p + e->v * 3 - p);
      double tr = threat_radius(*e);
      if (e->stagger > 3) tr *= 0.5;
      if (d < tr) s -= (tr - d) * (tr - d) * 4 + (tr - d) * 6;
    }
    // focus target distance / LOS
    double df = len(focus->p - p);
    if (df < pref_lo) s -= (pref_lo - df) * 1.5;
    if (df > pref_hi) s -= (df - pref_hi) * 1.2;
    bool los = !blocked(p, focus->p, 0.12) && df < 23;
    // Peek: be seen by as few non-focus shooters as possible.
    for (const Mech *e : enemies) {
      if (e == focus || e->stagger > 3) continue;
      double w = e->weapon == "laser" ? 3.5 : e->weapon == "cannon" ? 2.5 : e->weapon == "repeater" ? 1.2 : 0.0;
      double reach = e->weapon == "laser" ? 24.5 : e->weapon == "repeater" ? 26 : 40;
      if (w > 0 && len(e->p - p) < reach && !blocked(e->p, p, 0.15)) s -= w;
    }
    if (los) s += los_w;
    else {
      if (have_vantage) s -= 0.9 * len(p - vantage);
      // LOS to the other enemy is worth something
      for (const Mech *e : enemies)
        if (e != focus && !blocked(p, e->p, 0.12) && len(e->p - p) < 23) s += 2;
    }
    // Hide behind a shield-carrying teammate: our own beams pass through it, enemy shots hit its front shield.
    for (const Mech *a : allies) {
      if (a->seat == me.seat || a->module != "shield" || a->stagger > 0) continue;
      if (!(a->shield > 3 || a->module_cd <= 6)) continue;
      for (const Mech *e : enemies) {
        if (e->weapon != "laser" && e->weapon != "cannon" && e->weapon != "repeater") continue;
        V ep = p - e->p;
        double L = len(ep);
        if (L < 2.5) continue;
        V u = ep * (1.0 / L);
        double t = dot(a->p - e->p, u);
        if (t < 1.0 || t > L - 1.0) continue;
        double side = std::abs((a->p.x - e->p.x) * u.y - (a->p.y - e->p.y) * u.x);
        if (side < 1.3) s += e->weapon == "laser" ? 2.5 : 1.5;
      }
    }
    // Stay somewhat near the teammate (support them), but not on top; when chased, run toward the teammate
    for (const Mech *a : allies) {
      if (a->seat == me.seat) continue;
      double da = len(a->p - p);
      if (da > 14) s -= (da - 14) * 0.4;
      if (chased) s -= 0.6 * da;
    }
    // pickups
    for (const J &pk : pickups) {
      bool ready = pk.contains("ready") && pk.at("ready").is_bool() && pk.at("ready").as_bool();
      if (!ready) continue;
      V pp{num(pk, "x"), num(pk, "y")};
      double dpk = len(pp - p);
      std::string kind = pk.value("kind", "repair");
      double w = 0;
      if (kind == "repair") w = (me.maxhp - me.hp) > 50 ? (hp_frac < 0.5 ? 14 : 8) : 1.5;
      else w = me.barrier < 30 ? 6 : 0;
      // don't run into enemies for it
      double de = 1e9;
      for (const Mech *e : enemies) de = std::min(de, len(e->p - pp));
      if (de < 4) w *= 0.3;
      if (w > 0) s += w * std::max(0.0, 1 - dpk / 14.0) + (dpk < 1.0 ? w : 0);
    }
    // incoming shots
    for (const J &sh : shots) {
      std::string kind = sh.value("kind", "");
      if (kind == "slowfield") {
        V lp{num(sh, "x"), num(sh, "y")};
        int owner = sh.contains("owner") ? inum(sh, "owner") : -1;
        if (owner >= 0 && owner < (int)ms.size() && ms[owner].team == me.team) continue;
        double dd = len(lp - p);
        if (dd < 3.4) s -= (3.4 - dd) * 3;
        continue;
      }
      int owner = sh.contains("owner") ? inum(sh, "owner") : -1;
      if (owner >= 0 && owner < (int)ms.size() && ms[owner].team == me.team) continue;
      V sp{num(sh, "x"), num(sh, "y")}, sv{num(sh, "vx"), num(sh, "vy")};
      double ttl = num(sh, "ttl", 20);
      double rr = num(sh, "radius", 0.15) + me.radius + 0.25;
      // closest approach of shot path within next min(ttl,8) ticks to p (we will be near p in ~3 ticks)
      double T = std::min(ttl, 9.0);
      V rel = p - sp;
      double vv = dot(sv, sv);
      double t = vv > 1e-9 ? std::clamp(dot(rel, sv) / vv, 0.0, T) : 0;
      double dmin = len(sp + sv * t - p);
      if (dmin < rr) s -= (rr - dmin) * (kind == "cannon" ? 25 : kind == "missile" ? 12 : kind == "hook" ? 16 : 8);
    }
    // enemy fields
    for (const J &f : fields) {
      int team = f.contains("team") ? inum(f, "team") : -1;
      if (team == me.team) continue;
      V fp{num(f, "x"), num(f, "y")};
      double rad = num(f, "radius", 2.6) + 0.5;
      double dd = len(fp - p);
      if (dd < rad) s -= (rad - dd) * 6 + 4;
    }
    // enemy cannon/laser winding up at us: get off the line (only cannon is dodgeable)
    for (const Mech *e : enemies) {
      if (e->weapon == "laser" && e->stagger == 0 && !blocked(e->p, me.p, 0.15) && len(e->p - me.p) < 26) {
        // strafe across a laser's line of fire: a beam aimed where we stood misses after 4 ticks of sideways motion
        V to = unit(me.p - e->p);
        double lateral = std::abs(dir.x * to.y - dir.y * to.x);
        s += (e->windup > 0 ? 3.0 : 1.4) * lateral;
        if (blocked(e->p, p, 0.3)) s += 1.5;
        continue;
      }
      if (e->weapon != "cannon" || e->stagger > 0) continue;
      if (e->windup > 0) {
        V ad = unit(e->d);
        V rel = p - e->p;
        double along = dot(rel, ad);
        if (along > 0) {
          double side = std::abs(rel.x * ad.y - rel.y * ad.x);
          double need = me.radius + 0.24 + 0.5;
          if (side < need) s -= (need - side) * 40 + 10;
        }
      } else if (e->weapon_cd <= 9 && !blocked(e->p, me.p, 0.24)) {
        // keep strafing across its line of fire so a fresh shot aimed at us misses
        V to = unit(me.p - e->p);
        double lateral = std::abs(dir.x * to.y - dir.y * to.x);
        s += 1.6 * lateral;
        if (blocked(e->p, p, 0.3)) s += 1.5;
      }
    }
    return s;
  };

  double move_scale = me.windup > 0 ? 0.5 : 1.0;
  V best_dir{0, 0};
  double best_score = score_pos(me.p, {0, 0}) + 0.3;  // slight preference to stand still (accuracy irrelevant for laser)
  const int N = 24;
  for (int k = 0; k < N; ++k) {
    double ang = 2 * M_PI * k / N;
    V dir{std::cos(ang), std::sin(ang)};
    V p1 = me.p + dir * (speed * 3 * move_scale);
    V p2 = me.p + dir * (speed * 6 * move_scale);
    double sc = score_pos(p1, dir) * 0.6 + score_pos(p2, dir) * 0.4;
    // collision: if cover blocks the path heavily, skip
    if (blocked(me.p, p1, me.radius * 0.95) && inside_cover(p1, me.radius)) sc -= 20;
    if (sc > best_score) {
      best_score = sc;
      best_dir = dir;
    }
  }

  // ---- Weapons ----
  J order = J::object{};
  bool fire = false, melee = false, activate = false, boost = false;
  // Boost: escape melee threats or the zone.
  if (me.boost_cd <= 1 && me.windup == 0) {
    double need = 19 + (me.weapon_cd <= 6 ? 10 : 0);
    bool danger = false;
    for (const Mech *e : enemies) {
      double d = len(e->p - me.p);
      bool melee_threat = (e->melee_windup > 0 && d < 4.5) || (d < 3.2 && e->melee_cd <= 3) ||
                          (e->melee == "lance" && d < 6.2 && e->melee_cd <= 3);
      if (melee_threat && e->stagger == 0) danger = true;
    }
    double ox = std::abs(me.p.x) - zhw, oy = std::abs(me.p.y) - zhh;
    if ((ox > 0 || oy > 0) && tick > 750) danger = true;
    // cannon about to fire along a line through us, or a shell in flight heading at us
    bool shell = false;
    for (const Mech *e : enemies) {
      if (e->weapon != "cannon" || e->windup <= 0 || e->stagger > 0) continue;
      V ad = unit(e->d), rel = me.p - e->p;
      double along = dot(rel, ad), side = std::abs(rel.x * ad.y - rel.y * ad.x);
      if (along > 0 && side < me.radius + 0.24 + 0.35) shell = true;
    }
    for (const J &sh : shots) {
      if (sh.value("kind", "") != "cannon") continue;
      int owner = sh.contains("owner") ? inum(sh, "owner") : -1;
      if (owner >= 0 && owner < (int)ms.size() && ms[owner].team == me.team) continue;
      V sp{num(sh, "x"), num(sh, "y")}, sv{num(sh, "vx"), num(sh, "vy")};
      double vv = dot(sv, sv);
      if (vv < 1e-9) continue;
      double t = dot(me.p - sp, sv) / vv;
      if (t < 0.5) continue;
      if (len(sp + sv * t - me.p) < me.radius + 0.24 + 0.2) shell = true;
    }
    if (shell) {
      danger = true;
      need = 19;
    }
    if (danger && me.energy >= need && (best_dir.x != 0 || best_dir.y != 0)) boost = true;
  }

  double dash_speed = 0.56;
  try {
    dash_speed = num(parts.at("booster").at(me.booster), "speed", 0.56);
  } catch (...) {
  }
  V my_future = boost ? me.p + best_dir * (dash_speed * 4) : me.p + best_dir * (speed * 2.5);
  V aim = unit(focus->p - me.p);

  auto laser_shot = [&](const Mech *t, V &aim_out) -> bool {
    if (t->out) return false;
    V lead = t->stagger > 4 ? V{0, 0} : t->v * 2.5;
    if (t->dash > 0 && t->stagger == 0) lead = t->v * std::min(3.5, (double)t->dash);
    V tp = t->p + lead;
    double d = len(tp - my_future);
    if (d - t->radius > 23.6) return false;
    if (blocked(my_future, tp, 0.12)) return false;
    if (blocked(me.p, t->p, 0.12) && blocked(my_future, t->p, 0.12)) return false;
    // enemy front shield facing us blocks
    if (t->shield > 4) {
      V toward = unit(my_future - t->p);
      if (dot(unit(t->d), toward) >= 0.4) return false;
    }
    aim_out = unit(tp - my_future);
    return true;
  };

  // Could this enemy have a front shield up toward us when our beam lands (it sees our windup one turn ahead)?
  auto shield_threat = [&](const Mech *t) -> bool {
    if (t->module != "shield" || t->stagger > 3) return false;
    if (t->shield > 4) return true;
    return t->module_cd <= 4 && t->energy >= 16;
  };
  bool laser_ready = me.weapon == "laser" && me.weapon_cd <= 1 && me.energy >= 10 && me.windup == 0 &&
                     me.melee_windup == 0;
  if (me.weapon == "laser" && me.windup == 0 && me.melee_windup == 0) {
    V a1, a2;
    const Mech *other = nullptr;
    for (const Mech *e : enemies)
      if (e != focus) other = e;
    bool f_ok = laser_shot(focus, a1);
    bool o_ok = other && laser_shot(other, a2);
    bool f_sh = shield_threat(focus), o_sh = other && shield_threat(other);
    if (f_ok && !f_sh) {
      aim = a1;
      fire = laser_ready;
    } else if (o_ok && !o_sh) {
      aim = a2;
      fire = laser_ready;
    } else if (f_ok) {
      aim = a1;
      fire = laser_ready;  // bait the shield: it then sits on cooldown for a long while
    } else if (o_ok) {
      aim = a2;
      fire = laser_ready;
    } else {
      aim = unit(focus->p - me.p);
    }
  } else if (me.weapon != "laser") {
    // generic fallback for other ranged weapons
    V tp = focus->p + focus->v * 3;
    aim = unit(tp - me.p);
    fire = me.weapon_cd <= 1 && !blocked(me.p, focus->p, 0.15) && len(focus->p - me.p) < 20;
  }

  // Baton: someone in our face and laser not ready soon.
  if (me.melee_cd <= 1 && me.windup == 0 && me.melee_windup == 0 && me.energy >= 5) {
    for (const Mech *e : enemies) {
      double d = len(e->p + e->v * 4 - (me.p + best_dir * speed * 4));
      if (d < 1.75 && !fire && me.weapon_cd > 3) {
        melee = true;
        aim = unit(e->p + e->v * 2 - me.p);
        break;
      }
    }
  }

  // Missile: target within lock range-ish, reserve energy for the laser.
  if (me.module == "missile" && me.module_cd <= 1 && !melee) {
    double reserve = fire ? 10 + 13 : 13 + 8;
    const Mech *mt = nullptr;
    for (const Mech *e : {focus, nearest}) {
      double d = len(e->p - me.p);
      if (d < 16 && !blocked(me.p, e->p, 0.2)) {
        mt = e;
        break;
      }
    }
    if (mt && me.energy >= reserve) {
      if (fire) {
        // missile launches along the same aim; fine if the laser target is the missile target or close to it
        activate = dot(aim, unit(mt->p - me.p)) > 0.8;
      } else {
        aim = unit(mt->p + mt->v * 4 - me.p);
        activate = true;
      }
    }
  }

  // Slow field: lob it where the focus (or a chaser) will be when it lands (12 ticks of flight).
  J field_target = nullptr;
  if (me.module == "slowfield" && me.module_cd <= 1 && !melee && me.energy >= 18 + (fire ? 10 : 0)) {
    const Mech *ft = nullptr;
    double bestv = -1;
    for (const Mech *e : enemies) {
      if (e->slow > 20) continue;
      bool in_field = false;
      for (const J &f : fields) {
        int team = f.contains("team") ? inum(f, "team") : -1;
        if (team == me.team && len(V{num(f, "x"), num(f, "y")} - e->p) < num(f, "radius", 2.6)) in_field = true;
      }
      if (in_field) continue;
      double d = len(e->p - me.p);
      double v = (e == focus ? 2.0 : 1.0) + (d < 7 ? 2.0 : 0.0) + (len(e->v) < 0.05 ? 1.0 : 0.0);
      if (d < 15 && v > bestv) {
        bestv = v;
        ft = e;
      }
    }
    if (ft) {
      V lp = ft->p + ft->v * 9;
      lp.x = std::clamp(lp.x, -half_w + 0.3, half_w - 0.3);
      lp.y = std::clamp(lp.y, -half_h + 0.3, half_h - 0.3);
      V off = lp - me.p;
      if (len(off) > 13.8) lp = me.p + unit(off) * 13.8;
      field_target = J::array{lp.x, lp.y};
      activate = true;
    }
  }

  // Shield: an enemy cannon / laser is winding up with its line through us -> raise the front shield toward it.
  if (me.module == "shield" && me.module_cd <= 1 && me.energy >= 19 && !melee && me.windup == 0) {
    const Mech *shooter = nullptr;
    for (const Mech *e : enemies) {
      if ((e->weapon != "cannon" && e->weapon != "laser") || e->windup <= 0 || e->stagger > 0) continue;
      V ad = unit(e->d), rel = me.p - e->p;
      double along = dot(rel, ad), side = std::abs(rel.x * ad.y - rel.y * ad.x);
      if (along > 0 && side < me.radius + 0.5) shooter = e;
    }
    if (shooter) {
      V to = unit(shooter->p - me.p);
      if (fire && dot(aim, to) < 0.75) fire = false;
      if (!fire) aim = to;
      activate = true;
    }
  }

  if (len(aim) < 1e-9) aim = {me.team == 0 ? 1.0 : -1.0, 0};
  if (!memory.is_object()) memory = J::object{};
  if (fire || !memory.contains("lf")) memory["lf"] = (double)tick;
  order["move"] = J::array{best_dir.x, best_dir.y};
  order["aim"] = J::array{aim.x, aim.y};
  order["fire"] = fire;
  order["melee"] = melee;
  order["activate"] = activate;
  order["boost"] = boost;
  if (!field_target.is_null()) order["target"] = field_target;
  (void)memory;
  return order;
}
}  // namespace

int main() {
  return me_step_worker::run([](const J &obs, J &memory) {
    J mem = memory;
    J out = step(obs, mem);
    return std::make_pair(out, mem);
  });
}
