// GLM-Lite: light raider. Orbit at repeater range, block charged shots with the front shield,
// dodge projectiles, close with pulseblade, grab packs, stay inside the zone.
#include "include/step_worker.hpp"
#include "include/json.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace mech_glmlite {
using J = mini_json::Json;

struct V {
  double x = 0, y = 0;
};
static V add(V a, V b) { return {a.x + b.x, a.y + b.y}; }
static V sub(V a, V b) { return {a.x - b.x, a.y - b.y}; }
static V mul(V a, double s) { return {a.x * s, a.y * s}; }
static double dot(V a, V b) { return a.x * b.x + a.y * b.y; }
static double len(V a) { return std::sqrt(dot(a, a)); }
static V unit(V a) {
  double l = len(a);
  return l == 0 ? V{} : mul(a, 1 / l);
}
static V perp(V a) { return {-a.y, a.x}; }

struct Mech {
  int seat = 0, team = 0;
  V p, v, aim;
  double hp = 0, max_hp = 1, barrier = 0, energy = 0, capacity = 0, strain = 0, stability = 0;
  int weapon_cd = 0, windup = 0, melee_cd = 0, melee_windup = 0, module_cd = 0, shield = 0, dash = 0;
  int pulled_by = -1, pull_ticks = 0, strain_delay = 0, stagger = 0, stagger_immune = 0;
  int boost_cd = 0, energy_delay = 0, slow = 0;
  bool out = false;
  std::string weapon, melee, module, chassis, booster;
};

struct Rect { V c, h; };
struct Shot { V p, vel; std::string kind; int owner = 0, ttl = 0; };
struct Field { V p; int team = 0; double radius = 0; };
struct Pick { std::string kind; V p; bool ready = false; };

struct Ctx {
  std::vector<Rect> cover;
  std::vector<Mech> ps;
  std::vector<Shot> shots;
  std::vector<Field> fields;
  std::vector<Pick> picks;
  int me = 0, tick = 0;
  double zone_hx = 18, zone_hy = 12, arena_hx = 18, arena_hy = 12;
  double speed = 0.2, radius = 0.62;
};

// Entry fraction of segment f->f+d into rect padded by pad, or 2 when it misses.
static double rect_entry(V f, V d, Rect box, double pad) {
  double enter = 0, leave = 1;
  double off[2] = {f.x - box.c.x, f.y - box.c.y};
  double half[2] = {box.h.x + pad, box.h.y + pad};
  double sp[2] = {d.x, d.y};
  for (int ax = 0; ax < 2; ++ax) {
    if (sp[ax] == 0) {
      if (std::abs(off[ax]) >= half[ax]) return 2;
      continue;
    }
    double a = (-half[ax] - off[ax]) / sp[ax], b = (half[ax] - off[ax]) / sp[ax];
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2;
  }
  return enter;
}

static const Rect *cover_hit(const Ctx &ctx, V from, V to) {
  V d = sub(to, from);
  for (const Rect &r : ctx.cover)
    if (rect_entry(from, d, r, 0) < 1) return &r;
  return nullptr;
}

static V clamp_move(V mv) {
  double l = len(mv);
  if (l > 1) mv = mul(mv, 1 / l);
  return mv;
}

