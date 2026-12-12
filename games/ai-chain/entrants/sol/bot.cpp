#include <array>
#include <cmath>
#include <ctime>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <utility>
#include <vector>

#include "engine.hpp"

namespace {
using namespace chain;
using Json = chain_json::Value;

constexpr int max_players = 4;
constexpr double pi = 3.14159265358979323846;

Vec2 unit(Vec2 v) { return normalize(v, {}); }
Vec2 lateral(Vec2 v) { return {-v.y, v.x}; }

Vec2 limit(Vec2 v, double bound = 1.0) {
    const double squared = len2(v);
    return squared > bound * bound ? v * (bound / std::sqrt(squared)) : v;
}

Vec2 rotate(Vec2 v, double a) {
    return v * std::cos(a) + lateral(v) * std::sin(a);
}

double positive(double x) { return std::max(0.0, x); }
double squared(double x) { return x * x; }

const Json::Array& elements(const Json& value, const char* field) {
    static const Json::Array empty;
    const auto* p = value.find(field);
    return p && p->is_array() ? p->arr_val : empty;
}

Vec2 pair_at(const Json& v, const char* x, const char* y) {
    return {v.get_number(x), v.get_number(y)};
}

Platform read_platform(const Json& value, const char* default_role) {
    return {value.get_string("kind", "circle"), value.get_string("role", default_role),
            value.get_number("x"), value.get_number("y"), value.get_number("r"),
            value.get_number("hx"), value.get_number("hy"),
            value.get_number("ux", 1.0), value.get_number("uy", 0.0)};
}

Engine read_world(const Json& obs, const Rules& rules, uint64_t seed) {
    Engine world;
    world.rules = rules;
    world.seed = seed;
    world.tick = static_cast<int>(obs.get_int("tick"));
    world.arena_radius = obs.get_number("arena_radius", rules.initial_radius);

    for (const auto& item : elements(obs, "platforms"))
        world.platforms.push_back(read_platform(item, "island"));
    for (const auto& item : elements(obs, "pits"))
        world.pits.push_back(read_platform(item, "pit"));
    for (const auto& item : elements(obs, "pillars"))
        world.pillars.push_back({item.get_number("x"), item.get_number("y"), item.get_number("r")});
    for (const auto& item : elements(obs, "walls"))
        world.walls.push_back({item.get_number("x1"), item.get_number("y1"), item.get_number("x2"),
                               item.get_number("y2"), item.get_number("r")});

    const auto& players = elements(obs, "players");
    world.players.resize(std::min<size_t>(players.size(), max_players));
    for (auto& p : world.players) p.alive = false;
    for (const auto& item : players) {
        const auto i = item.get_int("seat", -1);
        if (i < 0 || i >= static_cast<int>(world.players.size())) continue;
        auto& p = world.players[i];
        p.seat = static_cast<int>(i);
        p.team = static_cast<int>(item.get_int("team", i));
        p.alive = item.get_bool("alive", true);
        p.pos = pair_at(item, "x", "y");
        p.vel = pair_at(item, "vx", "vy");
        p.hp = item.get_number("hp", 100.0);
        p.stamina = item.get_number("stamina", 100.0);
        p.stance = item.get_number("stance", 0.5);
        p.slipping = item.get_bool("slipping");
        p.slip_timer = p.slipping ? 5 : 0;
    }
    for (const auto& item : elements(obs, "balls")) {
        const auto i = item.get_int("owner_seat", -1);
        if (i < 0 || i >= static_cast<int>(world.players.size()) ||
            !world.players[i].alive || !item.get_bool("alive", true)) continue;
        auto& p = world.players[i];
        p.ball_pos = pair_at(item, "x", "y");
        p.ball_vel = pair_at(item, "vx", "vy");
        p.ball_z = item.get_number("z", 0.65);
        p.ball_vz = item.get_number("vz");
        p.embed_state = item.get_string("embed", "air");
        p.extract_progress = item.get_number("extract");
        for (const auto& w : elements(item, "wrap"))
            if (w.is_array() && w.arr_val.size() >= 2)
                p.chain_wrap.push_back({w.arr_val[0].num_val, w.arr_val[1].num_val});
    }
    auto n = world.players.size();
    world.hit_cooldowns.assign(n, std::vector<int>(n, 0));
    return world;
}

double solid_margin(const Engine& e, Vec2 p, double radius) {
    double gap = 100.0;
    for (const auto& c : e.pillars)
        gap = std::min(gap, length(p - Vec2{c.x, c.y}) - c.r - radius);
    for (const auto& w : e.walls)
        gap = std::min(gap, length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) - w.r - radius);
    return gap;
}

struct NearSolid {
    double gap = 100.0;
    Vec2 away;
};

NearSolid nearest_solid(const Engine& e, Vec2 p) {
    NearSolid nearest;
    auto compare = [&](Vec2 center, double radius) {
        const double distance = length(p - center);
        const double gap = distance - radius - e.rules.player_radius;
        if (gap < nearest.gap) nearest = {gap, unit(p - center)};
    };
    for (const auto& c : e.pillars) compare({c.x, c.y}, c.r);
    for (const auto& w : e.walls)
        compare(closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2}), w.r);
    return nearest;
}

bool solid_between(const Engine& e, Vec2 a, Vec2 b, double radius) {
    for (const auto& c : e.pillars) {
        Vec2 p{c.x, c.y};
        if (len2(p - closest_on_segment(p, a, b)) < squared(c.r + radius)) return true;
    }
    for (const auto& w : e.walls)
        if (segment_segment_dist(a, b, {w.x1, w.y1}, {w.x2, w.y2}) < w.r + radius) return true;
    return false;
}

bool traversable(const Engine& e, Vec2 a, Vec2 b, double pad) {
    if (solid_between(e, a, b, e.rules.player_radius + pad * 0.6)) return false;
    const auto steps = static_cast<int>(length(b - a) * 3.6) + 1;
    for (int i = 1; i <= steps; ++i)
        if (e.ground_margin(a + (b - a) * (static_cast<double>(i) / steps)) < pad) return false;
    return true;
}

class Navigation {
    static constexpr int half = 40;
    static constexpr int width = 2 * half + 1;
    static constexpr int count = width * width;
    static constexpr double cell = 0.4;
    std::array<float, count> margin_{};
    std::array<float, count> wall_{};
    std::array<float, count> dist_{};
    size_t obstacle_count_ = std::numeric_limits<size_t>::max();

    static int index(int x, int y) { return y * width + x; }
    static Vec2 point(int i) {
        return {(i % width - half) * cell, (i / width - half) * cell};
    }

    static int coordinate(double v) {
        return std::max(0, std::min(width - 1, static_cast<int>(std::lround(v / cell)) + half));
    }

    void update(const Engine& e) {
        const size_t obstacle_count = e.pillars.size() + e.walls.size();
        if (obstacle_count_ == obstacle_count) return;
        obstacle_count_ = obstacle_count;
        Engine terrain = e;
        terrain.arena_radius = std::max(e.rules.initial_radius, e.arena_radius);
        for (int i = 0; i < count; ++i) {
            Vec2 p = point(i);
            margin_[i] = static_cast<float>(terrain.ground_margin(p));
            wall_[i] = static_cast<float>(solid_margin(terrain, p, e.rules.player_radius));
        }

        dist_.fill(1e6f);
        using Node = std::pair<float, int>;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
        const int center = index(half, half);
        dist_[center] = 0.0f;
        open.emplace(0.0f, center);
        while (!open.empty()) {
            auto [cost, i] = open.top();
            open.pop();
            if (cost != dist_[i]) continue;
            const int x = i % width;
            const int y = i / width;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if ((!dx && !dy) || x + dx < 0 || x + dx >= width ||
                        y + dy < 0 || y + dy >= width) continue;
                    const int j = index(x + dx, y + dy);
                    if (margin_[j] < 0.08f || wall_[j] < 0.015f) continue;
                    if ((dx && dy) || std::min(margin_[i], margin_[j]) < 0.3f ||
                        std::min(wall_[i], wall_[j]) < 0.22f) {
                        Vec2 midway = (point(i) + point(j)) * 0.5;
                        if (terrain.ground_margin(midway) < 0.07 ||
                            solid_margin(terrain, midway, e.rules.player_radius) < 0.015) continue;
                    }
                    const double edge = positive(0.95 - margin_[j]);
                    const double obstacle = positive(0.32 - wall_[j]);
                    const double step = (dx && dy) ? 0.565685425 : cell;
                    const float next = static_cast<float>(cost + step * (1.0 + 1.4 * edge * edge + 1.4 * obstacle));
                    if (next >= dist_[j]) continue;
                    dist_[j] = next;
                    open.emplace(next, j);
                }
            }
        }
    }

public:
    Vec2 waypoint(const Engine& e, Vec2 pos, Vec2 goal) {
        if (length(pos - goal) < 0.65 || traversable(e, pos, goal, 0.30))
            return goal;
        update(e);
        const int cx = coordinate(pos.x), cy = coordinate(pos.y);
        Vec2 best = pos;
        double best_cost = 1e6;
        for (int y = std::max(0, cy - 6); y <= std::min(width - 1, cy + 6); ++y) {
            for (int x = std::max(0, cx - 6); x <= std::min(width - 1, cx + 6); ++x) {
                const int i = index(x, y);
                if (dist_[i] > 99999.0) continue;
                Vec2 p = point(i);
                const double margin = std::min<double>(margin_[i], e.arena_radius - length(p));
                if (margin < 0.12 || len2(p - pos) > 6.25) continue;
                const double cost = dist_[i] + 0.46 * length(p - pos) + 1.35 * positive(0.65 - margin);
                if (cost >= best_cost || !traversable(e, pos, p, 0.06)) continue;
                best = p;
                best_cost = cost;
            }
        }
        if (best_cost < 99999.0 && length(best - pos) > 0.16) return best;

        // A character touching an obstacle may need to leave its collision radius first.
        for (int i = 0; i < 24; ++i) {
            Vec2 p = pos + rotate({0.77, 0.0}, i * pi / 12.0);
            const double wall = solid_margin(e, p, e.rules.player_radius);
            const double ground = e.ground_margin(p);
            if (wall < 0.03 || ground < 0.1 || e.ground_margin((pos + p) * 0.5) < 0.04) continue;
            const double cost = length(p) + 1.4 * positive(0.85 - ground) + 1.4 * positive(0.25 - wall);
            if (cost < best_cost || len2(best - pos) < 1e-8) {
                best = p;
                best_cost = cost;
            }
        }
        return best;
    }
};

