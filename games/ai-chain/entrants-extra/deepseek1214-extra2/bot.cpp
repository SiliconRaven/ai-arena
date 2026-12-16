// AI Chain Arena bot - predictive physics planner using the reference engine.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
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
            Platform pf;
            pf.kind = pv.get_string("kind", "circle");
            pf.role = pv.get_string("role", "island");
            pf.x = pv.get_number("x");
            pf.y = pv.get_number("y");
            pf.r = pv.get_number("r");
            pf.hx = pv.get_number("hx");
            pf.hy = pv.get_number("hy");
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            pf.ux = u.x;
            pf.uy = u.y;
            v.platforms.push_back(pf);
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Platform pf;
            pf.kind = pv.get_string("kind", "circle");
            pf.role = "pit";
            pf.x = pv.get_number("x");
            pf.y = pv.get_number("y");
            pf.r = pv.get_number("r");
            pf.hx = pv.get_number("hx");
            pf.hy = pv.get_number("hy");
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            pf.ux = u.x;
            pf.uy = u.y;
            v.pits.push_back(pf);
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& p : a->arr_val)
            if (p.is_object())
                v.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& w : a->arr_val)
            if (w.is_object())
                v.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                   w.get_number("y2"), w.get_number("r", 0.8)});
    }
    std::vector<int> seat_order;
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
        std::sort(v.players.begin(), v.players.end(),
                  [](const PlayerState& a, const PlayerState& b) { return a.seat < b.seat; });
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
                pl.chain_wrap.clear();
                if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                    for (const auto& wp : wr->arr_val) {
                        if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() &&
                            wp.arr_val[1].is_number()) {
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                        }
                    }
                }
                break;
            }
        }
    }
    return v;
}

Engine make_engine(const Obs& v, const Rules& rules) {
    Engine e;
    e.rules = rules;
    e.tick = v.tick;
    e.finished = false;
    e.arena_radius = v.arena_radius;
    e.platforms = v.platforms;
    e.pits = v.pits;
    e.pillars = v.pillars;
    e.walls = v.walls;
    e.players = v.players;
    const int n = static_cast<int>(e.players.size());
    e.hit_cooldowns.assign(n, std::vector<int>(n, 0));
    e.last_events.clear();
    for (auto& p : e.players) {
        p.slip_timer = p.slipping ? rules.slip_recovery_ticks : 0;
        p.has_embed_pillar = false;
        p.embed_pillar_pos = {0.0, 0.0};
        p.whip_power_eff = 0.0;
        p.reel_power_eff = 0.0;
        p.last_attacker = -1;
        p.last_hit_tick = -9999;
        p.last_toucher = -1;
        p.last_touch_tick = -9999;
    }
    return e;
}

double clampd(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }

Vec2 coast_move(const PlayerState& p, const Rules& r) {
    double stance = clampd(p.stance, 0.0, 1.0);
    double accel = p.slipping ? r.move_accel_braced * 0.65
                              : lerp(r.move_accel_light, r.move_accel_braced, stance);
    double drag = p.slipping ? r.slip_drag : lerp(r.ground_drag_light, r.ground_drag_braced, stance);
    if (accel < 1e-6 || drag < 1e-6) return {0.0, 0.0};
    Vec2 want = p.vel * (drag / accel);
    double l = length(want);
    if (l > 1.0) want = want / l;
    return want;
}

Vec2 best_safe_dir(const Engine& e, const PlayerState& me) {
    Vec2 best = normalize(-me.pos, {1.0, 0.0});
    double best_score = -1e9;
    for (int i = 0; i < 24; ++i) {
        double a = 6.28318530717958647692 * static_cast<double>(i) / 24.0;
        Vec2 d = {std::cos(a), std::sin(a)};
        double m1 = e.ground_margin(me.pos + d * 1.0);
        double m2 = e.ground_margin(me.pos + d * 2.2);
        double m3 = e.ground_margin(me.pos + d * 3.5);
        double sc = std::min(m1, std::min(m2 * 1.1, m3 * 1.2));
        if (!e.is_on_ground(me.pos + d * 1.0)) sc -= 10.0;
        if (!e.is_on_ground(me.pos + d * 2.2)) sc -= 15.0;
        sc += 0.08 * dot(d, normalize(-me.pos, {0.0, 0.0}));
        if (sc > best_score) {
            best_score = sc;
            best = d;
        }
    }
    return best;
}

