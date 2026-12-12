// AI Chain Arena bot (C++17, protocol: aae-step-1).
// Strategy: rebuild the referee engine state from the observation, then run a
// coordinate-descent lookahead over (whip, move, stance, reel) using real physics.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

using Clock = std::chrono::steady_clock;
constexpr double kPi = 3.14159265358979323846;

double ms_since(const Clock::time_point& t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// ---------------------------------------------------------------- geometry --

bool blocked_at(const Engine& e, const Vec2& p, double pad) {
    for (const auto& pil : e.pillars)
        if (length(p - Vec2{pil.x, pil.y}) < pil.r + pad) return true;
    for (const auto& w : e.walls)
        if (length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) < w.r + pad) return true;
    return false;
}

bool pos_ok(const Engine& e, const PlayerState& ps, const Vec2& d) {
    Vec2 p1 = ps.pos + ps.vel * 0.20 + d * 0.85;
    Vec2 p2 = ps.pos + ps.vel * 0.35 + d * 1.60;
    if (e.ground_margin(p1) < 0.30) return false;
    if (e.ground_margin(p2) < 0.55) return false;
    if (blocked_at(e, p1, e.rules.player_radius * 0.85)) return false;
    return true;
}

Vec2 safe_dir(const Engine& e, const PlayerState& ps, const Vec2& desired) {
    if (len2(desired) > 1e-6) {
        Vec2 d = normalize(desired);
        if (pos_ok(e, ps, d)) return d;
    }
    if (pos_ok(e, ps, {0.0, 0.0})) return {0.0, 0.0};
    Vec2 best{0.0, 0.0};
    double best_sc = -1e9;
    for (int i = 0; i < 16; ++i) {
        double ang = kPi * 2.0 * (static_cast<double>(i) / 16.0);
        Vec2 c = {std::cos(ang), std::sin(ang)};
        if (!pos_ok(e, ps, c)) continue;
        double sc = dot(c, desired) - 0.20 * length(ps.pos + c * 1.6) / std::max(1.0, e.arena_radius);
        if (sc > best_sc) {
            best_sc = sc;
            best = c;
        }
    }
    return best;
}

// ------------------------------------------------------------ base policy --
// Used as (a) the tail policy for my own rollouts and (b) the opponent model.

