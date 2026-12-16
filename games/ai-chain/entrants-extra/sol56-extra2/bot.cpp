// AI Chain Arena bot, C++17, protocol aae-step-1.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <utility>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double PI = 3.14159265358979323846;

struct Obs {
    int tick = 0;
    int seat = 0;
    double arena_radius = 14.0;
    std::vector<Platform> platforms, pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PlayerState> players;
};

Obs parse_obs(const chain_json::Value& o) {
    Obs v;
    v.tick = static_cast<int>(o.get_int("tick", 0));
    v.seat = static_cast<int>(o.get_int("seat", 0));
    v.arena_radius = o.get_number("arena_radius", 14.0);
    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& x : a->arr_val) {
            if (!x.is_object()) continue;
            Vec2 u = normalize({x.get_number("ux", 1.0), x.get_number("uy", 0.0)});
            v.platforms.push_back({x.get_string("kind", "circle"), x.get_string("role", "island"),
                                   x.get_number("x"), x.get_number("y"), x.get_number("r"),
                                   x.get_number("hx"), x.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& x : a->arr_val) {
            if (!x.is_object()) continue;
            Vec2 u = normalize({x.get_number("ux", 1.0), x.get_number("uy", 0.0)});
            v.pits.push_back({x.get_string("kind", "circle"), "pit", x.get_number("x"),
                              x.get_number("y"), x.get_number("r"), x.get_number("hx"),
                              x.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& x : a->arr_val)
            if (x.is_object()) v.pillars.push_back({x.get_number("x"), x.get_number("y"), x.get_number("r", 1.0)});
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& x : a->arr_val)
            if (x.is_object()) v.walls.push_back({x.get_number("x1"), x.get_number("y1"), x.get_number("x2"),
                                                  x.get_number("y2"), x.get_number("r", 0.8)});
    }
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& x : a->arr_val) {
            if (!x.is_object()) continue;
            PlayerState p;
            p.seat = static_cast<int>(x.get_int("seat"));
            p.team = static_cast<int>(x.get_int("team"));
            p.alive = x.get_bool("alive", true);
            p.pos = {x.get_number("x"), x.get_number("y")};
            p.vel = {x.get_number("vx"), x.get_number("vy")};
            p.hp = x.get_number("hp", 100.0);
            p.stamina = x.get_number("stamina", 100.0);
            p.stance = x.get_number("stance", 0.5);
            p.slipping = x.get_bool("slipping", false);
            v.players.push_back(p);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& x : a->arr_val) {
            if (!x.is_object()) continue;
            int owner = static_cast<int>(x.get_int("owner_seat", -1));
            for (auto& p : v.players) if (p.seat == owner) {
                p.ball_pos = {x.get_number("x"), x.get_number("y")};
                p.ball_vel = {x.get_number("vx"), x.get_number("vy")};
                p.ball_z = x.get_number("z", 0.65);
                p.ball_vz = x.get_number("vz");
                p.embed_state = x.get_string("embed", "air");
                p.extract_progress = x.get_number("extract");
                p.chain_wrap.clear();
                if (const auto* wr = x.find("wrap"); wr && wr->is_array()) {
                    for (const auto& q : wr->arr_val) {
                        if (q.is_array() && q.arr_val.size() >= 2 && q.arr_val[0].is_number() && q.arr_val[1].is_number())
                            p.chain_wrap.push_back({q.arr_val[0].num_val, q.arr_val[1].num_val});
                    }
                }
                break;
            }
        }
    }
    return v;
}

double ground_margin(const Obs& v, const Vec2& p) {
    double outer = v.arena_radius - length(p);
    double pit_safe = 1e9;
    for (const auto& h : v.pits) pit_safe = std::min(pit_safe, -platform_signed_dist(h, p));
    if (v.platforms.empty()) return std::min(outer, pit_safe);
    double island = -1e9, bridge = -1e9;
    for (const auto& pf : v.platforms) {
        double d = platform_signed_dist(pf, p);
        if (pf.role == "bridge") bridge = std::max(bridge, d);
        else if (pf.role == "island") island = std::max(island, d);
    }
    return std::min(outer, std::max(bridge, std::min(island, pit_safe)));
}

bool on_ground(const Obs& v, const Vec2& p, double margin = 0.0) {
    return ground_margin(v, p) >= margin - 1e-8;
}

