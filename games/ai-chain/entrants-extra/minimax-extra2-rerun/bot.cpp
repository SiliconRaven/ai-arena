// AI Chain Arena bot: model-predictive control on top of the real referee engine.
// Protocol: aae-step-1 (NDJSON on stdin/stdout, flush every reply; debug to stderr only).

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

double now_ms() {
    return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count();
}

struct Bot {
    Rules rules;
    int seat = 0;
    uint64_t seed = 1;
    int n = 0;
    // Real-game bookkeeping for kill-credit estimation.
    std::vector<double> prev_hp;
    std::vector<int> touch_tick;
    std::vector<int> dmg_tick;
    int last_tick = -1;
};

Engine make_engine(const chain_json::Value& o, const Bot& bot) {
    Engine e;
    e.rules = bot.rules;
    e.seed = bot.seed;
    e.tick = static_cast<int>(o.get_int("tick", 0));
    e.finished = false;
    e.arena_radius = o.get_number("arena_radius", bot.rules.initial_radius);

    auto read_shape = [](const chain_json::Value& pv) {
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
        return pf;
    };
    if (const auto* a = o.find("platforms"); a && a->is_array())
        for (const auto& pv : a->arr_val)
            if (pv.is_object()) e.platforms.push_back(read_shape(pv));
    if (const auto* a = o.find("pits"); a && a->is_array())
        for (const auto& pv : a->arr_val)
            if (pv.is_object()) {
                Platform pf = read_shape(pv);
                pf.role = "pit";
                e.pits.push_back(pf);
            }
    if (const auto* a = o.find("pillars"); a && a->is_array())
        for (const auto& p : a->arr_val)
            if (p.is_object()) e.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    if (const auto* a = o.find("walls"); a && a->is_array())
        for (const auto& w : a->arr_val)
            if (w.is_object())
                e.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                   w.get_number("y2"), w.get_number("r", 0.8)});

    std::vector<PlayerState> pls;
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
            st.slip_timer = st.slipping ? bot.rules.slip_recovery_ticks : 0;
            pls.push_back(st);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            for (auto& pl : pls) {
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
                        if (wp.is_array() && wp.arr_val.size() >= 2)
                            pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                break;
            }
        }
    }
    // Order by seat so indices match seat numbers.
    std::sort(pls.begin(), pls.end(), [](const PlayerState& a, const PlayerState& b) { return a.seat < b.seat; });
    e.players = pls;
    int n = static_cast<int>(e.players.size());
    e.hit_cooldowns.assign(n, std::vector<int>(n, 0));
    return e;
}

Action enemy_policy(const PlayerState& p, const PlayerState& me, int t) {
    Action a;
    double sp = length(p.vel);
    if (sp > 1.0) {
        double k = std::min(1.0, sp / 3.0) / sp;
        a.move_x = p.vel.x * k;
        a.move_y = p.vel.y * k;
    }
    a.stance = p.stance;
#ifndef BOT_NO_FEAR
    if (t < 2 && p.embed_state == "air" && p.stamina > 25.0) {
        Vec2 d = (me.pos + me.vel * 0.1) - p.ball_pos;
        double dist = length(d);
        if (dist > 0.3 && dist < 6.5) {
            a.whip_x = d.x / dist;
            a.whip_y = d.y / dist;
            a.whip_power = 0.7;
        }
    }
#endif
    return a;
}

static const double kC8[8][2] = {{1, 0}, {0.7071, 0.7071}, {0, 1}, {-0.7071, 0.7071},
                                  {-1, 0}, {-0.7071, -0.7071}, {0, -1}, {0.7071, -0.7071}};

