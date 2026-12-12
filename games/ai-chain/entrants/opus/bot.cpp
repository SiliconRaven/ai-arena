// AI Chain Arena bot: receding-horizon forward simulation with the official engine.
#include <cmath>
#include <ctime>
#include <iostream>
#include <limits>
#include <queue>
#include <utility>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

double cpu_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

uint64_t g_rng = 0x1234567ULL;
double urand() { return (splitmix64(g_rng) >> 11) * (1.0 / 9007199254740992.0); }

Platform parse_shape(const chain_json::Value& pv, const std::string& role_default) {
    Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
    Platform p;
    p.kind = pv.get_string("kind", "circle");
    p.role = pv.get_string("role", role_default);
    p.x = pv.get_number("x");
    p.y = pv.get_number("y");
    p.r = pv.get_number("r");
    p.hx = pv.get_number("hx");
    p.hy = pv.get_number("hy");
    p.ux = u.x;
    p.uy = u.y;
    return p;
}

// Build an engine snapshot from the observation. Returns my index in players.
int build_engine(Engine& e, const Rules& rules, const chain_json::Value& o) {
    e.rules = rules;
    e.tick = static_cast<int>(o.get_int("tick", 0));
    e.finished = false;
    e.arena_radius = o.get_number("arena_radius", rules.initial_radius);
    e.platforms.clear();
    e.pits.clear();
    e.pillars.clear();
    e.walls.clear();
    e.players.clear();
    if (const auto* a = o.find("platforms"); a && a->is_array())
        for (const auto& pv : a->arr_val)
            if (pv.is_object()) e.platforms.push_back(parse_shape(pv, "island"));
    if (const auto* a = o.find("pits"); a && a->is_array())
        for (const auto& pv : a->arr_val)
            if (pv.is_object()) {
                Platform p = parse_shape(pv, "pit");
                p.role = "pit";
                e.pits.push_back(p);
            }
    if (const auto* a = o.find("pillars"); a && a->is_array())
        for (const auto& p : a->arr_val)
            if (p.is_object()) e.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    if (const auto* a = o.find("walls"); a && a->is_array())
        for (const auto& w : a->arr_val)
            if (w.is_object())
                e.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"), w.get_number("y2"),
                                   w.get_number("r", 0.8)});
    int seat = static_cast<int>(o.get_int("seat", 0));
    int me = -1;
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
            st.slip_timer = st.slipping ? 4 : 0;
            if (st.seat == seat) me = static_cast<int>(e.players.size());
            e.players.push_back(st);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            for (auto& pl : e.players) {
                if (pl.seat != owner) continue;
                pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                pl.ball_z = b.get_number("z", 0.65);
                pl.ball_vz = b.get_number("vz", 0.0);
                pl.embed_state = b.get_string("embed", "air");
                pl.extract_progress = b.get_number("extract", 0.0);
                pl.chain_wrap.clear();
                if (const auto* wr = b.find("wrap"); wr && wr->is_array())
                    for (const auto& wp : wr->arr_val)
                        if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() &&
                            wp.arr_val[1].is_number())
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                if (pl.embed_state == "pillar") {
                    double bd = 1e9;
                    for (const auto& pil : e.pillars) {
                        double d = length(pl.ball_pos - Vec2{pil.x, pil.y}) - pil.r;
                        if (d < bd) { bd = d; pl.embed_pillar_pos = {pil.x, pil.y}; pl.has_embed_pillar = true; }
                    }
                } else if (pl.embed_state == "wall") {
                    double bd = 1e9;
                    for (const auto& w : e.walls) {
                        Vec2 q = closest_on_segment(pl.ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                        double d = length(pl.ball_pos - q) - w.r;
                        if (d < bd) {
                            bd = d;
                            pl.embed_pillar_pos = (Vec2{w.x1, w.y1} + Vec2{w.x2, w.y2}) * 0.5;
                            pl.has_embed_pillar = true;
                        }
                    }
                }
                break;
            }
        }
    }
    int n = static_cast<int>(e.players.size());
    e.hit_cooldowns.assign(n, std::vector<int>(n, 0));
    return me;
}

