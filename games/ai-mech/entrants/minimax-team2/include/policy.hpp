#pragma once
// 炽刃 v2 - 游走型猎手：永不停步、永远开火、永远减速领域。
//
// 第一轮的复盘（halftime 里 28 局回放 + 排行榜）：
//   * 我的轻甲平均速度 0.066（满速 0.189），全场最慢；冠军的轻甲 0.171，几乎全程在动。
//     站着不动就是靶子，所以这一版把"想去的方向"和"横向游走"分开算，移动永远不为零。
//   * 我们的双炮 21 发 0 命中（全被掩体挡），全场伤害 37% 来自激光：换成瞬发直线武器。
//   * 冠军和第二名的轻甲都带减速领域，平均血量 78%，而其他轻甲只有 32-48%：
//     减速领域把敌人钉在原地，既掉血又追不上我。
//   * 集火口径：残血 > 失衡中 > 队友正在打的人 > 近的。
#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace mech_policy {

using J = mini_json::Json;

// ------------------------------------------------------------------ 几何
struct Vec {
  double x = 0, y = 0;
};
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
inline Vec operator*(Vec a, double s) { return {a.x * s, a.y * s}; }
inline Vec operator-(Vec a) { return {-a.x, -a.y}; }
inline double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
inline double len(Vec a) { return std::sqrt(dot(a, a)); }
inline Vec unit(Vec a) {
  double l = len(a);
  return l > 1e-9 ? Vec{a.x / l, a.y / l} : Vec{0, 0};
}
inline Vec perp(Vec a) { return {-a.y, a.x}; }
inline double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline Vec clampv(Vec a, double lim) {
  double l = len(a);
  return l > lim && l > 1e-9 ? Vec{a.x / l * lim, a.y / l * lim} : a;
}

struct Rect {
  double x = 0, y = 0, hw = 0, hh = 0;
};

// 引擎的矩形相交测试：线段是否穿过这个块。
inline bool seg_hits_rect(Vec from, Vec to, const Rect &r, double pad) {
  double dx = to.x - from.x, dy = to.y - from.y;
  double enter = 0, leave = 1;
  const double ox[2] = {from.x - r.x, from.y - r.y};
  const double h[2] = {r.hw + pad, r.hh + pad};
  const double d[2] = {dx, dy};
  for (int a = 0; a < 2; ++a) {
    if (d[a] == 0) {
      if (ox[a] <= -h[a] || ox[a] >= h[a]) return false;
      continue;
    }
    double t1 = (-h[a] - ox[a]) / d[a], t2 = (h[a] - ox[a]) / d[a];
    if (t1 > t2) std::swap(t1, t2);
    enter = std::max(enter, t1);
    leave = std::min(leave, t2);
    if (enter >= leave) return false;
  }
  return true;
}

inline bool blocked(const std::vector<Rect> &walls, Vec from, Vec to, double pad) {
  for (const Rect &r : walls)
    if (seg_hits_rect(from, to, r, pad)) return true;
  return false;
}

// 一个不在墙里的落点（减速领域要落在空地上）。
inline Vec free_point(const std::vector<Rect> &walls, Vec want, double pad) {
  if (!blocked(walls, want, want, pad)) return want;
  for (double r = 0.6; r <= 3.0; r += 0.6) {
    for (int k = 0; k < 8; ++k) {
      double ang = k * 0.7853981634;
      Vec p{want.x + std::cos(ang) * r, want.y + std::sin(ang) * r};
      if (!blocked(walls, p, p, pad)) return p;
    }
  }
  return want;
}

// ------------------------------------------------------------------ 世界
struct Unit {
  int seat = 0;
  double x = 0, y = 0, vx = 0, vy = 0, dx = 1, dy = 0;
  double hp = 1, max_hp = 1, barrier = 0, energy = 0, capacity = 0, strain = 0, stability = 45;
  int weapon_cd = 0, windup = 0, melee_cd = 0, melee_wd = 0, module_cd = 0, shield = 0;
  int stagger = 0, immune = 0, slow = 0, boost_cd = 0;
  bool out = false;
  std::string wpn = "repeater", mod = "none";   // 看得见的配装：用来判断威胁
};