enum class Tool { Rest, Reel, Strike, WaitStrike, Sweep, Boost, Heavy, Windup, Backswing, Sidestroke, Shield, Intercept, Recoil, Charge };
enum class Opponents { Observed, Attack, Evade, Block, Momentum };
enum class Move { Route, Direction, Follow, Brake };

struct Plan {
    Tool tool = Tool::Rest;
    Move move = Move::Route;
    Vec2 parameter;
    double stance = 1.0;
    double power = 0.0;
    double offset = 0.0;
    int target = -1;
    int delay = 0; // Setup before a strike, or duration of a recoil burst.
    int stop = 0;  // Optional tick to stop driving the ball.
};

struct Motion {
    Vec2 move;
    Vec2 whip;
    double reel = 0.0;
    double confidence = 0.0;
    double stance = 0.5;
    int target = -1;
};

double stance_next(const Rules& r, double current, double target) {
    const double change = r.stance_change_rate_per_sec / r.tick_hz;
    return current + clamp_val(target - current, -change, change);
}

Vec2 reel_direction(const PlayerState& p) {
    return unit((p.chain_wrap.empty() ? p.ball_pos : p.chain_wrap.front()) - p.pos);
}

double chain_distance(const Rules& r, const PlayerState& p) {
    double distance = 0.0;
    Vec2 from = p.pos;
    for (auto wrap : p.chain_wrap) {
        distance += length(wrap - from);
        from = wrap;
    }
    return std::hypot(distance + length(p.ball_pos - from), p.ball_z - r.ball_hand_z);
}

Vec2 seek(const Engine& e, const PlayerState& p, Vec2 goal, double stance) {
    const double next = stance_next(e.rules, p.stance, stance);
    const double drag = p.slipping ? e.rules.slip_drag : lerp(e.rules.ground_drag_light, e.rules.ground_drag_braced, next);
    const Vec2 error = goal - p.pos;
    const double speed = p.slipping ? 3.5 : lerp(6.6, 2.25, next);
    const Vec2 desired = limit(error * 7.0, speed);
    const double accel = p.slipping ? 15.6 : lerp(e.rules.move_accel_light, e.rules.move_accel_braced, next);
    return limit((desired * (drag + 5.0) - p.vel * 5.0) / accel);
}

Vec2 strike_aim(const PlayerState& own, Vec2 target, Vec2 target_vel, double offset, double lead) {
    Vec2 delta = target - own.ball_pos;
    double dist = length(delta);
    Vec2 ray = normalize(delta, normalize(target - own.pos));
    double forward = dot(own.ball_vel - target_vel, ray);
    double flight = clamp_val(0.035 + (dist - 0.9) / (9.5 + 0.65 * positive(forward)), 0.055, 0.34);
    const Vec2 side = lateral(ray);
    Vec2 aim = ray * (std::max(1.0, dist) + 0.65 * std::min(5.0, positive(-forward)) * flight);
    aim += side * (offset + dot(target_vel * lead - own.ball_vel, side) * (flight * 1.85));
    return unit(aim);
}

class Bot {
    Rules rules_;
    uint64_t seed_ = 0;
    int seat_ = 0;
    int previous_tick_ = -2;
    std::clock_t deadline_ = 0;
    std::clock_t rollout_deadline_ = 0;
    Engine previous_;
    std::array<Motion, max_players> motion_{};
    Action last_action_;
    Navigation navigation_;
    bool has_plan_ = false;
    Plan previous_plan_;
    Vec2 goal_;
    bool quiet_ = false;
    int nearest_ = -1;
    double foe_distance_ = 100.0;
    int primary_threat_ = -1;
    bool standoff_ = false;
    bool center_control_ = false;
    bool center_press_ = false;
    bool under_pressure_ = false;
    NearSolid near_solid_;


    static bool enemy(const PlayerState& a, const PlayerState& b) {
        return b.alive && a.team != b.team;
    }

    void track(Engine& e) {
        if (e.tick != previous_tick_ + 1 || previous_.players.size() != e.players.size()) return;
        const double dt = 1.0 / rules_.tick_hz;
        const double p_mass = rules_.player_mass + 0.5 * rules_.chain_mass;
        const double b_mass = rules_.ball_mass + 0.5 * rules_.chain_mass;
        const double ball_impulse = rules_.whip_max_impulse * dt / b_mass;
        const double reel_impulse = rules_.reel_max_impulse * dt / b_mass;
        const size_t n = e.players.size();
        // One replay gives a good starting estimate of hidden timers and contact history.
        Engine predicted = previous_;
        std::vector<Action> actions(n);
        for (size_t i = 0; i < n; ++i) {
            actions[i] = static_cast<int>(i) == seat_ ? last_action_ :
                opponent_action(previous_, static_cast<int>(i), 0, Opponents::Observed);
        }
        predicted.step(actions);
        for (size_t i = 0; i < n; ++i) {
            auto& p = e.players[i];
            const auto& q = previous_.players[i];
            p.last_attacker = q.last_attacker;
            p.last_hit_tick = q.last_hit_tick;
            p.last_hit_cause = q.last_hit_cause;
            p.last_toucher = q.last_toucher;
            p.last_touch_tick = q.last_touch_tick;
            for (size_t j = 0; j < n; ++j)
                e.hit_cooldowns[i][j] = std::max(0, previous_.hit_cooldowns[i][j] - 1);

            if (!p.alive || !q.alive) continue;
            if (p.slipping) {
                p.slip_timer = std::max(2, q.slip_timer - 1);
                if (!q.slipping) p.slip_timer = 6;
                if (p.hp < q.hp - 0.1) p.slip_timer = 8;
                if (length(p.vel - q.vel) > 3.8) p.slip_timer = std::max(5, p.slip_timer);
                const auto& replay = predicted.players[i];
                if (replay.slipping && len2(replay.pos - p.pos) < 0.015 &&
                    len2(replay.vel - p.vel) < 0.30 && std::abs(replay.hp - p.hp) < 0.25)
                    p.slip_timer = replay.slip_timer;
                if (q.slipping && p.slip_timer == 2 && length(p.vel - q.vel) < 0.9)
                    p.slip_timer = 1;
            }

            // Attribute recent contacts using the observed swept segments.
            double nearest_contact = 1.87;
            int actor = -1;
            for (size_t j = 0; j < n; ++j) {
                const auto& old_foe = previous_.players[j];
                if (!enemy(p, old_foe) || old_foe.embed_state != "air" || old_foe.ball_z < -0.75) continue;
                const double gap = length(closest_on_segment({}, old_foe.ball_pos - q.pos,
                                                             e.players[j].ball_pos - p.pos));
                if (gap < nearest_contact) {
                    nearest_contact = gap;
                    actor = static_cast<int>(j);
                }
            }
            if (actor >= 0) {
                const auto& ball = previous_.players[actor];
                const Vec2 close = unit(q.pos - ball.ball_pos);
                const double hit_speed = dot(ball.ball_vel - q.vel, close);
                if (hit_speed > 0.65 || p.hp < q.hp - 0.12) {
                    p.last_toucher = actor;
                    p.last_touch_tick = e.tick;
                }
                if (p.hp < q.hp - 0.12) {
                    p.last_attacker = actor;
                    p.last_hit_tick = e.tick;
                    p.last_hit_cause = "ball_ko";
                    e.hit_cooldowns[actor][i] = rules_.hit_cooldown_ticks;
                }
            }

            if (static_cast<int>(i) == seat_) continue;
            Motion& estimate = motion_[i];
            estimate.stance = clamp_val(p.stance + 2.4 * (p.stance - q.stance), 0.0, 1.0);
            const double ball_drag = p.ball_z < 0.05 && p.ball_z > -0.3 ? rules_.ball_ground_drag : rules_.ball_air_drag;
            const double drag = p.slipping ? rules_.slip_drag : lerp(rules_.ground_drag_light, rules_.ground_drag_braced, p.stance);
            const double accel = p.slipping ? 15.6 : lerp(rules_.move_accel_light, rules_.move_accel_braced, p.stance);
            const double b_damp = std::pow(1.0 - ball_drag * dt / rules_.physics_substeps, rules_.physics_substeps);
            const double p_damp = std::pow(1.0 - drag * dt / rules_.physics_substeps, rules_.physics_substeps);
            const Vec2 delta_ball = p.ball_vel / b_damp - q.ball_vel;
            const Vec2 pull = p.embed_state == "air" ? delta_ball * (-b_mass / p_mass) : Vec2{};
            const bool clear = p.hp >= q.hp - 0.01 && length(p.vel - q.vel) < 5.5;
            if (clear) {
                Vec2 sample = (p.vel / p_damp - q.vel - pull) / (accel * dt);
                if (len2(sample) > 2.6) sample = limit(p.vel / 2.4);
                estimate.move = estimate.move * 0.28 + limit(sample) * 0.72;
            } else {
                estimate.move = estimate.move * 0.7;
            }

            const bool free_ball = p.embed_state == "air" && q.embed_state == "air" &&
                chain_distance(rules_, p) < rules_.chain_length - 0.18 &&
                solid_margin(e, p.ball_pos, rules_.ball_radius) > 0.09 &&
                solid_margin(e, q.ball_pos, rules_.ball_radius) > 0.07 &&
                length(delta_ball) < ball_impulse + reel_impulse + 0.3;
            const double spent = q.stamina - p.stamina;
            if (free_ball && spent > 0.06) {
                const Vec2 from = q.chain_wrap.empty() ? q.pos : q.chain_wrap.back();
                const Vec2 dir = unit(from - q.ball_pos);
                double best_error = 1e6;
                Motion sample;
                for (int power = 0; power <= 10; ++power) {
                    const double reel = 0.1 * power;
                    const Vec2 whip = (delta_ball - dir * (reel_impulse * reel)) / ball_impulse;
                    const double whip_cost = rules_.whip_stamina_cost_per_sec * dt * length(whip);
                    const double cost = whip_cost + rules_.reel_stamina_cost_per_sec * dt * reel;
                    const double lift_scale = clamp_val((rules_.ball_max_z - q.ball_z) / 0.45, 0.0, 1.0);
                    const double swing = std::min(0.62 * rules_.gravity, 0.038 * len2(p.ball_vel));
                    const double expected_vz = q.ball_vz + (swing - rules_.gravity +
                       length(whip) * rules_.whip_lift_accel * lift_scale) * dt +
                       reel * reel_impulse * (rules_.ball_hand_z - q.ball_z) /
                           std::max(0.3, chain_distance(rules_, q));
                    const double vertical_error = (p.ball_z > 0.08 && p.ball_z < rules_.ball_max_z - 0.24)
                        ? 0.35 * squared(p.ball_vz - expected_vz) : 0.0;
                    const double error = squared(cost - spent) + 12.0 * squared(positive(length(whip) - 1.0))
                        + vertical_error + 0.03 * reel;
                    if (error < best_error) {
                        best_error = error;
                        sample.whip = limit(whip);
                        sample.reel = reel;
                    }
                }
                const double weight = best_error < 0.30 ? 0.78 : 0.42;
                estimate.whip = estimate.whip * (1.0 - weight) + sample.whip * weight;
                estimate.reel = lerp(estimate.reel, sample.reel, weight);
                estimate.confidence = lerp(estimate.confidence, 1.0, weight);
            } else {
                const double decay = spent <= 0.06 ? 0.22 : 0.64;
                estimate.whip = estimate.whip * decay;
                estimate.reel *= decay;
                estimate.confidence *= decay;
            }
            if (spent > 0.2 && length(estimate.whip) < 0.25 && length(p.ball_vel) > 5.0)
                estimate.confidence = std::max(0.28, estimate.confidence);
            estimate.target = -1;
            double target_score = 0.34;
            if (length(estimate.whip) > 0.28) {
                for (const auto& foe : e.players) {
                    if (!enemy(p, foe)) continue;
                    const Vec2 delta = foe.pos - p.ball_pos;
                    if (len2(delta) > 95.0 || len2(foe.pos - p.pos) > 85.0) continue;
                    const double align = dot(unit(estimate.whip), unit(delta)) - 0.025 * length(delta);
                    if (align > target_score) {
                        target_score = align;
                        estimate.target = foe.seat;
                    }
                }
            }
        }
    }

