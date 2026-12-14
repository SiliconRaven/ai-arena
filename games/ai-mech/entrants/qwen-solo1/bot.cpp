#include "include/json.hpp"
#include "include/step_worker.hpp"

#include <algorithm>
#include <cmath>
#include <queue>
#include <string>
#include <vector>

namespace {

using J = mini_json::Json;

struct Vec {
  double x = 0, y = 0;
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
Vec operator*(Vec a, double s) { return {a.x * s, a.y * s}; }
double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
double norm2(Vec a) { return dot(a, a); }
double norm(Vec a) { return std::sqrt(norm2(a)); }
Vec unit(Vec a) {
  double l = norm(a);
  return l > 1e-9 ? a * (1.0 / l) : Vec{};
}
double cl(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct Rect {
  Vec c, h;
};

double rect_entry(Vec s, Vec d, Rect b, double pad) {
  double enter = 0, leave = 1;
  for (int axis = 0; axis < 2; ++axis) {
    double off = axis == 0 ? s.x - b.c.x : s.y - b.c.y;
    double ext = (axis == 0 ? b.h.x : b.h.y) + pad;
    double sp = axis == 0 ? d.x : d.y;
    if (sp == 0) {
      if (std::abs(off) >= ext) return 2;
      continue;
    }
    double a = (-ext - off) / sp, b2 = (ext - off) / sp;
    enter = std::max(enter, std::min(a, b2));
    leave = std::min(leave, std::max(a, b2));
    if (enter >= leave) return 2;
  }
  return enter;
}

double num(const J &j, const char *k, double d = 0) {
  return j.contains(k) && j.at(k).is_number() ? j.at(k).as_double() : d;
}
int inum(const J &j, const char *k, int d = 0) {
  return j.contains(k) && j.at(k).is_number() ? static_cast<int>(j.at(k).as_double()) : d;
}
std::string str(const J &j, const char *k, const char *d = "") {
  return j.contains(k) && j.at(k).is_string() ? j.at(k).as_string() : std::string(d);
}

struct Mech {
  int seat = 0, team = 0;
  bool out = false;
  Vec p, v, aim;
  double hp = 0, max_hp = 1, barrier = 0;
  int weapon_cd = 0, melee_cd = 0, module_cd = 0, boost_cd = 0;
  int windup = 0, melee_windup = 0, shield = 0, dash = 0;
  int stagger = 0, immune = 0, slow = 0, pull_ticks = 0, pulled_by = -1;
  bool pulled = false;
  Vec pull_src;
  double strain = 0, stability = 1, energy = 0, capacity = 0;
  std::string chassis, weapon, melee, module, booster, generator;
  double radius = 0.6, speed = 0.2, charge_move = 1;
  double w_range = 0, w_speed = 0, w_energy = 0, w_damage = 0;
  int w_windup = 0, w_cd = 0;
  double m_range = 0, m_arc = 0.7, m_energy = 0, m_damage = 0, lunge = 0;
  int m_windup = 0, m_cd = 0;
  bool pierce = false;
  double mod_energy = 0, boost_energy = 0;
  bool has_melee = false;
};

struct Shot {
  Vec p, v;
  std::string kind;
  int owner = 0, ttl = 0, team = 0;
};
struct Field {
  Vec p;
  double r = 0;
  int ttl = 0, team = 0;
};
struct Pack {
  Vec p;
  std::string kind;
  bool ready = false;
};

struct World {
  const J *rules = nullptr;
  std::vector<Mech> mechs;
  std::vector<Rect> cover;
  std::vector<Shot> shots;
  std::vector<Field> fields;
  std::vector<Pack> packs;
  Vec zone{18, 12};
  Vec arena{18, 12};
  int tick = 0, me = 0;
  double decay_delay = 14;

  const J &part(const Mech &m, const char *slot) const {
    const std::string *name = nullptr;
    if (std::string(slot) == "chassis") name = &m.chassis;
    else if (std::string(slot) == "weapon") name = &m.weapon;
    else if (std::string(slot) == "melee") name = &m.melee;
    else if (std::string(slot) == "module") name = &m.module;
    else if (std::string(slot) == "booster") name = &m.booster;
    else name = &m.generator;
    return rules->at("parts").at(slot).at(*name);
  }
  bool los(Vec a, Vec b, double pad = 0) const {
    for (const Rect &r : cover)
      if (rect_entry(a, b - a, r, pad) < 1) return false;
    return true;
  }
  bool in_field(Vec p, int my_team) const {
    for (const Field &f : fields)
      if (f.team != my_team && norm2(p - f.p) <= f.r * f.r) return true;
    return false;
  }
};

void load_mech(const J &p, const J &rules, Mech &m) {
  m.seat = inum(p, "seat");
  m.team = inum(p, "team");
  m.out = p.contains("out") && p.at("out").as_bool();
  m.p = {num(p, "x"), num(p, "y")};
  m.v = {num(p, "vx"), num(p, "vy")};
  m.aim = unit({num(p, "dx"), num(p, "dy")});
  m.hp = num(p, "hp");
  m.max_hp = std::max(1.0, num(p, "max_hp", 1));
  m.barrier = num(p, "barrier");
  m.weapon_cd = inum(p, "weapon_cd");
  m.melee_cd = inum(p, "melee_cd");
  m.module_cd = inum(p, "module_cd");
  m.boost_cd = inum(p, "boost_cd");
  m.windup = inum(p, "windup");
  m.melee_windup = inum(p, "melee_windup");
  m.shield = inum(p, "shield");
  m.dash = inum(p, "dash");
  m.stagger = inum(p, "stagger");
  m.immune = inum(p, "stagger_immune");
  m.slow = inum(p, "slow");
  m.pull_ticks = inum(p, "pull_ticks");
  m.strain = num(p, "strain");
  m.stability = std::max(1.0, num(p, "stability", 1));
  m.energy = num(p, "energy");
  m.capacity = num(p, "capacity");
  const J &lo = p.at("loadout");
  m.chassis = str(lo, "chassis", "light");
  m.weapon = str(lo, "weapon", "repeater");
  m.melee = str(lo, "melee", "pulseblade");
  m.module = str(lo, "module", "none");
  m.booster = str(lo, "booster", "eco");
  m.generator = str(lo, "generator", "regen");
  const J &ch = rules.at("parts").at("chassis").at(m.chassis);
  m.radius = num(ch, "radius", 0.6);
  m.charge_move = num(ch, "charge_move", 1);
  double mass = 0, limit = num(ch, "load_limit", 42);
  const char *slots[] = {"chassis", "weapon", "melee", "module", "booster", "generator"};
  const std::string *names[] = {&m.chassis, &m.weapon, &m.melee, &m.module, &m.booster, &m.generator};
  for (int i = 0; i < 6; ++i) mass += num(rules.at("parts").at(slots[i]).at(*names[i]), "mass");
  m.speed = num(ch, "speed", 0.2) * (1 - 0.18 * mass / std::max(1.0, limit));
  const J &w = rules.at("parts").at("weapon").at(m.weapon);
  m.w_windup = inum(w, "windup");
  m.w_cd = inum(w, "cooldown");
  m.w_energy = num(w, "energy");
  m.w_damage = num(w, "damage");
  if (m.weapon == "laser") {
    m.w_range = num(w, "range", 24);
    m.w_speed = 0;
  } else {
    m.w_speed = num(w, "speed", 1);
    m.w_range = m.w_speed * inum(w, "ttl", 20);
  }
  const J &ml = rules.at("parts").at("melee").at(m.melee);
  m.has_melee = true;
  m.m_range = num(ml, "range", 2);
  m.m_arc = num(ml, "arc_cos", 0.7);
  m.m_energy = num(ml, "energy");
  m.m_damage = num(ml, "damage");
  m.m_windup = inum(ml, "windup", 6);
  m.m_cd = inum(ml, "cooldown", 36);
  m.lunge = num(ml, "lunge_speed");
  m.pierce = ml.contains("pierce_shield") && ml.at("pierce_shield").as_bool();
  m.mod_energy = num(rules.at("parts").at("module").at(m.module), "energy");
  m.boost_energy = num(rules.at("parts").at("booster").at(m.booster), "energy");
}

World parse(const J &obs) {
  World w;
  w.rules = &obs.at("rules");
  w.tick = inum(obs, "tick");
  w.me = inum(obs, "seat");
  const J &stage = w.rules->at("stage");
  w.arena = {num(stage, "width", 36) / 2, num(stage, "height", 24) / 2};
  for (const J &c : stage.at("cover").as_array())
    w.cover.push_back({{num(c, "x"), num(c, "y")}, {num(c, "width") / 2, num(c, "height") / 2}});
  if (obs.contains("zone")) w.zone = {num(obs.at("zone"), "half_width", 18), num(obs.at("zone"), "half_height", 12)};
  for (const J &p : obs.at("players").as_array()) {
    Mech m;
    load_mech(p, *w.rules, m);
    w.mechs.push_back(m);
  }
  for (Mech &m : w.mechs)
    if (m.pull_ticks > 0 && m.pulled_by >= 0 && m.pulled_by < static_cast<int>(w.mechs.size()) &&
        !w.mechs[m.pulled_by].out) {
      m.pulled = true;
      m.pull_src = w.mechs[m.pulled_by].p;
    }
  if (obs.contains("shots"))
    for (const J &s : obs.at("shots").as_array()) {
      Shot sh;
      sh.p = {num(s, "x"), num(s, "y")};
      sh.v = {num(s, "vx"), num(s, "vy")};
      sh.kind = str(s, "kind");
      sh.owner = inum(s, "owner");
      sh.ttl = inum(s, "ttl");
      sh.team = w.mechs[sh.owner].team;
      w.shots.push_back(sh);
    }
  if (obs.contains("fields"))
    for (const J &f : obs.at("fields").as_array())
      w.fields.push_back({{num(f, "x"), num(f, "y")}, num(f, "radius", 2.6), inum(f, "ttl"), inum(f, "team")});
  if (obs.contains("pickups"))
    for (const J &p : obs.at("pickups").as_array())
      w.packs.push_back({{num(p, "x"), num(p, "y")}, str(p, "kind"), p.contains("ready") && p.at("ready").as_bool()});
  return w;
}

// ---------------------------------------------------------------- navigation
struct Nav {
  static constexpr double CELL = 0.5;
  int nx = 0, ny = 0;
  Vec origin;
  std::vector<unsigned char> block;
  std::vector<float> cost;

  void build(const World &w, double radius) {
    origin = {-w.arena.x, -w.arena.y};
    nx = static_cast<int>(std::ceil(2 * w.arena.x / CELL));
    ny = static_cast<int>(std::ceil(2 * w.arena.y / CELL));
    block.assign(nx * ny, 0);
    cost.assign(nx * ny, 0);
    double pad = radius + 0.12;
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        Vec c = center(i, j);
        int k = j * nx + i;
        for (const Rect &r : w.cover)
          if (std::abs(c.x - r.c.x) <= r.h.x + pad && std::abs(c.y - r.c.y) <= r.h.y + pad) {
            block[k] = 1;
            break;
          }
        if (block[k]) continue;
        float extra = 0;
        if (std::abs(c.x) > w.zone.x - 0.6 || std::abs(c.y) > w.zone.y - 0.6) extra += 8;
        if (w.in_field(c, w.mechs[w.me].team)) extra += 5;
        cost[k] = extra;
      }
  }
  Vec center(int i, int j) const { return {origin.x + (i + 0.5) * CELL, origin.y + (j + 0.5) * CELL}; }
  int idx(Vec p) const {
    int i = cl(static_cast<int>((p.x - origin.x) / CELL), 0, nx - 1);
    int j = cl(static_cast<int>((p.y - origin.y) / CELL), 0, ny - 1);
    return j * nx + i;
  }
  int free_near(int k) const {
    if (!block[k]) return k;
    int ci = k % nx, cj = k / nx;
    for (int r = 1; r <= 5; ++r)
      for (int dj = -r; dj <= r; ++dj)
        for (int di = -r; di <= r; ++di) {
          if (std::max(std::abs(di), std::abs(dj)) != r) continue;
          int i = ci + di, j = cj + dj;
          if (i < 0 || j < 0 || i >= nx || j >= ny) continue;
          int q = j * nx + i;
          if (!block[q]) return q;
        }
    return k;
  }
  bool clear(Vec a, Vec b, double pad) const {
    for (const Rect &r : cover_ref)
      if (rect_entry(a, b - a, r, pad) < 1) return false;
    return true;
  }
  std::vector<Rect> cover_ref;

  Vec steer(const World &w, Vec from, Vec goal, double radius, bool stuck) {
    cover_ref = w.cover;
    double pad = radius + 0.16;
    if (clear(from, goal, pad)) return unit(goal - from);
    build(w, radius);
    int start = free_near(idx(from)), finish = free_near(idx(goal));
    if (start == finish) return unit(goal - from);
    const float INF = 1e9f;
    std::vector<float> g(nx * ny, INF);
    std::vector<int> prev(nx * ny, -1);
    using Node = std::pair<float, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
    g[start] = 0;
    open.push({0, start});
    int fi = finish % nx, fj = finish / nx;
    auto h = [&](int k) {
      int i = k % nx, j = k / nx;
      double dx = std::abs(i - fi), dy = std::abs(j - fj);
      return static_cast<float>(std::max(dx, dy) + 0.41421 * std::min(dx, dy));
    };
    int found = -1;
    while (!open.empty()) {
      auto top = open.top();
      open.pop();
      int k = top.second;
      if (top.first > g[k] + h(k) + 1e-4f) continue;
      if (k == finish) {
        found = k;
        break;
      }
      int i = k % nx, j = k / nx;
      for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
          if (!di && !dj) continue;
          int ni = i + di, nj = j + dj;
          if (ni < 0 || nj < 0 || ni >= nx || nj >= ny) continue;
          int q = nj * nx + ni;
          if (block[q]) continue;
          if (di && dj && (block[j * nx + ni] || block[nj * nx + i])) continue;
          float step = (di && dj) ? 1.41421f : 1.0f;
          float ng = g[k] + step + cost[q];
          if (ng < g[q] - 1e-4f) {
            g[q] = ng;
            prev[q] = k;
            open.push({ng + h(q), q});
          }
        }
    }
    if (found < 0) return unit(goal - from);
    std::vector<int> path;
    for (int k = finish; k != -1; k = prev[k]) path.push_back(k);
    std::reverse(path.begin(), path.end());
    // Pull the string with less padding than the grid uses: at a legal resting spot the mech is
    // exactly radius away from cover, so grid padding would swallow its own position and block every ray.
    double pull = radius * 0.9;
    Vec best{};
    bool have = false;
    // When we are already pinned against something, follow the grid path node by node: it keeps the
    // full clearance, while a shortcut ray can graze a corner the body cannot actually pass.
    if (!stuck)
      for (size_t t = path.size(); t-- > 1;) {
        Vec c = center(path[t] % nx, path[t] / nx);
        if (clear(from, c, pull)) {
          best = c;
          have = true;
          break;
        }
      }
    if (!have) best = center(path[std::min<size_t>(1, path.size() - 1)] % nx,
                             path[std::min<size_t>(1, path.size() - 1)] / nx);
    if (norm2(best - from) < 0.04) {
      size_t k = std::min<size_t>(2, path.size() - 1);
      best = center(path[k] % nx, path[k] / nx);
    }
    return unit(best - from);
  }
};

// ---------------------------------------------------------------- helpers
bool faces(const Mech &m, Vec from) {
  Vec d = unit(from - m.p);
  return norm2(d) > 0 && dot(d, m.aim) >= 0.45;
}
bool shielded_against(const Mech &m, Vec from) { return m.shield > 1 && faces(m, from); }

Vec predict(const Mech &m, double ticks) {
  if (m.stagger > 0) return m.p;
  if (m.pulled) {
    Vec d = m.pull_src - m.p;
    double l = norm(d), step = 0.42 * ticks;
    return l <= step ? m.pull_src : m.p + unit(d) * step;
  }
  Vec v = m.v;
  double cap = m.speed * (m.slow > 0 ? 0.55 : 1.0) * 1.05 + 0.02;
  if (m.dash > 0) cap = std::max(cap, norm(v) * 1.05);
  double l = norm(v);
  if (l > cap) v = v * (cap / l);
  return m.p + v * ticks;
}

double hp_ratio(const Mech &m) { return m.hp / m.max_hp; }

int focus_target(const World &w) {
  const Mech &me = w.mechs[w.me];
  int best = -1;
  for (const Mech &m : w.mechs) {
    if (m.out || m.team == me.team) continue;
    if (best < 0) {
      best = m.seat;
      continue;
    }
    const Mech &b = w.mechs[best];
    double r1 = hp_ratio(m), r2 = hp_ratio(b);
    if (r1 < r2 - 1e-9 || (std::abs(r1 - r2) <= 1e-9 && m.seat < b.seat)) best = m.seat;
  }
  return best;
}

Vec zone_goal(const World &w, Vec g, double radius) {
  double mx = std::max(0.4, w.zone.x - radius - 0.5);
  double my = std::max(0.4, w.zone.y - radius - 0.5);
  return {cl(g.x, -mx, mx), cl(g.y, -my, my)};
}

}  // namespace

