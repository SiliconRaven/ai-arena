// hy4 — adaptive 2v2 mech. Reads its own loadout from the observation and plays a
// focus-firing front-line skirmisher: predictive ranged fire, a melee punish, cover-aware
// movement, shield/missile/hook/slowfield modules, dash, pickups and zone safety.
#include "include/json.hpp"
#include "include/step_worker.hpp"
#include <cmath>
#include <algorithm>
#include <string>
#include <vector>

using J = mini_json::Json;

// ---------- tiny geometry ----------
struct V {
  double x = 0, y = 0;
};
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y}; }
inline V operator*(V a, double s) { return {a.x * s, a.y * s}; }
inline V operator*(double s, V a) { return {a.x * s, a.y * s}; }
inline double dot(V a, V b) { return a.x * b.x + a.y * b.y; }
inline double len2(V a) { return dot(a, a); }
inline double len(V a) { return std::sqrt(dot(a, a)); }
inline V norm(V a) { double l = len(a); return l > 1e-9 ? V{a.x / l, a.y / l} : V{0, 0}; }
inline V perp(V a) { return {-a.y, a.x}; }

struct Rect { V c, half; };

// fraction of the segment start->start+delta that lies inside an (padded) axis aligned box,
// or 2 when it misses. Mirrors the referee's rect_entry.
inline double rect_entry(V start, V delta, const Rect &box, double pad) {
  double enter = 0, leave = 1;
  for (int ax = 0; ax < 2; ++ax) {
    double off = ax == 0 ? start.x - box.c.x : start.y - box.c.y;
    double ext = (ax == 0 ? box.half.x : box.half.y) + pad;
    double sp = ax == 0 ? delta.x : delta.y;
    if (sp == 0) { if (std::abs(off) >= ext) return 2; continue; }
    double a = (-ext - off) / sp, b = (ext - off) / sp;
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2;
  }
  return enter;
}
inline double circle_entry(V start, V delta, V center, double radius) {
  V off = start - center;
  double c = dot(off, off) - radius * radius;
  if (c < 0) return 0;
  double a = dot(delta, delta), b = dot(off, delta);
  if (a == 0 || b >= 0) return 2;
  double disc = b * b - a * c;
  if (disc < 0) return 2;
  double e = (-b - std::sqrt(disc)) / a;
  return e <= 1 ? e : 2;
}

// ---------- observation values ----------
static double gd(const J &j, const char *k, double d = 0.0) {
  if (j.contains(k) && !j.at(k).is_null() && j.at(k).is_number()) return j.at(k).as_double();
  return d;
}
static std::string gs(const J &j, const char *k, const char *d = "") {
  if (j.contains(k) && j.at(k).is_string()) return j.at(k).as_string();
  return d;
}
static bool gb(const J &j, const char *k, bool d = false) {
  if (j.contains(k) && j.at(k).is_bool()) return j.at(k).as_bool();
  return d;
}
// part spec helper
static double pf(const J &parts, const char *cat, const std::string &name, const char *key, double d = 0.0) {
  if (!parts.contains(cat)) return d;
  const J &c = parts.at(cat);
  if (!c.contains(name)) return d;
  const J &p = c.at(name);
  if (!p.contains(key) || !p.at(key).is_number()) return d;
  return p.at(key).as_double();
}
static bool phas(const J &parts, const char *cat, const std::string &name, const char *key) {
  if (!parts.contains(cat)) return false;
  const J &c = parts.at(cat);
  if (!c.contains(name)) return false;
  return c.at(name).contains(key);
}

struct P {
  int seat = 0, team = 0;
  bool out = false;
  V pos, vel, aim;
  double hp = 0, max_hp = 1, barrier = 0;
  int wcd = 0, mcd = 0, modcd = 0, bcd = 0, windup = 0, mwindup = 0, shield = 0, dash = 0;
  int slow = 0, stagger = 0, stagger_immune = 0;
  double strain = 0, stability = 45, energy = 0, capacity = 64;
  double radius = 0.62;
  std::string chassis, weapon, melee, module, booster, generator;
};