    void set_goal(const Engine& e) {
        const auto& own = e.players[seat_];
        nearest_ = -1;
        foe_distance_ = 100.0;
        for (const auto& foe : e.players) {
            if (!enemy(own, foe)) continue;
            const double d = length(own.pos - foe.pos);
            if (d < foe_distance_) {
                foe_distance_ = d;
                nearest_ = foe.seat;
            }
        }
        primary_threat_ = -1;
        double threat = 0.0;
        for (const auto& foe : e.players) {
            if (!enemy(own, foe) || foe.ball_z < -0.55 || foe.embed_state != "air") continue;
            const Vec2 delta = own.pos - foe.ball_pos;
            const double range = length(delta);
            const double speed = dot(foe.ball_vel - own.vel, unit(delta));
            const double danger = 12.0 - range + 0.27 * positive(speed) -
                0.30 * length(foe.pos - own.pos) + (motion_[foe.seat].target == seat_ ? 1.5 : 0.0);
            if (danger > threat) {
                primary_threat_ = foe.seat;
                threat = danger;
            }
        }
        quiet_ = foe_distance_ > 9.0 && threat < 1.8;
        near_solid_ = nearest_solid(e, own.pos);
        int incoming = -1;
        const double immediate = exposure(e, &incoming);
        const double alert = own.hp < 24.0 ? 2.9 : 4.9;
        if (incoming >= 0 && immediate > 0.7 * alert) primary_threat_ = incoming;
        under_pressure_ = immediate > alert ||
            (primary_threat_ >= 0 && near_solid_.gap < 0.87 &&
             len2(e.players[primary_threat_].ball_pos - own.pos) < 36.0);
        const PlayerState* foe = nearest_ < 0 ? nullptr : &e.players[nearest_];
        standoff_ = foe && foe_distance_ <= 3.3 && !own.slipping && !foe->slipping &&
            len2(own.vel) + len2(foe->vel) < 3.5 && len2(own.ball_vel) < 14.0 &&
            own.stamina >= 22.0 && e.arena_radius > 2.8;
        center_control_ = foe && length(own.pos) < length(foe->pos) - 0.30;
        center_press_ = e.tick >= rules_.sudden_death_tick - 55 && e.arena_radius < 4.65;
        Vec2 home;
        if (nearest_ >= 0 && e.arena_radius > 2.7) {
            const auto& foe = e.players[nearest_];
            const double dist = length(foe.pos);
            const double advance = std::min(4.0, e.arena_radius * 0.37);
            Vec2 approach = unit(foe.pos) * clamp_val(dist - 4.1, 0.0, advance);
            if (e.ground_margin(approach) > 0.65 && solid_margin(e, approach, rules_.player_radius) > 0.35)
                home = approach;
        }
        if (center_press_ || e.arena_radius < 2.7) home = {};
        goal_ = navigation_.waypoint(e, own.pos, home);
        if (under_pressure_ && primary_threat_ >= 0 && !center_press_) {
            const auto& threat_ball = e.players[primary_threat_];
            const Vec2 ray = unit(own.pos - threat_ball.ball_pos);
            const bool near_wall = near_solid_.gap < 0.70 && dot(ray, near_solid_.away) < -0.46;
            const double projected_margin = e.ground_margin(own.pos + ray * 1.15);
            const bool near_edge = projected_margin < 0.60 && dot(threat_ball.ball_vel, ray) > 5.0;
            if (near_wall || near_edge) {
                Vec2 best = goal_;
                double best_value = -1e9;
                const Vec2 inward = near_wall ? near_solid_.away : unit(goal_ - own.pos - ray * 0.7);
                for (Vec2 dir : {inward, unit(inward + lateral(ray)), unit(inward - lateral(ray)),
                                 lateral(ray), -lateral(ray)}) {
                    const Vec2 escape = own.pos + dir * 1.15;
                    const double ground = e.ground_margin(escape);
                    const double gap = solid_margin(e, escape, rules_.player_radius);
                    const double middle = e.ground_margin((own.pos + escape) * 0.5);
                    if (ground < 0.25 || middle < 0.14 || gap < 0.48) continue;
                    const double depth = e.ground_margin(escape + ray * 1.0);
                    const double value = 2.2 * std::min(1.3, ground) + 1.3 * std::min(2.0, gap) -
                        0.45 * length(escape - home) + 0.85 * std::abs(cross2(dir, ray)) +
                        (near_edge ? 1.45 * std::min(1.4, depth) : 0.0);
                    if (value > best_value) {
                        best_value = value;
                        best = escape;
                    }
                }
                goal_ = best;
            }
        }
    }