int main() {
  return me_step_worker::run_policy([](const J &obs) -> J {
    World w = parse(obs);
    const Mech &me = w.mechs[w.me];
    if (me.out) return J(nullptr);
    int focus = focus_target(w);
    if (focus < 0) return J(nullptr);
    // Keep the agreed focus, but brawl with whoever is actually on top of us when the focus is behind cover.
    int chase = focus;
    {
      double df = norm(w.mechs[focus].p - me.p);
      if (!w.los(me.p, w.mechs[focus].p, 0.05) || df > 6) {
        double bd = 1e9;
        for (const Mech &m : w.mechs) {
          if (m.out || m.team == me.team) continue;
          double d = norm(m.p - me.p);
          if (d < 5.5 && d < df - 1.5 && d < bd) {
            bd = d;
            chase = m.seat;
          }
        }
      }
    }
    const Mech &foe = w.mechs[chase];

    // ---- posture -------------------------------------------------------
    double dist = norm(foe.p - me.p);
    bool brawler = me.weapon == "repeater" || me.weapon == "shotgun";
    bool lance = me.lunge > 0;
    bool foe_disabled = foe.stagger > 0 || foe.slow > 0 || foe.pull_ticks > 0;
    bool melee_mode = brawler || dist < 4.6 || (foe_disabled && dist < 9.0) || (lance && dist < 7.0);
    if (me.shield > 6) melee_mode = true;  // shield is up: spend the window brawling
    // A slow chassis cannot hold a 16-unit gap: it backs into the arena wall and plinks from there
    // while its ally fights alone. Keep a shorter standoff so the shield and baton stay in the fight.
    double standoff = me.weapon == "laser" ? (me.speed < 0.16 ? 11.0 : 16.0) : 12.0;
    double want = melee_mode ? (lance ? 5.0 : 1.9) : standoff;
    if (me.weapon == "shotgun") want = 2.4;

    // ---- movement goal -------------------------------------------------
    Vec goal = foe.p;
    bool urgent_zone = std::abs(me.p.x) > w.zone.x - me.radius || std::abs(me.p.y) > w.zone.y - me.radius;

    // pickups: repair goes to whichever ally is closer, shield to the other
    const Mech *ally = nullptr;
    for (const Mech &m : w.mechs)
      if (!m.out && m.team == me.team && m.seat != me.seat) ally = &m;
    const Pack *want_pack = nullptr;
    double pack_score = -1e9;
    for (const Pack &pk : w.packs) {
      if (!pk.ready) continue;
      if (std::abs(pk.p.x) > w.zone.x - 1 || std::abs(pk.p.y) > w.zone.y - 1) continue;
      double d = norm(pk.p - me.p);
      double da = ally ? norm(pk.p - ally->p) : 1e9;
      bool mine = d <= da;
      if (pk.kind == "repair") {
        // Agreed with seat 1: a lone badly-hurt mech claims the pack; otherwise the closer one does.
        double deficit = me.max_hp - me.hp;
        double da_def = ally ? ally->max_hp - ally->hp : 0;
        if (deficit < 25 && da_def < 25) continue;
        bool i_hurt = deficit >= 60, a_hurt = da_def >= 60;
        if (i_hurt != a_hurt) {
          mine = i_hurt;
          double hurt_d = i_hurt ? d : da, other_d = i_hurt ? da : d;
          if (hurt_d > 14 && other_d < 5) mine = !i_hurt;
        } else {
          mine = d < da - 1e-9 || (std::abs(d - da) <= 1e-9 && (!ally || me.seat < ally->seat));
        }
        if (!mine || deficit < 25) continue;
      } else {
        if (mine && ally && me.barrier > 25) continue;
        if (!mine && ally && ally->barrier > 25) continue;
        if (me.barrier > 40) continue;
      }
      double sc = -d;
      if (pk.kind == "repair") sc += (me.max_hp - me.hp) * 0.06;
      if (d > 16) sc -= 8;
      if (sc > pack_score) {
        pack_score = sc;
        want_pack = &pk;
      }
    }
    bool kill_now = foe.hp + foe.barrier < 70 && dist < 9;
    if (want_pack && !kill_now && !urgent_zone) goal = want_pack->p;

    if (goal.x == foe.p.x && goal.y == foe.p.y && !melee_mode) {
      // standoff: pick a bearing that keeps a clear shooting lane
      Vec base = unit(me.p - foe.p);
      if (norm2(base) == 0) base = {1, 0};
      double best_sc = -1e9;
      Vec best = foe.p + base * want;
      for (int k = 0; k < 16; ++k) {
        double a = k * (2 * 3.14159265358979 / 16);
        Vec dir{std::cos(a), std::sin(a)};
        Vec cand = foe.p + dir * want;
        if (std::abs(cand.x) > w.arena.x - 1 || std::abs(cand.y) > w.arena.y - 1) continue;
        double sc = -norm(cand - me.p) * 0.35;
        sc += w.los(cand, foe.p, 0.1) ? 6 : -6;
        if (std::abs(cand.x) > w.zone.x - 1 || std::abs(cand.y) > w.zone.y - 1) sc -= 12;
        if (w.in_field(cand, me.team)) sc -= 6;
        sc += dot(dir, base) * 1.5;
        if (sc > best_sc) {
          best_sc = sc;
          best = cand;
        }
      }
      goal = best;
    }
    if (melee_mode && !want_pack) {
      goal = predict(foe, 4);
      bool swing_ready = me.melee_cd <= 1 && me.energy >= me.m_energy;
      if (dist < want - 0.35 && !kill_now && !swing_ready) {
        Vec side = unit({-(foe.p.y - me.p.y), foe.p.x - me.p.x});
        double sway = std::sin(w.tick * 0.07 + me.seat) > 0 ? 1 : -1;
        goal = me.p + side * (2.0 * sway) + unit(foe.p - me.p) * 0.4;
      }
    }
    // Guard: put our body and shield between the fragile ally and their ranged threat.
    const Mech *guard_threat = nullptr;
    if (ally && me.module == "shield" && !want_pack && !kill_now && dist > 5.0 &&
        norm(ally->p - me.p) < 14 && hp_ratio(*ally) <= hp_ratio(me) + 0.15) {
      double bd = 1e9;
      for (const Mech &m : w.mechs) {
        if (m.out || m.team == me.team) continue;
        if (m.weapon != "cannon" && m.weapon != "laser" && m.module != "missile") continue;
        double d = norm(m.p - ally->p);
        if (d > 6 && d < bd) {
          bd = d;
          guard_threat = &m;
        }
      }
      if (guard_threat) goal = ally->p + unit(guard_threat->p - ally->p) * 2.2;
    }
    goal = zone_goal(w, goal, me.radius);
    if (urgent_zone) {
      goal = zone_goal(w, {me.p.x * 0.2, me.p.y * 0.2}, me.radius);
      if (norm(goal - me.p) < 0.5) goal = {0, 0};
    }
    if (w.in_field(me.p, me.team) && !kill_now && !urgent_zone) {
      Vec away = unit(me.p - foe.p);
      goal = zone_goal(w, me.p + away * 3.0, me.radius);
    }

    Nav nav;
    Vec move = nav.steer(w, me.p, goal, me.radius, norm(me.v) < 0.02 && me.stagger == 0);
    if (norm2(goal - me.p) < 0.09) move = {};
    if (norm(move) > 1) move = unit(move);
    // During a swing the aim is locked, so walk straight along it: re-planning every 3 ticks would
    // drift the body away from the position the hit was predicted at.
    if (me.melee_windup > 0 && !lance && !me.pulled && norm2(me.aim) > 0) move = me.aim;
    // Two bodies pressed to exactly touching can round a hair inside each other, and then the engine
    // blocks every axis for both until the zone kills one. Keep a hair of clearance instead.
    for (const Mech &o : w.mechs) {
      if (o.out || o.seat == me.seat) continue;
      Vec d = o.p - me.p;
      if (norm2(d) == 0 || norm(d) - (me.radius + o.radius) > 0.06) continue;
      Vec n = unit(d);
      double toward = dot(move, n);
      if (toward > -0.12) move = move - n * (toward + 0.12);
    }
    if (norm(move) > 1) move = unit(move);

    // ---- aiming --------------------------------------------------------
    int shoot = focus;
    {
      double best = -1e9;
      for (const Mech &m : w.mechs) {
        if (m.out || m.team == me.team) continue;
        double d = norm(m.p - me.p);
        if (d > me.w_range) continue;
        if (!w.los(me.p, m.p, 0.05)) continue;
        double sc = -hp_ratio(m) * 10 - d * 0.05;
        if (m.seat == focus) sc += 4;
        if (shielded_against(m, me.p)) sc -= 12;
        if (sc > best) {
          best = sc;
          shoot = m.seat;
        }
      }
    }
    const Mech &tgt = w.mechs[shoot];

    Vec aim = unit(tgt.p - me.p);
    bool do_fire = false, do_melee = false;

    // melee: predict both bodies at the resolution tick, for every enemy in reach
    if (me.has_melee && me.melee_cd <= 1 && me.melee_windup == 0 && me.windup == 0 &&
        me.energy >= me.m_energy && me.stagger == 0) {
      double wup = me.m_windup;
      double walk = me.speed * (me.slow > 0 ? 0.55 : 1.0) * wup;
      double best = -1e9;
      for (const Mech &e : w.mechs) {
        if (e.out || e.team == me.team) continue;
        Vec tp = predict(e, wup);
        Vec dir = unit(tp - me.p);
        if (norm2(dir) == 0) continue;
        Vec swing = me.p;
        for (int it = 0; it < 4; ++it) {
          swing = me.pulled ? predict(me, wup)
                            : (lance ? me.p + dir * (me.lunge * wup) : me.p + dir * walk);
          tp = predict(e, wup);
          Vec nd = unit(tp - swing);
          if (norm2(nd) == 0) break;
          dir = nd;
        }
        if (norm(tp - swing) > me.m_range * 0.98) continue;
        if (!w.los(swing, tp, 0.02)) continue;
        if (lance && !w.los(me.p, swing, me.radius * 0.5)) continue;
        if (!me.pierce && shielded_against(e, swing)) continue;
        double sc = -hp_ratio(e) * 10;
        if (e.seat == focus) sc += 4;
        if (e.stagger > 0) sc += 2;
        if (e.stagger >= wup + 2) sc += 8;
        if (sc > best) {
          best = sc;
          do_melee = true;
          aim = dir;
        }
      }
    }

    if (do_melee && !lance && !me.pulled) move = aim;

    // ranged
    if (!do_melee && me.weapon_cd <= 1 && me.windup == 0 && me.melee_windup == 0 &&
        me.energy >= me.w_energy && me.stagger == 0) {
      double wup = me.w_windup;
      Vec fire_pos = me.p + move * (me.speed * me.charge_move * wup);
      Vec ap = predict(tgt, wup);
      if (me.w_speed > 0) {
        for (int it = 0; it < 4; ++it) {
          double t = norm(ap - fire_pos) / me.w_speed;
          ap = predict(tgt, wup + t);
        }
      }
      double d = norm(ap - fire_pos);
      bool in_range = d <= me.w_range * 0.96;
      bool lane = w.los(fire_pos, ap, 0.05);
      bool worth = !shielded_against(tgt, fire_pos) || me.w_energy == 0;
      if (me.weapon == "shotgun") in_range = d <= 4.2;
      if (in_range && lane && worth) {
        do_fire = true;
        aim = unit(ap - fire_pos);
      } else if (norm2(aim) == 0) {
        aim = unit(tgt.p - me.p);
      }
    }
    if (!do_fire && !do_melee) {
      Vec ap = predict(tgt, me.w_windup + (me.w_speed > 0 ? dist / std::max(0.1, me.w_speed) : 0));
      if (norm2(ap - me.p) > 0) aim = unit(ap - me.p);
    }

    // ---- module --------------------------------------------------------
    if (guard_threat && me.shield > 0 && !do_melee) {
      Vec gd = unit(guard_threat->p - me.p);
      if (norm2(gd) > 0) {
        if (dot(unit(tgt.p - me.p), gd) < 0.85) do_fire = false;
        aim = gd;
      }
    }
    bool do_mod = false;
    Vec mod_aim = aim;
    Vec lob{};
    if (me.module == "shield" && me.module_cd <= 1 && me.shield == 0 && me.energy >= me.mod_energy &&
        me.stagger == 0) {
      double worst = 0;
      Vec threat_dir{};
      auto offer = [&](double sc, Vec dir) {
        if (sc > worst && norm2(dir) > 0) {
          worst = sc;
          threat_dir = dir;
        }
      };
      for (const Mech &m : w.mechs) {
        if (m.out || m.team == me.team) continue;
        double d = norm(m.p - me.p);
        Vec dir = unit(m.p - me.p);
        if (m.windup > 0 && d < 30 && dot(unit(me.p - m.p), m.aim) > 0.7)
          offer(m.weapon == "cannon" ? 100 : 95, dir);
        if (m.melee_windup > 0 && d < m.m_range + 2.0) {
          const J &ml = w.rules->at("parts").at("melee").at(m.melee);
          if (!(ml.contains("pierce_shield") && ml.at("pierce_shield").as_bool())) offer(80, dir);
        }
      }
      for (const Shot &s : w.shots) {
        if (s.team == me.team) continue;
        double sp = norm(s.v);
        if (sp < 1e-6) continue;
        double t = dot(me.p - s.p, s.v) / (sp * sp);
        if (t < -0.5 || t > 8) continue;
        if (norm(s.p + s.v * std::max(0.0, t) - me.p) > me.radius + 1.0) continue;
        double sc = 0;
        if (s.kind == "cannon") sc = 100;
        else if (s.kind == "hook") sc = 85;
        else if (s.kind == "missile") sc = 70;
        else if (s.kind == "shotgun") sc = 50;
        else if (s.kind == "repeater") sc = (me.strain + 10 >= me.stability || me.hp < me.max_hp * 0.4) ? 90 : 20;
        offer(sc, unit(s.p - me.p));
      }
      if (worst >= 45) {
        do_mod = true;
        mod_aim = threat_dir;
        aim = mod_aim;
        Vec shot_dir = unit(tgt.p - me.p);
        if (dot(shot_dir, mod_aim) < 0.9) {
          do_fire = false;
          do_melee = false;
        }
      }
    } else if (me.module == "hook" && me.module_cd <= 1 && me.energy >= me.mod_energy && dist > 3.2 &&
               dist < 13 && w.los(me.p, foe.p, 0.05) && !shielded_against(foe, me.p) && me.stagger == 0) {
      do_mod = true;
      lob = predict(foe, dist / 0.75);
      aim = unit(lob - me.p);
    } else if (me.module == "missile" && me.module_cd <= 1 && me.energy >= me.mod_energy && dist < 16 &&
               me.stagger == 0) {
      do_mod = true;
      aim = unit(predict(foe, 6) - me.p);
    } else if (me.module == "slowfield" && me.module_cd <= 1 && me.energy >= me.mod_energy && dist < 13 &&
               me.stagger == 0) {
      Vec land = predict(foe, 12);
      land = {cl(land.x, -w.arena.x + 0.5, w.arena.x - 0.5), cl(land.y, -w.arena.y + 0.5, w.arena.y - 0.5)};
      if (norm(land - me.p) <= 14) {
        do_mod = true;
        lob = land;
      }
    }

    // ---- boost ---------------------------------------------------------
    bool do_boost = false;
    double reserve = 0;
    if (me.module == "shield") {
      for (const Mech &m : w.mechs)
        if (!m.out && m.team != me.team && (m.weapon == "cannon" || m.weapon == "laser")) reserve = me.mod_energy;
    }
    if (me.boost_cd <= 1 && me.dash == 0 && me.stagger == 0 && me.pull_ticks == 0 &&
        me.energy >= me.boost_energy + reserve && !do_mod) {
      bool close = melee_mode && dist > want + 1.6 && w.los(me.p, foe.p, 0.1);
      bool grab = want_pack && norm(want_pack->p - me.p) > 3.0;
      bool flee = !melee_mode && dist < want - 3.0 && hp_ratio(me) < 0.45;
      bool dodge = false;
      for (const Mech &m : w.mechs)
        if (!m.out && m.team != me.team && m.windup > 0 && m.weapon == "cannon" && me.module != "shield" &&
            norm(m.p - me.p) < 24)
          dodge = true;
      if (close || grab || flee || dodge) {
        do_boost = true;
        if (dodge && !close && !grab) {
          Vec side = unit({-(foe.p.y - me.p.y), foe.p.x - me.p.x});
          move = side;
        } else if (flee) {
          move = unit(me.p - foe.p);
        }
      }
    }
    if (lance && do_melee) do_boost = false;

    J order{{"move", J::array{move.x, move.y}}, {"aim", J::array{aim.x, aim.y}},
            {"fire", do_fire},           {"melee", do_melee},      {"activate", do_mod},
            {"boost", do_boost}};
    if (do_mod && (me.module == "slowfield")) order["target"] = J::array{lob.x, lob.y};
    return order;
  });
}