static P parse_player(const J &p, const J &parts) {
  P r;
  r.seat = (int)gd(p, "seat");
  r.team = (int)gd(p, "team");
  r.out = gb(p, "out");
  r.pos = {gd(p, "x"), gd(p, "y")};
  r.vel = {gd(p, "vx"), gd(p, "vy")};
  r.aim = {gd(p, "dx"), gd(p, "dy")};
  r.hp = gd(p, "hp");
  r.max_hp = std::max(1.0, gd(p, "max_hp", 400));
  r.barrier = gd(p, "barrier");
  r.wcd = (int)gd(p, "weapon_cd");
  r.mcd = (int)gd(p, "melee_cd");
  r.modcd = (int)gd(p, "module_cd");
  r.bcd = (int)gd(p, "boost_cd");
  r.windup = (int)gd(p, "windup");
  r.mwindup = (int)gd(p, "melee_windup");
  r.shield = (int)gd(p, "shield");
  r.dash = (int)gd(p, "dash");
  r.slow = (int)gd(p, "slow");
  r.stagger = (int)gd(p, "stagger");
  r.stagger_immune = (int)gd(p, "stagger_immune");
  r.strain = gd(p, "strain");
  r.stability = gd(p, "stability", 45);
  r.energy = gd(p, "energy", 64);
  r.capacity = gd(p, "capacity", 64);
  if (p.contains("loadout")) {
    const J &l = p.at("loadout");
    r.chassis = gs(l, "chassis", "light");
    r.weapon = gs(l, "weapon", "repeater");
    r.melee = gs(l, "melee", "pulseblade");
    r.module = gs(l, "module", "none");
    r.booster = gs(l, "booster", "eco");
    r.generator = gs(l, "generator", "regen");
  }
  r.radius = pf(parts, "chassis", r.chassis, "radius", 0.62);
  return r;
}

struct Field { V pos; double radius = 0; int ttl = 0; int team = 0; };
struct Shot { V pos, vel; std::string kind; int owner = 0, ttl = 0; double radius = 0.2; };
struct Pickup { V pos; std::string kind; bool ready = false; };