// Follow-up policy after the committed "hold" ticks: keep the plan, but steer to safety when the
// ground under the feet is running out (this is what makes "stuck on a wall while the ring closes"
// visible to the rollout instead of silently fatal).
Action cont_policy(const Engine& e, int me_i, const Action& cand) {
    Action a = cand;
    a.whip_power = 0.0;
    a.whip_x = 0.0;
    a.whip_y = 0.0;
    const PlayerState& me = e.players[me_i];
    double danger = std::min(e.ground_margin(me.pos), e.arena_radius - length(me.pos));
    if (danger < 1.5) {
        double best = -1e9;
        Vec2 bd{0.0, 0.0};
        for (int k = 0; k < 8; ++k) {
            Vec2 d = {kC8[k][0], kC8[k][1]};
            Vec2 p = me.pos + me.vel * 0.2 + d * 1.1;
            double m = std::min(e.ground_margin(p), e.arena_radius - length(p));
            double clear = 1e9;
            for (const auto& pil : e.pillars)
                clear = std::min(clear, length(p - Vec2{pil.x, pil.y}) - pil.r - e.rules.player_radius);
            for (const auto& w : e.walls)
                clear = std::min(clear, length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) - w.r -
                                            e.rules.player_radius);
            if (clear < 0.0) m -= 4.0;
            if (m > best) {
                best = m;
                bd = d;
            }
        }
        a.move_x = bd.x;
        a.move_y = bd.y;
        a.stance = 1.0;
        a.reel_power = std::min(a.reel_power, 0.4);
    }
    return a;
}

struct Rollout {
    double value = 0.0;
    bool died = false;
    int death_tick = 9999;
};

Rollout simulate(const Engine& base, const Bot& bot, const Action& cand, int hold, int H) {
    Rollout r;
    Engine e = base;
    const int n = static_cast<int>(e.players.size());
    const int me_i = bot.seat;
    std::vector<Action> acts(n);
    std::vector<double> hp0(n);
    std::vector<bool> touched(n, false);
    for (int i = 0; i < n; ++i) hp0[i] = e.players[i].hp;
    double min_margin = 1e9;
    int ball_bad = 0;
    double dmg_dealt = 0.0;

    for (int t = 0; t < H; ++t) {
        for (int i = 0; i < n; ++i) {
            if (i == me_i) {
                acts[i] = (t < hold) ? cand : cont_policy(e, me_i, cand);
            } else {
                acts[i] = enemy_policy(e.players[i], e.players[me_i], t);
            }
        }
        e.step(acts);
        const PlayerState& me = e.players[me_i];
        if (!me.alive) {
            r.died = true;
            r.death_tick = t;
            r.value = -1e6 + t * 1000.0;
            return r;
        }
        double gm = e.ground_margin(me.pos);
        min_margin = std::min(min_margin, gm);
        if (!e.is_on_ground(me.ball_pos) || me.ball_z < -0.12) ++ball_bad;
        for (int i = 0; i < n; ++i) {
            if (i == me_i) continue;
            const PlayerState& p = e.players[i];
            if (!p.alive) continue;
            if (p.hp < hp0[i] - 1e-6) {
                touched[i] = true;
                dmg_dealt += hp0[i] - p.hp;
            }
            if (length(p.pos - me.ball_pos) < bot.rules.ball_radius + bot.rules.player_radius + 0.12 ||
                length(p.pos - me.pos) < 2.0 * bot.rules.player_radius + 0.12) {
                touched[i] = true;
            }
        }
        if (e.finished) break;
    }

    const PlayerState& me = e.players[me_i];
    double v = 0.0;
    const bool ball_ok = e.is_on_ground(me.ball_pos) && me.ball_z > -0.12;
    v += me.hp * 1.2;
    double gm = e.ground_margin(me.pos);
    v += std::min(gm, 2.5) * 5.0;
    v += std::min(min_margin, 1.5) * 10.0;
    double rr = length(me.pos);
    double over = std::max(0.0, rr - (e.arena_radius - 1.5));
    v -= over * 12.0;
    if (rr > e.arena_radius - 0.45) v -= 60.0;
    double spd = length(me.vel);
    v -= std::max(0.0, spd - 5.0) * 1.2;
    if (me.slipping) v -= 12.0;

    v += dmg_dealt * 1.6;

    double nearest = 1e9;
    double threat = 0.0;
    for (int i = 0; i < n; ++i) {
        if (i == me_i) continue;
        const PlayerState& p = e.players[i];
        if (!p.alive) {
            v += touched[i] ? 55.0 : 14.0;
            continue;
        }
        double d = length(p.pos - me.pos);
        nearest = std::min(nearest, d);
        if (d < 2.4) v -= (2.4 - d) * 4.0;
        Vec2 to = p.pos - me.ball_pos;
        double bd = length(to);
        if (bd > 1e-6 && ball_ok) {
            double closing = dot(me.ball_vel - p.vel, to / bd);
            double prox = std::max(0.0, 1.0 - bd / 6.0);
            threat = std::max(threat, closing * prox);
        }
    }
    v += threat * 1.3;
    // Brace when an enemy hammer is inbound: braced grip absorbs 4.5 knockback and only breaks
    // at v_rel >= 9.6, while a light body breaks at ~1.9 and slides off the island.
    {
        double inbound = 0.0;
        for (int i = 0; i < n; ++i) {
            if (i == me_i || !e.players[i].alive || e.players[i].embed_state != "air") continue;
            Vec2 to = me.pos - e.players[i].ball_pos;
            double d = length(to);
            if (d < 5.5 && d > 1e-6) {
                double closing = dot(e.players[i].ball_vel - me.vel, to / d);
                if (closing > 2.0) inbound = std::max(inbound, closing * (1.0 - d / 5.5));
            }
        }
        if (inbound > 0.0) v += std::min(1.0, inbound / 4.0) * 18.0 * me.stance;
    }
    if (e.arena_radius < 3.6) {
        double bd0 = length(me.ball_pos - me.pos);
        v -= std::max(0.0, bd0 - 3.2) * 5.0;
    }
    if (nearest < 1e8) {
        double want = 4.8;
        v -= std::abs(nearest - want) * 0.9;
    }

    if (!ball_ok) {
        v -= 45.0 + 15.0 * std::min(1.5, std::max(0.0, -me.ball_z));
        if (length(me.ball_pos - me.pos) > 0.92 * bot.rules.chain_length) v -= 25.0;
    }
    v -= ball_bad * 5.0;
    if (me.embed_state != "air") v -= 6.0;
    v += me.stamina * 0.08;
    // Standing next to a pillar/wall is a wall-crush risk when an enemy hammer is in reach.
    if (nearest < 6.5) {
        double clear = 1e9;
        for (const auto& pil : e.pillars) clear = std::min(clear, length(me.pos - Vec2{pil.x, pil.y}) - pil.r);
        for (const auto& w : e.walls)
            clear = std::min(clear, length(me.pos - closest_on_segment(me.pos, {w.x1, w.y1}, {w.x2, w.y2})) - w.r);
        double gap = clear - bot.rules.player_radius;
        if (gap < 1.9) v -= (1.9 - gap) * 20.0;
    }
    r.value = v;
    return r;
}

