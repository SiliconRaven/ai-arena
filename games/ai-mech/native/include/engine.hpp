#pragma once
// Authoritative arena simulation. Coordinates use vectors and are quantized every tick.
#include "json.hpp"
#include "sha2.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace mech {
using J = mini_json::Json;
inline J arr() { return J::array{}; }
inline double num(const J &j, const char *key) { return j.at(key).as_double(); }
inline int integer(const J &j, const char *key) { return j.at(key).get<int>(); }
inline bool flag(const J &j, const char *key) { return j.contains(key) && j.at(key).as_bool(); }
inline std::string sha256(const std::string &text) { return sha2::hex(sha2::sha256_bytes(text)); }
struct StaleAnswer : std::runtime_error { using std::runtime_error::runtime_error; };

struct Vec {
  double x = 0, y = 0;
  Vec operator+(Vec b) const { return {x + b.x, y + b.y}; }
  Vec operator-(Vec b) const { return {x - b.x, y - b.y}; }
  Vec operator*(double scale) const { return {x * scale, y * scale}; }
  double dot(Vec b) const { return x * b.x + y * b.y; }
};

inline Vec vector_from(const J &value) {
  return {value.at(0).as_double(), value.at(1).as_double()};
}

inline Vec direction(Vec v, bool cap = false) {
  double scale = std::max(std::abs(v.x), std::abs(v.y));
  if (scale == 0) return {};
  Vec scaled{v.x / scale, v.y / scale};
  double length = std::sqrt(scaled.dot(scaled));
  if (cap && scale <= 1 / length) return v;
  return scaled * (1 / length);
}

struct Rect { Vec center, half; };

// Entry time along the segment, or 2 if it misses.
inline double rect_entry(Vec start, Vec delta, Rect box, double padding) {
  double enter = 0, leave = 1;
  for (int axis = 0; axis < 2; ++axis) {
    double offset = axis == 0 ? start.x - box.center.x : start.y - box.center.y;
    double extent = (axis == 0 ? box.half.x : box.half.y) + padding;
    double speed = axis == 0 ? delta.x : delta.y;
    if (speed == 0) {
      if (std::abs(offset) >= extent) return 2;
      continue;
    }
    double a = (-extent - offset) / speed, b = (extent - offset) / speed;
    enter = std::max(enter, std::min(a, b));
    leave = std::min(leave, std::max(a, b));
    if (enter >= leave) return 2;
  }
  return enter;
}

inline double circle_entry(Vec start, Vec delta, Vec center, double radius) {
  Vec offset = start - center;
  double c = offset.dot(offset) - radius * radius;
  if (c < 0) return 0;
  double a = delta.dot(delta), b = offset.dot(delta);
  if (a == 0 || b >= 0) return 2;
  double discriminant = b * b - a * c;
  if (discriminant < 0) return 2;
  double entry = (-b - std::sqrt(discriminant)) / a;
  return entry <= 1 ? entry : 2;
}

struct Order {
  Vec move, aim;
  std::optional<Vec> target;
  bool fire = false, melee = false, activate = false, boost = false;
};

struct Fighter {
  Vec position, velocity, aim;
  J loadout;
  double hp = 0, max_hp = 0, speed = 0, radius = 0;
  int weapon_cd = 0, windup = 0, melee_cd = 0, melee_windup = 0, module_cd = 0, shield = 0, dash = 0;
  int pulled_by = -1, pull_ticks = 0;
  double stability = 0, strain = 0;
  int strain_delay = 0, stagger = 0;
  int stagger_immune = 0;   // ticks after a stagger in which impact adds no strain (impact.immunity_ticks)
  int boost_cd = 0, energy_delay = 0;
  double energy = 0, capacity = 0, recharge = 0;
  int slow = 0;           // ticks the base speed stays reduced by an enemy slow field
  double barrier = 0;     // extra shield from a shield pack, spent before hit points
  bool out = false;
};

struct Shot {
  Vec position, velocity;
  std::string kind;
  int id = 0, owner = 0, ttl = 0;
};

// A landed slow field: it slows and wears down the owner's enemies inside it until ttl runs out.
struct Field {
  Vec position;
  int id = 0, owner = 0, ttl = 0;
};

// A repair or shield pack at a fixed spot of the map. next_tick < 0: it is on the field or never comes back.
struct Pickup {
  Vec position;
  std::string kind;
  bool ready = false;
  int next_tick = -1;
};

// The first thing a straight segment meets: cover (target < 0), a mech, or a mech's front shield.
struct Contact {
  double entry = 2;
  int target = -1;
  bool blocked = false;
};

class Engine {
public:
  J rules;
  int n = 4, turn = 0, tick_no = 0;
  bool done = false;