int nearest_enemy(const Engine& e, int i) {
    int best = -1;
    double bd = 1e18;
    for (int j = 0; j < static_cast<int>(e.players.size()); ++j) {
        if (j == i || !e.players[j].alive || e.players[j].team == e.players[i].team) continue;
        double d = len2(e.players[j].pos - e.players[i].pos);
        if (d < bd) { bd = d; best = j; }
    }
    return best;
}

// Heuristic policy (used for opponents in the rollouts, and as a follow-up for my own plans).
Action attack_policy(const Engine& e, int i, int target, bool safe_only) {
    Action a;
    const PlayerState& p = e.players[i];
    if (!p.alive) return a;
    if (p.embed_state != "air") {
        a.stance = 0.9;
        a.reel_power = 1.0;
        return a;
    }
    Vec2 center_dir = normalize(-p.pos, {1.0, 0.0});
    double m = e.ground_margin(p.pos + p.vel * 0.3);
    if (m < 1.6) {
        a.move_x = center_dir.x;
        a.move_y = center_dir.y;
        a.stance = 0.95;
        if (p.ball_z < 0.0) a.reel_power = 0.4;
        return a;
    }
    if (p.ball_z < -0.1) {
        Vec2 away = normalize(p.pos - p.ball_pos, center_dir);
        a.move_x = away.x;
        a.move_y = away.y;
        a.stance = 1.0;
        a.reel_power = 0.45;
        return a;
    }
    if (target < 0 || safe_only) {
        a.stance = 0.9;
        Vec2 d = center_dir * std::min(1.0, length(p.pos) / 6.0);
        a.move_x = d.x;
        a.move_y = d.y;
        if (length(p.ball_pos - p.pos) > 5.0 && p.ball_z > -0.05) a.reel_power = 0.35;
        return a;
    }
    const PlayerState& t = e.players[target];
    Vec2 d = t.pos - p.pos;
    double dist = length(d);
    if (dist > 4.5) {
        Vec2 md = normalize(d);
        a.move_x = md.x;
        a.move_y = md.y;
    }
    if (dist < e.rules.chain_length + 2.0 && p.stamina > 15.0) {
        Vec2 aim = t.pos + t.vel * 0.12 - p.ball_pos;
        Vec2 w = normalize(aim - p.ball_vel * 0.2, normalize(aim));
        a.stance = 0.85;
        a.whip_x = w.x;
        a.whip_y = w.y;
        a.whip_power = 0.8;
    } else {
        a.stance = 0.6;
    }
    return a;
}

void anti_embed(const PlayerState& p, Action& a) {
    if (p.embed_state != "air") return;
    if (a.whip_power > 0.011 || a.reel_power > 0.011) return;
    if (p.ball_z > 0.12 || p.ball_z < -0.06) return;
    if (length(p.ball_vel) > 6.0) return;
    if (length(p.ball_pos - p.pos) < 2.3) return;
    a.reel_power = 0.03;
}

// Full-power homing throw: accelerate the ball along the line to the (led) target, cancelling sideways drift.
Action throw_action(const Engine& e, int i, int target) {
    Action a;
    const PlayerState& p = e.players[i];
    if (!p.alive) return a;
    a.stance = 1.0;
    if (p.embed_state != "air") {
        a.reel_power = 1.0;
        return a;
    }
    if (target < 0 || !e.players[target].alive) return attack_policy(e, i, target, true);
    const PlayerState& t = e.players[target];
    Vec2 aim = t.pos + t.vel * 0.15 - p.ball_pos;
    Vec2 u = normalize(aim, {1.0, 0.0});
    Vec2 v = p.ball_vel;
    Vec2 perp = v - u * dot(v, u);
    Vec2 w = normalize(u * 4.0 - perp * 0.6, u);
    a.whip_x = w.x;
    a.whip_y = w.y;
    a.whip_power = p.stamina > 8.0 ? 1.0 : 0.0;
    if (p.ball_z < -0.1) {
        a.whip_power = 0.0;
        a.reel_power = 0.5;
    }
    return a;
}

