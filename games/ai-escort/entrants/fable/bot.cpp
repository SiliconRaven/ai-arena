// AI Escort v0.2 — EscortTeam Slot 0 (Captain) : captain drone + raider / flex archer.
//
// Team board (24 bits per seat, same layout for all 4 seats):
//   bit0-2  battery id + 1 that I claim / carry (0 = none)
//   bit3-5  charger id + 1 that I am heading to (0 = none)
//   bit6-9  enemy pid + 1 that I am attacking (0 = none)
//   bit10-23 optional (threat cell / status), 0 = none
// @escort-signal {"word":0,"text":"待命。"}
// @escort-signal {"mask":0,"word":0,"text":"电池{b} 桩{c} 目标{t}（均为编号+1，0=无）","fields":{"b":[0,3],"c":[3,3],"t":[6,4]}}

#include "native/bots/starter.hpp"

namespace contestant {

using namespace escort;

#ifndef FB_RAID_CHG_R
#define FB_RAID_CHG_R 20.0
#endif
#ifndef FB_RAID_CART_R
#define FB_RAID_CART_R 12.0
#endif

#ifndef FB_POKE
#define FB_POKE 0
#endif
#ifndef FB_HUNT
#define FB_HUNT 0
#endif
#ifndef FB_DROP
#define FB_DROP 0
#endif

struct FbTrack {
    bool valid = false;
    double x = 0.0, y = 0.0, vx = 0.0, vy = 0.0;
    int last = -999;
};

struct FbState {
    int last_tick = -1;
    FbTrack tr[12];
    int strafe_sign = 1;
    int strafe_until = 0;
    int cart_dead_since = -1;
    double last_hp = 100.0;
    int hit_tick = -999;
    uint32_t rng = 12345u;
    int pull_charger = -1;      // charger I was channeling on at the previous decision
    int transfer_charger = -1;  // charger a freshly stolen battery may be put back on
    int guard_charger = -1;
    int guard_until = -1;
    double clue_x = 0.0, clue_y = 0.0;
    int clue_tick = -999;
    int last_target_tick = -999;
    int raid_kind = 0, raid_idx = -1, raid_tick = -999;
    bool poke = false;
};

static FbState S;

static inline uint32_t fb_rand() {
    S.rng ^= S.rng << 13; S.rng ^= S.rng >> 17; S.rng ^= S.rng << 5;
    return S.rng;
}

// Intercept aim against a target moving with the tracked velocity.
static inline Vec2 fb_lead(const Engine& eng, double sx, double sy, const Player& e, const FbTrack& tr, double spd) {
    double tx = e.x, ty = e.y;
    if (tr.valid && eng.tick - tr.last <= 4) {
        double t = dist(sx, sy, e.x, e.y) / spd;
        for (int k = 0; k < 2; ++k) {
            double px = e.x + tr.vx * t, py = e.y + tr.vy * t;
            t = dist(sx, sy, px, py) / spd;
        }
        t = std::min(t, 0.5) * 0.92;
        double px = e.x + tr.vx * t, py = e.y + tr.vy * t;
        if (!eng.circle_hits_wall(px, py, 0.25) && eng.has_clear_shot(sx, sy, px, py)) { tx = px; ty = py; }
    }
    return norm_vec(tx - sx, ty - sy);
}

inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    Action a;
    const Player& me = eng.players[my_pid];
    const Rules& R = eng.rules;
    const int team = me.team;
    const Cart& cart = eng.carts[team];
    const int nch = static_cast<int>(eng.chargers.size());

    if (eng.tick == 0 || eng.tick < S.last_tick) {
        S = FbState();
        S.rng = eng.match_random ^ (0x9e3779b9u * static_cast<uint32_t>(my_pid + 1));
        if (S.rng == 0) S.rng = 1;
    }
    S.last_tick = eng.tick;