  Engine(const J &submissions, const J &seed_value, const J &game_rules)
      : rules(game_rules), seed(seed_value.as_int()), has_impact(rules.contains("impact")),
        has_power(rules.contains("power")), has_melee(rules.at("parts").contains("melee")),
        has_zone(rules.contains("zone")), has_fields(rules.at("parts").at("module").contains("slowfield")),
        has_immunity(has_impact && rules.at("impact").contains("immunity_ticks") &&
                     integer(rules.at("impact"), "immunity_ticks") > 0) {
    if (!submissions.is_array() || submissions.size() != fighters.size())
      throw std::runtime_error("AI Mech requires four seats");
    select_map();
    const J &stage = rules.at("stage");
    has_pickups = stage.contains("pickups");
    if (has_pickups) {
      if (!rules.contains("pickups")) throw std::runtime_error("the stage has pickups but the rules have no pickups settings");
      for (const J &p : stage.at("pickups").as_array()) {
        std::string kind = p.at("kind").as_string();
        if (kind != "repair" && kind != "shield") throw std::runtime_error("unknown pickup kind: " + kind);
        pickups.push_back({{num(p, "x"), num(p, "y")}, kind, false, scheduled(integer(rules.at("pickups"), "first_tick"))});
      }
    }
    half_arena = {num(stage, "width") / 2, num(stage, "height") / 2};
    for (const J &r : stage.at("cover").as_array())
      cover.push_back({{num(r, "x"), num(r, "y")}, {num(r, "width") / 2, num(r, "height") / 2}});
    for (int i = 0; i < integer(rules, "precision"); ++i) factor *= 10;
    jitter_spawns();
    J loadouts = arr();
    std::array<int, 2> team_cost{};
    bool swap_lanes = (static_cast<std::uint64_t>(seed) & 1) != 0;
    for (int i = 0; i < n; ++i) {
      const J &submission = submissions.at(i);
      auto &f = fighters[i];
      f.loadout = rules.at("default_loadout");
      if (submission.is_object() && submission.contains("loadout"))
        f.loadout = submission.at("loadout");
      else if (submission.is_object() && submission.contains("chassis"))
        f.loadout = submission;
      J parts = J::object{};
      int mass = 0, draw = 0;
      for (const auto &[category, unused] : rules.at("default_loadout").as_object()) {
        std::string part_id = f.loadout.at(category).as_string();
        const J &part = rules.at("parts").at(category).at(part_id);
        if (flag(part, "experimental") && !flag(rules, "allow_experimental_parts"))
          throw std::runtime_error("experimental part is unavailable: " + part_id);
        if (flag(part, "retired") && !flag(rules, "allow_retired_parts"))
          throw std::runtime_error("retired part is unavailable: " + part_id);
        parts[category] = part_id;
        if (!submission.is_string()) team_cost[team(i)] += integer(part, "cost");
        if (has_impact) mass += integer(part, "mass");
        if (has_power) draw += integer(part, "draw");
      }
      f.loadout = std::move(parts);
      loadouts.push_back(f.loadout);
      const J &chassis = part(f, "chassis");
      f.max_hp = f.hp = num(chassis, "hp");
      f.speed = num(chassis, "speed");
      f.radius = num(chassis, "radius");
      if (has_impact) {
        int limit = integer(chassis, "load_limit");
        if (mass > limit) throw std::runtime_error("loadout exceeds chassis weight limit");
        f.speed *= 1 - num(rules.at("impact"), "weight_slowdown") * mass / limit;
        f.stability = num(chassis, "stability");
      }
      if (has_power) {
        const J &generator = part(f, "generator");
        int spare = integer(generator, "output") - draw;
        if (spare < 0) throw std::runtime_error("loadout exceeds generator output");
        f.energy = f.capacity = num(generator, "capacity");
        f.recharge = num(generator, "recharge") + spare * num(rules.at("power"), "spare_recharge");
      }
      f.position = vector_from(stage.at("spawns").at(swap_lanes ? i ^ 1 : i));
      f.aim = {team(i) == 0 ? 1.0 : -1.0, 0};
      if (submission.is_string()) {
        invalid.push_back(submission);
        eliminate(i, "invalid");
      } else {
        invalid.push_back(nullptr);
      }
    }
    for (int cost : team_cost)
      if (cost > integer(rules, "team_budget")) throw std::runtime_error("team loadouts exceed budget");
    update_done();
    events = arr();
    initial = J{{"game", "mech"}, {"rules_version", rules.at("version")}, {"seed", seed}, {"players", n},
                {"teams", J::array{0, 0, 1, 1}}, {"loadouts", loadouts}, {"tick_rate", rules.at("tick_rate")},
                {"decision_ticks", rules.at("decision_ticks")}, {"max_turns", rules.at("max_turns")},
                {"stage", stage}, {"rules", rules}, {"invalid", invalid}};
    public_rules = rules;
    public_rules.erase("comment");
    public_rules.erase("sandbox");
  }

  J header() const { return initial; }
  double limit(int) const { return num(rules.at("time_limits"), turn == 0 ? "first" : "other"); }

  std::vector<int> alive() const {
    std::vector<int> seats;
    for (int i = 0; i < n; ++i) if (!fighters[i].out) seats.push_back(i);
    return seats;
  }

  J observation(int seat) const {
    J out{{"turn", turn + 1}, {"tick", tick_no}, {"seat", seat}, {"seed", seed}, {"turn_limit", limit(seat)},
          {"rules", public_rules}, {"players", players_json()}, {"shots", shots_json()}};
    arena_json(out);
    return out;
  }

  J decode(int seat, const std::string &line, J *notes = nullptr) {
    J answer = J::parse(line);
    if (!answer.is_object() || !answer.contains("turn") || !answer.at("turn").is_int())
      throw std::runtime_error("the answer has no integer turn");
    auto answered_turn = answer.at("turn").as_int();
    if (answered_turn < turn + 1) throw StaleAnswer("answer to an earlier turn");
    if (answered_turn != turn + 1) throw std::runtime_error("turn is not the current turn");
    if (answer.contains("error") && !answer.at("error").is_null()) {
      ++program_errors.at(seat);
      const J &error = answer.at("error");
      if (notes) (*notes)["program_error"] = (error.is_string() ? error.as_string() : error.dump()).substr(0, 2000);
      return J::object{};
    }
    if (!answer.contains("order") || answer.at("order").is_null()) return J::object{};
    return checked_order(answer.at("order"));
  }

  static J checked_order(const J &value) {
    if (!value.is_object()) throw std::runtime_error("the order must be an object");
    J checked = J::object{};
    for (const char *key : {"move", "aim", "target"}) {
      if (!value.contains(key) || value.at(key).is_null()) continue;
      const J &v = value.at(key);
      if (!v.is_array() || v.size() != 2 || !v.at(0).is_number() || !v.at(1).is_number() ||
          !std::isfinite(v.at(0).as_double()) || !std::isfinite(v.at(1).as_double()))
        throw std::runtime_error(std::string(key) + " must be two finite numbers");
      checked[key] = v;
    }
    for (const char *key : {"fire", "melee", "activate", "boost"}) {
      if (!value.contains(key) || value.at(key).is_null()) continue;
      if (!value.at(key).is_bool()) throw std::runtime_error(std::string(key) + " must be a boolean");
      checked[key] = value.at(key);
    }
    return checked;
  }

  J step(const J &orders, const J &faults) {
    events = arr();
    std::array<Order, 4> parsed{};
    for (int i = 0; i < n; ++i) {
      const J &o = orders.at(i);
      if (o.contains("move")) parsed[i].move = direction(vector_from(o.at("move")), true);
      if (o.contains("aim")) parsed[i].aim = direction(vector_from(o.at("aim")));
      if (o.contains("fire")) parsed[i].fire = o.at("fire").as_bool();
      if (o.contains("melee")) parsed[i].melee = o.at("melee").as_bool();
      if (o.contains("target")) parsed[i].target = vector_from(o.at("target"));
      if (o.contains("activate")) parsed[i].activate = o.at("activate").as_bool();
      if (o.contains("boost")) parsed[i].boost = o.at("boost").as_bool();
    }
    J ticks = arr();
    int per_turn = integer(rules, "decision_ticks");
    ++turn;
    for (int i = 0; i < per_turn && !done; ++i) {
      tick(parsed, i == 0);
      ticks.push_back(tick_json());
    }
    for (int i = 0; i < n; ++i) flush_burns(i);
    for (const J &seat : faults.as_array()) eliminate(seat.get<int>(), "fault");
    update_done();
    if (turn >= integer(rules, "max_turns")) done = true;
    J result = frame();
    result["events"] = events;
    result["ticks"] = ticks;
    return result;
  }

  J frame() const {
    J out = arr();
    for (int value : out_turn) out.push_back(value < 0 ? J(nullptr) : J(value));
    J result{{"turn", turn}, {"tick", tick_no}, {"players", players_json()}, {"shots", shots_json()}, {"out", out}};
    arena_json(result);
    return result;
  }