struct Plan {
    Action a1;
    int k1 = 4;
    int mode2 = 0;  // 0 safe, 1 attack-heuristic, 2 continue a1, 3 throw at tgt
    int tgt = -1;
};

Action plan_action(const Engine& e, int me, const Plan& plan, int t) {
    if (t < plan.k1 || plan.mode2 == 2) return plan.a1;
    if (plan.mode2 == 3) return throw_action(e, me, plan.tgt);
    return attack_policy(e, me, nearest_enemy(e, me), plan.mode2 == 0);
}

struct Eval {
    double score = -1e18;
};

struct Snapshot {
    double hp;
    bool alive;
    int kills;
};

double margin_pen(double m, double want) {
    if (m >= want) return 0.0;
    double x = want - m;
    return x * x;
}

// Geodesic (obstacle-aware) distance to the arena origin on a coarse grid; rebuilt each tick late in the game.
struct GeoField {
    bool valid = false;
    double cell = 0.35;
    int n = 0;
    double ext = 0.0;
    std::vector<double> d;
    void build(const Engine& e) {
        valid = false;
        ext = std::min(9.5, e.arena_radius + 1.0);
        n = static_cast<int>(std::ceil(2.0 * ext / cell)) + 1;
        if (n < 3) return;
        d.assign(static_cast<size_t>(n) * n, 1e9);
        std::vector<char> blocked(static_cast<size_t>(n) * n, 0);
        const double pr = e.rules.player_radius - 0.05;
        for (int iy = 0; iy < n; ++iy)
            for (int ix = 0; ix < n; ++ix) {
                Vec2 c{-ext + ix * cell, -ext + iy * cell};
                bool b = false;
                for (const auto& pil : e.pillars)
                    if (length(c - Vec2{pil.x, pil.y}) < pil.r + pr) { b = true; break; }
                if (!b)
                    for (const auto& w : e.walls)
                        if (length(c - closest_on_segment(c, {w.x1, w.y1}, {w.x2, w.y2})) < w.r + pr) { b = true; break; }
                blocked[static_cast<size_t>(iy) * n + ix] = b;
            }
        // Dijkstra from free cells near the origin
        typedef std::pair<double, int> QI;
        std::priority_queue<QI, std::vector<QI>, std::greater<QI>> pq;
        for (int iy = 0; iy < n; ++iy)
            for (int ix = 0; ix < n; ++ix) {
                size_t k = static_cast<size_t>(iy) * n + ix;
                if (blocked[k]) continue;
                Vec2 c{-ext + ix * cell, -ext + iy * cell};
                double r0 = length(c);
                if (r0 < 0.9) { d[k] = r0; pq.push({r0, static_cast<int>(k)}); }
            }
        const int dx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        const int dy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        while (!pq.empty()) {
            QI top = pq.top();
            pq.pop();
            int k = top.second;
            if (top.first > d[k]) continue;
            int ix = k % n, iy = k / n;
            for (int m = 0; m < 8; ++m) {
                int jx = ix + dx[m], jy = iy + dy[m];
                if (jx < 0 || jy < 0 || jx >= n || jy >= n) continue;
                size_t j = static_cast<size_t>(jy) * n + jx;
                if (blocked[j]) continue;
                double nd = top.first + cell * (m < 4 ? 1.0 : 1.41421356);
                if (nd < d[j]) { d[j] = nd; pq.push({nd, static_cast<int>(j)}); }
            }
        }
        valid = true;
    }
    double at(const Vec2& p) const {
        double straight = length(p);
        if (!valid) return straight;
        double fx = (p.x + ext) / cell, fy = (p.y + ext) / cell;
        int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
        double best = 1e9;
        for (int oy = 0; oy <= 1; ++oy)
            for (int ox = 0; ox <= 1; ++ox) {
                int ix = x0 + ox, iy = y0 + oy;
                if (ix < 0 || iy < 0 || ix >= n || iy >= n) continue;
                double v = d[static_cast<size_t>(iy) * n + ix];
                if (v >= 1e8) continue;
                Vec2 c{-ext + ix * cell, -ext + iy * cell};
                best = std::min(best, v + length(p - c));
            }
        if (best >= 1e8) return straight;
        return std::max(straight, best);
    }
};
GeoField g_geo;

