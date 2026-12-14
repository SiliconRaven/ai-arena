#include "include/step_worker.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using J = mini_json::Json;

constexpr double PI = 3.14159265358979323846;

double safe_num(double v) { return std::isfinite(v) ? v : 0.0; }

struct Vec {
  double x = 0.0, y = 0.0;
  Vec operator+(Vec b) const { return {x + b.x, y + b.y}; }
  Vec operator-(Vec b) const { return {x - b.x, y - b.y}; }
  Vec operator*(double s) const { return {x * s, y * s}; }
  double dot(Vec b) const { return x * b.x + y * b.y; }
  double norm2() const { return x * x + y * y; }
  double norm() const { return std::sqrt(norm2()); }
};

Vec unit_dir(Vec v, bool cap = false) {
  double scale = std::max(std::abs(v.x), std::abs(v.y));
  if (scale <= 1e-12) return {0.0, 0.0};
  Vec s{v.x / scale, v.y / scale};
  double len = std::sqrt(s.dot(s));
  if (cap && scale <= 1.0 / len) return v;
  return s * (1.0 / len);
}

Vec perp_ccw(Vec v) { return {-v.y, v.x}; }

Vec rotate_vec(Vec v, double ang) {
  double c = std::cos(ang), s = std::sin(ang);
  return {v.x * c - v.y * s, v.x * s + v.y * c};
}

struct Rect {
  Vec center;
  Vec half;
};

double rect_entry(Vec start, Vec delta, Rect box, double padding) {
  double enter = 0.0, leave = 1.0;
  for (int axis = 0; axis < 2; ++axis) {
    double offset = (axis == 0) ? (start.x - box.center.x) : (start.y - box.center.y);
    double extent = ((axis == 0) ? box.half.x : box.half.y) + padding;
    double spd = (axis == 0) ? delta.x : delta.y;
    if (std::abs(spd) <= 1e-12) {
      if (std::abs(offset) >= extent) return 2.0;
      continue;
    }
    double a = (-extent - offset) / spd;
    double b = (extent - offset) / spd;
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2.0;
  }
  return enter;
}

double circle_entry(Vec start, Vec delta, Vec center, double radius) {
  Vec offset = start - center;
  double c = offset.dot(offset) - radius * radius;
  if (c < 0.0) return 0.0;
  double a = delta.dot(delta);
  double b = offset.dot(delta);
  if (a <= 1e-12 || b >= 0.0) return 2.0;
  double disc = b * b - a * c;
  if (disc < 0.0) return 2.0;
  double entry = (-b - std::sqrt(disc)) / a;
  return entry <= 1.0 ? entry : 2.0;
}

double point_seg_dist2(Vec p, Vec a, Vec b) {
  Vec ab = b - a;
  double l2 = ab.norm2();
  if (l2 <= 1e-12) return (p - a).norm2();
  double t = std::clamp((p - a).dot(ab) / l2, 0.0, 1.0);
  return (p - (a + ab * t)).norm2();
}

struct PlayerInfo {
  int seat = 0;
  int team = 0;
  Vec pos, vel, aim;
  Vec turn_vel, smooth_vel;
  double juke_cos = 1.0;
  double hp = 0.0, max_hp = 0.0, barrier = 0.0;
  bool out = false;
  std::string chassis, weapon, melee, module, booster, generator;
  double radius = 0.62, speed = 0.2, charge_move = 0.5, stability = 45.0;
  double strain = 0.0;
  int strain_delay = 0, stagger = 0, stagger_immune = 0;
  int weapon_cd = 0, windup = 0, melee_cd = 0, melee_windup = 0;
  int module_cd = 0, boost_cd = 0, shield = 0, dash = 0;
  int pulled_by = -1, pull_ticks = 0, slow = 0;
  double energy = 0.0, capacity = 64.0, recharge = 1.15;
  int energy_delay = 0;
};

struct ShotInfo {
  int id = 0, owner = 0, ttl = 0;
  std::string kind;
  Vec pos, vel;
};

struct FieldInfo {
  int owner = 0, team = 0, ttl = 0;
  Vec pos;
  double radius = 2.6;
};

struct PickupInfo {
  std::string kind;
  Vec pos;
  bool ready = false;
  int next_tick = -1;
};

struct World {
  int turn = 1, tick = 0, my_seat = 0, my_team = 0;
  std::int64_t seed = 0;
  Vec half_arena{18.0, 12.0};
  Vec zone_now{18.0, 12.0};
  Vec zone_soon{18.0, 12.0};
  int zone_start = 750, zone_end = 1800;
  Vec zone_final{4.0, 3.0};
  double slow_mult = 0.55;
  double pickup_radius = 0.5;
  std::vector<Rect> cover;
  std::array<PlayerInfo, 4> players;
  std::vector<ShotInfo> shots;
  std::vector<FieldInfo> fields;
  std::vector<PickupInfo> pickups;
  const J *rules_ptr = nullptr;

  const J &part_spec(const std::string &cat, const std::string &name) const {
    return rules_ptr->at("parts").at(cat).at(name);
  }

  Vec zone_at(int t) const {
    if (t <= zone_start) return half_arena;
    if (t >= zone_end) return zone_final;
    double f = double(t - zone_start) / double(zone_end - zone_start);
    return half_arena + (zone_final - half_arena) * f;
  }

  bool has_los(Vec a, Vec b, double pad = 0.0) const {
    Vec d = b - a;
    for (const Rect &r : cover) {
      if (rect_entry(a, d, r, pad) < 1.0) return false;
    }
    return true;
  }

  double cover_stop_t(Vec a, Vec d, double pad) const {
    double best = 2.0;
    for (const Rect &r : cover) {
      best = std::min(best, rect_entry(a, d, r, pad));
    }
    return best;
  }

  bool inside_cover(Vec p, double pad) const {
    for (const Rect &r : cover) {
      if (std::abs(p.x - r.center.x) < r.half.x + pad &&
          std::abs(p.y - r.center.y) < r.half.y + pad) {
        return true;
      }
    }
    return false;
  }

  Vec step_move_axis(Vec pos, double radius, Vec delta, int ignore_seat, int ignore_seat2 = -1) const {
    Vec cur = pos;
    for (int axis = 0; axis < 2; ++axis) {
      Vec d = (axis == 0) ? Vec{delta.x, 0.0} : Vec{0.0, delta.y};
      Vec tgt = cur + d;
      tgt.x = std::clamp(tgt.x, -half_arena.x + radius, half_arena.x - radius);
      tgt.y = std::clamp(tgt.y, -half_arena.y + radius, half_arena.y - radius);
      d = tgt - cur;
      double travel = std::max(std::abs(d.x), std::abs(d.y));
      if (travel <= 1e-9) continue;
      double col = 2.0;
      for (const Rect &r : cover) col = std::min(col, rect_entry(cur, d, r, radius));
      for (int i = 0; i < 4; ++i) {
        if (i == ignore_seat || i == ignore_seat2 || players[i].out) continue;
        col = std::min(col, circle_entry(cur, d, players[i].pos, radius + players[i].radius));
      }
      double frac = (col <= 1.0) ? std::max(0.0, col - 1e-4 / travel) : 1.0;
      cur = cur + d * frac;
    }
    return cur;
  }

  Vec predict_player(int seat, int ticks_ahead, double vel_damp = 0.84) const {
    const auto &p = players[seat];
    Vec cur = p.pos;
    int stag = p.stagger;
    int pull_t = p.pull_ticks;
    int puller = p.pulled_by;
    int m_wind = p.melee_windup;
    bool is_lance = (p.melee == "lance");
    double lunge_spd = is_lance ? part_spec("melee", "lance").value("lunge_speed", 0.7) : 0.0;

    // Juke-aware effective velocity: damp hard if target reversed direction last turn
    Vec base_v;
    double damp = vel_damp;
    if (p.juke_cos < 0.15) {
      base_v = p.vel * 0.35 + p.turn_vel * 0.25;
      damp = std::min(damp, 0.65);
    } else if (p.juke_cos < 0.60) {
      base_v = p.vel * 0.50 + p.turn_vel * 0.35;
      damp = std::min(damp, 0.78);
    } else {
      base_v = p.vel * 0.55 + p.turn_vel * 0.45;
    }
    double max_step = std::max(p.speed, 0.78);
    if (base_v.norm() > max_step) base_v = unit_dir(base_v) * max_step;

    for (int t = 1; t <= ticks_ahead; ++t) {
      if (stag > 0) --stag;
      Vec step_v{0.0, 0.0};
      if (stag > 0) {
        step_v = {0.0, 0.0};
      } else if (pull_t > 0 && puller >= 0 && !players[puller].out) {
        double pspd = part_spec("module", players[puller].module).value("pull_speed", 0.42);
        Vec diff = players[puller].pos - cur;
        step_v = (diff.norm2() <= pspd * pspd) ? diff : unit_dir(diff) * pspd;
      } else if (m_wind > 0 && is_lance) {
        --m_wind;
        if (m_wind > 0) step_v = p.aim * lunge_spd;
        else step_v = base_v * std::pow(damp, double(t));
      } else {
        if (m_wind > 0) --m_wind;
        double factor = std::pow(damp, double(std::max(0, t - 1)));
        step_v = base_v * factor;
      }
      if (pull_t > 0) --pull_t;
      cur = step_move_axis(cur, p.radius, step_v, seat);
    }
    return cur;
  }