static Mech parse_mech(const J &j) {
  Mech m;
  m.seat = j.at("seat").get<int>();
  m.team = j.at("team").get<int>();
  m.p = {j.at("x").as_double(), j.at("y").as_double()};
  m.v = {j.at("vx").as_double(), j.at("vy").as_double()};
  m.aim = {j.at("dx").as_double(), j.at("dy").as_double()};
  m.hp = j.at("hp").as_double();
  m.max_hp = j.at("max_hp").as_double();
  m.barrier = j.at("barrier").as_double();
  m.energy = j.at("energy").as_double();
  m.capacity = j.at("capacity").as_double();
  m.strain = j.at("strain").as_double();
  m.stability = j.at("stability").as_double();
  m.weapon_cd = j.at("weapon_cd").get<int>();
  m.windup = j.at("windup").get<int>();
  m.melee_cd = j.at("melee_cd").get<int>();
  m.melee_windup = j.at("melee_windup").get<int>();
  m.module_cd = j.at("module_cd").get<int>();
  m.shield = j.at("shield").get<int>();
  m.dash = j.at("dash").get<int>();
  m.pulled_by = j.at("pulled_by").is_null() ? -1 : j.at("pulled_by").get<int>();
  m.pull_ticks = j.at("pull_ticks").get<int>();
  m.strain_delay = j.at("strain_delay").get<int>();
  m.stagger = j.at("stagger").get<int>();
  m.stagger_immune = j.at("stagger_immune").get<int>();
  m.boost_cd = j.at("boost_cd").get<int>();
  m.energy_delay = j.at("energy_delay").get<int>();
  m.slow = j.at("slow").get<int>();
  m.out = j.at("out").as_bool();
  const J &lo = j.at("loadout");
  m.weapon = lo.at("weapon").as_string();
  m.melee = lo.at("melee").as_string();
  m.module = lo.at("module").as_string();
  m.chassis = lo.at("chassis").as_string();
  m.booster = lo.at("booster").as_string();
  return m;
}

static Ctx build_ctx(const J &obs) {
  Ctx ctx;
  ctx.me = obs.at("seat").get<int>();
  ctx.tick = obs.at("tick").get<int>();
  const J &stage = obs.at("rules").at("stage");
  for (const J &r : stage.at("cover").as_array())
    ctx.cover.push_back({{r.at("x").as_double(), r.at("y").as_double()},
                         {r.at("width").as_double() / 2, r.at("height").as_double() / 2}});
  for (const J &p : obs.at("players").as_array()) {
    Mech m = parse_mech(p);
    if (m.seat == ctx.me) {
      const J &ch = obs.at("rules").at("parts").at("chassis").at(m.chassis);
      ctx.speed = ch.at("speed").as_double();
      ctx.radius = ch.at("radius").as_double();
    }
    ctx.ps.push_back(m);
  }
  for (const J &p : obs.at("shots").as_array())
    ctx.shots.push_back({{p.at("x").as_double(), p.at("y").as_double()},
                         {p.at("vx").as_double(), p.at("vy").as_double()}, p.at("kind").as_string(),
                         p.at("owner").get<int>(), p.at("ttl").get<int>()});
  for (const J &f : obs.at("fields").as_array())
    ctx.fields.push_back({{f.at("x").as_double(), f.at("y").as_double()}, f.at("team").get<int>(),
                          f.at("radius").as_double()});
  for (const J &p : obs.at("pickups").as_array())
    ctx.picks.push_back({p.at("kind").as_string(), {p.at("x").as_double(), p.at("y").as_double()},
                         p.at("ready").as_bool()});
  const J &zone = obs.at("zone");
  ctx.zone_hx = zone.at("half_width").as_double();
  ctx.zone_hy = zone.at("half_height").as_double();
  ctx.arena_hx = stage.at("width").as_double() / 2;
  ctx.arena_hy = stage.at("height").as_double() / 2;
  return ctx;
}

// Would a projectile stepping p->p+vel each tick pass near point t within 9 ticks? Return time or 2.
static double shot_miss(const Shot &s, V t, double near) {
  V rel = sub(t, s.p);
  double vv = dot(s.vel, s.vel);
  if (vv == 0) return 2;
  double tau = dot(rel, s.vel) / vv;
  if (tau < 0 || tau > 9) return 2;
  V at = add(s.p, mul(s.vel, tau));
  double d = len(sub(at, t));
  return d <= near ? tau : 2;
}

static const Mech &find(const Ctx &ctx, int seat) {
  for (const Mech &m : ctx.ps)
    if (m.seat == seat) return m;
  return ctx.ps[0];
}