long g_steps = 0;
double g_max_bspd[16] = {0};
bool is_thrower(const Engine& e, int i) {
    int seat = e.players[i].seat;
    if (seat < 0 || seat >= 16) return true;
    return g_max_bspd[seat] >= 16.0 || e.tick < 100;
}
double evaluate(const Engine& base, int me, const Plan& plan, int horizon, int opp_mode) {
    Engine e = base;
    const int n = static_cast<int>(e.players.size());
    std::vector<double> hp0(n);
    std::vector<bool> alive0(n);
    for (int i = 0; i < n; ++i) {
        hp0[i] = e.players[i].hp;
        alive0[i] = e.players[i].alive;
    }
    int kills0 = e.players[me].kills;
    double score = 0.0;
    double edge_acc = 0.0;
    double embed_acc = 0.0;
    std::vector<Action> acts(n);
    int t = 0;
    for (; t < horizon && !e.finished; ++t) {
        for (int i = 0; i < n; ++i) {
            if (!e.players[i].alive) { acts[i] = Action(); continue; }
            if (i == me) {
                acts[i] = plan_action(e, i, plan, t);
                anti_embed(e.players[i], acts[i]);
            } else {
                if (opp_mode == 0) {
                    Action a;
                    a.stance = 0.7;
                    if (e.players[i].embed_state != "air") a.reel_power = 1.0, a.stance = 0.9;
                    acts[i] = a;
                } else {
                    // aggressive: target me if I'm close, else nearest.
                    int tg = nearest_enemy(e, i);
                    double dme = length(e.players[me].pos - e.players[i].pos);
                    if (e.players[me].alive && dme < 9.5) tg = me;
                    if (opp_mode == 2 && tg == me && dme < 9.0 && e.players[i].stamina > 12.0 && is_thrower(e, i))
                        acts[i] = throw_action(e, i, tg);
                    else
                        acts[i] = attack_policy(e, i, tg, false);
                }
            }
        }
        e.step(acts);
        ++g_steps;
        if (!e.players[me].alive) break;
        edge_acc += margin_pen(e.ground_margin(e.players[me].pos), 1.8);
        if (e.players[me].embed_state != "air") embed_acc += 1.0;
    }
    const PlayerState& P = e.players[me];
    if (!P.alive) {
        score -= 600.0 - 8.0 * t;
    }
    // damage
    score -= 1.1 * (hp0[me] - std::max(0.0, P.hp));
    int kills = P.kills - kills0;
    score += 120.0 * kills;
    for (int i = 0; i < n; ++i) {
        if (i == me || !alive0[i]) continue;
        const PlayerState& q = e.players[i];
        if (!q.alive) score += 60.0;
        double dmg = hp0[i] - std::max(0.0, q.hp);
        if (q.last_attacker == P.seat) score += 0.9 * dmg; else score += 0.3 * dmg;
        if (q.alive) {
            double qm = e.ground_margin(q.pos + q.vel * 0.3);
            score += 4.0 * margin_pen(qm, 3.0);
            if (q.slipping) score += 3.0;
        }
    }
    if (P.alive) {
        double m_now = e.ground_margin(P.pos);
        double m_fut = e.ground_margin(P.pos + P.vel * 0.35);
        score -= 2.0 * edge_acc;
        score -= 25.0 * margin_pen(m_now, 2.2);
        score -= 25.0 * margin_pen(m_fut, 2.0);
        // ball state
        score -= 0.8 * embed_acc;
        if (P.embed_state != "air") score -= 8.0 - 6.0 * P.extract_progress;
        if (P.ball_z < -0.15) score -= 20.0 + 15.0 * std::min(2.0, -P.ball_z);
        else if (!e.is_on_ground(P.ball_pos) && P.ball_z < 0.4) score -= 6.0;
        if (P.slipping) score -= 6.0;
        score += 0.05 * P.stamina;
        if (P.stamina < 35.0) score -= 0.45 * (35.0 - P.stamina);
        // shrinking circle: be well inside the radius we will have ~2.5 s from now
        {
            double rate = (e.tick >= e.rules.sudden_death_tick) ? e.rules.sudden_death_rate_per_sec
                          : (e.tick + 50 >= e.rules.shrink_start_tick ? e.rules.shrink_rate_per_sec : 0.0);
            double r_fut = e.arena_radius - rate * 2.5;
            if (e.tick + 60 >= e.rules.sudden_death_tick) r_fut = std::min(r_fut, e.arena_radius - 1.2 * 2.0);
            double over = g_geo.at(P.pos) - (r_fut - 1.5);
            int foes_alive = 0;
            for (int i = 0; i < n; ++i)
                if (i != me && e.players[i].alive) ++foes_alive;
            bool late = (e.tick >= 480) || (foes_alive <= 1 && e.arena_radius < 7.5);
            double w1 = late ? 9.0 : 4.0, w2 = late ? 5.0 : 2.0;
            if (over > 0.0 && e.tick + 40 >= e.rules.shrink_start_tick) score -= w1 * over + w2 * over * over;
        }
        score += 1.2 * std::min(m_now, 4.5);
        // avoid being pinned against obstacles when enemies are around
        {
            double ed = 1e9;
            for (int i = 0; i < n; ++i)
                if (i != me && e.players[i].alive) ed = std::min(ed, length(e.players[i].pos - P.pos));
            if (ed < 9.0) {
                double ob = 1e9;
                for (const auto& pil : e.pillars) ob = std::min(ob, length(P.pos - Vec2{pil.x, pil.y}) - pil.r);
                for (const auto& w : e.walls)
                    ob = std::min(ob, length(P.pos - closest_on_segment(P.pos, {w.x1, w.y1}, {w.x2, w.y2})) - w.r);
                ob -= e.rules.player_radius;
                if (ob < 1.4) score -= (1.4 - ob) * 5.0;
            }
        }
        // engagement: stay near the nearest enemy at striking range
        int ne = nearest_enemy(e, me);
        if (ne >= 0) {
            double d = length(e.players[ne].pos - P.pos);
            if (d > 7.0) score -= 0.6 * (d - 7.0);
            if (d < 2.5) score -= 1.5 * (2.5 - d);
        }
        // threat: enemy balls close & fast near me
        for (int i = 0; i < n; ++i) {
            if (i == me || !e.players[i].alive) continue;
            const PlayerState& q = e.players[i];
            if (q.embed_state != "air") continue;
            double bd = length(q.ball_pos - P.pos);
            double bs = length(q.ball_vel);
            if (bd < 3.0 && bs > 8.0) score -= (3.0 - bd) * (bs - 8.0) * 0.3;
        }
        // my ball threat to nearest enemy
        if (ne >= 0 && P.embed_state == "air") {
            double bd = length(P.ball_pos - e.players[ne].pos);
            double bs = length(P.ball_vel);
            if (bd < 4.0 && bs > 6.0) score += (4.0 - bd) * std::min(bs - 6.0, 10.0) * 0.15;
        }
    }
    return score;
}