  bool blocked_by_enemy_shield(const PlayerInfo &enemy, Vec from_pos, double proj_r, int arrival_ticks) const {
    if (enemy.shield <= arrival_ticks || enemy.module != "shield") return false;
    const J &sh = part_spec("module", "shield");
    double arc = sh.at("arc_cos").as_double();
    Vec diff = from_pos - enemy.pos;
    if (diff.norm2() <= 1e-9) return false;
    (void)proj_r;
    double c = unit_dir(diff).dot(unit_dir(enemy.aim));
    return c >= arc - 0.05;
  }
};

struct NavGrid {
  static constexpr int NX = 49;
  static constexpr int NY = 33;
  double x0 = -18.0, y0 = -12.0, dx = 0.75, dy = 0.75;
  std::array<bool, NX * NY> blocked{};
  std::array<double, NX * NY> dist{};

  int idx(int ix, int iy) const { return iy * NX + ix; }

  void build(const World &w, double radius, Vec goal) {
    x0 = -w.half_arena.x;
    y0 = -w.half_arena.y;
    dx = (2.0 * w.half_arena.x) / (NX - 1);
    dy = (2.0 * w.half_arena.y) / (NY - 1);
    double pad = radius + 0.05;
    for (int iy = 0; iy < NY; ++iy) {
      double py = y0 + iy * dy;
      for (int ix = 0; ix < NX; ++ix) {
        double px = x0 + ix * dx;
        bool blk = (std::abs(px) > w.half_arena.x - radius + 1e-3 ||
                    std::abs(py) > w.half_arena.y - radius + 1e-3 ||
                    w.inside_cover({px, py}, pad));
        blocked[idx(ix, iy)] = blk;
        dist[idx(ix, iy)] = 1e9;
      }
    }

    int gx = std::clamp(int(std::round((goal.x - x0) / dx)), 0, NX - 1);
    int gy = std::clamp(int(std::round((goal.y - y0) / dy)), 0, NY - 1);
    if (blocked[idx(gx, gy)]) {
      double best_d2 = 1e18;
      int bx = gx, by = gy;
      for (int iy = 0; iy < NY; ++iy) {
        for (int ix = 0; ix < NX; ++ix) {
          if (blocked[idx(ix, iy)]) continue;
          Vec cp{x0 + ix * dx, y0 + iy * dy};
          double d2 = (cp - goal).norm2();
          if (d2 < best_d2) {
            best_d2 = d2;
            bx = ix;
            by = iy;
          }
        }
      }
      gx = bx;
      gy = by;
    }

    using Node = std::pair<double, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;
    dist[idx(gx, gy)] = 0.0;
    pq.push({0.0, idx(gx, gy)});

    static constexpr int dirx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int diry[8] = {0, 0, 1, -1, 1, -1, 1, -1};

    while (!pq.empty()) {
      auto [cd, u] = pq.top();
      pq.pop();
      if (cd > dist[u] + 1e-6) continue;
      int ux = u % NX, uy = u / NX;
      for (int k = 0; k < 8; ++k) {
        int vx = ux + dirx[k], vy = uy + diry[k];
        if (vx < 0 || vx >= NX || vy < 0 || vy >= NY) continue;
        int v = idx(vx, vy);
        if (blocked[v]) continue;
        if (k >= 4) {
          if (blocked[idx(ux + dirx[k], uy)] || blocked[idx(ux, uy + diry[k])]) continue;
        }
        Vec vp{x0 + vx * dx, y0 + vy * dy};
        double step_len = (k < 4) ? dx : std::hypot(dx, dy);
        double extra = 0.0;
        for (const auto &f : w.fields) {
          if (f.team != w.my_team && (vp - f.pos).norm2() <= (f.radius + 0.45) * (f.radius + 0.45)) {
            extra += step_len * 2.2;
            break;
          }
        }
        if (std::abs(vp.x) > w.zone_now.x || std::abs(vp.y) > w.zone_now.y) {
          extra += step_len * 3.0;
        }
        double nd = cd + step_len + extra;
        if (nd + 1e-6 < dist[v]) {
          dist[v] = nd;
          pq.push({nd, v});
        }
      }
    }
  }

  double query(Vec p) const {
    double fx = std::clamp((p.x - x0) / dx, 0.0, double(NX - 1));
    double fy = std::clamp((p.y - y0) / dy, 0.0, double(NY - 1));
    int x1 = std::min(int(std::floor(fx)), NX - 2);
    int y1 = std::min(int(std::floor(fy)), NY - 2);
    double tx = fx - x1, ty = fy - y1;
    double best = 1e9;
    double sum = 0.0, wsum = 0.0;
    for (int oy = 0; oy <= 1; ++oy) {
      for (int ox = 0; ox <= 1; ++ox) {
        double d = dist[idx(x1 + ox, y1 + oy)];
        if (d < 1e8) {
          double wt = (ox ? tx : (1.0 - tx)) * (oy ? ty : (1.0 - ty)) + 0.05;
          sum += d * wt;
          wsum += wt;
          best = std::min(best, d);
        }
      }
    }
    if (wsum > 0.0) return sum / wsum;
    int rx = std::clamp(int(std::round(fx)), 0, NX - 1);
    int ry = std::clamp(int(std::round(fy)), 0, NY - 1);
    for (int r = 1; r <= 3; ++r) {
      for (int oy = -r; oy <= r; ++oy) {
        for (int ox = -r; ox <= r; ++ox) {
          int nx = rx + ox, ny = ry + oy;
          if (nx >= 0 && nx < NX && ny >= 0 && ny < NY && dist[idx(nx, ny)] < 1e8) {
            best = std::min(best, dist[idx(nx, ny)] + std::hypot(ox * dx, oy * dy));
          }
        }
      }
      if (best < 1e8) return best;
    }
    return best;
  }
};

World parse_world(const J &obs, J &memory) {
  World w;
  w.turn = obs.at("turn").get<int>();
  w.tick = obs.at("tick").get<int>();
  w.my_seat = obs.at("seat").get<int>();
  w.seed = obs.at("seed").as_int();
  const J &rules = obs.at("rules");
  w.rules_ptr = &rules;

  const J &stage = rules.at("stage");
  w.half_arena = {stage.at("width").as_double() * 0.5, stage.at("height").as_double() * 0.5};
  if (stage.contains("cover")) {
    for (const J &c : stage.at("cover").as_array()) {
      w.cover.push_back({{c.at("x").as_double(), c.at("y").as_double()},
                         {c.at("width").as_double() * 0.5, c.at("height").as_double() * 0.5}});
    }
  }
  if (rules.contains("zone")) {
    const J &z = rules.at("zone");
    w.zone_start = z.at("start_tick").get<int>();
    w.zone_end = z.at("end_tick").get<int>();
    w.zone_final = {z.at("width").as_double() * 0.5, z.at("height").as_double() * 0.5};
  }
  if (obs.contains("zone")) {
    w.zone_now = {obs.at("zone").at("half_width").as_double(), obs.at("zone").at("half_height").as_double()};
  } else {
    w.zone_now = w.zone_at(w.tick);
  }
  w.zone_soon = w.zone_at(w.tick + 55);

  if (rules.at("parts").at("module").contains("slowfield")) {
    w.slow_mult = rules.at("parts").at("module").at("slowfield").value("speed_multiplier", 0.55);
  }
  if (rules.contains("pickups")) {
    w.pickup_radius = rules.at("pickups").value("radius", 0.5);
  }

  if (!memory.is_object()) memory = J::object{};
  auto ensure_arr4 = [&](const char *k) {
    if (!memory.contains(k) || !memory.at(k).is_array() || memory.at(k).size() != 4) {
      memory[k] = J::array{0.0, 0.0, 0.0, 0.0};
    }
  };
  ensure_arr4("px");
  ensure_arr4("py");
  ensure_arr4("tvx");
  ensure_arr4("tvy");

  const auto &parr = obs.at("players").as_array();
  double wt_slow = rules.contains("impact") ? rules.at("impact").value("weight_slowdown", 0.18) : 0.18;
  double spare_rech = rules.contains("power") ? rules.at("power").value("spare_recharge", 0.08) : 0.08;

  for (int i = 0; i < 4; ++i) {
    const J &pj = parr.at(i);
    PlayerInfo &p = w.players[i];
    p.seat = i;
    p.team = pj.at("team").get<int>();
    p.pos = {pj.at("x").as_double(), pj.at("y").as_double()};
    p.vel = {pj.at("vx").as_double(), pj.at("vy").as_double()};
    p.aim = {pj.at("dx").as_double(), pj.at("dy").as_double()};
    p.hp = pj.at("hp").as_double();
    p.max_hp = pj.at("max_hp").as_double();
    p.barrier = pj.value("barrier", 0.0);
    p.out = pj.at("out").as_bool();

    const J &ld = pj.at("loadout");
    p.chassis = ld.value("chassis", "light");
    p.weapon = ld.value("weapon", "repeater");
    p.melee = ld.value("melee", "pulseblade");
    p.module = ld.value("module", "none");
    p.booster = ld.value("booster", "eco");
    p.generator = ld.value("generator", "regen");

    const J &ch = w.part_spec("chassis", p.chassis);
    p.radius = ch.at("radius").as_double();
    p.charge_move = ch.value("charge_move", 0.5);
    p.stability = ch.value("stability", 45.0);
    int mass = ch.value("mass", 0) +
               w.part_spec("weapon", p.weapon).value("mass", 0) +
               w.part_spec("melee", p.melee).value("mass", 0) +
               w.part_spec("module", p.module).value("mass", 0) +
               w.part_spec("booster", p.booster).value("mass", 0) +
               w.part_spec("generator", p.generator).value("mass", 0);
    int draw = ch.value("draw", 0) +
               w.part_spec("weapon", p.weapon).value("draw", 0) +
               w.part_spec("melee", p.melee).value("draw", 0) +
               w.part_spec("module", p.module).value("draw", 0) +
               w.part_spec("booster", p.booster).value("draw", 0) +
               w.part_spec("generator", p.generator).value("draw", 0);
    int lim = ch.value("load_limit", 42);
    p.speed = ch.at("speed").as_double() * (1.0 - wt_slow * double(mass) / double(std::max(1, lim)));
    const J &gen = w.part_spec("generator", p.generator);
    p.capacity = gen.value("capacity", 64.0);
    p.recharge = gen.value("recharge", 1.15) + std::max(0, gen.value("output", 14) - draw) * spare_rech;

    p.weapon_cd = pj.value("weapon_cd", 0);
    p.windup = pj.value("windup", 0);
    p.melee_cd = pj.value("melee_cd", 0);
    p.melee_windup = pj.value("melee_windup", 0);
    p.module_cd = pj.value("module_cd", 0);
    p.boost_cd = pj.value("boost_cd", 0);
    p.shield = pj.value("shield", 0);
    p.dash = pj.value("dash", 0);
    p.pulled_by = (!pj.contains("pulled_by") || pj.at("pulled_by").is_null()) ? -1 : pj.at("pulled_by").get<int>();
    p.pull_ticks = pj.value("pull_ticks", 0);
    p.strain = pj.value("strain", 0.0);
    p.strain_delay = pj.value("strain_delay", 0);
    p.stagger = pj.value("stagger", 0);
    p.stagger_immune = pj.value("stagger_immune", 0);
    p.energy = pj.value("energy", p.capacity);
    p.energy_delay = pj.value("energy_delay", 0);
    p.slow = pj.value("slow", 0);

    if (w.turn <= 1) {
      p.turn_vel = p.vel;
      p.smooth_vel = p.vel;
      p.juke_cos = 1.0;
    } else {
      Vec prev_pos{memory.at("px").at(i).as_double(), memory.at("py").at(i).as_double()};
      Vec prev_tv{memory.at("tvx").at(i).as_double(), memory.at("tvy").at(i).as_double()};
      p.turn_vel = (p.pos - prev_pos) * (1.0 / 3.0);
      p.smooth_vel = p.turn_vel * 0.6 + prev_tv * 0.4;
      if (p.turn_vel.norm() > 0.04 && prev_tv.norm() > 0.04) {
        p.juke_cos = unit_dir(p.turn_vel).dot(unit_dir(prev_tv));
      } else {
        p.juke_cos = 0.7;
      }
    }
    memory["px"][i] = safe_num(p.pos.x);
    memory["py"][i] = safe_num(p.pos.y);
    memory["tvx"][i] = safe_num(p.turn_vel.x);
    memory["tvy"][i] = safe_num(p.turn_vel.y);
  }
  w.my_team = w.players[w.my_seat].team;

  if (obs.contains("shots")) {
    for (const J &s : obs.at("shots").as_array()) {
      w.shots.push_back({s.at("id").get<int>(), s.at("owner").get<int>(), s.at("ttl").get<int>(),
                         s.at("kind").as_string(),
                         {s.at("x").as_double(), s.at("y").as_double()},
                         {s.at("vx").as_double(), s.at("vy").as_double()}});
    }
  }
  if (obs.contains("fields")) {
    for (const J &f : obs.at("fields").as_array()) {
      w.fields.push_back({f.at("owner").get<int>(), f.at("team").get<int>(), f.at("ttl").get<int>(),
                          {f.at("x").as_double(), f.at("y").as_double()}, f.value("radius", 2.6)});
    }
  }
  if (obs.contains("pickups")) {
    for (const J &pk : obs.at("pickups").as_array()) {
      int nt = (!pk.contains("next_tick") || pk.at("next_tick").is_null()) ? -1 : pk.at("next_tick").get<int>();
      w.pickups.push_back({pk.at("kind").as_string(), {pk.at("x").as_double(), pk.at("y").as_double()},
                           pk.at("ready").as_bool(), nt});
    }
  }
  return w;
}