  J result() const {
    std::array<int, 2> count{};
    std::array<double, 2> hp{}, max_hp{};
    for (int i = 0; i < n; ++i) {
      count[team(i)] += !fighters[i].out;
      hp[team(i)] += fighters[i].hp;
      max_hp[team(i)] += fighters[i].max_hp;
    }
    auto merit = [&](int side) { return std::make_tuple(count[side], hp[side] * max_hp[1 - side]); };
    int winner = -1;
    if (done && merit(0) != merit(1)) winner = merit(0) > merit(1) ? 0 : 1;

    std::array<int, 4> seats{0, 1, 2, 3}, place{};
    auto key = [&](int i) {
      return std::make_tuple(winner == team(i), !fighters[i].out, out_tick[i], fighters[i].hp, kills[i], i ^ (seed & 3));
    };
    std::sort(seats.begin(), seats.end(), [&](int a, int b) { return key(a) > key(b); });
    for (int i = 0; i < n; ++i) place[seats[i]] = i + 1;

    J rank = arr(), basis = arr(), rp = arr(), kp = arr(), score = arr(), eliminated = arr(), elapsed = arr(), why = arr();
    for (int i = 0; i < n; ++i) {
      rank.push_back(place[i]);
      basis.push_back("team_then_survival");
      double r = num(rules.at("score"), "rank_points") * (n - place[i]);
      double k = num(rules.at("score"), "kill_points") * kills[i];
      rp.push_back(r);
      kp.push_back(k);
      score.push_back(r + k);
      eliminated.push_back(out_turn[i] < 0 ? J(nullptr) : J(out_turn[i]));
      elapsed.push_back(out_tick[i] < 0 ? J(nullptr) : J(out_tick[i]));
      why.push_back(out_reason[i].empty() ? J(nullptr) : J(out_reason[i]));
    }
    return J{{"winner_team", winner < 0 ? J(nullptr) : J(winner)}, {"team_alive", J::array{count[0], count[1]}},
             {"team_hp", J::array{hp[0], hp[1]}}, {"score", score}, {"rank", rank}, {"rank_basis", basis},
             {"rank_points", rp}, {"kill_points", kp}, {"kills", ints(kills)}, {"out_turn", eliminated},
             {"out_tick", elapsed}, {"out_reason", why}, {"invalid", invalid}, {"program_errors", ints(program_errors)}, {"turns", turn}};
  }

  J state() const {
    // Protocol errors are reported separately from simulation state, since replay uses accepted orders.
    J reasons = arr();
    for (const auto &why : out_reason) reasons.push_back(why);
    J saved{{"turn", turn}, {"tick", tick_no}, {"next_shot", next_shot}, {"done", done}, {"fighters", players_json()},
            {"shots", shots_json()}, {"kills", ints(kills)}, {"out_turn", ints(out_turn)}, {"out_tick", ints(out_tick)},
            {"out_reason", reasons}};
    // The zone follows from the tick; fields and pickups are the state that has to be saved.
    if (has_fields) saved["fields"] = fields_json();
    if (has_pickups) saved["pickups"] = pickups_json();
    return saved;
  }

  void load(const J &saved) {
    turn = integer(saved, "turn");
    tick_no = integer(saved, "tick");
    next_shot = integer(saved, "next_shot");
    done = saved.at("done").as_bool();
    for (int i = 0; i < n; ++i) {
      const J &p = saved.at("fighters").at(i);
      auto &f = fighters[i];
      if (p.at("loadout") != f.loadout) throw std::runtime_error("saved loadout differs from the match loadout");
      f.position = {num(p, "x"), num(p, "y")};
      f.velocity = {num(p, "vx"), num(p, "vy")};
      f.aim = {num(p, "dx"), num(p, "dy")};
      f.hp = num(p, "hp");
      f.out = p.at("out").as_bool();
      f.weapon_cd = integer(p, "weapon_cd");
      f.windup = integer(p, "windup");
      if (has_melee) {
        f.melee_cd = integer(p, "melee_cd");
        f.melee_windup = integer(p, "melee_windup");
      }
      f.module_cd = integer(p, "module_cd");
      f.shield = integer(p, "shield");
      f.dash = integer(p, "dash");
      f.pulled_by = p.at("pulled_by").is_null() ? -1 : integer(p, "pulled_by");
      f.pull_ticks = integer(p, "pull_ticks");
      if (has_impact) {
        f.strain = num(p, "strain");
        f.strain_delay = integer(p, "strain_delay");
        f.stagger = integer(p, "stagger");
        if (has_immunity) f.stagger_immune = integer(p, "stagger_immune");
      }
      if (has_power) {
        f.energy = num(p, "energy");
        f.energy_delay = integer(p, "energy_delay");
        f.boost_cd = integer(p, "boost_cd");
      }
      if (has_fields) f.slow = integer(p, "slow");
      if (has_pickups) f.barrier = num(p, "barrier");
      kills[i] = saved.at("kills").at(i).get<int>();
      out_turn[i] = saved.at("out_turn").at(i).get<int>();
      out_tick[i] = saved.at("out_tick").at(i).get<int>();
      out_reason[i] = saved.at("out_reason").at(i).as_string();
    }
    shots.clear();
    for (const J &s : saved.at("shots").as_array())
      shots.push_back({{num(s, "x"), num(s, "y")}, {num(s, "vx"), num(s, "vy")}, s.at("kind").as_string(),
                       integer(s, "id"), integer(s, "owner"), integer(s, "ttl")});
    if (has_fields) {
      fields.clear();
      for (const J &f : saved.at("fields").as_array())
        fields.push_back({{num(f, "x"), num(f, "y")}, integer(f, "id"), integer(f, "owner"), integer(f, "ttl")});
    }
    if (has_pickups) {
      const auto &list = saved.at("pickups").as_array();
      if (list.size() != pickups.size()) throw std::runtime_error("saved pickups differ from the stage");
      for (std::size_t i = 0; i < list.size(); ++i) {
        pickups[i].ready = list[i].at("ready").as_bool();
        pickups[i].next_tick = list[i].at("next_tick").is_null() ? -1 : integer(list[i], "next_tick");
      }
    }
  }

  std::string state_sha256() const { return sha256(state().dump()); }

private:
  std::int64_t seed;
  bool has_impact, has_power, has_melee, has_zone, has_fields, has_immunity, has_pickups = false;
  int next_shot = 1;
  double factor = 1;
  Vec half_arena;
  std::array<Fighter, 4> fighters;
  std::array<int, 4> kills{}, out_turn{-1, -1, -1, -1}, out_tick{-1, -1, -1, -1}, program_errors{};
  std::array<std::string, 4> out_reason{};
  std::vector<Rect> cover;
  std::vector<Shot> shots;
  std::vector<Field> fields;
  std::vector<Pickup> pickups;
  // Damage over time (zone, slow field) is summed per seat within a step and reported as one `burn` event per source,
  // so a long stay in the zone does not write an event every tick. Not state: it is empty between steps.
  struct Burn { double damage = 0, absorbed = 0; int owner = -1; };
  std::array<std::array<Burn, 2>, 4> burns{};
  std::array<bool, 4> beams{};   // lasers whose windup ended this tick; empty between ticks, so not state

