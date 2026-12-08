#include "native/bots/starter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// @escort-signal {"mask":14680064,"word":0,"text":"守卫本车；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}
// @escort-signal {"mask":14680064,"word":2097152,"text":"战斗护送；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}
// @escort-signal {"mask":14680064,"word":4194304,"text":"接取地上电池；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}
// @escort-signal {"mask":14680064,"word":6291456,"text":"使用充电桩；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}
// @escort-signal {"mask":14680064,"word":8388608,"text":"压制敌车；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}
// @escort-signal {"mask":14680064,"word":10485760,"text":"运电回车；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}
// @escort-signal {"mask":14680064,"word":12582912,"text":"请求掩护接应；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}
// @escort-signal {"mask":14680064,"word":14680064,"text":"阵亡等待复活；警觉格({x},{y})","fields":{"x":[6,6],"y":[0,6]}}

namespace contestant {

using namespace escort;

struct Slot2Track {
    bool valid = false;
    double x = 0.0;
    double y = 0.0;
    double vx = 0.0;
    double vy = 0.0;
    int seen = -1000;
};

struct Slot2Memory {
    std::array<Slot2Track, 12> tracks{};
    int last_tick = -1;
    int last_visible_enemy = -1000;
};

inline void update_slot2_memory(const Engine& eng, Slot2Memory& mem, int team) {
    if (eng.tick == 0 || eng.tick < mem.last_tick) mem = Slot2Memory{};
    mem.last_tick = eng.tick;
    for (int i = 0; i < 12; ++i) {
        if (eng.players[i].team == team) continue;
        const auto& e = eng.players[i];
        auto& tr = mem.tracks[i];
        if (!e.alive) {
            tr.valid = false;
            continue;
        }
        if (!eng.can_team_see_player(team, i)) continue;
        mem.last_visible_enemy = eng.tick;
        if (tr.valid && eng.tick > tr.seen && eng.tick - tr.seen <= 12) {
            double dt = static_cast<double>(eng.tick - tr.seen) / eng.rules.tick_rate;
            double nvx = (e.x - tr.x) / dt;
            double nvy = (e.y - tr.y) / dt;
            double speed = std::hypot(nvx, nvy);
            if (speed > 8.0) {
                nvx *= 8.0 / speed;
                nvy *= 8.0 / speed;
            }
            tr.vx = 0.68 * nvx + 0.32 * tr.vx;
            tr.vy = 0.68 * nvy + 0.32 * tr.vy;
        } else {
            tr.vx = 0.0;
            tr.vy = 0.0;
        }
        tr.x = e.x;
        tr.y = e.y;
        tr.seen = eng.tick;
        tr.valid = true;
    }
}

inline int slot2_leading_enemy(const Engine& eng, int team) {
    int best = -1;
    for (int t = 0; t < 3; ++t) {
        if (t == team) continue;
        if (best < 0 || eng.carts[t].progress > eng.carts[best].progress) best = t;
    }
    return best;
}

inline double slot2_track_distance(const Engine& eng, int map_slot, double x, double y) {
    double best = 1e9;
    const auto& pts = eng.map.tracks[map_slot];
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        double vx = pts[i + 1].x - pts[i].x;
        double vy = pts[i + 1].y - pts[i].y;
        double len2 = vx * vx + vy * vy;
        double f = len2 > 1e-9 ? std::clamp(((x - pts[i].x) * vx + (y - pts[i].y) * vy) / len2, 0.0, 1.0) : 0.0;
        best = std::min(best, dist(x, y, pts[i].x + f * vx, pts[i].y + f * vy));
    }
    return best;
}

inline bool slot2_mate_lock(const Engine& eng, const TeamBoard& board, int self_slot, int intent, int obj) {
    for (int s = 1; s < 4; ++s) {
        if (s == self_slot) continue;
        uint32_t w = board.get(s);
        if (!w) continue;
        if (static_cast<int>((w >> 21) & 7u) == intent && static_cast<int>((w >> 18) & 7u) == obj) return true;
    }
    return false;
}

inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    static Slot2Memory mem;
    Action a;
    const auto& me = eng.players[my_pid];
    const int team = me.team;
    const auto& cart = eng.carts[team];
    const auto& r = eng.rules;
    update_slot2_memory(eng, mem, team);

    uint32_t captain = board.get(0);
    int macro = captain ? static_cast<int>((captain >> 21) & 7u) : (eng.tick < 200 ? 0 : 1);
    int lead_team = captain ? static_cast<int>((captain >> 19) & 3u) : 3;
    int focus_pid = captain ? static_cast<int>((captain >> 15) & 15u) - 1 : -1;
    int pref_charger = captain ? static_cast<int>((captain >> 7) & 3u) : 3;
    if (lead_team >= 3 || lead_team == team) lead_team = slot2_leading_enemy(eng, team);
    if (lead_team < 0) lead_team = slot2_leading_enemy(eng, team);

    int intent = 0;
    int obj = 7;
    int target_pid = -1;
    int alert_x = 63;
    int alert_y = 63;

    auto publish = [&]() {
        uint32_t word = (static_cast<uint32_t>(intent) << 21) |
                        (static_cast<uint32_t>(obj) << 18) |
                        (static_cast<uint32_t>(target_pid + 1) << 14) |
                        ((me.carrying_battery >= 0 || me.hp <= 35.0) ? (1u << 13) : 0u) |
                        (a.throw_molotov ? (1u << 12) : 0u) |
                        (static_cast<uint32_t>(alert_x) << 6) |
                        static_cast<uint32_t>(alert_y);
        board.set(word);
    };

    if (!me.alive) {
        intent = 7;
        publish();
        return a;
    }

    int best_enemy = -1;
    double best_score = 1e9;
    int cart_enemies = 0;
    int carrier_enemy = -1;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
        double d = dist(me.x, me.y, e.x, e.y);
        bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
        if (dist(e.x, e.y, cart.x, cart.y) <= 10.0) ++cart_enemies;
        if (e.carrying_battery >= 0) carrier_enemy = i;
        double score = d - (clear ? 2.5 : 0.0) - (e.carrying_battery >= 0 ? 6.0 : 0.0) -
                       (e.pull_ticks > 0 ? 9.0 : 0.0) - (e.hp <= 35.0 ? 3.0 : 0.0) -
                       (dist(e.x, e.y, cart.x, cart.y) < 7.0 ? 4.0 : 0.0) - (i == focus_pid ? 7.0 : 0.0);
        if (score < best_score) {
            best_score = score;
            best_enemy = i;
        }
    }
    target_pid = best_enemy;
    if (carrier_enemy >= 0) {
        alert_x = std::clamp(static_cast<int>(eng.players[carrier_enemy].x), 0, 59);
        alert_y = std::clamp(static_cast<int>(eng.players[carrier_enemy].y), 0, 59);
    } else if (best_enemy >= 0) {
        alert_x = std::clamp(static_cast<int>(eng.players[best_enemy].x), 0, 59);
        alert_y = std::clamp(static_cast<int>(eng.players[best_enemy].y), 0, 59);
    }

    Vec2 fog_clue{0.0, 0.0};
    bool has_fog_clue = false;
    double fog_score = 1e9;
    for (const auto& sr : eng.sounds) {
        if (sr.team == team || sr.kind == "drone" || sr.ttl < 5) continue;
        double score = dist(me.x, me.y, sr.x, sr.y) - (sr.kind == "battery" ? 9.0 : 0.0);
        if (score < fog_score) {
            fog_score = score;
            fog_clue = {sr.x, sr.y};
            has_fog_clue = true;
        }
    }
    if (best_enemy < 0 && has_fog_clue) {
        for (const auto& sr : eng.sounds) {
            if (sr.team != team && sr.kind == "battery" && sr.x == fog_clue.x && sr.y == fog_clue.y) {
                alert_x = std::clamp(static_cast<int>(sr.x), 0, 59);
                alert_y = std::clamp(static_cast<int>(sr.y), 0, 59);
            }
        }
    }

    Vec2 goal{cart.x, cart.y};
    bool channel = false;
    bool urgent_logistics = false;
    bool travel_dash = false;
    int friendly_carrier = -1;
    double friendly_carrier_d = 1e9;
    for (int s = 0; s < 4; ++s) {
        int pid = team * 4 + s;
        if (pid == my_pid || !eng.players[pid].alive || eng.players[pid].carrying_battery < 0) continue;
        double d = dist(me.x, me.y, eng.players[pid].x, eng.players[pid].y);
        if (d < friendly_carrier_d) {
            friendly_carrier_d = d;
            friendly_carrier = pid;
        }
    }

    auto nearest_empty_charger = [&](double x, double y) {
        int best = -1;
        double best_d = 1e9;
        if (pref_charger >= 0 && pref_charger < static_cast<int>(eng.chargers.size()) &&
            eng.chargers[pref_charger].battery_id < 0 &&
            !slot2_mate_lock(eng, board, me.slot, 3, pref_charger)) {
            return pref_charger;
        }
        for (int c = 0; c < static_cast<int>(eng.chargers.size()); ++c) {
            if (eng.chargers[c].battery_id >= 0 || slot2_mate_lock(eng, board, me.slot, 3, c)) continue;
            double d = nav.path_dist(x, y, eng.chargers[c].x, eng.chargers[c].y);
            if (d < best_d) {
                best_d = d;
                best = c;
            }
        }
        return best;
    };

    if (me.carrying_battery >= 0) {
        const auto& b = eng.batteries[me.carrying_battery];
        double old_charge = cart.battery_id >= 0 ? eng.batteries[cart.battery_id].charge : 0.0;
        bool cart_needs = cart.battery_id < 0 || (old_charge <= 32.0 && b.charge >= 50.0);
        intent = 5;
        obj = 7;
        if (me.hp <= 35.0 && best_enemy >= 0) {
            int mate = -1;
            double md = 5.5;
            for (int s = 0; s < 4; ++s) {
                int pid = team * 4 + s;
                if (pid == my_pid) continue;
                const auto& m = eng.players[pid];
                double d = dist(me.x, me.y, m.x, m.y);
                if (m.alive && m.carrying_battery < 0 && m.hp >= 60.0 && d < md &&
                    eng.has_clear_shot(me.x, me.y, m.x, m.y)) {
                    md = d;
                    mate = pid;
                }
            }
            if (mate >= 0) {
                Vec2 dir = norm_vec(eng.players[mate].x - me.x, eng.players[mate].y - me.y);
                a.aim_x = dir.x;
                a.aim_y = dir.y;
                a.throw_battery = true;
                intent = 6;
            }
        }
        if (cart_needs) {
            goal = {cart.x, cart.y};
            if (dist(me.x, me.y, cart.x, cart.y) <= r.cart_interact_r) {
                if (cart.battery_id < 0) a.put_battery = true;
                else a.swap_battery = true;
            }
        } else if (b.charge < 88.0) {
            int c = nearest_empty_charger(me.x, me.y);
            if (c >= 0) {
                goal = {eng.chargers[c].x, eng.chargers[c].y};
                intent = 3;
                obj = c;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.station_r) a.put_battery = true;
            } else {
                goal = {cart.x, cart.y};
            }
        } else if (cart.battery_id >= 0 && old_charge > 35.0 && cart_enemies == 0) {
            goal = {cart.x, cart.y};
            if (dist(me.x, me.y, cart.x, cart.y) <= 2.5) a.drop_battery = true;
        } else {
            goal = {cart.x, cart.y};
            if (old_charge <= 32.0 && dist(me.x, me.y, cart.x, cart.y) <= r.cart_interact_r) {
                if (cart.battery_id < 0) a.put_battery = true;
                else a.swap_battery = true;
            }
        }
    } else {
        double cart_charge = cart.battery_id >= 0 ? eng.batteries[cart.battery_id].charge : 0.0;
        bool emergency = cart.battery_id < 0 || cart_charge <= 10.0 || macro == 5;
        urgent_logistics = emergency;
        int raid_charger = -1;
        double raid_score = 1e9;
        if (!emergency && cart.battery_id >= 0 && cart_charge >= 32.0 && cart_enemies == 0 && me.hp >= 45.0 &&
            (macro == 3 || cart_charge >= 55.0 || (lead_team >= 0 && eng.carts[lead_team].progress >= 60.0))) {
            for (int c = 0; c < static_cast<int>(eng.chargers.size()); ++c) {
                const auto& ch = eng.chargers[c];
                if (ch.battery_id < 0 || ch.last_team == team || ch.protect_ticks > 0 ||
                    slot2_mate_lock(eng, board, me.slot, 3, c)) continue;
                const auto& b = eng.batteries[ch.battery_id];
                if (b.charge < 35.0) continue;
                double score = nav.path_dist(me.x, me.y, ch.x, ch.y) - b.charge * 0.04 -
                               (ch.last_team == lead_team ? 3.0 : 0.0);
                if (score < raid_score && (macro == 3 || score <= 12.0)) {
                    raid_score = score;
                    raid_charger = c;
                }
            }
        }
        const auto& center = eng.map.center_battery;
        bool center_free = eng.batteries[3].loc == BatLoc::Ground &&
                           dist2(eng.batteries[3].x, eng.batteries[3].y, center.x, center.y) < 0.01;
        if (emergency && friendly_carrier >= 0) {
            goal = {eng.players[friendly_carrier].x, eng.players[friendly_carrier].y};
            intent = 6;
            obj = eng.players[friendly_carrier].carrying_battery;
        } else if (emergency) {
            int source_kind = -1;
            int source_id = -1;
            double source_score = 1e9;
            for (const auto& b : eng.batteries) {
                if (b.loc != BatLoc::Ground || b.charge < 3.0 || !eng.can_team_see(team, b.x, b.y)) continue;
                if (slot2_mate_lock(eng, board, me.slot, 2, b.id)) continue;
                double score = nav.path_dist(me.x, me.y, b.x, b.y) - b.charge * 0.035;
                if (score < source_score) {
                    source_score = score;
                    source_kind = 2;
                    source_id = b.id;
                }
            }
            for (int c = 0; c < static_cast<int>(eng.chargers.size()); ++c) {
                const auto& ch = eng.chargers[c];
                if (ch.battery_id < 0 || slot2_mate_lock(eng, board, me.slot, 3, c)) continue;
                const auto& b = eng.batteries[ch.battery_id];
                bool foreign = ch.last_team != team;
                if ((foreign && (b.charge < 35.0 || ch.protect_ticks > 0)) || (!foreign && b.charge < 25.0)) continue;
                double score = nav.path_dist(me.x, me.y, ch.x, ch.y) - b.charge * 0.03 - (foreign ? 2.0 : 0.0);
                if (score < source_score) {
                    source_score = score;
                    source_kind = 3;
                    source_id = c;
                }
            }
            if (source_kind == 2) {
                const auto& b = eng.batteries[source_id];
                goal = {b.x, b.y};
                intent = 2;
                obj = source_id;
                if (dist(me.x, me.y, b.x, b.y) <= r.bat_pickup_r) a.pick_battery = source_id;
            } else if (source_kind == 3) {
                const auto& ch = eng.chargers[source_id];
                goal = {ch.x, ch.y};
                intent = 3;
                obj = source_id;
                if (dist(me.x, me.y, ch.x, ch.y) <= r.station_r) {
                    a.pick_battery = ch.battery_id;
                    channel = ch.last_team != team;
                }
            } else if (cart.battery_id >= 0) {
                goal = {cart.x, cart.y};
                intent = 5;
                obj = cart.battery_id;
                if (dist(me.x, me.y, cart.x, cart.y) <= r.cart_interact_r) a.pick_battery = cart.battery_id;
            } else if (lead_team >= 0 && eng.carts[lead_team].battery_id >= 0) {
                goal = {eng.carts[lead_team].x, eng.carts[lead_team].y};
                intent = 4;
                obj = lead_team;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.cart_interact_r) {
                    a.pick_battery = eng.carts[lead_team].battery_id;
                    channel = true;
                }
            }
        } else if (macro == 0 && eng.tick < 240 && center_free) {
            const auto& mate = eng.players[team * 4 + 1];
            double my_d = nav.path_dist(me.x, me.y, center.x, center.y);
            double mate_d = mate.alive ? nav.path_dist(mate.x, mate.y, center.x, center.y) : 1e9;
            bool mate_primary = mate.alive && mate.hp > 30.0 && mate.carrying_battery < 0 && mate_d <= my_d + 2.5;
            goal = center;
            obj = 3;
            if (mate_primary) {
                intent = 1;
                Vec2 side = norm_vec(center.y - cart.y, cart.x - center.x);
                goal = {center.x + side.x * 2.0, center.y + side.y * 2.0};
            } else {
                intent = 2;
                if (dist(me.x, me.y, center.x, center.y) <= r.bat_pickup_r) a.pick_battery = 3;
            }
            travel_dash = best_enemy < 0 && me.bow_charge == 0 && me.dash_cd <= 1 && me.stamina >= 75.0 &&
                          (eng.tick == 0 || (eng.tick >= 48 && eng.tick <= 52));
        } else if (friendly_carrier >= 0 && (macro == 0 || friendly_carrier_d <= 10.0 || cart_enemies > 0)) {
            const auto& m = eng.players[friendly_carrier];
            Vec2 toward = norm_vec(cart.x - m.x, cart.y - m.y);
            goal = {m.x + toward.x * 2.5, m.y + toward.y * 2.5};
            intent = 1;
            obj = m.carrying_battery;
        } else if (cart_enemies > 0 || macro == 2 || macro == 4) {
            Vec2 dir = norm_vec(eng.map.center_battery.x - cart.x, eng.map.center_battery.y - cart.y);
            goal = {cart.x + dir.x * (macro == 4 ? 2.5 : 4.0), cart.y + dir.y * (macro == 4 ? 2.5 : 4.0)};
            intent = best_enemy >= 0 ? 1 : 0;
        } else if (raid_charger >= 0) {
            const auto& ch = eng.chargers[raid_charger];
            goal = {ch.x, ch.y};
            intent = 3;
            obj = raid_charger;
            if (dist(me.x, me.y, ch.x, ch.y) <= r.station_r) {
                int defenders = 0;
                for (int i = 0; i < 12; ++i) {
                    const auto& e = eng.players[i];
                    if (e.alive && e.team != team && eng.can_team_see_player(team, i) &&
                        dist(e.x, e.y, ch.x, ch.y) <= 6.0) ++defenders;
                }
                if (defenders == 0) {
                    a.pick_battery = ch.battery_id;
                    channel = true;
                }
            }
            if (!channel && best_enemy < 0 && me.bow_charge == 0 && me.dash_cd <= 1 && me.stamina >= 65.0 &&
                eng.tick % 48 == 0 && dist(me.x, me.y, goal.x, goal.y) > 6.0) travel_dash = true;
        } else if (lead_team >= 0 && eng.carts[lead_team].battery_id >= 0 &&
                   (macro == 3 || eng.carts[lead_team].progress >= 65.0 ||
                    eng.carts[lead_team].progress > cart.progress + 10.0)) {
            const auto& ec = eng.carts[lead_team];
            goal = {ec.x, ec.y};
            intent = 4;
            obj = lead_team;
            int defenders = 0;
            for (int i = 0; i < 12; ++i) {
                const auto& e = eng.players[i];
                if (e.alive && e.team != team && eng.can_team_see_player(team, i) &&
                    dist(e.x, e.y, ec.x, ec.y) < 7.0) ++defenders;
            }
            if (dist(me.x, me.y, ec.x, ec.y) <= r.cart_interact_r &&
                (defenders == 0 || ec.progress >= 88.0) && me.hp >= 40.0) {
                a.pick_battery = ec.battery_id;
                channel = true;
            }
        } else {
            int ground = -1;
            double ground_d = 7.0;
            for (const auto& b : eng.batteries) {
                if (b.loc != BatLoc::Ground || !eng.can_team_see(team, b.x, b.y) ||
                    slot2_mate_lock(eng, board, me.slot, 2, b.id)) continue;
                bool staged = b.charge >= 80.0 && cart_charge > 28.0 && cart_enemies == 0 &&
                              slot2_track_distance(eng, cart.map_slot, b.x, b.y) <= 4.0;
                if (staged) continue;
                double d = nav.path_dist(me.x, me.y, b.x, b.y);
                if (d < ground_d) {
                    ground_d = d;
                    ground = b.id;
                }
            }
            if (ground >= 0) {
                goal = {eng.batteries[ground].x, eng.batteries[ground].y};
                intent = 2;
                obj = ground;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.bat_pickup_r) a.pick_battery = ground;
            } else if (has_fog_clue && fog_score < 10.0) {
                goal = fog_clue;
                intent = 1;
            } else {
                Vec2 dir = norm_vec(eng.map.center_battery.x - cart.x, eng.map.center_battery.y - cart.y);
                goal = {cart.x + dir.x * 4.0, cart.y + dir.y * 4.0};
                intent = 0;
            }
        }
    }

    if (!travel_dash && me.carrying_battery < 0 && (intent == 3 || intent == 4) && !channel && best_enemy < 0 &&
        me.bow_charge == 0 && me.dash_cd <= 1 && me.stamina >= 65.0 && eng.tick % 48 == 0 &&
        dist(me.x, me.y, goal.x, goal.y) > 6.0) travel_dash = true;
    Vec2 fire_escape = detect_fire_escape(eng, my_pid);
    Vec2 dodge = detect_simple_arrow_dodge(eng, my_pid, 10.0);
    bool under_arrow = std::hypot(dodge.x, dodge.y) > 0.1;
    if (channel && under_arrow && me.pull_ticks < 14) {
        a.pick_battery = -1;
        channel = false;
    }

    bool finish_channel = channel && me.pull_ticks >= 14 && me.hp > 30.0;
    bool tank_fire = channel && me.hp > (r.pull_enemy_ticks - me.pull_ticks) * r.molotov_dps / r.tick_rate + 12.0;
    if (finish_channel) {
        a.move_x = 0.0;
        a.move_y = 0.0;
    } else if (under_arrow) {
        a.move_x = dodge.x;
        a.move_y = dodge.y;
    } else if (tank_fire) {
        a.move_x = 0.0;
        a.move_y = 0.0;
    } else if (std::hypot(fire_escape.x, fire_escape.y) > 0.1) {
        a.move_x = fire_escape.x;
        a.move_y = fire_escape.y;
    } else if (channel) {
        a.move_x = 0.0;
        a.move_y = 0.0;
    } else if (best_enemy >= 0 && !urgent_logistics && me.carrying_battery < 0) {
        const auto& e = eng.players[best_enemy];
        Vec2 to_e = norm_vec(e.x - me.x, e.y - me.y);
        double ed = dist(me.x, me.y, e.x, e.y);
        Vec2 path = step_clear(eng, nav, me, goal.x, goal.y);
        if (ed < 4.0) {
            a.move_x = -to_e.x + path.x * 0.35;
            a.move_y = -to_e.y + path.y * 0.35;
        } else {
            double sign = ((eng.tick / 24 + my_pid + static_cast<int>(eng.match_random & 3u)) & 1) ? 1.0 : -1.0;
            Vec2 side{-to_e.y * sign, to_e.x * sign};
            if (eng.circle_hits_wall(me.x + side.x * 0.9, me.y + side.y * 0.9, r.player_radius)) {
                side.x = -side.x;
                side.y = -side.y;
            }
            a.move_x = path.x * 0.7 + side.x * 0.65;
            a.move_y = path.y * 0.7 + side.y * 0.65;
        }
        Vec2 mv = norm_vec(a.move_x, a.move_y);
        a.move_x = mv.x;
        a.move_y = mv.y;
    } else if (dist(me.x, me.y, goal.x, goal.y) > 0.55) {
        Vec2 mv = step_clear(eng, nav, me, goal.x, goal.y);
        a.move_x = mv.x;
        a.move_y = mv.y;
    }
    if (travel_dash && std::hypot(a.move_x, a.move_y) > 0.1) a.dash = true;

    auto origin_for = [&](bool slide) {
        Vec2 o{me.x, me.y};
        if (slide) {
            Vec2 mv = norm_vec(a.move_x, a.move_y);
            eng.move_with_slide(o.x, o.y, mv.x * r.dash_dist / r.dash_ticks,
                                mv.y * r.dash_dist / r.dash_ticks, r.player_radius);
        } else if (me.dash_ticks_left > 0) {
            eng.move_with_slide(o.x, o.y, me.dash_vx, me.dash_vy, r.player_radius);
        } else if (me.bow_charge > 0) {
            Vec2 mv = norm_vec(a.move_x, a.move_y);
            double step = r.move_speed * r.bow_charge_speed_mult / r.tick_rate;
            eng.move_with_slide(o.x, o.y, mv.x * step, mv.y * step, r.player_radius);
        }
        return o;
    };

    auto aim_point = [&](const Vec2& o, int level) {
        const auto& e = eng.players[best_enemy];
        double speed = level == 3 ? r.lv3_speed : (level == 2 ? r.lv2_speed : r.lv1_speed);
        const auto& tr = mem.tracks[best_enemy];
        double flight = std::clamp(dist(o.x, o.y, e.x, e.y) / speed, 0.0, 0.60);
        Vec2 p{e.x + tr.vx * flight, e.y + tr.vy * flight};
        if (e.dash_ticks_left > 0) {
            p.x += e.dash_vx * 1.5;
            p.y += e.dash_vy * 1.5;
        }
        if (!eng.has_clear_shot(o.x, o.y, p.x, p.y)) p = {e.x, e.y};
        return p;
    };

    auto valid_shot = [&](const Vec2& o, int level) {
        if (best_enemy < 0) return false;
        Vec2 p = aim_point(o, level);
        double range = level == 3 ? r.lv3_range : (level == 2 ? r.lv2_range : r.lv1_range);
        return dist(o.x, o.y, p.x, p.y) <= range - 0.30 && eng.has_clear_shot(o.x, o.y, p.x, p.y);
    };

    auto fire_at_enemy = [&](bool slide, int level) {
        Vec2 o = origin_for(slide);
        Vec2 p = aim_point(o, level);
        Vec2 dir = norm_vec(p.x - o.x, p.y - o.y);
        a.aim_x = dir.x;
        a.aim_y = dir.y;
        a.charge = false;
        a.cancel_charge = false;
        a.dash = slide;
    };

    bool molotov_safe = true;
    Vec2 mol_point{0.0, 0.0};
    if (best_enemy >= 0) {
        const auto& e = eng.players[best_enemy];
        double ed = dist(me.x, me.y, e.x, e.y);
        bool useful = !eng.has_clear_shot(me.x, me.y, e.x, e.y) || e.carrying_battery >= 0 || e.pull_ticks > 0 ||
                      dist(e.x, e.y, cart.x, cart.y) < 5.0;
        if (useful && ed >= 3.2 && ed <= r.molotov_range) {
            const auto& tr = mem.tracks[best_enemy];
            mol_point = {e.x + tr.vx * 0.35, e.y + tr.vy * 0.35};
            for (int s = 0; s < 4; ++s) {
                const auto& m = eng.players[team * 4 + s];
                if (m.alive && dist(m.x, m.y, mol_point.x, mol_point.y) < r.molotov_radius + r.player_radius + 0.55)
                    molotov_safe = false;
            }
            if (me.molotov_ammo > 0 && me.fire_cd <= 1 && me.bow_charge == 0 && me.dash_ticks_left == 0 &&
                !a.dash && me.carrying_battery < 0 && !channel && molotov_safe) {
                a.throw_molotov = true;
                a.molotov_tx = mol_point.x;
                a.molotov_ty = mol_point.y;
                Vec2 dir = norm_vec(mol_point.x - me.x, mol_point.y - me.y);
                a.aim_x = dir.x;
                a.aim_y = dir.y;
            }
        }
    }

    if (me.melee_windup_left > 0 && best_enemy >= 0) {
        const auto& e = eng.players[best_enemy];
        Vec2 dir = norm_vec(e.x - me.x, e.y - me.y);
        a.aim_x = dir.x;
        a.aim_y = dir.y;
        a.charge = false;
        a.dash = false;
        a.throw_molotov = false;
        if (dist(me.x, me.y, e.x, e.y) > 0.8) {
            a.move_x = dir.x;
            a.move_y = dir.y;
        }
    } else if (!a.throw_molotov && me.carrying_battery < 0 && !channel && best_enemy >= 0) {
        const auto& e = eng.players[best_enemy];
        double ed = dist(me.x, me.y, e.x, e.y);
        bool pinned = e.pull_ticks > 0 || e.stun_ticks > 0;
        if (me.bow_charge == 0 && me.melee_cd <= 1 && me.dash_ticks_left == 0 &&
            (e.hp <= r.melee_dmg || pinned) && ed <= (pinned ? 1.65 : 1.25) &&
            eng.has_clear_shot(me.x, me.y, e.x, e.y)) {
            Vec2 dir = norm_vec(e.x - me.x, e.y - me.y);
            a.melee = true;
            a.aim_x = dir.x;
            a.aim_y = dir.y;
            a.move_x = dir.x;
            a.move_y = dir.y;
            a.charge = false;
            a.dash = false;
        }
    }

    if (!a.throw_molotov && !a.melee && me.melee_windup_left == 0 && me.carrying_battery < 0 && !channel) {
        int lv = me.charge_level(r);
        bool dash_ready = me.dash_cd <= 1 && me.dash_ticks_left == 0 && !me.exhausted;
        if (best_enemy >= 0) {
            const auto& e = eng.players[best_enemy];
            double ed = dist(me.x, me.y, e.x, e.y);
            Vec2 normal_origin = origin_for(false);
            if (lv == 3) {
                Vec2 slide_origin = origin_for(true);
                if (under_arrow && dash_ready && me.stamina >= r.dash_cost + r.bow_release_cost + 4.0 &&
                    valid_shot(slide_origin, 3)) {
                    fire_at_enemy(true, 3);
                } else if (valid_shot(normal_origin, 3)) {
                    fire_at_enemy(false, 3);
                } else {
                    a.charge = me.stamina > 11.0;
                }
            } else if (lv == 2) {
                Vec2 slide_origin = origin_for(true);
                bool worth_lv3 = e.hp > r.lv2_dmg && e.pull_ticks == 0;
                if (worth_lv3 && dash_ready && me.stamina >= r.dash_cost + r.bow_release_cost + 8.0 &&
                    valid_shot(slide_origin, 3)) {
                    fire_at_enemy(true, 3);
                } else if (valid_shot(normal_origin, 2) &&
                           (e.hp <= r.lv2_dmg || e.pull_ticks > 0 || under_arrow || me.stamina < 50.0)) {
                    fire_at_enemy(false, 2);
                } else {
                    double needed = (r.bow_lv3_ticks - me.bow_charge) * r.charge_stamina_per_sec / r.tick_rate +
                                    r.bow_release_cost + 8.0;
                    if (me.stamina >= needed) a.charge = true;
                    else if (valid_shot(normal_origin, 2)) fire_at_enemy(false, 2);
                    else a.charge = me.stamina > 11.0;
                }
            } else if (lv == 1) {
                Vec2 slide_origin = origin_for(true);
                if ((e.hp <= r.lv1_dmg || e.pull_ticks > 0) && valid_shot(normal_origin, 1)) {
                    fire_at_enemy(false, 1);
                } else if (dash_ready && me.stamina >= r.dash_cost + r.bow_release_cost + 8.0 &&
                           valid_shot(slide_origin, 2)) {
                    fire_at_enemy(true, 2);
                } else if (me.stamina >= 20.0) {
                    a.charge = true;
                } else if (valid_shot(normal_origin, 1)) {
                    fire_at_enemy(false, 1);
                } else {
                    a.cancel_charge = true;
                }
            } else if (ed <= 15.5 && me.fire_cd <= 1 && !me.exhausted && me.stamina >= 18.0) {
                Vec2 dir = norm_vec(e.x - me.x, e.y - me.y);
                a.aim_x = dir.x;
                a.aim_y = dir.y;
                a.charge = true;
                if (under_arrow && dash_ready && me.stamina >= 52.0) a.dash = true;
            }
        } else if (me.bow_charge > 0) {
            if (me.stamina < 11.0 || eng.tick - mem.last_visible_enemy > 16) a.cancel_charge = true;
            else {
                a.charge = true;
                a.aim_x = me.aim_x;
                a.aim_y = me.aim_y;
            }
        } else if (has_fog_clue && fog_score < 9.0 && me.fire_cd <= 1 && me.stamina >= 50.0) {
            Vec2 dir = norm_vec(fog_clue.x - me.x, fog_clue.y - me.y);
            a.aim_x = dir.x;
            a.aim_y = dir.y;
            a.charge = true;
        }
    }

    if (!a.throw_molotov && !a.melee && !a.dash && me.carrying_battery < 0 && !channel) {
        bool player_window = false;
        if (best_enemy >= 0) {
            const auto& e = eng.players[best_enemy];
            player_window = eng.has_clear_shot(me.x, me.y, e.x, e.y) && dist(me.x, me.y, e.x, e.y) <= r.lv3_range;
        }
        if (!player_window) {
            int drone_team = -1;
            double drone_d = 14.5;
            for (int t = 0; t < 3; ++t) {
                if (t == team || !eng.drones[t].active) continue;
                const auto& dr = eng.drones[t];
                double d = dist(me.x, me.y, dr.x, dr.y);
                if (d < drone_d && eng.has_clear_shot(me.x, me.y, dr.x, dr.y)) {
                    drone_d = d;
                    drone_team = t;
                }
            }
            if (drone_team >= 0) {
                const auto& dr = eng.drones[drone_team];
                Vec2 dir = norm_vec(dr.x - me.x, dr.y - me.y);
                a.aim_x = dir.x;
                a.aim_y = dir.y;
                int lv = me.charge_level(r);
                if ((lv >= 2 || (lv == 1 && dr.hp <= 30.0)) && drone_d <= r.lv2_range - 0.3) {
                    a.charge = false;
                    a.cancel_charge = false;
                } else if (me.fire_cd <= 1 && me.stamina >= 18.0 && !me.exhausted) {
                    a.charge = true;
                }
            }
        }
    }

    if (channel || me.carrying_battery >= 0 || a.throw_battery || a.drop_battery) {
        a.charge = false;
        a.cancel_charge = false;
        a.dash = false;
        a.melee = false;
        a.throw_molotov = false;
    }
    if (a.charge && me.bow_charge > 0 && me.stamina <= 9.0) {
        a.charge = false;
        if (!(best_enemy >= 0 && valid_shot(origin_for(false), me.charge_level(r)) && me.stamina > r.bow_release_cost + 0.5))
            a.cancel_charge = true;
    }
    if (!a.throw_molotov && !a.melee && me.bow_charge == 0 && best_enemy < 0 &&
        std::hypot(a.aim_x, a.aim_y) < 0.1) {
        Vec2 dir = norm_vec(a.move_x, a.move_y);
        if (std::hypot(dir.x, dir.y) > 0.1) {
            a.aim_x = dir.x;
            a.aim_y = dir.y;
        }
    }

    publish();
    return a;
}

}  // namespace contestant