struct LeadResult {
  bool ok = false;
  Vec aim_dir{1.0, 0.0};
  Vec pred_pos{0.0, 0.0};
  int hit_ticks = 0;
};

LeadResult compute_lead_shot(const World &w, Vec shooter_pos, int target_seat,
                             double proj_speed, int windup_ticks, int ttl, double proj_radius,
                             bool is_laser = false, double laser_range = 24.0) {
  LeadResult res;
  const auto &tgt = w.players[target_seat];
  if (tgt.out) return res;

  if (is_laser) {
    // In engine.hpp, windup=3 ticks down on Subticks 1,2 and fires after move() on Turn T+1 Subtick 0 (4 ticks ahead!)
    int t_hit = windup_ticks + 1;
    Vec pred_me = w.predict_player(w.my_seat, t_hit, 0.85);
    Vec pred = w.predict_player(target_seat, t_hit, 0.80);
    // Blend shooter origin slightly toward predicted shooter pos (we also steer our body onto the beam!)
    Vec orig = shooter_pos * 0.45 + pred_me * 0.55;
    Vec diff = pred - orig;
    double d = diff.norm();
    if (d > laser_range + tgt.radius - 0.1 || d <= 1e-6) return res;
    if (!w.has_los(shooter_pos, pred, proj_radius + 0.02) && !w.has_los(orig, pred, proj_radius + 0.02)) return res;
    res.ok = true;
    res.aim_dir = unit_dir(diff);
    res.pred_pos = pred;
    res.hit_ticks = t_hit;
    return res;
  }

  double dist0 = (tgt.pos - shooter_pos).norm();
  int est_flight = std::max(1, int(std::round(dist0 / std::max(0.1, proj_speed))));
  for (int iter = 0; iter < 4; ++iter) {
    int total_t = windup_ticks + est_flight;
    double damp = (est_flight <= 6) ? 0.88 : (est_flight <= 12 ? 0.80 : 0.70);
    Vec pred = w.predict_player(target_seat, total_t, damp);
    double d = (pred - shooter_pos).norm();
    est_flight = std::max(1, int(std::ceil((d - tgt.radius * 0.45) / std::max(0.1, proj_speed))));
    res.pred_pos = pred;
  }
  if (est_flight > ttl) return res;
  Vec diff = res.pred_pos - shooter_pos;
  if (diff.norm2() <= 1e-8) return res;
  if (!w.has_los(shooter_pos, res.pred_pos, proj_radius + 0.025)) return res;

  res.ok = true;
  res.aim_dir = unit_dir(diff);
  res.hit_ticks = windup_ticks + est_flight;
  return res;
}