Action decide(Bot& bot, const Engine& base, double budget_ms) {
    const int n = static_cast<int>(base.players.size());
    const int me_i = bot.seat;
    if (me_i < 0 || me_i >= n || !base.players[me_i].alive) return Action{};
    const PlayerState& me = base.players[me_i];

    const double t0 = now_ms();
    const int H = 12;
    const int hold = 3;

    static const double kDirs[12][2] = {{1, 0}, {0.866, 0.5}, {0.5, 0.866}, {0, 1}, {-0.5, 0.866}, {-0.866, 0.5},
                                        {-1, 0}, {-0.866, -0.5}, {-0.5, -0.866}, {0, -1}, {0.5, -0.866}, {0.866, -0.5}};
    static const double kStances[3] = {0.0, 0.55, 1.0};

    struct Scored {
        Action a;
        double v;
    };
    std::vector<Scored> phase1;
    phase1.reserve(40);
    // Guaranteed-safe default first (stay put, braced).
    {
        Action a;
        a.stance = 1.0;
        phase1.push_back({a, -1e18});
    }
    for (int m = 0; m < 13; ++m) {
        for (int s = 0; s < 3; ++s) {
            Action a;
            if (m < 12) {
                a.move_x = kDirs[m][0];
                a.move_y = kDirs[m][1];
            }
            a.stance = kStances[s];
            phase1.push_back({a, 0.0});
        }
    }
    for (size_t i = 0; i < phase1.size(); ++i) {
        Rollout r = simulate(base, bot, phase1[i].a, hold, H);
        phase1[i].v = r.value;
        if (now_ms() - t0 > budget_ms) break;
    }
    // Sort best-first.
    std::sort(phase1.begin(), phase1.end(), [](const Scored& a, const Scored& b) { return a.v > b.v; });

    std::vector<Scored> all = phase1;
    const bool ball_out_now = !base.is_on_ground(me.ball_pos) || me.ball_z < -0.05;
    // Whipping while the hammer hangs over the void only drags us out; whipping while slipping
    // is our only block/counter, so only the first case is forbidden.
    const bool no_whip = ball_out_now;
    int top = std::min<int>(ball_out_now ? 3 : 2, static_cast<int>(phase1.size()));
    // Whip directions: 8 fixed + aimed at each enemy body and each enemy ball.
    std::vector<Vec2> wdirs;
    for (int k = 0; k < 12; k += 1) wdirs.push_back({kDirs[k][0], kDirs[k][1]});
    auto add_aim = [&](const Vec2& target, const Vec2& tvel) {
        Vec2 lead = target + tvel * 0.15;
        Vec2 d = lead - me.ball_pos;
        if (length(d) > 0.3) wdirs.push_back(normalize(d));
    };
    for (int i = 0; i < n; ++i) {
        if (i == me_i || !base.players[i].alive) continue;
        add_aim(base.players[i].pos, base.players[i].vel);
        if (base.players[i].embed_state == "air") add_aim(base.players[i].ball_pos, base.players[i].ball_vel);
    }

    for (int t = 0; t < top; ++t) {
        if (!no_whip) {
            for (const Vec2& wd : wdirs) {
                Action a = phase1[t].a;
                a.whip_x = wd.x;
                a.whip_y = wd.y;
                a.whip_power = 1.0;
                all.push_back({a, 0.0});
            }
        }
        for (double rp : {0.45, 0.85, 1.0}) {
            Action a = phase1[t].a;
            a.reel_power = rp;
            all.push_back({a, 0.0});
        }
    }
    // Always offer the extraction / rescue options.
    for (double st : {0.2, 1.0}) {
        for (double rp : {0.5, 1.0}) {
            Action a;
            a.stance = st;
            a.reel_power = rp;
            all.push_back({a, 0.0});
        }
    }

    // Evaluate phase 2 (phase 1 already scored).
    std::vector<Scored> final_c;
    for (auto& s : phase1) final_c.push_back(s);
    for (size_t i = phase1.size(); i < all.size(); ++i) {
        Rollout r = simulate(base, bot, all[i].a, hold, H);
        final_c.push_back({all[i].a, r.value});
        if (now_ms() - t0 > budget_ms) break;
    }
    std::sort(final_c.begin(), final_c.end(), [](const Scored& a, const Scored& b) { return a.v > b.v; });
    if (final_c.empty()) return Action{};
    // Long-horizon verification: a hammer launched now kills us just past the 12-tick horizon, so
    // re-check the best few candidates on a 20-tick rollout and keep the first one that survives.
    int check = std::min<int>(9, static_cast<int>(final_c.size()));
    Action pick = final_c[0].a;
    bool found = false;
    for (int i = 0; i < check; ++i) {
        if (final_c[i].v < -1e5) break;
        Rollout r = simulate(base, bot, final_c[i].a, hold, 24);
        if (!r.died) {
            pick = final_c[i].a;
            found = true;
            break;
        }
        if (now_ms() - t0 > budget_ms) break;
    }
    if (!found) pick = final_c[0].a;
    return pick;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Bot bot;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                bot.rules = Rules::from_json(*rv);
            bot.seat = static_cast<int>(msg.get_int("seat", 0));
            bot.seed = static_cast<uint64_t>(msg.get_int("seed", 1));
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                Engine e = make_engine(*obs, bot);
                bot.n = static_cast<int>(e.players.size());
                act = decide(bot, e, 15.0);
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