J step(const J &obs) {
  Ctx ctx = build_ctx(obs);
  const Mech &me = ctx.ps[ctx.me];
  const Mech &mate = ctx.ps[ctx.me < 2 ? 1 - ctx.me : 5 - ctx.me];

  std::vector<int> foes;
  for (const Mech &m : ctx.ps)
    if (!m.out && m.team != me.team) foes.push_back(m.seat);
  if (foes.empty()) return J::object{};

  // ---- target: agreed focus rule — lowest hp+barrier; within 40 of each other prefer the one
  // closer to our team midpoint; tie by lower seat. Keeping this identical to the teammate's rule
  // means both of us always shoot the same mech. ----
  V mid = mate.out ? me.p : mul(add(me.p, mate.p), 0.5);
  int target_seat = foes[0];
  double best_eff = 1e18, second_eff = 1e18;
  for (int seat : foes) {
    const Mech &f = find(ctx, seat);
    double eff = f.hp + f.barrier;
    if (eff < best_eff) {
      second_eff = best_eff;
      best_eff = eff;
      target_seat = seat;
    } else if (eff < second_eff) {
      second_eff = eff;
    }
  }
  if (second_eff - best_eff < 40) {  // close call: closer to the midpoint wins
    for (int seat : foes) {
      const Mech &f = find(ctx, seat);
      if (f.hp + f.barrier > best_eff + 40) continue;
      double dmid = len(sub(f.p, mid));
      double dcur = len(sub(find(ctx, target_seat).p, mid));
      if (dmid < dcur - 1e-9 || (dmid == dcur && seat < target_seat)) target_seat = seat;
    }
  }
  const Mech &tg = find(ctx, target_seat);
  bool target_visible = cover_hit(ctx, me.p, tg.p) == nullptr;

  // ---- threats ----
  bool shield_want = false;    // block an incoming charged shot / enemy swing
  V shield_toward = me.aim;
  bool melee_threat = false;   // a winding melee that will reach me: back out
  V melee_threat_dir{};        // from me toward that threat
  bool brawler_close = false;  // someone melee-armed is breathing down my neck
  bool brawler_pierce = false; // ...and their blade pierces my shield
  bool big_shot_dodge = false; // cannon winding at me: sidestep with a dash if the shield is out
  bool shield_ok = me.module == "shield" && me.module_cd <= 1 && me.energy >= 19;
  for (int seat : foes) {
    const Mech &f = find(ctx, seat);
    V to_me = sub(me.p, f.p);
    double dist = len(to_me);
    V aim_at_me = unit(to_me);
    bool aims_at_me = dot(aim_at_me, unit(f.aim)) > 0.85;
    bool wall = cover_hit(ctx, f.p, me.p) != nullptr;
    bool closing = dot(f.v, to_me) > 0;
    if (f.windup > 0 && (f.weapon == "cannon" || f.weapon == "laser")) {
      if (!wall && aims_at_me) {
        shield_want = true;
        shield_toward = mul(aim_at_me, -1);  // face the attacker
        if (f.weapon == "cannon" && dist > 9) big_shot_dodge = true;
      }
    }
    bool armed = f.melee_cd <= 2 || f.melee_windup > 0 || f.weapon_cd <= 2;
    bool dash_in = f.dash > 0 && closing && dist < 9;
    if (dash_in) {  // they are dashing at me: block the swing if I can, else slide off the line
      if (shield_ok && !wall && f.melee != "pulseblade") {
        shield_want = true;
        shield_toward = mul(aim_at_me, -1);  // face the attacker
      }
      if (!melee_threat) {
        melee_threat = true;
        melee_threat_dir = aim_at_me;
      }
    }
    if (armed && dist < 6.5) {
      // their blade pierces my shield: step out of its arc instead of blocking
      if (f.melee_windup > 0) {
        melee_threat = true;
        melee_threat_dir = aim_at_me;  // points away from the threat
        if (f.melee != "pulseblade" && (f.melee_windup >= 4 || f.dash > 0) && shield_ok && !wall) {
          shield_want = true;  // shield rises before their swing lands
          shield_toward = mul(aim_at_me, -1);  // face the attacker
        }
      } else if (dist < 5.0 && closing) {
        brawler_close = true;
        if (len(melee_threat_dir) == 0) melee_threat_dir = aim_at_me;
        if (f.melee == "pulseblade" && dist < 3.8) brawler_pierce = true;
        // preemptive block: works on everything except the piercing pulseblade
        if (shield_ok && !wall && dist < 4.6 &&
            (f.melee != "pulseblade" || f.weapon == "shotgun")) {
          shield_want = true;
          shield_toward = mul(aim_at_me, -1);  // face the attacker
        }
      }
    }
  }

  // ---- incoming projectiles ----
  double dodge_w = 0;
  V dodge_dir{};
  for (const Shot &s : ctx.shots) {
    if (ctx.ps[s.owner].team == me.team) continue;
    double near = s.kind == "missile" ? 1.8 : (s.kind == "hook" ? 1.6 : 1.2);
    double tau = shot_miss(s, me.p, near);
    if (tau < 9) {
      V away = perp(unit(s.vel));
      if (dot(sub(me.p, s.p), away) < 0) away = mul(away, -1);
      double w = (s.kind == "missile" || s.kind == "hook") ? 2.2 : (tau < 4 ? 1.9 : 1.1);
      if (w > dodge_w) {
        dodge_w = w;
        dodge_dir = away;
      }
    }
  }

  // ---- enemy slow fields ----
  bool in_field = false;
  V field_out{};
  for (const Field &f : ctx.fields) {
    if (f.team == me.team) continue;
    V off = sub(me.p, f.p);
    if (len(off) < f.radius + 0.5) {
      in_field = true;
      field_out = unit(off);
    }
  }

  // ---- move synthesis ----
  V to_tg = sub(tg.p, me.p);
  double dist_tg = len(to_tg);
  V dir_tg = dist_tg > 0 ? mul(to_tg, 1 / dist_tg) : V{1, 0};
  V perp_tg = perp(dir_tg);
  // orbit: hold a kiting band from the target, swaying side to side
  double sway = std::sin(ctx.tick * 0.55 + me.seat * 1.7);
  bool heavy = me.chassis == "heavy";
  V mv{};
  double hold = 10.5;
  if (brawler_close || brawler_pierce) hold = 13.0;  // stay off the pilebunker zone
  if (heavy) {
    // anchor: walk up to blade-repeater range and stay there; 520 hp buys the ground
    hold = 7.5;
    if (dist_tg > hold + 1.5) mv = add(mv, mul(dir_tg, 1.0));
    else if (dist_tg < 3.2) mv = add(mv, mul(dir_tg, -0.6));
    mv = add(mv, mul(perp_tg, 0.35 * sway));
  } else {
    if (dist_tg > hold + 2.5) mv = add(mv, mul(dir_tg, 1.0));
    else if (dist_tg < hold - 1.5) mv = add(mv, mul(dir_tg, -0.8));
    mv = add(mv, mul(perp_tg, 0.65 * sway));
  }
  // bodyguard: with the shield ready, park between the teammate and their laser tormentor
  if (heavy && !mate.out && shield_ok) {
    for (int seat : foes) {
      const Mech &f = find(ctx, seat);
      if (f.weapon != "laser" && f.weapon != "cannon") continue;
      V e2m = sub(mate.p, f.p);
      double d_e2m = len(e2m);
      if (d_e2m < 4) continue;
      V post = add(mate.p, mul(unit(e2m), std::min(6.0, d_e2m - 3.0)));
      V to_post = sub(post, me.p);
      if (len(to_post) > 1.5) mv = add(mul(mv, 0.3), mul(unit(to_post), 0.9));
      break;
    }
  }
  // keep off the teammate; lean toward them when a brawler is on me so their laser covers me
  if (!mate.out) {
    V to_mate = sub(mate.p, me.p);
    double dm = len(to_mate);
    if (dm < 1.8) mv = add(mv, mul(unit(sub(me.p, mate.p)), 0.7));
    else if (dm > 5 && (brawler_close || brawler_pierce)) mv = add(mv, mul(unit(to_mate), 0.6));
  }
  // shot dodge
  if (dodge_w > 0) mv = add(mul(mv, 0.35), mul(dodge_dir, dodge_w));
  // a melee is winding up that can reach me: get out of its reach (the anchor steps less)
  if (len(melee_threat_dir) > 0)
    mv = add(mv, mul(unit(add(mul(melee_threat_dir, 1.0), mul(perp(melee_threat_dir), 0.6))), heavy ? 0.7 : 1.4));
  // slow field: walk out
  if (in_field) mv = add(mv, mul(field_out, 1.3));
  // the shield is down and a laser/cannon enemy is shooting: break their line of sight
  bool big_gun = false;
  for (int seat : foes) {
    const Mech &f = find(ctx, seat);
    if (f.weapon == "laser" || f.weapon == "cannon") big_gun = true;
  }
  if (big_gun && !shield_ok && !ctx.cover.empty() && len(me.v) < 0.9) {
    // sample spots around me; keep those hidden from every big-gun enemy, inside the zone
    V best_p{};
    double best_d = 1e9;
    for (int a = 0; a < 24; ++a) {
      double ang = a * 0.2617993877991494;  // 2*pi/24
      V dir = {std::cos(ang), std::sin(ang)};
      for (double r : {2.5, 4.5, 6.5, 8.5}) {
        V p = add(me.p, mul(dir, r));
        if (std::abs(p.x) > ctx.zone_hx - 1.2 || std::abs(p.y) > ctx.zone_hy - 1.2) continue;
        if (std::abs(p.x) > ctx.arena_hx - 1.0 || std::abs(p.y) > ctx.arena_hy - 1.0) continue;
        bool hidden = true;
        for (int seat : foes) {
          const Mech &f = find(ctx, seat);
          if ((f.weapon == "laser" || f.weapon == "cannon") && !cover_hit(ctx, f.p, p)) {
            hidden = false;
            break;
          }
        }
        if (!hidden) continue;
        double d = len(sub(p, me.p)) + (cover_hit(ctx, me.p, p) ? 3.0 : 0.0);
        if (d < best_d) {
          best_d = d;
          best_p = p;
        }
      }
    }
    if (best_d < 1e8) mv = clamp_move(mul(unit(sub(best_p, me.p)), 1.2));
  }

  // a big shot is coming and the shield is out: hug the nearest cover block
  if (big_shot_dodge && !shield_ok && !ctx.cover.empty()) {
    const Rect *near = &ctx.cover[0];
    double nd = 1e9;
    for (const Rect &r : ctx.cover) {
      double d = len(sub(r.c, me.p)) - std::abs(r.h.x) - std::abs(r.h.y);
      if (d < nd) {
        nd = d;
        near = &r;
      }
    }
    mv = clamp_move(mul(unit(sub(near->c, me.p)), 1.2));
  }
  // zone safety
  double bx = std::abs(me.p.x) - (ctx.zone_hx - 1.4);
  double by = std::abs(me.p.y) - (ctx.zone_hy - 1.4);
  if (bx > 0 || by > 0) {
    V in = {bx > 0 ? -std::copysign(1.0, me.p.x) : 0.0, by > 0 ? -std::copysign(1.0, me.p.y) : 0.0};
    mv = add(mul(mv, 0.3), mul(unit(in), std::min(1.6, bx + by + 0.4)));
  }
  // ---- pickups ----
  for (const Pick &pk : ctx.picks) {
    if (!pk.ready) continue;
    double dme = len(sub(pk.p, me.p));
    double foe_best = 1e9;
    for (int seat : foes) foe_best = std::min(foe_best, len(sub(pk.p, find(ctx, seat).p)));
    if (dme > 13 || dme > foe_best - 0.3) continue;
    bool want = (pk.kind == "repair" && me.hp < 0.8 * me.max_hp) ||
                (pk.kind == "shield" && me.barrier < 8);
    bool safe = dme < 8 || foe_best > 9;
    if (want && safe) mv = mul(unit(sub(pk.p, me.p)), 1.15);
  }
  // ---- cover: no line of sight to the focus target — reposition to a visible spot around it ----
  const Rect *wall = target_visible ? nullptr : cover_hit(ctx, me.p, tg.p);
  if (wall) {
    // sample points on rings around the target, keep those that see the target, sit inside the
    // zone, and are reachable without walking straight into another wall; take the closest.
    V best_p{};
    double best_d = 1e9;
    for (int a = 0; a < 32; ++a) {
      double ang = a * 0.19634954084936207;  // 2*pi/32
      V dir = {std::cos(ang), std::sin(ang)};
      for (double r : {5.0, 7.0, 9.0}) {
        V p = add(tg.p, mul(dir, r));
        if (std::abs(p.x) > ctx.zone_hx - 1.2 || std::abs(p.y) > ctx.zone_hy - 1.2) continue;
        if (std::abs(p.x) > ctx.arena_hx - 1.0 || std::abs(p.y) > ctx.arena_hy - 1.0) continue;
        if (cover_hit(ctx, p, tg.p)) continue;          // must see the target from there
        double d = len(sub(p, me.p));
        double reach_cost = cover_hit(ctx, me.p, p) ? 4.0 : 0.0;  // avoid paths through walls
        if (d + reach_cost < best_d) {
          best_d = d + reach_cost;
          best_p = p;
        }
      }
    }
    if (best_d < 1e8) mv = clamp_move(mul(unit(sub(best_p, me.p)), 1.2));
    else {  // nothing found: skirt around the block that is in the way
      V n = unit(perp(dir_tg));
      V to_wall = sub(wall->c, me.p);
      V mv_a = add(mul(n, 0.9), mul(dir_tg, 0.5));
      V mv_b = add(mul(n, -0.9), mul(dir_tg, 0.5));
      mv = dot(to_wall, n) >= 0 ? mv_a : mv_b;
    }
  }

  // keep this turn's sweep inside the zone
  double reach = ctx.speed * 3;
  double lim_x = std::max(0.3, ctx.zone_hx - 1.2), lim_y = std::max(0.3, ctx.zone_hy - 1.2);
  if (std::abs(me.p.x + mv.x * reach) > lim_x)
    mv.x -= (me.p.x + mv.x * reach - std::copysign(lim_x, me.p.x)) / reach;
  if (std::abs(me.p.y + mv.y * reach) > lim_y)
    mv.y -= (me.p.y + mv.y * reach - std::copysign(lim_y, me.p.y)) / reach;
  mv = clamp_move(mv);

  // ---- weapons ----
  bool fire = false, melee = false, activate = false, boost = false;
  V aim = dir_tg;
  bool blade_ready = me.melee == "pulseblade" && me.melee_cd <= 1 && me.energy >= 15;

  // front shield: aimed at the threat this turn
  if (shield_ok && shield_want) {
    activate = true;
    aim = shield_toward;
  }

  // pulseblade: pick the foe that will actually be at blade reach on the 6th tick —
  // the focus target if close enough, otherwise whoever is in my face right now.
  double swing_dist = 1e9;
  const Mech *swing_at = &tg;
  auto blade_pred = [&](const Mech &f) {
    V away = unit(sub(me.p, f.p));
    double d = len(sub(f.p, me.p));
    if (f.stagger >= 2) return d <= 2.6;              // cannot move while staggered
    if (f.slow > 0) return d <= 2.2;                  // slowed: only walks half speed
    // how far they drift during my 6-tick windup: fleeing hurts, walking in helps, a dash is chaos
    double drift = dot(f.v, away) * 6;               // radial part (negative when approaching)
    double swing = dot(f.v, perp(away)) * 6;         // lateral part barely matters inside the arc
    double margin = 2.55 - std::max(0.0, drift) * 1.2 + (f.dash > 0 ? 1.2 : 0) - std::min(0.5, -drift);
    return d <= margin && std::abs(swing) < 1.4;
  };
  V blade_chase{};
  if (blade_ready && !activate) {
    if (blade_pred(tg)) {
      swing_dist = dist_tg;
    } else {
      for (int seat : foes) {  // someone else is in blade range right now
        const Mech &f = find(ctx, seat);
        double d = len(sub(f.p, me.p));
        if (blade_pred(f) && d < swing_dist) {
          swing_dist = d;
          swing_at = &f;
        }
      }
      // no swing yet: stalk the nearest foe in blade come-up range instead of holding still
      double near = 1e9;
      for (int seat : foes) {
        const Mech &f = find(ctx, seat);
        double d = len(sub(f.p, me.p));
        if (f.melee_windup == 0 && d < near) {
          near = d;
          blade_chase = unit(sub(f.p, me.p));
        }
      }
    }
    if (swing_dist < 1e8 && !cover_hit(ctx, me.p, swing_at->p)) {
      melee = true;
      aim = unit(sub(swing_at->p, me.p));
      if (swing_dist > 2.1 && me.boost_cd <= 1 && me.energy >= 26 + 15 && swing_dist < 6.5 &&
          swing_at->melee_windup == 0) {
        boost = true;
        mv = clamp_move(mul(unit(sub(swing_at->p, me.p)), 1.2));
      }
    } else {
      swing_at = &tg;
    }
    if (!melee && len(blade_chase) > 0 && swing_dist > 2.6 && swing_dist < 5.5)
      mv = clamp_move(mul(blade_chase, 1.1));  // close the last units so the swing connects
  }

  // repeater: free shots. Radial motion is forgiving along the beam; only the perpendicular
  // component needs leading, and a dashing target is unpredictable, so lead nothing then.
  if (!melee && !activate && target_visible && me.weapon_cd <= 1 && me.energy >= 12) {
    V pv = sub(tg.v, mul(dir_tg, dot(tg.v, dir_tg)));
    double flight = std::min(dist_tg / 1.3, 8.0);
    double lead = len(tg.v) > 0.5 ? 0.0 : std::min(flight, 7.0) * 0.85;
    V aim_at = add(tg.p, mul(pv, lead));
    if (len(sub(aim_at, me.p)) < 0.1) aim_at = tg.p;  // zero lead: aim straight at them
    aim = unit(sub(aim_at, me.p));
    fire = true;
  }

  // boost decisions
  if (!boost && me.boost_cd <= 1 && me.energy >= 26) {
    if (std::abs(me.p.x) > ctx.zone_hx || std::abs(me.p.y) > ctx.zone_hy) {
      boost = true;  // outside the zone: burn home
      mv = clamp_move(mul(unit(sub(V{}, me.p)), 1.2));
    } else if (big_shot_dodge && !shield_ok) {
      boost = true;  // cannon aimed and the shield is out: sidestep hard
      mv = clamp_move(mul(unit(perp(sub(tg.p, me.p))), 1.2));
    } else if (blade_ready && !melee && !activate) {
      // dash into the next swing, unless they are winding a melee I would walk into
      const Mech &st = *swing_at;
      double d = len(sub(st.p, me.p));
      if (d > 2.6 && d < 6.5 && st.melee_windup == 0 && me.energy >= 26 + 15) {
        boost = true;
        mv = clamp_move(mul(unit(sub(st.p, me.p)), 1.2));
      }
    } else if (brawler_close && !blade_ready) {
      boost = true;  // crowded and no swing ready: pull away
      V away = len(melee_threat_dir) > 0 ? melee_threat_dir : unit(me.p);
      mv = clamp_move(mul(unit(add(mul(away, 1.0), mul(perp(away), 0.5))), 1.2));
    }
  }

  J order = J::object{};
  order["move"] = J::array{mv.x, mv.y};
  order["aim"] = J::array{aim.x, aim.y};
  order["fire"] = fire && !melee;
  order["melee"] = melee;
  order["activate"] = activate;
  order["boost"] = boost;
  return order;
}

}  // namespace mech_glmlite

int main() { return me_step_worker::run_policy(mech_glmlite::step); }