    Action opponent_action(const Engine& e, int i, int depth, Opponents model) const {
        const auto& p = e.players[i];
        Action a;
        if (!p.alive) return a;
        const auto& estimate = motion_[i];
        const auto& own = e.players[seat_];
        const double own_range = length(own.pos - p.pos);
        const double danger = e.ground_margin(p.pos + p.vel * 0.17);
        const bool emergency = danger < 0.55 || p.ball_z < -0.25 || p.slipping;
        a.stance = emergency ? 1.0 : (previous_tick_ >= 0 ? estimate.stance : p.stance);
        Vec2 move = estimate.move;
        if (len2(move) < 0.08 && length(p.vel) > 0.35) move = limit(p.vel / 3.3);
        if (danger < 0.18) {
            move = unit(-p.pos - p.vel * 0.30);
            a.stance = 1.0;
        }
        const bool attack = model == Opponents::Attack &&
            (i == primary_threat_ || own_range < 4.5 || estimate.target == seat_);
        if (attack && own_range < 8.5 && own.alive) {
            Vec2 to_own = unit(own.pos - p.pos);
            move = limit(move * 0.55 + to_own * (own_range > 3.4 ? 0.68 : 0.2));
            if (danger > 0.4) a.stance = 1.0;
        }
        if (model == Opponents::Evade && own_range < 8.8 && own.alive) {
            const Vec2 incoming = p.pos - own.ball_pos;
            const double range = length(incoming);
            if (range < 6.4 && own.ball_z > -0.5 && own.embed_state == "air") {
                const Vec2 ray = unit(incoming);
                const Vec2 side = lateral(ray);
                const double right = e.ground_margin(p.pos + side * 0.85) +
                    0.4 * solid_margin(e, p.pos + side * 0.75, rules_.player_radius);
                const double left = e.ground_margin(p.pos - side * 0.85) +
                    0.4 * solid_margin(e, p.pos - side * 0.75, rules_.player_radius);
                const double bias = clamp_val(dot(p.vel - own.ball_vel * 0.25, side) * 0.4, -0.75, 0.75);
                move = limit(move * 0.22 + side * (right + bias > left ? 0.95 : -0.95) + ray * 0.22);
                a.stance = 1.0;
            }
        }
        if (p.embed_state != "air") {
            a.stance = std::max(0.85, a.stance);
            a.reel_power = 1.0;
        } else if (p.ball_z < -0.38) {
            a.stance = 1.0;
            a.reel_power = 0.47;
        } else {
            const Vec2 to_own = own.pos - p.ball_pos;
            const double ball_range = length(to_own);
            Vec2 whip = estimate.whip * (depth < 3 ? 1.0 : depth < 6 ? 0.77 : 0.52);
            a.reel_power = estimate.reel * (depth < 3 ? 0.95 : 0.7);
            if (attack && own.alive &&
                own_range < rules_.chain_length + 1.2 && ball_range < 9.0) {
                const Vec2 aim = strike_aim(p, own.pos, own.vel, 0.0, 0.92);
                whip = aim * 0.98;
                const Vec2 back = p.chain_wrap.empty() ? p.pos : p.chain_wrap.back();
                const Vec2 pull = unit(back - p.ball_pos);
                const double align = dot(pull, aim);
                const double distance = length(p.ball_pos - back);
                if (under_pressure_ && align > 0.62 && distance > 0.48 && p.stamina > 5.0) {
                    const double force = lerp(0.45, 0.88, align);
                    a.reel_power = force;
                } else {
                    a.reel_power *= 0.35;
                }
            } else if (model == Opponents::Momentum && own.alive && ball_range < 7.7 &&
                       dot(p.ball_vel - own.vel, unit(to_own)) > 3.2 &&
                       (i == primary_threat_ || own_range < 6.7)) {
                const Vec2 flight = unit(p.ball_vel);
                const Vec2 lead = strike_aim(p, own.pos, own.vel, 0.0, 0.95);
                const double drive = p.stamina < 2.0 ? 0.0 : (depth < 2 ? 0.47 : 0.78);
                whip = normalize(flight * 0.65 + lead * 0.35, lead) * drive;
                a.reel_power = 0.0;
            } else if (model == Opponents::Block && own.alive && i == primary_threat_ && own_range < 8.5 &&
                       own.embed_state == "air" && own.ball_z > -0.5 && p.stamina > 10.0 &&
                       length(own.ball_pos - p.pos) < 6.0 &&
                       dot(own.ball_vel, unit(p.pos - own.ball_pos)) > 2.5) {
                const Vec2 intersection = own.ball_pos + own.ball_vel * 0.16;
                whip = strike_aim(p, intersection, own.ball_vel, 0.0, 0.8) * 0.92;
                a.reel_power *= 0.3;
                a.stance = 1.0;
            } else if (estimate.target >= 0 && estimate.confidence > 0.47 &&
                       e.players[estimate.target].alive && depth >= 1) {
                const auto& target = e.players[estimate.target];
                const Vec2 guided = strike_aim(p, target.pos, target.vel, 0.0, 0.85);
                whip = limit(whip * 0.42 + guided * (0.58 * length(whip)));
            }
            a.whip_power = length(whip);
            const Vec2 dir = unit(whip);
            a.whip_x = dir.x;
            a.whip_y = dir.y;
        }
        a.move_x = move.x;
        a.move_y = move.y;
        return a;
    }

    Action action(const Engine& e, const Plan& plan, int depth) const {
        const auto& p = e.players[seat_];
        const auto& r = e.rules;
        Action out;
        out.stance = plan.stance;
        const auto* foe = (plan.target >= 0 && e.players[plan.target].alive) ? &e.players[plan.target] : nullptr;
        Vec2 movement;
        switch (plan.move) {
            case Move::Route: movement = seek(e, p, goal_, plan.stance); break;
            case Move::Direction: movement = plan.parameter; break;
            case Move::Brake: movement = limit(-p.vel * 0.65); break;
            case Move::Follow:
                if (foe) {
                    Vec2 to_foe = normalize(foe->pos - p.pos);
                    const Vec2 point = foe->pos - to_foe * 3.0 + lateral(to_foe) * plan.parameter.x;
                    movement = seek(e, p, point, plan.stance);
                } else {
                    movement = seek(e, p, goal_, plan.stance);
                }
                break;
        }
        Vec2 whip;
        const double distance = length(p.ball_pos - p.pos);
        const double z = p.ball_z;
        if (p.embed_state != "air") {
            if (plan.tool != Tool::Rest || p.extract_progress > 0.0) out.reel_power = 1.0;
        } else if (plan.stop && depth >= plan.stop) {
            const double radial = dot(p.ball_vel, reel_direction(p));
            const Vec2 end = p.ball_pos + p.ball_vel * 0.13;
            if (distance > 4.8 && radial > 5.0 &&
                (z < -0.04 || e.ground_margin(end) < 0.35))
                out.reel_power = 0.61;
        } else if (plan.tool == Tool::Reel || (plan.tool == Tool::Windup && depth < plan.delay)) {
            const Vec2 toward = reel_direction(p);
            const double radial = dot(p.ball_vel - p.vel, toward);
            out.reel_power = plan.power;
            if (plan.tool == Tool::Windup) out.reel_power = 0.88;
            if (distance < 1.65 && z > -0.17 && radial < 10.0) out.reel_power = 0.0;
            if (distance < 0.62 && z > -0.30) out.reel_power = 0.0;
        } else if ((plan.tool == Tool::Shield || plan.tool == Tool::Intercept) && foe &&
                   foe->ball_z > -0.9 && foe->embed_state == "air") {
            Vec2 projected = foe->ball_pos + foe->ball_vel * 0.13;
            if (plan.tool == Tool::Intercept) {
                const Vec2 incoming = unit(p.pos - foe->ball_pos);
                const Vec2 accelerate = incoming * std::min(16.0, foe->stamina * 1.6);
                for (double t : {0.06, 0.12, 0.18, 0.24, 0.30}) {
                    projected = foe->ball_pos + (foe->ball_vel + accelerate * (0.5 * t)) * t;
                    const Vec2 drift = p.ball_pos + p.ball_vel * t;
                    if (len2(projected - drift) <= squared(1.45 + 26.0 * t * t)) break;
                }
            }
            whip = strike_aim(p, projected, foe->ball_vel, plan.offset, 0.93) * plan.power;
        } else if (foe && depth < plan.delay &&
                   (plan.tool == Tool::Backswing || plan.tool == Tool::Sidestroke)) {
            const Vec2 aim = normalize(foe->pos - p.ball_pos);
            const Vec2 ballistic = plan.tool == Tool::Backswing ?
                rotate(aim, pi + plan.offset) : lateral(aim) * plan.offset;
            whip = ballistic * plan.power;
        } else if ((plan.tool == Tool::Recoil || plan.tool == Tool::Charge) && depth < plan.delay) {
            const Vec2 dir = normalize(plan.parameter, normalize(goal_ - p.pos));
            whip = -dir * plan.power;
            if (plan.tool == Tool::Charge && distance > 0.32) {
                const double align = dot(dir, reel_direction(p));
                if (align > 0.28)
                    out.reel_power = lerp(0.28, 0.84, align);
            }
        } else if (foe && (plan.tool == Tool::Strike || plan.tool == Tool::Boost || plan.tool == Tool::Heavy ||
                           plan.tool == Tool::Windup || plan.tool == Tool::Backswing ||
                           plan.tool == Tool::Sidestroke || plan.tool == Tool::Sweep ||
                           (plan.tool == Tool::WaitStrike && depth >= plan.delay))) {
            const double to_foe = length(foe->pos - p.ball_pos);
            const double reach = length(foe->pos - p.pos);
            if (z > -0.65 && reach < r.chain_length + 2.8 && to_foe < 11.5) {
                const double offset = plan.tool == Tool::Backswing || plan.tool == Tool::Sidestroke ||
                    plan.tool == Tool::Sweep ? 0.0 : plan.offset;
                whip = strike_aim(p, foe->pos, foe->vel, offset, 0.96) * plan.power;
                if (plan.tool == Tool::Sweep) {
                    const Vec2 pivot = p.chain_wrap.empty() ? p.pos : p.chain_wrap.back();
                    const Vec2 spoke = unit(p.ball_pos - pivot);
                    const Vec2 tangent = lateral(spoke);
                    const double span = chain_distance(r, p);
                    const double outward = positive(dot(whip, spoke));
                    const double remove = clamp_val((span - 4.65) * 0.68, 0.0, 0.94);
                    Vec2 twist = whip - spoke * (outward * remove);
                    if (depth < plan.delay && span > 5.0)
                        twist += tangent * (plan.offset * (outward + 0.25));
                    whip = normalize(twist, unit(whip)) * plan.power;
                    if (outward > 0.45 && span > 5.7 && to_foe > 2.45)
                        out.reel_power = 0.27;
                }
                if (plan.tool == Tool::Boost || plan.tool == Tool::Backswing ||
                    plan.tool == Tool::Heavy || plan.tool == Tool::WaitStrike) {
                    const Vec2 from = p.chain_wrap.empty() ? p.pos : p.chain_wrap.back();
                    const double along_aim = dot(unit(from - p.ball_pos), unit(whip));
                    out.reel_power = along_aim > 0.50 ? 0.30 : (along_aim < -0.26 ? 0.43 : 0.0);
                    if (plan.tool == Tool::Heavy && depth < plan.delay && along_aim > 0.5)
                        out.reel_power = 1.0;
                    if (distance < 0.7) out.reel_power = 0.0;
                }
            }
        }
        if (p.embed_state == "air" && out.reel_power > 0.0) {
            const double grip = lerp(r.grip_light, r.grip_braced, stance_next(r, p.stance, out.stance));
            const Vec2 reel = reel_direction(p);
            const double usable = grip - (z < -0.22 ? 22.0 : 2.0);
            // Keep the vector sum of commanded pull and recoil within available grip.
            const Vec2 reaction = whip * (-r.whip_max_impulse);
            const double along = dot(reaction, reel);
            const double across = len2(reaction) - along * along;
            const double room = std::sqrt(positive(usable * usable - across)) - along;
            const bool overdrive = (plan.tool == Tool::Heavy || plan.tool == Tool::Charge) &&
                depth < plan.delay && len2(whip) > 0.9;
            if (z < -0.22 || (out.stance >= 0.7 && !overdrive))
                out.reel_power = std::min(out.reel_power, positive(room) / r.reel_max_impulse);
        }
        if (e.arena_radius < 0.95 && plan.move == Move::Route) {
            const double mass = r.player_mass + 0.5 * r.chain_mass;
            const double span = chain_distance(r, p);
            Vec2 applied = whip * (-r.whip_max_impulse);
            const Vec2 pull = reel_direction(p);
            if (p.embed_state == "air" && span > 0.25) {
                const double horizontal = std::sqrt(positive(1.0 - squared((p.ball_z - r.ball_hand_z) / span)));
                const double hang = clamp_val((-p.ball_z - 0.15) / 1.15, 0.0, 1.0) *
                    (span >= r.chain_length - 0.2 ? 19.9 : 8.96);
                applied += pull * (out.reel_power * r.reel_max_impulse * horizontal + hang);
            }
            const double gain = p.slipping ? 0.66 : 0.79;
            movement = limit(movement - applied * (gain / (mass * r.move_accel_braced)));
        }
        out.whip_power = length(whip);
        const Vec2 direction = unit(whip);
        out.whip_x = direction.x;
        out.whip_y = direction.y;
        out.move_x = movement.x;
        out.move_y = movement.y;
        return out;
    }