Action policy(const Engine& e, int seat, bool menace = false) {
    Action a;
    const Rules& R = e.rules;
    const int n = static_cast<int>(e.players.size());
    const PlayerState& me = e.players[seat];
    if (!me.alive) return a;

    int tgt = -1;
    double best = 1e18;
    for (int j = 0; j < n; ++j) {
        if (j == seat || !e.players[j].alive) continue;
        double d = length(e.players[j].pos - me.pos);
        double sc = d - 0.03 * (R.max_hp - e.players[j].hp) -
                    0.8 * std::max(0.0, 1.5 - e.ground_margin(e.players[j].pos));
        if (sc < best) {
            best = sc;
            tgt = j;
        }
    }

    const double m_now = e.ground_margin(me.pos);
    const Vec2 center_dir = normalize(-me.pos, {1.0, 0.0});

    // Embedded ball: brace and pull it out (braced extraction does not drag us).
    if (me.embed_state != "air") {
        a.stance = 1.0;
        a.reel_power = 1.0;
        Vec2 mv = safe_dir(e, me, {0.0, 0.0});
        a.move_x = mv.x;
        a.move_y = mv.y;
        return a;
    }

    // Ball hanging over the void: brace, walk away from it, reel with grip headroom.
    const bool ball_over = e.is_on_ground(me.ball_pos);
    const bool dangling = (me.ball_z < -0.25) ||
                          (!ball_over && (me.ball_z < -0.10 || (me.ball_z < 0.35 && me.ball_vz < -0.5)));
    if (dangling) {
        Vec2 away = normalize(me.pos - me.ball_pos, center_dir);
        Vec2 mv = safe_dir(e, me, away);
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = 1.0;
        double next_stance = std::min(1.0, me.stance + R.stance_change_rate_per_sec / std::max(1, R.tick_hz));
        double grip_next = lerp(R.grip_light, R.grip_braced, next_stance);
        double p = me.slipping ? 0.0 : clamp_val((grip_next - 26.0) / std::max(1.0, R.reel_max_impulse), 0.0, 1.0);
        a.reel_power = std::min(p, 0.85);
        return a;
    }

    const bool edge_danger = m_now < 1.25 || !e.is_on_ground(me.pos + me.vel * 0.30);

    Vec2 want{0.0, 0.0};
    if (edge_danger) {
        want = center_dir;
    } else if (tgt >= 0) {
        Vec2 toT = e.players[tgt].pos - me.pos;
        double d = length(toT);
        Vec2 u = normalize(toT);
        Vec2 perp = {-u.y, u.x};
        double sgn = ((seat + e.tick / 40) % 2 == 0) ? 1.0 : -1.0;
        if (d > R.chain_length * 0.80) {
            want = u;
        } else if (d < 2.8) {
            want = normalize(-u + perp * 0.7 * sgn);
        } else {
            want = normalize(perp * sgn + u * 0.20);
        }
        if (length(me.pos) > e.arena_radius * 0.45) want = normalize(want + center_dir * 1.5);
    } else if (length(me.pos) > 1.2) {
        want = center_dir;
    }
    Vec2 mv = safe_dir(e, me, want);
    a.move_x = mv.x;
    a.move_y = mv.y;

    const double bdist = length(me.ball_pos - me.pos);
    const double bspeed = length(me.ball_vel);
    const bool ball_low = me.ball_z < 0.22 && me.ball_vz < 0.6;

    a.stance = 0.80;
    if (tgt >= 0 && me.stamina > (menace ? 8.0 : 18.0)) {
        const PlayerState& t = e.players[tgt];
        double dist = length(t.pos - me.ball_pos);
        double closing = std::max(5.0, bspeed + 5.0);
        double tlead = std::min(0.45, dist / closing);
        Vec2 aim = t.pos + t.vel * tlead - me.ball_pos;
        Vec2 w = normalize(normalize(aim) * 9.0 - me.ball_vel * 0.25, normalize(aim));
        a.whip_x = w.x;
        a.whip_y = w.y;
        a.whip_power = menace ? 1.0 : ((dist < R.chain_length + 2.5) ? 0.95 : 0.70);
        a.stance = 0.90;
    } else if (ball_low && me.stamina > 14.0) {
        Vec2 rel = me.ball_pos - me.pos;
        Vec2 tang = normalize({-rel.y, rel.x}, {1.0, 0.0});
        a.whip_x = tang.x;
        a.whip_y = tang.y;
        a.whip_power = 0.55;
        a.stance = 0.80;
    }

    if (bdist > R.chain_length * 0.78 && bspeed < R.ground_embed_speed + 1.5 && me.stamina > 14.0 &&
        !me.slipping && e.is_on_ground(me.pos + normalize(me.ball_pos - me.pos) * 1.4)) {
        a.reel_power = 0.60;
        a.whip_power = 0.0;
        a.stance = 0.85;
    }

    if (edge_danger) {
        a.whip_power = 0.0;
        a.reel_power = 0.0;
        a.stance = 1.0;
    }
    // Self-slip guard: a whip/reel impulse above the grip we can reach next tick makes us
    // slip (measured 26% of my ticks slipping vs 2-6% for the strong bots).
    double next_stance = std::min(1.0, me.stance + R.stance_change_rate_per_sec / std::max(1, R.tick_hz));
    double grip_next = lerp(R.grip_light, R.grip_braced, next_stance);
    a.whip_power = std::min(a.whip_power, std::max(0.0, (grip_next - 8.0) / R.whip_max_impulse));
    a.reel_power = std::min(a.reel_power, std::max(0.0, (grip_next - 8.0) / R.reel_max_impulse));
    return a;
}

// -------------------------------------------------------------- evaluation --