struct World {
  int seat = 0, turn = 0;
  Vec me_pos{0, 0};
  Unit me;
  std::vector<Unit> mates;
  std::vector<Unit> foes;
  std::vector<Rect> walls;
  double zone_hx = 18, zone_hy = 12;
  std::vector<Vec> pickups;
  std::vector<Vec> fields;
  std::vector<Vec> shots;
  bool has_zone = false;
  std::string wpn = "repeater", mlee = "pulseblade", mod = "none", booster = "eco";
  double w_dmg = 12, w_range = 26, w_speed = 1.3, w_cd = 16, w_wd = 0;
  double m_dmg = 32, m_range = 2.0, m_cd = 21, m_wd = 3, m_impact = 26, m_drain = 0;
  double mod_range = 14, mod_cd = 60;
  double booster_cd = 36, booster_speed = 0.56;
  double stability = 45;
  double max_speed = 0.23;
  bool pierce = false;
  bool laser = false;
};

inline double num(const J &o, const char *k, double d) {
  return (o.contains(k) && o.at(k).is_number()) ? o.at(k).as_double() : d;
}
inline int integer(const J &o, const char *k, int d) {
  return (o.contains(k) && o.at(k).is_number()) ? static_cast<int>(o.at(k).as_double()) : d;
}
inline std::string str(const J &o, const char *k, const char *d) {
  return (o.contains(k) && o.at(k).is_string()) ? o.at(k).as_string() : d;
}
inline bool flag(const J &o, const char *k) {
  return o.contains(k) && o.at(k).is_bool() && o.at(k).as_bool();
}

inline Unit read_unit(const J &p) {
  Unit u;
  u.seat = integer(p, "seat", 0);
  u.x = num(p, "x", 0);
  u.y = num(p, "y", 0);
  u.vx = num(p, "vx", 0);
  u.vy = num(p, "vy", 0);
  u.dx = num(p, "dx", 1);
  u.dy = num(p, "dy", 0);
  u.hp = num(p, "hp", 1);
  u.max_hp = num(p, "max_hp", 1);
  u.barrier = num(p, "barrier", 0);
  u.energy = num(p, "energy", 0);
  u.capacity = num(p, "capacity", 0);
  u.strain = num(p, "strain", 0);
  u.stability = num(p, "stability", 45);
  u.weapon_cd = integer(p, "weapon_cd", 0);
  u.windup = integer(p, "windup", 0);
  u.melee_cd = integer(p, "melee_cd", 0);
  u.melee_wd = integer(p, "melee_wd", 0);
  u.module_cd = integer(p, "module_cd", 0);
  u.shield = integer(p, "shield", 0);
  u.stagger = integer(p, "stagger", 0);
  u.immune = integer(p, "stagger_immune", 0);
  u.slow = integer(p, "slow", 0);
  u.boost_cd = integer(p, "boost_cd", 0);
  u.out = flag(p, "out");
  if (p.contains("loadout") && p.at("loadout").is_object()) {
    u.wpn = str(p.at("loadout"), "weapon", "repeater");
    u.mod = str(p.at("loadout"), "module", "none");
  }
  return u;
}

