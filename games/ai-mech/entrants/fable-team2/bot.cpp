// Fable mech: generic ranged + melee brawler with candidate-move scoring, lead aiming, shield/missile/slowfield use.
#include "include/json.hpp"
#include "include/step_worker.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>
using J = mini_json::Json;
using std::string;
using std::vector;

struct V { double x = 0, y = 0; };
static inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y}; }
static inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y}; }
static inline V operator*(V a, double s) { return {a.x * s, a.y * s}; }
static inline double dot(V a, V b) { return a.x * b.x + a.y * b.y; }
static inline double len(V a) { return std::sqrt(dot(a, a)); }
static inline V unit(V a) { double l = len(a); return l > 1e-9 ? a * (1 / l) : V{0, 0}; }

struct Rect { V c, h; };

static double rectEntry(V s, V d, const Rect &b, double pad) {
  double enter = 0, leave = 1;
  for (int axis = 0; axis < 2; ++axis) {
    double off = axis == 0 ? s.x - b.c.x : s.y - b.c.y;
    double ext = (axis == 0 ? b.h.x : b.h.y) + pad;
    double sp = axis == 0 ? d.x : d.y;
    if (sp == 0) { if (std::abs(off) >= ext) return 2; continue; }
    double a = (-ext - off) / sp, c = (ext - off) / sp;
    enter = std::max(enter, std::min(a, c));
    leave = std::min(leave, std::max(a, c));
    if (enter >= leave) return 2;
  }
  return enter;
}
static double circleEntry(V s, V d, V c, double r) {
  V off = s - c;
  double cc = dot(off, off) - r * r;
  if (cc < 0) return 0;
  double a = dot(d, d), b = dot(off, d);
  if (a == 0 || b >= 0) return 2;
  double disc = b * b - a * cc;
  if (disc < 0) return 2;
  double e = (-b - std::sqrt(disc)) / a;
  return e <= 1 ? e : 2;
}
static double segDist(V p, V a, V b) {
  V ab = b - a; double l2 = dot(ab, ab);
  double t = l2 > 1e-12 ? std::clamp(dot(p - a, ab) / l2, 0.0, 1.0) : 0;
  return len(p - (a + ab * t));
}

struct Mech {
  int seat = 0, team = 0; V p, v, aim; double hp = 0, maxhp = 0, barrier = 0; bool out = false;
  string chassis, weapon, melee, module, booster, generator;
  int weapon_cd = 0, melee_cd = 0, module_cd = 0, boost_cd = 0, windup = 0, mwind = 0, shield = 0, dash = 0, stagger = 0,
      immune = 0, slow = 0, pull = 0, pulledBy = -1, edelay = 0;
  double strain = 0, stability = 0, energy = 0, capacity = 0, radius = 0, speed = 0;
};
struct Shot { V p, v; string kind; int owner = 0, ttl = 0; double radius = 0, dmg = 0; };

static double num(const J &j, const char *k) { return j.at(k).as_double(); }
static int inum(const J &j, const char *k) { return j.contains(k) && j.at(k).is_number() ? (int)j.at(k).as_double() : 0; }

struct World {
  vector<Rect> cover; V half; int tick = 0; vector<Mech> m; int me = 0;
  bool hasZone = false; int zs = 0, ze = 1; V zlast;
  V zoneAt(int t) const {
    if (!hasZone || t <= zs) return half;
    if (t >= ze) return zlast;
    double f = double(t - zs) / double(ze - zs);
    return half + (zlast - half) * f;
  }
  bool blocked(V a, V b, double pad) const {
    for (const Rect &r : cover) if (rectEntry(a, b - a, r, pad) < 1) return true;
    return false;
  }
  bool inCover(V p, double pad) const {
    for (const Rect &r : cover) if (std::abs(p.x - r.c.x) < r.h.x + pad && std::abs(p.y - r.c.y) < r.h.y + pad) return true;
    return false;
  }
  V moveAxis(V pos, V delta, double radius, int self) const {
    V target = pos + delta;
    target.x = std::clamp(target.x, -half.x + radius, half.x - radius);
    target.y = std::clamp(target.y, -half.y + radius, half.y - radius);
    delta = target - pos;
    double travel = std::max(std::abs(delta.x), std::abs(delta.y));
    if (travel == 0) return pos;
    double col = 2;
    for (const Rect &r : cover) col = std::min(col, rectEntry(pos, delta, r, radius));
    for (const Mech &o : m) {
      if (o.seat == self || o.out) continue;
      col = std::min(col, circleEntry(pos, delta, o.p, radius + o.radius));
    }
    double frac = col <= 1 ? std::max(0.0, col - 1e-4 / travel) : 1;
    return pos + delta * frac;
  }
  V moveStep(V pos, V d, double radius, int self) const {
    pos = moveAxis(pos, {d.x, 0}, radius, self);
    return moveAxis(pos, {0, d.y}, radius, self);
  }
};

