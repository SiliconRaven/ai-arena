// AI Chain Arena starter bot (C++17, protocol: aae-step-1).
//
// Protocol (NDJSON on stdin/stdout, 1 JSON object per line, flush every reply; logs to stderr only):
//   init: recv {"t":"init","rules":{...},...}
//         send {"t":"ready","proto":"aae-step-1"}
//   obs:  recv {"t":"obs","turn":N,"obs":{"tick","seat","arena_radius","platforms","pits","pillars","walls","players","balls"}}
//         send {"t":"act","proto":"aae-step-1","turn":N,"act":{"move_x","move_y","stance","whip_x","whip_y","whip_power","reel_power"}}
//   end:  recv {"t":"end"} -> exit 0
//

#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

struct Obs {
    int seat = 0;
    int tick = 0;
    double arena_radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PlayerState> players;
};

Obs parse_obs(const chain_json::Value& o) {
    Obs v;
    v.seat = static_cast<int>(o.get_int("seat", 0));
    v.tick = static_cast<int>(o.get_int("tick", 0));
    v.arena_radius = o.get_number("arena_radius", 14.0);
    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            v.platforms.push_back({pv.get_string("kind", "circle"), pv.get_string("role", "island"),
                                   pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                                   pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            v.pits.push_back({pv.get_string("kind", "circle"), "pit",
                              pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                              pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& p : a->arr_val)
            if (p.is_object()) v.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& w : a->arr_val)
            if (w.is_object())
                v.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                   w.get_number("y2"), w.get_number("r", 0.8)});
    }
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (!p.is_object()) continue;
            PlayerState st;
            st.seat = static_cast<int>(p.get_int("seat"));
            st.team = static_cast<int>(p.get_int("team"));
            st.alive = p.get_bool("alive", true);
            st.pos = {p.get_number("x"), p.get_number("y")};
            st.vel = {p.get_number("vx"), p.get_number("vy")};
            st.hp = p.get_number("hp", 100.0);
            st.stamina = p.get_number("stamina", 100.0);
            st.stance = p.get_number("stance", 0.5);
            st.slipping = p.get_bool("slipping", false);
            v.players.push_back(st);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            for (auto& pl : v.players) {
                if (pl.seat == owner) {
                    pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                    pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                    pl.ball_z = b.get_number("z", 0.65);
                    pl.ball_vz = b.get_number("vz", 0.0);
                    pl.embed_state = b.get_string("embed", "air");
                    pl.extract_progress = b.get_number("extract", 0.0);
                    pl.chain_wrap.clear();
                    if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                        for (const auto& wp : wr->arr_val) {
                            if (wp.is_array() && wp.arr_val.size() >= 2 &&
                                wp.arr_val[0].is_number() && wp.arr_val[1].is_number()) {
                                pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                            }
                        }
                    }
                    break;
                }
            }
        }
    }
    return v;
}

bool in_pit(const Obs& v, const Vec2& p, double pad = 0.0) {
    for (const auto& h : v.pits)
        if (platform_signed_dist(h, p) >= -pad) return true;
    return false;
}

bool on_ground(const Obs& v, const Vec2& p, double pad = 0.0) {
    if (length(p) > v.arena_radius - pad) return false;
    if (!v.platforms.empty()) {
        bool on_island = false;
        for (const auto& pf : v.platforms) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            if (pf.role == "island") on_island = true;
        }
        return on_island && !in_pit(v, p, pad);
    }
    return !in_pit(v, p, pad);
}

bool blocked(const Obs& v, const Vec2& p, double pad) {
    for (const auto& pil : v.pillars)
        if (length(p - Vec2{pil.x, pil.y}) < pil.r + pad) return true;
    for (const auto& w : v.walls)
        if (length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) < w.r + pad) return true;
    return false;
}