double obstacle_clearance(const Obs& v, const Vec2& p, double body_radius = 0.0) {
    double ans = 1e9;
    for (const auto& q : v.pillars)
        ans = std::min(ans, length(p - Vec2{q.x, q.y}) - q.r - body_radius);
    for (const auto& w : v.walls)
        ans = std::min(ans, length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) - w.r - body_radius);
    return ans;
}

bool line_safe(const Obs& v, const Vec2& a, const Vec2& b, double gpad, double body_radius) {
    double d = length(b - a);
    int n = std::max(1, static_cast<int>(std::ceil(d / 0.22)));
    for (int i = 1; i <= n; ++i) {
        Vec2 p = a + (b - a) * (static_cast<double>(i) / n);
        if (!on_ground(v, p, gpad) || obstacle_clearance(v, p, body_radius) < 0.08) return false;
    }
    return true;
}

bool ball_line_clear(const Obs& v, const Vec2& a, const Vec2& b, double ball_r) {
    double d = length(b - a);
    int n = std::max(2, static_cast<int>(std::ceil(d / 0.25)));
    for (int i = 1; i < n; ++i) {
        Vec2 p = a + (b - a) * (static_cast<double>(i) / n);
        for (const auto& q : v.pillars)
            if (length(p - Vec2{q.x, q.y}) < q.r + ball_r * 0.92) return false;
        for (const auto& w : v.walls)
            if (length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) < w.r + ball_r * 0.92) return false;
    }
    return true;
}

Vec2 safest_ring_target(const Obs& v, const PlayerState& me) {
    double wanted = (v.tick < 470) ? 2.8 : ((v.tick < 650) ? 1.8 : 0.25);
    wanted = std::min(wanted, std::max(0.0, v.arena_radius - 1.9));
    if (v.arena_radius < 3.0) wanted = 0.0;
    Vec2 radial = normalize(me.pos, {1.0, 0.0});
    Vec2 preferred = radial * wanted;
    Vec2 best = {0.0, 0.0};
    double best_score = -1e100;
    int count = (wanted > 0.2) ? 32 : 1;
    for (int i = 0; i < count; ++i) {
        double ang = (count == 1) ? 0.0 : 2.0 * PI * i / count;
        Vec2 p = (count == 1) ? Vec2{0.0, 0.0} : Vec2{wanted * std::cos(ang), wanted * std::sin(ang)};
        double gm = ground_margin(v, p);
        double oc = obstacle_clearance(v, p, 0.82);
        if (gm < 0.15 || oc < 0.05) continue;
        double crowd = 0.0;
        for (const auto& e : v.players) if (e.alive && e.team != me.team) {
            double d = length(e.pos - p);
            if (d < 2.4) crowd += (2.4 - d);
        }
        double sc = -0.55 * length(p - preferred) + 0.35 * std::min(2.0, gm) + 0.14 * std::min(2.0, oc) - 0.18 * crowd;
        if (sc > best_score) { best_score = sc; best = p; }
    }
    return best;
}