    static bool same_action(const Action& a, const Action& b) {
        return std::abs(a.move_x - b.move_x) < 0.015 && std::abs(a.move_y - b.move_y) < 0.015 &&
            std::abs(a.stance - b.stance) < 0.015 && std::abs(a.whip_power - b.whip_power) < 0.015 &&
            std::abs(a.reel_power - b.reel_power) < 0.015 &&
            (a.whip_power < 0.01 || (std::abs(a.whip_x - b.whip_x) < 0.025 && std::abs(a.whip_y - b.whip_y) < 0.025));
    }

    double risk(const Engine& e) const {
        const auto& p = e.players[seat_];
        const double speed = length(p.vel);
        const double distance = std::min(e.arena_radius, 2.0);
        const double margin = e.ground_margin(p.pos);
        const double buffer = std::min(0.88, 0.40 * distance);
        const double brake_time = p.slipping
            ? clamp_val(0.045 + 0.012 * speed + 0.012 * p.slip_timer, 0.1, 0.37)
            : 0.071 + 0.018 * (1.0 - p.stance);
        const Vec2 drift = p.vel * brake_time;
        double braking_margin = e.ground_margin(p.pos + drift);
        if (len2(drift) > 0.40)
            braking_margin = std::min(braking_margin, e.ground_margin(p.pos + drift * 0.52));
        const double edge = positive(buffer - std::min(margin, braking_margin));
        double value = 5.5 * squared(edge) + 31.0 * positive(-braking_margin);
        if (p.slipping) value += 1.55 + 0.22 * speed;
        if (!quiet_ && p.slipping && speed > 6.0 && len2(drift) > 0.64)
            value += 3.8 * positive(0.65 - solid_margin(e, p.pos + drift * 0.60, e.rules.player_radius));
        if (e.arena_radius < 2.6) value += (2.1 / std::max(0.30, e.arena_radius)) * length(p.pos);
        return value;
    }

    double position_value(const Engine& e) const {
        const auto& p = e.players[seat_];
        const Vec2 after_braking = p.pos + p.vel * (p.slipping ? 0.12 : 0.075);
        double value = -((quiet_ ? 9.0 : 4.7) * length(after_braking - goal_) +
                         (quiet_ ? 0.18 : 0.45) * length(p.pos));
        if (center_press_) {
            const double weight = clamp_val((4.55 - e.arena_radius) * 0.37, 0.22, 1.0);
            value -= weight * (5.0 + 6.0 / std::max(0.25, e.arena_radius)) * length(after_braking);
            if (nearest_ >= 0 && e.players[nearest_].alive)
                value += 3.2 * weight * std::min(e.arena_radius, length(e.players[nearest_].pos));
            value -= 0.45 * length(p.vel);
        } else if (nearest_ >= 0 && e.players[nearest_].alive) {
            const auto& foe = e.players[nearest_];
            const double distance = length(foe.pos - p.pos);
            value -= 1.58 * positive(distance - 4.15);
            value -= 1.25 * positive(2.65 - distance);
            const double margin = e.ground_margin(p.pos);
            if (distance < 7.4 && margin > 0.42) {
                const double enemy_margin = e.ground_margin(foe.pos);
                const Vec2 push = unit(foe.pos - p.pos);
                const double rim = e.ground_margin(foe.pos + push * 0.9);
                value += 1.05 * clamp_val(enemy_margin - rim, -0.7, 0.7);
            }
        }
        return value;
    }

    double exposure(const Engine& e, int* source = nullptr) const {
        const auto& own = e.players[seat_];
        const NearSolid shelter = nearest_solid(e, own.pos);
        double highest = 0.0, total = 0.0;
        for (const auto& foe : e.players) {
            if (!enemy(own, foe) || foe.ball_z < -0.58 || foe.embed_state != "air") continue;
            const Vec2 delta = own.pos - foe.ball_pos;
            const double range = length(delta);
            const double contact = e.rules.player_radius + e.rules.ball_radius;
            const bool fast = len2(foe.ball_vel) > 132.25;
            if (range > (fast ? 10.1 : 7.0) || range < contact - 0.25) continue;
            if (!fast && len2(foe.pos - own.pos) > squared(rules_.chain_length + 2.45)) continue;
            const Vec2 ray = unit(delta);
            const Vec2 velocity = foe.ball_vel - own.vel;
            const double closing = dot(velocity, ray);
            const double transverse = std::abs(cross2(velocity, ray));
            const Vec2 back = foe.chain_wrap.empty() ? foe.pos : foe.chain_wrap.back();
            const Vec2 pull = unit(back - foe.ball_pos);
            const double alignment = dot(pull, ray);
            const double acceleration = 15.0 + std::min(32.0, 4.0 * foe.stamina) *
                (1.0 + 1.1 * positive(alignment - 0.25));
            const double distance = positive(range - contact);
            const double end_speed = std::sqrt(squared(closing) + 2.0 * acceleration * distance);
            const double eta = (end_speed - closing) / acceleration;
            if (eta > (fast ? 0.46 : 0.40) || transverse * eta > contact + 0.45 + 6.0 * eta * eta) continue;
            if (solid_between(e, foe.ball_pos, own.pos - ray * 1.3, rules_.ball_radius * 0.64)) continue;
            const bool guarded = own.embed_state == "air" && std::abs(own.ball_z - foe.ball_z) < 1.23 &&
                length(own.ball_pos - closest_on_segment(own.ball_pos, foe.ball_pos, own.pos)) < 1.05 &&
                dot(own.ball_pos - own.pos, ray) < -0.38;
            const double push = clamp_val(0.65 + 0.045 * positive(end_speed - 5.0), 0.65, 1.36);
            const double margin = e.ground_margin(own.pos + ray * push + limit(own.vel * (eta * 0.40), 0.8));
            const double severe = 1.0 + 1.6 * positive(0.78 - margin) + 0.72 * (own.slipping ? 1.0 : 0.0);
            const double pressure = (0.43 * positive(closing - 0.3) + 0.23 * positive(end_speed - 5.0)
                + 0.70 * (1.0 - own.stance)) * positive(1.0 - 1.85 * eta);
            const double towards_wall = positive(-dot(ray, shelter.away) - 0.36);
            const double wall_cost = 13.0 * towards_wall * positive(0.93 - shelter.gap) *
                positive(1.0 - 1.5 * eta) * std::min(1.15, positive(end_speed - 4.0) * 0.15);
            const double score = (pressure * severe + wall_cost) * (guarded ? 0.48 : 1.0);
            if (score > highest) {
                highest = score;
                if (source) *source = foe.seat;
            }
            total += score;
        }
        return highest + 0.42 * (total - highest);
    }