struct Candidate {
    Action act;
    int tail = 0;  // 0: keep move+stance, no whip/reel; 1: keep all; 2: keep move+stance+reel
};

void add_move(std::vector<Vec2>& moves, const Vec2& m) {
    Vec2 u = {m.x, m.y};
    double l = length(u);
    if (l < 1e-6) {
        for (const auto& x : moves)
            if (length(x) < 1e-6) return;
        moves.push_back({0.0, 0.0});
        return;
    }
    u = u / l;
    for (const auto& x : moves)
        if (length(x) > 0.1 && dot(x, u) > 0.985) return;
    moves.push_back(u);
}

double obstacle_clearance(const Engine& e, const Vec2& p, double radius) {
    double best = 1e9;
    for (const auto& pil : e.pillars)
        best = std::min(best, length(p - Vec2{pil.x, pil.y}) - pil.r - radius);
    for (const auto& w : e.walls) {
        Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
        best = std::min(best, length(p - q) - w.r - radius);
    }
    return best;
}

struct NavField {
    static constexpr int N = 65;
    static constexpr double STEP = 0.5;
    static constexpr double EXT = 16.0;
    std::vector<int> dist;
    bool ok = false;

    void build(const Engine& e, const Vec2& goal, double player_r) {
        dist.assign(N * N, -1);
        std::vector<unsigned char> valid(N * N, 0);
        for (int gy = 0; gy < N; ++gy) {
            for (int gx = 0; gx < N; ++gx) {
                Vec2 p{-EXT + gx * STEP, -EXT + gy * STEP};
                if (!e.is_on_ground(p)) continue;
                double oclr = obstacle_clearance(e, p, player_r * 0.75);
                if (oclr < 0.0) continue;
                valid[gy * N + gx] = 1;
            }
        }
        int gx0 = static_cast<int>(std::llround((goal.x + EXT) / STEP));
        int gy0 = static_cast<int>(std::llround((goal.y + EXT) / STEP));
        gx0 = std::max(0, std::min(N - 1, gx0));
        gy0 = std::max(0, std::min(N - 1, gy0));
        int best = -1;
        double bd = 1e9;
        int rad = 5;
        for (int gy = std::max(0, gy0 - rad); gy <= std::min(N - 1, gy0 + rad); ++gy) {
            for (int gx = std::max(0, gx0 - rad); gx <= std::min(N - 1, gx0 + rad); ++gx) {
                int id = gy * N + gx;
                if (!valid[id]) continue;
                Vec2 p{-EXT + gx * STEP, -EXT + gy * STEP};
                double d = len2(p - goal);
                if (d < bd) {
                    bd = d;
                    best = id;
                }
            }
        }
        if (best < 0) {
            ok = false;
            return;
        }
        ok = true;
        std::vector<int> q;
        q.reserve(N * N);
        dist[best] = 0;
        q.push_back(best);
        const int dx8[8] = {1, -1, 1, -1, 1, -1, 0, 0};
        const int dy8[8] = {1, -1, -1, 1, 0, 0, 1, -1};
        size_t head = 0;
        while (head < q.size()) {
            int id = q[head++];
            int x = id % N, y = id / N;
            int cd = dist[id];
            for (int k = 0; k < 8; ++k) {
                int nx = x + dx8[k], ny = y + dy8[k];
                if (nx < 0 || ny < 0 || nx >= N || ny >= N) continue;
                int nid = ny * N + nx;
                if (!valid[nid] || dist[nid] >= 0) continue;
                if (dx8[k] != 0 && dy8[k] != 0) {
                    if (!valid[y * N + nx] || !valid[ny * N + x]) continue;
                }
                dist[nid] = cd + ((dx8[k] != 0 && dy8[k] != 0) ? 14 : 10);
                q.push_back(nid);
            }
        }
    }