// A small world-space grid supplies reliable routes from outer islands through narrow bridges.
Vec2 navigation_waypoint(const Obs& v, const PlayerState& me, const Vec2& goal, double player_r) {
    if (line_safe(v, me.pos, goal, 0.20, player_r)) return goal;
    const double step = 0.40;
    const double bound = 15.6;
    const int W = static_cast<int>(std::round(2.0 * bound / step)) + 1;
    auto pos_of = [&](int x, int y) { return Vec2{-bound + x * step, -bound + y * step}; };
    auto id = [&](int x, int y) { return y * W + x; };
    auto valid = [&](const Vec2& p, double pad) {
        return on_ground(v, p, pad) && obstacle_clearance(v, p, player_r) >= 0.06;
    };

    auto solve = [&](double pad, Vec2& answer) -> bool {
        int sx = -1, sy = -1, gx = -1, gy = -1;
        double sb = 1e9, gb = 1e9;
        int scx = static_cast<int>(std::round((me.pos.x + bound) / step));
        int scy = static_cast<int>(std::round((me.pos.y + bound) / step));
        int gcx = static_cast<int>(std::round((goal.x + bound) / step));
        int gcy = static_cast<int>(std::round((goal.y + bound) / step));
        for (int dy = -4; dy <= 4; ++dy) for (int dx = -4; dx <= 4; ++dx) {
            int x = scx + dx, y = scy + dy;
            if (x < 0 || y < 0 || x >= W || y >= W) continue;
            Vec2 p = pos_of(x, y);
            double d = length(p - me.pos);
            if (d < sb && valid(p, std::min(0.08, pad)) && line_safe(v, me.pos, p, -0.01, player_r)) {
                sb = d; sx = x; sy = y;
            }
        }
        for (int dy = -8; dy <= 8; ++dy) for (int dx = -8; dx <= 8; ++dx) {
            int x = gcx + dx, y = gcy + dy;
            if (x < 0 || y < 0 || x >= W || y >= W) continue;
            Vec2 p = pos_of(x, y);
            double d = length(p - goal) - 0.10 * std::min(2.0, ground_margin(v, p));
            if (d < gb && valid(p, pad)) { gb = d; gx = x; gy = y; }
        }
        if (sx < 0 || gx < 0) return false;

        const int N = W * W;
        std::vector<double> dist(N, 1e100);
        std::vector<int> parent(N, -1);
        using Q = std::pair<double, int>;
        std::priority_queue<Q, std::vector<Q>, std::greater<Q>> pq;
        int s = id(sx, sy), g = id(gx, gy);
        dist[s] = 0.0;
        pq.push({0.0, s});
        static const int DX[8] = {1,-1,0,0,1,1,-1,-1};
        static const int DY[8] = {0,0,1,-1,1,-1,1,-1};
        while (!pq.empty()) {
            auto [cd, u] = pq.top(); pq.pop();
            if (cd != dist[u]) continue;
            if (u == g) break;
            int ux = u % W, uy = u / W;
            Vec2 up = pos_of(ux, uy);
            for (int k = 0; k < 8; ++k) {
                int nx = ux + DX[k], ny = uy + DY[k];
                if (nx < 0 || ny < 0 || nx >= W || ny >= W) continue;
                Vec2 np = pos_of(nx, ny);
                if (!valid(np, pad)) continue;
                Vec2 mid = (up + np) * 0.5;
                if (!valid(mid, std::max(0.02, pad * 0.65))) continue;
                double gm = std::max(0.04, ground_margin(v, np));
                double w = ((k < 4) ? 1.0 : 1.41421356237) * step + 0.018 / gm;
                int ni = id(nx, ny);
                if (cd + w < dist[ni]) {
                    dist[ni] = cd + w; parent[ni] = u; pq.push({dist[ni], ni});
                }
            }
        }
        if (dist[g] >= 1e90) return false;
        std::vector<int> path;
        for (int u = g; u >= 0; u = parent[u]) { path.push_back(u); if (u == s) break; }
        if (path.empty() || path.back() != s) return false;
        std::reverse(path.begin(), path.end());
        answer = pos_of(sx, sy);
        for (size_t i = 1; i < path.size(); ++i) {
            Vec2 p = pos_of(path[i] % W, path[i] / W);
            if (length(p - me.pos) >= 1.15 || i + 1 == path.size()) { answer = p; break; }
        }
        // Look farther ahead whenever the chord remains safely on the route's ground.
        for (size_t i = 2; i < path.size(); ++i) {
            Vec2 p = pos_of(path[i] % W, path[i] / W);
            if (length(p - me.pos) > 2.6) break;
            if (line_safe(v, me.pos, p, std::max(0.02, pad * 0.55), player_r)) answer = p;
        }
        return true;
    };

    Vec2 ans;
    if (solve(0.20, ans) || solve(0.06, ans)) return ans;
    return normalize(-me.pos, {1.0, 0.0}) + me.pos;
}

struct Threat {
    const PlayerState* foe = nullptr;
    double time = 99.0;
    double miss = 99.0;
    double closing = 0.0;
    Vec2 intercept;
};