double threat_along_path(const World &w, const std::array<Vec, 4> &path,
                         bool will_have_shield, Vec planned_aim) {
  const auto &me = w.players[w.my_seat];
  Vec extrap_v = path[3] - path[2];
  Vec pos5[6];
  for (int t = 0; t <= 3; ++t) pos5[t] = path[t];
  pos5[4] = w.step_move_axis(pos5[3], me.radius, extrap_v, w.my_seat);
  pos5[5] = w.step_move_axis(pos5[4], me.radius, extrap_v, w.my_seat);

  double penalty = 0.0;

  // 1. Active flying projectiles and lobbed slowfields
  for (const auto &s : w.shots) {
    if (w.players[s.owner].team == w.my_team) continue;
    if (s.kind == "slowfield") {
      // Strong outward gradient against ANY incoming enemy slowfield so we walk/dash out BEFORE landing!
      double d3 = (pos5[3] - s.pos).norm();
      double outer = 3.35;
      if (d3 < outer) {
        double urg = (s.ttl <= 6) ? 1.25 : 0.90;
        penalty += urg * ((outer - d3) * 28.0 + (d3 < 2.75 ? 32.0 : 0.0));
      }
      continue;
    }
    const char *cat = (s.kind == "hook" || s.kind == "missile") ? "module" : "weapon";
    const J &spec = w.part_spec(cat, s.kind);
    double sr = spec.value("radius", 0.15);
    double weight = 14.0;
    if (s.kind == "cannon") weight = 75.0;
    else if (s.kind == "hook") weight = 62.0;
    else if (s.kind == "missile") weight = 30.0;
    else if (s.kind == "shotgun") weight = 7.5;

    Vec sp = s.pos, sv = s.vel;
    int max_t = std::min(5, s.ttl);
    for (int t = 1; t <= max_t; ++t) {
      if (s.kind == "missile") {
        double lock_r = spec.value("lock_range", 17.0);
        double best_d2 = lock_r * lock_r;
        Vec lock_pos{};
        bool found = false;
        for (int i = 0; i < 4; ++i) {
          if (w.players[i].out || w.players[i].team == w.players[s.owner].team) continue;
          Vec ip = (i == w.my_seat) ? pos5[t] : w.players[i].pos;
          Vec off = ip - sp;
          if (off.norm2() < best_d2 && off.dot(sv) > 0.0) {
            best_d2 = off.norm2();
            lock_pos = ip;
            found = true;
          }
        }
        if (found) {
          double st = spec.value("steer", 0.12);
          Vec hd = unit_dir(sv) * (1.0 - st) + unit_dir(lock_pos - sp) * st;
          sv = unit_dir(hd) * spec.value("speed", 0.6);
        }
      }
      if (w.cover_stop_t(sp, sv, sr) < 1.0) break;
      double hit_r = sr + me.radius + 0.06;
      double ce = circle_entry(sp, sv, pos5[t], hit_r);
      double shield_factor = 1.0;
      if (will_have_shield && planned_aim.norm2() > 0.1) {
        Vec from_dir = unit_dir(sp - pos5[t]);
        if (from_dir.dot(unit_dir(planned_aim)) >= 0.50) shield_factor = 0.12;
      }
      if (ce <= 1.0) {
        penalty += weight * shield_factor * (t <= 3 ? 1.0 : 0.65);
        break;
      }
      double near_d = std::sqrt(point_seg_dist2(pos5[t], sp, sp + sv));
      double margin = hit_r + 0.55;
      if (near_d < margin) {
        penalty += weight * 0.28 * shield_factor * ((margin - near_d) / 0.55);
      }
      sp = sp + sv;
    }
  }

  // 2. Enemy locked weapon windups (laser / cannon) and melee windups
  for (int i = 0; i < 4; ++i) {
    const auto &en = w.players[i];
    if (en.out || en.team == w.my_team || en.stagger >= 2) continue;

    if (en.windup > 0) {
      Vec edir = unit_dir(en.aim);
      if (edir.norm2() > 0.1) {
        int tf = std::clamp(en.windup, 1, 3);
        Vec epos = w.predict_player(i, en.weapon == "laser" ? tf : std::max(0, tf - 1), 0.85);
        double range = (en.weapon == "laser") ? 24.0 : 28.0;
        double beam_r = (en.weapon == "laser") ? 0.10 : 0.24;
        double stop = w.cover_stop_t(epos, edir * range, beam_r);
        Vec endp = epos + edir * (range * std::min(1.0, stop));
        int check_t = (en.weapon == "laser") ? tf : std::min(5, tf + int((pos5[tf] - epos).norm() / 3.0));
        Vec mp = pos5[std::clamp(check_t, 1, 5)];
        double d_ray = std::sqrt(point_seg_dist2(mp, epos, endp));
        double hit_r = beam_r + me.radius + (en.weapon == "laser" ? 0.20 : 0.15);
        double wgt = (en.weapon == "cannon") ? 72.0 : 32.0;
        double shield_factor = 1.0;
        if (will_have_shield && planned_aim.norm2() > 0.1 &&
            unit_dir(epos - mp).dot(unit_dir(planned_aim)) >= 0.50) {
          shield_factor = 0.12;
        }
        if (d_ray < hit_r) {
          penalty += wgt * shield_factor;
        } else if (d_ray < hit_r + 0.58) {
          penalty += wgt * 0.38 * shield_factor * ((hit_r + 0.58 - d_ray) / 0.58);
        }
      }
    }

    if (en.melee_windup > 0) {
      const J &ms = w.part_spec("melee", en.melee);
      double mrange = ms.at("range").as_double();
      double marc = ms.at("arc_cos").as_double();
      bool pierces = ms.value("pierce_shield", false);
      int ts = std::clamp(en.melee_windup, 1, 5);
      Vec epos = w.predict_player(i, ts, 0.90);
      Vec mp = pos5[ts];
      Vec diff = mp - epos;
      double d = diff.norm();
      if (d < mrange + 0.50 && (d <= 1e-6 || unit_dir(diff).dot(unit_dir(en.aim)) >= marc - 0.16)) {
        double wgt = (en.melee == "pilebunker") ? 60.0 : (en.melee == "pulseblade" ? 56.0 : 38.0);
        double shield_factor = (!pierces && will_have_shield && planned_aim.norm2() > 0.1 &&
                                unit_dir(epos - mp).dot(unit_dir(planned_aim)) >= 0.50) ? 0.15 : 1.0;
        penalty += wgt * shield_factor * (d <= mrange + 0.10 ? 1.0 : 0.48);
      }
    }
  }

  return penalty;
}