inline void read_loadout(World &w, const J &obs) {
  const J &rules = obs.at("rules");
  if (!rules.contains("parts")) return;
  const J &parts = rules.at("parts");
  const J &lo = obs.at("players").at(w.seat).at("loadout");
  w.wpn = str(lo, "weapon", "repeater");
  w.mlee = str(lo, "melee", "pulseblade");
  w.mod = str(lo, "module", "none");
  w.booster = str(lo, "booster", "eco");

  if (parts.contains("weapon") && parts.at("weapon").contains(w.wpn)) {
    const J &p = parts.at("weapon").at(w.wpn);
    w.w_dmg = num(p, "damage", w.w_dmg);
    w.w_range = num(p, "range", 0);
    w.w_speed = num(p, "speed", 0);
    w.w_cd = num(p, "cooldown", w.w_cd);
    w.w_wd = num(p, "windup", 0);
    w.laser = (w.w_speed <= 0.001);
    if (w.w_range <= 0) w.w_range = w.w_speed * num(p, "ttl", 20);
  }
  if (parts.contains("melee") && parts.at("melee").contains(w.mlee)) {
    const J &p = parts.at("melee").at(w.mlee);
    w.m_dmg = num(p, "damage", w.m_dmg);
    w.m_range = num(p, "range", w.m_range);
    w.m_cd = num(p, "cooldown", w.m_cd);
    w.m_wd = num(p, "windup", w.m_wd);
    w.m_impact = num(p, "impact", w.m_impact);
    w.m_drain = num(p, "drain", 0);
    w.pierce = flag(p, "pierce_shield");
  }
  if (parts.contains("module") && parts.at("module").contains(w.mod)) {
    const J &p = parts.at("module").at(w.mod);
    w.mod_range = num(p, "range", w.mod_range);
    w.mod_cd = num(p, "cooldown", w.mod_cd);
  }
  if (parts.contains("booster") && parts.at("booster").contains(w.booster)) {
    const J &p = parts.at("booster").at(w.booster);
    w.booster_cd = num(p, "cooldown", w.booster_cd);
    w.booster_speed = num(p, "speed", w.booster_speed);
  }
  if (parts.contains("chassis")) {
    const J &ch = parts.at("chassis");
    std::string c = str(lo, "chassis", "light");
    if (ch.contains(c)) {
      w.stability = num(ch.at(c), "stability", 45);
      double base = num(ch.at(c), "speed", 0.23);
      double mass = 0, limit = num(ch.at(c), "load_limit", 42);
      for (const char *slot : {"chassis", "weapon", "melee", "module", "booster", "generator"}) {
        std::string id = str(lo, slot, "");
        if (parts.contains(slot) && parts.at(slot).contains(id))
          mass += num(parts.at(slot).at(id), "mass", 0);
      }
      w.max_speed = base * (1.0 - 0.18 * mass / std::max(1.0, limit));
    }
  }
}

// ------------------------------------------------------------------ 决策
inline double weapon_range_of(const J &rules, const std::string &id) {
  if (!rules.contains("parts") || !rules.at("parts").contains("weapon")) return 0;
  const J &cat = rules.at("parts").at("weapon");
  if (!cat.contains(id)) return 0;
  const J &p = cat.at(id);
  double r = num(p, "range", 0);
  if (r <= 0) r = num(p, "speed", 0) * num(p, "ttl", 20);
  return r;
}