Vec2 safe_move(const Obs& v, const PlayerState& me, const Vec2& desired, double r) {
    auto ok = [&](const Vec2& d) {
        Vec2 p1 = me.pos + me.vel * 0.20 + d * 0.85;
        Vec2 p2 = me.pos + me.vel * 0.35 + d * 1.60;
        return on_ground(v, p1, 0.35) && on_ground(v, p2, 0.55) && !blocked(v, p1, r * 0.85);
    };
    if (len2(desired) > 1e-6 && ok(desired)) return desired;
    Vec2 best = {0.0, 0.0};
    double best_score = -1e9;
    for (int i = 0; i < 16; ++i) {
        double ang = 6.28318530717958647692 * (static_cast<double>(i) / 16.0);
        Vec2 c = {std::cos(ang), std::sin(ang)};
        if (!ok(c)) continue;
        double sc = dot(c, desired) - 0.15 * length(me.pos + c * 1.6) / std::max(1.0, v.arena_radius);
        if (sc > best_score) { best_score = sc; best = c; }
    }
    return best;
}

double obs_ground_margin(const Obs& v, const Vec2& p) {
    double outer = v.arena_radius - length(p);
    double pit_safe = 1e9;
    for (const auto& h : v.pits) pit_safe = std::min(pit_safe, -platform_signed_dist(h, p));
    double island = -1e9, bridge = -1e9;
    for (const auto& pf : v.platforms) {
        double sd = platform_signed_dist(pf, p);
        if (pf.role == "bridge") bridge = std::max(bridge, sd);
        else island = std::max(island, sd);
    }
    double ground = v.platforms.empty() ? pit_safe : std::max(bridge, std::min(island, pit_safe));
    return std::min(outer, ground);
}