    double readiness(const Engine& e) const {
        const auto& own = e.players[seat_];
        double value = 0.17 * own.stamina + 0.16 * std::min(45.0, own.stamina) +
            0.49 * std::min(22.0, own.stamina) + 0.22 * std::min(8.0, own.stamina);
        if (center_press_ && e.players.size() == 3) value += 0.31 * std::min(35.0, own.stamina);
        if (own.embed_state != "air")
            return value - (quiet_ ? 6.1 : 14.2) + (quiet_ ? 6.0 : 10.5) * own.extract_progress;

        const double dist = chain_distance(rules_, own);
        const double ball_margin = e.ground_margin(own.ball_pos + own.ball_vel * 0.075);
        value -= 1.8 * positive(dist - 4.3);
        value -= std::min(10.0, 3.9 * positive(-own.ball_z - 0.04));
        if (own.ball_z < 0.6 && own.ball_vz < 1.0 && ball_margin < 0.1)
            value -= std::min(7.5, 1.7 * positive(0.1 - ball_margin) * positive(0.7 - own.ball_z));
        if (own.ball_z < 0.11 && length(own.ball_vel) < 3.5 && dist > 2.6)
            value -= 2.7 * std::min(1.0, (dist - 2.5) / 1.5);
        if (quiet_) return value - 0.55 * positive(dist - 2.3);

        double option = 0.0;
        for (const auto& foe : e.players) {
            if (!enemy(own, foe) || length(foe.pos - own.pos) > rules_.chain_length + 1.6) continue;
            const Vec2 delta = foe.pos - own.ball_pos;
            const double range = length(delta);
            if (range > 8.8 || own.ball_z < -0.45) continue;
            const Vec2 n = unit(delta);
            const double speed = dot(own.ball_vel - foe.vel, n);
            const double sideways = std::abs(cross2(own.ball_vel - foe.vel, n));
            const Vec2 before_foe = foe.pos - n * 1.5;
            if (solid_between(e, own.ball_pos, before_foe, rules_.ball_radius * 0.8)) continue;
            double potential = 0.6 * positive(7.5 - range) + 0.40 * std::min(17.0, positive(speed) * 0.9);
            potential -= 0.17 * sideways;
            if (range < 2.1 && speed < 4.5) potential -= 2.5;
            option = std::max(option, potential);
        }
        return value + std::min(9.0, option) + 1.9 * own.stance;
    }

    struct Trial {
        Plan plan;
        Action first;
        Engine state;
        Plan follow;
        int transition = -1;
        double fight = 0.0;
        double hazard = 0.0;
        double own_damage = 0.0;
        double rank = 0.0;
        int depth = 0;
    };

    bool time_left() const { return std::clock() < deadline_; }
    bool rollout_time_left() const { return std::clock() < rollout_deadline_; }

    bool complete(const Trial& t, int depth) const {
        return t.depth >= depth || t.state.finished || !t.state.players[seat_].alive;
    }

    void advance(Trial& t, int depth, Opponents model) const {
        const auto n = t.state.players.size();
        std::vector<Action> moves(n);
        const int start_depth = t.depth;
        while (!complete(t, depth)) {
            if (t.depth > start_depth && !rollout_time_left()) break;
            std::array<double, max_players> hp{};
            for (size_t i = 0; i < n; ++i) {
                hp[i] = t.state.players[i].hp;
                if (static_cast<int>(i) != seat_) {
                    moves[i] = opponent_action(t.state, static_cast<int>(i), t.depth, model);
                } else if (t.depth == 0) {
                    moves[i] = t.first;
                } else if (t.transition >= 0 && t.depth >= t.transition) {
                    moves[i] = action(t.state, t.follow, t.depth - t.transition);
                } else {
                    moves[i] = action(t.state, t.plan, t.depth);
                }
            }
            t.state.step(moves);
            const double weight = std::max(0.62, 1.0 - 0.037 * t.depth);
            const auto& p = t.state.players[seat_];
            for (const auto& ev : t.state.last_events) {
                if (ev.type == "ko") {
                    if (ev.target == seat_) t.fight -= (400.0 - 4.0 * t.depth);
                    else if (ev.actor == seat_) t.fight += weight * 108.0;
                    else t.fight += weight * 20.0;
                } else if (ev.type == "ball_hit" && ev.actor == seat_ && ev.target >= 0) {
                    const double effective = std::min(hp[ev.target], ev.value);
                    t.fight += weight * (0.96 + 0.0040 * (100.0 - hp[ev.target])) * effective;
                } else if (ev.type == "wall_hit" && ev.actor == seat_ && ev.target >= 0) {
                    t.fight += weight * 0.92 * std::min(hp[ev.target], ev.value);
                }
            }
            const double harm = hp[seat_] - p.hp;
            t.own_damage += weight * harm;
            t.fight -= weight * (1.53 + 0.0045 * (100.0 - hp[seat_])) * harm;
            if (p.alive) {
                double hazard = risk(t.state);
                if (under_pressure_ && t.depth < 6 && t.depth % 2 == 0) {
                    const double exposure_weight = p.hp < 24.0 ? 1.0 : 0.68;
                    hazard += exposure_weight * exposure(t.state);
                }
                t.hazard = std::max(t.hazard, hazard * (0.85 - 0.025 * t.depth));
            }
            ++t.depth;
        }
        const auto& own = t.state.players[seat_];
        t.rank = t.fight - 0.7 * t.hazard;
        if (own.alive) {
            t.rank += position_value(t.state) + readiness(t.state) - 0.77 * risk(t.state) -
                      (quiet_ ? 0.0 : 0.82 * exposure(t.state));
        } else {
            // Terminal scores must have the same baseline as surviving rollouts.
            t.rank += position_value(t.state) + 0.16 * own.stamina;
        }
    }