  J initial, public_rules, events = arr(), invalid = arr();

  static int team(int seat) { return seat / 2; }

  // Optional stage.maps: the seed picks one map (seed mod the number of maps), whose cover and pickups become the
  // stage's. Written back into the rules like spawn_jitter, so the replay header and every observation hold the map
  // actually played and a replay of it does not choose again.
  void select_map() {
    J &stage = rules["stage"];
    if (!stage.contains("maps")) return;
    const J maps = stage.at("maps");
    if (!maps.is_array() || maps.size() == 0) throw std::runtime_error("stage.maps must be a nonempty list");
    std::int64_t count = static_cast<std::int64_t>(maps.size());
    std::int64_t index = ((seed % count) + count) % count;
    const J &chosen = maps.at(static_cast<std::size_t>(index));
    stage["map"] = chosen.at("name");
    stage["cover"] = chosen.at("cover");
    if (chosen.contains("pickups")) stage["pickups"] = chosen.at("pickups");
    else stage.erase("pickups");
    stage.erase("maps");
  }

  // The tick a pack due at `tick` appears, or -1 when the zone has started by then (no packs after that).
  int scheduled(int tick) const {
    if (has_zone && tick >= integer(rules.at("zone"), "start_tick")) return -1;
    return tick;
  }

  // Half the width and height of the area outside which the zone burns: the whole arena until start_tick, then a
  // centred rectangle shrinking linearly to zone.width x zone.height at end_tick.
  Vec zone_half(int tick) const {
    if (!has_zone) return half_arena;
    const J &z = rules.at("zone");
    int start = integer(z, "start_tick"), end = integer(z, "end_tick");
    Vec last{num(z, "width") / 2, num(z, "height") / 2};
    if (tick <= start) return half_arena;
    if (tick >= end) return last;
    double f = double(tick - start) / double(end - start);
    return rounded(half_arena + (last - half_arena) * f);
  }

  J fields_json() const {
    J out = arr();
    double radius = has_fields ? num(rules.at("parts").at("module").at("slowfield"), "radius") : 0;
    for (const auto &f : fields)
      out.push_back(J{{"id", f.id}, {"owner", f.owner}, {"team", team(f.owner)}, {"x", f.position.x},
                      {"y", f.position.y}, {"radius", radius}, {"ttl", f.ttl}});
    return out;
  }

  J pickups_json() const {
    J out = arr();
    for (const auto &p : pickups)
      out.push_back(J{{"kind", p.kind}, {"x", p.position.x}, {"y", p.position.y}, {"ready", p.ready},
                      {"next_tick", p.next_tick < 0 ? J(nullptr) : J(p.next_tick)}});
    return out;
  }

  // What an observation and a replay frame show of the arena beyond mechs and shots.
  void arena_json(J &out) const {
    if (has_fields) out["fields"] = fields_json();
    if (has_pickups) out["pickups"] = pickups_json();
    if (has_zone) {
      Vec z = zone_half(tick_no);
      out["zone"] = J{{"half_width", z.x}, {"half_height", z.y}};
    }
  }

  static std::uint64_t splitmix(std::uint64_t &state) {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
  }

  // Optional stage.spawn_jitter: each seed moves team 0's two lanes by whole steps, independently, and team 1's
  // lanes mirror them across x = 0, so both sides start from equivalent spots. The moved spawns are written back
  // into the rules, so the replay header and every observation show where the mechs actually started.
  void jitter_spawns() {
    if (!rules.at("stage").contains("spawn_jitter")) return;
    const J &jitter = rules.at("stage").at("spawn_jitter");
    double step = num(jitter, "step");
    std::int64_t nx = integer(jitter, "x_steps"), ny = integer(jitter, "y_steps");
    if (step < 0 || nx < 0 || ny < 0) throw std::runtime_error("spawn_jitter must be nonnegative");
    std::uint64_t state = static_cast<std::uint64_t>(seed);
    J &spawns = rules["stage"]["spawns"];
    for (std::size_t lane = 0; lane < 2; ++lane) {
      std::uint64_t r = splitmix(state);
      std::int64_t dx = static_cast<std::int64_t>(r % static_cast<std::uint64_t>(2 * nx + 1)) - nx;
      std::int64_t dy = static_cast<std::int64_t>((r >> 32) % static_cast<std::uint64_t>(2 * ny + 1)) - ny;
      double x = rounded(spawns.at(lane).at(0).as_double() + dx * step);
      double y = rounded(spawns.at(lane).at(1).as_double() + dy * step);
      spawns[lane] = J::array{x, y};
      spawns[lane + 2] = J::array{rounded(-x), y};
    }
    // The stored rules now hold the resolved spawns; dropping the setting keeps a replay of them from moving twice.
    rules["stage"].erase("spawn_jitter");
  }

  static J ints(const std::array<int, 4> &values) {
    J out = arr();
    for (int value : values) out.push_back(value);
    return out;
  }

  const J &part(const Fighter &f, const char *category) const {
    return rules.at("parts").at(category).at(f.loadout.at(category).as_string());
  }

  void event(const char *type, J fields) {
    fields["type"] = type;
    fields["tick"] = tick_no;
    events.push_back(std::move(fields));
  }

  double rounded(double value) const {
    double r = std::round(value * factor) / factor;
    return r == 0 ? 0 : r;
  }

  Vec rounded(Vec v) const { return {rounded(v.x), rounded(v.y)}; }

  J players_json() const {
    J out = arr();
    for (int i = 0; i < n; ++i) {
      const auto &f = fighters[i];
      J player{{"seat", i}, {"team", team(i)}, {"x", f.position.x}, {"y", f.position.y},
                      {"vx", f.velocity.x}, {"vy", f.velocity.y}, {"dx", f.aim.x}, {"dy", f.aim.y},
                      {"hp", f.hp}, {"max_hp", f.max_hp}, {"out", f.out}, {"loadout", f.loadout},
                      {"weapon_cd", f.weapon_cd}, {"windup", f.windup}, {"module_cd", f.module_cd},
                      {"shield", f.shield}, {"dash", f.dash}, {"pulled_by", f.pulled_by < 0 ? J(nullptr) : J(f.pulled_by)},
                      {"pull_ticks", f.pull_ticks}};
      if (has_impact) {
        player["strain"] = f.strain;
        player["stability"] = f.stability;
        player["strain_delay"] = f.strain_delay;
        player["stagger"] = f.stagger;
        if (has_immunity) player["stagger_immune"] = f.stagger_immune;
      }
      if (has_power) {
        player["energy"] = f.energy;
        player["capacity"] = f.capacity;
        player["energy_delay"] = f.energy_delay;
        player["boost_cd"] = f.boost_cd;
      }
      if (has_melee) {
        player["melee_cd"] = f.melee_cd;
        player["melee_windup"] = f.melee_windup;
      }
      if (has_fields) player["slow"] = f.slow;
      if (has_pickups) player["barrier"] = f.barrier;
      out.push_back(std::move(player));
    }
    return out;
  }