double evaluate(const Engine& e, int me, const Engine& start) {
    const Rules& R = e.rules;
    const PlayerState& p = e.players[me];
    if (!p.alive) return -1.0e6;
    const int n = static_cast<int>(e.players.size());

    double s = 0.0;
    double threat = 0.0;
    int alive_enemies = 0;
    for (int j = 0; j < n; ++j) {
        if (j == me) continue;
        const PlayerState& q = e.players[j];
        if (!q.alive) {
            if (start.players[j].alive) {
                bool credited = (q.last_attacker == me && (e.tick - q.last_hit_tick) <= R.kill_credit_ticks) ||
                                (q.last_toucher == me && (e.tick - q.last_touch_tick) <= R.touch_credit_ticks);
                s += credited ? 450.0 : 190.0;
            }
            continue;
        }
        ++alive_enemies;
        s -= 3.5 * q.hp;
        double mq = e.ground_margin(q.pos);
        s -= 7.0 * std::min(mq, 2.5);
        s -= 30.0 * std::max(0.0, 1.1 - mq);
        if (!e.is_on_ground(q.pos + q.vel * 0.30)) s += 90.0;
        // Incoming hammer threat: an enemy ball closing on me is expected damage.
        if (q.embed_state == "air") {
            Vec2 rel = p.pos - q.ball_pos;
            double d = length(rel);
            if (d < 5.0) {
                double closing = dot(q.ball_vel, normalize(rel, {1.0, 0.0}));
                if (closing > 5.0) {
                    s -= 4.0 * closing;
                    threat = std::max(threat, closing);
                }
            }
        }
    }
    if (alive_enemies == 0) s += 500.0;

    s += 3.6 * p.hp;
    double m = e.ground_margin(p.pos);
    s += 16.0 * std::min(m, 2.5);
    s -= 150.0 * std::max(0.0, 1.0 - m);
    if (!e.is_on_ground(p.pos + p.vel * 0.25)) s -= 320.0;
    if (!e.is_on_ground(p.pos + p.vel * 0.55)) s -= 180.0;
    if (p.slipping) s -= 95.0;

    // Being pinned against a pillar/wall is an instant-kill setup: stay off obstacles,
    // especially when a hammer is closing in.
    double wc = 1e9;
    for (const auto& pil : e.pillars) wc = std::min(wc, length(p.pos - Vec2{pil.x, pil.y}) - pil.r);
    for (const auto& w : e.walls)
        wc = std::min(wc, length(p.pos - closest_on_segment(p.pos, {w.x1, w.y1}, {w.x2, w.y2})) - w.r);
    wc -= R.player_radius;
    if (wc < 0.7) {
        double hug = (0.7 - std::max(wc, 0.0)) / 0.7;
        s -= hug * (10.0 + 9.0 * threat);
    }

    double r = length(p.pos);
    double safe_r = std::max(1.0, e.arena_radius - 1.6);
    if (r > safe_r) s -= 45.0 * (r - safe_r);
    s -= 6.0 * std::max(0.0, r - 0.35 * e.arena_radius);

    if (p.embed_state != "air") {
        // Progress matters: breaking the reel restarts the 0.4 s extraction.
        s -= 60.0 * (1.0 - 0.6 * p.extract_progress);
    } else {
        if (p.ball_z < -0.10) s -= 130.0;
        else if (p.ball_z < 0.15) s -= 5.0;
        if (p.ball_z < 0.45 && !e.is_on_ground(p.ball_pos)) s -= 35.0;
        // A slow, grounded ball cannot hit anything: the top bots run theirs at 4-6 m/s.
        // But a fast ball flying out over the abyss is how the chain drags me off the island.
        const bool ball_ground = e.is_on_ground(p.ball_pos);
        if (ball_ground) {
            s += 1.1 * std::min(length(p.ball_vel), 12.0);
            if (p.ball_z > 0.30) s += 6.0;
        } else {
            s -= 60.0;
            double bd0 = length(p.ball_pos - p.pos);
            if (bd0 > R.chain_length * 0.85) s -= 45.0;
        }
        double bd = length(p.ball_pos - p.pos);
        if (bd > R.chain_length * 0.92) s -= 35.0;
        else if (bd > R.chain_length * 0.72) s -= 12.0;
        if (bd < 1.3) s -= 22.0;  // a ball at my feet cannot hit anyone
        // Reward a live, threatening ball near an enemy.
        for (int j = 0; j < n; ++j) {
            if (j == me || !e.players[j].alive) continue;
            double d = length(e.players[j].pos - p.ball_pos);
            double closing = dot(p.ball_vel, normalize(e.players[j].pos - p.ball_pos, {1.0, 0.0}));
            if (d < 3.0) s += 6.0 * (3.0 - d);
            if (closing > 6.0 && d < 5.5) s += 2.5 * closing;
        }
    }
    s += 0.06 * p.stamina;
    if (p.stamina < 15.0) s -= 50.0 * (1.0 - p.stamina / 15.0);
    return s;
}