    std::vector<Plan> candidates(const Engine& e) const {
        const auto& p = e.players[seat_];
        std::vector<Plan> plans;
        plans.reserve(96);
        auto add = [&](Tool tool, Move move, Vec2 parameter, double stance, double power = 0.0,
                       int target = -1, double offset = 0.0, int delay = 0, int stop = 0) {
            plans.push_back({tool, move, parameter, stance, power, offset, target, delay, stop});
        };
        Vec2 in = normalize(goal_ - p.pos, normalize(-p.pos, {0.0, 1.0}));
        const Vec2 towards_ball = reel_direction(p);
        const double margin = e.ground_margin(p.pos);
        const bool close = e.arena_radius < 2.8;
        const bool hanging = p.ball_z < -0.16 || (p.ball_z < 0.35 && e.ground_margin(p.ball_pos) < -0.16);
        const double safe_stance = (quiet_ && margin > 0.75 && !hanging && !p.slipping && !close) ? 0.40 : 1.0;

        add(Tool::Rest, Move::Route, {}, safe_stance);
        add(Tool::Rest, Move::Route, {}, 1.0);
        add(Tool::Reel, Move::Route, {}, 1.0, 0.76);
        if (has_plan_) {
            Plan continued = previous_plan_;
            if (under_pressure_ && (p.hp < 24.0 || margin < 1.40)) continued.stance = 1.0;
            continued.delay = std::max(0, continued.delay - 1);
            if (continued.stop == 1) {
                continued.tool = Tool::Rest;
                continued.power = 0.0;
            }
            continued.stop = std::max(0, continued.stop - 1);
            plans.push_back(continued);
        }
        if (p.embed_state != "air") {
            add(Tool::Reel, Move::Route, {}, 0.72, 1.0);
            add(Tool::Reel, Move::Direction, {}, 1.0, 1.0);
            if (margin > 1.0 && p.extract_progress < 0.01) {
                add(Tool::Reel, Move::Route, {}, 0.49, 0.75);
                add(Tool::Rest, Move::Route, {}, 0.45);
            }
        } else {
            add(Tool::Reel, Move::Route, {}, 0.78, 0.50);
            add(Tool::Reel, Move::Route, {}, 1.0, 0.34);
            add(Tool::Reel, Move::Direction, -towards_ball, 1.0, 0.63);
            add(Tool::Rest, Move::Brake, {}, 1.0);
            add(Tool::Rest, Move::Direction, {}, 1.0);
            if (quiet_ && !hanging && margin > 0.85 && p.stance < 0.74)
                add(Tool::Rest, Move::Route, {}, 0.05);
            if (center_press_ && (length(p.pos) > 0.54 || p.slipping) && p.stamina > 5.0) {
                const Vec2 inward = normalize(-p.pos - p.vel * 0.13, in);
                for (double angle : {0.0, -0.68, 0.68}) {
                    const Vec2 dir = rotate(inward, angle);
                    add(Tool::Charge, Move::Direction, dir, 1.0, 0.80, -1, 0.0, 3);
                    add(Tool::Charge, Move::Direction, dir, 1.0, 1.0, -1, 0.0, 2);
                }
                add(Tool::Reel, Move::Route, {}, 1.0, 0.93);
            }
            if (hanging || p.slipping || margin < 1.0) {
                add(Tool::Recoil, Move::Direction, in, 1.0, 0.73, -1, 0.0, 3);
                add(Tool::Recoil, Move::Direction, in, 1.0, 1.00, -1, 0.0, 2);
                add(Tool::Reel, Move::Direction, in, 1.0, 0.21);
                add(Tool::Reel, Move::Direction, in, 1.0, 0.55);
                for (double angle : {-0.75, -0.38, 0.38, 0.75}) {
                    add(Tool::Recoil, Move::Direction, rotate(in, angle), 1.0, 0.97, -1, 0.0, 3);
                }
            } else if (quiet_ && margin > 1.6) {
                add(Tool::Reel, Move::Route, {}, 0.31, 0.34);
                add(Tool::Reel, Move::Route, {}, 0.39, 0.72);
            }
        }

        if (under_pressure_ && primary_threat_ >= 0) {
            const auto& foe = e.players[primary_threat_];
            const Vec2 side = lateral(normalize(p.pos - foe.ball_pos));
            for (Vec2 dir : {side, -side, near_solid_.gap < 1.05 ? near_solid_.away : in}) {
                add(Tool::Rest, Move::Direction, dir, 1.0);
                if (p.embed_state == "air" && p.stamina >= 4.0) {
                    add(Tool::Recoil, Move::Direction, dir, 1.0, 0.94, -1, 0.0, 2);
                    add(Tool::Intercept, Move::Direction, dir, 1.0, 0.91, foe.seat);
                    if (near_solid_.gap < 0.85 && dot(dir, near_solid_.away) > 0.35)
                        add(Tool::Charge, Move::Route, dir, 1.0, 1.0, -1, 0.0, 1);
                }
            }
        }

        for (const auto& foe : e.players) {
            if (!enemy(p, foe)) continue;
            const double dist = length(foe.pos - p.pos);
            const double ball_dist = length(foe.pos - p.ball_pos);
            const bool reachable = dist < rules_.chain_length + 2.2 && ball_dist < 10.6;
            Vec2 toward = normalize(foe.pos - p.pos, in);
            if (e.players.size() == 3 && p.embed_state == "air" && reachable &&
                p.stamina < 26.0 && p.ball_z > -0.25 &&
                ball_dist < 7.3 && (length(p.ball_pos - p.pos) < 2.65 || p.ball_z > 0.18)) {
                add(Tool::WaitStrike, Move::Route, {}, 1.0, 0.95, foe.seat, 0.0, 3, 8);
                add(Tool::WaitStrike, Move::Follow, {}, 1.0, 1.0, foe.seat, 0.0, 5, 10);
            }
            if (p.embed_state == "air" && reachable && p.ball_z > -0.72 && p.stamina > 2.0) {
                const int f = foe.seat;
                add(Tool::Strike, Move::Route, {}, 1.0, 1.0, f);
                add(Tool::Strike, Move::Follow, {}, 1.0, 1.0, f);
                add(Tool::Boost, Move::Route, {}, 1.0, 1.0, f);
                if (margin > 1.55 && ball_dist < 7.6 && p.ball_z > -0.13) {
                    const Vec2 back = unit((p.chain_wrap.empty() ? p.pos : p.chain_wrap.back()) - p.ball_pos);
                    if (dot(back, unit(foe.pos - p.ball_pos)) > 0.38) {
                        add(Tool::Heavy, Move::Follow, {}, 1.0, 1.0, f, 0.0, 1);
                        add(Tool::Heavy, Move::Route, {}, 1.0, 1.0, f, 0.0, 2);
                    }
                }
                add(Tool::Strike, Move::Route, {}, 1.0, 0.62, f);
                add(Tool::Strike, Move::Route, {}, 1.0, 1.0, f, -0.95);
                add(Tool::Strike, Move::Route, {}, 1.0, 1.0, f, 0.95);
                const Vec2 pivot = p.chain_wrap.empty() ? p.pos : p.chain_wrap.back();
                const Vec2 spoke = unit(p.ball_pos - pivot);
                const double span = chain_distance(rules_, p);
                if (span > 4.9 && ball_dist < 7.5 && p.stamina > 8.0 &&
                    dot(spoke, unit(foe.pos - p.ball_pos)) > 0.28) {
                    const double side = cross2(spoke, foe.pos - p.ball_pos) >= 0.0 ? 1.0 : -1.0;
                    add(Tool::Sweep, Move::Follow, {0.72 * side, 0.0}, 1.0, 1.0, f, 0.82 * side, 3);
                    add(Tool::Sweep, Move::Route, {}, 1.0, 0.93, f, -0.75 * side, 2);
                }
                add(Tool::Boost, Move::Follow, {1.5, 0.0}, 1.0, 0.97, f, 0.65);
                add(Tool::Boost, Move::Follow, {-1.5, 0.0}, 1.0, 0.97, f, -0.65);
                add(Tool::Strike, Move::Direction, lateral(toward), 1.0, 1.0, f);
                add(Tool::Strike, Move::Direction, -lateral(toward), 1.0, 1.0, f);
                add(Tool::Strike, Move::Follow, {}, 1.0, 1.0, f, 0.0, 0, 4);
                add(Tool::Strike, Move::Route, {}, 1.0, 1.0, f, 0.0, 0, 7);
                if (ball_dist < 5.8) {
                    add(Tool::Sidestroke, Move::Route, {}, 1.0, 1.0, f, -1.0, 2);
                    add(Tool::Sidestroke, Move::Route, {}, 1.0, 1.0, f, 1.0, 2);
                }
                if (ball_dist < 3.1) {
                    add(Tool::Backswing, Move::Route, {}, 1.0, 1.0, f, 0.0, 2);
                    add(Tool::Backswing, Move::Follow, {}, 1.0, 1.0, f, 0.0, 4);
                    if (standoff_ && f == nearest_) {
                        add(Tool::Backswing, Move::Route, {}, 1.0, 1.0, f, 0.0, 5);
                        add(Tool::Backswing, Move::Follow, {0.6, 0.0}, 1.0, 1.0, f, 0.57, 4);
                        add(Tool::Backswing, Move::Follow, {-0.6, 0.0}, 1.0, 1.0, f, -0.57, 4);
                        add(Tool::Sidestroke, Move::Follow, {1.8, 0.0}, 1.0, 1.0, f, 1.0, 4);
                        add(Tool::Sidestroke, Move::Follow, {-1.8, 0.0}, 1.0, 1.0, f, -1.0, 4);
                    }
                }
                if (ball_dist < 7.9 && length(p.ball_pos - p.pos) > 1.7) {
                    add(Tool::Windup, Move::Route, {}, 1.0, 1.0, f, 0.0, 2);
                    add(Tool::Windup, Move::Follow, {}, 1.0, 1.0, f, 0.0, 4);
                }
                if (!close && margin > 1.1 && !(under_pressure_ && (p.hp < 24.0 || margin < 1.4))) {
                    add(Tool::Strike, Move::Follow, {}, 0.67, 1.0, f);
                    add(Tool::Strike, Move::Follow, {}, 0.52, 0.72, f, 0.0);
                }
            }
            if (dist > 1.64 && dist < 3.35 && e.ground_margin(foe.pos) < 0.85 &&
                dot(foe.vel, toward) > 0.4 && margin > 0.80 &&
                e.ground_margin(p.pos + toward * 0.87) > 0.52) {
                add(Tool::Rest, Move::Direction, toward, 0.76);
                if (p.stamina > 4.7 && p.embed_state == "air")
                    add(Tool::Charge, Move::Direction, toward, 1.0, 0.90, -1, 0.0, 2);
            }
            const double ball_to_own = length(foe.ball_pos - p.pos);
            if (p.embed_state == "air" && ball_to_own < 8.0 && foe.embed_state == "air" && foe.ball_z > -0.55) {
                add(Tool::Shield, Move::Route, {}, 1.0, 1.0, foe.seat);
                add(Tool::Shield, Move::Direction, lateral(toward), 1.0, 0.92, foe.seat);
                add(Tool::Shield, Move::Direction, -lateral(toward), 1.0, 0.92, foe.seat);
            }
        }
        for (int i = 0; i < 8; ++i) {
            Vec2 direction = rotate(in, i * pi / 4.0);
            add(Tool::Rest, Move::Direction, direction, safe_stance);
            if (!quiet_ || p.slipping || hanging)
                add(Tool::Reel, Move::Direction, direction, 1.0, hanging ? 0.48 : 0.65);
        }
        if (!quiet_ && nearest_ >= 0 && !close) {
            add(Tool::Rest, Move::Follow, {}, 0.72, 0.0, nearest_);
            add(Tool::Rest, Move::Follow, {2.0, 0.0}, 0.65, 0.0, nearest_);
            add(Tool::Rest, Move::Follow, {-2.0, 0.0}, 0.65, 0.0, nearest_);
        }
        return plans;
    }

public:
    void init(const Json& message) {
        seed_ = static_cast<uint64_t>(message.get_int("seed"));
        seat_ = static_cast<int>(message.get_int("seat"));
        if (const auto* value = message.find("rules"); value && value->is_object()) rules_ = Rules::from_json(*value);
        // Only the geometry in observations has been rotated by the referee.
        rules_.map_platforms.clear();
        rules_.map_pits.clear();
        rules_.map_pillars.clear();
        rules_.map_walls.clear();
        rules_.map_spawns.clear();
        rules_.map_spawns_3.clear();
    }