  J shots_json() const {
    J out = arr();
    for (const auto &s : shots)
      out.push_back(J{{"id", s.id}, {"owner", s.owner}, {"kind", s.kind}, {"x", s.position.x}, {"y", s.position.y},
                      {"vx", s.velocity.x}, {"vy", s.velocity.y}, {"ttl", s.ttl}});
    return out;
  }

  J tick_json() const {
    J players = arr(), projectiles = arr();
    for (const auto &f : fighters) {
      if (f.out) players.push_back(nullptr);
      else players.push_back(J::array{f.position.x, f.position.y, f.velocity.x, f.velocity.y, f.aim.x >= 0 ? 1 : -1});
    }
    for (const auto &s : shots) projectiles.push_back(J::array{s.id, s.kind, s.position.x, s.position.y});
    return J{{"p", players}, {"s", projectiles}};
  }

  void tick(const std::array<Order, 4> &orders, bool first) {
    ++tick_no;
    if (has_pickups) spawn_pickups();
    std::array<bool, 4> swings{};
    for (int i = 0; i < n; ++i)
      if (!fighters[i].out) control(i, orders[i], first, swings[i]);
    if (has_fields) apply_fields();
    if (has_zone) apply_zone();
    // Alternate movement priority where two solid mechs try to occupy the same space.
    int start = (tick_no + (seed & 3)) % n;
    for (int i = 0; i < n; ++i) {
      int seat = (start + i) % n;
      if (!fighters[seat].out) move(seat, orders[seat].move);
    }
    if (has_pickups) collect_pickups(start);
    for (int i = 0; i < n; ++i) {
      int seat = (start + i) % n;
      if (swings[seat] && !fighters[seat].out && fighters[seat].stagger == 0) swing(seat);
    }
    for (int i = 0; i < n; ++i) {
      int seat = (start + i) % n;
      if (beams[seat] && !fighters[seat].out && fighters[seat].stagger == 0) beam(seat, part(fighters[seat], "weapon"));
      beams[seat] = false;
    }
    for (auto &s : shots) move_shot(s);
    shots.erase(std::remove_if(shots.begin(), shots.end(), [](const Shot &s) { return s.ttl == 0; }), shots.end());
    // Counted down at the end of the tick, so `stagger_immune` is the number of coming ticks still immune.
    if (has_immunity)
      for (auto &f : fighters) decrease(f.stagger_immune);
    update_done();
  }

  static void decrease(int &ticks) { if (ticks > 0) --ticks; }

  void control(int seat, const Order &o, bool first, bool &swing_now) {
    auto &f = fighters[seat];
    decrease(f.weapon_cd);
    decrease(f.module_cd);
    decrease(f.shield);
    decrease(f.dash);
    decrease(f.melee_cd);
    if (has_power) {
      decrease(f.boost_cd);
      decrease(f.energy_delay);
      if (f.energy_delay == 0 && f.energy < f.capacity)
        f.energy = rounded(std::min(f.capacity, f.energy + f.recharge));
    }
    if (has_impact) {
      decrease(f.strain_delay);
      if (f.strain_delay == 0 && f.strain > 0)
        f.strain = rounded(std::max(0.0, f.strain - num(rules.at("impact"), "decay")));
      bool staggered = f.stagger > 0;
      decrease(f.stagger);
      if (f.stagger > 0) return;
      // The tick a stagger ends starts impact.immunity_ticks ticks (this one included) in which impact adds nothing.
      if (staggered && has_immunity) {
        f.strain = 0;
        f.stagger_immune = integer(rules.at("impact"), "immunity_ticks");
      }
    }
    bool charging = f.windup > 0;
    bool winding_melee = f.melee_windup > 0;
    decrease(f.windup);
    decrease(f.melee_windup);
    swing_now = winding_melee && f.melee_windup == 0;
    if (!charging && !winding_melee && o.aim.dot(o.aim) != 0) f.aim = rounded(o.aim);
    if (charging && f.windup == 0) fire(seat);
    if (first && !charging && !winding_melee) {
      if (has_melee && o.melee && f.melee_cd == 0 && spend(f, part(f, "melee"))) {
        f.melee_windup = integer(part(f, "melee"), "windup");
        swing_now = f.melee_windup == 0;
        event("melee_charge", J{{"seat", seat}, {"kind", f.loadout.at("melee")}});
      } else if (o.fire && f.weapon_cd == 0) {
        const J &weapon = part(f, "weapon");
        if (f.loadout.at("weapon").as_string() == "grenade") {
          if (o.target && legal_lob_target(f.position, *o.target, weapon) && spend(f, weapon)) {
            f.weapon_cd = integer(weapon, "cooldown");
            launch_lob(seat, "grenade", rounded(*o.target), weapon);
          }
        } else if (spend(f, weapon)) {
          f.windup = integer(weapon, "windup");
          if (f.windup == 0) fire(seat);
          else event("charge", J{{"seat", seat}});
        }
      }
    }
    if (has_power && first && o.boost && f.boost_cd == 0) {
      const J &booster = part(f, "booster");
      if (spend(f, booster)) {
        f.boost_cd = integer(booster, "cooldown");
        f.dash = integer(booster, "duration");
        event("dash", J{{"seat", seat}});
      }
    }
    if (!first || !o.activate || f.module_cd != 0) return;
    std::string kind = f.loadout.at("module").as_string();
    if (kind == "none") return;
    const J &module = part(f, "module");
    // A slow field needs a landing point in range, like the retired grenade; without one nothing starts.
    if (kind == "slowfield" && !(o.target && legal_lob_target(f.position, *o.target, module))) return;
    if (!spend(f, module)) return;
    f.module_cd = integer(module, "cooldown");
    if (kind == "hook" || kind == "missile") {
      spawn(seat, kind, module);
    } else if (kind == "slowfield") {
      launch_lob(seat, kind, rounded(*o.target), module);
    } else if (kind == "shield") {
      f.shield = integer(module, "duration");
      event("shield", J{{"seat", seat}});
    } else if (kind == "dash") {
      f.dash = integer(module, "duration");
      event("dash", J{{"seat", seat}});
    }
  }

  bool spend(Fighter &f, const J &spec) {
    if (!has_power) return true;
    double cost = num(spec, "energy");
    if (f.energy < cost) return false;
    f.energy = rounded(f.energy - cost);
    // max: a baton's longer recharge stop is not shortened by the victim spending energy.
    if (cost > 0) f.energy_delay = std::max(f.energy_delay, integer(part(f, "generator"), "delay"));
    return true;
  }