    double query(const Vec2& p) const {
        if (!ok) return 1e6;
        int gx = static_cast<int>(std::llround((p.x + EXT) / STEP));
        int gy = static_cast<int>(std::llround((p.y + EXT) / STEP));
        gx = std::max(0, std::min(N - 1, gx));
        gy = std::max(0, std::min(N - 1, gy));
        int best = 1e6;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                int nx = gx + dx, ny = gy + dy;
                if (nx < 0 || ny < 0 || nx >= N || ny >= N) continue;
                int d = dist[ny * N + nx];
                if (d >= 0 && d < best) best = d;
            }
        }
        return (best >= 1000000) ? 1e6 : best * 0.05;  // convert to metres (10 units per 0.5m)
    }

    Vec2 direction(const Vec2& p) const {
        if (!ok) return {0.0, 0.0};
        double d0 = query(p);
        Vec2 best{0.0, 0.0};
        double bd = d0;
        for (int k = 0; k < 16; ++k) {
            double a = 6.28318530717958647692 * static_cast<double>(k) / 16.0;
            Vec2 dir{std::cos(a), std::sin(a)};
            double d = query(p + dir * 0.8);
            if (d < bd - 1e-6) {
                bd = d;
                best = dir;
            }
        }
        return best;
    }
};

struct Ctx {
    int me = 0;
    int target = -1;
    std::vector<int> enemies;
    bool ball_over_void_low = false;
    bool ball_on_ground = true;
    bool embedded = false;
    bool threat = false;
    Vec2 threat_dir{0.0, 0.0};
    Vec2 target_pred{0.0, 0.0};
    const NavField* nav = nullptr;
};