int main() {
  return me_step_worker::run([](const J &obs, J &mem) -> std::pair<J, J> {
    using namespace me_step_worker;
    J order = J::object{};
    // persistent previous move direction (momentum / anti-oscillation)
    V prevDir{0, 0};
    if (mem.is_object()) {
      if (mem.contains("dx")) prevDir.x = gd(mem, "dx");
      if (mem.contains("dy")) prevDir.y = gd(mem, "dy");
    }

    const J &players = obs.at("players");
    const J &parts = obs.at("rules").at("parts");
    int seat = (int)gd(obs, "seat", 1);
    int n = (int)players.as_array().size();

    std::vector<P> ps;
    for (const J &p : players.as_array()) ps.push_back(parse_player(p, parts));
    const P &me = ps[seat];
    int myteam = me.team;

    // cover
    std::vector<Rect> cover;
    if (obs.at("rules").at("stage").contains("cover")) {
      for (const J &c : obs.at("rules").at("stage").at("cover").as_array())
        cover.push_back({{gd(c, "x"), gd(c, "y")}, {gd(c, "width") / 2, gd(c, "height") / 2}});
    }
    auto seg_blocked = [&](V a, V b, double pad) -> bool {
      V d = b - a;
      for (const Rect &r : cover) if (rect_entry(a, d, r, pad) < 1.0) return true;
      return false;
    };

    // zone
    double halfW = 18, halfH = 12;
    if (obs.contains("zone")) {
      halfW = gd(obs.at("zone"), "half_width", 18);
      halfH = gd(obs.at("zone"), "half_height", 12);
    }
    double zoneMargin = 1.3;
    double inW = std::max(0.6, halfW - zoneMargin), inH = std::max(0.6, halfH - zoneMargin);

    // fields
    std::vector<Field> fields;
    if (obs.contains("fields")) {
      for (const J &f : obs.at("fields").as_array()) {
        Field fl; fl.pos = {gd(f, "x"), gd(f, "y")}; fl.radius = gd(f, "radius", 2.6);
        fl.ttl = (int)gd(f, "ttl"); fl.team = (int)gd(f, "team", (int)gd(f, "owner")); // fallback
        fields.push_back(fl);
      }
      // refine team from owner's team if present
      int i = 0;
      for (const J &f : obs.at("fields").as_array()) {
        if (f.contains("owner")) {
          int o = (int)gd(f, "owner");
          if (o >= 0 && o < n) fields[i].team = ps[o].team;
        }
        ++i;
      }
    }
    // shots
    std::vector<Shot> shots;
    if (obs.contains("shots")) {
      for (const J &s : obs.at("shots").as_array()) {
        Shot sh; sh.pos = {gd(s, "x"), gd(s, "y")}; sh.vel = {gd(s, "vx"), gd(s, "vy")};
        sh.kind = gs(s, "kind", ""); sh.owner = (int)gd(s, "owner"); sh.ttl = (int)gd(s, "ttl");
        sh.radius = 0.25;
        shots.push_back(sh);
      }
    }
    // pickups
    std::vector<Pickup> pickups;
    if (obs.contains("pickups")) {
      for (const J &p : obs.at("pickups").as_array()) {
        Pickup u; u.pos = {gd(p, "x"), gd(p, "y")}; u.kind = gs(p, "kind", "repair");
        u.ready = gb(p, "ready"); pickups.push_back(u);
      }
    }

    // allies / enemies
    std::vector<int> allyIdx, enemyIdx;
    for (int i = 0; i < n; ++i) {
      if (ps[i].out) continue;
      if (ps[i].team == myteam) allyIdx.push_back(i); else enemyIdx.push_back(i);
    }

    // ---- dead or no enemies: drift to centre, gather shield packs ----
    if (me.out || enemyIdx.empty()) {
      V goal{0, 0};
      double best = 1e9;
      for (const Pickup &u : pickups) if (u.ready) {
        double d = len2(u.pos - me.pos);
        if (d < best) { best = d; goal = u.pos; }
      }
      V mv = norm(goal - me.pos);
      order = J{{"move", J::array{mv.x, mv.y}}, {"aim", J::array{mv.x, mv.y}}};
      return {order, mem};
    }

    // ---- symmetric focus-fire target (identical for both allied bots) ----
    auto dist_between = [&](int a, int e) { return len(ps[a].pos - ps[e].pos); };
    auto effhp = [&](int e) { return (ps[e].hp + ps[e].barrier) / ps[e].max_hp; };
    int focus = -1; double bestCost = 1e18;
    for (int e : enemyIdx) {
      double D = 0;
      if (allyIdx.size() >= 2) {
        for (int a : allyIdx) D += dist_between(a, e);
      } else {
        D = 2.0 * dist_between(seat, e);
      }
      double cost = D + 40.0 * effhp(e);
      // strict < keeps the smaller seat on exact ties (we iterate in seat order)
      if (cost < bestCost - 1e-9) { bestCost = cost; focus = e; }
    }
    if (focus < 0) focus = enemyIdx[0];
    const P &tgt = ps[focus];

    // ---- my loadout specs ----
    bool w_proj = phas(parts, "weapon", me.weapon, "speed");
    double w_speed = pf(parts, "weapon", me.weapon, "speed", 0);
    double w_ttl = pf(parts, "weapon", me.weapon, "ttl", 0);
    double w_range = w_proj ? w_speed * w_ttl : pf(parts, "weapon", me.weapon, "range", 24);
    double w_windup = pf(parts, "weapon", me.weapon, "windup", 0);
    double w_energy = pf(parts, "weapon", me.weapon, "energy", 0);
    double w_radius = w_proj ? pf(parts, "weapon", me.weapon, "radius", 0.15) : 0.15;

    double m_range = pf(parts, "melee", me.melee, "range", 2.6);
    double m_windup = pf(parts, "melee", me.melee, "windup", 6);
    double m_energy = pf(parts, "melee", me.melee, "energy", 15);
    double m_lunge = pf(parts, "melee", me.melee, "lunge_speed", 0) * m_windup;
    double m_reach = m_range + m_lunge;               // lance can start a swing from further away
    // A brawler is a shield/blade front-liner (heavy chassis, or a short-range weapon
    // with a real melee reach); it closes instead of kiting.
    bool brawler = (me.chassis == "heavy") ||
                   (me.weapon != "laser" && me.weapon != "cannon" && m_reach >= 2.4);

    double mod_energy = pf(parts, "module", me.module, "energy", 0);
    double boost_energy = pf(parts, "booster", me.booster, "energy", 19);

    // ---- threat detection: enemy cannon/laser charging, aimed at an ally ----
    int threat = -1; double threatAim = 0;
    for (int e : enemyIdx) {
      const P &en = ps[e];
      if (en.windup <= 0) continue;
      // is any living ally roughly in this shot's line?
      bool aimed = false;
      for (int a : allyIdx) {
        V toAlly = norm(ps[a].pos - en.pos);
        if (dot(toAlly, norm(en.aim)) > 0.62) { aimed = true; break; }
      }
      double d = len(en.pos - me.pos);
      if (aimed && d < 26) {
        // prefer the closest credible threat
        if (threat < 0 || d < threatAim) { threat = e; threatAim = d; }
      }
    }
    // also treat an incoming hook / missile as a shield-worthy threat
    for (const Shot &s : shots) {
      if (s.owner < 0 || s.owner >= n || ps[s.owner].team == myteam) continue;
      if (s.kind == "hook" || s.kind == "missile" || s.kind == "cannon") {
        V rel = me.pos - s.pos;
        if (dot(rel, s.vel) > 0 && len(rel) < 8) {
          if (threat < 0) threat = s.owner;
        }
      }
    }

    // ---- decide shield activation ----
    bool haveShield = (me.module == "shield");
    // Raise the shield on the turn an enemy cannon/laser is charging at us. Aim toward
    // that enemy this one turn so the front shield is up and facing before the shot lands.
    // (Proactive shielding was tested and rejected: against windup-0 repeater comps it
    //  helps the defending mirror more than us, and it costs too many firing turns.)
    bool raiseShield = haveShield && me.modcd <= 1 && me.energy >= mod_energy + 0.5 &&
                       me.stagger == 0 && me.windup == 0 && me.mwindup == 0 && threat >= 0;

    // ---- melee opportunity ----
    int meleeTarget = -1; double meleeDist = 1e9; bool staggeredBonus = false;
    for (int e : enemyIdx) {
      double d = len(ps[e].pos - me.pos);
      if (d <= m_reach * 0.92) {
        if (d < meleeDist) { meleeDist = d; meleeTarget = e; }
        if (ps[e].stagger > 0) staggeredBonus = true;
      }
    }
    bool canMelee = me.mcd <= 1 && me.windup == 0 && me.mwindup == 0 && me.stagger == 0 &&
                    me.energy >= m_energy + 0.5 && meleeTarget >= 0 && !raiseShield;

    // ---- predicted aim points ----
    auto predicted = [&](const P &en, double leadTicks) -> V {
      return en.pos + en.vel * leadTicks;
    };
    double dT = len(tgt.pos - me.pos);
    // lead: the weapon fires after `windup` ticks; a projectile then flies dT/speed more.
    // A hitscan laser has no projectile flight, so it only needs `windup` ticks of lead.
    double flight = (w_proj && w_speed > 0) ? dT / w_speed : 0.0;
    double lead = w_windup + flight;
    V aimPoint = predicted(tgt, lead);

    // ---- aim vector (priority: shield turn > melee > predictive shot) ----
    V aimVec;
    if (raiseShield) {
      aimVec = ps[threat].pos - me.pos;          // face the incoming cannon / laser
    } else if (canMelee) {
      aimVec = ps[meleeTarget].pos - me.pos;
    } else {
      aimVec = aimPoint - me.pos;               // predictive lead at the focus target
    }
    if (len2(aimVec) < 1e-9) aimVec = tgt.pos - me.pos;
    V aimDir = norm(aimVec);

    // Is an enemy front shield currently pointing at me? Bullets / cannon / laser /
    // hooks are all stopped by it. The pulseblade is the only melee that pierces it.
    auto shield_faces_me = [&](const P &d) -> bool {
      if (d.shield <= 0) return false;
      V toAttacker = norm(me.pos - d.pos);
      return len2(toAttacker) > 1e-9 && dot(toAttacker, norm(d.aim)) >= 0.45;
    };
    bool tgtShieldBlocks = shield_faces_me(tgt);

    // ---- firing decision ----
    bool fire = false;
    if (!raiseShield && !canMelee && me.stagger == 0 && me.windup == 0 && me.mwindup == 0 &&
        me.wcd <= 1 && me.energy >= w_energy + 0.5) {
      bool inRange = dT <= w_range + 0.5;
      // don't fire into cover; check the projectile / beam corridor
      bool clear = !seg_blocked(me.pos, aimPoint, std::max(0.12, w_radius));
      bool toward = dot(aimDir, norm(tgt.pos - me.pos)) > 0.55;
      // Don't burn a cooldown / energy on a shot the target's front shield eats.
      // (A repeater is free, but keeping it ready lets us punish the instant the shield drops.)
      if (inRange && clear && toward && !tgtShieldBlocks) fire = true;
    }

    // ---- module decision (non-shield) ----
    bool activate = raiseShield;
    V slowTarget{0, 0};
    if (!raiseShield && me.modcd <= 1 && me.stagger == 0 && me.windup == 0 &&
        me.energy >= mod_energy + 0.5) {
      if (me.module == "missile" || me.module == "hook") {
        // fire along the current aim; needs a target roughly ahead and within reach
        if (dT < 20 && !seg_blocked(me.pos, aimPoint, 0.2)) activate = true;
      } else if (me.module == "slowfield") {
        double lobRange = pf(parts, "module", me.module, "range", 14);
        // Only spend the long cooldown / 18 energy when a landing point can actually
        // reach the focus (a field dropped in empty space does nothing).
        if (dT <= lobRange + 3.0) {
          V lp = predicted(tgt, 12);           // where the enemy will be on landing
          V off = lp - me.pos;
          if (len(off) > lobRange) lp = me.pos + norm(off) * lobRange;
          lp.x = std::clamp(lp.x, -17.5, 17.5); lp.y = std::clamp(lp.y, -11.5, 11.5);
          // avoid re-dropping on top of one of our own still-active fields
          bool overlap = false;
          for (const Field &fl : fields)
            if (fl.team == myteam && len(fl.pos - lp) < fl.radius) { overlap = true; break; }
          if (!overlap) { slowTarget = lp; activate = true; }
        }
      }
    }

    // nearest enemy distance (for boost / retreat decisions)
    double nearest = 1e9;
    int nearestIdx = -1;
    for (int e : enemyIdx) {
      double dd = len(ps[e].pos - me.pos);
      if (dd < nearest) { nearest = dd; nearestIdx = e; }
    }

    // ---- boost decision ----
    bool boost = false;
    bool retreat = false;
    if (me.bcd <= 1 && me.energy >= boost_energy + w_energy + 0.5 && me.stagger == 0 &&
        me.dash == 0 && me.windup == 0) {
      // escape a very close melee threat when hurt
      if (nearest < 3.0 && me.hp < me.max_hp * 0.45 && nearestIdx >= 0) { boost = true; retreat = true; }
      else {
        // close a large gap along a clear lane
        bool laneClear = !seg_blocked(me.pos, me.pos + norm(tgt.pos - me.pos) * 4.0, me.radius + 0.1);
        if (dT > 11 && laneClear) boost = true;
      }
    }

    // ---- movement: score candidate directions ----
    // Role-based engagement distance. A heavy repeater+pulseblade brawler wants to
    // sit in the enemy's face (soak with the front shield, land shield-piercing blade);
    // a laser/slowfield support kites at mid range. This is loadout-driven so the same
    // program drives either mech of the complementary pair.
    double goalDist;
    if (me.weapon == "shotgun") goalDist = 2.3;
    else if (me.weapon == "cannon") goalDist = 11.0;
    else if (me.weapon == "laser") goalDist = 10.5;
    else goalDist = (me.chassis == "heavy") ? 3.8 : 5.0; // repeater front-liner
    if (canMelee || (staggeredBonus && me.mcd <= 1)) goalDist = std::min(goalDist, m_reach * 0.72);
    // When the focus hides behind a front shield, a brawler closes to blade range
    // (pulseblade pierces shields) instead of uselessly plinking at it.
    if (brawler && tgtShieldBlocks) goalDist = std::min(goalDist, m_reach * 0.85);

    // goal point, clamped inside the zone
    V uT = norm(tgt.pos - me.pos);
    V goal = tgt.pos - uT * goalDist;
    goal.x = std::clamp(goal.x, -inW, inW);
    goal.y = std::clamp(goal.y, -inH, inH);
    V toGoal = goal - me.pos;

    // evasion from incoming enemy projectiles
    V evade{0, 0};
    for (const Shot &s : shots) {
      if (s.owner < 0 || s.owner >= n || ps[s.owner].team == myteam) continue;
      if (s.kind == "grenade" || s.kind == "slowfield") continue;
      V rel = me.pos - s.pos;
      double vv = dot(s.vel, s.vel);
      if (vv < 1e-9) continue;
      if (dot(rel, s.vel) <= 0) continue;         // moving away from me
      double t = std::clamp(dot(rel, s.vel) / vv, 0.0, (double)s.ttl);
      V closest = s.pos + s.vel * t;
      V away = me.pos - closest;
      double d = len(away);
      double danger = me.radius + s.radius + 0.7;
      if (d < danger) {
        V side = perp(norm(s.vel));
        if (dot(side, away) < 0) side = side * -1.0;
        evade = evade + side * (danger - d);
      }
    }

    // pickup attraction (weak; only when it helps)
    V pickPull{0, 0};
    for (const Pickup &u : pickups) {
      if (!u.ready) continue;
      double w = 0;
      if (u.kind == "repair" && me.hp < me.max_hp - 45) w = 0.55;
      if (u.kind == "shield" && me.barrier < 25) w = 0.35;
      if (w > 0) {
        V d = u.pos - me.pos;
        double dl = len(d);
        if (dl > 0.001) pickPull = pickPull + norm(d) * (w * std::min(1.0, 8.0 / dl));
      }
    }

    // separation from a clumped ally, plus a tether that pulls us back together
    // when we drift apart (so neither of us gets isolated into a 1v2).
    V sep{0, 0}, tether{0, 0};
    for (int a : allyIdx) {
      if (a == seat) continue;
      V d = me.pos - ps[a].pos;
      double dl = len(d);
      if (dl < 3.0 && dl > 0.001) sep = sep + norm(d) * (3.0 - dl);
      if (dl > 8.0) tether = tether + norm(ps[a].pos - me.pos) * std::min(1.0, (dl - 8.0) / 6.0);
    }
    double tetherW = (me.hp < me.max_hp * 0.5) ? 1.6 : 1.1;  // hurt: regroup harder

    // combined preferred direction
    V desired = toGoal * 1.0 + evade * 1.6 + pickPull * 1.0 + sep * 0.8 + tether * tetherW;
    V desiredDir = norm(desired);
    if (len2(desiredDir) < 1e-9) desiredDir = norm(tgt.pos - me.pos);

    double probe = 2.3;
    double bestScore = -1e18;
    V bestDir = desiredDir;
    const int K = 24;
    for (int k = 0; k < K; ++k) {
      double ang = 2.0 * 3.141592653589793 * k / K;
      V d{std::cos(ang), std::sin(ang)};
      V p = me.pos + d * probe;

      double score = dot(d, desiredDir) * 3.0 + dot(d, prevDir) * 0.6;

      // clear line of sight from the candidate position
      bool los = !seg_blocked(p, tgt.pos, 0.12);
      if (los) score += 1.4;

      // keep near the ideal shooting distance
      double d2 = len(tgt.pos - p);
      score -= std::fabs(d2 - goalDist) * 0.35;

      // collision: cover and mechs along me -> p
      double minEnter = 2;
      for (const Rect &r : cover) minEnter = std::min(minEnter, rect_entry(me.pos, p - me.pos, r, me.radius));
      for (int i = 0; i < n; ++i) {
        if (i == seat || ps[i].out) continue;
        minEnter = std::min(minEnter, circle_entry(me.pos, p - me.pos, ps[i].pos, me.radius + ps[i].radius));
      }
      if (minEnter < 1.0) score -= 6.0 * (1.0 - std::max(0.0, minEnter));

      // stay inside the (margin-shrunk) zone
      double over = std::max(0.0, std::abs(p.x) - inW) + std::max(0.0, std::abs(p.y) - inH);
      score -= over * 3.0;
      if (std::abs(p.x) > halfW || std::abs(p.y) > halfH) score -= 5.0;

      // avoid enemy slow fields (landed) and their in-flight landing zones;
      // a lob's shot position is exactly its landing point.
      for (const Field &fl : fields) {
        if (fl.team == myteam) continue;
        double dd = len(p - fl.pos);
        double R = fl.radius + me.radius + 0.6;
        if (dd < R) score -= 4.0 * (1.0 - dd / R);
      }
      for (const Shot &s : shots) {
        if (s.kind != "slowfield" || s.owner < 0 || s.owner >= n || ps[s.owner].team == myteam) continue;
        double dd = len(p - s.pos);
        double R = 2.6 + me.radius + 0.6;
        if (dd < R) score -= 3.0 * (1.0 - dd / R);
      }
      // mild central preference: don't get pinned in arena corners by kiters
      double radial = (p.x * p.x) / (18.0 * 18.0) + (p.y * p.y) / (12.0 * 12.0);
      score -= radial * 0.8;
      // step out of a charging enemy's cannon / laser line
      for (int e : enemyIdx) {
        const P &en = ps[e];
        if (en.windup <= 0) continue;
        V ad = norm(en.aim);
        V toP = p - en.pos;
        double along = dot(toP, ad);
        double pp = len(toP - ad * along);
        if (along > 0 && along < 26 && pp < 1.3) score -= 3.0 * (1.3 - pp);
      }
      // Kiting/charge weapons keep their distance; a repeater+pulseblade brawler
      // deliberately closes instead (its blade pierces front shields).
      if (!brawler) {
        double near = 1e9;
        for (int e : enemyIdx) near = std::min(near, len(ps[e].pos - p));
        if (near < 2.6) score -= (2.6 - near) * 1.0;
      }

      if (score > bestScore) { bestScore = score; bestDir = d; }
    }

    // movement magnitude: ease off when already well positioned and calm
    double urgency = len(toGoal);
    double mag = 1.0;
    if (urgency < 1.4 && len2(evade) < 0.01 && !boost) mag = 0.45;
    if (boost) {
      // dash uses the move direction; commit to it at full speed
      mag = 1.0;
      if (retreat && nearestIdx >= 0) bestDir = norm(me.pos - ps[nearestIdx].pos);
      else bestDir = norm(tgt.pos - me.pos);
    }
    // While a windup attack is resolving the aim is locked: creep along the locked aim
    // (me.aim) so the projectile / beam origin stays on the intended ray.
    if (me.windup > 0 || me.mwindup > 0) {
      V locked = norm(me.aim);
      if (len2(locked) < 1e-9) locked = norm(tgt.pos - me.pos);
      bestDir = locked;
      mag = 0.3;
    }
    V move = bestDir * mag;

    // ---- assemble order ----
    J out = J::object{};
    out["move"] = J::array{move.x, move.y};
    out["aim"] = J::array{aimDir.x, aimDir.y};
    if (fire) out["fire"] = true;
    if (canMelee) out["melee"] = true;
    if (activate) {
      out["activate"] = true;
      if (me.module == "slowfield") out["target"] = J::array{slowTarget.x, slowTarget.y};
    }
    if (boost) out["boost"] = true;

    // persist move direction
    J nmem = J::object{};
    nmem["dx"] = bestDir.x;
    nmem["dy"] = bestDir.y;
    return {out, nmem};
  });
}