static std::pair<J, J> step(const J &obs, J &memory) {
  World w;
  const J &rules = obs.at("rules");
  const J &parts = rules.at("parts");
  const J &stage = rules.at("stage");
  w.half = {num(stage, "width") / 2, num(stage, "height") / 2};
  for (const J &r : stage.at("cover").as_array())
    w.cover.push_back({{num(r, "x"), num(r, "y")}, {num(r, "width") / 2, num(r, "height") / 2}});
  w.tick = inum(obs, "tick");
  if (rules.contains("zone")) {
    const J &z = rules.at("zone");
    w.hasZone = true; w.zs = inum(z, "start_tick"); w.ze = inum(z, "end_tick");
    w.zlast = {num(z, "width") / 2, num(z, "height") / 2};
  }
  double slowdown = rules.contains("impact") ? num(rules.at("impact"), "weight_slowdown") : 0;
  for (const J &p : obs.at("players").as_array()) {
    Mech q;
    q.seat = inum(p, "seat"); q.team = inum(p, "team");
    q.p = {num(p, "x"), num(p, "y")}; q.v = {num(p, "vx"), num(p, "vy")}; q.aim = {num(p, "dx"), num(p, "dy")};
    q.hp = num(p, "hp"); q.maxhp = num(p, "max_hp"); q.out = p.at("out").as_bool();
    q.barrier = p.contains("barrier") ? num(p, "barrier") : 0;
    const J &lo = p.at("loadout");
    q.chassis = lo.at("chassis").as_string(); q.weapon = lo.at("weapon").as_string(); q.melee = lo.at("melee").as_string();
    q.module = lo.at("module").as_string(); q.booster = lo.at("booster").as_string(); q.generator = lo.at("generator").as_string();
    q.weapon_cd = inum(p, "weapon_cd"); q.melee_cd = inum(p, "melee_cd"); q.module_cd = inum(p, "module_cd");
    q.boost_cd = inum(p, "boost_cd"); q.windup = inum(p, "windup"); q.mwind = inum(p, "melee_windup");
    q.shield = inum(p, "shield"); q.dash = inum(p, "dash"); q.stagger = inum(p, "stagger"); q.immune = inum(p, "stagger_immune");
    q.slow = inum(p, "slow"); q.pull = inum(p, "pull_ticks"); q.edelay = inum(p, "energy_delay");
    q.pulledBy = p.contains("pulled_by") && p.at("pulled_by").is_number() ? (int)p.at("pulled_by").as_double() : -1;
    q.strain = p.contains("strain") ? num(p, "strain") : 0; q.stability = p.contains("stability") ? num(p, "stability") : 50;
    q.energy = p.contains("energy") ? num(p, "energy") : 0; q.capacity = p.contains("capacity") ? num(p, "capacity") : 0;
    const J &ch = parts.at("chassis").at(q.chassis);
    q.radius = num(ch, "radius");
    double mass = num(ch, "mass") + num(parts.at("weapon").at(q.weapon), "mass") + num(parts.at("melee").at(q.melee), "mass") +
                  num(parts.at("module").at(q.module), "mass") + num(parts.at("booster").at(q.booster), "mass") +
                  num(parts.at("generator").at(q.generator), "mass");
    q.speed = num(ch, "speed") * (1 - slowdown * mass / num(ch, "load_limit"));
    w.m.push_back(q);
  }
  w.me = inum(obs, "seat");
  const Mech me = w.m[w.me];
  if (!memory.is_object()) memory = J::object{};
  if (me.out) return {J(nullptr), memory};
  vector<int> en; int mate = -1;
  for (const Mech &q : w.m) {
    if (q.out) continue;
    if (q.team != me.team) en.push_back(q.seat); else if (q.seat != me.seat) mate = q.seat;
  }
  if (en.empty()) return {J(nullptr), memory};

  vector<Shot> shots;
  if (obs.contains("shots"))
    for (const J &s : obs.at("shots").as_array()) {
      Shot q; q.p = {num(s, "x"), num(s, "y")}; q.v = {num(s, "vx"), num(s, "vy")}; q.kind = s.at("kind").as_string();
      q.owner = inum(s, "owner"); q.ttl = inum(s, "ttl");
      if (q.owner < 0 || q.owner >= (int)w.m.size() || w.m[q.owner].team == me.team) continue;
      if (parts.at("weapon").contains(q.kind) && q.kind != "laser") {
        const J &sp = parts.at("weapon").at(q.kind); q.radius = sp.contains("radius") ? num(sp, "radius") : 0.15; q.dmg = num(sp, "damage");
      } else if (parts.at("module").contains(q.kind)) {
        const J &sp = parts.at("module").at(q.kind); q.radius = sp.contains("radius") ? num(sp, "radius") : 0.15;
        q.dmg = sp.contains("damage") ? num(sp, "damage") : 25;
      }
      shots.push_back(q);
    }

  // ---- part specs ----
  const J &wsp = parts.at("weapon").at(me.weapon);
  bool laser = me.weapon == "laser";
  double wSpeed = wsp.contains("speed") ? num(wsp, "speed") : 1;
  int wWind = inum(wsp, "windup");
  double wEnergy = wsp.contains("energy") ? num(wsp, "energy") : 0;
  double wRad = laser ? num(wsp, "width") / 2 : (wsp.contains("radius") ? num(wsp, "radius") : 0.15);
  double wRange = laser ? num(wsp, "range") : wSpeed * inum(wsp, "ttl");
  const J &msp = parts.at("melee").at(me.melee);
  double mRange = num(msp, "range"), mArc = num(msp, "arc_cos"), mEnergy = num(msp, "energy");
  int mWind = inum(msp, "windup");
  bool pierce = msp.contains("pierce_shield") && msp.at("pierce_shield").as_bool();
  double lunge = msp.contains("lunge_speed") ? num(msp, "lunge_speed") : 0;
  bool pile = msp.contains("stagger_multiplier");
  const J &bsp = parts.at("booster").at(me.booster);
  double dashSpeed = num(bsp, "speed"), dashEnergy = num(bsp, "energy"); int dashDur = inum(bsp, "duration");
  double chargeMove = num(parts.at("chassis").at(me.chassis), "charge_move");
  double shieldArc = parts.at("module").contains("shield") ? num(parts.at("module").at("shield"), "arc_cos") : 0.45;
  (void)mArc;
  // energy kept back for the front shield while an enemy cannon can fire at me
  // (shield when it is off cooldown, otherwise a dash out of the shell's path: both beat a laser shot per energy)
  double shieldReserve = 0;
  for (int s : en) {
    const Mech &e = w.m[s];
    if (e.weapon != "cannon" || e.weapon_cd > 30 || e.energy < 8) continue;
    bool shieldSoon = me.module == "shield" && me.module_cd <= 24;
    bool dashSoon = me.boost_cd <= 24;
    if (shieldSoon) shieldReserve = std::max(shieldReserve, num(parts.at("module").at("shield"), "energy"));
    else if (dashSoon) shieldReserve = std::max(shieldReserve, dashEnergy);
  }
  // a brawler closing in with a heavy melee: keep a dash ready to step out of the swing
  for (int s : en) {
    const Mech &e = w.m[s];
    if (e.melee == "baton" || e.stagger > 6) continue;
    if (len(e.p - me.p) < 5.2 && e.melee_cd <= 15 && me.boost_cd <= 15 && e.energy >= 10) shieldReserve = std::max(shieldReserve, dashEnergy);
  }

  // ---- focus target (shared rule with teammate) ----
  V mid = mate >= 0 ? (me.p + w.m[mate].p) * 0.5 : me.p;
  auto eff = [&](int s) { return w.m[s].hp + w.m[s].barrier; };
  int focus = en[0];
  if (en.size() == 2) {
    int a = en[0], b = en[1];
    bool sa = w.m[a].stagger > 0, sb = w.m[b].stagger > 0;
    if (sa != sb) focus = sa ? a : b;
    else {
      double ka = eff(a) + 25.0 * len(w.m[a].p - mid), kb = eff(b) + 25.0 * len(w.m[b].p - mid);
      focus = std::abs(ka - kb) > 1e-9 ? (ka < kb ? a : b) : std::min(a, b);
    }
  }
  const Mech &tg = w.m[focus];

  // ---- prediction ----
  auto predict = [&](const Mech &t, int n) -> V {
    V pos = t.p;
    if (t.stagger > 0) return pos;
    if (t.pull > 0 && t.pulledBy >= 0 && !w.m[t.pulledBy].out) {
      const Mech &src = w.m[t.pulledBy];
      double d = len(src.p - pos);
      double mv = std::min(0.42 * std::min(n, t.pull), std::max(0.0, d - t.radius - src.radius));
      return pos + unit(src.p - pos) * mv;
    }
    bool lancing = t.mwind > 0 && t.melee == "lance";
    for (int k = 1; k <= n; ++k) {
      V sv = t.v;
      if (lancing) sv = k <= t.mwind - 1 ? t.aim * 0.7 : V{0, 0};
      else if (t.dash > 0 && k > t.dash - 1) sv = unit(t.v) * t.speed;
      pos = w.moveStep(pos, sv, t.radius, t.seat);
    }
    return pos;
  };
  auto shieldFacing = [&](const Mech &t, V from, int ticks) {
    return t.shield > ticks && dot(unit(from - t.p), t.aim) >= shieldArc - 0.12;
  };

  // ---- shot planning: aim with lead from my predicted muzzle position ----
  auto planShot = [&](const Mech &t, V mv, V &aimOut) -> bool {
    V O = me.p;
    int chargeTicks = wWind;
    for (int k = 1; k <= chargeTicks; ++k) O = w.moveStep(O, mv * (me.speed * chargeMove), me.radius, me.seat);
    if (laser) O = w.moveStep(O, mv * me.speed, me.radius, me.seat);
    int n = wWind + 1;
    V tp = predict(t, n);
    // a beam is wide enough to cover "keeps going" and "stops" at once when it leads by about half the velocity
    if (laser && t.stagger == 0 && t.pull == 0 && !(t.mwind > 0 && t.melee == "lance"))
      tp = t.p + (tp - t.p) * (t.dash > 1 ? 0.85 : 0.55);
    if (!laser) {
      for (int it = 0; it < 3; ++it) {
        double d = std::max(0.0, len(tp - O) - (t.radius + wRad));
        n = wWind + std::max(1, (int)std::ceil(d / wSpeed));
        tp = predict(t, n);
      }
    }
    double d = len(tp - O);
#ifdef DBG
    std::cerr << "[shot s" << t.seat << " d" << d << " rng" << (d > wRange - 0.4) << " blk" << w.blocked(O, tp, wRad + 0.03) << " shf" << shieldFacing(t, O, n - 1) << "]";
#endif
    if (d > wRange - 0.4 || d < 1e-6) return false;
    if (w.blocked(O, tp, wRad + 0.03)) return false;
    if (shieldFacing(t, O, n - 1)) return false;
    aimOut = unit(tp - O);
    return true;
  };

  // ---- melee planning ----
  auto planMelee = [&](const Mech &t, bool withDash, V &aimOut) -> bool {
    int n = mWind + 1;
    V tp = predict(t, n);
    double approach = lunge > 0 ? lunge * mWind + me.speed : (withDash ? dashSpeed * dashDur + me.speed * (n - dashDur) : me.speed * n);
    if (me.slow > 0 && lunge == 0 && !withDash) approach *= 0.6;
    double d = len(tp - me.p);
    double contact = me.radius + t.radius + 0.02;
    double dEnd = std::max(contact, d - approach);
    bool still = t.stagger >= n || (t.pull >= n);
    bool committed = t.mwind > 0 || t.windup > 0 || t.slow > 6 || dot(t.v, me.p - t.p) > 0.02 || t.chassis == "heavy";
    double margin = still ? 0.1 : (len(t.v) > 0.05 ? (committed ? 0.5 : 1.1) : 0.3);
    if (!still && me.energy < mEnergy + shieldReserve) return false;
    if (dEnd > mRange - margin) return false;
    if (w.blocked(me.p, tp, 0.25)) return false;
    if (!pierce && shieldFacing(t, me.p, n - 1)) return false;
    aimOut = unit(tp - me.p);
    return true;
  };

  J order = J::object{};
  V aim = unit(tg.p - me.p);
  if (len(aim) < 1e-9) aim = {me.team == 0 ? 1.0 : -1.0, 0};
  bool doFire = false, doMelee = false, doBoost = false, doActivate = false;
  V forcedMove{0, 0}; bool hasForced = false;
  bool canStart = me.windup == 0 && me.mwind == 0 && me.stagger <= 1;

  // ---- melee decision ----
  int meleeSeat = -1;
  if (canStart && me.melee_cd <= 1 && me.energy >= mEnergy) {
    // prefer staggered targets (pilebunker doubles), then focus, then other
    vector<int> cand = en;
    std::sort(cand.begin(), cand.end(), [&](int a, int b) {
      int ka = (w.m[a].stagger >= mWind + 2 ? 0 : 2) + (a == focus ? 0 : 1), kb = (w.m[b].stagger >= mWind + 2 ? 0 : 2) + (b == focus ? 0 : 1);
      return ka < kb;
    });
    for (int s : cand) {
      const Mech &t = w.m[s];
      V a;
      if (planMelee(t, false, a)) { doMelee = true; aim = a; meleeSeat = s; break; }
      bool dashOk = lunge == 0 && me.boost_cd <= 1 && me.energy >= mEnergy + dashEnergy;
      bool worth = (pile && t.stagger >= mWind + 2) || t.pull >= mWind + 1 || (t.stagger >= mWind + 1);
      if (dashOk && worth && planMelee(t, true, a)) { doMelee = true; doBoost = true; aim = a; meleeSeat = s; break; }
    }
  }
  if (doMelee) { memory["mt"] = meleeSeat; }
  // while winding a melee: chase the remembered target
  if (me.mwind > 0 && memory.contains("mt")) {
    int s = inum(memory, "mt");
    if (s >= 0 && s < (int)w.m.size() && !w.m[s].out) {
      V tp = predict(w.m[s], me.mwind);
      V dvec = tp - me.p;
      double d = len(dvec);
      hasForced = true;
      forcedMove = d > me.radius + w.m[s].radius + 0.25 ? unit(dvec) : V{0, 0};
    }
  }
  if (doMelee) {
    V tp = predict(w.m[meleeSeat], mWind + 1);
    V dvec = tp - me.p;
    hasForced = true;
    forcedMove = len(dvec) > me.radius + w.m[meleeSeat].radius + 0.25 ? unit(dvec) : V{0, 0};
  }

  // ---- shield threat detection ----
  int shieldFrom = -1;
  bool hasShield = me.module == "shield";
  bool shieldReady = hasShield && me.module_cd <= 1 && me.energy >= num(parts.at("module").at("shield"), "energy") && me.stagger <= 1 && me.shield <= 1;
  if (hasShield) {
    // hard threats (>= 30 damage, or an energy drain) always deserve the shield; soft ones only with energy to spare
    double worst = 0, softNeed = 1e9; int softFrom = -1;
    bool energyBuild = wEnergy > 0 && wWind < 4;
    // several ranged attackers with a clear line on me: 30 ticks of front shield saves more than the energy buys in shots
    int rangedOnMe = 0;
    for (int s : en) {
      const Mech &e = w.m[s];
      if (e.stagger > 1 || e.weapon == "shotgun") continue;
      double d = len(e.p - me.p);
      if (d > (e.weapon == "laser" ? 24.0 : 22.0) || w.blocked(e.p, me.p, 0.1)) continue;
      ++rangedOnMe;
    }
    bool barrage = rangedOnMe >= 2 && me.energy >= 42;
    double shieldCost = num(parts.at("module").at("shield"), "energy");
    auto soft = [&](int from, double need) { if (need < softNeed) { softNeed = need; softFrom = from; } };
    for (int s : en) {
      const Mech &e = w.m[s];
      double threat = 0;
      V toMe = me.p - e.p; double d = len(toMe);
      if (e.windup > 0 && (e.weapon == "cannon" || e.weapon == "laser")) {
        double along = dot(toMe, e.aim);
        double off = std::abs(toMe.x * e.aim.y - toMe.y * e.aim.x);
        if (along > 0 && off < me.radius + 0.9 && !w.blocked(e.p, me.p, 0.1)) {
          if (e.weapon == "cannon") threat = 55; else soft(s, barrage ? shieldCost : 33);
        }
      }
      if (e.mwind > 0 && e.melee != "pulseblade") {
        const J &es = parts.at("melee").at(e.melee);
        double reach = num(es, "range") + (e.melee == "lance" ? 0.7 * e.mwind : e.speed * e.mwind) + 0.4;
        if (d < reach && dot(unit(toMe), e.aim) > num(es, "arc_cos") - 0.25)
          threat = std::max(threat, es.contains("drain") ? 30.0 : num(es, "damage"));
      }
      if (threat > worst) { worst = threat; shieldFrom = s; }
    }
    for (const Shot &sh : shots) {
      if (sh.kind == "slowfield" || sh.dmg < (barrage ? 10 : 15)) continue;
      V rel = me.p - sh.p; double sp = len(sh.v);
      if (sp < 1e-6) continue;
      double along = dot(rel, sh.v) / sp, off = std::abs(rel.x * sh.v.y - rel.y * sh.v.x) / sp;
      if (!(along > 0 && along < sp * 7 + 1.6 && off < me.radius + sh.radius + 0.6)) continue;
      if (sh.dmg >= 30) { if (sh.dmg > worst) { worst = sh.dmg; shieldFrom = sh.owner; } }
      else soft(sh.owner, barrage ? shieldCost : (sh.kind == "hook" ? 45 : (energyBuild ? 0.8 * me.capacity : 40)));
    }
    if (worst < 30) shieldFrom = softFrom >= 0 && me.energy >= softNeed ? softFrom : -1;
  }
  bool shieldNow = shieldReady && shieldFrom >= 0;
  bool shieldUp = me.shield > 3;

  // ---- candidate movement scoring ----
  bool kiter = me.chassis == "light" && (laser || me.weapon == "repeater");
  bool brawler = me.chassis == "heavy" && (me.weapon == "repeater" || me.weapon == "shotgun");
  double Dstar = kiter ? 13 : (laser ? 7.5 : (brawler ? 1.7 : 5.5));
  if (tg.stagger > 0 || tg.pull > 0) Dstar = std::min(Dstar, 1.8);
  bool weaponSoon = me.weapon_cd <= 9;
  const int K = 12;
  V zoneSoon = w.zoneAt(w.tick + 30);
  // goal to regain line of sight
  bool haveGoal = false; V goal;
  if (w.blocked(me.p, tg.p, wRad + 0.05)) {
    double bestC = 1e9;
    for (int r = 0; r < 3; ++r)
      for (int i = 0; i < 24; ++i) {
        double ang = i * (M_PI / 12), rad = std::max(3.0, Dstar) + r * 3.0;
        V q = tg.p + V{std::cos(ang), std::sin(ang)} * rad;
        if (std::abs(q.x) > zoneSoon.x - 1 || std::abs(q.y) > zoneSoon.y - 1) continue;
        if (w.inCover(q, me.radius + 0.1) || w.blocked(q, tg.p, 0.35)) continue;
        double c = len(q - me.p) + (w.blocked(me.p, q, me.radius) ? 7 : 0);
        if (memory.contains("gx") && len(q - V{num(memory, "gx"), num(memory, "gy")}) < 1.0) c -= 2.5;
        if (c < bestC) { bestC = c; goal = q; haveGoal = true; }
      }
  }
  if (haveGoal) { memory["gx"] = goal.x; memory["gy"] = goal.y; } else if (memory.contains("gx")) { memory.erase("gx"); memory.erase("gy"); }
  // pickup choice
  bool havePk = false; V pkPos; double pkW = 0;
  if (obs.contains("pickups")) {
    double bestS = 0;
    for (const J &pk : obs.at("pickups").as_array()) {
      bool ready = pk.at("ready").as_bool();
      double ta = 0;
      if (!ready) { if (!pk.at("next_tick").is_number()) continue; ta = pk.at("next_tick").as_double() - w.tick; }
      V pp{num(pk, "x"), num(pk, "y")};
      if (std::abs(pp.x) > zoneSoon.x || std::abs(pp.y) > zoneSoon.y) continue;
      double d = len(pp - me.p), eta = d / me.speed;
      if (ta > eta + 36 || d > 11) continue;
      bool shieldKind = pk.at("kind").as_string() == "shield";
      double value = shieldKind ? (70 - me.barrier) : std::min(90.0, me.maxhp - me.hp);
      value += 12;
      if (value < 38) continue;
      double etaE = 1e9;
      for (int s : en) etaE = std::min(etaE, std::max(0.0, len(pp - w.m[s].p) - 1.2) / w.m[s].speed);
      if (ready && etaE < eta - 12) continue;
      if (mate >= 0) {
        const Mech &mt = w.m[mate];
        double etaM = len(pp - mt.p) / mt.speed;
        double valueM = shieldKind ? (70 - mt.barrier) : std::min(90.0, mt.maxhp - mt.hp);
        if (etaM < eta - 6 && valueM >= 30) continue;
      }
      double sc = value / (eta + 40);
      if (sc > bestS) { bestS = sc; havePk = true; pkPos = pp; pkW = std::clamp(value / 70.0, 0.5, 1.3) * 2.4; }
    }
  }
  int strafe = memory.contains("sf") ? inum(memory, "sf") : (me.seat % 2 ? 1 : -1);
  if (strafe == 0) strafe = 1;
  if ((obs.at("turn").as_int() + me.seat * 7) % 37 == 0) strafe = -strafe;

  // stuck detection: frozen while wanting to get somewhere -> take a sideways detour for a while
  int turnNo = (int)obs.at("turn").as_int();
  int stuck = memory.contains("st") ? inum(memory, "st") : 0;
  if (memory.contains("px") && len(me.p - V{num(memory, "px"), num(memory, "py")}) < 0.03 && me.stagger == 0 && me.pull == 0) ++stuck; else stuck = 0;
  memory["px"] = me.p.x; memory["py"] = me.p.y;
  bool frustrated = haveGoal || (havePk && len(pkPos - me.p) > 1.0);
  int detourUntil = memory.contains("du") ? inum(memory, "du") : 0;
  if (stuck >= 4 && frustrated && turnNo >= detourUntil) {
    detourUntil = turnNo + 7; stuck = 0; strafe = -strafe;
    memory["du"] = detourUntil; memory["ds"] = strafe;
  }
  memory["st"] = stuck;
  bool detour = turnNo < detourUntil;
  V detourDir{0, 0};
  if (detour) {
    V nav = unit((havePk ? pkPos : (haveGoal ? goal : tg.p)) - me.p);
    int ds = memory.contains("ds") ? inum(memory, "ds") : 1;
    detourDir = V{-nav.y * ds, nav.x * ds};
  }
  bool enemyHeavy = false;
  for (int s : en) if (w.m[s].chassis == "heavy") enemyHeavy = true;
  double navW = havePk ? 0.25 : 1.0;
  // slowed inside an enemy field while a heavy-melee enemy is near means a free hit on me: get out, dashing if needed
  double fieldDanger = 1.0;
  for (int s : en) if (w.m[s].melee != "baton" && len(w.m[s].p - me.p) < 7.5) fieldDanger = 2.6;
  auto evalCand = [&](V dir, bool dash) -> double {
    V P[K + 1]; P[0] = me.p;
    V pos = me.p;
    for (int k = 1; k <= K; ++k) {
      double sp = (dash && k <= dashDur) ? dashSpeed : me.speed * (me.slow >= k ? 0.55 : 1.0);
      pos = w.moveStep(pos, dir * sp, me.radius, me.seat);
      P[k] = pos;
    }
    V E = P[6];
    double sc = 0;
    // zone
    double ox = std::max(0.0, std::abs(E.x) - (zoneSoon.x - 1.3)), oy = std::max(0.0, std::abs(E.y) - (zoneSoon.y - 1.3));
    sc -= 35 * (ox + oy);
    // walls
    sc -= 2.0 * (std::max(0.0, 1.6 - (w.half.x - std::abs(E.x))) + std::max(0.0, 1.6 - (w.half.y - std::abs(E.y))));
    // target distance
    V tp6 = predict(tg, 6);
    double d = len(E - tp6);
    sc -= navW * 1.2 * std::abs(d - Dstar);
    if (haveGoal) sc -= navW * 1.6 * len(E - goal);
    else if (weaponSoon) sc += navW * (w.blocked(E, tp6, wRad + 0.05) ? -5 : 3);
    if (detour) sc += 9 * dot(dir, detourDir) - (len(dir) < 0.5 ? 10 : 0);
    // fight one ranged enemy at a time: prefer spots the other one cannot see, and duck between my own shots
    if (!kiter && !havePk)
      for (int s : en) {
        const Mech &e = w.m[s];
        if (e.weapon == "shotgun" || e.stagger > 3) continue;
        V ep = predict(e, 6);
        double de = len(E - ep);
        if (de > 23 || de < 3.5) continue;
        bool hidden = w.blocked(E, ep, 0.15);
        if (s != focus) { if (!hidden) sc -= 3.5; }
        else if (!weaponSoon && !haveGoal && hidden && me.weapon_cd >= 12) sc += 1.5;
      }
    if (kiter)
      for (int s : en) {
        double de = len(E - predict(w.m[s], 6));
        double dangerR = num(parts.at("melee").at(w.m[s].melee), "range") + (w.m[s].melee == "lance" ? 4.2 : 0) + 2.5;
        if (de < dangerR) sc -= 2.5 * (dangerR - de) * (dangerR - de);
      }
    // shots in flight
    for (const Shot &sh : shots) {
      if (sh.kind == "slowfield") {
        if (sh.ttl <= 8 && len(E - sh.p) < 2.9) sc -= 14;
        continue;
      }
      if (shieldUp && dot(unit(sh.p - me.p), me.aim) >= shieldArc) continue;
      double hitR = me.radius + sh.radius + (sh.kind == "missile" ? 0.35 : 0.08);
      for (int k = 1; k <= std::min(K, sh.ttl); ++k) {
        V a = sh.p + sh.v * (k - 1), b = sh.p + sh.v * k;
        if (w.blocked(a, b, sh.radius)) break;
        if (segDist(P[k], a, b) <= hitR) { sc -= sh.dmg * (sh.kind == "hook" ? 1.0 : 1.15) + (sh.kind == "cannon" ? 12 : 0); break; }
      }
    }
    // charging enemies and melee windups
    for (int s : en) {
      const Mech &e = w.m[s];
      bool covered = (shieldNow && s == shieldFrom) || (shieldUp && dot(unit(e.p - me.p), me.aim) >= shieldArc);
      if (e.windup > 0 && !covered) {
        V Oe = e.p + e.v * e.windup;
        if (e.weapon == "cannon") {
          double cs = num(parts.at("weapon").at("cannon"), "speed"), cr = num(parts.at("weapon").at("cannon"), "radius");
          for (int k = e.windup; k <= K; ++k) {
            V a = Oe + e.aim * (cs * (k - e.windup)), b = Oe + e.aim * (cs * (k - e.windup + 1));
            if (w.blocked(a, b, cr)) break;
            if (segDist(P[k], a, b) <= me.radius + cr + 0.1) { sc -= 68; break; }
          }
        } else if (e.weapon == "laser") {
          int k = std::min(K, e.windup);
          V b = Oe + e.aim * 24.0;
          if (segDist(P[k], Oe, b) <= me.radius + 0.13 && !w.blocked(Oe, P[k], 0.1)) sc -= 17;
        }
      }
      if (e.mwind > 0 && e.mwind <= K && !(covered && e.melee != "pulseblade")) {
        const J &es = parts.at("melee").at(e.melee);
        V A = e.melee == "lance" ? e.p + e.aim * (0.7 * std::max(0, e.mwind - 1)) : e.p + e.v * e.mwind;
        V rel = P[e.mwind] - A;
        if (len(rel) <= num(es, "range") + 0.12 && dot(unit(rel), e.aim) >= num(es, "arc_cos") - 0.04)
          sc -= num(es, "damage") + (me.strain + num(es, "impact") >= me.stability && me.immune == 0 ? 25 : 5) + (es.contains("drain") ? 15 : 0);
      }
    }
    // enemy slow fields
    if (obs.contains("fields"))
      for (const J &f : obs.at("fields").as_array()) {
        if (inum(f, "team") == me.team) continue;
        V fp{num(f, "x"), num(f, "y")}; double fr = num(f, "radius");
        if (len(E - fp) < fr + 0.15) sc -= 12 * fieldDanger;
        if (len(P[3] - fp) < fr + 0.15) sc -= 6 * fieldDanger;
      }
    // teammate spacing
    if (mate >= 0) {
      double dm = len(E - w.m[mate].p);
      if (dm < 2.4) sc -= (2.4 - dm) * 6;
      if (dm > 8) sc -= (dm - 8) * 0.7;
      if (brawler && enemyHeavy && w.m[mate].chassis == "light" && dm > 6.5) sc -= (dm - 6.5) * 1.8;   // team mode: do not outrun the support when they have a heavy that dives
    }
    if (havePk) sc -= pkW * len(E - pkPos);
    if (memory.contains("mx")) sc += 0.25 * dot(dir, V{num(memory, "mx"), num(memory, "my")});
    // strafe bias
    V tdir = unit(tg.p - me.p);
    sc += 0.6 * strafe * (tdir.x * dir.y - tdir.y * dir.x);
    return sc;
  };

  V bestDir{0, 0}; double bestScore = -1e18, bestDash = -1e18; V bestDashDir{0, 0};
  bool mayDash = me.boost_cd <= 1 && me.energy >= dashEnergy && me.stagger <= 1 && me.pull == 0 && !doBoost;
  if (!hasForced) {
    for (int i = -1; i < 16; ++i) {
      V dir = i < 0 ? V{0, 0} : V{std::cos(i * M_PI / 8), std::sin(i * M_PI / 8)};
      double s = evalCand(dir, false);
      if (i < 0) s -= 0.3;
      if (s > bestScore) { bestScore = s; bestDir = dir; }
      if (mayDash && i >= 0) {
        double sd = evalCand(dir, true);
        if (sd > bestDash) { bestDash = sd; bestDashDir = dir; }
      }
    }
    if (mayDash) {
      double gain = bestDash - bestScore;
      bool reserve = me.energy >= dashEnergy + (weaponSoon ? wEnergy : 0) + 6 + shieldReserve;
      if (gain >= 30 || (gain >= 20 && reserve)) { doBoost = true; bestDir = bestDashDir; }
    }
  } else {
    bestDir = forcedMove;
  }
  // keep heading while a ranged windup is in progress (the shot was led assuming this move)
  if (me.windup > 0 && memory.contains("lx") && !hasForced) {
    V lock{num(memory, "lx"), num(memory, "ly")};
    if (!doBoost) bestDir = lock;
  }

  // ---- ranged decision ----
  int shotSeat = -1;
#ifdef DBG
  std::cerr << "[cs" << canStart << " mel" << doMelee << " wcd" << me.weapon_cd << " en" << me.energy << " forced" << hasForced << " boost" << doBoost << " pk" << havePk << " goal" << haveGoal << "]";
#endif
  double modEnergy = parts.at("module").at(me.module).contains("energy") ? num(parts.at("module").at(me.module), "energy") : 0;
  if (canStart && !doMelee && me.weapon_cd <= 1 && me.energy >= wEnergy + std::max(shieldReserve, shieldNow ? modEnergy : 0.0)) {
    vector<int> cand = en;
    // an enemy that can still raise a front shield in time will block a telegraphed shot: prefer one that cannot
    auto canBlock = [&](int s) {
      const Mech &t = w.m[s];
      if (t.module != "shield" || t.stagger > 1) return 0;
      int n = wWind + 1 + (laser ? 0 : (int)std::ceil(len(t.p - me.p) / wSpeed));
      bool facing = dot(unit(me.p - t.p), t.aim) >= shieldArc - 0.1;
      bool freeAim = t.windup == 0 && t.mwind == 0;
      if (t.shield > n - 1) return facing || freeAim ? 1 : 0;
      return t.module_cd <= n - 1 && t.energy + n >= 19 && (freeAim || facing) ? 1 : 0;
    };
    std::sort(cand.begin(), cand.end(), [&](int a, int b) {
      return canBlock(a) * 2 + (a == focus ? 0 : 1) < canBlock(b) * 2 + (b == focus ? 0 : 1);
    });
    int waited = memory.contains("wt") ? inum(memory, "wt") : 0;
    auto steady = [&](int s) {
      if (laser || waited >= 3 || wEnergy == 0) return true;
      const Mech &t = w.m[s];
      if (len(t.p - me.p) < 8.5 || t.stagger > 1 || t.pull > 3 || t.chassis == "heavy") return true;
      string kx = "vx" + std::to_string(s), ky = "vy" + std::to_string(s);
      if (!memory.contains(kx)) return true;
      return len(t.v - V{num(memory, kx.c_str()), num(memory, ky.c_str())}) < 0.07;
    };
    bool held = false;
    for (int s : cand) {
      V a;
      if (me.weapon == "shotgun" && len(w.m[s].p - me.p) > 4.2) continue;
      if (!planShot(w.m[s], bestDir, a)) continue;
      if (!steady(s)) { held = true; continue; }
      doFire = true; aim = a; shotSeat = s; break;
    }
    memory["wt"] = doFire ? 0 : (held ? waited + 1 : 0);
    if (!doFire && !doBoost && !hasForced) {
      // try standing still for a clean shot
      for (int s : cand) {
        V a;
        if (me.weapon == "shotgun" && len(w.m[s].p - me.p) > 4.2) continue;
        if (!steady(s)) continue;
        if (planShot(w.m[s], V{0, 0}, a) && evalCand(V{0, 0}, false) > bestScore - 25) { doFire = true; aim = a; shotSeat = s; bestDir = V{0, 0}; break; }
      }
      if (doFire) memory["wt"] = 0;
    }
  }
  if (doFire) { memory["lx"] = bestDir.x; memory["ly"] = bestDir.y; }

  // ---- module ----
  V lobTarget{0, 0}; bool hasLob = false;
  if (hasShield) {
    if (shieldNow) {
      V tdir = unit(w.m[shieldFrom].p - me.p);
      if (me.windup > 0 || me.mwind > 0) {
        if (dot(tdir, me.aim) >= shieldArc + 0.05) doActivate = true;
      } else if (dot(tdir, aim) >= shieldArc + 0.1) {
        doActivate = true;
      } else {
        doActivate = true; aim = tdir; doFire = false;
        if (doMelee) { doMelee = false; doBoost = false; }
      }
    } else if (shieldUp && shieldFrom >= 0 && !doFire && !doMelee && me.windup == 0 && me.mwind == 0) {
      aim = unit(w.m[shieldFrom].p - me.p);
    }
  } else if (me.module == "missile" && me.module_cd <= 1 && me.stagger <= 1) {
    double need = num(parts.at("module").at("missile"), "energy");
    V dirNow = (me.windup > 0 || me.mwind > 0) ? me.aim : aim;
    double d = len(tg.p - me.p);
    bool keep = me.energy >= need + (weaponSoon && !doFire ? wEnergy : 0);
    if (keep && d < 16 && d > 1.5 && dot(unit(tg.p - me.p), dirNow) > 0.92 && !w.blocked(me.p, tg.p, 0.25) && !shieldFacing(tg, me.p, 8))
      doActivate = true;
  } else if (me.module == "slowfield" && me.module_cd <= 1 && me.stagger <= 1) {
    const J &sf = parts.at("module").at("slowfield");
    double need = num(sf, "energy");
    V tp = tg.p + tg.v * 9.0;
    tp.x = std::clamp(tp.x, -w.half.x + 0.2, w.half.x - 0.2); tp.y = std::clamp(tp.y, -w.half.y + 0.2, w.half.y - 0.2);
    if (me.energy >= need + (weaponSoon && !doFire ? wEnergy : 0) && len(tp - me.p) <= num(sf, "range") - 0.3 && len(tg.p - me.p) < 11) {
      doActivate = true; hasLob = true; lobTarget = tp;
    }
  } else if (me.module == "hook" && me.module_cd <= 1 && me.stagger <= 1 && me.windup == 0 && me.mwind == 0 && !doFire && !doMelee) {
    const J &hk = parts.at("module").at("hook");
    double hs = num(hk, "speed"), d = len(tg.p - me.p);
    if (me.energy >= num(hk, "energy") + mEnergy && d < hs * inum(hk, "ttl") - 2.5 && d > 2.5 && tg.pull == 0) {
      V tp = predict(tg, (int)std::ceil(d / hs));
      if (!w.blocked(me.p, tp, 0.2) && !shieldFacing(tg, me.p, 6)) { doActivate = true; aim = unit(tp - me.p); }
    }
  }

  memory["sf"] = strafe;
  memory["mx"] = bestDir.x; memory["my"] = bestDir.y;
  for (int s : en) { memory["vx" + std::to_string(s)] = w.m[s].v.x; memory["vy" + std::to_string(s)] = w.m[s].v.y; }
  order["move"] = J::array{bestDir.x, bestDir.y};
  order["aim"] = J::array{aim.x, aim.y};
  order["fire"] = doFire;
  order["melee"] = doMelee;
  order["boost"] = doBoost;
  order["activate"] = doActivate;
  if (hasLob) order["target"] = J::array{lobTarget.x, lobTarget.y};
  (void)shotSeat;
  return {order, memory};
}

int main() { return me_step_worker::run(step); }