  bool legal_lob_target(Vec from, Vec target, const J &spec) const {
    Vec offset = target - from;
    double range = num(spec, "range");
    return std::abs(target.x) <= half_arena.x && std::abs(target.y) <= half_arena.y &&
           offset.dot(offset) <= range * range;
  }

  // A lobbed shot (grenade, slow field): it flies over cover and lands on `target` after flight_ticks. In `shots` it
  // sits at the landing point, its ttl the ticks left, so everyone sees where it will land.
  void launch_lob(int seat, const std::string &kind, Vec target, const J &spec) {
    auto &f = fighters[seat];
    int flight = integer(spec, "flight_ticks"), id = next_shot++;
    shots.push_back({target, {}, kind, id, seat, flight + 1});
    event("fire", J{{"seat", seat}, {"kind", kind}, {"id", id}, {"x", target.x}, {"y", target.y},
                    {"from_x", f.position.x}, {"from_y", f.position.y}, {"radius", spec.at("radius")},
                    {"impact_tick", tick_no + flight}});
  }

  void plant_field(const Shot &shot) {
    const J &spec = rules.at("parts").at("module").at("slowfield");
    int duration = integer(spec, "duration");
    fields.push_back({shot.position, shot.id, shot.owner, duration});
    event("field", J{{"seat", shot.owner}, {"id", shot.id}, {"x", shot.position.x}, {"y", shot.position.y},
                     {"radius", spec.at("radius")}, {"ttl", duration}});
  }

  // Enemies of a field's owner standing in it (centre within the radius) are slowed and lose hit points. Fields do
  // not stack: a mech in several takes one field's effect, the oldest. The slow then lasts linger_ticks after it
  // leaves; `slow` counts the slowed ticks left after this one (move() uses and lowers it).
  void apply_fields() {
    const J &spec = rules.at("parts").at("module").at("slowfield");
    double radius = num(spec, "radius");
    for (int i = 0; i < n; ++i) {
      auto &f = fighters[i];
      if (f.out) continue;
      for (const auto &field : fields) {
        Vec offset = f.position - field.position;
        if (team(field.owner) == team(i) || offset.dot(offset) > radius * radius) continue;
        f.slow = integer(spec, "linger_ticks") + 1;
        burn(i, num(spec, "damage_per_tick"), 1, field.owner);
        break;
      }
    }
    for (auto &field : fields) --field.ttl;
    fields.erase(std::remove_if(fields.begin(), fields.end(), [](const Field &f) { return f.ttl <= 0; }), fields.end());
  }

  // Outside the zone (by the mech's centre) a mech loses zone.damage_per_tick each tick.
  void apply_zone() {
    Vec z = zone_half(tick_no);
    double amount = num(rules.at("zone"), "damage_per_tick");
    for (int i = 0; i < n; ++i) {
      const auto &f = fighters[i];
      if (!f.out && (std::abs(f.position.x) > z.x || std::abs(f.position.y) > z.y)) burn(i, amount, 0, -1);
    }
  }

  // Damage over time: the barrier first, then hit points; no impact and no stagger bonus. source 0 = zone, 1 = field.
  void burn(int target, double amount, int source, int owner) {
    auto &victim = fighters[target];
    double absorbed = std::min(victim.barrier, amount);
    victim.barrier = rounded(victim.barrier - absorbed);
    double dealt = std::min(victim.hp, amount - absorbed);
    victim.hp = rounded(victim.hp - dealt);
    auto &sum = burns[target][source];
    sum.damage += dealt;
    sum.absorbed += absorbed;
    sum.owner = owner;
    if (victim.hp > 0) return;
    if (owner >= 0) {
      ++kills[owner];
      eliminate(target, "destroyed", owner);
    } else {
      eliminate(target, "zone");
    }
  }

  void flush_burns(int target) {
    for (int source = 0; source < 2; ++source) {
      auto &sum = burns[target][source];
      if (sum.damage > 0 || sum.absorbed > 0)
        event("burn", J{{"kind", source == 0 ? "zone" : "slowfield"}, {"target", target},
                        {"attacker", sum.owner < 0 ? J(nullptr) : J(sum.owner)}, {"damage", rounded(sum.damage)},
                        {"absorbed", rounded(sum.absorbed)}, {"x", fighters[target].position.x},
                        {"y", fighters[target].position.y}});
      sum = Burn{};
    }
  }

  void spawn_pickups() {
    for (std::size_t i = 0; i < pickups.size(); ++i) {
      auto &p = pickups[i];
      if (p.ready || p.next_tick < 0 || tick_no < p.next_tick) continue;
      p.ready = true;
      p.next_tick = -1;
      event("pickup_spawn", J{{"index", i}, {"kind", p.kind}, {"x", p.position.x}, {"y", p.position.y}});
    }
  }

  // After moving, a living mech touching a pack (centres within its radius plus pickups.radius) takes it; when two
  // touch it in the same tick the closer one does, ties in this tick's movement order.
  void collect_pickups(int start) {
    const J &settings = rules.at("pickups");
    for (std::size_t i = 0; i < pickups.size(); ++i) {
      auto &p = pickups[i];
      if (!p.ready) continue;
      int taker = -1;
      double best = 0;
      for (int k = 0; k < n; ++k) {
        int seat = (start + k) % n;
        const auto &f = fighters[seat];
        if (f.out) continue;
        Vec offset = f.position - p.position;
        double reach = f.radius + num(settings, "radius"), distance = offset.dot(offset);
        if (distance > reach * reach || (taker >= 0 && distance >= best)) continue;
        taker = seat;
        best = distance;
      }
      if (taker < 0) continue;
      auto &f = fighters[taker];
      double amount;
      if (p.kind == "repair") {
        amount = std::min(f.max_hp - f.hp, num(settings, "heal"));
        f.hp = rounded(f.hp + amount);
      } else {
        amount = rounded(num(settings, "barrier") - f.barrier);
        f.barrier = num(settings, "barrier");
      }
      p.ready = false;
      p.next_tick = scheduled(tick_no + integer(settings, "respawn_ticks"));
      event("pickup", J{{"seat", taker}, {"index", i}, {"kind", p.kind}, {"x", p.position.x}, {"y", p.position.y},
                        {"amount", amount}, {"next_tick", p.next_tick < 0 ? J(nullptr) : J(p.next_tick)}});
    }
  }

  bool cover_between(Vec from, Vec to) const {
    for (Rect wall : cover)
      if (rect_entry(from, to - from, wall, 0) < 1) return true;
    return false;
  }

  bool front_shield(const Fighter &target, Vec from) const {
    Vec offset = from - target.position;
    return target.shield > 0 && offset.dot(offset) > 0 &&
           direction(offset).dot(target.aim) >= num(part(target, "module"), "arc_cos");
  }