// ----------------------------------------------------------------- rollout --

struct Searcher {
    const Engine* base = nullptr;
    int me = 0;
    int n = 0;
    int horizon = 10;
    std::vector<Action> acts;


    Engine work;  // scratch engine, dynamic state restored per rollout

    void restore() {
        work.tick = base->tick;
        work.finished = base->finished;
        work.arena_radius = base->arena_radius;
        work.pillars = base->pillars;
        work.walls = base->walls;
        work.players = base->players;
        work.hit_cooldowns = base->hit_cooldowns;
    }

    double rollout(const Action& first, int hold) {
        restore();
        bool slipped = false;
        Engine& e = work;
        for (int t = 0; t < horizon; ++t) {
            if (e.finished) break;
            for (int j = 0; j < n; ++j) {
                if (!e.players[j].alive) {
                    acts[j] = Action{};
                } else if (j == me && t < hold) {
                    acts[j] = first;
                } else if (t % 2 == 0 || t == hold) {
                    acts[j] = policy(e, j, j != me);
                }  // odd ticks reuse the previous action (stale but cheap)
            }
            e.step(acts);
            if (!e.players[me].alive) return -1.0e6 - 1000.0 * (horizon - t);
            if (t < hold && e.players[me].slipping) slipped = true;
        }
        double v = evaluate(e, me, *base);
        if (slipped) v -= 70.0;  // slipping while committing is how the fall starts
        return v;
    }
};

// ------------------------------------------------------------- obs -> engine --

Engine build_engine(const chain_json::Value& o, const Rules& R, uint64_t seed) {
    Engine e;
    e.rules = R;
    e.seed = seed;
    e.finished = false;
    e.tick = static_cast<int>(o.get_int("tick", 0));
    e.arena_radius = o.get_number("arena_radius", R.initial_radius);

    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& p : a->arr_val)
            if (p.is_object()) e.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& w : a->arr_val)
            if (w.is_object())
                e.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"), w.get_number("y2"),
                                   w.get_number("r", 0.8)});
    }
    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Platform pf;
            pf.kind = pv.get_string("kind", "circle");
            pf.role = pv.get_string("role", "island");
            pf.x = pv.get_number("x");
            pf.y = pv.get_number("y");
            pf.r = pv.get_number("r", 0.0);
            pf.hx = pv.get_number("hx", 0.0);
            pf.hy = pv.get_number("hy", 0.0);
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            pf.ux = u.x;
            pf.uy = u.y;
            e.platforms.push_back(pf);
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Platform pit;
            pit.kind = pv.get_string("kind", "circle");
            pit.role = "pit";
            pit.x = pv.get_number("x");
            pit.y = pv.get_number("y");
            pit.r = pv.get_number("r", 0.0);
            pit.hx = pv.get_number("hx", 0.0);
            pit.hy = pv.get_number("hy", 0.0);
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            pit.ux = u.x;
            pit.uy = u.y;
            e.pits.push_back(pit);
        }
    }

    int max_seat = -1;
    if (const auto* a = o.find("players"); a && a->is_array())
        for (const auto& p : a->arr_val)
            if (p.is_object()) max_seat = std::max(max_seat, static_cast<int>(p.get_int("seat", 0)));
    const int n = max_seat + 1;
    e.players.assign(n, PlayerState{});
    e.hit_cooldowns.assign(n, std::vector<int>(n, 0));

    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (!p.is_object()) continue;
            int seat = static_cast<int>(p.get_int("seat", 0));
            if (seat < 0 || seat >= n) continue;
            PlayerState& ps = e.players[seat];
            ps.seat = seat;
            ps.team = static_cast<int>(p.get_int("team", seat));
            ps.alive = p.get_bool("alive", true);
            ps.pos = {p.get_number("x"), p.get_number("y")};
            ps.vel = {p.get_number("vx"), p.get_number("vy")};
            ps.hp = p.get_number("hp", R.max_hp);
            ps.stamina = p.get_number("stamina", R.max_stamina);
            ps.stance = p.get_number("stance", 0.5);
            ps.slipping = p.get_bool("slipping", false);
            ps.slip_timer = ps.slipping ? R.slip_recovery_ticks : 0;
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            if (owner < 0 || owner >= n) continue;
            PlayerState& ps = e.players[owner];
            ps.alive = ps.alive && b.get_bool("alive", true);
            ps.ball_pos = {b.get_number("x"), b.get_number("y")};
            ps.ball_vel = {b.get_number("vx"), b.get_number("vy")};
            ps.ball_z = b.get_number("z", 0.65);
            ps.ball_vz = b.get_number("vz", 0.0);
            ps.embed_state = b.get_string("embed", "air");
            ps.extract_progress = b.get_number("extract", 0.0);
            ps.chain_wrap.clear();
            if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                for (const auto& wp : wr->arr_val) {
                    if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() &&
                        wp.arr_val[1].is_number())
                        ps.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                }
            }
            if (ps.embed_state == "pillar" || ps.embed_state == "wall") {
                double bd = 1e9;
                for (const auto& pil : e.pillars) {
                    double d = length(ps.ball_pos - Vec2{pil.x, pil.y}) - pil.r;
                    if (d < bd) {
                        bd = d;
                        ps.embed_pillar_pos = {pil.x, pil.y};
                        ps.has_embed_pillar = true;
                    }
                }
                for (const auto& w : e.walls) {
                    Vec2 mid = closest_on_segment(ps.ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                    double d = length(ps.ball_pos - mid) - w.r;
                    if (d < bd) {
                        bd = d;
                        ps.embed_pillar_pos = mid;
                        ps.has_embed_pillar = true;
                    }
                }
            }
        }
    }
    return e;
}