Vec2 nav_direction(const Obs& v, const Vec2& from, const Vec2& to) {
    const double cell = 0.5;
    int radius = static_cast<int>(std::ceil(v.arena_radius / cell)) + 1;
    int n = radius * 2 + 1;
    auto coord = [&](int ix, int iy) { return Vec2{ix * cell, iy * cell}; };
    auto index = [&](int ix, int iy) { return (ix + radius) * n + (iy + radius); };
    auto walkable = [&](int ix, int iy) {
        if (ix < -radius || ix > radius || iy < -radius || iy > radius) return false;
        Vec2 p = coord(ix, iy);
        return obs_ground_margin(v, p) > 0.12 && !blocked(v, p, 0.85);
    };
    int sx = static_cast<int>(std::round(from.x / cell)), sy = static_cast<int>(std::round(from.y / cell));
    int gx = static_cast<int>(std::round(to.x / cell)), gy = static_cast<int>(std::round(to.y / cell));
    int si = -1, gi = -1;
    double sd = 1e9, gd = 1e9;
    for (int dy = -4; dy <= 4; ++dy) for (int dx = -4; dx <= 4; ++dx) {
        if (walkable(sx + dx, sy + dy)) {
            double d = dx * dx + dy * dy;
            if (d < sd) { sd = d; si = index(sx + dx, sy + dy); }
        }
        if (walkable(gx + dx, gy + dy)) {
            double d = dx * dx + dy * dy;
            if (d < gd) { gd = d; gi = index(gx + dx, gy + dy); }
        }
    }
    if (si < 0 || gi < 0 || si == gi) return normalize(to - from, normalize(-from));
    struct Node { double f; int id; bool operator>(const Node& o) const { return f > o.f; } };
    std::vector<double> g(n * n, 1e30);
    std::vector<int> parent(n * n, -1);
    std::vector<unsigned char> closed(n * n, 0);
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
    g[si] = 0.0;
    open.push({0.0, si});
    const int dxs[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
    const int dys[8] = {0, 0, -1, 1, -1, -1, 1, 1};
    bool found = false;
    while (!open.empty()) {
        Node cur = open.top(); open.pop();
        if (closed[cur.id]) continue;
        closed[cur.id] = 1;
        if (cur.id == gi) { found = true; break; }
        int cx = cur.id / n - radius, cy = cur.id % n - radius;
        for (int k = 0; k < 8; ++k) {
            int nx = cx + dxs[k], ny = cy + dys[k];
            if (!walkable(nx, ny)) continue;
            if (dxs[k] && dys[k] && (!walkable(cx + dxs[k], cy) || !walkable(cx, cy + dys[k]))) continue;
            int ni = index(nx, ny);
            if (closed[ni]) continue;
            double step = (dxs[k] && dys[k]) ? 1.41421356237 : 1.0;
            double ng = g[cur.id] + step;
            if (ng >= g[ni] - 1e-9) continue;
            g[ni] = ng; parent[ni] = cur.id;
            int tx = gi / n - radius, ty = gi % n - radius;
            double hx = std::abs(nx - tx), hy = std::abs(ny - ty);
            double heuristic = std::max(hx, hy) + 0.41421356237 * std::min(hx, hy);
            open.push({ng + heuristic, ni});
        }
    }
    if (!found) return normalize(to - from, normalize(-from));
    std::vector<int> path;
    for (int p = gi; p != si && p >= 0; p = parent[p]) path.push_back(p);
    if (path.empty()) return normalize(to - from, normalize(-from));
    std::reverse(path.begin(), path.end());
    int chosen = path[0];
    for (int p : path) {
        Vec2 q = coord(p / n - radius, p % n - radius);
        bool clear = true;
        int steps = std::max(1, static_cast<int>(length(q - from) / 0.20));
        for (int s = 1; s <= steps; ++s) {
            Vec2 z = from + (q - from) * (static_cast<double>(s) / steps);
            if (obs_ground_margin(v, z) <= 0.05 || blocked(v, z, 0.80)) { clear = false; break; }
        }
        if (!clear) break;
        chosen = p;
        if (length(q - from) > 3.0) break;
    }
    Vec2 q = coord(chosen / n - radius, chosen % n - radius);
    return normalize(q - from, normalize(to - from, normalize(-from)));
}

Engine engine_from_obs(const Obs& v, const Rules& rules) {
    Engine e;
    e.rules = rules;
    e.tick = v.tick;
    e.arena_radius = v.arena_radius;
    e.platforms = v.platforms;
    e.pits = v.pits;
    e.pillars = v.pillars;
    e.walls = v.walls;
    e.players = v.players;
    e.hit_cooldowns.assign(e.players.size(), std::vector<int>(e.players.size(), 0));
    e.finished = false;
    return e;
}

bool incoming_threat(const Obs& v, const PlayerState& me, double window = 0.38) {
    for (const auto& p : v.players) {
        if (!p.alive || p.seat == me.seat || p.team == me.team || p.embed_state != "air") continue;
        Vec2 rel = me.pos - p.ball_pos;
        double closing = dot(rel, p.ball_vel - me.vel);
        double d2 = len2(rel);
        if (closing > 0.0 && d2 < 36.0) {
            double t = closing / std::max(1.0, len2(p.ball_vel - me.vel));
            Vec2 near = rel - (p.ball_vel - me.vel) * t;
            if (t >= -0.03 && t < window && length(near) < 2.05)
                return true;
        }
    }
    return false;
}

Action heuristic_action(const Obs& v, const Rules& rules, int seat, bool top_model = false) {
    Action a;
    const PlayerState* me = nullptr;
    for (const auto& p : v.players) if (p.seat == seat) { me = &p; break; }
    if (!me || !me->alive) return a;
    const PlayerState* foe = nullptr;
    double bd = 1e9;
    for (const auto& p : v.players) {
        if (!p.alive || p.seat == seat || p.team == me->team) continue;
        double d = length(p.pos - me->pos);
        if (d < bd) { bd = d; foe = &p; }
    }
    bool danger = !on_ground(v, me->pos + me->vel * 0.32, 0.4) || length(me->pos) > v.arena_radius - 1.2;
    if (me->embed_state != "air") {
        a.stance = danger ? 0.3 : 0.9;
        a.reel_power = danger ? 0.0 : 1.0;
        Vec2 want = danger ? normalize(-me->pos, {1, 0}) : (foe ? normalize(foe->pos - me->pos) : Vec2{0, 0});
        Vec2 mv = safe_move(v, *me, want, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        return a;
    }
    bool rescue = me->ball_z < -0.03 || (!on_ground(v, me->ball_pos) && me->ball_z < 0.2 && me->ball_vz < -0.5);
    if (rescue) {
        Vec2 away = normalize(me->pos - me->ball_pos, normalize(-me->pos));
        Vec2 mv = safe_move(v, *me, away, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y; a.stance = 1.0;
        double grip_est = lerp(rules.grip_light, rules.grip_braced, std::min(1.0, me->stance + 0.2));
        a.reel_power = me->slipping ? 0.0 : clamp_val((grip_est - 23.0) / rules.reel_max_impulse, 0.0, 0.65);
        return a;
    }
    if (top_model) {
        bool threat = incoming_threat(v, *me);
        Vec2 want;
        if (danger) want = normalize(-me->pos, {1, 0});
        else if (foe) {
            Vec2 rel = foe->pos - me->pos;
            if (bd < 6.3) want = normalize(-rel);
            else if (bd > 7.4) want = normalize(rel);
            else want = normalize({-rel.y, rel.x});
        } else want = normalize(-me->pos, {1, 0});
        Vec2 mv = safe_move(v, *me, want, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = (danger || threat) ? 1.0 : 0.92;
        double bdist = length(me->ball_pos - me->pos);
        double bs = length(me->ball_vel);
        if (foe && bd < 7.8 && me->stamina > 8.0 && !danger) {
            Vec2 aim = foe->pos + foe->vel * 0.22 - me->ball_pos;
            Vec2 w;
            if (bs > 5.0 && len2(aim) > 1e-6 && dot(me->ball_vel, aim) > 0.55 * bs * length(aim))
                w = normalize(me->ball_vel);
            else w = normalize(aim, {1, 0});
            a.whip_x = w.x; a.whip_y = w.y; a.whip_power = 1.0;
        } else if (bdist > rules.chain_length * 0.75 && bs < 7.0 && me->stamina > 10.0 &&
                   on_ground(v, me->pos + normalize(me->ball_pos - me->pos) * 1.4, 0.25)) {
            a.reel_power = 0.65;
        } else if (me->ball_z < 0.22 && me->stamina > 12.0 && !danger) {
            Vec2 rel = me->ball_pos - me->pos;
            Vec2 w = normalize({-rel.y, rel.x}, {1, 0});
            a.whip_x = w.x; a.whip_y = w.y; a.whip_power = 0.45;
        }
        return a;
    }
    bool threat = incoming_threat(v, *me);
    Vec2 want;
    if (danger) want = normalize(-me->pos, {1, 0});
    else if (threat) want = normalize({-(me->vel).y, me->vel.x}, {-me->pos});
    else if (foe) {
        Vec2 d = foe->pos - me->pos;
        if (bd > 5.0) want = normalize(d);
        else if (bd < 3.0) want = normalize(-d);
        else want = normalize({-d.y, d.x});
    } else want = normalize(-me->pos, {1, 0});
    Vec2 mv = safe_move(v, *me, want, rules.player_radius);
    a.move_x = mv.x; a.move_y = mv.y;
    a.stance = (danger || threat) ? 1.0 : (foe && bd < 6.5 ? 0.84 : 0.35);
    double bdist = length(me->ball_pos - me->pos);
    if (foe && bd < rules.chain_length + 1.5 && me->stamina > 22.0 && !danger && !threat) {
        Vec2 aim = foe->pos + foe->vel * 0.14 - me->ball_pos;
        Vec2 w = normalize(aim - me->ball_vel * 0.15, normalize(aim));
        a.whip_x = w.x; a.whip_y = w.y; a.whip_power = 0.82;
    } else if (bdist > rules.chain_length * 0.78 && length(me->ball_vel) < 6.0 && me->stamina > 12.0 &&
               on_ground(v, me->pos + normalize(me->ball_pos - me->pos) * 1.4, 0.25)) {
        a.reel_power = 0.55;
    } else if (me->ball_z < 0.25 && me->stamina > 16.0 && !danger) {
        Vec2 rel = me->ball_pos - me->pos;
        Vec2 w = normalize({-rel.y, rel.x}, {1, 0});
        a.whip_x = w.x; a.whip_y = w.y; a.whip_power = 0.38;
    }
    return a;
}

double rollout_score(const Obs&, const Rules& rules, Engine& e, int seat, double& damage_dealt) {
    const PlayerState* me = nullptr;
    for (const auto& p : e.players) if (p.seat == seat) { me = &p; break; }
    if (!me) return -1e8;
    damage_dealt = 0.0;
    if (!me->alive) return -1e6;
    double score = me->hp * 0.45 - std::max(0.0, 70.0 - me->hp) * 0.35;
    score += me->stamina * 0.008;
    double margin = e.ground_margin(me->pos);
    if (margin < 0.0) score -= 1e5 + (-margin) * 1e4;
    else score += std::min(1.8, margin) * 5.0;
    Vec2 projected = me->pos + me->vel * 0.24;
    double pm = e.ground_margin(projected);
    if (pm < 0.0) score -= 3000.0 + (-pm) * 500.0;
    else score += std::min(1.2, pm) * 9.0;
    double speed = length(me->vel);
    score -= std::max(0.0, speed - 6.5) * 2.2;
    score -= std::max(0.0, length(me->pos) - (e.arena_radius - 0.6)) * 8.0;
    double radial = length(me->pos);
    if (e.tick >= 700) score -= std::max(0.0, radial - std::max(0.15, e.arena_radius * 0.30)) * 45.0;
    if (e.arena_radius < 3.2) score -= std::max(0.0, radial - e.arena_radius * 0.55) * 7.0;
    if (me->embed_state != "air") score -= 7.0;
    if (me->ball_z < -0.15) score -= 35.0 + std::min(80.0, -me->ball_z * 35.0);
    else if (!e.is_on_ground(me->ball_pos) && me->ball_z < 0.25) score -= 22.0;
    double bd = length(me->ball_pos - me->pos);
    double ball_speed = length(me->ball_vel);
    if (bd < 1.5 && ball_speed < 2.0 && me->ball_z < 0.10) score -= 14.0;
    if (bd > rules.chain_length - 0.15 && ball_speed > 8.0) score -= 2.0;
    int alive_enemies = 0;
    for (const auto& p : e.players) {
        if (!p.alive || p.seat == seat || p.team == me->team) continue;
        ++alive_enemies;
        double d = length(p.pos - me->pos);
        if (d > rules.chain_length + 1.2) score -= (d - rules.chain_length - 1.2) * 0.65;
        if (d < 2.6) score -= (2.6 - d) * 5.0;
        score -= std::abs(d - 4.4) * 0.32;
        double hm = e.ground_margin(p.pos + p.vel * 0.12);
        if (hm < 1.2) score += (1.2 - std::max(-1.0, hm)) * 2.2;
        for (const auto& ob : e.walls) {
            Vec2 q = closest_on_segment(p.pos, {ob.x1, ob.y1}, {ob.x2, ob.y2});
            double od = length(p.pos - q) - ob.r;
            if (od < 1.7) score += (1.7 - od) * 0.8;
        }
    }
    if (alive_enemies == 0) score += 5000.0;
    return score;
}

Action decide(const Obs& v, const Rules& rules) {
    Action a;
    const PlayerState* me = nullptr;
    int me_idx = -1;
    for (int i = 0; i < static_cast<int>(v.players.size()); ++i)
        if (v.players[i].seat == v.seat) { me = &v.players[i]; me_idx = i; break; }
    if (!me || !me->alive || me_idx < 0) return a;

    Engine base = engine_from_obs(v, rules);
    base.rules.map_pillars.clear();
    base.rules.map_walls.clear();
    base.rules.map_platforms.clear();
    base.rules.map_pits.clear();
    base.rules.map_spawns.clear();
    base.rules.map_spawns_3.clear();
    static int memory_tick = -1;
    static std::vector<double> memory_hp;
    static std::vector<int> memory_slip;
    static std::vector<std::vector<int>> memory_cd;
    if (memory_tick < 0 || v.tick < memory_tick || memory_hp.size() != v.players.size()) {
        memory_tick = -1;
        memory_hp.assign(v.players.size(), 0.0);
        memory_slip.assign(v.players.size(), 0);
        memory_cd.assign(v.players.size(), std::vector<int>(v.players.size(), 0));
    } else if (v.tick == memory_tick + 1) {
        for (auto& t : memory_slip) if (t > 0) --t;
        for (auto& row : memory_cd) for (int& t : row) if (t > 0) --t;
    }
    for (int i = 0; i < static_cast<int>(v.players.size()); ++i) {
        const auto& p = v.players[i];
        double lost = (v.tick == memory_tick + 1) ? memory_hp[i] - p.hp : 0.0;
        if (p.slipping) {
            if (memory_slip[i] <= 0) memory_slip[i] = rules.slip_recovery_ticks;
            if (lost > 0.05) memory_slip[i] = std::max(memory_slip[i], rules.hit_slip_ticks);
        } else memory_slip[i] = 0;
        base.players[i].slip_timer = memory_slip[i];
        if (lost > 0.05) {
            int attacker = -1;
            double best = -1.0;
            for (int j = 0; j < static_cast<int>(v.players.size()); ++j) {
                if (i == j || !v.players[j].alive || v.players[j].team == p.team) continue;
                double d = length(v.players[j].ball_pos - p.pos);
                if (d < 2.4) {
                    double s = dot(v.players[j].ball_vel, p.pos - v.players[j].ball_pos) - d;
                    if (s > best) { best = s; attacker = j; }
                }
            }
            if (attacker >= 0) memory_cd[attacker][i] = rules.hit_cooldown_ticks;
        }
        memory_hp[i] = p.hp;
    }
    memory_tick = v.tick;
    base.hit_cooldowns = memory_cd;
    std::vector<Action> candidates;
    candidates.reserve(256);
    auto add = [&](Action x) { candidates.push_back(Action::sanitized(x)); };
    bool danger = !on_ground(v, me->pos + me->vel * 0.30, 0.35) || length(me->pos) > v.arena_radius - 1.0;
    bool threat = incoming_threat(v, *me);
    bool rescue = me->ball_z < -0.03 || (!on_ground(v, me->ball_pos) && me->ball_z < 0.2 && me->ball_vz < -0.5);

    Action fallback = heuristic_action(v, rules, v.seat);
    add(fallback);
    for (double st : {0.25, 0.85, 1.0}) {
        Action z; z.stance = st; add(z);
    }

    for (int i = 0; i < 16; ++i) {
        double ang = 6.28318530717958647692 * i / 16.0;
        Vec2 d{std::cos(ang), std::sin(ang)};
        Action m; m.move_x = d.x; m.move_y = d.y; m.stance = (danger || threat) ? 1.0 : 0.30; add(m);
        m.stance = 0.88; add(m);
    }

    if ((rescue || danger) && me->embed_state == "air") {
        Vec2 away = normalize(me->pos - me->ball_pos, normalize(-me->pos));
        Vec2 tangent{-away.y, away.x};
        std::vector<Vec2> targets{Vec2{0.0, 0.0}, me->pos + away * 4.0, me->pos + tangent * 4.0};
        for (const Vec2& target : targets) {
            Vec2 d = nav_direction(v, me->pos, target);
            Action x; x.move_x = d.x; x.move_y = d.y; x.stance = 1.0; add(x);
            if (rescue) {
                x.reel_power = 0.25; add(x);
                x.reel_power = 0.50; add(x);
            }
        }
    }

    if (me->embed_state != "air") {
        for (int i = 0; i < 12; ++i) {
            double ang = 6.28318530717958647692 * i / 12.0;
            Action x; x.move_x = std::cos(ang); x.move_y = std::sin(ang);
            x.stance = danger ? 0.25 : 0.9; x.reel_power = danger ? 0.0 : 1.0; add(x);
        }
    } else {
        if (length(me->ball_pos - me->pos) < 1.5 && length(me->ball_vel) < 2.0 && me->ball_z < 0.10) {
            for (int i = 0; i < 8; ++i) {
                double ang = 6.28318530717958647692 * i / 8.0;
                Action x; x.stance = 0.84;
                x.whip_x = std::cos(ang); x.whip_y = std::sin(ang); x.whip_power = 0.45; add(x);
            }
        }
        for (const auto& foe : v.players) {
            if (!foe.alive || foe.seat == me->seat || foe.team == me->team) continue;
            Vec2 rel = foe.pos - me->pos;
            double dist = length(rel);
            if (dist > 8.2) continue;
            Vec2 approach = dist > 5.0 ? normalize(rel) : (dist < 3.0 ? normalize(-rel) : normalize({-rel.y, rel.x}));
            for (double lead : {0.0, 0.10, 0.20, 0.30}) {
                for (double off : {-0.20, 0.0, 0.20}) {
                    for (double power : {0.55, 0.92}) {
                        if (me->stamina < 8.0 && power > 0.6) continue;
                        Vec2 aim = foe.pos + foe.vel * lead - me->ball_pos;
                        double al = std::atan2(aim.y, aim.x) + off;
                        Vec2 w{std::cos(al), std::sin(al)};
                        Action x;
                        x.move_x = approach.x; x.move_y = approach.y; x.stance = 0.88;
                        x.whip_x = w.x; x.whip_y = w.y; x.whip_power = power; add(x);
                        if (off == 0.0 && power > 0.9) {
                            x.move_x = 0.0; x.move_y = 0.0; add(x);
                        }
                    }
                }
            }
        }
        for (int i = 0; i < 12; ++i) {
            double ang = 6.28318530717958647692 * i / 12.0;
            for (double rp : {0.30, 0.62}) {
                Action x; x.move_x = std::cos(ang); x.move_y = std::sin(ang);
                x.stance = 0.9; x.reel_power = rp; add(x);
            }
        }
        if (threat || danger) {
            for (const auto& foe : v.players) {
                if (!foe.alive || foe.seat == me->seat || foe.team == me->team || foe.embed_state != "air") continue;
                Vec2 rv = foe.ball_vel - me->vel;
                if (dot(me->pos - foe.ball_pos, rv) <= 0.0) continue;
                for (double lead : {0.08, 0.18, 0.30}) {
                    Vec2 aim = foe.ball_pos + foe.ball_vel * lead - me->ball_pos;
                    Vec2 w = normalize(aim, {1, 0});
                    for (double power : {0.65, 1.0}) {
                        Action x; x.stance = 0.92; x.whip_x = w.x; x.whip_y = w.y; x.whip_power = power; add(x);
                        x.move_x = -me->vel.x; x.move_y = -me->vel.y; add(x);
                    }
                }
            }
            for (int i = 0; i < 16; ++i) {
                double ang = 6.28318530717958647692 * i / 16.0;
                Action x; x.move_x = std::cos(ang); x.move_y = std::sin(ang); x.stance = 1.0; add(x);
            }
        }
    }

    double best_score = -1e100;
    Action best = fallback;
    const auto start = std::chrono::steady_clock::now();
    const int horizon = 8;
    int evaluated = 0;
    for (const Action& cand : candidates) {
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > 20.0)
            break;
        Engine e = base;
        double score = 0.0;
        double hp0 = me->hp;
        bool died = false;
        bool complete = true;
        for (int h = 0; h < horizon; ++h) {
            if (h > 0 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > 17.0) {
                complete = false;
                break;
            }
            std::vector<Action> acts(e.players.size());
            Obs cv = v;
            cv.players = e.players;
            cv.arena_radius = e.arena_radius;
            int alive = 0;
            for (int j = 0; j < static_cast<int>(e.players.size()); ++j) {
                if (!e.players[j].alive) continue;
                ++alive;
                if (j == me_idx) acts[j] = cand;
                else acts[j] = heuristic_action(cv, rules, e.players[j].seat, true);
            }
            e.step(acts);
            for (const auto& ev : e.last_events) {
                if (ev.type == "ball_hit") {
                    if (ev.actor == v.seat) score += 20.0 + std::max(0.0, ev.value) * 22.0;
                    if (ev.target == v.seat && ev.actor != v.seat) score -= 18.0 + std::max(0.0, ev.value) * 30.0;
                }
            }
            const PlayerState* cur = nullptr;
            for (const auto& p : e.players) if (p.seat == v.seat) { cur = &p; break; }
            if (!cur || !cur->alive) { died = true; break; }
            score -= (hp0 - cur->hp) * 8.0;
            for (const auto& p : e.players)
                if (p.seat != v.seat && p.team != me->team && !p.alive) score += 2500.0;
            if (alive <= 1) break;
        }
        if (!complete) {
            ++evaluated;
            continue;
        }
        double dealt = 0.0;
        if (!died) score += rollout_score(v, rules, e, v.seat, dealt);
        else score -= 1e6;
        score += (danger || rescue ? 0.0 : 0.01);
        if (score > best_score) { best_score = score; best = cand; }
        ++evaluated;
    }
    return best;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                rules = Rules::from_json(*rv);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) act = decide(parse_obs(*obs), rules);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("act");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            r["turn"] = chain_json::Value::make_int(turn);
            r["act"] = act.to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
