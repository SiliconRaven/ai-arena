// AI Chain Arena bot: forward-simulation search using the referee engine itself.
// Each turn: rebuild engine state from the observation, roll out a few dozen candidate plans
// (move policy + stance + whip/reel policy) for ~0.7 s against an "everyone whips at the nearest
// foe" opponent model, and play the first action of the best-scoring plan.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <string>
#include <vector>

#include "engine.hpp"

#ifndef OPT_PESS
#define OPT_PESS 1
#endif
#ifndef OPT_EXPO
#define OPT_EXPO 45.0
#endif
#ifndef OPT_EXTRA
#define OPT_EXTRA 0
#endif
#ifndef OPT_OFF
#define OPT_OFF 0.0
#endif
#ifndef OPT_STA
#define OPT_STA 2.2
#endif
#ifndef OPT_V8
#define OPT_V8 1
#endif
#ifndef OPT_HOME
#define OPT_HOME 10.0
#endif
#ifndef OPT_CENTER
#define OPT_CENTER 1.5
#endif
#ifndef OPT_DANGER
#define OPT_DANGER 10.0
#endif
#ifndef OPT_V9
#define OPT_V9 1
#endif
#ifndef OPT_V10
#define OPT_V10 1
#endif
#ifndef OPT_V11
#define OPT_V11 1
#endif
#ifndef OPT_SHIELD
#define OPT_SHIELD 12.0
#endif
#ifndef OPT_V12
#define OPT_V12 1
#endif
#ifndef OPT_V13
#define OPT_V13 1
#endif
#ifndef OPT_V14
#define OPT_V14 1
#endif
#ifndef OPT_V15
#define OPT_V15 1
#endif
#ifndef BUDGET_MS
#define BUDGET_MS 9.0
#endif

using namespace chain;

namespace {

double cpu_now_ms() {
    timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) / 1e6;
}

struct Rng {
    uint64_t s = 0x9E3779B97F4A7C15ULL;
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return static_cast<uint32_t>(s >> 32);
    }
    double uni() { return next() / 4294967296.0; }
    int range(int n) { return static_cast<int>(next() % static_cast<uint32_t>(std::max(1, n))); }
};

enum MoveMode { M_NONE = 0, M_DIR, M_TOWARD, M_AWAY, M_CENTER, M_BRAKE, M_ORBIT_L, M_ORBIT_R, M_TOBALL, M_COUNT };
enum WhipMode { W_NONE = 0, W_AIM, W_TANG_L, W_TANG_R, W_DIR, W_COUNT };

struct Plan {
    int moveMode = M_NONE;
    Vec2 mdir{0.0, 0.0};
    double stance = 1.0;
    int whipMode = W_NONE;
    Vec2 wdir{0.0, 0.0};
    double wpow = 1.0;
    double vdes = 30.0;
    double reel = 0.0;
    int target = -1;
    int whipTicks = 99;
    double lead = 0.1;
    double retract = 0.0;
    bool valid = false;
};

const double PI2 = 6.28318530717958647692;

struct Bot {
    Rules rules;
    Engine E;
    int me = 0;
    int n = 0;
    int H = 14;
    Rng rng;
    Plan prevBest;
    double budget_ms = BUDGET_MS;
    bool pessimist = (OPT_PESS != 0);
    double expo_w = OPT_EXPO;
    bool extra = (OPT_EXTRA != 0);
    double death_scale = 1.0;
    double off_w = OPT_OFF;
    bool v8 = (OPT_V8 != 0);
    double home_w = OPT_HOME;
    double center_w = OPT_CENTER;
    double danger_w = OPT_DANGER;
    bool v9 = (OPT_V9 != 0);
    bool v10 = (OPT_V10 != 0);
    bool v11 = (OPT_V11 != 0);
    bool v12 = (OPT_V12 != 0);
    bool v13 = (OPT_V13 != 0);
    bool v14 = (OPT_V14 != 0);
    bool v15 = (OPT_V15 != 0);
    mutable int sim_t = 0;
    mutable Vec2 enemy_wdir[8];
    mutable bool enemy_has_wdir[8] = {false, false, false, false, false, false, false, false};
    int whip_burst = 0;      // consecutive ticks I have been whipping
    int whip_rest = 99;      // ticks since my last whip
    int whip_allowed = 99;   // rollout ticks during which a whip may be used this turn
    double shield_w = OPT_SHIELD;
    bool sta_mode = (OPT_STA > 0.0);
    double sta_w = OPT_STA;

    // base snapshot
    std::vector<PlayerState> base_players;
    std::vector<Pillar> base_pillars;
    std::vector<Wall> base_walls;
    int base_tick = 0;
    double base_radius = 14.0;
    std::vector<int> prev_slip;  // crude slip-timer tracking per seat

    void init_rules(const Rules& r) {
        rules = r;
        rules.map_pillars.clear();
        rules.map_walls.clear();
        rules.map_platforms.clear();
        rules.map_pits.clear();
        rules.map_spawns.clear();
        rules.map_spawns_3.clear();
        E.rules = rules;
    }