Action make_action(Vec2 mv, double stance, Vec2 wd, double wp, double rp) {
    Action a;
    a.move_x = mv.x;
    a.move_y = mv.y;
    a.stance = stance;
    a.whip_x = wd.x;
    a.whip_y = wd.y;
    a.whip_power = wp;
    a.reel_power = rp;
    return a;
}

Plan g_prev;
bool g_have_prev = false;

Action decide(const Rules& rules, const chain_json::Value& o, double budget_ms, double t_start) {
    Engine e;
    int me = build_engine(e, rules, o);
    if (me < 0 || !e.players[me].alive) return Action();
    const PlayerState& P = e.players[me];
    if (e.arena_radius < 9.0 && e.tick + 40 >= e.rules.shrink_start_tick) g_geo.build(e);
    else g_geo.valid = false;
    for (const auto& q : e.players)
        if (q.alive && q.seat >= 0 && q.seat < 16 && q.embed_state == "air")
            g_max_bspd[q.seat] = std::max(g_max_bspd[q.seat], length(q.ball_vel));

    std::vector<Plan> cands;
    const double PI2 = 6.283185307179586;
    std::vector<Vec2> dirs8, dirs12;
    for (int i = 0; i < 8; ++i) dirs8.push_back({std::cos(PI2 * i / 8), std::sin(PI2 * i / 8)});
    for (int i = 0; i < 12; ++i) dirs12.push_back({std::cos(PI2 * i / 12), std::sin(PI2 * i / 12)});
    Vec2 zero{0.0, 0.0};
    int ne = nearest_enemy(e, me);
    Vec2 to_enemy = ne >= 0 ? normalize(e.players[ne].pos - P.pos) : normalize(-P.pos, {1, 0});
    Vec2 center = normalize(-P.pos, {1, 0});

    // heuristic plans
    for (int m2 = 0; m2 < 2; ++m2) {
        Plan p;
        p.a1 = attack_policy(e, me, ne, m2 == 0);
        p.k1 = 1;
        p.mode2 = m2;
        cands.push_back(p);
    }
    if (g_have_prev) {
        Plan p = g_prev;
        p.k1 = std::max(0, p.k1 - 1);
        cands.push_back(p);
    }
    if (P.embed_state != "air") {
        if (ne >= 0) {
            for (int k = 0; k < 9; k += 2) {
                Plan p;
                p.a1 = make_action(k < 8 ? dirs8[k] : zero, 1.0, zero, 0, 1.0);
                p.k1 = 4;
                p.mode2 = 3;
                p.tgt = ne;
                cands.push_back(p);
            }
        }
        for (double st : {1.0, 0.1})
            for (double rp : {1.0, 0.0})
                for (int k = 0; k < 9; ++k) {
                    Vec2 mv = k < 8 ? dirs8[k] : zero;
                    Plan p;
                    p.a1 = make_action(mv, st, zero, 0, rp);
                    p.k1 = 8;
                    p.mode2 = 0;
                    cands.push_back(p);
                }
    } else {
        // movement-only plans
        for (double st : {0.1, 1.0})
            for (int k = 0; k < 9; ++k) {
                Vec2 mv = k < 8 ? dirs8[k] : zero;
                Plan p;
                p.a1 = make_action(mv, st, zero, 0, 0);
                p.k1 = 5;
                p.mode2 = (k % 2 == 0) ? 1 : 0;
                cands.push_back(p);
            }
        // whip plans
        for (int k = 0; k < 12; ++k) {
            for (int mvk = 0; mvk < 2; ++mvk) {
                Vec2 mv = mvk == 0 ? zero : to_enemy;
                Plan p;
                p.a1 = make_action(mv, 0.9, dirs12[k], 1.0, 0);
                p.k1 = 4;
                p.mode2 = 2;
                cands.push_back(p);
                p.mode2 = 0;
                p.k1 = 6;
                cands.push_back(p);
            }
            Plan p;
            p.a1 = make_action(zero, 0.9, dirs12[k], 0.55, 0);
            p.k1 = 6;
            p.mode2 = 1;
            cands.push_back(p);
        }
        // reel-then-throw plans at each enemy in range
        for (int j = 0; j < static_cast<int>(e.players.size()); ++j) {
            if (j == me || !e.players[j].alive || e.players[j].team == P.team) continue;
            double dj = length(e.players[j].pos - P.pos);
            if (dj > 13.0) continue;
            for (int k1 : {0, 2, 4, 7}) {
                Plan p;
                p.a1 = make_action(zero, 1.0, zero, 0, 1.0);
                p.k1 = k1;
                p.mode2 = 3;
                p.tgt = j;
                cands.push_back(p);
            }
            if (j == ne) {
                Vec2 tj = normalize(e.players[j].pos - P.pos);
                for (int k1 : {3, 6}) {
                    Plan p;
                    p.a1 = make_action(tj, 1.0, zero, 0, 1.0);
                    p.k1 = k1;
                    p.mode2 = 3;
                    p.tgt = j;
                    cands.push_back(p);
                    p.a1 = make_action(tj * -1.0, 1.0, zero, 0, 1.0);
                    cands.push_back(p);
                }
            }
        }
        // reel plans
        for (double st : {1.0, 0.1})
            for (double rp : {0.4, 1.0}) {
                Plan p;
                p.a1 = make_action(zero, st, zero, 0, rp);
                p.k1 = 4;
                p.mode2 = 0;
                cands.push_back(p);
                p.a1 = make_action(center, st, zero, 0, rp);
                cands.push_back(p);
            }
    }

    // shuffle all but the first few (heuristic / previous plan) so a time cut drops a random subset
    {
        size_t fixed = g_have_prev ? 3 : 2;
        for (size_t i = cands.size(); i > fixed + 1; --i) {
            size_t j = fixed + static_cast<size_t>(splitmix64(g_rng) % (i - fixed));
            std::swap(cands[i - 1], cands[j]);
        }
    }
    const int H = 16;
    double best = -1e18;
    int best_i = 0;
    std::vector<double> scores(cands.size(), -1e18);
    // evaluate in order; stop when out of time.
    for (size_t i = 0; i < cands.size(); ++i) {
        if (cpu_ms() - t_start > budget_ms) break;
        double s1 = evaluate(e, me, cands[i], H, 2);
        double s0 = evaluate(e, me, cands[i], H, 0);
        double s = 0.65 * std::min(s0, s1) + 0.35 * 0.5 * (s0 + s1);
        scores[i] = s;
        if (s > best) { best = s; best_i = static_cast<int>(i); }
    }
    // local refinement with remaining time
    while (cpu_ms() - t_start < budget_ms) {
        Plan p = cands[best_i];
        double ang = (urand() - 0.5) * 1.2;
        Vec2 w{p.a1.whip_x, p.a1.whip_y};
        if (p.a1.whip_power > 0.01) {
            Vec2 r{w.x * std::cos(ang) - w.y * std::sin(ang), w.x * std::sin(ang) + w.y * std::cos(ang)};
            p.a1.whip_x = r.x;
            p.a1.whip_y = r.y;
            p.a1.whip_power = clamp_val(p.a1.whip_power + (urand() - 0.5) * 0.4, 0.2, 1.0);
        }
        double ang2 = (urand() - 0.5) * 1.6;
        Vec2 mv{p.a1.move_x, p.a1.move_y};
        if (len2(mv) > 0.01)
            mv = {mv.x * std::cos(ang2) - mv.y * std::sin(ang2), mv.x * std::sin(ang2) + mv.y * std::cos(ang2)};
        p.a1.move_x = mv.x;
        p.a1.move_y = mv.y;
        p.k1 = std::max(1, std::min(12, p.k1 + static_cast<int>(urand() * 5) - 2));
        double s1 = evaluate(e, me, p, H, 2);
        double s0 = evaluate(e, me, p, H, 0);
        double s = 0.65 * std::min(s0, s1) + 0.35 * 0.5 * (s0 + s1);
        if (s > best) {
            best = s;
            cands.push_back(p);
            best_i = static_cast<int>(cands.size()) - 1;
        }
    }
    if (e.tick % 50 == 0) std::cerr << "tick " << e.tick << " cands " << cands.size() << " cpu " << (cpu_ms() - t_start) << " best " << best << " steps " << g_steps << "\n";
    g_steps = 0;
    const Plan& bp = cands[best_i];
    g_prev = bp;
    g_have_prev = true;
    Action out = plan_action(e, me, bp, 0);
    anti_embed(P, out);
    return out;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        double t0 = cpu_ms();
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                rules = Rules::from_json(*rv);
            g_rng ^= static_cast<uint64_t>(msg.get_int("seed", 1)) * 0x9E3779B97F4A7C15ULL;
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                double budget = (turn == 0) ? 300.0 : 22.0;
                act = decide(rules, *obs, budget, t0);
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