Threat incoming_threat(const Obs& v, const PlayerState& me) {
    Threat best;
    for (const auto& e : v.players) {
        if (!e.alive || e.team == me.team || e.seat == me.seat || e.embed_state != "air" || e.ball_z < -0.55) continue;
        Vec2 r = e.ball_pos - me.pos;
        Vec2 rv = e.ball_vel - me.vel;
        double vv = len2(rv);
        if (vv < 1e-5) continue;
        bool loose_power_whip = (e.stance < 0.78 && length(e.ball_vel) > 8.0);
        double horizon = loose_power_whip ? 0.62 : 0.48;
        double miss_limit = loose_power_whip ? 2.40 : 2.05;
        double closing_limit = loose_power_whip ? 4.0 : 5.0;
        double t = clamp_val(-dot(r, rv) / vv, 0.0, horizon);
        double miss = length(r + rv * t);
        double closing = -dot(r, rv) / std::max(0.1, length(r));
        if (t > 0.015 && closing > closing_limit && miss < miss_limit &&
            (t < best.time || miss < best.miss - 0.5)) {
            best.foe = &e; best.time = t; best.miss = miss; best.closing = closing;
            best.intercept = e.ball_pos + e.ball_vel * t;
        }
    }
    return best;
}

Vec2 safe_move(const Obs& v, const PlayerState& me, const Vec2& waypoint, double stance_target,
               const Threat& threat, const Rules& rules) {
    double dt = 1.0 / std::max(1, rules.tick_hz);
    double speed_goal = (ground_margin(v, me.pos) < 1.1 || me.slipping) ? 1.5 : 2.8;
    Vec2 desired_vel = normalize(waypoint - me.pos, normalize(-me.pos)) * speed_goal;
    Vec2 pd = normalize(desired_vel - me.vel, normalize(waypoint - me.pos, normalize(-me.pos)));
    std::vector<Vec2> cand;
    cand.push_back(pd);
    cand.push_back(normalize(waypoint - me.pos, pd));
    cand.push_back(normalize(-me.vel, normalize(-me.pos)));
    cand.push_back({0.0, 0.0});
    for (int i = 0; i < 32; ++i) {
        double a = 2.0 * PI * i / 32.0;
        cand.push_back({std::cos(a), std::sin(a)});
    }
    double best_score = -1e100;
    Vec2 best = pd;
    for (const Vec2& c : cand) {
        Vec2 p = me.pos, vel = me.vel;
        double stance = me.stance;
        double min_margin = 1e9, min_obs = 1e9;
        double score = 0.0;
        bool dead = false;
        for (int k = 0; k < 12; ++k) {
            stance += clamp_val(stance_target - stance, -rules.stance_change_rate_per_sec * dt,
                                rules.stance_change_rate_per_sec * dt);
            double accel = me.slipping ? rules.move_accel_braced * 0.65
                                      : lerp(rules.move_accel_light, rules.move_accel_braced, stance);
            double drag = me.slipping ? rules.slip_drag : lerp(rules.ground_drag_light, rules.ground_drag_braced, stance);
            vel += c * (accel * dt);
            vel = vel * std::max(0.0, 1.0 - drag * dt);
            p += vel * dt;
            double gm = ground_margin(v, p);
            double oc = obstacle_clearance(v, p, rules.player_radius);
            min_margin = std::min(min_margin, gm);
            min_obs = std::min(min_obs, oc);
            if (gm < -0.02) { score -= 1500.0 - 70.0 * k; dead = true; break; }
            if (oc < -0.02) score -= 8.0 * (-oc + 0.02);
            if (threat.foe) {
                Vec2 eb = threat.foe->ball_pos + threat.foe->ball_vel * ((k + 1) * dt);
                double d = length(p - eb);
                if (d < 2.25) score -= (2.25 - d) * 2.8;
            }
        }
        score -= 1.30 * length(p - waypoint);
        score += 2.8 * std::min(1.8, min_margin);
        score += 0.35 * std::min(1.5, min_obs);
        score -= 0.08 * length(vel);
        score += 0.18 * dot(c, pd);
        if (dead && min_margin < -0.8) score -= 200.0;
        if (score > best_score) { best_score = score; best = c; }
    }
    return best;
}

struct TargetInfo {
    const PlayerState* p = nullptr;
    double score = -1e100;
    double margin = 99.0;
    bool line_clear = true;
    bool wall_chance = false;
};