double eval_candidate(const Engine& base, const Candidate& cand, const Ctx& ctx, const Rules& rules,
                      int horizon, std::vector<Action>& acts) {
    Engine sim = base;
    const int n = static_cast<int>(sim.players.size());
    const int mi = ctx.me;
    if (mi < 0 || mi >= n) return -1e9;
    double score = 0.0;
    double own_dmg = 0.0, foe_dmg = 0.0;
    double kills = 0.0;
    double min_margin = 1e9;
    bool died = false;
    int died_step = 0;
    if (static_cast<int>(acts.size()) != n) acts.resize(n);

    for (int step = 0; step < horizon; ++step) {
        for (int i = 0; i < n; ++i) {
            if (i == mi) {
                if (step == 0) {
                    acts[i] = cand.act;
                } else {
                    Action a = cand.act;
                    if (cand.tail == 0 || cand.tail == 2) {
                        a.whip_power = 0.0;
                        a.whip_x = 0.0;
                        a.whip_y = 0.0;
                    }
                    if (cand.tail == 0 || cand.tail == 1) a.reel_power = 0.0;
                    acts[i] = a;
                }
            } else {
                Action a;
                if (sim.players[i].alive) {
                    Vec2 m = coast_move(sim.players[i], rules);
                    a.move_x = m.x;
                    a.move_y = m.y;
                    a.stance = sim.players[i].stance;
                } else {
                    a.stance = sim.players[i].stance;
                }
                acts[i] = a;
            }
        }
        sim.step(acts);

        for (const auto& ev : sim.last_events) {
            if (ev.type == "ball_hit" || ev.type == "wall_hit") {
                if (ev.target == mi && ev.actor != mi) own_dmg += ev.value;
                else if (ev.actor == mi && ev.target >= 0 && ev.target != mi) foe_dmg += ev.value;
            } else if (ev.type == "ko") {
                if (ev.target == mi) died = true;
                if (ev.actor == mi && ev.target != mi) kills += 1.0;
            }
        }
        if (!sim.players[mi].alive) {
            died = true;
            died_step = step + 1;
            break;
        }
        const PlayerState& p = sim.players[mi];
        double margin = sim.ground_margin(p.pos);
        min_margin = std::min(min_margin, margin);
        score += 3.0 * std::min(margin, 1.5) + 1.5 * std::max(0.0, std::min(margin, 4.0) - 1.5);
        if (margin < 0.22) score -= 130.0 * (0.22 - margin);
        else if (margin < 0.85) score -= 5.0 * (0.85 - margin);
        bool bg = (p.embed_state == "ground") ? true : sim.is_on_ground(p.ball_pos);
        if (p.ball_z < 0.0) {
            score -= 25.0 + 45.0 * (-p.ball_z);
        } else if (!bg) {
            score -= 10.0;
            if (p.ball_z < 0.18) score -= 150.0 * (0.18 - p.ball_z) + 20.0;
            else if (p.ball_z < 0.48) score -= 15.0;
        } else if (p.ball_z < 0.06) {
            score -= 1.5;
        }
        if (p.embed_state != "air") {
            if (p.embed_state == "ground") score -= 6.0;
            else score -= 48.0;
            score += 8.0 * p.extract_progress;
        } else if (p.ball_z > 0.25) {
            score += 1.2;
        }
        if (p.slipping) score -= 12.0;
        score -= 0.012 * (100.0 - p.stamina);
        if (p.stamina < 14.0) score -= 0.15 * (14.0 - p.stamina);
        double oclr = obstacle_clearance(sim, p.pos, rules.player_radius);
        if (oclr < 0.55) score -= 22.0 * (0.55 - std::max(0.0, oclr));
        if (margin < 1.2) score -= 7.0 * std::max(0.0, 0.80 - p.stance);
        bool near_foe = false;
        for (int ej : ctx.enemies) {
            if (ej >= 0 && ej < n && sim.players[ej].alive &&
                length(sim.players[ej].pos - p.pos) < 8.5) {
                near_foe = true;
                break;
            }
        }
        if (near_foe && p.stance < 0.58) score -= 8.0 * (0.58 - p.stance);
        if (ctx.nav && ctx.nav->ok) {
            double nd = ctx.nav->query(p.pos);
            if (nd < 1e5) {
                double nav_cost = 1.2 * std::min(nd, 2.5) + 4.0 * std::max(0.0, nd - 2.5);
                score -= nav_cost;
            }
        }
        if (ctx.target >= 0 && ctx.target < n && sim.players[ctx.target].alive) {
            const PlayerState& t = sim.players[ctx.target];
            double dt = length(t.pos - p.pos);
            if (dt < 2.0) score -= 0.35 * (2.0 - dt);
            double db = length(t.pos - p.ball_pos);
            if (db > 2.0) score -= 0.10 * std::min(db - 2.0, 5.0);
        }
        if (step == horizon - 1 && sim.finished) break;
    }
    if (died) {
        return -1.0e5 + 120.0 * died_step + 0.35 * score + 40.0 * std::min(min_margin, 2.0) +
               30.0 * std::max(0.0, std::min(min_margin, 4.0) - 2.0) - 3.2 * own_dmg + 20.0 * kills;
    }
    score -= 3.2 * own_dmg;
    score += 1.55 * foe_dmg;
    score += 75.0 * kills;
    score += 4.0 * std::min(min_margin, 2.0) + 2.0 * std::max(0.0, std::min(min_margin, 4.0) - 2.0);
    score -= 0.018 * (100.0 - sim.players[mi].stamina);
    return score;
}

