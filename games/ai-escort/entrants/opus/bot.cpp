// AI Escort v0.2 — Slot 1 (Opus): battery runner + slide-bow archer.
//
// Role (team plan): main battery logistics.
//   * rush the centre battery (#3) at kick-off, bring it to the cart (full battery: swap at cart <= 70),
//   * keep the cart powered: own battery charging on a charger -> fetch it just in time -> swap at the cart
//     (cart <= 15 and hand >= 60, or cart empty) -> carry the old one back to the best empty charger,
//   * guard our charging battery while waiting (empty hands = can shoot), steal enemy charger batteries
//     opportunistically (and re-place them on the same charger = ownership transfer),
//   * fight with lead aim, charge+dash Lv2 starts, dash-release / dodge-dash, Lv1 snap shots to break steals.
// Team board (agreed by the whole team): bit0-2 battery claimed / carried (id+1), bit3-5 charger target (id+1),
// bit6-9 enemy being attacked (pid+1), bit10-23 unused (0).
//
// @escort-signal {"word":0,"text":"Opus：空闲，护送本车/守桩。"}
// @escort-signal {"mask":0,"word":0,"text":"Opus：电池={b}(编号+1) 桩={c}(编号+1) 攻击={t}(pid+1)。","fields":{"b":[0,3],"c":[3,3],"t":[6,4]}}

#include "native/bots/policies.hpp"

namespace contestant {

using namespace escort;

#ifndef NO_SWAP25
#define OPT_SWAP25 1
#endif
#ifndef NO_SAFE_PICK
#define OPT_SAFE_PICK 1
#endif
#ifndef TRAVEL_DASH_ST
#define TRAVEL_DASH_ST 95.0
#endif
#ifndef DEAD_FETCH_Q
#define DEAD_FETCH_Q 90.0
#endif
#ifndef DENY_PROG
#define DENY_PROG 82.0
#endif
#ifndef PRESTEAL
#define PRESTEAL 1
#endif
#ifndef SAFE_GR
#define SAFE_GR 10.5
#endif
#ifndef DROP_R
#define DROP_R 10.5
#endif
#ifndef SAFE_R
#define SAFE_R 12.5
#endif

struct OpusState {
    int last_tick = -100000;
    TeamMemory mem;
    int strafe_sign = 1;
    int strafe_until = 0;
    int last_seen_tick = -1000;
    double last_ex = 0.0, last_ey = 0.0;
};

inline OpusState& opus_state() {
    static OpusState s;
    return s;
}

inline double o_range(const Rules& r, int lv) { return lv >= 3 ? r.lv3_range : (lv == 2 ? r.lv2_range : r.lv1_range); }
inline double o_dmg(const Rules& r, int lv) { return lv >= 3 ? r.lv3_dmg : (lv == 2 ? r.lv2_dmg : r.lv1_dmg); }
inline double o_speed(const Rules& r, int lv) { return lv >= 3 ? r.lv3_speed : (lv == 2 ? r.lv2_speed : r.lv1_speed); }

inline double o_path(const NavGrid& nav, double x0, double y0, double x1, double y1) {
    double d = nav.path_dist(x0, y0, x1, y1);
    return d > 1e8 ? 999.0 : d;
}

// Any living teammate (self included) within r of (x, y)?
inline bool o_mate_near(const Engine& eng, int team, double x, double y, double r) {
    for (int s = 0; s < 4; ++s) {
        const auto& m = eng.players[team * 4 + s];
        if (m.alive && dist(m.x, m.y, x, y) <= r) return true;
    }
    return false;
}

inline int o_enemies_near(const Engine& eng, int team, double x, double y, double r) {
    int n = 0;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (e.team == team || !e.alive || !eng.can_team_see_player(team, i)) continue;
        if (dist(e.x, e.y, x, y) <= r) n++;
    }
    return n;
}

// Visible, armed enemies (not carrying / channelling) that have a clear shot at (x, y) within r.
inline int o_threats_at(const Engine& eng, int team, double x, double y, double r) {
    int n = 0;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (e.team == team || !e.alive || !eng.can_team_see_player(team, i)) continue;
        if (e.carrying_battery >= 0 || e.pull_ticks > 0) continue;
        if (dist(e.x, e.y, x, y) > r) continue;
        if (!eng.has_clear_shot(e.x, e.y, x, y)) continue;
        n++;
    }
    return n;
}