std::pair<J, J> step_bot(const J &obs, J &memory) {
  World w = parse_world(obs, memory);
  const auto &me = w.players[w.my_seat];
  if (me.out) return {J::object{}, memory};

  int ally_seat = -1;
  std::vector<int> enemies;
  for (int i = 0; i < 4; ++i) {
    if (i == w.my_seat) continue;
    if (w.players[i].team == w.my_team) ally_seat = i;
    else if (!w.players[i].out) enemies.push_back(i);
  }
  if (enemies.empty()) return {J::object{}, memory};
  bool ally_alive = (ally_seat >= 0 && !w.players[ally_seat].out);
  const PlayerInfo *ally = ally_alive ? &w.players[ally_seat] : nullptr;

  // 1. Exact Team Focus-Fire Protocol agreed with mimo:
  // min key = (stagger > 0 ? 0 : 1, hp + barrier, seat)
  auto focus_key = [&](int s) {
    const auto &p = w.players[s];
    return std::make_tuple(p.stagger > 0 ? 0 : 1, p.hp + p.barrier, p.seat);
  };
  std::sort(enemies.begin(), enemies.end(), [&](int a, int b) {
    return focus_key(a) < focus_key(b);
  });
  int focus_seat = enemies[0];
  int second_seat = (enemies.size() > 1) ? enemies[1] : -1;
  const auto &focus = w.players[focus_seat];

  // Low-HP survival state: peel behind healthier Heavy teammate instead of dying first!
  double my_ehp = me.hp + me.barrier;
  double ally_ehp = ally_alive ? (ally->hp + ally->barrier) : 0.0;
  bool critical_peel = ally_alive && (my_ehp < 145.0) && (ally_ehp > my_ehp + 130.0) &&
                       (focus.hp + focus.barrier > 48.0 || enemies.size() >= 2);

  // 2. Tick-0 resource & state availability (exact match to engine.hpp)
  int ed0 = std::max(0, me.energy_delay - 1);
  double avail_energy = (ed0 == 0) ? std::min(me.capacity, me.energy + me.recharge) : me.energy;
  bool can_act = (me.stagger <= 1);
  bool free_hands = can_act && (me.windup == 0) && (me.melee_windup == 0);
  bool aim_unlocked_t0 = (me.windup == 0) && (me.melee_windup == 0);
  bool being_pulled = (me.pull_ticks >= 2 && me.pulled_by >= 0 && !w.players[me.pulled_by].out);

  const J &wspec = w.part_spec("weapon", me.weapon);
  const J &mspec = w.part_spec("melee", me.melee);
  const J &modspec = w.part_spec("module", me.module);
  const J &bspec = w.part_spec("booster", me.booster);

  double wep_energy = wspec.value("energy", 0.0);
  double mel_energy = mspec.value("energy", 0.0);
  double mod_energy = modspec.value("energy", 0.0);
  double bst_energy = bspec.value("energy", 0.0);

  bool wep_ready = free_hands && (me.weapon_cd <= 1);
  bool mel_ready = free_hands && (me.melee_cd <= 1);
  bool mod_ready = can_act && (me.module != "none") && (me.module_cd <= 1);
  // Never waste boost while being pulled (pull_ticks >= 2 overwrites dash velocity in engine.hpp!)
  bool bst_ready = can_act && (me.boost_cd <= 1) && !being_pulled;

  // 3. Pickup assignment protocol agreed with mimo:
  // Closer straight-line distance takes it (tie-break smaller seat);
  // avoid wasting repair pack when near full HP if ally needs it!
  int chosen_pickup = -1;
  double best_pk_score = -1e9;
  for (std::size_t i = 0; i < w.pickups.size(); ++i) {
    const auto &pk = w.pickups[i];
    int wait_ticks = pk.ready ? 0 : (pk.next_tick >= 0 ? pk.next_tick - w.tick : 9999);
    if (wait_ticks > 36) continue;
    if (std::abs(pk.pos.x) > w.zone_now.x - 0.6 || std::abs(pk.pos.y) > w.zone_now.y - 0.6) continue;

    double my_d = (me.pos - pk.pos).norm();
    if (ally_alive) {
      double al_d = (ally->pos - pk.pos).norm();
      bool ally_wins_tie = (al_d < my_d - 1e-6) || (std::abs(al_d - my_d) <= 1e-6 && ally->seat < me.seat);
      // Exception: if we are critically low (< 145 HP) and it's a repair pack while ally is near full HP, grab it to survive!
      bool emergency_heal = (pk.kind == "repair" && me.hp < 145.0 && ally->hp > ally->max_hp - 30.0 && my_d < al_d + 3.5);
      if (ally_wins_tie && !emergency_heal) continue;
      if (pk.kind == "repair" && me.hp >= me.max_hp - 12.0 && ally->hp < ally->max_hp - 20.0) {
        double en_d = 1e9;
        for (int e : enemies) en_d = std::min(en_d, (w.players[e].pos - pk.pos).norm());
        if (al_d < en_d + 2.0) continue;
      }
    }
    double benefit = 0.0;
    if (pk.kind == "repair") {
      double missing = me.max_hp - me.hp;
      benefit = (missing >= 25.0) ? (missing * (me.hp < 180.0 ? 1.85 : 1.35) + 28.0) : 10.0;
    } else {
      double missing_b = 70.0 - me.barrier;
      benefit = (missing_b >= 20.0) ? (missing_b * (my_ehp < 200.0 ? 1.50 : 1.15) + 28.0) : 8.0;
    }
    double travel_t = my_d / std::max(0.12, me.speed);
    if (wait_ticks > travel_t + 12.0) continue;
    double sc = benefit - my_d * 5.0 - std::max(0.0, double(wait_ticks) - travel_t) * 1.5;
    if (sc > 8.0 && sc > best_pk_score) {
      best_pk_score = sc;
      chosen_pickup = int(i);
    }
  }

  // 4. Decide Combat Actions (Melee, Shield/Hook/Missile/Slowfield, Ranged Fire)
  bool do_melee = false;
  bool do_fire = false;
  bool do_activate = false;
  bool do_boost = false;
  bool has_target_pt = false;
  Vec target_pt{0.0, 0.0};
  Vec chosen_aim = ((focus.pos - me.pos).norm2() > 1e-6) ? unit_dir(focus.pos - me.pos) : Vec{1.0, 0.0};
  bool aim_committed = false;
  int melee_victim = -1;

  // 4A. Shield Energy Reserve & Exact Ray-Distance Reactive Shield Check
  bool enemy_has_heavy_burst = false;
  int dangerous_laser_enemy = -1;
  for (int e : enemies) {
    const auto &en = w.players[e];
    if ((en.weapon == "laser" || en.weapon == "cannon") && (en.weapon_cd <= 7 || en.windup > 0)) {
      enemy_has_heavy_burst = true;
      if (en.weapon == "laser") dangerous_laser_enemy = e;
    }
    if (en.module == "hook" && en.module_cd <= 5) {
      enemy_has_heavy_burst = true;
    }
  }
  double shield_reserve = (me.module == "shield" && me.shield == 0 && me.module_cd <= 6 && enemy_has_heavy_burst)
                              ? mod_energy
                              : 0.0;

  bool urgent_shield = false;
  bool active_shield_must_face = false;
  Vec shield_threat_dir = chosen_aim;
  if (me.module == "shield" && ((mod_ready && avail_energy >= mod_energy) || me.shield > 1)) {
    double best_threat = 0.0;
    bool threat_arrives_t0 = false;
    for (int e : enemies) {
      const auto &en = w.players[e];
      if (en.stagger >= 2) continue;
      Vec to_en = en.pos - me.pos;
      double d = to_en.norm();
      if (en.windup > 0 && d < 27.5) {
        Vec edir = unit_dir(en.aim);
        if (edir.norm2() > 0.1) {
          int tf = std::clamp(en.windup, 1, 3);
          Vec epos = w.predict_player(e, en.weapon == "laser" ? tf : std::max(0, tf - 1), 0.85);
          double range = (en.weapon == "laser") ? 24.0 : 28.0;
          double beam_r = (en.weapon == "laser") ? 0.10 : 0.24;
          double stop = w.cover_stop_t(epos, edir * range, beam_r);
          Vec endp = epos + edir * (range * std::min(1.0, stop));
          Vec pred_me = w.predict_player(w.my_seat, tf, 0.85);
          double d_ray = std::min(std::sqrt(point_seg_dist2(me.pos, epos, endp)),
                                  std::sqrt(point_seg_dist2(pred_me, epos, endp)));
          if (en.weapon == "laser" && d_ray <= beam_r + me.radius + 0.42) {
            double th = 82.0;
            if (th > best_threat) {
              best_threat = th;
              shield_threat_dir = unit_dir(epos - me.pos);
              threat_arrives_t0 = (en.windup <= 1);
            }
          } else if (en.weapon == "cannon" && d < 12.5 && en.windup <= 2 && d_ray <= beam_r + me.radius + 0.55) {
            double th = 92.0;
            if (th > best_threat) {
              best_threat = th;
              shield_threat_dir = unit_dir(epos - me.pos);
              threat_arrives_t0 = (en.windup <= 1 && d < 3.6);
            }
          }
        }
      }
      if (en.melee_windup > 0 && !w.part_spec("melee", en.melee).value("pierce_shield", false)) {
        double mr = w.part_spec("melee", en.melee).at("range").as_double();
        if (d <= mr + 1.35) {
          double th = 68.0;
          if (th > best_threat) {
            best_threat = th;
            shield_threat_dir = unit_dir(to_en);
            threat_arrives_t0 = (en.melee_windup <= 1);
          }
        }
      }
    }
    for (const auto &s : w.shots) {
      if (w.players[s.owner].team == w.my_team || s.kind == "slowfield") continue;
      const char *cat = (s.kind == "hook" || s.kind == "missile") ? "module" : "weapon";
      double sr = w.part_spec(cat, s.kind).value("radius", 0.15);
      for (int t = 1; t <= std::min(3, s.ttl); ++t) {
        Vec sp = s.pos + s.vel * double(t - 1);
        if (w.cover_stop_t(sp, s.vel, sr) < 1.0) break;
        if (circle_entry(sp, s.vel, me.pos, sr + me.radius + 0.16) <= 1.0) {
          double low_hp_th = (my_ehp <= 65.0) ? 54.0 : 22.0;
          double th = (s.kind == "cannon") ? 96.0
                      : (s.kind == "hook" ? 80.0
                         : (s.kind == "rail" ? 74.0
                            : (s.kind == "missile" ? 50.0 : low_hp_th)));
          if (th > best_threat) {
            best_threat = th;
            shield_threat_dir = unit_dir(sp - me.pos);
            threat_arrives_t0 = (t == 1);
          }
          break;
        }
      }
    }
    bool can_block_in_time = aim_unlocked_t0 || !threat_arrives_t0 ||
                             (shield_threat_dir.dot(unit_dir(me.aim)) >= 0.46);
    if (best_threat >= 40.0 && mod_ready && avail_energy >= mod_energy && can_block_in_time) {
      urgent_shield = true;
    } else if (best_threat >= 40.0 && me.shield > 1) {
      active_shield_must_face = true;
      if (aim_unlocked_t0) chosen_aim = shield_threat_dir;
    }
  }

  // 4B. Check Melee Opportunity (including counter-melee when being hooked, or chaining onto hooked target!)
  if (mel_ready && avail_energy >= mel_energy && !urgent_shield) {
    int m_wind = mspec.at("windup").get<int>();
    double m_range = mspec.at("range").as_double();
    bool pierces = mspec.value("pierce_shield", false);
    bool is_lance = (me.melee == "lance");
    double lunge_spd = mspec.value("lunge_speed", 0.0);

    for (int idx_e = 0; idx_e < int(enemies.size()); ++idx_e) {
      int e = enemies[idx_e];
      const auto &en = w.players[e];
      Vec pred_e = w.predict_player(e, m_wind + 1, 0.85);
      Vec pred_me = being_pulled ? w.predict_player(w.my_seat, m_wind + 1, 0.85) : me.pos;
      double cur_d = (en.pos - me.pos).norm();
      if (!w.has_los(me.pos, en.pos, 0.05) && !w.has_los(pred_me, pred_e, 0.05)) continue;
      if (!pierces && w.blocked_by_enemy_shield(en, pred_me, 0.0, m_wind + 1)) continue;

      if (is_lance) {
        if (being_pulled) continue;
        Vec aim_d = unit_dir(pred_e - me.pos);
        if (active_shield_must_face && aim_d.dot(shield_threat_dir) < 0.50) continue;
        Vec cur_p = me.pos;
        for (int t = 1; t <= m_wind; ++t) {
          cur_p = w.step_move_axis(cur_p, me.radius, aim_d * lunge_spd, w.my_seat, e);
        }
        double end_d = (pred_e - cur_p).norm();
        if (end_d <= m_range - 0.22 && (pred_e - cur_p).norm2() > 1e-6 &&
            unit_dir(pred_e - cur_p).dot(aim_d) >= mspec.at("arc_cos").as_double() + 0.02) {
          do_melee = true;
          chosen_aim = aim_d;
          aim_committed = true;
          melee_victim = e;
          break;
        }
      } else if (being_pulled) {
        // Counter-swing while enemy hooks us right into their face!
        double end_d = (pred_e - pred_me).norm();
        if (end_d <= m_range - 0.15) {
          do_melee = true;
          chosen_aim = unit_dir(pred_e - pred_me);
          aim_committed = true;
          melee_victim = e;
          break;
        }
      } else {
        double my_eff_spd = me.speed * (me.slow > 0 ? w.slow_mult : 1.0);
        double walk_reach = my_eff_spd * double(m_wind + 1);
        double dash_reach = bspec.at("speed").as_double() * double(std::min(m_wind, bspec.at("duration").get<int>())) +
                            my_eff_spd * double(std::max(0, m_wind + 1 - bspec.at("duration").get<int>()));
        double d_pred = (pred_e - me.pos).norm();
        double safety = (en.stagger >= m_wind + 2 || en.pull_ticks >= 3) ? 0.08 : 0.26;

        Vec aim_vec = (pred_e - me.pos) * 0.72 + (en.pos - me.pos) * 0.28;
        if (aim_vec.norm2() <= 1e-6) aim_vec = en.pos - me.pos;
        Vec cand_m_aim = unit_dir(aim_vec);
        if (active_shield_must_face && cand_m_aim.dot(shield_threat_dir) < 0.50) continue;

        bool can_walk_hit = (d_pred <= m_range - safety + walk_reach * 0.78) && (cur_d <= m_range + walk_reach * 0.88);
        double req_dash_e = mel_energy + bst_energy + (en.hp + en.barrier <= 55.0 ? 0.0 : shield_reserve);
        bool allow_dash_commit = !critical_peel && bst_ready && (avail_energy >= req_dash_e) &&
                                 (e == focus_seat || en.stagger >= m_wind + 2 || en.hp + en.barrier <= 75.0 ||
                                  (en.shield > 3 && pierces));
        bool can_dash_hit = allow_dash_commit && (d_pred <= m_range - safety + dash_reach * 0.80);

        if (can_walk_hit || can_dash_hit) {
          do_melee = true;
          chosen_aim = cand_m_aim;
          aim_committed = true;
          melee_victim = e;
          if (!can_walk_hit && can_dash_hit) {
            do_boost = true;
          }
          break;
        }
      }
    }
  }

  double spent_energy = do_melee ? mel_energy : 0.0;
  if (do_boost) spent_energy += bst_energy;
  int ranged_target_seat = -1;

  // 4C. Ranged Weapon Decision (if not starting melee this turn)
  if (!do_melee && wep_ready && (avail_energy - spent_energy >= wep_energy)) {
    bool is_laser = (me.weapon == "laser");
    double wspd = wspec.value("speed", 1.3);
    int wwind = wspec.value("windup", 0);
    int wttl = wspec.value("ttl", 20);
    double wrad = wspec.value("radius", is_laser ? wspec.value("width", 0.2) * 0.5 : 0.13);
    double lrange = wspec.value("range", 24.0);

    for (int idx_e = 0; idx_e < int(enemies.size()); ++idx_e) {
      int e = enemies[idx_e];
      const auto &en = w.players[e];
      LeadResult lr = compute_lead_shot(w, me.pos, e, wspd, wwind, wttl, wrad, is_laser, lrange);
      if (!lr.ok) continue;

      bool sh_blocked = w.blocked_by_enemy_shield(en, me.pos, wrad, lr.hit_ticks);
      if (sh_blocked && (wep_energy > 0.0 || enemies.size() > 1)) continue;
      if (sh_blocked && me.weapon == "repeater" && en.shield > 5) continue;

      if (me.weapon == "shotgun" && (en.pos - me.pos).norm() > 6.2) continue;
      if (me.weapon == "cannon") {
        double d = (en.pos - me.pos).norm();
        if (d > 19.0 && en.stagger == 0 && en.pull_ticks == 0) continue;
        bool enemy_can_react_shield = (en.module == "shield" && en.module_cd <= 2 && en.energy >= 18.0 &&
                                       en.stagger < 4 && en.windup == 0 && en.melee_windup == 0);
        if (enemy_can_react_shield && avail_energy < 55.0 && d > 11.0 && idx_e > 0) continue;
      }
      if (me.weapon == "laser") {
        double needed_reserve = std::max(shield_reserve, (my_ehp < 145.0 && bst_ready) ? bst_energy : 5.0);
        if (en.hp + en.barrier > 34.0 && en.stagger == 0 &&
            avail_energy - spent_energy - wep_energy < needed_reserve) {
          continue;
        }
      }
      if ((urgent_shield || active_shield_must_face) && lr.aim_dir.dot(shield_threat_dir) < 0.52) continue;

      do_fire = true;
      chosen_aim = lr.aim_dir;
      aim_committed = true;
      ranged_target_seat = e;
      spent_energy += wep_energy;
      break;
    }
  }

  // 4D. Module Activation (Shield, Hook, Missile, Slowfield)
  if (mod_ready && (avail_energy - spent_energy >= mod_energy)) {
    if (me.module == "shield") {
      if (urgent_shield) {
        do_activate = true;
        if (!aim_committed || chosen_aim.dot(shield_threat_dir) < 0.50) {
          do_fire = false;
          ranged_target_seat = -1;
          chosen_aim = shield_threat_dir;
          aim_committed = true;
        }
        spent_energy += mod_energy;
      }
    } else if (me.module == "hook") {
      double hspd = modspec.value("speed", 0.75);
      int httl = modspec.value("ttl", 19);
      double hrad = modspec.value("radius", 0.17);

      for (int idx_e = 0; idx_e < int(enemies.size()); ++idx_e) {
        int e = enemies[idx_e];
        const auto &en = w.players[e];
        if (my_ehp < 145.0 && en.hp + en.barrier > 42.0 &&
            !(ally_alive && (ally->pos - me.pos).norm() <= 4.8 && ally_ehp > 220.0)) {
          continue;
        }

        double cur_d = (en.pos - me.pos).norm();
        double max_hook_d = (en.chassis == "heavy" || en.stagger > 0 || en.windup > 0 ||
                             en.melee_windup > 0 || en.slow > 0) ? 12.0 :
                            (en.juke_cos < 0.25 ? 7.4 : 9.4);
        if (cur_d < 2.1 || cur_d > max_hook_d) continue;
        if (en.pull_ticks > 2) continue;

        LeadResult hlr = compute_lead_shot(w, me.pos, e, hspd, 0, httl, hrad, false);
        if (!hlr.ok) continue;
        if (w.blocked_by_enemy_shield(en, me.pos, hrad, hlr.hit_ticks)) continue;

        bool good_followup = (me.melee_cd <= 12) ||
                             (ally_alive && ((ally->pos - me.pos).norm() <= 13.5 || w.has_los(ally->pos, me.pos, 0.24))) ||
                             (en.hp + en.barrier <= 150.0);
        if (!good_followup) continue;

        if (!aim_committed || (!do_melee && me.weapon == "repeater")) {
          do_activate = true;
          chosen_aim = hlr.aim_dir;
          aim_committed = true;
          spent_energy += mod_energy;
          break;
        } else if (chosen_aim.dot(hlr.aim_dir) >= 0.985) {
          do_activate = true;
          spent_energy += mod_energy;
          break;
        }
      }
    } else if (me.module == "missile") {
      double mrange = modspec.value("lock_range", 17.0);
      double mrad = modspec.value("radius", 0.19);
      double d = (focus.pos - me.pos).norm();
      if (d <= mrange && (avail_energy - spent_energy >= mod_energy + 12.0 || focus.hp + focus.barrier <= 90.0)) {
        Vec dir_f = unit_dir(focus.pos - me.pos);
        Vec launch_dir = aim_committed ? chosen_aim : dir_f;
        if (launch_dir.dot(dir_f) >= 0.55 && w.cover_stop_t(me.pos, launch_dir * 3.0, mrad) > 1.0 &&
            !w.blocked_by_enemy_shield(focus, me.pos, mrad, int(d / 0.6))) {
          do_activate = true;
          if (!aim_committed) {
            chosen_aim = dir_f;
            aim_committed = true;
          }
          spent_energy += mod_energy;
        }
      }
    } else if (me.module == "slowfield") {
      double srange = modspec.value("range", 14.0);
      int sflight = modspec.value("flight_ticks", 12);
      for (int idx_e = 0; idx_e < int(enemies.size()); ++idx_e) {
        int e = enemies[idx_e];
        const auto &en = w.players[e];
        if (en.slow > 18 || en.dash > 2) continue;
        Vec pred = w.predict_player(e, sflight, 0.76);
        if (enemies.size() >= 2 && idx_e == 0) {
          Vec pred2 = w.predict_player(enemies[1], sflight, 0.76);
          if ((pred2 - pred).norm() <= 4.3) {
            Vec mid = (pred + pred2) * 0.5;
            if ((mid - me.pos).norm() <= srange - 0.1) pred = mid;
          }
        }
        pred.x = std::clamp(pred.x, -w.half_arena.x + 1.0, w.half_arena.x - 1.0);
        pred.y = std::clamp(pred.y, -w.half_arena.y + 1.0, w.half_arena.y - 1.0);
        if ((pred - me.pos).norm() > srange - 0.1) continue;
        bool already_covered = false;
        for (const auto &f : w.fields) {
          if (f.team == w.my_team && f.ttl > 18 && (f.pos - pred).norm() < 2.2) already_covered = true;
        }
        for (const auto &s : w.shots) {
          if (s.kind == "slowfield" && w.players[s.owner].team == w.my_team && (s.pos - pred).norm() < 2.8) {
            already_covered = true;
          }
        }
        if (!already_covered) {
          do_activate = true;
          has_target_pt = true;
          target_pt = pred;
          spent_energy += mod_energy;
          break;
        }
      }
    }
  }

  // Determine which enemy our locked laser (Turn T+1) or newly started laser (Turn T) is tracking
  int laser_track_seat = -1;
  if (me.weapon == "laser") {
    if (me.windup > 0) {
      Vec la = unit_dir(me.aim);
      double best_lat = 1e9;
      for (int e : enemies) {
        Vec pv = w.predict_player(e, me.windup, 0.85);
        Vec dv = pv - me.pos;
        double fwd = dv.dot(la);
        if (fwd > 0.2 && fwd <= 24.5) {
          double lat = (dv - la * fwd).norm();
          if (lat < best_lat) {
            best_lat = lat;
            laser_track_seat = e;
          }
        }
      }
      if (laser_track_seat < 0) laser_track_seat = focus_seat;
    } else if (do_fire && ranged_target_seat >= 0) {
      laser_track_seat = ranged_target_seat;
    }
  }

  // 5. Tactical Goal Point & Engagement Distance Computation
  Vec tactical_goal = focus.pos;
  double desired_dist = 6.5;
  bool hard_point_goal = false;

  int active_m_wind = (me.melee_windup > 0) ? me.melee_windup : (do_melee ? mspec.at("windup").get<int>() : 0);
  Vec locked_m_aim = (me.melee_windup > 0) ? unit_dir(me.aim) : chosen_aim;

  // Check if WE are currently pulling an enemy (kidnap & tow toward Heavy Cannon teammate!)
  int hooked_by_me = -1;
  int hooked_by_ally = -1;
  for (int e : enemies) {
    if (w.players[e].pull_ticks >= 4 && w.players[e].pulled_by == w.my_seat) hooked_by_me = e;
    if (ally_alive && w.players[e].pull_ticks >= 3 && w.players[e].pulled_by == ally->seat) hooked_by_ally = e;
  }

  if (active_m_wind > 0 && me.melee != "lance") {
    int victim = (melee_victim >= 0) ? melee_victim : focus_seat;
    if (me.melee_windup > 0 && second_seat >= 0) {
      double d0 = (w.players[focus_seat].pos - me.pos).norm();
      double d1 = (w.players[second_seat].pos - me.pos).norm();
      if (d1 + 1.2 < d0) victim = second_seat;
    }
    int ticks_left = (me.melee_windup > 0) ? me.melee_windup : (active_m_wind + 1);
    Vec pred_v = w.predict_player(victim, std::min(4, ticks_left), 0.85);
    double mr = mspec.at("range").as_double();
    double r_sum = me.radius + w.players[victim].radius;
    double ideal_standoff = std::min(mr - 0.28, r_sum + 0.06);
    tactical_goal = pred_v - locked_m_aim * ideal_standoff;
    hard_point_goal = true;
    desired_dist = 0.0;
  } else if (me.windup > 0 && me.weapon == "laser" && laser_track_seat >= 0) {
    Vec locked_l_aim = unit_dir(me.aim);
    Vec pred_v = w.predict_player(laser_track_seat, me.windup, 0.85);
    double proj_len = std::clamp((pred_v - me.pos).dot(locked_l_aim), 4.0, 22.0);
    tactical_goal = pred_v - locked_l_aim * proj_len;
    hard_point_goal = true;
    desired_dist = 0.0;
  } else if (hooked_by_me >= 0 && ally_alive && (ally->pos - me.pos).norm() > 3.8) {
    // Tow the hooked enemy straight toward mimo's Heavy anchor!
    tactical_goal = ally->pos;
    hard_point_goal = true;
    desired_dist = 0.0;
  } else if (hooked_by_ally >= 0 && !critical_peel) {
    // Intercept the enemy being dragged into mimo's lap!
    Vec landing = w.predict_player(hooked_by_ally, std::min(8, w.players[hooked_by_ally].pull_ticks), 0.90);
    tactical_goal = landing;
    hard_point_goal = true;
    desired_dist = 0.0;
  } else if (chosen_pickup >= 0) {
    const auto &pk = w.pickups[chosen_pickup];
    double pk_d = (pk.pos - me.pos).norm();
    bool urgent_pk = (pk.kind == "repair" && me.hp < me.max_hp * 0.72) ||
                     (pk.kind == "shield" && me.barrier < 25.0 && pk_d < 9.0) ||
                     (w.tick >= 115 && w.tick <= 210 && pk_d < 11.0);
    if (urgent_pk || pk_d < 4.8) {
      tactical_goal = pk.pos;
      hard_point_goal = true;
      desired_dist = 0.0;
    }
  } else if (critical_peel) {
    // Tank-swap: rotate behind our healthier Heavy teammate so ally absorbs front aggro & body-blocks lasers!
    Vec away_from_enemy = unit_dir(ally->pos - focus.pos);
    if (away_from_enemy.norm2() < 0.1) away_from_enemy = {-1.0, 0.0};
    tactical_goal = ally->pos + away_from_enemy * 3.2;
    tactical_goal.x = std::clamp(tactical_goal.x, -w.zone_now.x + me.radius + 0.6, w.zone_now.x - me.radius - 0.6);
    tactical_goal.y = std::clamp(tactical_goal.y, -w.zone_now.y + me.radius + 0.6, w.zone_now.y - me.radius - 0.6);
    hard_point_goal = true;
    desired_dist = 0.0;
  }

  if (!hard_point_goal) {
    bool is_brawler = (me.chassis == "light");
    bool target_vulnerable = (focus.stagger > 0) || (focus.pull_ticks > 0) ||
                             (focus.hp + focus.barrier <= 135.0) ||
                             (focus.shield > 0 && me.melee == "pulseblade");
    bool ally_engaged = !ally_alive || ((ally->pos - focus.pos).norm() <= 14.5) || (enemies.size() == 1);
    bool healthy_enough = (my_ehp >= 155.0) || !ally_alive || (focus.hp + focus.barrier <= 85.0);
    double cur_focus_d = (focus.pos - me.pos).norm();

    if (is_brawler) {
      int engage_cd = (me.melee == "baton") ? 7 : 6;
      bool shieldless_laser_controller = (me.module != "shield" && me.weapon == "laser");
      if (shieldless_laser_controller) {
        bool close_collapse = (cur_focus_d <= 4.6) || (focus.stagger > 0) ||
                              (ally_alive && (ally->pos - focus.pos).norm() <= 4.2 && my_ehp >= 210.0);
        desired_dist = (me.melee_cd <= engage_cd && healthy_enough && close_collapse) ? 1.55 : 9.4;
      } else if (me.melee_cd <= engage_cd && healthy_enough && (target_vulnerable || ally_engaged)) {
        desired_dist = 1.55;
      } else if (me.weapon == "shotgun") {
        desired_dist = (me.melee_cd <= 8) ? 1.7 : 4.2;
      } else if (me.weapon == "laser") {
        bool shield_avail = (me.module == "shield" && (me.shield > 3 || me.module_cd <= 12));
        desired_dist = (healthy_enough && shield_avail) ? 6.6 : 8.8;
      } else {
        desired_dist = healthy_enough ? 6.2 : 8.6;
      }
    } else {
      // Heavy chassis: aggressive midrange + pulseblade shield-breaker cleave!
      if (me.melee == "pulseblade") {
        bool heavy_cleave = (me.melee_cd <= 6) && (my_ehp >= 185.0 || !ally_alive || focus.hp + focus.barrier <= 110.0) &&
                            (cur_focus_d <= 6.6 || focus.shield > 0 || focus.stagger > 0 || focus.slow > 0);
        desired_dist = heavy_cleave ? 1.75 : 7.4;
      } else {
        desired_dist = (me.melee_cd <= 4 && (focus.stagger >= 8 || cur_focus_d < 3.2)) ? 1.8 : 9.6;
      }
    }

    // 133-deg (2.32 rad) wide crossfire pincer vs shield enemies:
    // Enemy front shield is +/-63.25 deg (126.5 deg total), so at 133 deg an enemy CANNOT block both teammates!
    Vec anchor_dir{1.0, 0.0};
    if (ally_alive && (ally->pos - focus.pos).norm2() > 1.0) {
      Vec from_focus_to_ally = unit_dir(ally->pos - focus.pos);
      double pincer_ang = (focus.module == "shield") ? 2.32 : 1.25;
      Vec flank1 = rotate_vec(from_focus_to_ally, pincer_ang);
      Vec flank2 = rotate_vec(from_focus_to_ally, -pincer_ang);
      Vec p1 = focus.pos + flank1 * std::max(2.4, desired_dist);
      Vec p2 = focus.pos + flank2 * std::max(2.4, desired_dist);
      auto score_flank = [&](Vec p) {
        double s = -(p - me.pos).norm();
        if (w.inside_cover(p, me.radius + 0.1)) s -= 8.0;
        if (std::abs(p.x) > w.zone_soon.x - 1.2 || std::abs(p.y) > w.zone_soon.y - 1.2) s -= 10.0;
        if (w.has_los(p, focus.pos, 0.15)) s += 3.5;
        for (const auto &f : w.fields) {
          if (f.team != w.my_team && (p - f.pos).norm() < f.radius + 0.5) s -= 16.0;
        }
        return s;
      };
      anchor_dir = (score_flank(p1) >= score_flank(p2)) ? flank1 : flank2;
    } else if ((me.pos - focus.pos).norm2() > 1e-4) {
      anchor_dir = unit_dir(me.pos - focus.pos);
    }

    if (focus.shield > 3 && !(me.melee == "pulseblade" && desired_dist < 2.5)) {
      Vec behind_shield = unit_dir(focus.aim) * -1.0;
      anchor_dir = unit_dir(anchor_dir * 0.50 + behind_shield * 0.50);
    }

    tactical_goal = focus.pos + anchor_dir * desired_dist;
    tactical_goal.x = std::clamp(tactical_goal.x, -w.zone_now.x + me.radius + 0.4, w.zone_now.x - me.radius - 0.4);
    tactical_goal.y = std::clamp(tactical_goal.y, -w.zone_now.y + me.radius + 0.4, w.zone_now.y - me.radius - 0.4);

    if (ally_alive && enemies.size() >= 2 && focus.hp + focus.barrier > 90.0) {
      Vec diff_ally = tactical_goal - ally->pos;
      if (diff_ally.norm() > 11.6) {
        tactical_goal = ally->pos + unit_dir(diff_ally) * 11.6;
      }
    }
  }

  NavGrid nav;
  nav.build(w, me.radius, tactical_goal);

  // 6. Candidate 3-Tick Movement + Boost Simulation & Scoring
  std::vector<Vec> dirs;
  dirs.reserve(29);
  dirs.push_back({0.0, 0.0});
  for (int k = 0; k < 24; ++k) {
    double ang = (2.0 * PI * k) / 24.0;
    dirs.push_back({std::cos(ang), std::sin(ang)});
  }
  if ((tactical_goal - me.pos).norm2() > 1e-6) {
    dirs.push_back(unit_dir(tactical_goal - me.pos, true));
  }
  if ((focus.pos - me.pos).norm2() > 1e-6) {
    Vec tf = unit_dir(focus.pos - me.pos);
    dirs.push_back(tf);
    dirs.push_back(perp_ccw(tf));
    dirs.push_back(perp_ccw(tf) * -1.0);
  }

  bool can_consider_boost = bst_ready && (avail_energy - spent_energy >= bst_energy) &&
                            !(active_m_wind > 0 && me.melee == "lance") && (me.dash <= 1);
  bool will_have_shield = (me.shield > 3) || (do_activate && me.module == "shield");
  bool shield_ready_or_active = (me.module == "shield") &&
                                (will_have_shield || (me.module_cd <= 2 && avail_energy - spent_energy >= mod_energy));

  Vec best_move{0.0, 0.0};
  bool best_boost = do_boost;
  double best_score = -1e18;

  int sim_windup = (me.windup > 0) ? me.windup : (do_fire ? wspec.value("windup", 0) : 0);
  int sim_dash0 = me.dash;
  int sim_slow0 = me.slow;

  for (int boost_opt = 0; boost_opt <= (can_consider_boost ? 1 : 0); ++boost_opt) {
    if (do_boost && boost_opt == 0 && can_consider_boost) continue;
    bool use_bst = do_boost || (boost_opt == 1);
    for (const Vec &cand_dir : dirs) {
      if (use_bst && cand_dir.norm2() < 1e-6) continue;

      std::array<Vec, 4> path;
      path[0] = me.pos;
      int w_rem = sim_windup;
      int d_rem = use_bst ? bspec.at("duration").get<int>() : std::max(0, sim_dash0 - 1);
      int sl_rem = sim_slow0;
      int pl_rem = me.pull_ticks;

      for (int t = 1; t <= 3; ++t) {
        if (t > 1) {
          if (d_rem > 0) --d_rem;
          if (w_rem > 0) --w_rem;
        }
        Vec step_v{0.0, 0.0};
        if (pl_rem > 0 && me.pulled_by >= 0 && !w.players[me.pulled_by].out) {
          double pspd = w.part_spec("module", w.players[me.pulled_by].module).value("pull_speed", 0.42);
          Vec diff = w.players[me.pulled_by].pos - path[t - 1];
          step_v = (diff.norm2() <= pspd * pspd) ? diff : unit_dir(diff) * pspd;
          --pl_rem;
        } else if (d_rem > 0) {
          Vec ddir = (cand_dir.norm2() <= 1e-9) ? chosen_aim : unit_dir(cand_dir);
          step_v = ddir * bspec.at("speed").as_double();
        } else {
          step_v = cand_dir * me.speed;
          if (sl_rem > 0) step_v = step_v * w.slow_mult;
          if (w_rem > 0) step_v = step_v * me.charge_move;
        }
        if (sl_rem > 0) --sl_rem;
        path[t] = w.step_move_axis(path[t - 1], me.radius, step_v, w.my_seat);
      }

      Vec endp = path[3];
      double sc = 0.0;

      // A. Shortest-path progress toward tactical_goal
      bool direct_walk = w.has_los(endp, tactical_goal, me.radius + 0.05);
      double goal_d = direct_walk ? (endp - tactical_goal).norm() : nav.query(endp);
      sc -= goal_d * (hard_point_goal ? 14.2 : 8.0);

      // B. Projectile / Laser / Cannon / Melee / Lobbed-Slowfield dodge evaluation
      double threat = threat_along_path(w, path, will_have_shield, chosen_aim);
      sc -= threat;

      // C. Zone safety (current & shrinking lookahead)
      for (int t = 1; t <= 3; ++t) {
        double ox = std::max(0.0, std::abs(path[t].x) - (w.zone_now.x - 0.35));
        double oy = std::max(0.0, std::abs(path[t].y) - (w.zone_now.y - 0.35));
        if (ox > 0.0 || oy > 0.0) sc -= (ox + oy) * 45.0 + 20.0;
      }
      double sx = std::max(0.0, std::abs(endp.x) - (w.zone_soon.x - 1.1));
      double sy = std::max(0.0, std::abs(endp.y) - (w.zone_soon.y - 1.1));
      if (sx > 0.0 || sy > 0.0) sc -= (sx + sy) * 12.0;

      // D. Strong enemy landed slowfield escape gradient!
      for (const auto &f : w.fields) {
        if (f.team == w.my_team) continue;
        double df = (endp - f.pos).norm();
        double outer = f.radius + 0.65;
        if (df < outer) {
          sc -= (outer - df) * 32.0 + (df < f.radius + 0.12 ? 36.0 : 0.0);
        }
      }

      // E. Teammate spacing, melee lane clearance, & leash
      if (ally_alive) {
        double da = (endp - ally->pos).norm();
        if (da < 2.25) sc -= (2.25 - da) * 18.0;
        if (da > 12.0 && enemies.size() >= 2 && !hard_point_goal) {
          sc -= (da - 12.0) * 6.8;
        }
        if (focus.stagger >= 6 && ally->melee_cd <= 4 && (ally->pos - focus.pos).norm() < 5.5) {
          double lane_d = std::sqrt(point_seg_dist2(endp, ally->pos, focus.pos));
          if (lane_d < me.radius + ally->radius + 0.25) {
            sc -= (me.radius + ally->radius + 0.25 - lane_d) * 28.0;
          }
        }
      }

      // F. Pickup etiquette & opportunistic grab
      for (std::size_t i = 0; i < w.pickups.size(); ++i) {
        const auto &pk = w.pickups[i];
        if (!pk.ready) continue;
        double dpk = (endp - pk.pos).norm();
        double touch_r = me.radius + w.pickup_radius;
        if (int(i) == chosen_pickup) {
          if (dpk <= touch_r) sc += 34.0;
          else if (dpk < 4.5) sc += (4.5 - dpk) * 4.5;
        } else if (ally_alive && pk.kind == "repair" && me.hp >= me.max_hp - 12.0 && ally->hp < ally->max_hp - 20.0) {
          if (dpk < touch_r + 0.35) sc -= 42.0;
        }
      }

      // G. Line-of-sight, melee arc maintenance, body-tracked laser, & anti-laser cover peek!
      bool laser_dash_assist = false;
      if (active_m_wind > 0 && me.melee != "lance") {
        int victim = (melee_victim >= 0) ? melee_victim : focus_seat;
        Vec pv = w.predict_player(victim, std::min(3, active_m_wind), 0.85);
        Vec dv = pv - endp;
        double d = dv.norm();
        double mr = mspec.at("range").as_double();
        double marc = mspec.at("arc_cos").as_double();
        if (d <= mr - 0.12 && d > 1e-6 && unit_dir(dv).dot(locked_m_aim) >= marc + 0.03) {
          sc += 40.0;
        } else if (d > 1e-6) {
          sc += unit_dir(dv).dot(locked_m_aim) * 14.0 - std::max(0.0, d - (mr - 0.2)) * 22.0;
        }
      } else if (me.weapon == "laser" && me.windup == 1 && laser_track_seat >= 0) {
        // Subtick 0 (path[1]) is the EXACT tick beam() fires along locked me.aim!
        // Slide our body onto the beam line to un-juke enemy dodges!
        Vec la = unit_dir(me.aim);
        const auto &lv = w.players[laser_track_seat];
        Vec pv1 = w.predict_player(laser_track_seat, 1, 0.88);
        double hit_r = 0.10 + lv.radius - 0.04;
        if (circle_entry(path[1], la * 24.0, pv1, hit_r) <= 1.0 &&
            w.cover_stop_t(path[1], pv1 - path[1], 0.10) >= 1.0) {
          sc += 44.0;
          laser_dash_assist = true;
        } else {
          double lat = std::sqrt(point_seg_dist2(pv1, path[1], path[1] + la * 24.0));
          sc -= lat * 20.0;
        }
      } else if (me.weapon == "laser" && do_fire && laser_track_seat >= 0) {
        // Keep path[3] aligned with our newly locked laser aim for next turn's Subtick-0 beam!
        const auto &lv = w.players[laser_track_seat];
        Vec pv4 = w.predict_player(laser_track_seat, 4, 0.80);
        double lat = std::sqrt(point_seg_dist2(pv4, endp, endp + chosen_aim * 24.0));
        double hit_r = 0.10 + lv.radius;
        if (lat <= hit_r && w.cover_stop_t(endp, pv4 - endp, 0.10) >= 1.0) {
          sc += 18.0;
        } else {
          sc -= std::max(0.0, lat - hit_r * 0.5) * 13.0;
        }
      } else {
        bool has_shot_los = w.has_los(endp, focus.pos, 0.15);
        if (me.weapon_cd <= 4 || do_fire) {
          if (has_shot_los) sc += 5.5;
        } else {
          if (dangerous_laser_enemy >= 0 && !shield_ready_or_active && desired_dist > 3.2) {
            // Jiggle-peek behind cover during weapon reload when enemy hitscan laser is dangerous!
            if (!w.has_los(endp, w.players[dangerous_laser_enemy].pos, 0.10)) sc += 8.5;
          } else if (my_ehp < 180.0 && !has_shot_los && desired_dist > 3.5) {
            sc += 5.0;
          }
        }
      }

      // H. Energy conservation cost for boost (protecting 19-energy reactive shield reserve!)
      if (use_bst && !do_boost) {
        double energy_after = avail_energy - spent_energy - bst_energy;
        double bst_cost_pen = 17.5;
        if (energy_after < shield_reserve) bst_cost_pen += 28.0;
        else if (energy_after < 15.0) bst_cost_pen += 12.0;
        if (active_m_wind > 0) bst_cost_pen = (energy_after < shield_reserve ? 24.0 : 9.0);
        if (laser_dash_assist && energy_after >= shield_reserve) bst_cost_pen = 8.5;
        if (critical_peel) bst_cost_pen = 11.0;
        if (chosen_pickup >= 0 && w.pickups[chosen_pickup].ready &&
            (w.pickups[chosen_pickup].pos - me.pos).norm() < 6.5) {
          for (int e : enemies) {
            if ((w.players[e].pos - w.pickups[chosen_pickup].pos).norm() < 7.5) {
              bst_cost_pen = std::min(bst_cost_pen, 9.0);
            }
          }
        }
        sc -= bst_cost_pen;
      }

      if (sc > best_score) {
        best_score = sc;
        best_move = cand_dir;
        best_boost = use_bst;
      }
    }
  }

  J order{
      {"move", J::array{safe_num(best_move.x), safe_num(best_move.y)}},
      {"aim", J::array{safe_num(chosen_aim.x), safe_num(chosen_aim.y)}},
      {"fire", do_fire},
      {"melee", do_melee},
      {"activate", do_activate},
      {"boost", best_boost},
  };
  if (has_target_pt) {
    order["target"] = J::array{safe_num(target_pt.x), safe_num(target_pt.y)};
  }
  return {order, memory};
}

}  // namespace

int main() { return me_step_worker::run(step_bot); }