// ------------------------------------------------------------------ search --

Action decide(const Engine& base, int me, double budget_ms) {
    const auto t0 = Clock::now();
    const int n = static_cast<int>(base.players.size());
    Searcher S;
    S.base = &base;
    S.me = me;
    S.n = n;
    S.horizon = 13;
    S.acts.assign(n, Action{});
    S.work.rules = base.rules;
    S.work.platforms = base.platforms;
    S.work.pits = base.pits;

    if (!base.players[me].alive) return Action{};

    Action best = policy(base, me);
    double best_v = S.rollout(best, 3);
    {
        double v0 = S.rollout(Action{}, 3);
        if (v0 > best_v) {
            best_v = v0;
            best = Action{};
        }
    }
    const int hold = 3;

    // Edge guard: with a thin margin, a receding-horizon search keeps "planning" to step
    // away later while standing still. When in danger only accept actions that actually
    // move toward better ground.
    const PlayerState& mp = base.players[me];
    const double m_now = base.ground_margin(mp.pos);
    const bool danger = std::min(m_now, base.ground_margin(mp.pos + mp.vel * 0.30)) < 0.75;
    Vec2 escape{0.0, 0.0};
    double escape_m = m_now;
    if (danger) {
        for (int i = 0; i < 16; ++i) {
            double ang = kPi * 2.0 * (static_cast<double>(i) / 16.0);
            Vec2 c = {std::cos(ang), std::sin(ang)};
            double mm = base.ground_margin(mp.pos + c * 0.7);
            if (mm > escape_m + 0.10) {
                escape_m = mm;
                escape = c;
            }
        }
    }
    auto escaping = [&](const Action& a) {
        if (!danger || len2(escape) < 1e-6) return true;
        if (len2(Vec2{a.move_x, a.move_y}) < 1e-6) return false;
        return dot(normalize(Vec2{a.move_x, a.move_y}), escape) > 0.20;
    };

    struct Cand {
        double v;
        Action a;
    };
    std::vector<Cand> top;
    double best_esc_v = -1e18;
    Action best_esc;
    auto consider = [&](double v, const Action& a) {
        if (escaping(a) && v > best_esc_v) {
            best_esc_v = v;
            best_esc = a;
        }
        if (!escaping(a)) return;
        if (v <= best_v) return;
        best_v = v;
        best = a;
        top.push_back({v, a});
        std::sort(top.begin(), top.end(), [](const Cand& x, const Cand& y) { return x.v > y.v; });
        if (top.size() > 5) top.pop_back();
    };

    static double last_stance = 0.5;
    static bool have_last = false;
    bool done = false;
    auto try_act = [&](const Action& in) {
        if (done) return;
        if (ms_since(t0) > budget_ms) {
            done = true;
            return;
        }
        Action a = in;
        double v_hyst = 0.0;
        if (have_last) v_hyst = 4.0 * std::fabs(a.stance - last_stance);
        double ns = std::min(1.0, mp.stance + base.rules.stance_change_rate_per_sec / std::max(1, base.rules.tick_hz));
        double gn = lerp(base.rules.grip_light, base.rules.grip_braced, ns);
        a.whip_power = std::min(a.whip_power, std::max(0.0, (gn - 8.0) / base.rules.whip_max_impulse));
        a.reel_power = std::min(a.reel_power, std::max(0.0, (gn - 8.0) / base.rules.reel_max_impulse));
        consider(S.rollout(a, hold) - v_hyst, a);
    };

    // Candidate sets.
    std::vector<Vec2> dirs;
    for (int i = 0; i < 12; ++i) {
        double ang = kPi * 2.0 * (static_cast<double>(i) / 12.0);
        dirs.push_back({std::cos(ang), std::sin(ang)});
    }

    // Escape candidates first: when the budget runs out, surviving must already have been
    // searched. Braced (grip) and light (speed) variants of every direction.
    for (int i = 0; i < 8; ++i) {
        double ang = kPi * 2.0 * (static_cast<double>(i) / 8.0);
        for (double st : {1.0, 0.0}) {
            Action a;
            a.stance = st;
            a.move_x = std::cos(ang);
            a.move_y = std::sin(ang);
            try_act(a);
        }
    }

    // Archetype candidates: retreat braced, charge light, block the incoming hammer.
    {
        int tgt = -1;
        double bd = 1e18;
        for (int j = 0; j < n; ++j) {
            if (j == me || !base.players[j].alive) continue;
            double d = length(base.players[j].pos - base.players[me].pos);
            if (d < bd) { bd = d; tgt = j; }
        }
        if (tgt >= 0) {
            const PlayerState& mp = base.players[me];
            const PlayerState& t = base.players[tgt];
            Vec2 to_t = normalize(t.pos - mp.pos);
            Action retreat;
            retreat.stance = 1.0;
            Vec2 mv = safe_dir(base, mp, -to_t);
            retreat.move_x = mv.x;
            retreat.move_y = mv.y;
            try_act(retreat);

            Action charge;
            charge.stance = 0.15;
            mv = safe_dir(base, mp, to_t);
            charge.move_x = mv.x;
            charge.move_y = mv.y;
            Vec2 aim = normalize(t.pos + t.vel * 0.2 - mp.ball_pos, to_t);
            charge.whip_x = aim.x;
            charge.whip_y = aim.y;
            charge.whip_power = 0.9;
            try_act(charge);

            // Block: whip my ball into the fastest-closing enemy ball.
            int blk = -1;
            double bclosing = 5.0;
            for (int j = 0; j < n; ++j) {
                if (j == me || !base.players[j].alive) continue;
                const PlayerState& q = base.players[j];
                if (q.embed_state != "air") continue;
                Vec2 rel = mp.pos - q.ball_pos;
                double d = length(rel);
                if (d > 6.0) continue;
                double cl = dot(q.ball_vel, normalize(rel, {1.0, 0.0}));
                if (cl > bclosing) { bclosing = cl; blk = j; }
            }
            if (blk >= 0) {
                const PlayerState& q = base.players[blk];
                Vec2 meet = q.ball_pos + q.ball_vel * 0.15 - mp.ball_pos;
                if (len2(meet) > 1e-6) {
                    Action block;
                    block.stance = 0.9;
                    Vec2 w = normalize(meet);
                    block.whip_x = w.x;
                    block.whip_y = w.y;
                    block.whip_power = 1.0;
                    Vec2 mvb = safe_dir(base, mp, normalize(mp.pos - q.ball_pos, -to_t));
                    block.move_x = mvb.x;
                    block.move_y = mvb.y;
                    try_act(block);
                }
            }
        }
    }

    for (int sweep = 0; sweep < 2; ++sweep) {
        // --- whip direction / power
        {
            Action base_act = best;
            try_act([&] {
                Action a = base_act;
                a.whip_power = 0.0;
                return a;
            }());
            for (const auto& d : dirs) {
                for (double pw : (sweep == 0 ? std::vector<double>{1.0, 0.6} : std::vector<double>{1.0})) {
                    Action a = base_act;
                    a.whip_x = d.x;
                    a.whip_y = d.y;
                    a.whip_power = pw;
                    try_act(a);
                }
            }
            // Aimed shots with different lead times against the nearest enemy.
            int tgt = -1;
            double bd = 1e18;
            for (int j = 0; j < n; ++j) {
                if (j == me || !base.players[j].alive) continue;
                double d = length(base.players[j].pos - base.players[me].pos);
                if (d < bd) { bd = d; tgt = j; }
            }
            if (tgt >= 0) {
                const PlayerState& t = base.players[tgt];
                for (double lead : (sweep == 0 ? std::vector<double>{0.0, 0.15, 0.30, 0.45}
                                               : std::vector<double>{0.0, 0.25})) {
                    Vec2 aim = t.pos + t.vel * lead - base.players[me].ball_pos;
                    if (len2(aim) < 1e-6) continue;
                    Vec2 w = normalize(aim);
                    for (double pw : (sweep == 0 ? std::vector<double>{1.0, 0.7} : std::vector<double>{1.0})) {
                        Action a = base_act;
                        a.whip_x = w.x;
                        a.whip_y = w.y;
                        a.whip_power = pw;
                        try_act(a);
                    }
                }
            }
            if (ms_since(t0) > budget_ms) break;
        }
        // --- move direction
        {
            Action base_act = best;
            try_act([&] {
                Action a = base_act;
                a.move_x = 0.0;
                a.move_y = 0.0;
                return a;
            }());
            for (int i = 0; i < 8; ++i) {
                double ang = kPi * 2.0 * (static_cast<double>(i) / 8.0);
                Action a = base_act;
                a.move_x = std::cos(ang);
                a.move_y = std::sin(ang);
                try_act(a);
            }
            if (ms_since(t0) > budget_ms) break;
        }
        // --- stance
        for (double st : {0.0, 0.35, 0.65, 1.0}) {
            Action a = best;
            a.stance = st;
            try_act(a);
        }
        // --- reel
        for (double rp : {0.0, 0.35, 0.75, 1.0}) {
            Action a = best;
            a.reel_power = rp;
            try_act(a);
        }
        if (done) break;
    }
    // Re-rank the best few candidates on a longer horizon: most deaths are falls that a
    // 0.65 s window cannot see coming.
    if (!top.empty() && ms_since(t0) < budget_ms + 1.5) {
        S.horizon = 24;
        double best_final = -1e18;
        for (const auto& c : top) {
            if (ms_since(t0) > budget_ms + 1.5) break;
            double v = S.rollout(c.a, hold);
            double sc = 0.45 * c.v + 0.55 * v;
            if (sc > best_final) {
                best_final = sc;
                best = c.a;
            }
        }
    }
    if (best_esc_v > -1.0e5) best = best_esc;
    // Embedded ball: the search keeps interrupting the 0.4 s continuous reel (it sees no
    // short-horizon payoff), so the ball stays stuck ~48% of my ticks. Braced extraction does
    // not drag me, and while slipping the engine ignores the reel anyway, so commit to it.
    if (base.players[me].embed_state != "air") {
        best.stance = 1.0;
        best.reel_power = 1.0;
        best.whip_power = 0.0;
    }
    last_stance = best.stance;
    have_last = true;
    return best;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    uint64_t seed = 0;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                rules = Rules::from_json(*rv);
            seed = static_cast<uint64_t>(msg.get_int("seed", 0));
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                int seat = static_cast<int>(obs->get_int("seat", 0));
                Engine eng = build_engine(*obs, rules, seed);
                if (seat >= 0 && seat < static_cast<int>(eng.players.size()))
                    act = decide(eng, seat, 9.0);
            }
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