inline J step_impl(const J &obs) {
  World w;
  w.seat = integer(obs, "seat", 0);
  w.turn = integer(obs, "turn", 0);
  const J &rules = obs.at("rules");
  const J &players = obs.at("players");
  const J &me_json = players.at(w.seat);
  w.me = read_unit(me_json);
  w.me_pos = Vec{w.me.x, w.me.y};
  int my_team = integer(me_json, "team", 0);

  for (std::size_t i = 0; i < players.as_array().size(); ++i) {
    if (static_cast<int>(i) == w.seat) continue;
    const J &p = players.at(static_cast<int>(i));
    Unit u = read_unit(p);
    if (integer(p, "team", 0) == my_team) w.mates.push_back(u);
    else w.foes.push_back(u);
  }
  read_loadout(w, obs);

  if (rules.contains("stage") && rules.at("stage").contains("cover")) {
    for (const J &c : rules.at("stage").at("cover").as_array()) {
      Rect r;
      r.x = num(c, "x", 0);
      r.y = num(c, "y", 0);
      r.hw = num(c, "width", 0) / 2;
      r.hh = num(c, "height", 0) / 2;
      w.walls.push_back(r);
    }
  }
  if (obs.contains("zone")) {
    w.has_zone = true;
    w.zone_hx = num(obs.at("zone"), "half_width", 18);
    w.zone_hy = num(obs.at("zone"), "half_height", 12);
  }
  if (obs.contains("pickups")) {
    for (const J &p : obs.at("pickups").as_array())
      if (flag(p, "ready")) w.pickups.push_back(Vec{num(p, "x", 0), num(p, "y", 0)});
  }
  if (obs.contains("fields")) {
    for (const J &f : obs.at("fields").as_array()) {
      int owner = integer(f, "owner", -1);
      bool mine = false;
      for (const Unit &u : w.mates) if (u.seat == owner) mine = true;
      if (!mine) w.fields.push_back(Vec{num(f, "x", 0), num(f, "y", 0)});
    }
  }
  if (obs.contains("shots")) {
    for (const J &s : obs.at("shots").as_array()) {
      int owner = integer(s, "owner", -1);
      bool mine = false;
      for (const Unit &u : w.mates) if (u.seat == owner) mine = true;
      if (!mine) w.shots.push_back(Vec{num(s, "x", 0), num(s, "y", 0)});
    }
  }

  // ================= 选目标 =================
  const Unit *target = nullptr;
  double best = -1e18;
  for (const Unit &f : w.foes) {
    if (f.out) continue;
    double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
    double score = 100.0;
    score -= d * 1.1;
    score -= f.hp * 0.05;
    if (f.stagger > 0) score += 45;
    if (f.immune > 0) score -= 15;
    if (f.slow > 0) score += 12;
    for (const Unit &m : w.mates) {
      Vec to_f = Vec{f.x - m.x, f.y - m.y};
      Vec to_me = Vec{w.me_pos.x - m.x, w.me_pos.y - m.y};
      double dd = len(to_f);
      if (dd > 0.2 && dot(to_f, to_me) > dd * dd * 0.35) score += 14;   // 队友正瞄着它
    }
    if (d > w.w_range + 4) score -= 30;
    // 配装就是情报：重炮/激光是大威胁，电能武器值得我抽干它。
    if (f.wpn == "cannon" || f.wpn == "laser") score += 12;
    if (f.mod == "slowfield" || f.mod == "missile") score += 6;
    if (score > best) { best = score; target = &f; }
  }

  double my_hp = w.me.hp / std::max(1.0, w.me.max_hp);
  Vec to_target{0, 0};
  double dist = 999;
  if (target) {
    to_target = Vec{target->x - w.me_pos.x, target->y - w.me_pos.y};
    dist = len(to_target);
  }

  // ================= 移动 =================
  // 横向游走：每约 1 秒换一次边，配合前进/后退，移动永远不为零。
  double phase = (w.turn / 7) % 2 == 0 ? 1.0 : -1.0;
  Vec desired{0, 0};
  double strafe_weight = 0.7;
  // 最近的敌人的刀够到我多近：我必须比这个距离远。
  double threat_reach = 0;
  double nearest = 999;
  // 会风筝的敌人（激光/导弹）：我的减速领域只有14射程，得先贴上去才能钉住它。
  bool target_is_kiter = false;
  if (target) {
    double their_range = weapon_range_of(rules, target->wpn);
    target_is_kiter = (their_range > 20.0) || (target->mod == "missile");
  }
  for (const Unit &f : w.foes) {
    if (f.out) continue;
    double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
    if (d < nearest) nearest = d;
    if (d < 14) threat_reach = std::max(threat_reach, 2.6);
  }

  if (target) {
    Vec fwd = unit(to_target), away = -fwd;
    // 想站的位置：激光射程的七成，但至少要比对方的刀远 4 格。
    double want = clampd(w.w_range * 0.7, threat_reach + 4.5, 15.0);
    // 追风筝手会把输出打没（实测21发 vs 38发），所以只保持距离火力压制。
    if (my_hp < 0.35) want += 3.0;
    // 目标被我的减速领域钉住了：它追不上我（45%减速），贴上去抽它能量。
    bool slowed_target = target->slow > 0;
    if (slowed_target && w.m_drain > 0 && my_hp > 0.45) {
      want = w.m_range + 0.3;
      strafe_weight = 0.35;
    }
    if (dist > want + 2.0) {
      desired = fwd;
    } else if (dist < want - 1.5) {
      // 太近了：全力后退，横向只留一点点
      desired = away;
      if (!slowed_target) strafe_weight = 0.25;
    } else {
      // 对方比我快的话，绕圈子等于被慢慢贴上来：他一旦在靠近就提前撤。
      double closing = dot(unit(to_target), Vec{target->vx - w.me.vx, target->vy - w.me.vy});
      if (closing < -0.015) {
        desired = away;
        strafe_weight = 0.45;
      } else {
        desired = away * 0.4;
        strafe_weight = 0.8;
      }
    }
    if (target->stagger > 0 && dist < 7.0) desired = fwd;          // 失衡窗口：扑上去
  }
  Vec strafe = perp(target ? unit(to_target) : Vec{1, 0}) * phase;
  Vec move = desired + strafe * strafe_weight;

  // 敌人正在蓄力（重炮4 tick、激光3 tick）：方向已经锁死，侧向让开。
  for (const Unit &f : w.foes) {
    if (f.out || f.windup <= 0) continue;
    Vec dir = unit(Vec{f.dx, f.dy});
    if (len(dir) < 0.5) continue;
    Vec to_me = w.me_pos - Vec{f.x, f.y};
    double along = dot(to_me, dir);
    if (along <= 0) continue;
    double across = std::sqrt(std::max(0.0, len(to_me) * len(to_me) - along * along));
    if (across > 2.2) continue;
    Vec side = perp(dir);
    move = move + side * phase * 1.2;
  }

  // 离开敌方减速领域
  for (const Vec &f : w.fields) {
    Vec d = w.me_pos - f;
    if (len(d) < 3.4) move = move + unit(d) * 2.0;
  }
  // 躲飞来的弹：横向躲开弹道（不要往后躲，那正好冲向射手）
  for (std::size_t i = 0; i < w.shots.size(); ++i) {
    Vec d = w.me_pos - w.shots[i];
    double dl = len(d);
    if (dl < 5.0 && dl > 0.2) {
      Vec side = perp(unit(d));
      move = move + side * phase * 0.9;
    }
  }
  // 绕过掩体
  if (target && blocked(w.walls, w.me_pos, Vec{target->x, target->y}, 0.8)) {
    Vec sd = perp(unit(to_target));
    double side = dot(to_target, sd) >= 0 ? 1.0 : -1.0;
    move = move + sd * side * 1.5 + unit(to_target) * 0.4;
  }
  // 缩圈
  if (w.has_zone) {
    double hx = std::max(0.5, w.zone_hx - 1.2), hy = std::max(0.5, w.zone_hy - 1.2);
    if (std::abs(w.me_pos.x) > hx || std::abs(w.me_pos.y) > hy) {
      Vec c{clampd(w.me_pos.x, -hx, hx), clampd(w.me_pos.y, -hy, hy)};
      move = move + (c - w.me_pos) * 2.5;
    }
  }
  // 受伤了就去捡修理包
  if (my_hp < 0.6) {
    for (const Vec &p : w.pickups) {
      double d = len(p - w.me_pos);
      if (d < 13 && d > 0.5) move = move + unit(p - w.me_pos) * 1.0;
    }
  }
  // 别离队友太远：他挡在我前面，我才有输出空间（单人赛两台都是我，更得抱团）。
  if (!w.mates.empty()) {
    const Unit *mate = nullptr;
    double best_d = 1e9;
    for (const Unit &m : w.mates) {
      if (m.out) continue;
      double d = len(Vec{m.x - w.me_pos.x, m.y - w.me_pos.y});
      if (d < best_d) { best_d = d; mate = &m; }
    }
    if (mate && best_d > 9.0) {
      move = move + unit(Vec{mate->x - w.me_pos.x, mate->y - w.me_pos.y}) * (0.8 + (best_d - 9.0) * 0.12);
    }
  }

  move = clampv(move, 1.0);

  // ================= 瞄准 =================
  // 先决定这一枪打谁：集火目标是首选，打不到就换打得到的那个（别浪费冷却）。
  const Unit *shoot_target = nullptr;
  auto can_hit = [&](const Unit &f) {
    double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
    if (d > w.w_range + 0.5) return false;
    if (blocked(w.walls, w.me_pos, Vec{f.x, f.y}, 0.3)) return false;
    if (f.shield > 0) {
      Vec off = w.me_pos - Vec{f.x, f.y};
      if (len(off) > 0.1 && dot(unit(off), Vec{f.dx, f.dy}) >= 0.45) return false;  // 前向盾挡激光
    }
    return true;
  };
  if (target && can_hit(*target)) shoot_target = target;
  if (!shoot_target) {
    double best_d = 1e9;
    for (const Unit &f : w.foes) {
      if (f.out || !can_hit(f)) continue;
      double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
      if (d < best_d) { best_d = d; shoot_target = &f; }
    }
  }
  const Unit *aim_target = shoot_target ? shoot_target : target;

  Vec aim{1, 0};
  if (aim_target) {
    double d = len(Vec{aim_target->x - w.me_pos.x, aim_target->y - w.me_pos.y});
    double lead = w.laser ? (w.w_wd + 1.0) : (w.w_wd + d / std::max(0.1, w.w_speed) + 1.0);
    Vec pred{aim_target->x + aim_target->vx * lead, aim_target->y + aim_target->vy * lead};
    aim = unit(pred - w.me_pos);
  }

  // ================= 出手 =================
  bool fire = false, melee = false, activate = false, boost = false;
  Vec target_point{0, 0};
  bool has_target_point = false;

  if (target) {
    bool clear_shot = shoot_target != nullptr;
    if (clear_shot && w.me.weapon_cd <= 0 && w.me.windup <= 0) fire = true;

    // 近战：电棍要抽能，就抽最能开炮的那个；重刀要打失衡就打最强的那个。
    const Unit *melee_target = nullptr;
    if (dist <= w.m_range + 0.4 && w.me.melee_cd <= 0 && w.me.melee_wd <= 0) {
      double their_impact = 30;
      for (const Unit &f : w.foes) {
        if (f.out) continue;
        double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
        if (d < dist) their_impact = 40;      // 常见的是打桩机/脉冲重刀
      }
      bool safe = their_impact < w.stability || w.m_impact >= w.stability;
      // 电棍：抽能对能量型敌人很值（他20tick开不了炮），值得挨一刀。
      bool worth_drain = false;
      if (w.m_drain > 0) {
        for (const Unit &f : w.foes) {
          if (f.out) continue;
          double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
          if (d > w.m_range + 0.4) continue;
          bool spendy = (f.wpn == "cannon" || f.wpn == "laser" || f.mod == "missile" ||
                         f.mod == "shield" || f.mod == "slowfield");
          if (spendy) { worth_drain = true; break; }
        }
      }
      // 对方已经失衡：它挥不动刀，这一刀白嫖。
      if (target->stagger > 0) safe = true;
      if (safe || worth_drain) {
        melee_target = target;
        // 电棍：优先抽能量型敌人（激光/重炮/导弹/盾），让他开不了枪
        if (w.m_drain > 0) {
          double best_drain = 0;
          for (const Unit &f : w.foes) {
            if (f.out) continue;
            double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
            if (d > w.m_range + 0.4) continue;
            double worth = (f.wpn == "cannon" ? 3.0 : (f.wpn == "laser" ? 3.0 : 1.0)) +
                           (f.mod == "shield" || f.mod == "missile" || f.mod == "slowfield" ? 2.0 : 0.0);
            if (f.stagger > 0) worth += 2.0;             // 失衡的更好打
            if (worth > best_drain) { best_drain = worth; melee_target = &f; }
          }
        }
        if (melee_target) {
          Vec sd = unit(Vec{melee_target->x - w.me_pos.x, melee_target->y - w.me_pos.y});
          melee = true;
          aim = sd;                     // 近战锁方向：这一刀要对准人
        }
      }
    }

    // 功能件
    if (w.me.module_cd <= 0) {
      // 电量留给冲刺（逃命），别把最后一格电花在功能件上。
      double reserve = 20.0;
      if (w.mod == "slowfield") {
        // 减速领域是这一局最大的武器：把追我的人钉在原地，我边打边绕。
        // 落点要有提前量（飞行 12 tick），但只跟一半，跑得快的会跑出圈。
        // 优先钉住集火目标（后面我要贴上去抽它能量），其次是冲我来的近战。
        const Unit *zone_target = nullptr;
        double best_score = 1e18;
        for (const Unit &f : w.foes) {
          if (f.out) continue;
          double d = len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y});
          if (d > w.mod_range) continue;
          double score = d;
          if (&f == target) score -= 8.0;           // 集火目标优先
          if (d < 9) score -= 6.0;                 // 冲我来的近战优先
          if (f.slow > 0) score += 20.0;            // 已经慢了，别浪费
          if (score < best_score) { best_score = score; zone_target = &f; }
        }
        if (zone_target && w.me.energy >= reserve + 18.0) {
          Vec p{zone_target->x + zone_target->vx * 7.0, zone_target->y + zone_target->vy * 7.0};
          // 落点必须在我14射程内、且在场地内，否则领域根本不会启动（白等一个冷却）。
          Vec off = p - w.me_pos;
          double ol = len(off);
          if (ol > 13.0 && ol > 0.01) p = w.me_pos + off * (13.0 / ol);
          p.x = clampd(p.x, -17.4, 17.4);
          p.y = clampd(p.y, -11.4, 11.4);
          target_point = free_point(w.walls, p, 1.9);
          has_target_point = true;
          activate = true;
        }
      } else if (w.mod == "shield") {
        for (const Unit &f : w.foes) {
          if (f.out) continue;
          if (len(Vec{f.x - w.me_pos.x, f.y - w.me_pos.y}) < 11) {
            activate = true;
            break;
          }
        }
      } else if (w.mod == "hook") {
        if (dist <= w.mod_range && dist > 4.0) {
          target_point = Vec{target->x, target->y};
          has_target_point = true;
          activate = true;
        }
      }
    }
  }

  // 冲刺：被近战追着的时候用来拉开距离（冲刺不吃减速）；追风筝手时用来贴上去。
  if (w.me.boost_cd <= 0 && w.me.energy >= 19.0) {
    bool fleeing_from_me = target && dot(unit(to_target), Vec{target->vx, target->vy}) > 0.02;
    if (dist < threat_reach + 2.0) boost = true;                       // 逃命
    else if (my_hp < 0.3 && dist < 12) boost = true;
    else if (target && dist > 13 && my_hp > 0.5 && w.me.energy >= 45.0) boost = true;   // 拉近
  }

  J ord = J::object();
  ord["move"] = J::array{move.x, move.y};
  ord["aim"] = J::array{aim.x, aim.y};
  ord["fire"] = fire;
  ord["melee"] = melee;
  ord["activate"] = activate;
  ord["boost"] = boost;
  if (has_target_point) ord["target"] = J::array{target_point.x, target_point.y};
  return ord;
}

inline J step(const J &obs) {
  try {
    return step_impl(obs);
  } catch (...) {
    return J::object{};
  }
}

}  // namespace mech_policy