    // ---- enemy tracks (fog-legal: only from visible enemies) ----
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (e.team == team) continue;
        FbTrack& tr = S.tr[i];
        if (!e.alive) { tr.valid = false; continue; }
        if (!eng.can_team_see_player(team, i)) continue;
        int dtk = eng.tick - tr.last;
        if (tr.valid && dtk > 0 && dtk <= 8) {
            double dt = dtk / 20.0;
            double nvx = (e.x - tr.x) / dt, nvy = (e.y - tr.y) / dt;
            double sp = std::hypot(nvx, nvy);
            if (sp > 4.6) { nvx *= 4.6 / sp; nvy *= 4.6 / sp; }
            tr.vx = 0.75 * nvx + 0.25 * tr.vx;
            tr.vy = 0.75 * nvy + 0.25 * tr.vy;
        } else {
            tr.vx = 0.0; tr.vy = 0.0;
        }
        tr.x = e.x; tr.y = e.y; tr.last = eng.tick; tr.valid = true;
    }
    if (me.alive && me.hp < S.last_hp - 15.0) S.hit_tick = eng.tick;
    S.last_hp = me.alive ? me.hp : 100.0;

    const Vec2 center = eng.map.center_battery;
    Vec2 toc = norm_vec(center.x - cart.x, center.y - cart.y);
    if (toc.x == 0.0 && toc.y == 0.0) toc = {1.0, 0.0};

    // ---- captain drone: hover (orbiting, hard to hit) over the centre first, then ahead of our cart ----
    if (me.slot == 0) {
        const Drone& dr = eng.drones[team];
        if (!dr.active) {
            if (dr.cd == 0 && eng.tick >= 4 && me.alive) a.drone_deploy = true;
        } else {
            const Battery& b3 = eng.batteries[3];
            bool center_untouched = b3.loc == BatLoc::Ground && dist2(b3.x, b3.y, center.x, center.y) < 0.01;
            Vec2 anchor = {cart.x + toc.x * 3.0, cart.y + toc.y * 3.0};
            for (int i = 0; i < nch; ++i) {
                const Charger& ch = eng.chargers[i];
                if (ch.battery_id >= 0 && ch.last_team == team) { anchor = {ch.x, ch.y}; break; }
            }
            if (center_untouched && eng.tick < 500) anchor = center;
            double rx = dr.x - anchor.x, ry = dr.y - anchor.y;
            double r = std::hypot(rx, ry);
            Vec2 mv;
            if (r > 3.5) {
                mv = norm_vec(-rx, -ry);
            } else {
                Vec2 rad = r > 1e-3 ? Vec2{rx / r, ry / r} : Vec2{1.0, 0.0};
                Vec2 tan = {-rad.y, rad.x};
                double k = (1.8 - r) * 0.8;
                mv = norm_vec(tan.x + rad.x * k, tan.y + rad.y * k);
            }
            a.drone_mx = mv.x; a.drone_my = mv.y;
        }
    }
    if (!me.alive) { board.set(0); return a; }

    auto dme = [&](double x, double y) { return dist(me.x, me.y, x, y); };

    // ---- sense enemies ----
    int best_enemy = -1, shoot_t = -1;
    double best_s = 1e9, best_cs = 1e9;
    bool threat = false; double threat_d = 1e9;
    bool danger = false;   // an armed enemy that can hurt me right now
    int carrier_enemy = -1; double carrier_d = 1e9;
    int defend_enemy = -1; double defend_d = 1e9;
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (!e.alive || e.team == team) continue;
        if (!eng.can_team_see_player(team, i)) continue;
        double d = dme(e.x, e.y);
        bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
        bool pull_ours = e.pull_ticks > 0 &&
            (e.pull_target_cart == team ||
             (e.pull_target_charger >= 0 && e.pull_target_charger < nch &&
              eng.chargers[e.pull_target_charger].last_team == team));
        double sc = d - (clear ? 4.0 : 0.0) - (e.carrying_battery >= 0 ? 5.0 : 0.0) - (e.hp <= 62.0 ? 2.0 : 0.0)
                      - (pull_ours ? 14.0 : 0.0) - (e.pull_ticks > 0 ? 3.0 : 0.0);
        if (sc < best_s) { best_s = sc; best_enemy = i; }
        if (clear && d <= 15.3 && sc < best_cs) { best_cs = sc; shoot_t = i; }
        if (clear && e.carrying_battery < 0 && e.pull_ticks == 0 && d <= 15.5) {
            threat = true; threat_d = std::min(threat_d, d);
            Vec2 tome = norm_vec(me.x - e.x, me.y - e.y);
            bool facing = e.aim_x * tome.x + e.aim_y * tome.y > 0.9;
            if (d <= 4.5 || (e.charge_level(R) >= 1 && facing && d <= 13.0)) danger = true;
        }
        if (e.carrying_battery >= 0 && d < carrier_d) { carrier_d = d; carrier_enemy = i; }
        double dc = dist(e.x, e.y, cart.x, cart.y);
        if ((pull_ours || dc <= 7.5) && d < defend_d) { defend_d = d; defend_enemy = i; }
    }
    if (shoot_t >= 0) S.last_target_tick = eng.tick;

    // carrier clue from sounds
    for (const auto& sr : eng.sounds) {
        if (sr.team == team || sr.kind != "battery") continue;
        S.clue_x = sr.x; S.clue_y = sr.y; S.clue_tick = eng.tick;
    }

    // ---- objective ----
    Vec2 goal = {cart.x + toc.x * 4.5, cart.y + toc.y * 4.5};
    double goal_stop = 1.2;
    bool urgent_move = false;
    bool channeling = false;
    int claim_bat = -1, claim_chg = -1;
    const char* gk = "default";
    (void)gk;

    double cart_charge = cart.battery_id >= 0 ? eng.batteries[cart.battery_id].charge : -1.0;
    bool cart_powered = cart_charge > 1.0;
    if (!cart_powered) { if (S.cart_dead_since < 0) S.cart_dead_since = eng.tick; }
    else S.cart_dead_since = -1;
    int dead_for = S.cart_dead_since >= 0 ? eng.tick - S.cart_dead_since : 0;

    int mates_carrying = 0; int carrier_mate = -1;
    for (int s = 0; s < 4; ++s) {
        const Player& m = eng.players[team * 4 + s];
        if (m.id != my_pid && m.alive && m.carrying_battery >= 0) { mates_carrying++; carrier_mate = m.id; }
    }
    auto claimed_by_mate = [&](int bid) {
        for (int s = 0; s < 4; ++s) {
            if (s == me.slot) continue;
            if (!eng.players[team * 4 + s].alive) continue;
            if ((board.get(s) & 7u) == static_cast<uint32_t>(bid + 1)) return true;
        }
        return false;
    };

    int new_pull_charger = -1;

    if (me.carrying_battery >= 0) {
        const Battery& b = eng.batteries[me.carrying_battery];
        claim_bat = b.id;
        urgent_move = true;
        if (S.pull_charger >= 0) S.transfer_charger = S.pull_charger;
        double dcart = dme(cart.x, cart.y);
        bool cart_empty = cart.battery_id < 0;
        bool want_cart = cart_empty ? (b.charge >= 8.0)
                                    : ((cart_charge <= 15.0 && b.charge >= 40.0) ||
                                       (b.charge >= 97.0 && cart_charge <= 70.0) ||
                                       (cart_charge <= 40.0 && b.charge >= cart_charge + 40.0));
        bool cart_needs_soon = cart_empty || cart_charge <= 25.0;
        // transfer: put a freshly stolen battery straight back (it becomes ours, 40 ticks protected)
        int tci = S.transfer_charger;
        bool can_transfer = tci >= 0 && tci < nch && eng.chargers[tci].battery_id < 0 && b.charge < 98.5 &&
                            dme(eng.chargers[tci].x, eng.chargers[tci].y) <= R.station_r - 0.02;
        if (can_transfer && (!cart_needs_soon || mates_carrying > 0 || (threat && threat_d <= 9.0))) {
            goal = {eng.chargers[tci].x, eng.chargers[tci].y};
            goal_stop = 1.5;
            claim_chg = tci;
            a.put_battery = true;
            S.guard_charger = tci; S.guard_until = eng.tick + 240;
        } else if (want_cart) {
            goal = {cart.x, cart.y}; goal_stop = 1.1;
            if (dcart <= R.cart_interact_r - 0.05) { if (cart_empty) a.put_battery = true; else a.swap_battery = true; }
        } else if (b.charge < 98.5) {
            int ci = -1; double bd = 1e9;
            for (int i = 0; i < nch; ++i) {
                const Charger& ch = eng.chargers[i];
                if (ch.battery_id >= 0) continue;
                double d = nav.path_dist(me.x, me.y, ch.x, ch.y) + 0.6 * nav.path_dist(ch.x, ch.y, cart.x, cart.y);
                if (d < bd) { bd = d; ci = i; }
            }
            if (ci >= 0) {
                const Charger& ch = eng.chargers[ci];
                goal = {ch.x, ch.y}; goal_stop = 1.2; claim_chg = ci;
                if (dme(ch.x, ch.y) <= R.station_r - 0.05) a.put_battery = true;
            } else {
                goal = {cart.x, cart.y}; goal_stop = 1.2;
                if (!cart_empty && b.charge > cart_charge + 10.0 && cart_charge <= 15.0 && dcart <= R.cart_interact_r - 0.05)
                    a.swap_battery = true;
                if (cart_empty && dcart <= R.cart_interact_r - 0.05) a.put_battery = true;
            }
        } else {
            goal = {cart.x, cart.y}; goal_stop = 1.2;
        }
        if (dme(goal.x, goal.y) > 3.0 && !can_transfer) {
            if (tci >= 0 && dme(eng.chargers[tci].x, eng.chargers[tci].y) > R.station_r + 0.5) S.transfer_charger = -1;
        }
        // drop and fight when an armed enemy has a clear shot at close range and delivery is still far
        if (FB_DROP && threat && threat_d <= 7.5 && dme(goal.x, goal.y) > 3.5 && !a.put_battery && !a.swap_battery &&
            me.bat_debounce_cd == 0) {
            a.drop_battery = true;
        }
    } else {
        S.transfer_charger = -1;
        bool decided = false;

        // (0) defend: someone is stealing from us / standing at our cart
        if (defend_enemy >= 0 && dme(cart.x, cart.y) <= 12.0) {
            const Player& e = eng.players[defend_enemy];
            goal = {e.x, e.y}; goal_stop = 5.0; gk = "defend";
            if (!eng.has_clear_shot(me.x, me.y, e.x, e.y)) { goal_stop = 0.8; urgent_move = true; }
            decided = true;
        }

        // (a) ground batteries (visible, or the untouched centre one)
        int gb = -1; double gbd = 1e9;
        for (const auto& b : eng.batteries) {
            if (b.loc != BatLoc::Ground) continue;
            double d = nav.path_dist(me.x, me.y, b.x, b.y);
            if (d < gbd) { gbd = d; gb = b.id; }
        }
        if (!decided && gb >= 0) {
            const Battery& b = eng.batteries[gb];
            double other = 1e9;
            for (int s = 0; s < 4; ++s) {
                const Player& m = eng.players[team * 4 + s];
                if (m.id == my_pid || !m.alive || m.carrying_battery >= 0) continue;
                double d = nav.path_dist(m.x, m.y, b.x, b.y);
                if (d < other) other = d;
            }
            bool mate_claim = claimed_by_mate(gb);
            bool take = mate_claim ? (gbd <= 1.5 || gbd < other - 4.0) : (gbd <= other + 0.5 || gbd <= 3.0);
            if (threat && threat_d <= 8.0 && gbd > 1.3) take = false;   // fight first
            if (take) {
                goal = {b.x, b.y}; goal_stop = 0.4; claim_bat = gb; gk = "ground";
                urgent_move = gbd < 7.0;
                if (dme(b.x, b.y) <= R.bat_pickup_r - 0.03) a.pick_battery = gb;
                decided = true;
            } else if (gbd < 34.0 && eng.tick < 700) {
                // cover whoever picks it up: hold on our side of it with full stamina
                Vec2 back = norm_vec(cart.x - b.x, cart.y - b.y);
                goal = {b.x + back.x * 7.5, b.y + back.y * 7.5}; goal_stop = 1.2; gk = "escort_ground";
                if (eng.map.is_blocked(static_cast<int>(goal.x), static_cast<int>(goal.y))) goal = {b.x + back.x * 9.5, b.y + back.y * 9.5};
                decided = true;
            }
        }

        // (a2) hunt a visible enemy carrier: the kill drops the battery at our feet
        if (!decided && FB_HUNT && carrier_enemy >= 0 && carrier_d <= 22.0) {
            const Player& e = eng.players[carrier_enemy];
            goal = {e.x, e.y}; goal_stop = 4.0; gk = "hunt";
            decided = true;
        }

        // (b) emergency: our cart has no power and nobody is bringing a battery
        if (!decided && !cart_powered && dead_for >= 24 && mates_carrying == 0) {
            int ci = -1; double bsc = -1e9;
            for (int i = 0; i < nch; ++i) {
                const Charger& ch = eng.chargers[i];
                if (ch.battery_id < 0 || ch.last_team != team) continue;
                if (claimed_by_mate(ch.battery_id)) continue;   // a teammate is already on it
                double c = eng.batteries[ch.battery_id].charge;
                if (c < 15.0) continue;
                double sc = c - 2.0 * nav.path_dist(me.x, me.y, ch.x, ch.y);
                if (sc > bsc) { bsc = sc; ci = i; }
            }
            if (ci >= 0) {
                const Charger& ch = eng.chargers[ci];
                double mine = dme(ch.x, ch.y); bool closest = true;
                for (int s = 0; s < 4; ++s) {
                    const Player& m = eng.players[team * 4 + s];
                    if (m.id == my_pid || !m.alive) continue;
                    if (dist(m.x, m.y, ch.x, ch.y) < mine - 0.5) closest = false;
                }
                if (closest || dead_for > 140) {
                    goal = {ch.x, ch.y}; goal_stop = 1.2; claim_bat = ch.battery_id; claim_chg = ci; gk = "fetch";
                    urgent_move = true;
                    if (mine <= R.station_r - 0.05) a.pick_battery = ch.battery_id;
                    decided = true;
                }
            } else if (cart.battery_id >= 0 && dead_for > 100) {
                // depleted battery still sits on the cart and nobody deals with it: take it to a charger
                bool any_empty = false;
                for (int i = 0; i < nch; ++i) if (eng.chargers[i].battery_id < 0) any_empty = true;
                bool mate_near = false;
                for (int s = 0; s < 4; ++s) {
                    const Player& m = eng.players[team * 4 + s];
                    if (m.id != my_pid && m.alive && dist(m.x, m.y, cart.x, cart.y) < dme(cart.x, cart.y) - 1.0) mate_near = true;
                }
                if (any_empty && (!mate_near || dead_for > 200)) {
                    goal = {cart.x, cart.y}; goal_stop = 1.1; claim_bat = cart.battery_id; urgent_move = true;
                    if (dme(cart.x, cart.y) <= R.cart_interact_r - 0.05) a.pick_battery = cart.battery_id;
                    decided = true;
                }
            }
        }

        // (c) raid: enemy batteries on chargers first, then enemy carts
        if (!decided) {
            int kind = 0, idx = -1; double best_cost = 1e9;
            // with two or more batteries in our hands the chain is protected first; raids stay local
            const bool raid_far = eng.team_battery_count(team) <= 1;
            for (int i = 0; i < nch; ++i) {
                const Charger& ch = eng.chargers[i];
                if (ch.battery_id < 0 || ch.last_team == team || ch.last_team < 0) continue;
                double d = nav.path_dist(me.x, me.y, ch.x, ch.y);
                if (!raid_far && d > FB_RAID_CHG_R) continue;
                double cost = d - 10.0 - eng.batteries[ch.battery_id].charge * 0.05;
                if (cost < best_cost) { best_cost = cost; kind = 1; idx = i; }
            }
            for (int et = 0; et < 3; ++et) {
                if (et == team) continue;
                const Cart& c2 = eng.carts[et];
                if (c2.battery_id < 0) continue;
                double c = eng.batteries[c2.battery_id].charge;
                if (c < 6.0) continue;
                if (c2.progress < 18.0) continue;              // still right next to their spawn
                double d = nav.path_dist(me.x, me.y, c2.x, c2.y);
                if (!raid_far && d > FB_RAID_CART_R) continue;
                double cost = d + 2.0 - (c2.progress > cart.progress ? 6.0 : 0.0) - c * 0.04
                              - (eng.team_battery_count(et) <= 1 ? 3.0 : 0.0);
                if (cost < best_cost) { best_cost = cost; kind = 2; idx = et; }
            }
            // keep the previous raid target unless it vanished or the new one is clearly better
            if (S.raid_kind != 0 && eng.tick - S.raid_tick <= 160 && (S.raid_kind != kind || S.raid_idx != idx)) {
                bool valid = false; double old_cost = 1e9;
                if (S.raid_kind == 1 && S.raid_idx < nch) {
                    const Charger& ch = eng.chargers[S.raid_idx];
                    valid = ch.battery_id >= 0 && ch.last_team != team && ch.last_team >= 0;
                    if (valid) old_cost = nav.path_dist(me.x, me.y, ch.x, ch.y) - 10.0;
                } else if (S.raid_kind == 2) {
                    const Cart& c2 = eng.carts[S.raid_idx];
                    valid = c2.battery_id >= 0 && eng.batteries[c2.battery_id].charge >= 6.0;
                    if (valid) old_cost = nav.path_dist(me.x, me.y, c2.x, c2.y) + 2.0;
                }
                if (valid && (kind == 0 || best_cost > old_cost - 7.0)) { kind = S.raid_kind; idx = S.raid_idx; }
            }
            if (kind != S.raid_kind || idx != S.raid_idx) { S.raid_kind = kind; S.raid_idx = idx; S.raid_tick = eng.tick; }
            if (kind == 1) {
                const Charger& ch = eng.chargers[idx];
                goal = {ch.x, ch.y}; goal_stop = R.station_r - 0.5; gk = "raid_chg";
                urgent_move = !danger;
                if (dme(ch.x, ch.y) <= R.station_r - 0.05 && ch.protect_ticks == 0 &&
                    !danger && eng.tick - S.hit_tick > 10 && me.bat_debounce_cd == 0) {
                    a.pick_battery = ch.battery_id; channeling = true; new_pull_charger = idx;
                    claim_bat = ch.battery_id; claim_chg = idx;
                }
                decided = true;
            } else if (kind == 2) {
                const Cart& c2 = eng.carts[idx];
                goal = {c2.x, c2.y}; goal_stop = R.cart_interact_r - 0.5; gk = "raid_cart";
                urgent_move = !danger;
                if (dme(c2.x, c2.y) <= R.cart_interact_r - 0.05 && !danger && eng.tick - S.hit_tick > 10 &&
                    me.bat_debounce_cd == 0) {
                    a.pick_battery = c2.battery_id; channeling = true;
                    claim_bat = c2.battery_id;
                }
                decided = true;
            }
        }

        // (d) default: escort a carrying teammate, guard a transferred battery, chase carrier clues
        if (!decided) {
            int own_ch = -1; double own_d = 1e9;
            for (int i = 0; i < nch; ++i) {
                const Charger& ch = eng.chargers[i];
                if (ch.battery_id < 0 || ch.last_team != team) continue;
                double d = dme(ch.x, ch.y) - (i == S.guard_charger && eng.tick < S.guard_until ? 8.0 : 0.0);
                if (d < own_d) { own_d = d; own_ch = i; }
            }
            if (carrier_mate >= 0) {
                const Player& m = eng.players[carrier_mate];
                goal = {m.x, m.y}; goal_stop = 3.0; gk = "escort";
            } else if (own_ch >= 0) {
                goal = {eng.chargers[own_ch].x, eng.chargers[own_ch].y}; goal_stop = 3.0; gk = "guard_chg";
            } else if (eng.tick - S.clue_tick <= 50) {
                goal = {S.clue_x, S.clue_y}; goal_stop = 1.0;
            } else if (best_enemy >= 0) {
                const Player& e = eng.players[best_enemy];
                if (dme(e.x, e.y) <= 14.0) { goal = {e.x, e.y}; goal_stop = 6.0; }
            }
        }
    }
    S.pull_charger = new_pull_charger;

    // ---- incoming arrows ----
    double best_ttc = 1e9; Vec2 dodge = {0.0, 0.0}; double dodge_need = 0.0;
    for (const auto& ar : eng.arrows) {
        if (ar.team == team) continue;
        double spd = std::hypot(ar.vx, ar.vy);
        if (spd < 1e-6) continue;
        double ux = ar.vx / spd, uy = ar.vy / spd;
        double rx = me.x - ar.x, ry = me.y - ar.y;
        double along = rx * ux + ry * uy;
        if (along < -0.3 || along > ar.dist_left + 0.7) continue;
        double perp = rx * (-uy) + ry * ux;
        if (std::fabs(perp) > 0.95) continue;
        if (!eng.has_clear_shot(ar.x, ar.y, me.x, me.y)) continue;
        double ttc = along / spd;
        if (ttc < best_ttc) {
            best_ttc = ttc;
            double side = perp >= 0.0 ? 1.0 : -1.0;
            Vec2 d1 = {-uy * side, ux * side};
            double x1 = me.x, y1 = me.y;
            for (int k = 0; k < 3; ++k) eng.move_with_slide(x1, y1, d1.x * 0.35, d1.y * 0.35, R.player_radius);
            double moved = std::fabs((x1 - me.x) * d1.x + (y1 - me.y) * d1.y);
            if (moved < 0.6) {
                Vec2 d2 = {-d1.x, -d1.y};
                double x2 = me.x, y2 = me.y;
                for (int k = 0; k < 4; ++k) eng.move_with_slide(x2, y2, d2.x * 0.35, d2.y * 0.35, R.player_radius);
                double moved2 = std::fabs((x2 - me.x) * d2.x + (y2 - me.y) * d2.y);
                if (moved2 > moved + 0.5) { d1 = d2; dodge_need = 0.6 + std::fabs(perp); }
                else dodge_need = std::max(0.0, 0.6 - std::fabs(perp));
            } else {
                dodge_need = std::max(0.0, 0.6 - std::fabs(perp));
            }
            dodge = d1;
        }
    }
    bool under_fire = best_ttc < 1e8 && dodge_need > 0.0;

    auto sim_dash = [&](Vec2 d, int steps) {
        double x = me.x, y = me.y;
        const double seg = R.dash_dist / R.dash_ticks;
        for (int k = 0; k < steps; ++k) eng.move_with_slide(x, y, d.x * seg, d.y * seg, R.player_radius);
        return Vec2{x, y};
    };
    // A dash direction (sideways first) that keeps the shot on e open after the first and the last segment.
    auto pick_dash_dir = [&](const Player& e, Vec2& out) {
        Vec2 to = norm_vec(e.x - me.x, e.y - me.y);
        double sg = (fb_rand() & 1u) ? 1.0 : -1.0;
        Vec2 p1 = {-to.y * sg, to.x * sg}, p2 = {to.y * sg, -to.x * sg};
        Vec2 cands[5] = {p1, p2, norm_vec(p1.x + to.x * 0.6, p1.y + to.y * 0.6),
                         norm_vec(p2.x + to.x * 0.6, p2.y + to.y * 0.6), to};
        for (const Vec2& c : cands) {
            Vec2 e1 = sim_dash(c, 1), e4 = sim_dash(c, R.dash_ticks);
            if (dist(e4.x, e4.y, me.x, me.y) < 1.9) continue;
            if (!eng.has_clear_shot(e1.x, e1.y, e.x, e.y)) continue;
            if (!eng.has_clear_shot(e4.x, e4.y, e.x, e.y)) continue;
            bool in_fire = false;
            for (const auto& fp : eng.fire_pools)
                if (dist(e4.x, e4.y, fp.x, fp.y) <= fp.radius + 0.6) in_fire = true;
            if (in_fire) continue;
            out = c;
            return true;
        }
        return false;
    };

    // ---- combat ----
    bool engaged = false;
    bool low_stam = false;
    Vec2 dash_dir = {0.0, 0.0}; bool dash_set = false;
    bool aim_set = false;
    const bool can_fight = me.carrying_battery < 0 && !channeling && me.melee_windup_left == 0 && !a.drop_battery;
    if (can_fight) {
        if (shoot_t >= 0) {
            const Player& e = eng.players[shoot_t];
            const FbTrack& tr = S.tr[shoot_t];
            double d = dme(e.x, e.y);
            int lv = me.charge_level(R);
            bool pull_any = e.pull_ticks > 0;
            bool e_carry = e.carrying_battery >= 0;
            bool urgent = pull_any || e_carry;
            bool duel = !urgent && e.charge_level(R) >= 1;
            double spd = lv >= 3 ? R.lv3_speed : (lv == 2 ? R.lv2_speed : R.lv1_speed);
            double rng = lv >= 3 ? R.lv3_range : (lv == 2 ? R.lv2_range : R.lv1_range);
            Vec2 aim = fb_lead(eng, me.x, me.y, e, tr, spd);
            a.aim_x = aim.x; a.aim_y = aim.y; aim_set = true;
            double espd = tr.valid ? std::hypot(tr.vx, tr.vy) : 0.0;
            engaged = d <= 13.5 || me.bow_charge > 0;
            if (me.bow_charge > 0) {
                bool in_rng = d <= rng + 0.2;
                bool kill = lv >= 3 || (lv == 2 && e.hp <= R.lv2_dmg) || (lv == 1 && e.hp <= R.lv1_dmg);
                bool fire = false;
                if (in_rng && kill) {
                    bool sure = d <= 9.5 || espd < 1.5 || urgent || e.stun_ticks > 0 || e.exhausted || lv < 3;
                    fire = sure || me.stamina < 32.0;
                }
                if (!fire && in_rng && pull_any && lv >= 1) fire = true;   // any arrow interrupts a steal
                if (!fire && S.poke && in_rng && lv == 1) fire = true;
                if (fire) {
                    a.charge = false;
                } else if (draw_runs_dry(eng, me)) {
                    // letting the arrow fly costs no stagger; putting the bow away does
                    if (me.stamina > R.bow_release_cost + 0.5) a.charge = false;
                    else a.cancel_charge = true;
                } else {
                    a.charge = true;
                    // second slide: Lv2 -> Lv3, released on the same tick (only on soft targets; in a duel the
                    // slide is kept for dodging the enemy arrow, which upgrades the draw just the same)
                    if (lv == 2 && me.dash_cd == 0 && me.stamina >= R.dash_cost + R.bow_release_cost + 1.5 &&
                        d <= R.lv3_range - 0.8 && urgent && me.bow_charge < R.bow_lv3_ticks - 8) {
                        Vec2 dd;
                        if (pick_dash_dir(e, dd)) {
                            Vec2 p1 = sim_dash(dd, 1);
                            Vec2 aim2 = fb_lead(eng, p1.x, p1.y, e, tr, R.lv3_speed);
                            a.aim_x = aim2.x; a.aim_y = aim2.y;
                            a.dash = true; a.charge = false;
                            dash_dir = dd; dash_set = true;
                        }
                    }
                }
            } else if (me.fire_cd == 0 && !me.exhausted) {
                // only start a draw that can be finished into a kill (or an interrupt)
                double budget = e.hp <= R.lv1_dmg ? 12.0 : (e.hp <= R.lv2_dmg ? 28.0 : 46.0);
                bool can = me.stamina >= budget && d <= (urgent_move && !danger ? 8.5 : 14.5);
                if (pull_any && d <= R.lv2_range && me.stamina >= 9.0) can = true;
                low_stam = !can && d <= 14.5 && me.stamina < budget;
                // cheap Lv1 pokes (one decision of draw, then release) when a full draw is not affordable
                if (!can && FB_POKE && d <= 7.6 && me.stamina >= 12.0) {
                    a.charge = true; S.poke = true; low_stam = false;
                } else if (can) S.poke = false;
                if (can) {
                    a.charge = true;
                    double open_need = R.dash_cost + (e.hp <= R.lv2_dmg || pull_any ? 10.0 : 31.0);
                    bool enemy_about_to_fire = duel && e.charge_level(R) >= 2;
                    if (me.dash_cd == 0 && me.stamina >= open_need && d <= 14.0 && !enemy_about_to_fire) {
                        Vec2 dd;
                        if (pick_dash_dir(e, dd)) { a.dash = true; dash_dir = dd; dash_set = true; }
                    }
                }
            }
        } else if (me.bow_charge > 0) {
            // target lost: hold the draw for a moment, then put the bow away before it winds us
            if (eng.tick - S.last_target_tick <= 24 && me.stamina > 34.0 && !draw_runs_dry(eng, me)) a.charge = true;
            else if (me.stamina > R.bow_release_cost + 2.0) a.charge = false;   // let it fly: no stagger
            else a.cancel_charge = true;
            if (best_enemy >= 0) {
                const Player& e = eng.players[best_enemy];
                Vec2 to = norm_vec(e.x - me.x, e.y - me.y);
                a.aim_x = to.x; a.aim_y = to.y; aim_set = true;
            }
        } else if (best_enemy >= 0 && !urgent_move && me.fire_cd == 0 && !me.exhausted && me.stamina >= 62.0) {
            // enemy close behind cover: pre-draw
            const Player& e = eng.players[best_enemy];
            if (dme(e.x, e.y) <= 7.0 && e.carrying_battery < 0) {
                a.charge = true;
                Vec2 to = norm_vec(e.x - me.x, e.y - me.y);
                a.aim_x = to.x; a.aim_y = to.y; aim_set = true;
                S.last_target_tick = eng.tick;
            }
        }

        // molotov: enemies behind cover / carriers; never near teammates or ourselves
        if (!a.dash && me.molotov_ammo > 0 && me.fire_cd == 0 && me.bow_charge == 0 && best_enemy >= 0 && !a.cancel_charge) {
            const Player& e = eng.players[best_enemy];
            const FbTrack& tr = S.tr[best_enemy];
            double tx = e.x + (tr.valid ? tr.vx * 0.5 : 0.0), ty = e.y + (tr.valid ? tr.vy * 0.5 : 0.0);
            if (eng.map.is_blocked(static_cast<int>(tx), static_cast<int>(ty))) { tx = e.x; ty = e.y; }
            double d = dme(tx, ty);
            bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
            bool want = (!clear && d <= 9.5) || e.carrying_battery >= 0 || (e.pull_ticks > 0 && !clear);
            if (want && d >= 3.8 && d <= R.molotov_range) {
                bool ally_near = false;
                for (int s = 0; s < 4; ++s) {
                    const Player& m = eng.players[team * 4 + s];
                    if (m.alive && dist(m.x, m.y, tx, ty) < R.molotov_radius + 1.2) ally_near = true;
                }
                if (!ally_near) {
                    a.throw_molotov = true; a.molotov_tx = tx; a.molotov_ty = ty;
                    a.charge = false;
                }
            }
        }
    }

    // ---- movement ----
    Vec2 fire_esc = detect_fire_escape(eng, my_pid);
    bool in_fire = std::hypot(fire_esc.x, fire_esc.y) > 0.1;
    Vec2 mv = {0.0, 0.0};
    double walk = R.move_speed / R.tick_rate;
    if (me.bow_charge > 0) walk *= R.bow_charge_speed_mult;
    if (me.carrying_battery >= 0) walk *= R.carry_speed_mult;

    if (under_fire) {
        mv = dodge;
        bool walk_ok = dodge_need / walk + 1.0 <= best_ttc;
        bool can_dash = me.carrying_battery < 0 && me.dash_cd == 0 && !me.exhausted &&
                        me.stamina >= R.dash_cost + 1.0 && !channeling && me.dash_ticks_left == 0;
        if (!walk_ok && can_dash && best_ttc >= 0.5) {
            a.dash = true;
            // keep the draw (it is upgraded by the slide) unless we are releasing anyway
            if (me.bow_charge > 0 && !a.cancel_charge && !(shoot_t >= 0 && !a.charge)) a.charge = true;
            a.throw_molotov = false;
            a.pick_battery = -1; channeling = false;
        } else if (dash_set) {
            a.dash = false;   // do not slide along the planned direction into the arrow
            if (me.bow_charge > 0 && shoot_t >= 0 && me.charge_level(R) == 2 && !a.charge) a.charge = true;
        }
        if (channeling && !walk_ok) { a.pick_battery = -1; channeling = false; }
    } else if (in_fire) {
        mv = fire_esc;
        if (dash_set) a.dash = false, a.charge = (me.bow_charge > 0 || a.charge);
    } else if (dash_set && a.dash) {
        mv = dash_dir;
    } else if (channeling) {
        mv = {0.0, 0.0};
    } else if (low_stam && shoot_t >= 0 && me.bow_charge == 0 && !urgent_move) {
        // cannot afford a draw: break line of sight / back off while stamina comes back
        const Player& e = eng.players[shoot_t];
        double d0 = std::max(0.5, dme(e.x, e.y));
        double best = -1e9; Vec2 bdir = {0.0, 0.0};
        for (int k = 0; k < 16; ++k) {
            double ang = k * 0.39269908;
            Vec2 dd = {std::cos(ang), std::sin(ang)};
            double x = me.x, y = me.y;
            for (int q = 0; q < 8; ++q) eng.move_with_slide(x, y, dd.x * walk, dd.y * walk, R.player_radius);
            double moved = dist(x, y, me.x, me.y);
            if (moved < 4.0 * walk) continue;
            bool hidden = !eng.has_clear_shot(e.x, e.y, x, y);
            double away = ((x - me.x) * (me.x - e.x) + (y - me.y) * (me.y - e.y)) / d0;
            double home = ((x - me.x) * (cart.x - me.x) + (y - me.y) * (cart.y - me.y)) / std::max(0.5, dme(cart.x, cart.y));
            double sc = (hidden ? 4.0 : 0.0) + 0.8 * away + 0.3 * home;
            for (const auto& fp : eng.fire_pools)
                if (dist(x, y, fp.x, fp.y) <= fp.radius + 0.6) sc -= 10.0;
            if (sc > best) { best = sc; bdir = dd; }
        }
        mv = bdir;
    } else if (engaged && !urgent_move && shoot_t >= 0) {
        const Player& e = eng.players[shoot_t];
        double d = dme(e.x, e.y);
        Vec2 to = norm_vec(e.x - me.x, e.y - me.y);
        if (eng.tick >= S.strafe_until) {
            S.strafe_sign = (fb_rand() & 1u) ? 1 : -1;
            S.strafe_until = eng.tick + 8 + static_cast<int>(fb_rand() % 3u) * 4;
        }
        bool soft = e.carrying_battery >= 0 || e.pull_ticks > 0 || e.exhausted;
        double lo = soft ? 2.5 : 5.5, hi = soft ? 6.0 : 9.5;
        double radial = d > hi ? 0.8 : (d < lo ? -0.8 : 0.0);
        for (int attempt = 0; attempt < 2; ++attempt) {
            Vec2 perp = {-to.y * S.strafe_sign, to.x * S.strafe_sign};
            Vec2 m = norm_vec(perp.x + to.x * radial, perp.y + to.y * radial);
            double x = me.x, y = me.y;
            for (int k = 0; k < 4; ++k) eng.move_with_slide(x, y, m.x * walk, m.y * walk, R.player_radius);
            bool ok = dist(x, y, me.x, me.y) > 2.2 * walk && eng.has_clear_shot(x, y, e.x, e.y);
            for (const auto& fp : eng.fire_pools)
                if (dist(x, y, fp.x, fp.y) <= fp.radius + 0.5) ok = false;
            mv = m;
            if (ok) break;
            S.strafe_sign = -S.strafe_sign;
        }
    } else if (dme(goal.x, goal.y) > goal_stop) {
        mv = step_clear(eng, nav, me, goal.x, goal.y);
        // do not walk into a fire pool we are not already standing in
        double nx = me.x + mv.x * walk * 4.0, ny = me.y + mv.y * walk * 4.0;
        for (const auto& fp : eng.fire_pools) {
            if (dist(nx, ny, fp.x, fp.y) <= fp.radius + R.player_radius + 0.2 && fp.ttl > 6 &&
                eng.has_clear_shot(fp.x, fp.y, nx, ny)) { mv = {0.0, 0.0}; break; }
        }
    } else if (threat && shoot_t >= 0) {
        // standing at the goal with an enemy in sight: keep juking
        const Player& e = eng.players[shoot_t];
        Vec2 to = norm_vec(e.x - me.x, e.y - me.y);
        if (eng.tick >= S.strafe_until) {
            S.strafe_sign = (fb_rand() & 1u) ? 1 : -1;
            S.strafe_until = eng.tick + 8 + static_cast<int>(fb_rand() % 3u) * 4;
        }
        mv = {-to.y * S.strafe_sign, to.x * S.strafe_sign};
    }
    a.move_x = mv.x; a.move_y = mv.y;
    if (!aim_set && (std::fabs(mv.x) > 1e-6 || std::fabs(mv.y) > 1e-6)) { a.aim_x = mv.x; a.aim_y = mv.y; }
    if (!aim_set && channeling) { a.aim_x = me.aim_x; a.aim_y = me.aim_y; }

    // stab finisher (official helper): only when not drawing / not channeling
    if (!channeling && me.carrying_battery < 0 && !a.dash) apply_melee_finisher(eng, my_pid, a);

    uint32_t word = static_cast<uint32_t>(claim_bat + 1) | (static_cast<uint32_t>(claim_chg + 1) << 3) |
                    (static_cast<uint32_t>(shoot_t + 1) << 6);
    board.set(word);
    return a;
}

}  // namespace contestant