TargetInfo choose_target(const Obs& v, const PlayerState& me, const Rules& rules) {
    TargetInfo best;
    int bridges = 0;
    for (const auto& pf : v.platforms) if (pf.role == "bridge") ++bridges;
    bool three_way_threat_priority = (v.players.size() == 3 && bridges < 3);
    for (const auto& e : v.players) {
        if (!e.alive || e.seat == me.seat || e.team == me.team) continue;
        double d = length(e.pos - me.pos);
        double t = clamp_val(length(e.pos - me.ball_pos) / 17.0, 0.08, 0.32);
        Vec2 pred = e.pos + e.vel * t;
        double gm = ground_margin(v, pred);
        bool clear = ball_line_clear(v, me.ball_pos, pred, rules.ball_radius);
        double obs = obstacle_clearance(v, pred, rules.player_radius);
        bool wall = obs < 0.75;
        double edge = clamp_val((2.5 - gm) / 2.5, 0.0, 1.35);
        double sc = 5.0 * edge + (e.slipping ? 2.2 : 0.0) + (100.0 - e.hp) * 0.025;
        sc += (d <= 7.35) ? (2.2 - 0.18 * std::abs(d - 5.0)) : (2.2 - 0.9 * (d - 7.35));
        sc += clear ? 0.8 : -2.0;
        if (three_way_threat_priority) {
            Vec2 br = e.ball_pos - me.pos;
            double bd = length(br);
            double closing = -dot(br, e.ball_vel - me.vel) / std::max(0.1, bd);
            if (bd < 8.2) {
                sc += 0.08 * std::min(20.0, length(e.ball_vel));
                sc += 0.15 * clamp_val(closing, 0.0, 18.0);
            }
        }
        if (wall) {
            Vec2 qbest;
            double bd = 1e9;
            for (const auto& q : v.pillars) {
                Vec2 qpt{q.x, q.y};
                double x = length(pred - qpt) - q.r;
                if (x < bd) { bd = x; qbest = qpt; }
            }
            for (const auto& w : v.walls) {
                Vec2 qpt = closest_on_segment(pred, {w.x1, w.y1}, {w.x2, w.y2});
                double x = length(pred - qpt) - w.r;
                if (x < bd) { bd = x; qbest = qpt; }
            }
            Vec2 hit_dir = normalize(pred - me.ball_pos);
            Vec2 crush_dir = normalize(qbest - pred);
            double align = dot(hit_dir, crush_dir);
            if (align > 0.35) { sc += 3.5 * align; wall = true; }
            else wall = false;
        }
        if (sc > best.score) {
            best = {&e, sc, gm, clear, wall};
        }
    }
    return best;
}

class Brain {
public:
    Rules rules;
    bool recharge = false;
    int attack_run = 0;
    int cooldown = 0;

    double safe_whip_power(const PlayerState& me, double requested) const {
        double next_stance = std::min(1.0, me.stance + rules.stance_change_rate_per_sec / std::max(1, rules.tick_hz));
        double grip = lerp(rules.grip_light, rules.grip_braced, next_stance);
        double cap = clamp_val((grip - 6.0) / std::max(1.0, rules.whip_max_impulse), 0.0, 1.0);
        return std::min(requested, cap);
    }

    void aim_whip(Action& a, const PlayerState& me, const Vec2& aim, const Vec2& aim_vel,
                  double requested_power) const {
        Vec2 to = aim - me.ball_pos;
        double d = length(to);
        Vec2 dir = normalize(to, {1.0, 0.0});
        double desired_speed = clamp_val(10.0 + 1.65 * d, 11.0, 22.0);
        Vec2 desired = dir * desired_speed + aim_vel * 0.55;
        Vec2 control = desired - me.ball_vel;
        Vec2 w = normalize(control + dir * 3.0, dir);
        a.whip_x = w.x;
        a.whip_y = w.y;
        a.whip_power = safe_whip_power(me, requested_power);
    }