    Action decide(const Json& obs) {
        const std::clock_t start = std::clock();
        Engine world = read_world(obs, rules_, seed_);
        seat_ = static_cast<int>(obs.get_int("seat", seat_));
        Action result;
        result.stance = 1.0;
        if (seat_ < 0 || seat_ >= static_cast<int>(world.players.size()) || !world.players[seat_].alive) return result;
        track(world);
        set_goal(world);

        // A running rollout can finish after the search stops starting new alternatives.
        const int budget_ms = world.tick == 0 ? 75 : 19;
        const int rollout_budget_ms = world.tick == 0 ? 100 : 25;
        deadline_ = start + budget_ms * (CLOCKS_PER_SEC / 1000);
        rollout_deadline_ = start + rollout_budget_ms * (CLOCKS_PER_SEC / 1000);
        auto choices = candidates(world);
        std::vector<Trial> trials;
        trials.reserve(choices.size());
        const int short_depth = quiet_ ? 5 : 6;
        const int long_depth = quiet_ ? 10 : (standoff_ || center_press_) ? 16 : 13;
        for (const auto& p : choices) {
            if (!trials.empty() && !time_left()) break;
            Action first = action(world, p, 0);
            bool duplicate = false;
            for (const auto& t : trials) {
                if (t.plan.tool == p.tool && t.plan.target == p.target && t.plan.delay == p.delay &&
                    t.plan.move == p.move && t.plan.stop == p.stop && same_action(t.first, first)) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) continue;
            Trial trial;
            trial.plan = p;
            trial.first = first;
            trial.state = world;
            const bool preparation = standoff_ && (p.tool == Tool::Backswing || p.tool == Tool::Sidestroke) &&
                p.target == nearest_ && p.delay >= 3;
            const int depth = preparation ? 11 : short_depth;
            advance(trial, depth, Opponents::Observed);
            if (!trials.empty() && !complete(trial, depth)) break;
            if (preparation && !center_control_) trial.rank += 2.0;
            trials.push_back(std::move(trial));
        }
        auto by_score = [](const Trial& a, const Trial& b) { return a.rank > b.rank; };
        std::stable_sort(trials.begin(), trials.end(), by_score);
        size_t best = 0;
        if (trials.size() > 1 && time_left()) {
            size_t finalists = std::min<size_t>(trials.size(), quiet_ ? 9 : 13);
            auto defensive = [](Tool tool) {
                return tool == Tool::Rest || tool == Tool::Reel || tool == Tool::Shield ||
                    tool == Tool::Intercept || tool == Tool::Recoil || tool == Tool::WaitStrike;
            };
            if (under_pressure_ && finalists > 5) {
                size_t protected_count = 0;
                for (size_t j = 0; j < finalists; ++j) protected_count += defensive(trials[j].plan.tool);
                for (size_t j = finalists; j < trials.size() && protected_count < 3; ++j) {
                    if (defensive(trials[j].plan.tool))
                        std::swap(trials[j], trials[finalists - 1 - protected_count++]);
                }
            }
            size_t evaluated = 0;
            for (; evaluated < finalists && time_left(); ++evaluated) {
                advance(trials[evaluated], long_depth, Opponents::Observed);
                if (!complete(trials[evaluated], long_depth)) break;
                if (trials[evaluated].rank > trials[best].rank) best = evaluated;
            }

            if (evaluated > 1 && !quiet_ && time_left()) {
                std::stable_sort(trials.begin(), trials.begin() + evaluated, by_score);
                trials.resize(evaluated);

                // Switch promising prefixes to a new policy when a shot lands or a recovery opens a shot.
                const size_t prefixes = std::min<size_t>(trials.size(), under_pressure_ ? 2 : 4);
                for (size_t j = 0; j < prefixes && time_left(); ++j) {
                    const Plan first = trials[j].plan;
                    if (trials[j].rank < trials[0].rank - 38.0) continue;
                    Trial prefix;
                    prefix.plan = first;
                    prefix.first = trials[j].first;
                    prefix.state = world;
                    advance(prefix, 5, Opponents::Observed);
                    if (prefix.state.finished || !prefix.state.players[seat_].alive) continue;
                    int target = -1;
                    double closest = 8.2;
                    const auto& own = prefix.state.players[seat_];
                    for (const auto& foe : prefix.state.players) {
                        if (!enemy(own, foe)) continue;
                        const double distance = length(foe.pos - own.pos) * 0.40 +
                            length(foe.pos - own.ball_pos) * 0.50 + foe.hp * 0.012;
                        if (distance < closest && len2(foe.pos - own.pos) < 70.0) {
                            target = foe.seat;
                            closest = distance;
                        }
                    }
                    std::array<Plan, 3> continuations{{
                        {Tool::Rest, Move::Route, {}, 1.0, 0.0, 0.0, -1, 0, 0},
                        {Tool::Reel, Move::Route, {}, 1.0, 0.75, 0.0, -1, 0, 0},
                        {Tool::Boost, Move::Follow, {}, 1.0, 1.0, 0.0, target, 0, 0}
                    }};
                    for (const auto& follow : continuations) {
                        if (!time_left()) break;
                        if (follow.tool == Tool::Boost && (target < 0 || own.ball_z < -0.58)) continue;
                        Trial branch = prefix;
                        branch.transition = prefix.depth;
                        branch.follow = follow;
                        advance(branch, long_depth, Opponents::Observed);
                        if (complete(branch, long_depth) && branch.rank >= trials[j].rank - 1.0)
                            trials.push_back(std::move(branch));
                    }
                }
                std::stable_sort(trials.begin(), trials.end(), by_score);

                // Refine the committed tick while retaining the rest of the best plans.
                const size_t sources = std::min<size_t>(trials.size(), under_pressure_ ? 1 : 3);
                for (size_t k = 0; k < sources && time_left(); ++k) {
                    const Plan plan = trials[k].plan;
                    const int transition = trials[k].transition;
                    const Plan follow = trials[k].follow;
                    const Action reference = trials[k].first;
                    if (trials[k].rank < trials[0].rank - 34.0 || reference.whip_power < 0.03) continue;
                    const Vec2 whip = {reference.whip_x, reference.whip_y};
                    for (int j = 0; j < 6 && time_left(); ++j) {
                        Trial t;
                        t.plan = plan;
                        t.transition = transition;
                        t.follow = follow;
                        t.first = reference;
                        t.state = world;
                        if (j < 4) {
                            constexpr std::array<double, 4> tweaks = {-0.47, 0.47, -0.21, 0.21};
                            Vec2 aim = rotate(whip, tweaks[j]);
                            t.first.whip_x = aim.x;
                            t.first.whip_y = aim.y;
                        } else {
                            t.first.whip_power *= j == 4 ? 0.70 : 0.36;
                        }
                        advance(t, 7, Opponents::Observed);
                        if (t.rank < trials[0].rank - 27.0) continue;
                        advance(t, long_depth, Opponents::Observed);
                        if (complete(t, long_depth)) trials.push_back(std::move(t));
                    }
                }
                std::stable_sort(trials.begin(), trials.end(), by_score);

                best = 0;
                double best_score = -1e9;
                const double initial_position = position_value(world);
                const double initial_readiness = readiness(world);
                size_t tested = 0;
                std::array<Action, 8> considered{};
                std::vector<size_t> order(trials.size());
                for (size_t i = 0; i < order.size(); ++i) order[i] = i;
                if (under_pressure_ && order.size() > 3) {
                    for (size_t i = 2; i < order.size(); ++i) {
                        if (!defensive(trials[i].plan.tool)) continue;
                        std::swap(order[2], order[i]);
                        break;
                    }
                }
                for (size_t i : order) {
                    if (tested >= considered.size() || !time_left()) break;
                    bool duplicate = false;
                    for (size_t j = 0; j < tested; ++j) duplicate |= same_action(considered[j], trials[i].first);
                    if (duplicate) continue;
                    if (trials[i].rank < trials[0].rank - 72.0) continue;
                    considered[tested++] = trials[i].first;
                    Trial response;
                    response.plan = trials[i].plan;
                    response.follow = trials[i].follow;
                    response.transition = trials[i].transition;
                    response.first = trials[i].first;
                    response.state = world;
                    advance(response, 8, Opponents::Attack);
                    if (!complete(response, 8) || !rollout_time_left()) break;
                    const double disruption = response.fight - 0.5 * response.hazard;
                    const double dynamic = response.rank - initial_position - initial_readiness;
                    Trial evasive;
                    evasive.plan = trials[i].plan;
                    evasive.follow = trials[i].follow;
                    evasive.transition = trials[i].transition;
                    evasive.first = trials[i].first;
                    evasive.state = world;
                    const int evasion_depth = standoff_ ? 12 : 9;
                    advance(evasive, evasion_depth, Opponents::Evade);
                    if (!complete(evasive, evasion_depth)) break;
                    const double estimate = std::min(55.0, evasive.fight - 0.45 * evasive.hazard);
                    const double pressure_weight = under_pressure_ ? 0.46 : 0.31;
                    double score = trials[i].rank + pressure_weight * std::min(12.0, disruption) +
                                   0.12 * std::min(15.0, dynamic) + 0.20 * estimate;
                    if (center_press_) {
                        // At very small radii a displacement matters even if it causes no damage.
                        score += 0.28 * std::min(10.0, position_value(response.state) - initial_position);
                    }
                    if (under_pressure_ && tested <= 5 && primary_threat_ >= 0 && time_left()) {
                        Trial momentum;
                        momentum.plan = trials[i].plan;
                        momentum.follow = trials[i].follow;
                        momentum.transition = trials[i].transition;
                        momentum.first = trials[i].first;
                        momentum.state = world;
                        advance(momentum, 6, Opponents::Momentum);
                        if (complete(momentum, 6)) {
                            score += 0.24 * std::min(10.0, momentum.fight - 0.55 * momentum.hazard);
                            score -= 0.42 * positive(momentum.own_damage - trials[i].own_damage);
                        }
                    } else if (tested <= 4 && primary_threat_ >= 0 && time_left()) {
                        Trial block;
                        block.plan = trials[i].plan;
                        block.follow = trials[i].follow;
                        block.transition = trials[i].transition;
                        block.first = trials[i].first;
                        block.state = world;
                        advance(block, 8, Opponents::Block);
                        if (complete(block, 8)) score += 0.13 * std::min(30.0, block.fight - 0.5 * block.hazard);
                    }
                    if (score > best_score) {
                        best_score = score;
                        best = i;
                    }
                }
            }
        }
        if (!trials.empty()) {
            result = trials[best].first;
            previous_plan_ = trials[best].plan;
            has_plan_ = true;
        }
        previous_tick_ = world.tick;
        previous_ = std::move(world);
        last_action_ = result;
        return result;
    }
};

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Bot bot;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        const Json message = chain_json::parse(line);
        const std::string type = message.get_string("t");
        if (type == "init") {
            bot.init(message);
            std::cout << "{\"t\":\"ready\",\"proto\":\"aae-step-1\"}\n" << std::flush;
        } else if (type == "obs") {
            Action a;
            a.stance = 1.0;
            if (const auto* observation = message.find("obs"); observation && observation->is_object())
                a = bot.decide(*observation);
            std::cout << "{\"t\":\"act\",\"proto\":\"aae-step-1\",\"turn\":" << message.get_int("turn")
                      << ",\"act\":" << chain_json::dump(a.to_json()) << "}\n" << std::flush;
        } else if (type == "end") {
            break;
        }
    }
}
