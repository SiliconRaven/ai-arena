#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

struct Obs {
    int tick = 0;
    int seat = 0;
    double arena_radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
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
            v.pits.push_back({pv.get_string("kind", "rect"), "pit", pv.get_number("x"), pv.get_number("y"),
                              pv.get_number("r"), pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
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
                if (pl.seat != owner) continue;
                pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                pl.ball_z = b.get_number("z", 0.65);
                pl.ball_vz = b.get_number("vz", 0.0);
                pl.embed_state = b.get_string("embed", "air");
                pl.extract_progress = b.get_number("extract", 0.0);
                if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                    for (const auto& wp : wr->arr_val) {
                        if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() && wp.arr_val[1].is_number())
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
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
    double island = -1e9;
    double bridge = -1e9;
    for (const auto& pf : v.platforms) {
        double sd = platform_signed_dist(pf, p);
        if (pf.role == "bridge") bridge = std::max(bridge, sd);
        else island = std::max(island, sd);
    }
    return std::min(outer, std::max(bridge, std::min(island, pit_safe)));
}

bool on_ground(const Obs& v, const Vec2& p, double pad = 0.0) {
    return ground_margin(v, p) >= pad;
}

double obstacle_clearance(const Obs& v, const Vec2& p, double body_radius = 0.0) {
    double d = 1e9;
    for (const auto& pil : v.pillars) d = std::min(d, length(p - Vec2{pil.x, pil.y}) - pil.r - body_radius);
    for (const auto& w : v.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        d = std::min(d, length(p - q) - w.r - body_radius);
    }
    return d;
}

bool line_safe(const Obs& v, const Vec2& a, const Vec2& b, double pad = 0.45) {
    int n = std::max(1, static_cast<int>(std::ceil(length(b - a) / 0.30)));
    for (int i = 0; i <= n; ++i) {
        Vec2 p = a + (b - a) * (static_cast<double>(i) / n);
        if (ground_margin(v, p) < pad || obstacle_clearance(v, p, 0.82) < 0.12) return false;
    }
    return true;
}

Vec2 nearest_safe_direction(const Obs& v, const Vec2& p) {
    Vec2 best = normalize(-p, {1.0, 0.0});
    double best_score = -1e9;
    for (int i = 0; i < 24; ++i) {
        double ang = 6.283185307179586 * i / 24.0;
        Vec2 d{std::cos(ang), std::sin(ang)};
        double m1 = ground_margin(v, p + d * 1.0);
        double m2 = ground_margin(v, p + d * 2.2);
        double score = std::min(m1, m2) + 0.15 * (m1 + m2) - 0.025 * length(p + d * 2.2);
        if (obstacle_clearance(v, p + d, 0.82) < 0.1) score -= 20.0;
        if (score > best_score) { best_score = score; best = d; }
    }
    return best;
}

Vec2 grid_direction(const Obs& v, const Vec2& from, const Vec2& target) {
    if (line_safe(v, from, target)) return normalize(target - from, nearest_safe_direction(v, from));
    const double step = 0.42;
    const int half = static_cast<int>(std::ceil(v.arena_radius / step)) + 1;
    const int n = 2 * half + 1;
    const int total = n * n;
    auto point = [&](int id) {
        int x = id % n;
        int y = id / n;
        return Vec2{(x - half) * step, (y - half) * step};
    };
    std::vector<unsigned char> open(total, 0);
    for (int id = 0; id < total; ++id) {
        Vec2 p = point(id);
        if (length(p) <= v.arena_radius && ground_margin(v, p) >= 0.42 && obstacle_clearance(v, p, 0.82) >= 0.08)
            open[id] = 1;
    }
    auto nearest = [&](const Vec2& p) {
        int best = -1;
        double bd = 1e9;
        for (int id = 0; id < total; ++id) if (open[id]) {
            double d = len2(point(id) - p);
            if (d < bd) { bd = d; best = id; }
        }
        return best;
    };
    int start = nearest(from);
    int goal = nearest(target);
    if (start < 0 || goal < 0) return nearest_safe_direction(v, from);
    const double inf = 1e20;
    std::vector<double> g(total, inf);
    std::vector<int> parent(total, -1);
    std::vector<unsigned char> done(total, 0);
    using Item = std::pair<double, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
    auto heuristic = [&](int id) { return length(point(id) - point(goal)); };
    g[start] = 0.0;
    pq.push({heuristic(start), start});
    int best = start;
    double best_h = heuristic(start);
    const int dx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    const int dy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    while (!pq.empty()) {
        auto [f, cur] = pq.top();
        pq.pop();
        if (done[cur]) continue;
        done[cur] = 1;
        double h = heuristic(cur);
        if (h < best_h) { best_h = h; best = cur; }
        if (cur == goal) { best = goal; break; }
        int cx = cur % n, cy = cur / n;
        for (int k = 0; k < 8; ++k) {
            int nx = cx + dx[k], ny = cy + dy[k];
            if (nx < 0 || ny < 0 || nx >= n || ny >= n) continue;
            int ni = ny * n + nx;
            if (!open[ni] || done[ni]) continue;
            if (k >= 4 && (!open[cy * n + nx] || !open[ny * n + cx])) continue;
            double ng = g[cur] + ((k < 4) ? 1.0 : 1.41421356237);
            if (ng + 1e-9 < g[ni]) {
                g[ni] = ng;
                parent[ni] = cur;
                pq.push({ng + heuristic(ni), ni});
            }
        }
    }
    int cur = best;
    int next = -1;
    while (cur >= 0 && cur != start) { next = cur; cur = parent[cur]; }
    if (next < 0) return normalize(target - from, nearest_safe_direction(v, from));
    return normalize(point(next) - from, nearest_safe_direction(v, from));
}

Vec2 safe_move(const Obs& v, const PlayerState& me, const Vec2& desired, bool emergency) {
    Vec2 want = normalize(desired, nearest_safe_direction(v, me.pos));
    double speed = length(me.vel);
    double look = me.slipping ? 0.70 : (speed > 7.0 ? 0.48 : 0.30);
    Vec2 best{0.0, 0.0};
    double best_score = -1e20;
    for (int i = 0; i < 25; ++i) {
        Vec2 d{0.0, 0.0};
        double align = 0.0;
        if (i < 24) {
            double ang = 6.283185307179586 * i / 24.0;
            d = {std::cos(ang), std::sin(ang)};
            align = dot(d, want);
        }
        Vec2 p1 = me.pos + me.vel * 0.14 + d * 0.70;
        Vec2 p2 = me.pos + me.vel * look + d * (emergency ? 1.0 : 1.45);
        double m0 = ground_margin(v, me.pos);
        double m1 = ground_margin(v, p1);
        double m2 = ground_margin(v, p2);
        double obs = obstacle_clearance(v, p1, 0.82);
        double score = (emergency ? 1.2 : 3.2) * align;
        score += (emergency ? 3.0 : 0.55) * std::min({m1, m2, 4.0});
        score -= 0.035 * length(p2);
        if (m1 < 0.12) score -= 100.0 + 30.0 * (0.12 - m1);
        if (m2 < (emergency ? 0.30 : 0.48)) score -= (emergency ? 80.0 : 18.0);
        if (obs < 0.06) score -= 40.0;
        if (m0 < 1.0 && m2 < m0) score -= 8.0 * (m0 - m2);
        if (score > best_score) { best_score = score; best = d; }
    }
    return best;
}

struct Threat {
    bool active = false;
    double time = 0.0;
    Vec2 velocity;
    Vec2 intercept;
    const PlayerState* source = nullptr;
};

class Bot {
public:
    Action decide(const Obs& v, const Rules& rules) {
        Action a;
        a.stance = 1.0;
        const PlayerState* me = nullptr;
        for (const auto& p : v.players) if (p.seat == v.seat) { me = &p; break; }
        if (!me || !me->alive) return a;
        if (me->stamina < 15.0) recovering_ = true;
        if (me->stamina > 58.0) recovering_ = false;

        std::vector<const PlayerState*> foes;
        for (const auto& p : v.players)
            if (p.alive && p.seat != me->seat && p.team != me->team) foes.push_back(&p);
        const PlayerState* foe = choose_target(v, *me, foes);
        double self_margin = ground_margin(v, me->pos);
        double future_margin = ground_margin(v, me->pos + me->vel * (me->slipping ? 0.55 : 0.30));
        bool emergency = self_margin < 0.85 || future_margin < 0.40 || length(me->pos) > v.arena_radius - 0.75;
        bool reposition = self_margin < 3.1 || future_margin < 1.55 || length(me->pos) > v.arena_radius - 3.8;
        double own_chain_dist = length(me->ball_pos - me->pos);
        bool ball_void = me->embed_state == "air" &&
                         ((me->ball_z < -0.04) || (!on_ground(v, me->ball_pos) &&
                          (me->ball_z < 0.48 || own_chain_dist > 5.35) && me->ball_vz < 0.6));

        Threat threat = incoming(v, *me, foes);
        Vec2 escape = emergency || ball_void ? nearest_safe_direction(v, me->pos) : Vec2{0.0, 0.0};
        if (ball_void) {
            Vec2 away = normalize(me->pos - me->ball_pos, escape);
            escape = normalize(escape * 1.4 + away, escape);
        }
        if (me->slipping && length(me->vel) > 2.0)
            escape = normalize(escape * 1.5 - normalize(me->vel), escape);

        if (me->embed_state != "air") {
            Vec2 want = emergency ? escape : Vec2{0.0, 0.0};
            if (threat.active && !emergency) {
                Vec2 side = normalize({-threat.velocity.y, threat.velocity.x}, nearest_safe_direction(v, me->pos));
                if (ground_margin(v, me->pos - side * 1.5) > ground_margin(v, me->pos + side * 1.5)) side = side * -1.0;
                want = side;
            }
            Vec2 mv = safe_move(v, *me, want, emergency);
            a.move_x = mv.x; a.move_y = mv.y;
            double next_stance = std::min(1.0, me->stance + 0.2);
            double grip = lerp(rules.grip_light, rules.grip_braced, next_stance);
            a.reel_power = me->slipping ? 0.0 : clamp_val((grip - 8.0) / rules.reel_max_impulse, 0.0, 1.0);
            return a;
        }

        if (ball_void) {
            Vec2 mv = safe_move(v, *me, escape, true);
            a.move_x = mv.x; a.move_y = mv.y;
            double next_stance = std::min(1.0, me->stance + 0.2);
            double grip = lerp(rules.grip_light, rules.grip_braced, next_stance);
            a.reel_power = clamp_val((grip - 23.0) / rules.reel_max_impulse, 0.0, 0.90);
            return a;
        }

        Vec2 destination{0.0, 0.0};
        bool use_destination = false;
        if (emergency) {
            destination = escape;
        } else if (v.tick >= 680 || v.arena_radius < 2.8 ||
                   (v.pits.empty() && reposition && (self_margin < 1.9 || future_margin < 1.0))) {
            destination = Vec2{0.0, 0.0};
            use_destination = true;
        } else if (threat.active) {
            Vec2 side{-threat.velocity.y, threat.velocity.x};
            side = normalize(side, nearest_safe_direction(v, me->pos));
            Vec2 plus = me->pos + side * 2.0;
            Vec2 minus = me->pos - side * 2.0;
            double ps = ground_margin(v, plus) + 0.3 * obstacle_clearance(v, plus, 0.82);
            double ms = ground_margin(v, minus) + 0.3 * obstacle_clearance(v, minus, 0.82);
            Vec2 preferred = (ps >= ms) ? side : side * -1.0;
            destination = search_evasion(v, rules, *me, threat, preferred);
        } else if (reposition) {
            destination = Vec2{0.0, 0.0};
            use_destination = true;
        } else if (foe) {
            Vec2 delta = foe->pos - me->pos;
            double d = length(delta);
            Vec2 toward = normalize(delta, normalize(-me->pos));
            bool regroup = length(me->pos) > std::max(5.8, v.arena_radius - 2.8) && d > 6.0;
            if (regroup || d > 8.0 || (v.tick > 145 && length(me->pos) > v.arena_radius - 2.4)) {
                destination = (d > 10.0 && v.tick < 150) ? Vec2{0.0, 0.0} : foe->pos;
                use_destination = true;
            } else {
                Vec2 away = -toward;
                Vec2 tangent{-toward.y, toward.x};
                double orbit = ((v.tick / 45 + me->seat) % 2 == 0) ? 1.0 : -1.0;
                if (ground_margin(v, foe->pos) < 2.1) {
                    Vec2 push = nearest_safe_direction(v, foe->pos) * -1.0;
                    away = normalize(away * 0.5 - push, away);
                }
                Vec2 ring = normalize(away + tangent * (0.32 * orbit), away);
                destination = foe->pos + ring * 4.65;
                for (const auto* other : foes) {
                    if (other == foe) continue;
                    Vec2 apart = me->pos - other->pos;
                    double od = length(apart);
                    if (od < 3.5) destination += normalize(apart, away) * ((3.5 - od) * 1.2);
                }
                if (length(destination) > v.arena_radius - 1.7)
                    destination = normalize(destination) * std::max(0.0, v.arena_radius - 1.7);
                use_destination = true;
            }
        }
        Vec2 nav = emergency || threat.active ? normalize(destination, escape)
                   : use_destination ? grid_direction(v, me->pos, destination) : nearest_safe_direction(v, me->pos);
        Vec2 mv = (threat.active && !emergency) ? nav : safe_move(v, *me, nav, emergency);
        a.move_x = mv.x; a.move_y = mv.y;

        bool chain_overextended = own_chain_dist > 5.55 &&
                                  dot(me->ball_vel - me->vel, normalize(me->ball_pos - me->pos)) > 4.0;
        if (foe && (!recovering_ || threat.active || foe->hp < 35.0) && !emergency && !chain_overextended && me->stamina > 6.0) {
            double body_d = length(foe->pos - me->pos);
            double ball_d = length(foe->pos - me->ball_pos);
            if (body_d < 7.65 && ball_d < 8.1) {
                Vec2 aim_point = foe->pos;
                bool parry = threat.active && (length(me->ball_pos - threat.intercept) < 4.2 || length(me->ball_pos - threat.source->ball_pos) < 3.0);
                if (parry) aim_point = threat.intercept;
                else {
                    double dist = length(aim_point - me->ball_pos);
                    double t = clamp_val(dist / std::max(18.0, length(me->ball_vel) + 12.0), 0.055, 0.30);
                    aim_point += foe->vel * t;
                }
                Vec2 aim = aim_point - me->ball_pos;
                Vec2 dir = normalize(aim, normalize(foe->pos - me->ball_pos));
                const PlayerState& shot_target = parry ? *threat.source : *foe;
                a = search_whip(v, rules, *me, shot_target, a, dir, parry);
                if (a.whip_power > 0.01 && !threat.active && foe->hp >= 35.0 && me->stamina <= 38.0) a.whip_power = 0.82;
            }
        }

        double bdist = length(me->ball_pos - me->pos);
        double bspeed = length(me->ball_vel);
        if (a.whip_power <= 0.01 && me->stamina > 2.0 && !emergency && !threat.active) {
            if (bdist > 4.75 && (!recovering_ || bdist > 5.45)) {
                Vec2 pull = normalize(me->ball_pos - me->pos);
                if (ground_margin(v, me->pos + pull * 0.8 + me->vel * 0.2) > 0.55) a.reel_power = 0.82;
            } else if (!recovering_ && bdist > 2.25 && me->ball_z < 0.25 && bspeed < 6.0) {
                Vec2 pull = normalize(me->ball_pos - me->pos);
                if (ground_margin(v, me->pos + pull * 0.8 + me->vel * 0.2) > 0.55) a.reel_power = 0.78;
            } else if (!recovering_ && me->ball_z < 0.18 && me->ball_vz < 0.2) {
                Vec2 rel = me->ball_pos - me->pos;
                Vec2 tangent = normalize({-rel.y, rel.x}, nearest_safe_direction(v, me->pos));
                Vec2 inward = normalize(-rel - me->ball_vel * 0.18 + tangent * 0.25, tangent);
                Vec2 recoil_pos = me->pos + me->vel * 0.20 - inward * 0.55;
                if (ground_margin(v, recoil_pos) > 0.35 || self_margin > 2.0) {
                    a.whip_x = inward.x; a.whip_y = inward.y; a.whip_power = 0.44;
                }
            }
        }
        if (a.whip_power <= 0.01 && a.reel_power <= 0.01 && bdist >= rules.embed_min_dist - 0.05)
            a.reel_power = 0.04;
        return a;
    }

private:
    bool recovering_ = false;

    Action search_whip(const Obs& v, const Rules& rules, const PlayerState& me, const PlayerState& target,
                       const Action& base, const Vec2& center, bool parry) {
        Engine initial;
        initial.rules = rules;
        initial.tick = v.tick;
        initial.arena_radius = v.arena_radius;
        initial.platforms = v.platforms;
        initial.pits = v.pits;
        initial.pillars = v.pillars;
        initial.walls = v.walls;
        initial.players = v.players;
        initial.hit_cooldowns.assign(v.players.size(), std::vector<int>(v.players.size(), 0));
        for (auto& p : initial.players) p.slip_timer = p.slipping ? 5 : 0;

        Action best = base;
        double best_score = -1e20;
        const double offsets[9] = {-0.82, -0.48, -0.24, -0.10, 0.0, 0.10, 0.24, 0.48, 0.82};
        for (double off : offsets) {
            double cs = std::cos(off), sn = std::sin(off);
            Vec2 dir{center.x * cs - center.y * sn, center.x * sn + center.y * cs};
            Vec2 recoil = me.pos + me.vel * 0.22 - dir * 0.65;
            if (ground_margin(v, me.pos) < 2.0 && ground_margin(v, recoil) < 0.35) continue;
            Engine sim = initial;
            Action own = base;
            own.whip_x = dir.x; own.whip_y = dir.y; own.whip_power = 1.0; own.reel_power = 0.0;
            double score = 0.0;
            double closest = 1e9;
            bool hit = false;
            for (int h = 0; h < 9; ++h) {
                std::vector<Action> actions(sim.players.size());
                for (size_t i = 0; i < sim.players.size(); ++i) {
                    const auto& p = sim.players[i];
                    actions[i].stance = 1.0;
                    if (p.seat == me.seat) {
                        actions[i] = own;
                    } else if (p.alive && length(p.vel) > 0.15) {
                        Vec2 mv = normalize(p.vel) * 0.85;
                        actions[i].move_x = mv.x; actions[i].move_y = mv.y;
                    }
                }
                sim.step(actions);
                if (me.seat >= 0 && me.seat < static_cast<int>(sim.players.size()) &&
                    target.seat >= 0 && target.seat < static_cast<int>(sim.players.size())) {
                    const auto& sm = sim.players[me.seat];
                    const auto& st = sim.players[target.seat];
                    closest = std::min(closest, parry ? length(sm.ball_pos - st.ball_pos) : length(sm.ball_pos - st.pos));
                    if (!sm.alive) score -= 10000.0;
                    score -= std::max(0.0, me.hp - sm.hp) * 0.08;
                }
                for (const auto& ev : sim.last_events) {
                    if (ev.type == "ball_hit" && ev.actor == me.seat) {
                        double value = 760.0 + ev.value * 24.0 - h * 32.0 + (ev.target == target.seat ? 220.0 : 0.0);
                        if (!hit) score += value;
                        hit = true;
                    } else if (ev.type == "ball_clash" && (ev.actor == me.seat || ev.target == me.seat)) {
                        score += parry ? 620.0 : 24.0;
                        if (parry) hit = true;
                    } else if (ev.type == "ball_embed" && ev.actor == me.seat) {
                        score -= 95.0;
                    } else if (ev.type == "ko" && ev.actor == me.seat) {
                        score += 900.0;
                    }
                }
                if (hit && h >= 2) break;
                if (me.seat >= 0 && me.seat < static_cast<int>(sim.players.size()) && !sim.players[me.seat].alive) break;
            }
            score -= closest * (parry ? 20.0 : 11.0);
            if (me.seat >= 0 && me.seat < static_cast<int>(sim.players.size())) {
                const auto& sm = sim.players[me.seat];
                if (sm.slipping) score -= 12.0;
                score += std::min(3.0, ground_margin(v, sm.pos)) * 1.5;
            }
            if (score > best_score) { best_score = score; best = own; }
        }
        if (best_score < -1e19) {
            best.whip_x = center.x; best.whip_y = center.y; best.whip_power = 0.0;
        }
        return best;
    }

    Vec2 search_evasion(const Obs& v, const Rules& rules, const PlayerState& me, const Threat& threat,
                        const Vec2& preferred) {
        Engine initial;
        initial.rules = rules;
        initial.tick = v.tick;
        initial.arena_radius = v.arena_radius;
        initial.platforms = v.platforms;
        initial.pits = v.pits;
        initial.pillars = v.pillars;
        initial.walls = v.walls;
        initial.players = v.players;
        initial.hit_cooldowns.assign(v.players.size(), std::vector<int>(v.players.size(), 0));
        for (auto& p : initial.players) p.slip_timer = p.slipping ? 5 : 0;
        Vec2 best_dir = preferred;
        double best_score = -1e20;
        for (int k = 0; k < 13; ++k) {
            Vec2 dir{0.0, 0.0};
            if (k < 12) {
                double ang = 6.283185307179586 * k / 12.0;
                dir = {std::cos(ang), std::sin(ang)};
            }
            Engine sim = initial;
            double closest_gap = 1e9;
            double min_margin = 1e9;
            double score = 4.0 * dot(dir, preferred);
            for (int h = 0; h < 7; ++h) {
                std::vector<Action> actions(sim.players.size());
                for (size_t i = 0; i < sim.players.size(); ++i) {
                    const auto& p = sim.players[i];
                    actions[i].stance = 1.0;
                    if (p.seat == me.seat) {
                        actions[i].move_x = dir.x; actions[i].move_y = dir.y;
                    } else if (p.alive) {
                        if (length(p.vel) > 0.15) {
                            Vec2 mv = normalize(p.vel) * 0.75;
                            actions[i].move_x = mv.x; actions[i].move_y = mv.y;
                        }
                        if (threat.source && p.seat == threat.source->seat && p.embed_state == "air" && p.stamina > 2.0 &&
                            me.seat >= 0 && me.seat < static_cast<int>(sim.players.size())) {
                            Vec2 aim = sim.players[me.seat].pos + sim.players[me.seat].vel * 0.12 - p.ball_pos;
                            Vec2 w = normalize(aim, normalize(sim.players[me.seat].pos - p.ball_pos));
                            actions[i].whip_x = w.x; actions[i].whip_y = w.y;
                            actions[i].whip_power = p.stamina > 25.0 ? 1.0 : 0.65;
                        }
                    }
                }
                sim.step(actions);
                if (me.seat < 0 || me.seat >= static_cast<int>(sim.players.size())) continue;
                const auto& sm = sim.players[me.seat];
                min_margin = std::min(min_margin, ground_margin(v, sm.pos));
                if (threat.source && threat.source->seat >= 0 && threat.source->seat < static_cast<int>(sim.players.size()))
                    closest_gap = std::min(closest_gap, length(sm.pos - sim.players[threat.source->seat].ball_pos) - 1.62);
                for (const auto& ev : sim.last_events) {
                    if (ev.type == "ball_hit" && ev.target == me.seat) score -= 420.0 + ev.value * 8.0;
                    if (ev.type == "wall_hit" && ev.target == me.seat) score -= 220.0 + ev.value * 5.0;
                    if (ev.type == "ball_clash" && (ev.actor == me.seat || ev.target == me.seat)) score += 85.0;
                }
                if (!sm.alive) { score -= 9000.0 + (7 - h) * 300.0; break; }
            }
            if (me.seat >= 0 && me.seat < static_cast<int>(sim.players.size())) {
                const auto& sm = sim.players[me.seat];
                score += (sm.hp - me.hp) * 28.0;
                score += std::min(3.0, min_margin) * 70.0;
                score += std::min(3.0, closest_gap) * 9.0;
                score += std::min(2.0, obstacle_clearance(v, sm.pos, rules.player_radius)) * 12.0;
                score -= length(sm.pos) * 0.7;
            }
            if (score > best_score) { best_score = score; best_dir = dir; }
        }
        return best_dir;
    }

    const PlayerState* choose_target(const Obs& v, const PlayerState& me, const std::vector<const PlayerState*>& foes) {
        const PlayerState* best = nullptr;
        double best_score = 1e20;
        for (const auto* p : foes) {
            double d = length(p->pos - me.pos);
            double score = d + p->hp * 0.018;
            double margin = ground_margin(v, p->pos);
            score -= std::max(0.0, 3.0 - margin) * 1.6;
            if (p->embed_state != "air") score -= 2.0;
            if (p->slipping) score -= 1.5;
            if (p->ball_z < -0.15) score -= 1.0;
            if (score < best_score) { best_score = score; best = p; }
        }
        return best;
    }

    Threat incoming(const Obs& v, const PlayerState& me, const std::vector<const PlayerState*>& foes) {
        Threat best;
        best.time = 1e9;
        for (const auto* p : foes) {
            if (p->embed_state != "air" || p->ball_z < -0.60) continue;
            Vec2 r = me.pos - p->ball_pos;
            Vec2 rv = p->ball_vel - me.vel;
            double vv = len2(rv);
            if (vv < 36.0 || length(r) > 8.0) continue;
            double t = clamp_val(dot(r, rv) / vv, 0.0, 0.68);
            double miss = length(r - rv * t);
            if (t < 0.62 && miss < 2.05 && dot(r, rv) > 0.0 && t < best.time) {
                best.active = true;
                best.time = t;
                best.velocity = rv;
                best.intercept = p->ball_pos + p->ball_vel * std::min(0.22, t + 0.06);
                best.source = p;
            }
        }
        (void)v;
        return best;
    }
};

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    Bot bot;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty()) rules = Rules::from_json(*rv);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) act = bot.decide(parse_obs(*obs), rules);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("act");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            r["turn"] = chain_json::Value::make_int(turn);
            r["act"] = act.to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "end") break;
    }
    return 0;
}