    void load_obs(const chain_json::Value& o) {
        me = static_cast<int>(o.get_int("seat", 0));
        E.rules = rules;
        E.tick = static_cast<int>(o.get_int("tick", 0));
        E.finished = false;
        E.arena_radius = o.get_number("arena_radius", 14.0);
        E.platforms.clear();
        E.pits.clear();
        E.pillars.clear();
        E.walls.clear();
        if (const auto* a = o.find("platforms"); a && a->is_array()) {
            for (const auto& pv : a->arr_val) {
                if (!pv.is_object()) continue;
                Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
                E.platforms.push_back({pv.get_string("kind", "circle"), pv.get_string("role", "island"),
                                       pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                                       pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
            }
        }
        if (const auto* a = o.find("pits"); a && a->is_array()) {
            for (const auto& pv : a->arr_val) {
                if (!pv.is_object()) continue;
                Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
                E.pits.push_back({pv.get_string("kind", "circle"), "pit", pv.get_number("x"), pv.get_number("y"),
                                  pv.get_number("r"), pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
            }
        }
        if (const auto* a = o.find("pillars"); a && a->is_array()) {
            for (const auto& p : a->arr_val)
                if (p.is_object()) E.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
        }
        if (const auto* a = o.find("walls"); a && a->is_array()) {
            for (const auto& w : a->arr_val)
                if (w.is_object())
                    E.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                       w.get_number("y2"), w.get_number("r", 0.8)});
        }
        std::vector<PlayerState> pl;
        int max_seat = me;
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
                st.slip_timer = st.slipping ? 3 : 0;
                st.ball_pos = st.pos;
                max_seat = std::max(max_seat, st.seat);
                pl.push_back(st);
            }
        }
        n = max_seat + 1;
        if (n < 2) n = 2;
        std::vector<PlayerState> players(n);
        for (int i = 0; i < n; ++i) {
            players[i].seat = i;
            players[i].team = 1000 + i;
            players[i].alive = false;
        }
        for (auto& st : pl)
            if (st.seat >= 0 && st.seat < n) players[st.seat] = st;
        if (const auto* a = o.find("balls"); a && a->is_array()) {
            for (const auto& b : a->arr_val) {
                if (!b.is_object()) continue;
                int owner = static_cast<int>(b.get_int("owner_seat", -1));
                if (owner < 0 || owner >= n) continue;
                PlayerState& st = players[owner];
                st.ball_pos = {b.get_number("x"), b.get_number("y")};
                st.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                st.ball_z = b.get_number("z", 0.65);
                st.ball_vz = b.get_number("vz", 0.0);
                st.embed_state = b.get_string("embed", "air");
                if (st.embed_state != "air" && st.embed_state != "ground" && st.embed_state != "pillar" &&
                    st.embed_state != "wall")
                    st.embed_state = "air";
                st.extract_progress = b.get_number("extract", 0.0);
                st.chain_wrap.clear();
                if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                    for (const auto& wp : wr->arr_val) {
                        if (wp.is_array() && wp.arr_val.size() >= 2 && wp.arr_val[0].is_number() &&
                            wp.arr_val[1].is_number())
                            st.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                    }
                }
            }
        }
        // crude slip timer tracking: count consecutive slipping ticks
        if (static_cast<int>(prev_slip.size()) != n) prev_slip.assign(n, 0);
        for (int i = 0; i < n; ++i) {
            if (players[i].alive && players[i].slipping) {
                prev_slip[i] += 1;
                players[i].slip_timer = extra ? std::max(1, 7 - std::min(prev_slip[i], 6)) : std::max(1, 5 - std::min(prev_slip[i], 4));
            } else {
                prev_slip[i] = 0;
            }
            players[i].kills = 0;
            players[i].last_attacker = -1;
            players[i].last_hit_tick = -9999;
            players[i].last_toucher = -1;
            players[i].last_touch_tick = -9999;
        }
        E.players = players;
        E.hit_cooldowns.assign(n, std::vector<int>(n, 0));
        base_players = E.players;
        base_pillars = E.pillars;
        base_walls = E.walls;
        base_tick = E.tick;
        base_radius = E.arena_radius;
    }

    void restore() {
        E.players = base_players;
        E.tick = base_tick;
        E.arena_radius = base_radius;
        E.finished = false;
        if (E.pillars.size() != base_pillars.size()) E.pillars = base_pillars;
        if (E.walls.size() != base_walls.size()) E.walls = base_walls;
        for (auto& row : E.hit_cooldowns) std::fill(row.begin(), row.end(), 0);
    }

    // Opponent model: keep drifting, whip at the nearest foe like a competent brawler.
    Action enemy_act(int i) const {
        const PlayerState& s = E.players[i];
        Action a;
        a.stance = s.stance;
        int nf = -1;
        double bd = 1e18;
        for (int j = 0; j < n; ++j) {
            if (j == i || !E.players[j].alive) continue;
            double d2 = len2(E.players[j].pos - s.pos);
            if (d2 < bd) {
                bd = d2;
                nf = j;
            }
        }
        // Pessimism: if I am (nearly) as close as their nearest foe, assume they go for me.
        if (pessimist && i != me && nf != me && E.players[me].alive) {
            double dme = len2(E.players[me].pos - s.pos);
            if (dme < bd * 1.7 || (v10 && dme < 8.6 * 8.6)) {
                bd = dme;
                nf = me;
            }
        }
        double sp = length(s.vel);
        Vec2 mv{0.0, 0.0};
        if (sp > 1.0) mv = s.vel / sp;
        if (len2(mv) > 0.0 && !E.is_on_ground(s.pos + mv * 1.4)) mv = normalize(-s.pos, {0.0, 0.0});
        a.move_x = mv.x;
        a.move_y = mv.y;
        if (s.embed_state != "air") {
            a.stance = 0.85;
            a.reel_power = 1.0;
            return a;
        }
        double reach = rules.chain_length + 2.0;
        if (nf >= 0 && bd < reach * reach && s.stamina > 12.0) {
            const PlayerState& f = E.players[nf];
            Vec2 d = normalize(f.pos - s.ball_pos, {1.0, 0.0});
            Vec2 w = normalize(d * 30.0 - s.ball_vel, d);
            // v15: a real strike cannot re-aim forever; after a few ticks the swing is committed
            if (v15 && i < 8) {
                if (sim_t >= 4 && enemy_has_wdir[i]) {
                    w = enemy_wdir[i];
                } else {
                    enemy_wdir[i] = w;
                    enemy_has_wdir[i] = true;
                }
            }
            a.whip_x = w.x;
            a.whip_y = w.y;
            a.whip_power = (pessimist && nf == me) ? 1.0 : 0.8;
            a.stance = std::max(s.stance, 0.85);
        }
        return a;
    }

    Action plan_act(const Plan& p, int t) const {
        const PlayerState& s = E.players[me];
        Action a;
        const PlayerState* tg = nullptr;
        if (p.target >= 0 && p.target < n && E.players[p.target].alive) tg = &E.players[p.target];
        Vec2 mv{0.0, 0.0};
        switch (p.moveMode) {
            case M_DIR: mv = p.mdir; break;
            case M_TOWARD: if (tg) mv = normalize(tg->pos - s.pos, {0.0, 0.0}); break;
            case M_AWAY: if (tg) mv = normalize(s.pos - tg->pos, {0.0, 0.0}); break;
            case M_CENTER: if (len2(s.pos) > 0.04) mv = normalize(-s.pos, {0.0, 0.0}); break;
            case M_BRAKE: if (len2(s.vel) > 0.09) mv = normalize(-s.vel, {0.0, 0.0}); break;
            case M_TOBALL: if (len2(s.ball_pos - s.pos) > 1.0) mv = normalize(s.ball_pos - s.pos, {0.0, 0.0}); break;
            case M_ORBIT_L:
            case M_ORBIT_R:
                if (tg) {
                    Vec2 d = normalize(tg->pos - s.pos, {1.0, 0.0});
                    Vec2 tg_perp = (p.moveMode == M_ORBIT_L) ? Vec2{-d.y, d.x} : Vec2{d.y, -d.x};
                    mv = tg_perp;
                }
                break;
            default: break;
        }
        a.move_x = mv.x;
        a.move_y = mv.y;
        a.stance = p.stance;
        a.reel_power = p.reel;
        if (s.embed_state == "air" && t < p.whipTicks && p.whipMode != W_NONE && t < whip_allowed) {
            Vec2 w{0.0, 0.0};
            if (p.whipMode == W_AIM) {
                if (tg) {
                    Vec2 d = normalize(tg->pos + tg->vel * p.lead - s.ball_pos, {1.0, 0.0});
                    w = normalize(d * p.vdes - s.ball_vel, d);
                }
            } else if (p.whipMode == W_TANG_L || p.whipMode == W_TANG_R) {
                Vec2 rel = normalize(s.ball_pos - s.pos, {1.0, 0.0});
                Vec2 tang = (p.whipMode == W_TANG_L) ? Vec2{-rel.y, rel.x} : Vec2{rel.y, -rel.x};
                w = normalize(tang * p.vdes - s.ball_vel, tang);
            } else if (p.whipMode == W_DIR) {
                w = p.wdir;
            }
            if (len2(w) > 1e-9) {
                a.whip_x = w.x;
                a.whip_y = w.y;
                a.whip_power = p.wpow;
            }
        }
        if (p.retract > 0.0 && a.whip_power <= 0.01 && s.embed_state == "air") {
            Vec2 rel = s.ball_pos - s.pos;
            double bd = length(rel);
            if (v11) {
                // reel only until the ball is coasting home; constant reeling blocks stamina regen
                double closing = (bd > 1e-6) ? -dot(s.ball_vel - s.vel, rel) / bd : 0.0;
                if (bd > 2.3 && closing < 3.5) a.reel_power = std::max(a.reel_power, p.retract);
            } else if (bd > 2.2) {
                a.reel_power = std::max(a.reel_power, p.retract);
            }
        }
        return a;
    }

    double margin_future(const Vec2& p, double extra_shrink) const {
        double m = E.ground_margin(p);
        double m_outer = E.arena_radius - extra_shrink - length(p);
        return std::min(m, m_outer);
    }

    double evaluate(const Plan& p, Action* first) {
        restore();
        std::vector<Action> acts(n);
        double score = 0.0;
        double my_hp = E.players[me].hp;
        std::vector<double> ehp(n, 0.0);
        std::vector<char> hit_by_me(n, 0);
        for (int i = 0; i < n; ++i) ehp[i] = E.players[i].hp;
        int my_kills = 0;
        bool dead = false;
        double min_margin = 1e9;
        for (int i = 0; i < 8; ++i) enemy_has_wdir[i] = false;
        for (int t = 0; t < H; ++t) {
            sim_t = t;
            for (int i = 0; i < n; ++i) {
                if (!E.players[i].alive) {
                    acts[i] = Action{};
                    continue;
                }
                acts[i] = (i == me) ? plan_act(p, t) : enemy_act(i);
            }
            if (t == 0 && first) *first = acts[me];
            std::vector<char> was_alive(n, 0);
            for (int i = 0; i < n; ++i) was_alive[i] = E.players[i].alive ? 1 : 0;
            E.step(acts);
            double disc = 1.0 - 0.02 * t;
            const PlayerState& m = E.players[me];
            if (!v12 && m.kills > my_kills) {
                score += 700.0 * (m.kills - my_kills) * disc;
                my_kills = m.kills;
            }
            for (int i = 0; i < n; ++i) {
                if (i == me) continue;
                const PlayerState& e = E.players[i];
                if (was_alive[i] && !e.alive) {
                    // v12: only trust a kill my own hammer caused inside this rollout; a modelled
                    // enemy walking/recoiling off the edge by itself is not something to bet on.
                    bool mine = hit_by_me[i] || (e.last_attacker == me && e.last_hit_tick == E.tick);
                    if (v12) score += (mine ? 700.0 : 60.0) * disc;
                    else score += 120.0 * disc;
                    continue;
                }
                if (!e.alive) continue;
                if (e.hp < ehp[i] - 1e-9) {
                    if (e.last_attacker == me && e.last_hit_tick == E.tick) {
                        double dd = ehp[i] - e.hp;
                        score += (4.0 * dd + (v8 ? 0.08 * dd * dd : 0.0)) * disc;
                        hit_by_me[i] = 1;
                    }
                    ehp[i] = e.hp;
                }
            }
            if (!m.alive) {
                score += -1000.0 * death_scale + 25.0 * t;
                dead = true;
                break;
            }
            if (m.hp < my_hp - 1e-9) {
                score -= 5.0 * (my_hp - m.hp) * disc;
                my_hp = m.hp;
            }
            double mg = E.ground_margin(m.pos);
            if (mg < min_margin) min_margin = mg;
            if (E.finished) break;
        }
        if (dead) return score;
        const PlayerState& m = E.players[me];
        // --- terminal shaping ---
        double dt = 1.0 / std::max(1, rules.tick_hz);
        double shrink_rate = (E.tick >= rules.sudden_death_tick)
                                 ? rules.sudden_death_rate_per_sec
                                 : (E.tick >= rules.shrink_start_tick - 20 ? rules.shrink_rate_per_sec : 0.0);
        double extra = shrink_rate * 1.5;
        (void)dt;
        double slide = m.slipping ? 0.9 : 0.18;
        Vec2 proj = m.pos + m.vel * slide;
        double mg_now = margin_future(m.pos, extra);
        double mg_proj = margin_future(proj, extra);
        double mg = std::min(mg_now, mg_proj);
        double safe_m = v14 ? 4.0 : 3.0;
        if (mg < safe_m) {
            double d = safe_m - mg;
            score -= 38.0 * d * d;
        }
        if (min_margin < 0.8) score -= 60.0 * (0.8 - min_margin);
        if (m.slipping) score -= 25.0;
        // sudden death: hug the origin
        if (E.tick >= rules.sudden_death_tick - 60) {
            double tight = clamp_val(1.0 - E.arena_radius / 4.5, 0.0, 1.0);
            score -= (14.0 + 40.0 * tight) * length(m.pos);
        } else if (v12 && E.arena_radius < 7.0) {
            double late = clamp_val((7.0 - E.arena_radius) / 1.5, 0.0, 1.0);
            score -= (center_w + 6.5 * late) * std::max(0.0, length(m.pos) - 0.1 * E.arena_radius);
        } else {
            if (v14) {
                score -= 3.0 * std::max(0.0, length(m.pos) - 0.15 * E.arena_radius);
                if (v15) score -= 6.0 * std::max(0.0, length(m.pos) - 0.45 * E.arena_radius);
            }
            else if (v8) score -= center_w * std::max(0.0, length(m.pos) - 0.25 * E.arena_radius);
            else score -= 1.2 * std::max(0.0, length(m.pos) - 0.35 * E.arena_radius);
        }
        // ball state
        if (m.embed_state != "air") {
            score -= (v10 ? 150.0 : 70.0);
            if (v9) {
                score += 120.0 * m.extract_progress;
                if (m.slipping) score -= 35.0;
                score -= 60.0 * std::max(0.0, 0.6 - m.stance);
                double bdd = length(m.ball_pos - m.pos);
                if (bdd > 6.0) score -= 30.0 * (bdd - 6.0) / 0.5;
            } else {
                score += 45.0 * m.extract_progress;
            }
        } else {
            if (m.ball_z < -0.1) score -= 160.0 * std::min(1.3, -m.ball_z) + 30.0;
            else if (!E.is_on_ground(m.ball_pos) && m.ball_z < 0.5) score -= 40.0;
            double bs = length(m.ball_vel);
            if (v8 && bs < 7.0) score -= home_w * std::max(0.0, length(m.ball_pos - m.pos) - 2.3);
            if (sta_mode) {
                score += 0.5 * std::min(bs, 22.0);
                if (m.ball_z <= 0.05 && bs < 6.0 && length(m.ball_pos - m.pos) >= rules.embed_min_dist - 0.2)
                    score -= (v10 ? 60.0 : 25.0);  // about to dig in (cannot embed when the ball rests close to me)
            } else {
                score += 1.3 * std::min(bs, 22.0);
                if (m.ball_z <= 0.05 && bs < 6.0) score -= 25.0;  // about to dig in
            }
        }
        if (sta_mode) {
            score += sta_w * std::min(m.stamina, 60.0) + 0.4 * std::max(0.0, m.stamina - 60.0);
            if (v11) score -= 3.0 * std::max(0.0, 25.0 - m.stamina);
        } else {
            score += 0.45 * m.stamina;
        }
        // enemies
        double nearest = 1e9;
        for (int i = 0; i < n; ++i) {
            if (i == me) continue;
            const PlayerState& e = E.players[i];
            if (!e.alive) continue;
            double d = length(e.pos - m.pos);
            nearest = std::min(nearest, d);
            // pressure on enemies I hit: are they sliding toward a drop?
            if (hit_by_me[i]) {
                Vec2 ep = e.pos + e.vel * (e.slipping ? 1.1 : 0.2);
                if (!E.is_on_ground(ep)) {
                    score += 380.0;
                } else {
                    double em = E.ground_margin(ep);
                    score += 45.0 * std::max(0.0, 2.5 - em);
                }
            }
            // exposure: do not stand between a live enemy hammer and a drop
            if (v14 && e.embed_state == "air" && d < 12.0) {
                // a clean hit slides me ~7 m: keep that much ground behind me, seen from any armed foe
                Vec2 src = (length(e.ball_pos - e.pos) < 3.0) ? e.pos : e.ball_pos;
                Vec2 u = normalize(m.pos - src, {0.0, 0.0});
                if (len2(u) > 0.5) {
                    double edge = 8.0;
                    for (double r = 0.8; r < 8.01; r += 0.8) {
                        if (!E.is_on_ground(m.pos + u * r)) {
                            edge = r;
                            break;
                        }
                    }
                    double prox = clamp_val((12.0 - d) / 3.0, 0.0, 1.0);
                    double thr = (e.stamina >= 12.0) ? 1.0 : 0.4;
                    score -= 110.0 * thr * prox * (8.0 - edge) / 8.0;
                }
            } else if (e.embed_state == "air" && d < 10.5) {
                Vec2 src = (length(e.ball_pos - m.pos) < 8.0) ? e.ball_pos : e.pos;
                Vec2 u = normalize(m.pos - src, {0.0, 0.0});
                if (len2(u) > 0.5) {
                    double edge = 6.0;
                    for (double r = 0.75; r < 6.01; r += 0.75) {
                        if (!E.is_on_ground(m.pos + u * r)) {
                            edge = r;
                            break;
                        }
                    }
                    double prox = clamp_val((10.5 - d) / 3.5, 0.0, 1.0);
                    score -= expo_w * prox * (6.0 - edge) / 6.0;
                }
            }
            // offense mirror: my live hammer on the inland side of an enemy who has a drop behind them
            if (off_w > 0.0 && m.embed_state == "air" && m.ball_z > -0.1) {
                double bd2 = length(e.pos - m.ball_pos);
                if (bd2 < 9.0 && bd2 > 1e-6) {
                    Vec2 u = (e.pos - m.ball_pos) / bd2;
                    double edge = 6.0;
                    for (double r = 0.75; r < 6.01; r += 0.75) {
                        if (!E.is_on_ground(e.pos + u * r)) {
                            edge = r;
                            break;
                        }
                    }
                    double prox = clamp_val((9.0 - bd2) / 3.0, 0.0, 1.0);
                    score += off_w * prox * (6.0 - edge) / 6.0;
                }
            }
            // threat from their ball beyond the horizon
            if (e.embed_state == "air") {
                Vec2 rel = m.pos - e.ball_pos;
                double rd = length(rel);
                double closing = (rd > 1e-6) ? dot(e.ball_vel, rel) / rd : 0.0;
                if (closing > 4.0 && rd < 9.0) score -= 9.0 * closing / (rd + 1.0);
                // my ball poised to hit them
                Vec2 r2 = e.pos - m.ball_pos;
                double rd2 = length(r2);
                if (m.embed_state == "air" && rd2 > 1e-6) {
                    double c2 = dot(m.ball_vel, r2) / rd2;
                    if (c2 > 4.0 && rd2 < 8.0) score += 7.0 * c2 / (rd2 + 1.0);
                }
            } else {
                // enemy ball stuck: they are a sitting duck, reward closing with a live ball
                Vec2 r2 = e.pos - m.ball_pos;
                double rd2 = length(r2);
                if (m.embed_state == "air" && rd2 > 1e-6) {
                    double c2 = dot(m.ball_vel, r2) / rd2;
                    if (c2 > 4.0 && rd2 < 8.0) score += 12.0 * c2 / (rd2 + 1.0);
                }
                score -= 1.5 * std::max(0.0, d - 5.0);
            }
        }
        if (nearest < 1e8) {
            score -= 1.6 * std::max(0.0, nearest - (v10 ? 8.8 : (v9 ? 7.5 : 6.0)));
        }
        if (v9) {
            bool armed = (m.embed_state == "air" && m.stamina >= 25.0 && !m.slipping);
            double best_vuln = 1e9;
            for (int i = 0; i < n; ++i) {
                if (i == me) continue;
                const PlayerState& e = E.players[i];
                if (!e.alive) continue;
                double d = length(e.pos - m.pos);
                bool emb = (e.embed_state != "air");
                double T = emb ? 0.0 : ((e.stamina >= 12.0 && !e.slipping) ? 1.0 : 0.35);
                double dz = v10 ? 8.6 : 7.5;
                double dscale = v12 ? clamp_val((E.arena_radius - 5.0) / 3.0, 0.0, 1.0) : 1.0;
                if (d < dz) score -= danger_w * dscale * T * (dz - d);
                if (emb || e.stamina < 12.0 || e.slipping) best_vuln = std::min(best_vuln, d);
            }
            if (armed && best_vuln < 1e8) score -= 3.0 * std::max(0.0, best_vuln - 4.5);
            if (v11 && shield_w > 0.0 && m.embed_state == "air") {
                int thr = -1;
                double thr_d = 10.0;
                for (int i = 0; i < n; ++i) {
                    if (i == me) continue;
                    const PlayerState& e = E.players[i];
                    if (!e.alive || e.embed_state != "air" || e.stamina < 12.0) continue;
                    double d = length(e.pos - m.pos);
                    if (d < thr_d) {
                        thr_d = d;
                        thr = i;
                    }
                }
                if (thr >= 0) {
                    Vec2 u = normalize(E.players[thr].ball_pos - m.pos, {0.0, 0.0});
                    if (len2(u) > 0.5) {
                        Vec2 ideal = m.pos + u * 1.7;
                        score -= shield_w * std::min(3.0, length(m.ball_pos - ideal));
                    }
                }
            }
        }
        if (v8 && m.embed_state != "air" && nearest < 9.0) score -= 22.0 * (9.0 - nearest);
        if (extra && nearest < 9.0) {
            double gap = 1e9;
            for (const auto& pil : E.pillars)
                gap = std::min(gap, length(m.pos - Vec2{pil.x, pil.y}) - pil.r - rules.player_radius);
            for (const auto& w : E.walls) {
                Vec2 q = closest_on_segment(m.pos, {w.x1, w.y1}, {w.x2, w.y2});
                gap = std::min(gap, length(m.pos - q) - w.r - rules.player_radius);
            }
            if (gap < 1.2) score -= 18.0 * (1.2 - gap);
        }
        return score;
    }

    Plan random_plan(const std::vector<int>& targets, bool embedded) {
        Plan p;
        p.valid = true;
        p.target = targets.empty() ? -1 : targets[rng.range(static_cast<int>(targets.size()))];
        int mm = rng.range(10);
        if (mm < 4) {
            p.moveMode = M_DIR;
            double ang = PI2 * rng.range(16) / 16.0;
            p.mdir = {std::cos(ang), std::sin(ang)};
        } else if (mm == 4) p.moveMode = M_NONE;
        else if (mm == 5) p.moveMode = M_TOWARD;
        else if (mm == 6) p.moveMode = M_AWAY;
        else if (mm == 7) p.moveMode = M_CENTER;
        else if (mm == 8) p.moveMode = M_BRAKE;
        else p.moveMode = rng.range(2) ? M_ORBIT_L : M_ORBIT_R;
        static const double stances[5] = {0.0, 0.4, 0.75, 1.0, 1.0};
        p.stance = stances[rng.range(5)];
        if (embedded) {
            p.whipMode = W_NONE;
            p.reel = rng.range(4) ? 1.0 : 0.0;
            if (rng.range(3) == 0) p.stance = 0.0;  // grapple
            return p;
        }
        int wm = rng.range(12);
        if (wm < 4) {
            p.whipMode = W_AIM;
            p.vdes = rng.range(2) ? 30.0 : 16.0;
            p.lead = (extra && rng.range(3) == 0) ? 0.35 : 0.1;
        } else if (wm == 4) p.whipMode = W_TANG_L;
        else if (wm == 5) p.whipMode = W_TANG_R;
        else if (wm < 9) {
            p.whipMode = W_DIR;
            double ang = PI2 * rng.range(16) / 16.0;
            p.wdir = {std::cos(ang), std::sin(ang)};
        } else if (wm < 11) {
            p.whipMode = W_NONE;
        } else {
            p.whipMode = W_NONE;
            p.reel = rng.range(2) ? 0.5 : 1.0;
        }
        if (v8 && p.stance >= 0.7 && p.reel <= 0.0 && rng.range(2) == 0) p.retract = 0.7;
        if (p.whipMode != W_NONE) {
            static const double pows[4] = {1.0, 1.0, 0.7, 0.45};
            p.wpow = pows[rng.range(4)];
            static const int wt[4] = {99, 99, 6, 3};
            p.whipTicks = wt[rng.range(4)];
            if (p.vdes < 1.0) p.vdes = 30.0;
            if (p.whipMode == W_TANG_L || p.whipMode == W_TANG_R) p.vdes = 22.0;
        }
        return p;
    }

    Action decide() {
        double t0 = cpu_now_ms();
        Action best_act;
        if (me < 0 || me >= n || !base_players[me].alive) return best_act;
        const PlayerState& s = base_players[me];
        // targets: nearest two enemies
        std::vector<std::pair<double, int>> ds;
        for (int i = 0; i < n; ++i) {
            if (i == me || !base_players[i].alive) continue;
            ds.push_back({len2(base_players[i].pos - s.pos), i});
        }
        std::sort(ds.begin(), ds.end());
        std::vector<int> targets;
        for (size_t i = 0; i < ds.size() && i < 2; ++i) targets.push_back(ds[i].second);
        bool embedded = (s.embed_state != "air");

        // Strike discipline: whip only in short bursts, only when a target is actually reachable
        // and there is stamina to finish the strike; otherwise keep the hammer home and rest.
        whip_allowed = 99;
        if (v13) {
            const int max_burst = 8;
            if (whip_burst > 0) {
                whip_allowed = std::max(0, max_burst - whip_burst);
            } else if (whip_rest < 5 || s.stamina < 20.0) {
                whip_allowed = 0;
            } else {
                bool in_range = false;
                for (int i = 0; i < n; ++i) {
                    if (i == me || !base_players[i].alive) continue;
                    const PlayerState& e = base_players[i];
                    Vec2 ep = e.pos + e.vel * 0.2;
                    if (length(ep - s.ball_pos) <= 5.6 && length(ep - s.pos) <= 8.0) in_range = true;
                }
                whip_allowed = in_range ? max_burst : 0;
            }
        }
        std::vector<Plan> cands;
        if (prevBest.valid) cands.push_back(prevBest);
        auto mk = [&](int mm, Vec2 md, double st, int wm, double wp, double vd, double reel, int tg) {
            Plan p;
            p.valid = true;
            p.moveMode = mm;
            p.mdir = md;
            p.stance = st;
            p.whipMode = wm;
            p.wpow = wp;
            p.vdes = vd;
            p.reel = reel;
            p.target = tg;
            cands.push_back(p);
        };
        int t1 = targets.empty() ? -1 : targets[0];
        if (embedded) {
            mk(M_NONE, {0, 0}, 1.0, W_NONE, 0, 0, 1.0, t1);
            mk(M_CENTER, {0, 0}, 1.0, W_NONE, 0, 0, 1.0, t1);
            mk(M_AWAY, {0, 0}, 1.0, W_NONE, 0, 0, 1.0, t1);
            mk(M_BRAKE, {0, 0}, 1.0, W_NONE, 0, 0, 1.0, t1);
            mk(M_NONE, {0, 0}, 0.0, W_NONE, 0, 0, 1.0, t1);
            mk(M_NONE, {0, 0}, 1.0, W_NONE, 0, 0, 0.0, t1);
            mk(M_TOBALL, {0, 0}, 1.0, W_NONE, 0, 0, 1.0, t1);
            mk(M_TOBALL, {0, 0}, 0.8, W_NONE, 0, 0, 1.0, t1);
            mk(M_TOBALL, {0, 0}, 0.0, W_NONE, 0, 0, 0.0, t1);
            mk(M_TOBALL, {0, 0}, 0.0, W_NONE, 0, 0, 1.0, t1);
            for (int k = 0; k < 8; ++k) {
                double ang = PI2 * k / 8.0;
                mk(M_DIR, {std::cos(ang), std::sin(ang)}, 1.0, W_NONE, 0, 0, 1.0, t1);
                mk(M_DIR, {std::cos(ang), std::sin(ang)}, 0.0, W_NONE, 0, 0, 0.0, t1);
            }
        } else {
            mk(M_NONE, {0, 0}, 1.0, W_NONE, 0, 0, 0.0, t1);
            mk(M_BRAKE, {0, 0}, 1.0, W_NONE, 0, 0, 0.0, t1);
            mk(M_CENTER, {0, 0}, 1.0, W_NONE, 0, 0, 0.0, t1);
            mk(M_CENTER, {0, 0}, 0.0, W_NONE, 0, 0, 0.0, t1);
            for (int tg : targets) {
                mk(M_NONE, {0, 0}, 1.0, W_AIM, 1.0, 30.0, 0.0, tg);
                mk(M_TOWARD, {0, 0}, 1.0, W_AIM, 1.0, 30.0, 0.0, tg);
                mk(M_AWAY, {0, 0}, 1.0, W_AIM, 1.0, 30.0, 0.0, tg);
                mk(M_CENTER, {0, 0}, 1.0, W_AIM, 1.0, 30.0, 0.0, tg);
                mk(M_NONE, {0, 0}, 0.75, W_AIM, 0.7, 30.0, 0.0, tg);
                mk(M_TOWARD, {0, 0}, 0.3, W_NONE, 0, 0, 0.0, tg);
                mk(M_AWAY, {0, 0}, 0.0, W_NONE, 0, 0, 0.0, tg);
            }
            if (v8) {
                auto mkjab = [&](int mm, double st, int ticks, int tg, double rt, int wm) {
                    Plan p;
                    p.valid = true;
                    p.moveMode = mm;
                    p.stance = st;
                    p.whipMode = wm;
                    p.wpow = 1.0;
                    p.vdes = 30.0;
                    p.whipTicks = ticks;
                    p.target = tg;
                    p.retract = rt;
                    cands.push_back(p);
                };
                for (int tg : targets) {
                    for (int k : {4, 6, 8}) {
                        if (v10 && k == 8) continue;
                        double rt = v10 ? 1.0 : 0.7;
                        mkjab(M_NONE, 1.0, k, tg, rt, W_AIM);
                        mkjab(M_TOWARD, 1.0, k, tg, rt, W_AIM);
                        mkjab(M_CENTER, 1.0, k, tg, rt, W_AIM);
                        if (v10) mkjab(M_AWAY, 1.0, k, tg, rt, W_AIM);
                    }
                    if (!v10) mkjab(M_AWAY, 1.0, 6, tg, 0.7, W_AIM);
                }
                mkjab(M_NONE, 1.0, 0, t1, 0.7, W_NONE);
                mkjab(M_CENTER, 1.0, 0, t1, 0.7, W_NONE);
                mkjab(M_BRAKE, 1.0, 0, t1, 0.7, W_NONE);
                mkjab(M_AWAY, 1.0, 0, t1, 0.7, W_NONE);
                mkjab(M_TOWARD, 1.0, 0, t1, 0.7, W_NONE);
                mkjab(M_CENTER, 1.0, 0, t1, 0.4, W_NONE);
                mkjab(M_NONE, 1.0, 0, t1, 1.0, W_NONE);
            }
            mk(M_NONE, {0, 0}, 1.0, W_TANG_L, 1.0, 22.0, 0.0, t1);
            mk(M_NONE, {0, 0}, 1.0, W_TANG_R, 1.0, 22.0, 0.0, t1);
            mk(M_CENTER, {0, 0}, 1.0, W_TANG_L, 0.6, 22.0, 0.0, t1);
            mk(M_CENTER, {0, 0}, 1.0, W_TANG_R, 0.6, 22.0, 0.0, t1);
            mk(M_NONE, {0, 0}, 1.0, W_NONE, 0, 0, 0.5, t1);
            mk(M_CENTER, {0, 0}, 1.0, W_NONE, 0, 0, 0.35, t1);
            mk(M_NONE, {0, 0}, 1.0, W_NONE, 0, 0, 1.0, t1);
            for (int k = 0; k < 8; ++k) {
                double ang = PI2 * k / 8.0;
                Vec2 d{std::cos(ang), std::sin(ang)};
                mk(M_DIR, d, 0.0, W_NONE, 0, 0, 0.0, t1);
                mk(M_DIR, d, 1.0, W_NONE, 0, 0, 0.0, t1);
            }
            // recoil braking: whip along my slide (or outward) so the recoil shoves me back to safety
            auto mkdir = [&](int mm, Vec2 wd, double st, int ticks) {
                Plan p;
                p.valid = true;
                p.moveMode = mm;
                p.stance = st;
                p.whipMode = W_DIR;
                p.wdir = wd;
                p.wpow = 1.0;
                p.whipTicks = ticks;
                p.target = t1;
                cands.push_back(p);
            };
            double spd = length(s.vel);
            if (extra && spd > 2.5) {
                Vec2 vd = s.vel / spd;
                mkdir(M_BRAKE, vd, 1.0, 2);
                mkdir(M_BRAKE, vd, 1.0, 4);
                mkdir(M_BRAKE, vd, 1.0, 8);
                mkdir(M_CENTER, vd, 1.0, 4);
            }
            if (extra && E.ground_margin(s.pos) < 3.5 && len2(s.pos) > 1.0) {
                Vec2 od = normalize(s.pos, {1.0, 0.0});
                mkdir(M_CENTER, od, 1.0, 3);
                mkdir(M_CENTER, od, 1.0, 8);
            }
        }

        {
            int alive_en = static_cast<int>(ds.size());
            int total_en = std::max(1, n - 1);
            death_scale = extra ? (0.25 + 0.75 * static_cast<double>(alive_en) / static_cast<double>(total_en)) : 1.0;
        }
        double best = -1e18;
        Plan bestPlan;
        double bestEx = -1e18;
        Plan bestExPlan;
        Action bestExAct;
        size_t idx = 0;
        int evaluated = 0;
        while (true) {
            Plan p;
            if (idx < cands.size()) {
                p = cands[idx];
            } else {
                p = random_plan(targets, embedded);
            }
            ++idx;
            Action first;
            double sc = evaluate(p, &first);
            if (idx == 1 && prevBest.valid) sc += (v8 ? 12.0 : 6.0);  // hysteresis for the incumbent plan
            ++evaluated;
            if (sc > best) {
                best = sc;
                bestPlan = p;
                best_act = first;
            }
            if (v10 && embedded && p.stance >= 0.75 && p.reel >= 0.99 && sc > bestEx) {
                bestEx = sc;
                bestExPlan = p;
                bestExAct = first;
            }
            if (cpu_now_ms() - t0 > budget_ms) break;
            if (evaluated >= 400) break;
        }
        // Stuck hammer: commit to pulling it out unless that plan gets me killed in the rollout.
        if (v10 && embedded && bestEx > -500.0 * death_scale && bestEx > -1e17) {
            best = bestEx;
            bestPlan = bestExPlan;
            best_act = bestExAct;
        }
        if (best_act.whip_power > 0.01 && (std::abs(best_act.whip_x) + std::abs(best_act.whip_y)) > 1e-6) {
            whip_burst += 1;
            whip_rest = 0;
        } else {
            whip_burst = 0;
            if (whip_rest < 1000) whip_rest += 1;
        }
        prevBest = bestPlan;
        if (prevBest.whipTicks < 90 && prevBest.whipTicks > 0) prevBest.whipTicks -= 1;
        last_evals = evaluated;
        last_score = best;
        return best_act;
    }
    int last_evals = 0;
    double last_score = 0.0;
};

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Bot bot;
    Rules rules;
    bot.init_rules(rules);
    std::string line;
    #ifdef BOT_DEBUG
    bool debug = true;
#else
    bool debug = false;
#endif
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg;
        try {
            msg = chain_json::parse(line);
        } catch (...) {
            continue;
        }
        std::string t = msg.get_string("t");
        if (t == "init") {
            try {
                if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                    rules = Rules::from_json(*rv);
            } catch (...) {
            }
            bot.init_rules(rules);
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            try {
                if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                    double t0 = cpu_now_ms();
                    bot.load_obs(*obs);
                    act = bot.decide();
                    if (debug)
                        std::cerr << "turn " << turn << " evals " << bot.last_evals << " score " << bot.last_score
                                  << " ms " << (cpu_now_ms() - t0) << "\n";
                }
            } catch (...) {
                act = Action{};
                act.stance = 1.0;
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