// Is enemy e channeling a steal of one of OUR batteries (cart or a charger we own)?
inline bool o_pulling_ours(const Engine& eng, int team, const Player& e) {
    if (e.pull_ticks <= 0) return false;
    if (e.pull_target_cart == team) return true;
    int c = e.pull_target_charger;
    return c >= 0 && c < static_cast<int>(eng.chargers.size()) && eng.chargers[c].last_team == team;
}

inline Vec2 o_side_dir(const Engine& eng, const Player& me, double tx, double ty, int sign) {
    Vec2 to = norm_vec(tx - me.x, ty - me.y);
    Vec2 s{-to.y * sign, to.x * sign};
    if (eng.circle_hits_wall(me.x + s.x * 1.4, me.y + s.y * 1.4, eng.rules.player_radius)) { s.x = -s.x; s.y = -s.y; }
    return s;
}

inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    OpusState& S = opus_state();
    if (eng.tick == 0 || eng.tick < S.last_tick) S = OpusState();
    S.last_tick = eng.tick;
    const Rules& R = eng.rules;
    const Player& me = eng.players[my_pid];
    const int team = me.team;
    S.mem.update(eng, team);

    Action a;
    a.aim_x = me.aim_x;
    a.aim_y = me.aim_y;
    if (!me.alive) {
        board.set(0);
        return a;
    }

    const Cart& cart = eng.carts[team];
    const int nch = static_cast<int>(eng.chargers.size());
    const int cart_bid = cart.battery_id;
    const double cart_q = cart_bid >= 0 ? eng.batteries[cart_bid].charge : 0.0;
    const double cart_secs = cart_q / R.drain_per_sec + cart.start_delay / static_cast<double>(R.tick_rate);
    const double WALK = R.move_speed, CARRY = R.move_speed * R.carry_speed_mult;
    const bool carrying = me.carrying_battery >= 0;
    const bool cart_dead = cart_bid < 0 || cart_q <= 0.5;
    // Charge still needed on the cart to reach 100%.
    const double finish_q = std::max(0.0, 100.0 - cart.progress) * R.drain_per_sec / R.progress_per_sec;

    if (eng.tick >= S.strafe_until) {
        uint32_t h = eng.match_random ^ (static_cast<uint32_t>(eng.tick) * 2654435761u) ^ (static_cast<uint32_t>(my_pid) * 40503u);
        h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
        S.strafe_sign = (h & 1u) ? 1 : -1;
        S.strafe_until = eng.tick + 14 + static_cast<int>((h >> 3) % 16u);
    }

    // ---- Teammates: board claims and batteries they carry
    int claim_slot[4] = {-1, -1, -1, -1};
    double mate_incoming = -1.0;
    for (int s = 0; s < 4; ++s) {
        int mid = team * 4 + s;
        if (mid == my_pid) continue;
        const auto& m = eng.players[mid];
        if (!m.alive) continue;
        int b = static_cast<int>(board.get(s) & 7u) - 1;
        if (b >= 0 && b < 4 && claim_slot[b] < 0) claim_slot[b] = s;
        if (m.carrying_battery >= 0) mate_incoming = std::max(mate_incoming, eng.batteries[m.carrying_battery].charge);
    }
    auto yield_to_mate = [&](int b) { return b >= 0 && b < 4 && claim_slot[b] >= 0 && claim_slot[b] < me.slot; };
    // Steal targets: any teammate already on it keeps it (no double-up).
    auto mate_on_steal = [&](int b) { return b >= 0 && b < 4 && claim_slot[b] >= 0; };
    // Ground battery: yield when a claiming teammate is closer to it.
    auto mate_closer = [&](int b) {
        if (b < 0 || b >= 4 || claim_slot[b] < 0) return false;
        const auto& m = eng.players[team * 4 + claim_slot[b]];
        const auto& bb = eng.batteries[b];
        return claim_slot[b] < me.slot || dist(m.x, m.y, bb.x, bb.y) < dist(me.x, me.y, bb.x, bb.y);
    };

    // ---- Visible enemies
    int best = -1;
    double best_sc = 1e9;
    bool best_urgent = false;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (e.team == team || !e.alive || !eng.can_team_see_player(team, i)) continue;
        double d = dist(me.x, me.y, e.x, e.y);
        if (d > 24.0) continue;
        bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
        bool po = o_pulling_ours(eng, team, e);
        double sc = d - (clear ? 4.0 : 0.0) - (e.carrying_battery >= 0 ? 4.0 : 0.0) - (po ? 14.0 : 0.0) -
                    (e.hp <= 62.0 ? 2.0 : 0.0) - (e.hp <= 28.0 ? 2.0 : 0.0) -
                    (dist(e.x, e.y, cart.x, cart.y) < 6.0 ? 2.0 : 0.0);
        if (sc < best_sc) { best_sc = sc; best = i; best_urgent = po; }
    }
    if (best >= 0) {
        S.last_seen_tick = eng.tick;
        S.last_ex = eng.players[best].x;
        S.last_ey = eng.players[best].y;
    }

    // ---- Battery logistics
    Vec2 goal{cart.x, cart.y};
    int claim_b = -1, claim_c = -1, target_pid = -1;
    bool urgent = false;       // time-critical logistics: only draw when threatened
    bool travel_dash = false;  // may dash purely for speed
    bool stealing = false;     // channelling a steal this decision
    bool guarding = false;
    Vec2 guard_anchor{cart.x, cart.y};

    auto best_empty_charger = [&](double x, double y) -> int {
        int bi = -1;
        double bs = 1e9;
        for (int c = 0; c < nch; ++c) {
            const auto& ch = eng.chargers[c];
            if (ch.battery_id >= 0) continue;
            double d1 = detail::charger_path(eng, S.mem, c, x, y);
            double d2 = detail::charger_path(eng, S.mem, c, cart.x, cart.y);
            double sc = d1 + 0.5 * d2 + 6.0 * o_enemies_near(eng, team, ch.x, ch.y, 8.0);
            if (sc < bs) { bs = sc; bi = c; }
        }
        return bi;
    };

    if (carrying) {
        const int cb = me.carrying_battery;
        const double q = eng.batteries[cb].charge;
        claim_b = cb;
        urgent = true;
        const bool cart_empty = cart_bid < 0;
        const bool full = q >= R.bat_max - 3.0;
        int ec = (q < R.bat_max - 1.5) ? best_empty_charger(me.x, me.y) : -1;
        bool to_cart = false, swap_now = false;
        if (cart_empty) {
            to_cart = (q > 1.0) || ec < 0;
            swap_now = true;
        } else {
            double swap_at = full ? 70.0 : (q >= 60.0 ? 15.0 : (q >= cart_q + 25.0 ? 4.0 : -1.0));
#ifdef OPT_SWAP25
            if (q >= cart_q + 25.0) swap_at = std::max(swap_at, cart_q + 0.1);
#endif
            if (q >= finish_q + 1.5) swap_at = std::max(swap_at, std::min(finish_q, 15.0));
            if (q < cart_q + 10.0) swap_at = -1.0;
            if (cart_q >= finish_q + 0.5) swap_at = -1.0;  // the cart already holds enough to finish
            if (swap_at >= 0.0) {
                double t_go = o_path(nav, me.x, me.y, cart.x, cart.y) / CARRY;
                double q_arr = std::max(0.0, cart_q - R.drain_per_sec * std::max(0.0, t_go - cart.start_delay / 20.0));
                if (ec < 0 || full || q_arr <= swap_at + 12.0) to_cart = true;
                swap_now = cart_q <= swap_at;
            }
            if (!to_cart && ec < 0) to_cart = true;
        }
#ifdef OPT_DROP_FIGHT
        if (best >= 0 && me.bat_debounce_cd == 0) {
            const Player& e = eng.players[best];
            double ed = dist(me.x, me.y, e.x, e.y);
            Vec2 dest = to_cart ? Vec2{cart.x, cart.y} : Vec2{eng.chargers[ec].x, eng.chargers[ec].y};
            double dest_d = dist(me.x, me.y, dest.x, dest.y);
            if (ed <= DROP_R && e.carrying_battery < 0 && e.pull_ticks == 0 && dest_d > 3.5 &&
                eng.has_clear_shot(e.x, e.y, me.x, me.y))
                a.drop_battery = true;
        }
#endif
        // An enemy channelling a steal of our cart: putting a battery on resets every such channel.
        bool cart_under_steal = false;
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (e.team != team && e.alive && eng.can_team_see_player(team, i) && e.pull_ticks > 0 && e.pull_target_cart == team)
                cart_under_steal = true;
        }
        if (cart_under_steal && !cart_empty && q >= 10.0 && dist(me.x, me.y, cart.x, cart.y) <= 6.0) {
            to_cart = true;
            swap_now = true;
        }
        if (to_cart) {
            goal = {cart.x, cart.y};
            if (dist(me.x, me.y, cart.x, cart.y) <= R.cart_interact_r - 0.05) {
                if (cart_empty) { if (q > 0.5) a.put_battery = true; }
                else if (swap_now) a.swap_battery = true;
            }
        } else {
            const auto& ch = eng.chargers[ec];
            claim_c = ec;
            goal = {ch.x, ch.y};
            if (dist(me.x, me.y, ch.x, ch.y) <= R.station_r - 0.05) a.put_battery = true;
        }
    } else {
        // Our battery on a charger (best charge, then closest)
        int own_c = -1;
        double own_q = -1.0, own_d = 1e9, own_sc = -1e9;
        for (int c = 0; c < nch; ++c) {
            const auto& ch = eng.chargers[c];
            if (ch.battery_id < 0 || ch.last_team != team) continue;
            if (yield_to_mate(ch.battery_id)) continue;
            double q = eng.batteries[ch.battery_id].charge;
            double d = detail::charger_path(eng, S.mem, c, me.x, me.y);
            double sc = q - 0.8 * d;
            if (sc > own_sc) { own_sc = sc; own_c = c; own_q = q; own_d = d; }
        }
        // Ground batteries we can see (or the untouched centre one)
        int gb = -1;
        double gd = 1e9;
        bool center_untouched = false;
        for (const auto& b : eng.batteries) {
            if (b.loc != BatLoc::Ground) continue;
            bool cu = b.id == 3 && dist2(b.x, b.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.01;
            if (!cu && !eng.can_team_see(team, b.x, b.y)) continue;
            if (mate_closer(b.id)) continue;
            if (cu) center_untouched = true;
            double d = o_path(nav, me.x, me.y, b.x, b.y);
            if (d < gd) { gd = d; gb = b.id; }
        }
        // Enemy batteries on chargers
        int steal_c = -1;
        double steal_sc = 1e9;
        for (int c = 0; c < nch; ++c) {
            const auto& ch = eng.chargers[c];
            if (ch.battery_id < 0 || ch.last_team == team || ch.last_team < 0) continue;
            if (mate_on_steal(ch.battery_id)) continue;
            double q = eng.batteries[ch.battery_id].charge;
            double d = detail::charger_path(eng, S.mem, c, me.x, me.y);
            double sc = d - q * 0.08 + 6.0 * o_enemies_near(eng, team, ch.x, ch.y, 7.0);
            if (sc < steal_sc) { steal_sc = sc; steal_c = c; }
        }

        const bool mate_brings = mate_incoming >= std::max(cart_q + 20.0, 30.0);
        double t_fetch = 1e9;
        if (own_c >= 0)
            t_fetch = own_d / WALK + detail::charger_path(eng, S.mem, own_c, cart.x, cart.y) / CARRY + 0.8;
        const double time_left = (R.max_ticks - eng.tick) / static_cast<double>(R.tick_rate);
        bool dead_fetch = false;
        if (own_c >= 0 && cart_dead && own_q > cart_q + 5.0) {
            const auto& och = eng.chargers[own_c];
            dead_fetch = own_q >= DEAD_FETCH_Q || own_q >= finish_q + 1.5 ||
                         time_left < own_q / R.drain_per_sec + t_fetch + 3.0 ||
                         (own_q >= 35.0 && o_enemies_near(eng, team, och.x, och.y, 9.0) > 0);
        }
        const bool need_fetch = own_c >= 0 && !mate_brings &&
                                (cart_dead ? dead_fetch
                                           : ((own_q >= 55.0 || own_q >= finish_q + 1.5) && cart_q < finish_q + 0.5 &&
                                              cart_secs <= t_fetch + 1.2));

        // Deny: the leading enemy cart can finish with what it holds and is ahead of us
        int deny_t = -1;
        for (int t2 = 0; t2 < 3; ++t2) {
            if (t2 == team) continue;
            const auto& c = eng.carts[t2];
            if (c.battery_id < 0 || c.progress < DENY_PROG || c.progress < cart.progress + 2.0) continue;
            if (mate_on_steal(c.battery_id)) continue;
            double q = eng.batteries[c.battery_id].charge;
            double fq = std::max(0.0, 100.0 - c.progress) * R.drain_per_sec / R.progress_per_sec;
            if (q < std::min(fq, 6.0)) continue;
            double d = o_path(nav, me.x, me.y, c.x, c.y);
            double t_left = (fq / R.drain_per_sec) + c.start_delay / 20.0;
            if (d / WALK + 0.8 > t_left + 1.0) continue;  // cannot get there in time
            if (deny_t < 0 || c.progress > eng.carts[deny_t].progress) deny_t = t2;
        }
        if (deny_t >= 0 && carrying) deny_t = -1;
        if (deny_t >= 0 && !cart_dead && cart.progress >= eng.carts[deny_t].progress - 1.0) deny_t = -1;

        auto go_steal_charger = [&](int c) {
            const auto& ch = eng.chargers[c];
            claim_b = ch.battery_id;
            claim_c = c;
            goal = {ch.x, ch.y};
            double d = dist(me.x, me.y, ch.x, ch.y);
            if (d <= R.station_r - 0.1 && ch.protect_ticks == 0) {
                a.pick_battery = ch.battery_id;
                stealing = true;
            }
        };

        if (gb >= 0 && (center_untouched && gb == 3)) {
            claim_b = 3;
            goal = {eng.batteries[3].x, eng.batteries[3].y};
            urgent = true;
            travel_dash = true;
#ifdef OPT_SAFE_PICK
            const bool safe = o_threats_at(eng, team, goal.x, goal.y, SAFE_R) == 0;
            if (!safe && dist(me.x, me.y, goal.x, goal.y) < 9.0) { urgent = false; travel_dash = false; }
            if (safe && dist(me.x, me.y, goal.x, goal.y) <= R.bat_pickup_r - 0.05) a.pick_battery = 3;
#else
            if (dist(me.x, me.y, goal.x, goal.y) <= R.bat_pickup_r - 0.05) a.pick_battery = 3;
#endif
        } else if (need_fetch) {
            const auto& ch = eng.chargers[own_c];
            claim_b = ch.battery_id;
            claim_c = own_c;
            goal = {ch.x, ch.y};
            urgent = true;
            travel_dash = cart_dead;
            if (dist(me.x, me.y, ch.x, ch.y) <= R.station_r - 0.05) a.pick_battery = ch.battery_id;
        } else if (deny_t >= 0) {
            // An enemy cart is about to win: steal its battery
            const auto& c = eng.carts[deny_t];
            claim_b = c.battery_id;
            goal = {c.x, c.y};
            urgent = true;
            if (dist(me.x, me.y, c.x, c.y) <= R.cart_interact_r - 0.1) {
                a.pick_battery = c.battery_id;
                stealing = true;
            }
        } else if (gb >= 0 && gd < 22.0) {
            claim_b = gb;
            goal = {eng.batteries[gb].x, eng.batteries[gb].y};
            urgent = true;
            travel_dash = cart_dead;
            bool ok = true;
#ifdef OPT_SAFE_GROUND
            if (o_threats_at(eng, team, goal.x, goal.y, SAFE_GR) > 0 && dist(me.x, me.y, goal.x, goal.y) < 6.0) {
                ok = false; urgent = false;
            }
#endif
            if (ok && dist(me.x, me.y, goal.x, goal.y) <= R.bat_pickup_r - 0.05) a.pick_battery = gb;
        } else if (!mate_brings && ((cart_dead && own_c < 0) || (PRESTEAL && own_c < 0 && gb < 0))) {
            // Find the quickest power source to steal: an enemy charger battery or an enemy cart battery.
            int kind = -1, tgt = -1;
            double best_t = 1e9;
            for (int c = 0; c < nch; ++c) {
                const auto& ch = eng.chargers[c];
                if (ch.battery_id < 0 || ch.last_team == team || ch.last_team < 0) continue;
                if (mate_on_steal(ch.battery_id)) continue;
                double q = eng.batteries[ch.battery_id].charge;
                if (q < 8.0) continue;
                double d = detail::charger_path(eng, S.mem, c, me.x, me.y);
                double t = d / WALK;
                t = std::max(t, ch.protect_ticks / 20.0) + 0.8 + detail::charger_path(eng, S.mem, c, cart.x, cart.y) / CARRY;
                t += 4.0 * o_enemies_near(eng, team, ch.x, ch.y, 7.0) - q * 0.03;
                if (t < best_t) { best_t = t; kind = 0; tgt = c; }
            }
            for (int t2 = 0; t2 < 3; ++t2) {
                if (t2 == team) continue;
                const auto& c = eng.carts[t2];
                if (c.battery_id < 0 || eng.batteries[c.battery_id].charge < 6.0) continue;
                if (mate_on_steal(c.battery_id)) continue;
                double q = eng.batteries[c.battery_id].charge;
                double t = o_path(nav, me.x, me.y, c.x, c.y) / WALK + 0.8 + o_path(nav, c.x, c.y, cart.x, cart.y) / CARRY;
                t += 4.0 * o_enemies_near(eng, team, c.x, c.y, 7.0) - q * 0.03 - 0.05 * c.progress;
                if (t < best_t) { best_t = t; kind = 1; tgt = t2; }
            }
            const bool go = kind >= 0 && (cart_dead || cart_secs <= best_t + 2.0);
            if (go && kind == 0) {
                urgent = true;
                go_steal_charger(tgt);
            } else if (go && kind == 1) {
                const auto& c = eng.carts[tgt];
                claim_b = c.battery_id;
                goal = {c.x, c.y};
                urgent = true;
                if (dist(me.x, me.y, c.x, c.y) <= R.cart_interact_r - 0.1) {
                    a.pick_battery = c.battery_id;
                    stealing = true;
                }
            } else {
                Vec2 to_c = norm_vec(eng.map.center_battery.x - cart.x, eng.map.center_battery.y - cart.y);
                Vec2 g{cart.x + to_c.x * 2.5, cart.y + to_c.y * 2.5};
                if (eng.circle_hits_wall(g.x, g.y, R.player_radius + 0.05)) g = {cart.x, cart.y};
                goal = g;
                guarding = true;
                guard_anchor = {cart.x, cart.y};
            }
        } else if (steal_c >= 0 && steal_sc < 13.0 && cart_secs > 7.0 &&
                   eng.batteries[eng.chargers[steal_c].battery_id].charge >= 15.0) {
            go_steal_charger(steal_c);
        } else if (own_c >= 0) {
            // Guard our charging battery, standing on the cart side of the charger
            const auto& ch = eng.chargers[own_c];
            Vec2 to_cart = norm_vec(cart.x - ch.x, cart.y - ch.y);
            Vec2 g{ch.x + to_cart.x * 1.2, ch.y + to_cart.y * 1.2};
            if (eng.circle_hits_wall(g.x, g.y, R.player_radius + 0.05)) g = {ch.x, ch.y};
            goal = g;
            guarding = true;
            guard_anchor = {ch.x, ch.y};
            claim_c = own_c;
        } else {
            // Escort: just ahead of the cart toward the centre
            Vec2 to_c = norm_vec(eng.map.center_battery.x - cart.x, eng.map.center_battery.y - cart.y);
            Vec2 g{cart.x + to_c.x * 2.5, cart.y + to_c.y * 2.5};
            if (eng.circle_hits_wall(g.x, g.y, R.player_radius + 0.05)) g = {cart.x, cart.y};
            goal = g;
            guarding = true;
            guard_anchor = {cart.x, cart.y};
        }
    }

    // ---- Enemy drone in reach (shot only when no enemy player is a target)
    int vis_drone = -1;
    for (int et = 0; et < 3; ++et) {
        if (et == team || !eng.drones[et].active) continue;
        const auto& dr = eng.drones[et];
        if (!eng.can_team_see(team, dr.x, dr.y)) continue;
        if (dist(me.x, me.y, dr.x, dr.y) > R.lv2_range - 0.5) continue;
        if (!eng.has_clear_shot(me.x, me.y, dr.x, dr.y)) continue;
        vis_drone = et;
        break;
    }

    // ---- Combat (empty hands, not channelling)
    const int lv = me.charge_level(R);
    bool want_dash = false;
    Vec2 dash_dir{0.0, 0.0};
    bool combat_move = false;
    const bool can_fight = !carrying && !stealing && a.pick_battery < 0;
    if (can_fight && best >= 0) {
        const Player& e = eng.players[best];
        const double ed = dist(me.x, me.y, e.x, e.y);
        const bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
        Vec2 aim = detail::lead_aim(eng, me.x, me.y, e, S.mem.enemies[best], o_speed(R, std::max(lv, 1)));
        a.aim_x = aim.x;
        a.aim_y = aim.y;
        target_pid = best;
        const bool threatening = ed <= 10.5 && clear;
        const bool engage = best_urgent || !urgent || threatening;
        if (me.bow_charge > 0) {
            const bool in_rng = ed <= o_range(R, lv) - 0.35;
            const bool lethal = o_dmg(R, lv) >= e.hp;
            bool fire = clear && in_rng && (lv >= 3 || lethal || (best_urgent && lv >= 1));
            if (fire) {
                a.charge = false;
            } else if (clear && lv >= 1 && lv <= 2 && me.dash_cd == 0 && !me.exhausted &&
                       me.stamina >= R.dash_cost + R.bow_release_cost + 1.0 &&
                       ed <= o_range(R, lv + 1) - 0.8 &&
                       (best_urgent || o_dmg(R, lv + 1) >= e.hp || (lv == 2 && me.bow_charge < R.bow_lv3_ticks - 8))) {
                // Dash-release: the dash raises the level and fires at once (charge not held)
                a.charge = false;
                want_dash = true;
                dash_dir = o_side_dir(eng, me, e.x, e.y, S.strafe_sign);
            } else if (draw_runs_dry(eng, me)) {
                stop_draw_before_exhaustion(eng, me, clear && in_rng, a);
            } else {
                a.charge = true;
            }
        } else if (engage && me.fire_cd == 0 && !me.exhausted && ed <= 16.5 && (clear || ed <= 9.0) &&
                   me.stamina >= 22.0) {
            a.charge = true;
            if (clear && me.dash_cd == 0 && me.stamina >= R.dash_cost + 24.0 && ed <= 14.5) {
                want_dash = true;  // charge + dash on one tick: straight to Lv2, plus a sidestep
                dash_dir = o_side_dir(eng, me, e.x, e.y, S.strafe_sign);
            }
        }
        combat_move = engage && (a.charge || me.bow_charge > 0);
    } else if (can_fight && vis_drone >= 0) {
        const auto& dr = eng.drones[vis_drone];
        Vec2 to_d = norm_vec(dr.x - me.x, dr.y - me.y);
        a.aim_x = to_d.x;
        a.aim_y = to_d.y;
        const double dd = dist(me.x, me.y, dr.x, dr.y);
        if (me.bow_charge > 0) {
            if (dd <= o_range(R, lv) - 0.5 && (lv >= 2 || dr.hp <= 30.0)) a.charge = false;
            else if (draw_runs_dry(eng, me)) stop_draw_before_exhaustion(eng, me, true, a);
            else a.charge = true;
        } else if (me.fire_cd == 0 && !me.exhausted && me.stamina >= 40.0 && !urgent) {
            a.charge = true;
        }
    } else if (can_fight && me.bow_charge > 0) {
        if (eng.tick - S.last_seen_tick > 12 || draw_runs_dry(eng, me)) {
            Vec2 d = norm_vec(S.last_ex - me.x, S.last_ey - me.y);
            if (std::hypot(d.x, d.y) > 0.1) { a.aim_x = d.x; a.aim_y = d.y; }
            a.charge = false;
        } else {
            a.charge = true;
        }
    }
    if (!can_fight) a.charge = false;

    // ---- Molotov: on an enemy stealing ours, or a cluster / hidden enemy near our stuff
    if (can_fight && me.molotov_ammo > 0 && me.fire_cd == 0 && me.bow_charge == 0 && !a.charge &&
        me.dash_ticks_left == 0 && !want_dash) {
        int mt = -1;
        double mscore = 0.0;
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (e.team == team || !e.alive || !eng.can_team_see_player(team, i)) continue;
            double d = dist(me.x, me.y, e.x, e.y);
            if (d < 3.6 || d > R.molotov_range - 0.3) continue;
            if (o_mate_near(eng, team, e.x, e.y, R.molotov_radius + 0.9)) continue;
            bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
            double sc = 0.0;
            if (o_pulling_ours(eng, team, e)) sc += 3.0;
            if (e.pull_ticks > 0) sc += 1.0;
            if (e.carrying_battery >= 0) sc += 1.5;
            if (!clear) sc += 1.0;
            sc += 1.2 * (o_enemies_near(eng, team, e.x, e.y, R.molotov_radius) - 1);
            if (e.hp <= 40.0) sc += 1.0;
            if (sc > mscore) { mscore = sc; mt = i; }
        }
        if (mt >= 0 && mscore >= 2.0) {
            a.throw_molotov = true;
            a.molotov_tx = eng.players[mt].x;
            a.molotov_ty = eng.players[mt].y;
            a.charge = false;
        }
    }

    // ---- Movement
    Vec2 mv{0.0, 0.0};
    Vec2 dodge = detect_simple_arrow_dodge(eng, my_pid, 9.5);
    Vec2 fire_esc = detect_fire_escape(eng, my_pid);
    const bool under_fire = std::hypot(dodge.x, dodge.y) > 0.1;
    const bool in_fire = std::hypot(fire_esc.x, fire_esc.y) > 0.1;
    const double goal_d = dist(me.x, me.y, goal.x, goal.y);

    if (stealing) {
        double cx = goal.x, cy = goal.y;
        if (dist(me.x, me.y, cx, cy) > 0.9) mv = norm_vec(cx - me.x, cy - me.y);
    } else if (under_fire) {
        mv = dodge;
        if (!carrying && me.dash_cd == 0 && !me.exhausted && me.stamina >= R.dash_cost + 8.0 && !a.throw_molotov) {
            want_dash = true;
            dash_dir = dodge;
            // keep the draw on so the dash upgrades it instead of releasing a weak arrow
            if (me.bow_charge > 0 && !a.charge && lv >= 2) a.charge = false;
            else if (me.bow_charge > 0) a.charge = true;
        }
    } else if (in_fire) {
        mv = fire_esc;
    } else if (want_dash) {
        mv = dash_dir;
    } else if (combat_move && best >= 0 && !(guarding && dist(me.x, me.y, guard_anchor.x, guard_anchor.y) > 5.0)) {
        const Player& e = eng.players[best];
        double ed = dist(me.x, me.y, e.x, e.y);
        Vec2 side = o_side_dir(eng, me, e.x, e.y, S.strafe_sign);
        Vec2 to_e = norm_vec(e.x - me.x, e.y - me.y);
        double fwd = 0.0;
        if (ed > 13.0 || !eng.has_clear_shot(me.x, me.y, e.x, e.y)) fwd = 0.8;
        else if (ed < 6.5) fwd = -0.7;
        if (me.hp <= 45.0 && !best_urgent && ed < 14.0) fwd = -0.6;  // hurt: kite back
        if (urgent && goal_d > 1.0) {
            Vec2 st = step_clear(eng, nav, me, goal.x, goal.y);
            mv = norm_vec(st.x + side.x * 0.4, st.y + side.y * 0.4);
        } else {
            mv = norm_vec(side.x + to_e.x * fwd, side.y + to_e.y * fwd);
        }
        double nx = me.x + mv.x * 0.6, ny = me.y + mv.y * 0.6;
        if (eng.circle_hits_wall(nx, ny, R.player_radius)) mv = step_clear(eng, nav, me, goal.x, goal.y);
    } else if (goal_d > 0.45) {
        mv = step_clear(eng, nav, me, goal.x, goal.y);
    }

    // Travel dash: only when racing for a battery, nobody in sight, plenty of stamina
    if (!want_dash && travel_dash && !carrying && best < 0 && me.bow_charge == 0 && !a.charge && me.dash_cd == 0 &&
        !me.exhausted && me.stamina >= TRAVEL_DASH_ST && goal_d > 5.0 && std::hypot(mv.x, mv.y) > 0.1 &&
        walk_clear(eng, me.x, me.y, me.x + mv.x * R.dash_dist, me.y + mv.y * R.dash_dist)) {
        want_dash = true;
    }
    if (want_dash && !carrying && !stealing) a.dash = true;

    a.move_x = mv.x;
    a.move_y = mv.y;
    if (best < 0 && !a.charge && me.bow_charge == 0 && std::hypot(mv.x, mv.y) > 0.1) {
        a.aim_x = mv.x;
        a.aim_y = mv.y;
    }

    if (!carrying && !stealing && a.pick_battery < 0) apply_melee_finisher(eng, my_pid, a);

    // ---- Team board
    uint32_t word = static_cast<uint32_t>(claim_b + 1) & 7u;
    word |= (static_cast<uint32_t>(claim_c + 1) & 7u) << 3;
    word |= (static_cast<uint32_t>(target_pid + 1) & 15u) << 6;
    board.set(word);
    return a;
}

}  // namespace contestant