    Action decide(const Obs& v) {
        Action a;
        PlayerState const* mep = nullptr;
        for (const auto& p : v.players) if (p.seat == v.seat) { mep = &p; break; }
        if (!mep || !mep->alive) return a;
        const PlayerState& me = *mep;
        int bridge_count = 0;
        for (const auto& pf : v.platforms) if (pf.role == "bridge") ++bridge_count;
        bool duel_aggressive = (v.players.size() <= 3 && bridge_count >= 3);
        bool four_way_aggressive = (v.players.size() == 4 && bridge_count >= 4);
        if (cooldown > 0) --cooldown;
        double recharge_low = duel_aggressive ? 14.0 : (four_way_aggressive ? 18.0 : 25.0);
        double recharge_high = duel_aggressive ? 58.0 : (four_way_aggressive ? 62.0 : 72.0);
        if (me.stamina < recharge_low) recharge = true;
        if (me.stamina > recharge_high) recharge = false;

        Vec2 strategic = safest_ring_target(v, me);
        Vec2 waypoint = navigation_waypoint(v, me, strategic, rules.player_radius);
        Threat threat = incoming_threat(v, me);
        TargetInfo target = choose_target(v, me, rules);

        double gm_now = ground_margin(v, me.pos);
        bool edge = gm_now < 1.35 || length(me.pos) > v.arena_radius - 1.55;
        bool future_fall = !on_ground(v, me.pos + me.vel * 0.28, -0.01);
        bool severe_fall = !on_ground(v, me.pos + me.vel * 0.16, -0.02);
        bool ball_off_ground = !on_ground(v, me.ball_pos, 0.0);
        // Over void there is no floor at z=0: react while the ball is still near hand height,
        // not after it has already accumulated several metres of downward speed.
        bool ball_void = me.ball_z < -0.08 ||
                         (ball_off_ground && me.ball_z < 1.31 && me.ball_vz < 0.45) ||
                         (v.tick >= 680 && ball_off_ground && me.ball_z < 1.34);

        // Embedded hammers need a real brace before extraction; otherwise reel acts as a dangerous grappling hook.
        if (me.embed_state != "air") {
            a.stance = 1.0;
            Vec2 mv = safe_move(v, me, waypoint, 1.0, threat, rules);
            a.move_x = mv.x; a.move_y = mv.y;
            double next_stance = std::min(1.0, me.stance + rules.stance_change_rate_per_sec / std::max(1, rules.tick_hz));
            if (next_stance >= rules.extract_stance_min + 0.02 && !me.slipping) a.reel_power = 1.0;
            attack_run = 0;
            return a;
        }

        // A falling hammer is more lethal than a missed attack. Plant, step away from it, then haul gently.
        if (ball_void) {
            a.stance = 1.0;
            Vec2 away = normalize(me.pos - me.ball_pos, normalize(-me.pos));
            Vec2 rescue_goal = me.pos + away * 3.0;
            if (!line_safe(v, me.pos, rescue_goal, 0.08, rules.player_radius)) rescue_goal = waypoint;
            Vec2 mv = safe_move(v, me, rescue_goal, 1.0, threat, rules);
            a.move_x = mv.x; a.move_y = mv.y;
            double next_stance = std::min(1.0, me.stance + rules.stance_change_rate_per_sec / std::max(1, rules.tick_hz));
            double grip = lerp(rules.grip_light, rules.grip_braced, next_stance);
            bool dodge_before_reel = (v.players.size() == 2 && threat.foe && threat.time < 0.34);
            if (!me.slipping && next_stance >= 0.72 && !dodge_before_reel) {
                // Early in the fall, a light reel mainly shortens the horizontal lever while our feet
                // retreat. Once below deck, use enough vertical impulse to beat gravity, but never the
                // 0.5+ power that can out-pull walking on a narrow bridge.
                Vec2 chain_dir = normalize(me.ball_pos - me.pos, {1.0, 0.0});
                double radial_out = dot(me.ball_vel - me.vel, chain_dir);
                bool runaway = length(me.ball_pos - me.pos) > 2.0 && radial_out > 6.0;
                double wanted = runaway ? 0.62
                                        : ((me.ball_z > 0.28) ? 0.16 : ((me.ball_z > -0.75) ? 0.30 : 0.38));
                if (gm_now < 0.65 && !runaway)
                    wanted = std::min(wanted, (me.ball_z > -0.4) ? 0.18 : 0.30);
                double cap_limit = (me.ball_z > -0.2) ? 0.68 : 0.42;
                double traction_cap = clamp_val((grip - 30.0) / rules.reel_max_impulse, 0.0, cap_limit);
                a.reel_power = std::min(wanted, traction_cap);
            }
            attack_run = 0;
            return a;
        }

        // Predictive movement: route inward, dodge a committed hammer, and orbit rather than body-hug.
        Vec2 move_goal = waypoint;
        if (threat.foe) {
            Vec2 ev = threat.foe->ball_vel;
            Vec2 side1 = normalize(Vec2{-ev.y, ev.x}, normalize(-me.pos));
            Vec2 side2 = -side1;
            Vec2 p1 = me.pos + side1 * 2.0, p2 = me.pos + side2 * 2.0;
            double s1 = ground_margin(v, p1) + 0.35 * dot(side1, normalize(-me.pos));
            double s2 = ground_margin(v, p2) + 0.35 * dot(side2, normalize(-me.pos));
            Vec2 dodge = (s1 >= s2) ? side1 : side2;
            move_goal = me.pos + normalize(dodge * 1.2 + normalize(-me.pos) * 0.65, dodge) * 2.4;
        } else if (target.p && gm_now > 2.0 && v.arena_radius > 5.0) {
            double d = length(target.p->pos - me.pos);
            if (d < 2.8) {
                Vec2 away = normalize(me.pos - target.p->pos, normalize(-me.pos));
                move_goal = me.pos + normalize(away + normalize(-me.pos) * 0.45, away) * 2.0;
            } else if (d > (duel_aggressive ? 5.6 : 6.3) && d < (duel_aggressive ? 10.5 : 9.0) &&
                       target.margin > (duel_aggressive ? 0.85 : 1.25) &&
                       line_safe(v, me.pos, target.p->pos, duel_aggressive ? 0.16 : 0.30, rules.player_radius)) {
                move_goal = me.pos + normalize((target.p->pos - me.pos) + (waypoint - me.pos) * 1.2) * 2.0;
            }
        }

        double target_dist = target.p ? length(target.p->pos - me.pos) : 99.0;
        bool meadow_like = (bridge_count == 0 && v.pits.size() == 2 && v.platforms.size() >= 8);
        bool sparse_far_travel = (v.players.size() == 2 && bridge_count < 3 && !meadow_like &&
                                  target_dist > 9.2 && !threat.foe && !future_fall);
        double stance_target;
        if (sparse_far_travel) stance_target = edge ? 0.70 : 0.45;
        else stance_target = (edge || future_fall || threat.foe || target.p || v.tick >= 620) ? 1.0 : 0.72;
        Vec2 mv = safe_move(v, me, move_goal, stance_target, threat, rules);
        a.move_x = mv.x; a.move_y = mv.y; a.stance = stance_target;

        // Counter-whip is an emergency brake: recoil opposes a fast trajectory into water or a pit.
        if ((future_fall && length(me.vel) > 4.0) || (severe_fall && length(me.vel) > 2.5)) {
            if (me.stamina > 10.0) {
                Vec2 brake = normalize(me.vel, normalize(-me.pos));
                a.whip_x = brake.x; a.whip_y = brake.y;
                a.whip_power = safe_whip_power(me, severe_fall ? 0.95 : 0.72);
            }
            attack_run = 0;
            return a;
        }

        // Meet an incoming hammer with our own. The ball clash steals its speed and often its kill credit.
        if (threat.foe && threat.time <= 0.48 && v.arena_radius > 2.55 && me.stamina > 12.0 &&
            length(threat.intercept - me.ball_pos) < rules.chain_length + 2.0) {
            Vec2 ip = threat.intercept;
            aim_whip(a, me, ip, threat.foe->ball_vel * 0.30, 0.92);
            attack_run = 0;
            return a;
        }

        bool urgent_target = target.p && (target.margin < 1.0 || target.p->hp < 30.0 || target.wall_chance);
        bool tiny_circle_attack = v.arena_radius > 3.15 ||
                                  (on_ground(v, me.ball_pos, 0.0) &&
                                   length(me.ball_pos - me.pos) < 3.2 &&
                                   target.p && length(target.p->pos - me.pos) < 4.2);
        double attack_reach = duel_aggressive ? 8.02 : (four_way_aggressive ? 7.90 : 7.45);
        double attack_floor = urgent_target ? (duel_aggressive ? 7.0 : 10.0)
                                            : (duel_aggressive ? 18.0 : (four_way_aggressive ? 20.0 : 28.0));
        bool can_attack = target.p && tiny_circle_attack && length(target.p->pos - me.pos) <= attack_reach && !edge &&
                          me.stamina > attack_floor && (!recharge || urgent_target) && cooldown == 0;
        if (can_attack) {
            double d = length(target.p->pos - me.ball_pos);
            double t = clamp_val(d / clamp_val(length(me.ball_vel) + 12.0, 14.0, 22.0), 0.07, 0.34);
            Vec2 aim = target.p->pos + target.p->vel * t;
            double power = urgent_target ? 1.0 : (duel_aggressive ? ((d > 3.2) ? 0.96 : 0.80)
                                                                    : (four_way_aggressive ? ((d > 3.6) ? 0.96 : 0.78)
                                                                                           : ((d > 4.0) ? 0.88 : 0.72)));
            if (v.arena_radius <= 3.6) power = std::min(power, 0.62);
            if (!target.line_clear && !urgent_target) power = std::min(power, 0.68);
            aim_whip(a, me, aim, target.p->vel, power);
            ++attack_run;
            int run_limit = urgent_target ? 20 : (duel_aggressive ? 22 : (four_way_aggressive ? 18 : 14));
            if (attack_run >= run_limit) {
                cooldown = urgent_target ? 4 : (duel_aggressive ? 4 : (four_way_aggressive ? 5 : 7));
                attack_run = 0;
            }
            return a;
        }
        attack_run = 0;

        // Reset an overextended hammer without yanking ourselves toward an unsafe edge.
        double bdist = length(me.ball_pos - me.pos);
        Vec2 ball_dir = normalize(me.ball_pos - me.pos, {1.0, 0.0});
        bool reel_side_safe = on_ground(v, me.pos + ball_dir * 1.6, 0.15);
        if (sparse_far_travel && me.stamina > 30.0 && bdist > 2.15 && reel_side_safe &&
            on_ground(v, me.ball_pos, 0.0) && !me.slipping) {
            // Do not abandon the hammer at spawn. A modest travel reel keeps it from touching down
            // beyond embed_min_dist while retaining much more speed than full braced extraction.
            a.stance = std::max(a.stance, 0.70);
            a.reel_power = 0.32;
        } else if (!recharge && me.stamina > 48.0 && bdist > 5.45 && reel_side_safe &&
                   on_ground(v, me.ball_pos, 0.0) && !me.slipping) {
            a.stance = 1.0;
            a.reel_power = 0.32;
        } else if (!recharge && me.stamina > 42.0 && me.ball_z < 0.16 && me.ball_vz < 0.2 &&
                   bdist > rules.embed_min_dist + 0.15 && !edge) {
            // A short tangential lift prevents a slow distant ball from burying itself in the floor.
            Vec2 rel = me.ball_pos - me.pos;
            Vec2 t = normalize(Vec2{-rel.y, rel.x}, {1.0, 0.0});
            if (dot(t, -me.pos) < dot(-t, -me.pos)) t = -t;
            a.whip_x = t.x; a.whip_y = t.y;
            a.whip_power = safe_whip_power(me, 0.44);
        }
        return a;
    }
};

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Brain brain;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        try {
            chain_json::Value msg = chain_json::parse(line);
            std::string t = msg.get_string("t");
            if (t == "init") {
                if (const auto* r = msg.find("rules"); r && r->is_object()) brain.rules = Rules::from_json(*r);
                chain_json::Value::Object out;
                out["t"] = chain_json::Value::make_string("ready");
                out["proto"] = chain_json::Value::make_string("aae-step-1");
                std::cout << chain_json::dump(chain_json::Value::make_object(std::move(out))) << '\n' << std::flush;
            } else if (t == "obs") {
                int64_t turn = msg.get_int("turn", 0);
                Action act;
                if (const auto* o = msg.find("obs"); o && o->is_object()) act = brain.decide(parse_obs(*o));
                chain_json::Value::Object out;
                out["t"] = chain_json::Value::make_string("act");
                out["proto"] = chain_json::Value::make_string("aae-step-1");
                out["turn"] = chain_json::Value::make_int(turn);
                out["act"] = act.to_json();
                std::cout << chain_json::dump(chain_json::Value::make_object(std::move(out))) << '\n' << std::flush;
            } else if (t == "end") break;
        } catch (...) {
            // Keep protocol alive on an unexpected malformed input line.
        }
    }
    return 0;
}