Action decide_obs(const Obs& obs, const Rules& rules, const Engine& base) {
    const int n = static_cast<int>(base.players.size());
    int mi = -1;
    for (int i = 0; i < n; ++i)
        if (base.players[i].seat == obs.seat) mi = i;
    if (mi < 0 || !base.players[mi].alive) return Action{};

    const PlayerState& me = base.players[mi];
    Ctx ctx;
    ctx.me = mi;

    // Choose target: nearest weighted by low HP and edge vulnerability.
    double best = 1e9;
    for (int i = 0; i < n; ++i) {
        const auto& p = base.players[i];
        if (i == mi || !p.alive || p.team == me.team) continue;
        ctx.enemies.push_back(i);
        double d = length(p.pos - me.pos);
        double em = base.ground_margin(p.pos);
        double eoc = obstacle_clearance(base, p.pos, rules.player_radius);
        double wall_bonus = (eoc < 0.7) ? 2.0 * (0.7 - std::max(0.0, eoc)) : 0.0;
        double vuln = 0.055 * p.hp + 2.5 * clampd(0.9 - em, 0.0, 0.9) -
                      4.0 * (p.embed_state != "air" ? 1.0 : 0.0) - wall_bonus;
        double sc = d + vuln;
        if (sc < best) {
            best = sc;
            ctx.target = i;
        }
    }
    const PlayerState* target = (ctx.target >= 0) ? &base.players[ctx.target] : nullptr;
    ctx.ball_on_ground = base.is_on_ground(me.ball_pos);
    ctx.ball_over_void_low =
        (me.ball_z < -0.03) ||
        (!ctx.ball_on_ground &&
         (me.ball_z < 0.60 || (me.ball_z < 1.05 && me.ball_vz < -0.3)));
    ctx.embedded = (me.embed_state != "air");

    // Incoming threat detection (enemy ball heading toward us fast).
    for (int idx : ctx.enemies) {
        const auto& e = base.players[idx];
        if (e.embed_state != "air" || e.ball_z < -0.5) continue;
        Vec2 bv = e.ball_vel;
        double sp = length(bv);
        if (sp < 5.5) continue;
        double t = dot(me.pos - e.ball_pos, bv) / std::max(1e-6, len2(bv));
        t = clampd(t, 0.0, 0.45);
        Vec2 closest = e.ball_pos + bv * t;
        if (length(closest - me.pos) < 2.1 && t < 0.38) {
            ctx.threat = true;
            ctx.threat_dir = normalize(bv, {1.0, 0.0});
        }
    }

    NavField nav;
    nav.build(base, {0.0, 0.0}, rules.player_radius);
    if (nav.ok) ctx.nav = &nav;

    bool enemy_near = false;
    double nearest_enemy_dist = 1e9;
    for (int idx : ctx.enemies) {
        double ed = length(base.players[idx].pos - me.pos);
        nearest_enemy_dist = std::min(nearest_enemy_dist, ed);
        if (ed <= 9.0) enemy_near = true;
    }
    std::vector<Vec2> moves;
    add_move(moves, {0.0, 0.0});
    if (ctx.threat) {
        add_move(moves, Vec2{-ctx.threat_dir.y, ctx.threat_dir.x});
        add_move(moves, Vec2{ctx.threat_dir.y, -ctx.threat_dir.x});
        add_move(moves, -ctx.threat_dir);
    }
    if (ctx.nav && ctx.nav->ok) {
        Vec2 nd = ctx.nav->direction(me.pos);
        add_move(moves, nd);
    }
    if (target) {
        Vec2 toT = target->pos - me.pos;
        add_move(moves, toT);
        add_move(moves, -toT);
        Vec2 perp = {-toT.y, toT.x};
        add_move(moves, perp);
        add_move(moves, -perp);
    }
    add_move(moves, -me.pos);
    add_move(moves, best_safe_dir(base, me));
    add_move(moves, me.pos - me.ball_pos);
    if (length(me.vel) > 1.2) add_move(moves, -me.vel);
    // Add compass ring for unwrapped navigation around pits/obstacles.
    for (int k = 0; k < 8; ++k) {
        double a = 6.28318530717958647692 * static_cast<double>(k) / 8.0;
        add_move(moves, {std::cos(a), std::sin(a)});
    }

    std::vector<Candidate> cands;
    cands.reserve(180);
    auto push_cand = [&](const Action& a, int tail) {
        if (a.stance < 0.0 || !std::isfinite(a.stance)) return;
        Candidate c;
        c.act = a;
        c.tail = tail;
        cands.push_back(c);
    };
    auto make_act = [&](const Vec2& mv, double stance, const Vec2& wdir, double wpow, double reel) {
        Action a;
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = stance;
        a.whip_power = wpow;
        if (wpow > 0.001) {
            Vec2 wn = normalize(wdir, {1.0, 0.0});
            a.whip_x = wn.x;
            a.whip_y = wn.y;
        }
        a.reel_power = reel;
        return a;
    };

    int horizon = 5;
    {
        double m0 = base.ground_margin(me.pos);
        if (m0 < 0.95 || length(me.vel) > 4.2 || me.slipping || !ctx.ball_on_ground ||
            me.ball_z < 0.35 || enemy_near)
            horizon = 6;
    }

    // Embedded: brace until the extract stance threshold is reached, then extract.
    // If an enemy ball is about to hit us, compare extracting with dodging at full mobility.
    if (ctx.embedded) {
        horizon = ctx.threat ? 6 : 3;
        double dt = 1.0 / std::max(1, rules.tick_hz);
        double step_prog = dt / std::max(1e-6, rules.extract_duration_sec);
        double rem = std::max(0.0, 1.0 - me.extract_progress);
        int rem_ticks = std::max(1, static_cast<int>(std::ceil((rem - 1e-6) / step_prog)));
        double need = rem_ticks * rules.reel_stamina_cost_per_sec * dt + 0.30;
        bool ready = (me.stance >= rules.extract_stance_min - 1e-6) && (me.stamina >= need) &&
                     !me.slipping;
        double rp = ready ? 1.0 : 0.0;
        for (const auto& mv : moves) {
            push_cand(make_act(mv, 1.0, {0, 0}, 0.0, rp), 1);
            if (ctx.threat && ready) {
                push_cand(make_act(mv, 1.0, {0, 0}, 0.0, 0.0), 0);
                push_cand(make_act(mv, 0.75, {0, 0}, 0.0, 0.0), 0);
            }
        }
    } else if (ctx.ball_over_void_low) {
        // Emergency ball rescue: brace, move away from ball/edge, lift with reel or whip toward land.
        horizon = 7;
        Vec2 landed = normalize(me.pos - me.ball_pos, -me.ball_pos);
        std::vector<Vec2> rescue_moves;
        add_move(rescue_moves, {0.0, 0.0});
        add_move(rescue_moves, me.pos - me.ball_pos);
        add_move(rescue_moves, -me.pos);
        add_move(rescue_moves, best_safe_dir(base, me));
        add_move(rescue_moves, landed);
        if (target) add_move(rescue_moves, normalize(target->pos - me.pos));
        if (ctx.nav && ctx.nav->ok) add_move(rescue_moves, ctx.nav->direction(me.pos));
        if (ctx.threat) {
            add_move(rescue_moves, Vec2{-ctx.threat_dir.y, ctx.threat_dir.x});
            add_move(rescue_moves, Vec2{ctx.threat_dir.y, -ctx.threat_dir.x});
            add_move(rescue_moves, -ctx.threat_dir);
        }
        if (length(me.vel) > 1.0) add_move(rescue_moves, -me.vel);
        const double reels[6] = {0.22, 0.36, 0.52, 0.72, 0.88, 1.0};
        for (const auto& mv : rescue_moves) {
            for (double rp : reels) push_cand(make_act(mv, 1.0, {0, 0}, 0.0, rp), 1);
            // Whip ball back toward our body / land and lift it; repeat so low stamina recovers too.
            for (double wp : {0.65, 0.95}) {
                push_cand(make_act(mv, 1.0, landed, wp, 0.0), 1);
            }
            push_cand(make_act(mv, 1.0, {0, 0}, 0.0, 0.0), 0);
        }
    } else {
        // Hard deadlock breaker: stationary ball resting just inside embed range.
        double dead_bd = length(me.ball_pos - me.pos);
        if (me.ball_z < 0.10 && dead_bd < 2.60 && length(me.ball_vel) < 1.2 &&
            length(me.vel) < 1.0) {
            Action a;
            Vec2 dir = normalize(me.pos - me.ball_pos, normalize(-me.ball_pos, {1.0, 0.0}));
            a.stance = 0.95;
            a.whip_x = dir.x;
            a.whip_y = dir.y;
            a.whip_power = 0.95;
            a.move_x = dir.x;
            a.move_y = dir.y;
            return a;
        }
        // Base movement / bracing / travel modes.
        for (const auto& mv : moves) {
            push_cand(make_act(mv, 0.92, {0, 0}, 0.0, 0.0), 0);
            push_cand(make_act(mv, 0.65, {0, 0}, 0.0, 0.0), 0);
            if (!enemy_near) push_cand(make_act(mv, 0.42, {0, 0}, 0.0, 0.0), 0);
        }
        if (target) {
            Vec2 toT = target->pos - me.pos;
            double target_dist = length(toT);
            bool can_reach_target = (target_dist <= rules.chain_length + 2.0) && (me.stamina >= 4.0);
            Vec2 move_sub[6];
            int nm = 0;
            auto addm = [&](Vec2 m) {
                Vec2 u = normalize(m, {0.0, 0.0});
                for (int k = 0; k < nm; ++k)
                    if (dot(move_sub[k], u) > 0.985) return;
                if (length(u) > 1e-6 && nm < 6) move_sub[nm++] = u;
            };
            addm({0.0, 0.0});
            addm(toT);
            addm(-me.pos);
            addm(best_safe_dir(base, me));
            if (ctx.nav && ctx.nav->ok) addm(ctx.nav->direction(me.pos));
            Vec2 perp = {-toT.y, toT.x};
            addm(perp);
            addm(-perp);

            if (can_reach_target) {
                // Attack whip aims, lead target motion.
                struct Aim { Vec2 dir; };
                std::vector<Vec2> aims;
                double leads[3] = {0.04, 0.16, 0.30};
                for (double ld : leads) {
                    Vec2 pred = target->pos + target->vel * ld;
                    aims.push_back(normalize(pred - me.ball_pos, toT));
                }
                // velocity-compensated aim
                {
                    Vec2 pred = target->pos + target->vel * 0.20;
                    Vec2 rel = pred - (me.ball_pos + me.ball_vel * 0.10);
                    aims.push_back(normalize(rel, toT));
                }
                // Offset aims to curve around the opponent's blocking ball.
                std::vector<Vec2> offset_aims;
                {
                    Vec2 pred = target->pos + target->vel * 0.16;
                    Vec2 basev = pred - me.ball_pos;
                    double reach_off = clampd(length(basev) * 0.30, 0.9, 2.3);
                    Vec2 bp = normalize({-basev.y, basev.x}, {1.0, 0.0});
                    for (double sd : {-1.0, 1.0}) {
                        Vec2 pnt = pred + bp * (sd * reach_off);
                        Vec2 rel = pnt - (me.ball_pos + me.ball_vel * 0.05);
                        offset_aims.push_back(normalize(rel, normalize(pnt - me.ball_pos, toT)));
                    }
                    Vec2 pred2 = target->pos + target->vel * 0.04;
                    Vec2 basev2 = pred2 - me.ball_pos;
                    Vec2 bp2 = normalize({-basev2.y, basev2.x}, {1.0, 0.0});
                    for (double sd : {-1.0, 1.0}) {
                        Vec2 pnt = pred2 + bp2 * (sd * clampd(length(basev2) * 0.32, 1.0, 2.4));
                        offset_aims.push_back(normalize(pnt - me.ball_pos, toT));
                    }
                }
                for (size_t ai = 0; ai < aims.size(); ++ai) {
                    Vec2 aim = aims[ai];
                    Vec2 rec = normalize(aim, {0.0, 0.0});
                    Vec2 sub2[7];
                    int ns = 0;
                    auto adds = [&](Vec2 m) {
                        Vec2 u = normalize(m, {0.0, 0.0});
                        for (int k = 0; k < ns; ++k)
                            if (dot(sub2[k], u) > 0.985) return;
                        if (length(u) > 1e-6 && ns < 7) sub2[ns++] = u;
                    };
                    adds({0.0, 0.0});
                    adds(rec);  // counter recoil
                    adds(toT);
                    adds(-me.pos);
                    adds(best_safe_dir(base, me));
                    adds({-toT.y, toT.x});
                    adds({toT.y, -toT.x});
                    for (int k = 0; k < ns; ++k) {
                        push_cand(make_act(sub2[k], 0.98, aim, 0.95, 0.0), 1);
                    }
                }
                for (const Vec2& aim : offset_aims) {
                    Vec2 rec = normalize(aim, {0.0, 0.0});
                    Vec2 sub3[5];
                    int ns = 0;
                    auto adds3 = [&](Vec2 m) {
                        Vec2 u = normalize(m, {0.0, 0.0});
                        for (int k = 0; k < ns; ++k)
                            if (dot(sub3[k], u) > 0.985) return;
                        if (length(u) > 1e-6 && ns < 5) sub3[ns++] = u;
                    };
                    adds3({0.0, 0.0});
                    adds3(rec);
                    adds3(toT);
                    adds3(-me.pos);
                    adds3(best_safe_dir(base, me));
                    for (int k = 0; k < ns; ++k) {
                        push_cand(make_act(sub3[k], 0.98, aim, 0.95, 0.0), 1);
                    }
                }
            }

            double bd = length(me.ball_pos - me.pos);
            // Lift / keep ball airborne while nudging toward target (or safe direction).
            if (me.ball_z < 0.24 && bd < 2.75) {
                Vec2 lift_aim = normalize(target->pos - me.ball_pos, normalize(-me.pos));
                for (int k = 0; k < std::min(nm, 4); ++k) {
                    push_cand(make_act(move_sub[k], 0.95, lift_aim, 0.95, 0.0), 1);
                }
                // Deadlock rescue: ball resting just inside min-embed distance. Kick it toward center/player.
                if (me.ball_z < 0.10 && length(me.ball_vel) < 1.5) {
                    Vec2 safe_dirs[2] = {normalize(-me.ball_pos, {1.0, 0.0}),
                                         normalize(me.pos - me.ball_pos, {1.0, 0.0})};
                    for (const Vec2& ld : safe_dirs) {
                        for (int k = 0; k < std::min(nm, 3); ++k) {
                            push_cand(make_act(move_sub[k], 0.95, ld, 0.95, 0.0), 1);
                        }
                    }
                }
            }
            // Combat reel: keep the ball close and ready to swing, or pull a low ball up.
            if (bd > 2.5 || me.ball_z < 0.45) {
                for (int k = 0; k < std::min(nm, 5); ++k) {
                    push_cand(make_act(move_sub[k], 1.0, {0, 0}, 0.0, 0.85), 1);
                }
            }
        }

        // Block/intercept incoming enemy ball with our own ball.
        if (ctx.threat) {
            for (int idx : ctx.enemies) {
                const auto& e = base.players[idx];
                if (e.embed_state != "air") continue;
                for (double tt : {0.08, 0.20}) {
                    Vec2 bp = e.ball_pos + e.ball_vel * tt;
                    Vec2 aim = normalize(bp - me.ball_pos, normalize(me.pos - e.ball_pos));
                    for (int k = 0; k < std::min(static_cast<int>(moves.size()), 6); ++k) {
                        push_cand(make_act(moves[k], 1.0, aim, 1.0, 0.0), 0);
                    }
                }
            }
        }
    }

    if (cands.empty()) {
        Action a;
        a.stance = 0.9;
        return a;
    }

    double best_score = -1e18;
    Action best_act = cands[0].act;
    double second = -1e18;
    std::vector<Action> local_acts;
    // Reserve scratch reused but eval_candidate needs its own act buffer? It writes, fine single thread.
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        double sc = eval_candidate(base, cands[ci], ctx, rules, horizon, local_acts);
        if (sc > best_score) {
            second = best_score;
            best_score = sc;
            best_act = cands[ci].act;
        } else if (sc > second) {
            second = sc;
        }
    }
    (void)second;
    return best_act;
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
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n'
                      << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                Obs parsed = parse_obs(*obs);
                Engine base = make_engine(parsed, rules);
                act = decide_obs(parsed, rules, base);
            }
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("act");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            r["turn"] = chain_json::Value::make_int(turn);
            r["act"] = act.to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n'
                      << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