  void swing(int seat) {
    auto &attacker = fighters[seat];
    const J &spec = part(attacker, "melee");
    attacker.melee_cd = integer(spec, "cooldown");
    double range = num(spec, "range"), arc = num(spec, "arc_cos");
    std::string kind = attacker.loadout.at("melee").as_string();
    event("swing", J{{"seat", seat}, {"kind", kind}, {"x", attacker.position.x}, {"y", attacker.position.y},
                     {"dx", attacker.aim.x}, {"dy", attacker.aim.y}, {"radius", range}, {"arc_cos", arc}});
    for (int target = 0; target < n; ++target) {
      const auto &victim = fighters[target];
      if (victim.out || team(seat) == team(target)) continue;
      Vec offset = victim.position - attacker.position;
      if (offset.dot(offset) > range * range || direction(offset).dot(attacker.aim) < arc ||
          cover_between(attacker.position, victim.position)) continue;
      J fields{{"x", victim.position.x}, {"y", victim.position.y}, {"kind", kind},
               {"attacker", seat}, {"target", target}};
      if (!spec.at("pierce_shield").as_bool() && front_shield(victim, attacker.position)) {
        event("block", fields);
        continue;
      }
      // A baton drains the target's energy and stops its recharge for drain_ticks.
      double drained = has_power && spec.contains("drain") ? std::min(victim.energy, num(spec, "drain")) : 0;
      if (spec.contains("drain")) fields["drained"] = drained;
      // A pilebunker's stagger_multiplier replaces impact.damage_multiplier against a staggered target.
      double multiplier = spec.contains("stagger_multiplier") ? num(spec, "stagger_multiplier") : -1;
      damage(seat, target, num(spec, "damage"), num(spec, "impact"), fields, multiplier);
      auto &hit = fighters[target];
      if (has_power && spec.contains("drain") && !hit.out) {
        hit.energy = rounded(hit.energy - drained);
        hit.energy_delay = std::max(hit.energy_delay, integer(spec, "drain_ticks"));
      }
    }
  }

  void explode(Shot &shot) {
    const J &spec = part(fighters[shot.owner], "weapon");
    double radius = num(spec, "radius");
    event("blast", J{{"seat", shot.owner}, {"kind", "grenade"}, {"x", shot.position.x},
                     {"y", shot.position.y}, {"radius", radius}});
    for (int target = 0; target < n; ++target) {
      const auto &victim = fighters[target];
      if (victim.out || team(shot.owner) == team(target)) continue;
      Vec offset = victim.position - shot.position;
      double distance = std::sqrt(offset.dot(offset));
      if (distance > radius || cover_between(shot.position, victim.position)) continue;
      double fraction = 1 - distance / radius;
      J fields{{"x", victim.position.x}, {"y", victim.position.y}, {"kind", "grenade"},
               {"attacker", shot.owner}, {"target", target}};
      if (front_shield(victim, shot.position)) event("block", fields);
      else damage(shot.owner, target,
                  num(spec, "edge_damage") + fraction * (num(spec, "damage") - num(spec, "edge_damage")),
                  num(spec, "edge_impact") + fraction * (num(spec, "impact") - num(spec, "edge_impact")), fields);
    }
  }

  void fire(int seat) {
    auto &f = fighters[seat];
    const J &weapon = part(f, "weapon");
    f.weapon_cd = integer(weapon, "cooldown");
    auto kind = f.loadout.at("weapon").as_string();
    if (kind == "laser") {
      beams[seat] = true;   // resolved after this tick's movement, with the melee swings (tick())
    } else if (kind == "shotgun") {
      const Vec center = f.aim;
      const Vec sideways{-center.y, center.x};
      for (const J &offset : weapon.at("spread").as_array()) {
        f.aim = direction(center + sideways * offset.as_double());
        spawn(seat, kind, weapon);
      }
      f.aim = center;
    } else {
      spawn(seat, kind, weapon);
    }
  }

  // The laser: in the tick its windup ends, after everyone has moved (like a melee swing, so no seat acts first), a beam
  // `width` wide along the locked aim and `range` long hits the first thing in its way: cover, an enemy's front shield,
  // or an enemy. Teammates do not stop it.
  void beam(int seat, const J &spec) {
    const auto &f = fighters[seat];
    Vec start = f.position, delta = f.aim * num(spec, "range");
    Contact contact = first_contact(start, delta, num(spec, "width") / 2, seat);
    double reach = std::min({1.0, contact.entry, arena_exit(start, delta)});
    Vec end = rounded(start + delta * reach);
    event("fire", J{{"seat", seat}, {"kind", "laser"}, {"x", start.x}, {"y", start.y}, {"to_x", end.x}, {"to_y", end.y}});
    if (contact.entry <= 1) resolve(contact, "laser", seat, spec, end);
  }

  // The fraction of `delta` from `start` that stays inside the arena.
  double arena_exit(Vec start, Vec delta) const {
    double t = 1;
    if (delta.x != 0) t = std::min(t, ((delta.x > 0 ? half_arena.x : -half_arena.x) - start.x) / delta.x);
    if (delta.y != 0) t = std::min(t, ((delta.y > 0 ? half_arena.y : -half_arena.y) - start.y) / delta.y);
    return std::max(0.0, t);
  }

  Contact first_contact(Vec start, Vec delta, double radius, int owner) const {
    Contact contact;
    for (Rect r : cover) contact.entry = std::min(contact.entry, rect_entry(start, delta, r, radius));
    for (int i = 0; i < n; ++i) {
      const auto &f = fighters[i];
      if (f.out || team(i) == team(owner)) continue;
      double impact = circle_entry(start, delta, f.position, radius + f.radius);
      bool on_shield = false;
      if (f.shield > 0) {
        const J &shield = part(f, "module");
        double shield_radius = num(shield, "range") + radius;
        double shield_t = circle_entry(start, delta, f.position, shield_radius);
        Vec intercept = start + delta * shield_t;
        if (shield_t <= impact && shield_t <= 1 &&
            (intercept - f.position).dot(f.aim) >= shield_radius * num(shield, "arc_cos")) {
          impact = shield_t;
          on_shield = true;
        }
      }
      if (impact < contact.entry) {
        contact.entry = impact;
        contact.target = i;
        contact.blocked = on_shield;
      }
    }
    return contact;
  }

  void resolve(const Contact &contact, const std::string &kind, int owner, const J &spec, Vec point) {
    J fields{{"x", point.x}, {"y", point.y}, {"kind", kind}};
    if (contact.target < 0) {
      event("cover", fields);
      return;
    }
    fields["attacker"] = owner;
    fields["target"] = contact.target;
    if (contact.blocked) {
      event("block", fields);
    } else if (kind == "hook") {
      fighters[contact.target].pulled_by = owner;
      fighters[contact.target].pull_ticks = integer(spec, "pull_ticks");
      event("hook", fields);
    } else {
      damage(owner, contact.target, num(spec, "damage"), has_impact ? num(spec, "impact") : 0, fields);
    }
  }

  void spawn(int seat, const std::string &kind, const J &spec) {
    const auto &f = fighters[seat];
    shots.push_back({f.position, rounded(f.aim * num(spec, "speed")), kind, next_shot++, seat, integer(spec, "ttl")});
    event("fire", J{{"seat", seat}, {"kind", kind}, {"id", shots.back().id}});
  }

  void move(int seat, Vec direction_input) {
    auto &f = fighters[seat];
    Vec desired = direction_input * f.speed;
    // An enemy slow field lowers the base speed only: a dash, a lance lunge and a hook pull keep theirs.
    if (f.slow > 0) desired = desired * num(rules.at("parts").at("module").at("slowfield"), "speed_multiplier");
    decrease(f.slow);
    if (has_impact && f.windup > 0) desired = desired * num(part(f, "chassis"), "charge_move");
    if (f.stagger > 0) desired = {};
    if (f.dash > 0)
      desired = direction(direction_input.dot(direction_input) == 0 ? f.aim : direction_input) *
                num(part(f, has_power ? "booster" : "module"), "speed");
    // A lance lunges along its locked aim for its whole windup, instead of walking or dashing; cover and mechs stop it.
    if (has_melee && f.melee_windup > 0 && part(f, "melee").contains("lunge_speed"))
      desired = f.aim * num(part(f, "melee"), "lunge_speed");
    if (f.pull_ticks > 0 && !fighters[f.pulled_by].out) {
      const auto &source = fighters[f.pulled_by];
      double speed = num(part(source, "module"), "pull_speed");
      Vec difference = source.position - f.position;
      desired = difference.dot(difference) <= speed * speed ? difference : direction(difference) * speed;
    }
    decrease(f.pull_ticks);
    if (f.pull_ticks == 0) f.pulled_by = -1;
    Vec old = f.position;
    move_axis(seat, {desired.x, 0});
    move_axis(seat, {0, desired.y});
    f.velocity = rounded(f.position - old);
  }

  void move_axis(int seat, Vec delta) {
    auto &f = fighters[seat];
    Vec target = f.position + delta;
    target.x = std::clamp(target.x, -half_arena.x + f.radius, half_arena.x - f.radius);
    target.y = std::clamp(target.y, -half_arena.y + f.radius, half_arena.y - f.radius);
    delta = target - f.position;
    double travel = std::max(std::abs(delta.x), std::abs(delta.y));
    if (travel == 0) return;
    double collision = 2;
    for (Rect r : cover) collision = std::min(collision, rect_entry(f.position, delta, r, f.radius));
    for (int i = 0; i < n; ++i) {
      if (i == seat || fighters[i].out) continue;
      const auto &other = fighters[i];
      collision = std::min(collision, circle_entry(f.position, delta, other.position, f.radius + other.radius));
    }
    // Leave clearance so rounding cannot put a moving mech inside a solid.
    double fraction = collision <= 1 ? std::max(0.0, collision - 1 / (factor * travel)) : 1;
    f.position = rounded(f.position + delta * fraction);
  }

  void move_shot(Shot &s) {
    if (s.kind == "grenade" || s.kind == "slowfield") {
      if (--s.ttl == 0) {
        if (s.kind == "grenade") explode(s);
        else plant_field(s);
      }
      return;
    }
    const char *category = (s.kind == "hook" || s.kind == "missile") ? "module" : "weapon";
    const J &spec = part(fighters[s.owner], category);
    if (s.kind == "missile") guide_missile(s, spec);
    Contact contact = first_contact(s.position, s.velocity, num(spec, "radius"), s.owner);
    if (contact.entry <= 1) {
      resolve(contact, s.kind, s.owner, spec, rounded(s.position + s.velocity * contact.entry));
      s.ttl = 0;
      return;
    }
    s.position = rounded(s.position + s.velocity);
    if (std::abs(s.position.x) > half_arena.x || std::abs(s.position.y) > half_arena.y) s.ttl = 0;
    else --s.ttl;
  }

  void damage(int attacker, int target, double amount, double impact, J &fields, double stagger_multiplier = -1) {
    auto &victim = fighters[target];
    if (victim.stagger > 0)
      amount *= stagger_multiplier > 0 ? stagger_multiplier : num(rules.at("impact"), "damage_multiplier");
    // A shield pack's barrier takes the damage first; impact still builds up in full.
    double absorbed = std::min(victim.barrier, amount);
    if (absorbed > 0) {
      victim.barrier = rounded(victim.barrier - absorbed);
      amount -= absorbed;
      fields["absorbed"] = absorbed;
    }
    double dealt = std::min(victim.hp, amount);
    victim.hp = rounded(victim.hp - dealt);
    fields["damage"] = dealt;
    flush_burns(target);    // damage over time taken earlier in this step comes before this hit
    fields["skill"] = fields.at("kind");
    event("hit", fields);
    if (victim.hp == 0) {
      ++kills[attacker];
      eliminate(target, "destroyed", attacker);
    } else if (has_impact && victim.stagger == 0 && victim.stagger_immune == 0) {
      victim.strain = rounded(victim.strain + impact);
      victim.strain_delay = integer(rules.at("impact"), "decay_delay");
      if (victim.strain >= victim.stability) {
        victim.strain = 0;
        victim.stagger = integer(rules.at("impact"), "stagger_ticks");
        victim.windup = victim.melee_windup = victim.dash = victim.shield = 0;
        event("stagger", fields);
      }
    }
  }

  void guide_missile(Shot &s, const J &spec) const {
    double best = num(spec, "lock_range");
    best *= best;
    const Fighter *target = nullptr;
    for (int i = 0; i < n; ++i) {
      const auto &f = fighters[i];
      Vec offset = f.position - s.position;
      double distance = offset.dot(offset);
      if (!f.out && team(i) != team(s.owner) && distance < best && offset.dot(s.velocity) > 0) {
        best = distance;
        target = &f;
      }
    }
    if (!target) return;
    double steer = num(spec, "steer");
    Vec heading = direction(s.velocity) * (1 - steer) + direction(target->position - s.position) * steer;
    s.velocity = rounded(direction(heading) * num(spec, "speed"));
  }

  void eliminate(int seat, const char *reason, int attacker = -1) {
    auto &f = fighters.at(seat);
    if (f.out) return;
    flush_burns(seat);      // the damage over time it took this step comes before its `out` event
    f.out = true;
    f.hp = 0;
    f.velocity = {};
    out_turn[seat] = turn;
    out_tick[seat] = tick_no;
    out_reason[seat] = reason;
    event("out", J{{"seat", seat}, {"reason", reason}, {"attacker", attacker < 0 ? J(nullptr) : J(attacker)}});
  }

  void update_done() {
    done = (fighters[0].out && fighters[1].out) || (fighters[2].out && fighters[3].out);
  }
};
}  // namespace mech
