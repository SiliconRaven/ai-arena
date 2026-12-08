// AI Escort v0.2 — EscortTeam Slot 0 Captain Bot (Neon: Archer + Captain Drone + 24-bit TeamBoard)
// NOTE: Intentionally NO #pragma once or include guard (included 4x in bench.cpp across seat_self_0..3).

// @escort-signal {"mask":14680064,"word":0,"text":"开局抢中：主桩{ch}，压制T{lt}，无人机模式{dm}。","fields":{"ch":[7,2],"lt":[19,2],"dm":[3,3]}}
// @escort-signal {"mask":14680064,"word":2097152,"text":"双电循环：主桩{ch}，压制T{lt}，无人机模式{dm}。","fields":{"ch":[7,2],"lt":[19,2],"dm":[3,3]}}
// @escort-signal {"mask":14680064,"word":4194304,"text":"紧急护车！主桩{ch}，集火号{fp}，无人机模式{dm}。","fields":{"ch":[7,2],"fp":[15,4],"dm":[3,3]}}
// @escort-signal {"mask":14680064,"word":6291456,"text":"强压头名T{lt}！集火号{fp}，无人机模式{dm}。","fields":{"lt":[19,2],"fp":[15,4],"dm":[3,3]}}
// @escort-signal {"mask":14680064,"word":8388608,"text":"终局冲线死守自家车！集火号{fp}，无人机模式{dm}。","fields":{"fp":[15,4],"dm":[3,3]}}
// @escort-signal {"mask":14680064,"word":10485760,"text":"自家车断电急救！主桩{ch}，全速补电。","fields":{"ch":[7,2]}}

#include "native/bots/policies.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace contestant {

using namespace escort;

// ==================== 24-bit TeamBoard Protocol ====================
// Slot 0 (Captain):
//   [23:21] 3b macro_mode   : 0=OPENING, 1=NORMAL, 2=DEFEND_CART, 3=PRESSURE_LEADER, 4=ENDGAME_LOCK, 5=NEED_BATTERY
//   [20:19] 2b lead_team    : 0..2 enemy team id, 3=none
//   [18:15] 4b focus_pid1   : 0=none, 1..12 = pid + 1
//   [14:12] 3b my_intent    : 0..7 unified intent enum
//   [11:9]  3b my_obj       : 0..3 bat / 0..2 charger or team, 7=none
//   [8:7]   2b pref_charger : 0..2 recommended safe flank charger, 3=auto
//   [6:6]   1b molotov_now  : 1=throwing molotov this tick
//   [5:3]   3b drone_mode   : 0=off,1=center,2=own_cart,3/4/5=ch0/1/2,6=lead_cart,7=track/escort
//   [2:0]   3b alert_flags  : bit0=enemy_at_cart, bit1=staged_bat_at_cart, bit2=enemy_at_our_charger
//
// Slots 1..3 (Members):
//   [23:21] 3b my_intent    : 0=GUARD_CART, 1=FIGHT_ESCORT, 2=TAKE_GROUND_BAT, 3=USE_CHARGER,
//                             4=STEAL_CART, 5=DELIVER_CART, 6=NEED_ESCORT, 7=DEAD
//   [20:18] 3b my_obj       : claimed object id (0..3 / 0..2, 7=none)
//   [17:14] 4b target_pid1  : 0=none, 1..12 = pid + 1
//   [13:13] 1b need_escort  : 1=carrying or low HP requesting cover / relay
//   [12:12] 1b molotov_now  : 1=throwing molotov this tick
//   [11:6]  6b alert_x      : 0..59 grid x, 63=none
//   [5:0]   6b alert_y      : 0..59 grid y, 63=none

enum MacroMode : int {
    MM_OPENING = 0,
    MM_NORMAL = 1,
    MM_DEFEND_CART = 2,
    MM_PRESSURE_LEADER = 3,
    MM_ENDGAME_LOCK = 4,
    MM_NEED_BATTERY = 5,
};

enum SeatIntent : int {
    IN_GUARD_CART = 0,
    IN_FIGHT_ESCORT = 1,
    IN_TAKE_GROUND_BAT = 2,
    IN_USE_CHARGER = 3,
    IN_STEAL_CART = 4,
    IN_DELIVER_CART = 5,
    IN_NEED_ESCORT = 6,
    IN_DEAD = 7,
};

struct CaptainWord {
    bool valid = false;
    int macro_mode = MM_NORMAL;
    int lead_team = 3;
    int focus_pid = -1;
    int my_intent = IN_GUARD_CART;
    int my_obj = 7;
    int pref_charger = 3;
    bool molotov_now = false;
    int drone_mode = 0;
    int alert_flags = 0;
};

struct MemberWord {
    bool valid = false;
    int intent = IN_GUARD_CART;
    int obj = 7;
    int target_pid = -1;
    bool need_escort = false;
    bool molotov_now = false;
    bool has_alert = false;
    Vec2 alert_pos{0.0, 0.0};
};

inline uint32_t pack_captain(int macro_mode, int lead_team, int focus_pid, int my_intent, int my_obj,
                             int pref_charger, bool molotov_now, int drone_mode, int alert_flags) {
    uint32_t fp1 = (focus_pid >= 0 && focus_pid < 12) ? static_cast<uint32_t>(focus_pid + 1) : 0u;
    uint32_t w = 0u;
    w |= (static_cast<uint32_t>(macro_mode & 7) << 21);
    w |= (static_cast<uint32_t>(lead_team & 3) << 19);
    w |= ((fp1 & 15u) << 15);
    w |= (static_cast<uint32_t>(my_intent & 7) << 12);
    w |= (static_cast<uint32_t>(my_obj & 7) << 9);
    w |= (static_cast<uint32_t>(pref_charger & 3) << 7);
    w |= (static_cast<uint32_t>(molotov_now ? 1 : 0) << 6);
    w |= (static_cast<uint32_t>(drone_mode & 7) << 3);
    w |= (static_cast<uint32_t>(alert_flags & 7) << 0);
    return w;
}

inline CaptainWord unpack_captain(uint32_t w, int my_team) {
    CaptainWord cw;
    if (w == 0u) return cw;
    cw.valid = true;
    cw.macro_mode = static_cast<int>((w >> 21) & 7u);
    int lt = static_cast<int>((w >> 19) & 3u);
    cw.lead_team = (lt >= 0 && lt < 3 && lt != my_team) ? lt : 3;
    int fp1 = static_cast<int>((w >> 15) & 15u);
    cw.focus_pid = (fp1 >= 1 && fp1 <= 12) ? (fp1 - 1) : -1;
    cw.my_intent = static_cast<int>((w >> 12) & 7u);
    cw.my_obj = static_cast<int>((w >> 9) & 7u);
    cw.pref_charger = static_cast<int>((w >> 7) & 3u);
    cw.molotov_now = ((w >> 6) & 1u) != 0u;
    cw.drone_mode = static_cast<int>((w >> 3) & 7u);
    cw.alert_flags = static_cast<int>(w & 7u);
    return cw;
}

inline uint32_t pack_member(int intent, int obj, int target_pid, bool need_escort, bool molotov_now,
                            bool has_alert, double ax, double ay) {
    uint32_t tp1 = (target_pid >= 0 && target_pid < 12) ? static_cast<uint32_t>(target_pid + 1) : 0u;
    uint32_t gx = 63u, gy = 63u;
    if (has_alert) {
        int ix = std::clamp(static_cast<int>(std::floor(ax)), 1, 58);
        int iy = std::clamp(static_cast<int>(std::floor(ay)), 1, 58);
        gx = static_cast<uint32_t>(ix);
        gy = static_cast<uint32_t>(iy);
    }
    uint32_t w = 0u;
    w |= (static_cast<uint32_t>(intent & 7) << 21);
    w |= (static_cast<uint32_t>(obj & 7) << 18);
    w |= ((tp1 & 15u) << 14);
    w |= (static_cast<uint32_t>(need_escort ? 1 : 0) << 13);
    w |= (static_cast<uint32_t>(molotov_now ? 1 : 0) << 12);
    w |= ((gx & 63u) << 6);
    w |= (gy & 63u);
    return w;
}

inline MemberWord unpack_member(uint32_t w, const MapData& map) {
    MemberWord mw;
    if (w == 0u) return mw;
    mw.valid = true;
    mw.intent = static_cast<int>((w >> 21) & 7u);
    mw.obj = static_cast<int>((w >> 18) & 7u);
    int tp1 = static_cast<int>((w >> 14) & 15u);
    mw.target_pid = (tp1 >= 1 && tp1 <= 12) ? (tp1 - 1) : -1;
    mw.need_escort = ((w >> 13) & 1u) != 0u;
    mw.molotov_now = ((w >> 12) & 1u) != 0u;
    int gx = static_cast<int>((w >> 6) & 63u);
    int gy = static_cast<int>(w & 63u);
    if (gx > 0 && gy > 0 && gx < map.width - 1 && gy < map.height - 1 && gx != 63 && gy != 63) {
        mw.has_alert = true;
        mw.alert_pos = {gx + 0.5, gy + 0.5};
    }
    return mw;
}

// ==================== Persistent Fog-Legal State ====================
struct EnemyIntel {
    bool valid = false;
    double x = 0.0, y = 0.0;
    double vx = 0.0, vy = 0.0;
    double hp = 100.0;
    int last_seen = -1000;
    int last_sound = -1000;
    double sound_x = 0.0, sound_y = 0.0;
    bool was_carrying = false;
    int prev_bat = -1;
};

struct DroppedHint {
    bool valid = false;
    double x = 0.0, y = 0.0;
    int tick = -1000;
};

struct StagedMem {
    bool valid = false;
    int bid = -1;
    double x = 0.0, y = 0.0;
    double charge = 100.0;
    int tick = -1000;
};

struct EnemyDroneIntel {
    bool seen = false;
    double x = 0.0, y = 0.0;
    double hp = 70.0;
    int last_tick = -1000;
};

struct BotState {
    int last_tick = -1;
    int my_team = -1;
    std::string map_id;
    std::array<EnemyIntel, 12> enemies{};
    std::array<DroppedHint, 4> bat_hints{};
    std::array<EnemyDroneIntel, 3> enemy_drones{};
    StagedMem staged_mem{};
    std::array<int, 4> ally_prev_bat{-1, -1, -1, -1};
    ChargerFields ch_fields;
    std::array<int, 2> flank_ch{-1, -1};
    int far_ch = -1;
    int sticky_drone_mode = 1;
    Vec2 sticky_drone_target{30.0, 30.0};
    int sticky_drone_until = 0;
    int pref_charger_mem = 0;

    void reset(const Engine& eng, int team) {
        last_tick = -1;
        my_team = team;
        map_id = eng.map.id;
        enemies = {};
        bat_hints = {};
        enemy_drones = {};
        staged_mem = {};
        ally_prev_bat = {-1, -1, -1, -1};
        ch_fields.ensure(eng);
        flank_ch = {-1, -1};
        far_ch = -1;
        int fi = 0;
        for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
            int sd = detail::charger_side(eng, team, i);
            if (sd != 0 && fi < 2) flank_ch[fi++] = i;
            else if (sd == 0) far_ch = i;
        }
        if (flank_ch[0] < 0) flank_ch[0] = 0;
        if (flank_ch[1] < 0) flank_ch[1] = std::min(1, static_cast<int>(eng.chargers.size()) - 1);
        pref_charger_mem = flank_ch[eng.match_random & 1u];
        sticky_drone_mode = 1;
        sticky_drone_target = eng.map.center_battery;
        sticky_drone_until = 0;
    }

    void update(const Engine& eng, int team) {
        if (eng.tick == 0 || eng.tick < last_tick || map_id != eng.map.id || my_team != team) {
            reset(eng, team);
        }
        ch_fields.ensure(eng);

        // 1. Track enemy players & dropped batteries on kill/drop
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (e.team == team) continue;
            auto& tr = enemies[i];

            // If carrier just died, record suspected drop point!
            if (!e.alive) {
                if (tr.was_carrying && tr.prev_bat >= 0 && tr.prev_bat < 4) {
                    if (eng.tick - tr.last_seen <= 40) {
                        bat_hints[tr.prev_bat] = {true, tr.x, tr.y, eng.tick};
                    } else if (eng.tick - tr.last_sound <= 45) {
                        bat_hints[tr.prev_bat] = {true, tr.sound_x, tr.sound_y, eng.tick};
                    }
                }
                tr.valid = false;
                tr.was_carrying = false;
                tr.prev_bat = -1;
                continue;
            }

            if (eng.can_team_see_player(team, i)) {
                int dt_t = eng.tick - tr.last_seen;
                if (tr.valid && dt_t > 0 && dt_t <= 12) {
                    double dt = static_cast<double>(dt_t) / static_cast<double>(eng.rules.tick_rate);
                    double nvx = (e.x - tr.x) / dt;
                    double nvy = (e.y - tr.y) / dt;
                    double spd = std::hypot(nvx, nvy);
                    if (spd > 6.5) { nvx *= 6.5 / spd; nvy *= 6.5 / spd; }
                    tr.vx = 0.72 * nvx + 0.28 * tr.vx;
                    tr.vy = 0.72 * nvy + 0.28 * tr.vy;
                } else {
                    tr.vx = 0.0;
                    tr.vy = 0.0;
                }
                tr.x = e.x;
                tr.y = e.y;
                tr.hp = e.hp;
                tr.last_seen = eng.tick;
                tr.valid = true;
            }

            // Detect mid-life drop
            if (tr.was_carrying && e.carrying_battery < 0 && tr.prev_bat >= 0 && tr.prev_bat < 4) {
                if (eng.batteries[tr.prev_bat].loc == BatLoc::Hidden) {
                    if (eng.tick - tr.last_seen <= 30) {
                        bat_hints[tr.prev_bat] = {true, tr.x, tr.y, eng.tick};
                    } else if (eng.tick - tr.last_sound <= 35) {
                        bat_hints[tr.prev_bat] = {true, tr.sound_x, tr.sound_y, eng.tick};
                    }
                }
            }
            tr.was_carrying = (e.carrying_battery >= 0);
            tr.prev_bat = e.carrying_battery;
        }

        // Clear stale or resolved battery hints
        for (int b = 0; b < 4; ++b) {
            if (eng.batteries[b].loc != BatLoc::Hidden || eng.tick - bat_hints[b].tick > 180) {
                bat_hints[b].valid = false;
            }
        }

        // 1b. Maintain memory of our own staged battery near our cart (survives BatLoc::Hidden in fog!)
        const auto& mc = eng.carts[team];
        double mc_chg = (mc.battery_id >= 0) ? eng.batteries[mc.battery_id].charge : 0.0;
        Vec2 mc_dep = eng.map.cart_pos(mc.map_slot, std::min(100.0, mc.progress + mc_chg * 0.3));
        for (int s = 0; s < 4; ++s) {
            const auto& al = eng.players[team * 4 + s];
            int pb = ally_prev_bat[s];
            if (pb >= 0 && pb < 4 && al.carrying_battery < 0) {
                const auto& bb = eng.batteries[pb];
                if ((bb.loc == BatLoc::Ground || bb.loc == BatLoc::Hidden) &&
                    (dist(al.x, al.y, mc.x, mc.y) <= 5.5 || dist(al.x, al.y, mc_dep.x, mc_dep.y) <= 4.5)) {
                    double bx = (bb.loc == BatLoc::Ground) ? bb.x : al.x;
                    double by = (bb.loc == BatLoc::Ground) ? bb.y : al.y;
                    double bc = (bb.loc == BatLoc::Ground) ? bb.charge : 90.0;
                    if (bc >= 75.0) staged_mem = {true, pb, bx, by, bc, eng.tick};
                }
            }
            ally_prev_bat[s] = al.alive ? al.carrying_battery : -1;
        }
        for (const auto& b : eng.batteries) {
            if (b.loc == BatLoc::Ground && b.charge >= 78.0 && eng.can_team_see(team, b.x, b.y) &&
                (dist(b.x, b.y, mc.x, mc.y) <= 5.0 || dist(b.x, b.y, mc_dep.x, mc_dep.y) <= 4.0)) {
                staged_mem = {true, b.id, b.x, b.y, b.charge, eng.tick};
            }
        }
        if (staged_mem.valid) {
            const auto& sb = eng.batteries[staged_mem.bid];
            if (sb.loc != BatLoc::Ground && sb.loc != BatLoc::Hidden) {
                staged_mem.valid = false;
            } else if (eng.tick - staged_mem.tick > 240) {
                staged_mem.valid = false;
            } else if (sb.loc == BatLoc::Hidden && eng.can_team_see(team, staged_mem.x, staged_mem.y)) {
                // We can see the exact spot and it's not there anymore!
                staged_mem.valid = false;
            }
        }

        // 2. Attribute audible "battery" sounds to unseen enemy carriers & track "drone" sounds
        for (const auto& sr : eng.sounds) {
            if (sr.team == team || sr.ttl <= 0) continue;
            if (sr.kind == "drone" && sr.team >= 0 && sr.team < 3) {
                if (!eng.drones[sr.team].active) {
                    enemy_drones[sr.team].seen = true;
                    enemy_drones[sr.team].x = sr.x;
                    enemy_drones[sr.team].y = sr.y;
                    enemy_drones[sr.team].last_tick = eng.tick;
                }
            } else if (sr.kind == "battery" && sr.team >= 0 && sr.team < 3) {
                // Count carriers on sr.team
                int carrier_pid = -1, carrier_cnt = 0;
                for (int s = 0; s < 4; ++s) {
                    int epid = sr.team * 4 + s;
                    if (eng.players[epid].alive && eng.players[epid].carrying_battery >= 0) {
                        carrier_pid = epid;
                        carrier_cnt++;
                    }
                }
                if (carrier_cnt == 1 && carrier_pid >= 0) {
                    enemies[carrier_pid].sound_x = sr.x;
                    enemies[carrier_pid].sound_y = sr.y;
                    enemies[carrier_pid].last_sound = eng.tick;
                } else if (carrier_cnt > 1) {
                    // Pick closest tracked carrier
                    int best_p = -1; double best_d = 1e9;
                    for (int s = 0; s < 4; ++s) {
                        int epid = sr.team * 4 + s;
                        if (eng.players[epid].alive && eng.players[epid].carrying_battery >= 0) {
                            double d = enemies[epid].valid ? dist(enemies[epid].x, enemies[epid].y, sr.x, sr.y) : 100.0;
                            if (d < best_d) { best_d = d; best_p = epid; }
                        }
                    }
                    if (best_p >= 0) {
                        enemies[best_p].sound_x = sr.x;
                        enemies[best_p].sound_y = sr.y;
                        enemies[best_p].last_sound = eng.tick;
                    }
                }
            }
        }

        // Visible enemy drones overwrite sound intel
        for (int et = 0; et < 3; ++et) {
            if (et == team) continue;
            if (eng.drones[et].active) {
                enemy_drones[et] = {true, eng.drones[et].x, eng.drones[et].y, eng.drones[et].hp, eng.tick};
            } else if (eng.tick - enemy_drones[et].last_tick > 40) {
                enemy_drones[et].seen = false;
            }
        }

        last_tick = eng.tick;
    }
};

// ==================== Geometry & Physics Helpers ====================

// Snap any synthesized target point to nearest valid open floor coordinate so step_clear never stalls.
inline Vec2 snap_to_open(const Engine& eng, double x, double y) {
    double cx = std::clamp(x, 1.5, static_cast<double>(eng.map.width) - 1.5);
    double cy = std::clamp(y, 1.5, static_cast<double>(eng.map.height) - 1.5);
    if (!eng.circle_hits_wall(cx, cy, eng.rules.player_radius + 0.01)) return {cx, cy};
    int ix0 = static_cast<int>(cx), iy0 = static_cast<int>(cy);
    Vec2 best{cx, cy};
    double best_d2 = 1e9;
    for (int rad = 1; rad <= 6; ++rad) {
        bool found = false;
        for (int dy = -rad; dy <= rad; ++dy) {
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::abs(dx) != rad && std::abs(dy) != rad) continue;
                int nx = ix0 + dx, ny = iy0 + dy;
                if (nx < 1 || ny < 1 || nx >= eng.map.width - 1 || ny >= eng.map.height - 1) continue;
                if (eng.map.is_blocked(nx, ny)) continue;
                double px = nx + 0.5, py = ny + 0.5;
                if (eng.circle_hits_wall(px, py, eng.rules.player_radius + 0.01)) continue;
                double d2 = dist2(cx, cy, px, py);
                if (d2 < best_d2) { best_d2 = d2; best = {px, py}; found = true; }
            }
        }
        if (found) return best;
    }
    return best;
}

// Exact effective center-to-center max reach for bare arrow levels (accounting for substeps & hit radius).
inline double bare_effective_range(const Rules& r, int lv) {
    if (lv >= 3) return r.lv3_range + 0.35; // ~15.35 (exact max ~15.47)
    if (lv == 2) return r.lv2_range + 0.38; // ~11.88 (exact max ~12.01)
    return r.lv1_range + 0.30;              // ~8.30  (exact max ~8.39)
}

inline double bare_speed(const Rules& r, int lv) {
    if (lv >= 3) return r.lv3_speed;
    if (lv == 2) return r.lv2_speed;
    return r.lv1_speed;
}

// Exact arrow substep check from shooter center (sx, sy) toward (tx, ty) for bare arrow of given level.
inline bool exact_arrow_hits_point(const Engine& eng, double sx, double sy, double tx, double ty,
                                   int lv, double target_r) {
    const auto& r = eng.rules;
    double d = dist(sx, sy, tx, ty);
    double max_r = (lv >= 3) ? r.lv3_range : (lv == 2 ? r.lv2_range : r.lv1_range);
    double spd = bare_speed(r, lv);
    if (d < 0.05) return true;
    Vec2 dir = norm_vec(tx - sx, ty - sy);
    double ax = quantize(sx + dir.x * r.bow_muzzle_offset);
    double ay = quantize(sy + dir.y * r.bow_muzzle_offset);
    if (eng.map.is_blocked(static_cast<int>(ax), static_cast<int>(ay))) return false;

    double step_len = spd / static_cast<double>(r.tick_rate);
    double vx = quantize(dir.x * step_len);
    double vy = quantize(dir.y * step_len);
    double sl = std::hypot(vx, vy);
    int sub = std::max(1, static_cast<int>(std::ceil(sl / r.bow_arrow_substep_max)));
    double dist_left = std::max(0.0, max_r - r.bow_muzzle_offset);
    double hr2 = target_r * target_r;

    for (int step = 0; step < 30; ++step) {
        for (int s = 0; s < sub; ++s) {
            ax = quantize(ax + vx / sub);
            ay = quantize(ay + vy / sub);
            dist_left -= sl / sub;
            if (ax < 0.2 || ay < 0.2 || ax >= eng.map.width - 0.2 || ay >= eng.map.height - 0.2 || dist_left <= 0.0) {
                return false;
            }
            if (dist2(ax, ay, tx, ty) <= hr2) return true;
            if (eng.map.is_blocked(static_cast<int>(ax), static_cast<int>(ay))) return false;
        }
    }
    return false;
}

// Drone check matches engine order: drone hit is tested BEFORE wall block!
inline bool exact_arrow_hits_drone(const Engine& eng, double sx, double sy, double dx, double dy, int lv) {
    const auto& r = eng.rules;
    return exact_arrow_hits_point(eng, sx, sy, dx, dy, lv, r.drone_radius + 0.16);
}

inline bool exact_arrow_hits_player(const Engine& eng, double sx, double sy, double tx, double ty, int lv) {
    const auto& r = eng.rules;
    // Slightly tighter than 0.52 (use 0.44) so we don't fire grazing corner shots that clip walls
    double d = dist(sx, sy, tx, ty);
    double max_r = (lv >= 3) ? r.lv3_range : (lv == 2 ? r.lv2_range : r.lv1_range);
    double spd = bare_speed(r, lv);
    if (d < 0.05) return true;
    Vec2 dir = norm_vec(tx - sx, ty - sy);
    double ax = quantize(sx + dir.x * r.bow_muzzle_offset);
    double ay = quantize(sy + dir.y * r.bow_muzzle_offset);
    if (eng.map.is_blocked(static_cast<int>(ax), static_cast<int>(ay))) return false;

    double step_len = spd / static_cast<double>(r.tick_rate);
    double vx = quantize(dir.x * step_len);
    double vy = quantize(dir.y * step_len);
    double sl = std::hypot(vx, vy);
    int sub = std::max(1, static_cast<int>(std::ceil(sl / r.bow_arrow_substep_max)));
    double dist_left = std::max(0.0, max_r - r.bow_muzzle_offset);
    double hr2 = (r.player_radius + r.bow_arrow_hit_radius - 0.06) * (r.player_radius + r.bow_arrow_hit_radius - 0.06);

    for (int step = 0; step < 30; ++step) {
        for (int s = 0; s < sub; ++s) {
            ax = quantize(ax + vx / sub);
            ay = quantize(ay + vy / sub);
            dist_left -= sl / sub;
            if (ax < 0.2 || ay < 0.2 || ax >= eng.map.width - 0.2 || ay >= eng.map.height - 0.2 || dist_left <= 0.0) {
                return false;
            }
            if (eng.map.is_blocked(static_cast<int>(ax), static_cast<int>(ay))) return false;
            if (dist2(ax, ay, tx, ty) <= hr2) return true;
        }
    }
    return false;
}

// Predict moving target position using engine's exact wall-sliding movement!
inline Vec2 predict_enemy_pos(const Engine& eng, const Player& e, const EnemyIntel& tr,
                              double sx, double sy, double proj_speed) {
    if (e.stun_ticks > 0) return {e.x, e.y};
    double vx = 0.0, vy = 0.0;
    double lead_cap = 0.50;
    if (e.dash_ticks_left > 0 && (std::fabs(e.dash_vx) > 1e-6 || std::fabs(e.dash_vy) > 1e-6)) {
        // Fog scrubs dash_ticks_left to 1, average ~2 ticks left
        vx = e.dash_vx * eng.rules.tick_rate;
        vy = e.dash_vy * eng.rules.tick_rate;
        lead_cap = 0.14;
    } else if (tr.valid && (eng.tick - tr.last_seen) <= 6) {
        vx = tr.vx;
        vy = tr.vy;
        double max_spd = eng.rules.move_speed;
        if (e.carrying_battery >= 0) max_spd *= eng.rules.carry_speed_mult;
        if (e.pull_ticks > 0) max_spd *= eng.rules.pull_speed_mult;
        if (e.bow_charge > 0) max_spd *= eng.rules.bow_charge_speed_mult;
        if (e.melee_windup_left > 0) max_spd *= eng.rules.melee_move_mult;
        double sp = std::hypot(vx, vy);
        if (sp > max_spd && sp > 1e-6) {
            vx *= max_spd / sp;
            vy *= max_spd / sp;
        }
        // Enemies actively drawing bow strafe erratically at 0.55x; slight damping avoids overshooting reversals!
        if (e.bow_charge > 0 && e.carrying_battery < 0) {
            vx *= 0.78;
            vy *= 0.78;
        }
    }

    double px = e.x, py = e.y;
    for (int iter = 0; iter < 2; ++iter) {
        double d = std::max(0.0, dist(sx, sy, px, py) - eng.rules.bow_muzzle_offset);
        double t = std::clamp(d / std::max(10.0, proj_speed), 0.0, lead_cap);
        double nx = e.x, ny = e.y;
        int steps = std::max(1, static_cast<int>(std::ceil(t * eng.rules.tick_rate)));
        double dt = t / steps;
        for (int k = 0; k < steps; ++k) {
            eng.move_with_slide(nx, ny, vx * dt, vy * dt, eng.rules.player_radius);
        }
        px = nx;
        py = ny;
    }
    if (eng.has_clear_shot(sx, sy, px, py)) return {px, py};
    // Partial lead fallback if enemy is ducking near cover
    double hx = 0.5 * (e.x + px), hy = 0.5 * (e.y + py);
    if (!eng.map.is_blocked(static_cast<int>(hx), static_cast<int>(hy)) && eng.has_clear_shot(sx, sy, hx, hy)) {
        return {hx, hy};
    }
    return {e.x, e.y};
}

// ==================== Exact Arrow Threat & Wall-Aware Fire Escape ====================
struct ArrowThreat {
    bool threat = false;
    bool need_dash = false;
    Vec2 walk_dir{0.0, 0.0};
    Vec2 dash_dir{0.0, 0.0};
    int soonest_ttc = 999;
};

struct ArrowSeg {
    std::array<Vec2, 13> pts;
    int len = 0;
};

inline ArrowThreat analyze_arrows(const Engine& eng, const Player& me, double walk_spd) {
    ArrowThreat res;
    const auto& r = eng.rules;
    const double hit_r = r.player_radius + r.bow_arrow_hit_radius; // 0.52

    std::vector<ArrowSeg> threats;
    for (const auto& ar : eng.arrows) {
        if (ar.team == me.team) continue;
        double sl = std::hypot(ar.vx, ar.vy);
        if (sl < 1e-6) continue;
        // Quick bounding filter
        if (dist(me.x, me.y, ar.x, ar.y) > std::min(ar.dist_left + 1.5, 16.5)) continue;

        ArrowSeg seg;
        seg.pts[0] = {ar.x, ar.y};
        seg.len = 1;
        double ax = ar.x, ay = ar.y, dl = ar.dist_left;
        int sub = std::max(1, static_cast<int>(std::ceil(sl / r.bow_arrow_substep_max)));
        bool hits_near = false;
        int closest_t = 999;
        double closest_d = 1e9;

        for (int t = 1; t <= 12; ++t) {
            bool dead = false;
            for (int s = 0; s < sub; ++s) {
                ax = quantize(ax + ar.vx / sub);
                ay = quantize(ay + ar.vy / sub);
                dl -= sl / sub;
                if (ax < 0.2 || ay < 0.2 || ax >= eng.map.width - 0.2 || ay >= eng.map.height - 0.2 || dl <= 0.0) {
                    dead = true; break;
                }
                if (!ar.is_dragon && eng.map.is_blocked(static_cast<int>(ax), static_cast<int>(ay))) {
                    dead = true; break;
                }
                double d = dist(me.x, me.y, ax, ay);
                if (d < closest_d) { closest_d = d; closest_t = t; }
            }
            if (dead) break;
            seg.pts[seg.len++] = {ax, ay};
        }
        if (closest_d <= hit_r + 0.45 && closest_t <= 10) {
            hits_near = true;
            if (closest_t < res.soonest_ttc) res.soonest_ttc = closest_t;
        }
        if (hits_near) threats.push_back(seg);
    }

    if (threats.empty()) return res;
    res.threat = true;

    // Evaluate 16 candidate directions for walking vs dashing
    static const double DIRS[16][2] = {
        {1,0},{-1,0},{0,1},{0,-1},
        {0.7071,0.7071},{-0.7071,0.7071},{0.7071,-0.7071},{-0.7071,-0.7071},
        {0.9239,0.3827},{0.3827,0.9239},{-0.3827,0.9239},{-0.9239,0.3827},
        {-0.9239,-0.3827},{-0.3827,-0.9239},{0.3827,-0.9239},{0.9239,-0.3827}
    };
    const double dt = 1.0 / static_cast<double>(r.tick_rate);

    auto eval_path = [&](double dx_step, double dy_step, int move_ticks) -> double {
        double px = me.x, py = me.y;
        double min_clear = 1e9;
        double fire_pen = 0.0;
        for (int t = 1; t <= 8; ++t) {
            if (t <= move_ticks) {
                eng.move_with_slide(px, py, dx_step, dy_step, r.player_radius);
            }
            for (const auto& seg : threats) {
                if (t < seg.len) {
                    // Check segment from pts[t-1] to pts[t]
                    Vec2 a0 = seg.pts[t - 1], a1 = seg.pts[t];
                    double ux = a1.x - a0.x, uy = a1.y - a0.y;
                    double l2 = ux * ux + uy * uy;
                    double proj = (l2 > 1e-9) ? std::clamp(((px - a0.x) * ux + (py - a0.y) * uy) / l2, 0.0, 1.0) : 0.0;
                    double d = dist(px, py, a0.x + ux * proj, a0.y + uy * proj);
                    if (d < min_clear) min_clear = d;
                }
            }
            if (t == 4) {
                for (const auto& fp : eng.fire_pools) {
                    if (dist(px, py, fp.x, fp.y) <= fp.radius + r.player_radius + 0.15 &&
                        eng.has_clear_shot(px, py, fp.x, fp.y)) {
                        fire_pen += 0.35;
                    }
                }
            }
        }
        return min_clear - fire_pen;
    };

    double best_walk = -1e9;
    Vec2 best_wd{0.0, 0.0};
    double best_dash = -1e9;
    Vec2 best_dd{0.0, 0.0};
    double dash_step = r.dash_dist / static_cast<double>(r.dash_ticks);

    for (const auto& d : DIRS) {
        double ws = eval_path(d[0] * walk_spd * dt, d[1] * walk_spd * dt, 6);
        if (ws > best_walk) { best_walk = ws; best_wd = {d[0], d[1]}; }
        double ds = eval_path(d[0] * dash_step, d[1] * dash_step, r.dash_ticks);
        if (ds > best_dash) { best_dash = ds; best_dd = {d[0], d[1]}; }
    }
    res.walk_dir = norm_vec(best_wd.x, best_wd.y);
    res.dash_dir = norm_vec(best_dd.x, best_dd.y);
    // Need dash only if walking leaves us inside dangerous hit margin!
    res.need_dash = (best_walk < hit_r + 0.24) && (best_dash > best_walk + 0.18);
    return res;
}

// Wall-aware fire escape (fixes starter.hpp bug that panicked behind walls!)
inline Vec2 wall_aware_fire_escape(const Engine& eng, const Player& me) {
    const auto& r = eng.rules;
    double ex = 0.0, ey = 0.0;
    bool hazard = false;
    for (const auto& fp : eng.fire_pools) {
        double d = dist(me.x, me.y, fp.x, fp.y);
        if (d <= fp.radius + r.player_radius + 0.35 && eng.has_clear_shot(me.x, me.y, fp.x, fp.y)) {
            hazard = true;
            Vec2 away = norm_vec(me.x - fp.x, me.y - fp.y);
            if (away.x == 0.0 && away.y == 0.0) away = {1.0, 0.0};
            double w = (fp.radius + r.player_radius + 0.6 - d);
            ex += away.x * w;
            ey += away.y * w;
        }
    }
    // Also proactively step out of incoming Molotov landing zones in final 6 ticks!
    for (const auto& mf : eng.molotovs) {
        if (mf.total_ticks - mf.elapsed > 7) continue;
        double d = dist(me.x, me.y, mf.tx, mf.ty);
        if (d <= r.molotov_radius + r.player_radius + 0.2 && eng.has_clear_shot(me.x, me.y, mf.tx, mf.ty)) {
            hazard = true;
            Vec2 away = norm_vec(me.x - mf.tx, me.y - mf.ty);
            if (away.x == 0.0 && away.y == 0.0) away = {1.0, 0.0};
            ex += away.x * 1.2;
            ey += away.y * 1.2;
        }
    }
    if (!hazard) return {0.0, 0.0};
    Vec2 dir = norm_vec(ex, ey);
    double step = r.move_speed / r.tick_rate;
    auto can_move = [&](Vec2 d) {
        double nx = me.x, ny = me.y;
        eng.move_with_slide(nx, ny, d.x * step * 3.0, d.y * step * 3.0, r.player_radius);
        return dist(me.x, me.y, nx, ny) > step * 1.2;
    };
    if (can_move(dir)) return dir;
    const double C45 = 0.70710678;
    const Vec2 turns[6] = {{C45, C45}, {C45, -C45}, {0, 1}, {0, -1}, {-C45, C45}, {-C45, -C45}};
    for (const auto& t : turns) {
        Vec2 d = norm_vec(dir.x * t.x - dir.y * t.y, dir.x * t.y + dir.y * t.x);
        if (can_move(d)) return d;
    }
    return dir;
}

inline bool point_in_active_fire(const Engine& eng, double x, double y) {
    for (const auto& fp : eng.fire_pools) {
        if (dist(x, y, fp.x, fp.y) <= fp.radius + eng.rules.player_radius + 0.15 &&
            eng.has_clear_shot(x, y, fp.x, fp.y)) {
            return true;
        }
    }
    return false;
}

// ==================== Wall-Shielded Captain Drone AI (Slot 0) ====================
inline Vec2 find_shielded_drone_perch(const Engine& eng, int team, const Drone& dr, Vec2 watch) {
    const int w = eng.map.width, h = eng.map.height;
    int cx0 = std::clamp(static_cast<int>(watch.x), 2, w - 3);
    int cy0 = std::clamp(static_cast<int>(watch.y), 2, h - 3);

    // Collect visible enemies to avoid clear-shot exposure
    std::vector<Vec2> vis_enemies;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (e.alive && e.team != team && eng.can_team_see_player(team, i)) {
            vis_enemies.push_back({e.x, e.y});
        }
    }

    Vec2 best = watch;
    double best_score = -1e9;
    for (int dy = -6; dy <= 6; ++dy) {
        for (int dx = -6; dx <= 6; ++dx) {
            int nx = cx0 + dx, ny = cy0 + dy;
            if (nx < 1 || ny < 1 || nx >= w - 1 || ny >= h - 1) continue;
            if (eng.map.is_blocked(nx, ny)) continue; // MUST be open floor -> wall_hover_ticks == 0!
            double px = nx + 0.5, py = ny + 0.5;
            double dw = dist(px, py, watch.x, watch.y);
            if (dw > 6.6) continue; // Keep target comfortably inside 7.5 vision radius

            double sc = 0.0;
            // Huge bonus if solid wall hides drone from watch point, or glass blocks arrows from watch point!
            bool los_watch = eng.has_los(px, py, watch.x, watch.y);
            bool shot_watch = eng.has_clear_shot(px, py, watch.x, watch.y);
            if (!los_watch) sc += 55.0;
            else if (!shot_watch) sc += 32.0;

            // Huge penalty for each visible enemy with clear shot onto this perch (doubled when drone HP <= 40!)
            const double low_hp_mult = (dr.hp <= 40.0) ? 1.8 : 1.0;
            int exposed = 0;
            for (const auto& ep : vis_enemies) {
                double de = dist(px, py, ep.x, ep.y);
                if (de <= 15.6 && eng.has_clear_shot(ep.x, ep.y, px, py)) {
                    exposed++;
                    sc -= (de < 11.0 ? 85.0 : 55.0) * low_hp_mult;
                }
            }
            if (exposed == 0) sc += 45.0;

            // Prefer staying near ideal watch radius ~4.4, close to current drone pos, and gently biased toward our cart side!
            sc -= std::fabs(dw - 4.4) * 3.0;
            sc -= dist(px, py, dr.x, dr.y) * 1.4;
            sc -= dist(px, py, eng.carts[team].x, eng.carts[team].y) * 0.25;

            if (sc > best_score) {
                best_score = sc;
                best = {px, py};
            }
        }
    }
    return best;
}

// Find the safest blind-spot coordinate within steal interact radius around an enemy cart or charger.
inline Vec2 find_steal_cover_spot(const Engine& eng, int team, const Player& me,
                                  double cx, double cy, double interact_r, Vec2 enemy_base) {
    const double rad = std::max(0.6, interact_r - 0.22);
    Vec2 best = snap_to_open(eng, cx, cy);
    double best_sc = -1e9;
    for (int k = 0; k < 12; ++k) {
        double ang = (2.0 * 3.14159265358979323846 * k) / 12.0;
        double px = cx + std::cos(ang) * rad;
        double py = cy + std::sin(ang) * rad;
        if (px < 1.2 || py < 1.2 || px > eng.map.width - 1.2 || py > eng.map.height - 1.2) continue;
        if (eng.circle_hits_wall(px, py, eng.rules.player_radius + 0.02)) continue;
        if (dist(px, py, cx, cy) > interact_r - 0.05) continue;
        double sc = -dist(px, py, me.x, me.y) * 1.2;
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (e.alive && e.team != team && eng.can_team_see_player(team, i) &&
                dist(px, py, e.x, e.y) <= 15.5 && eng.has_clear_shot(e.x, e.y, px, py)) {
                sc -= 55.0;
            }
        }
        if (!eng.has_clear_shot(px, py, enemy_base.x, enemy_base.y)) sc += 25.0;
        if (!eng.has_los(px, py, enemy_base.x, enemy_base.y)) sc += 10.0;
        if (point_in_active_fire(eng, px, py)) sc -= 12.0;
        if (sc > best_sc) { best_sc = sc; best = {px, py}; }
    }
    return best;
}

inline int control_captain_drone(const Engine& eng, const BotState& st, int team,
                                 const std::array<MemberWord, 4>& mates,
                                 int macro_mode, int lead_team, int pref_ch,
                                 bool enemy_at_cart, Vec2 cart_threat_pos,
                                 Action& a) {
    const auto& dr = eng.drones[team];
    const auto& r = eng.rules;
    const auto& my_cart = eng.carts[team];

    // Deploy at tick 0 or immediately when cooldown expires (dr.cd decrements before check!)
    if (!dr.active) {
        if (dr.cd <= 4) a.drone_deploy = true;
        return 0;
    }

    // 1. Emergency Wall-Hover Guard: NEVER let wall_hover_ticks reach > 10!
    if (dr.wall_hover_ticks >= 5) {
        Vec2 esc = snap_to_open(eng, dr.x, dr.y);
        Vec2 mv = norm_vec(esc.x - dr.x, esc.y - dr.y);
        a.drone_mx = mv.x;
        a.drone_my = mv.y;
        return 2;
    }

    // 2. Emergency Arrow Dodge for Drone (ONLY dodge arrows that aren't blocked by a wall!)
    for (const auto& ar : eng.arrows) {
        if (ar.team == team) continue;
        double sl = std::hypot(ar.vx, ar.vy);
        if (sl < 1e-6) continue;
        double d0 = dist(dr.x, dr.y, ar.x, ar.y);
        if (d0 > std::min(ar.dist_left + 1.0, 14.0)) continue;
        double ux = ar.vx / sl, uy = ar.vy / sl;
        double rx = dr.x - ar.x, ry = dr.y - ar.y;
        double along = rx * ux + ry * uy;
        if (along < -0.3 || along > ar.dist_left + 0.6) continue;
        double perp = rx * (-uy) + ry * ux;
        if (std::fabs(perp) < r.drone_radius + 0.95) {
            // Skip arrows blocked by a wall BEFORE reaching the drone!
            if (d0 > 1.2 && !eng.has_clear_shot(ar.x, ar.y, dr.x - ux * 0.45, dr.y - uy * 0.45)) continue;
            double side = (perp >= 0.0) ? 1.0 : -1.0;
            double sx = -uy * side, sy = ux * side;
            a.drone_mx = sx;
            a.drone_my = sy;
            return 7;
        }
    }

    // 3. Choose Strategic Watch Target
    int dmode = 1;
    Vec2 watch = eng.map.center_battery;
    bool picked = false;

    // Opening rush: straight to center battery #3 so Slot 1/2 get vision by tick ~64!
    bool center_untouched = (eng.batteries[3].loc == BatLoc::Ground &&
                             dist2(eng.batteries[3].x, eng.batteries[3].y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.04);
    if (eng.tick < 120 && center_untouched) {
        watch = eng.map.center_battery;
        dmode = 1;
        picked = true;
    }

    // Priority 1: Endgame lockdown or immediate threat near our own cart!
    if (!picked && (enemy_at_cart || macro_mode == MM_ENDGAME_LOCK || macro_mode == MM_DEFEND_CART)) {
        if (enemy_at_cart) {
            watch = cart_threat_pos;
        } else {
            Vec2 fwd = norm_vec(eng.map.center_battery.x - my_cart.x, eng.map.center_battery.y - my_cart.y);
            watch = {my_cart.x + fwd.x * 3.8, my_cart.y + fwd.y * 3.8};
        }
        dmode = 2;
        picked = true;
    }

    // Priority 2: Teammate actively requesting escort OR wounded high-value carrier!
    if (!picked) {
        int best_esc = -1;
        double best_esc_sc = -1e9;
        for (int s = 1; s < 4; ++s) {
            int mpid = team * 4 + s;
            const auto& al = eng.players[mpid];
            if (!al.alive) continue;
            bool req = (mates[s].valid && mates[s].need_escort);
            bool wounded_carry = (al.carrying_battery >= 0 && eng.batteries[al.carrying_battery].charge >= 35.0 &&
                                  al.hp <= 78.0 && dist(al.x, al.y, my_cart.x, my_cart.y) <= 28.0);
            if (!req && !wounded_carry) continue;
            double sc = (req ? 120.0 : 80.0) + (al.carrying_battery >= 0 ? 35.0 : 0.0) + (100.0 - al.hp) * 0.6;
            if (sc > best_esc_sc) { best_esc_sc = sc; best_esc = s; }
        }
        if (best_esc > 0) {
            const auto& al = eng.players[team * 4 + best_esc];
            if (mates[best_esc].valid && mates[best_esc].has_alert) {
                watch = {0.5 * (al.x + mates[best_esc].alert_pos.x), 0.5 * (al.y + mates[best_esc].alert_pos.y)};
            } else {
                Vec2 tail = norm_vec(eng.map.center_battery.x - al.x, eng.map.center_battery.y - al.y);
                watch = {al.x + tail.x * 3.8, al.y + tail.y * 3.8};
            }
            dmode = 7;
            picked = true;
        }
    }

    // Priority 3: Anti-leader emergency — if an enemy cart >= 65% with battery is ahead of us, light up their cart!
    if (!picked && lead_team >= 0 && lead_team < 3 && eng.carts[lead_team].battery_id >= 0 &&
        eng.carts[lead_team].progress >= 65.0 && eng.carts[lead_team].progress > my_cart.progress + 1.5) {
        watch = {eng.carts[lead_team].x, eng.carts[lead_team].y};
        dmode = 6;
        picked = true;
    }

    // Priority 3: Guard OUR OWN active charging battery when protection is low / charge >= 35%!
    // Losing our charging battery is a massive 54% progress swing — give our team early warning!
    if (!picked) {
        for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
            const auto& ch = eng.chargers[i];
            if (ch.battery_id >= 0 && ch.last_team == team) {
                const auto& b = eng.batteries[ch.battery_id];
                if (ch.protect_ticks <= 22 && b.charge >= 35.0) {
                    // Check if any teammate is already right next to this charger (< 6.5 tiles)
                    bool ally_watching = false;
                    for (int s = 0; s < 4; ++s) {
                        const auto& al = eng.players[team * 4 + s];
                        if (al.alive && dist(al.x, al.y, ch.x, ch.y) <= 6.5 && eng.has_los(al.x, al.y, ch.x, ch.y)) {
                            ally_watching = true;
                            break;
                        }
                    }
                    if (!ally_watching || b.charge >= 65.0) {
                        watch = {ch.x, ch.y};
                        dmode = 3 + std::clamp(i, 0, 2);
                        picked = true;
                        break;
                    }
                }
            }
        }
    }

    // Priority 4: Track an enemy carrying a battery (public owner_id + visible or sound pos)!
    if (!picked) {
        double best_cscore = -1e9;
        Vec2 best_cpos{0.0, 0.0};
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (!e.alive || e.team == team || e.carrying_battery < 0) continue;
            Vec2 pos{0.0, 0.0};
            bool has_pos = false;
            if (eng.can_team_see_player(team, i)) { pos = {e.x, e.y}; has_pos = true; }
            else if (eng.tick - st.enemies[i].last_sound <= 45) { pos = {st.enemies[i].sound_x, st.enemies[i].sound_y}; has_pos = true; }
            else if (eng.tick - st.enemies[i].last_seen <= 50) { pos = {st.enemies[i].x, st.enemies[i].y}; has_pos = true; }
            if (has_pos) {
                double sc = 100.0 - dist(dr.x, dr.y, pos.x, pos.y) + (e.team == lead_team ? 25.0 : 0.0);
                if (sc > best_cscore) { best_cscore = sc; best_cpos = pos; }
            }
        }
        if (best_cscore > -1e8) {
            watch = best_cpos;
            dmode = 7;
            picked = true;
        }
    }

    // Priority 5: Teammate alert_x/y callout!
    if (!picked) {
        for (int s = 1; s < 4; ++s) {
            if (mates[s].valid && mates[s].has_alert) {
                watch = mates[s].alert_pos;
                dmode = 7;
                picked = true;
                break;
            }
        }
    }

    // Priority 6: Enemy-occupied charger (especially flank or leading team charger ready/near-ready to steal)
    if (!picked) {
        int best_ch = -1;
        double best_sc = -1e9;
        for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
            const auto& ch = eng.chargers[i];
            if (ch.battery_id < 0) continue;
            const auto& b = eng.batteries[ch.battery_id];
            bool enemy_ch = (ch.last_team != team);
            double sc = 0.0;
            if (enemy_ch) {
                sc = 65.0 + b.charge * 0.45 - dist(dr.x, dr.y, ch.x, ch.y) * 1.1;
                if (ch.last_team == lead_team) sc += 22.0;
                if (i == st.flank_ch[0] || i == st.flank_ch[1]) sc += 18.0; // Prioritize our flank chargers!
                if (ch.protect_ticks <= 20) sc += 15.0;
            } else {
                sc = 45.0 + b.charge * 0.35 - dist(dr.x, dr.y, ch.x, ch.y) * 1.0;
            }
            if (sc > best_sc) { best_sc = sc; best_ch = i; }
        }
        if (best_ch >= 0) {
            watch = {eng.chargers[best_ch].x, eng.chargers[best_ch].y};
            dmode = 3 + std::clamp(best_ch, 0, 2);
            picked = true;
        }
    }

    // Priority 6: Patrol leading enemy cart & flank chargers
    if (!picked) {
        int phase = (eng.tick / 75) % 3;
        if (phase == 0 && lead_team >= 0 && lead_team < 3) {
            watch = {eng.carts[lead_team].x, eng.carts[lead_team].y};
            dmode = 6;
        } else if (phase == 1) {
            int c = (pref_ch >= 0 && pref_ch < static_cast<int>(eng.chargers.size())) ? pref_ch : st.flank_ch[0];
            watch = {eng.chargers[c].x, eng.chargers[c].y};
            dmode = 3 + std::clamp(c, 0, 2);
        } else {
            int c = (pref_ch == st.flank_ch[0]) ? st.flank_ch[1] : st.flank_ch[0];
            watch = {eng.chargers[c].x, eng.chargers[c].y};
            dmode = 3 + std::clamp(c, 0, 2);
        }
    }

    // Pick wall-shielded safe floor perch around `watch`!
    Vec2 perch = (eng.tick < 95 && dmode == 1)
                     ? watch // Rush straight to center opening!
                     : find_shielded_drone_perch(eng, team, dr, watch);

    // If low HP and currently exposed to a visible enemy, move extra conservatively toward shielded perch
    double d_perch = dist(dr.x, dr.y, perch.x, perch.y);
    if (d_perch > 0.35) {
        Vec2 mv = norm_vec(perch.x - dr.x, perch.y - dr.y);
        a.drone_mx = mv.x;
        a.drone_my = mv.y;
    } else {
        a.drone_mx = 0.0;
        a.drone_my = 0.0;
    }
    return dmode;
}

// ==================== Main Decision Function ====================
inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    static BotState st;

    Action a;
    const auto& me = eng.players[my_pid];
    const auto& r = eng.rules;
    const int team = me.team;
    const auto& my_cart = eng.carts[team];
    const int n_ch = static_cast<int>(eng.chargers.size());

    st.update(eng, team);

    // Read current TeamBoard state
    CaptainWord cap_word = unpack_captain(board.get(0), team);
    std::array<MemberWord, 4> mate_words{};
    for (int s = 1; s < 4; ++s) {
        mate_words[s] = unpack_member(board.get(s), eng.map);
    }

    // ==================== Strategic Situation Analysis ====================
    double my_cart_charge = (my_cart.battery_id >= 0) ? eng.batteries[my_cart.battery_id].charge : 0.0;
    bool cart_has_power = (my_cart.battery_id >= 0 && my_cart_charge > 1.0);
    bool cart_depleted = (my_cart.battery_id >= 0 && my_cart_charge <= 1.0);
    double needed_charge_to_win = std::max(0.0, (100.0 - my_cart.progress) / 0.3);
    Vec2 cart_dep_pos = eng.map.cart_pos(my_cart.map_slot, std::min(100.0, my_cart.progress + my_cart_charge * 0.3));
    Vec2 cart_dep_open = snap_to_open(eng, cart_dep_pos.x, cart_dep_pos.y);

    // Detect leading enemy team (heavily weight carts currently powered so we suppress real finish threats!)
    int lead_team = 3;
    double best_lead_sc = -1e9;
    for (int et = 0; et < 3; ++et) {
        if (et == team) continue;
        double sc = eng.carts[et].progress + (eng.carts[et].battery_id >= 0 ? 12.0 : 0.0)
                  + eng.team_battery_count(et) * 2.5;
        if (sc > best_lead_sc) { best_lead_sc = sc; lead_team = et; }
    }

    // Detect staged spare battery on ground near our cart / predicted depletion point (uses memory if Hidden in fog!)
    int staged_bat_id = -1;
    Vec2 staged_bat_pos{0.0, 0.0};
    for (const auto& b : eng.batteries) {
        if (b.loc != BatLoc::Ground || b.charge < 80.0) continue;
        if (!eng.can_team_see(team, b.x, b.y)) continue;
        if (dist(b.x, b.y, my_cart.x, my_cart.y) <= 4.8 || dist(b.x, b.y, cart_dep_pos.x, cart_dep_pos.y) <= 3.8) {
            staged_bat_id = b.id;
            staged_bat_pos = {b.x, b.y};
            break;
        }
    }
    if (staged_bat_id < 0 && st.staged_mem.valid) {
        staged_bat_id = st.staged_mem.bid;
        staged_bat_pos = {st.staged_mem.x, st.staged_mem.y};
    }

    // Detect threats near our cart & near our chargers
    bool enemy_near_cart = false;
    bool enemy_stealing_cart = false;
    Vec2 cart_threat_pos{my_cart.x, my_cart.y};
    double closest_cart_ed = 1e9;
    bool enemy_near_our_ch = false;

    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team) continue;
        if (!eng.can_team_see_player(team, i)) continue;
        double dc = dist(e.x, e.y, my_cart.x, my_cart.y);
        // Only treat as true cart threat when cart has a battery (or staged bat) and enemy is within 5.5 tiles (or actively stealing)!
        if (e.pull_target_cart == team || ((my_cart.battery_id >= 0 || staged_bat_id >= 0) && dc <= 6.0)) {
            enemy_near_cart = true;
            if (e.pull_target_cart == team) enemy_stealing_cart = true;
            if (dc < closest_cart_ed) { closest_cart_ed = dc; cart_threat_pos = {e.x, e.y}; }
        }
        for (int c = 0; c < n_ch; ++c) {
            if (eng.chargers[c].battery_id >= 0 && eng.chargers[c].last_team == team) {
                if (dist(e.x, e.y, eng.chargers[c].x, eng.chargers[c].y) <= 7.5 || e.pull_target_charger == c) {
                    enemy_near_our_ch = true;
                }
            }
        }
    }
    // Also check enemy sounds very close to our powered cart
    if (!enemy_near_cart && my_cart.battery_id >= 0) {
        for (const auto& sr : eng.sounds) {
            if (sr.team == team || sr.kind == "drone") continue;
            double dc = dist(sr.x, sr.y, my_cart.x, my_cart.y);
            if (dc <= 5.0) {
                enemy_near_cart = true;
                cart_threat_pos = {sr.x, sr.y};
                break;
            }
        }
    }

    // Count friendly carriers heading home
    int ally_good_carriers = 0;
    for (int s = 0; s < 4; ++s) {
        int mpid = team * 4 + s;
        if (eng.players[mpid].alive && eng.players[mpid].carrying_battery >= 0) {
            if (eng.batteries[eng.players[mpid].carrying_battery].charge >= 35.0) ally_good_carriers++;
        }
    }

    // Choose pref_charger (Slot 0 picks safest/best flank charger with strong hysteresis!)
    int pref_ch = st.pref_charger_mem;
    if (me.slot == 0) {
        int best_fc = st.flank_ch[0];
        double best_fc_sc = -1e9;
        for (int k = 0; k < 2; ++k) {
            int c = st.flank_ch[k];
            if (c < 0 || c >= n_ch) continue;
            const auto& ch = eng.chargers[c];
            double sc = 0.0;
            if (ch.battery_id >= 0 && ch.last_team == team) sc += 50.0; // Strongly stay on active friendly charger
            else if (ch.battery_id >= 0 && ch.last_team != team) sc -= 80.0; // Occupied by enemy
            else sc += 15.0; // Empty and ready

            if (c == st.pref_charger_mem) sc += 12.0; // Hysteresis prevents mid-walk flip-flopping!

            // Penalize enemies / sounds near charger
            for (int i = 0; i < 12; ++i) {
                if (eng.players[i].alive && eng.players[i].team != team && eng.can_team_see_player(team, i)) {
                    if (dist(eng.players[i].x, eng.players[i].y, ch.x, ch.y) <= 10.5) sc -= 42.0;
                }
            }
            for (const auto& sr : eng.sounds) {
                if (sr.team != team && sr.kind != "drone" && dist(sr.x, sr.y, ch.x, ch.y) <= 9.0) sc -= 14.0;
            }
            sc -= st.ch_fields.at(eng, c, my_cart.x, my_cart.y) * 1.2;
            if (k == static_cast<int>(eng.match_random & 1u)) sc += 2.0;
            if (sc > best_fc_sc) { best_fc_sc = sc; best_fc = c; }
        }
        pref_ch = best_fc;
        st.pref_charger_mem = pref_ch;
    } else if (cap_word.valid && cap_word.pref_charger < n_ch) {
        pref_ch = cap_word.pref_charger;
    }

    // Determine macro_mode (Slot 0 computes; Members read from Captain if valid)
    bool center_untouched = (eng.batteries[3].loc == BatLoc::Ground &&
                             dist2(eng.batteries[3].x, eng.batteries[3].y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.04);
    int macro_mode = MM_NORMAL;
    if (me.slot == 0 || !cap_word.valid) {
        bool have_win_charge = (my_cart.progress >= 70.0) &&
                               ((my_cart.battery_id >= 0 && my_cart_charge >= needed_charge_to_win - 3.0) || staged_bat_id >= 0);
        if (have_win_charge) {
            macro_mode = MM_ENDGAME_LOCK;
        } else if (enemy_stealing_cart || (enemy_near_cart && closest_cart_ed <= 5.0)) {
            macro_mode = MM_DEFEND_CART;
        } else if ((!cart_has_power || my_cart_charge <= 8.0) && staged_bat_id < 0 && ally_good_carriers == 0) {
            macro_mode = MM_NEED_BATTERY;
        } else if (eng.tick < 130 && center_untouched) {
            macro_mode = MM_OPENING;
        } else if (lead_team < 3 && (eng.carts[lead_team].progress >= 55.0 || eng.carts[lead_team].progress > my_cart.progress + 6.0)) {
            macro_mode = MM_PRESSURE_LEADER;
        } else {
            macro_mode = MM_NORMAL;
        }
    } else {
        macro_mode = cap_word.macro_mode;
        if (cap_word.lead_team < 3) lead_team = cap_word.lead_team;
    }

    // Compute priority focus enemy (team-wide for Slot 0, local best for all)
    int captain_focus_pid = -1;
    double best_cap_focus_sc = -1e9;
    if (me.slot == 0) {
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
            double sc = 0.0;
            if (e.pull_target_cart == team) sc += 260.0;
            if (e.pull_target_charger >= 0 && eng.chargers[e.pull_target_charger].last_team == team) sc += 200.0;
            double dc = dist(e.x, e.y, my_cart.x, my_cart.y);
            if (dc <= 9.0) sc += 140.0 - dc * 8.0;
            if (e.carrying_battery >= 0) sc += 115.0;
            if (e.hp <= 62.0) sc += 55.0;
            if (e.hp <= 28.0) sc += 40.0;
            if (e.team == lead_team) sc += 30.0;
            // Closer to any alive ally shooter is much more killable!
            double min_ally_d = 1e9;
            for (int s = 0; s < 4; ++s) {
                const auto& al = eng.players[team * 4 + s];
                if (al.alive && al.carrying_battery < 0) {
                    min_ally_d = std::min(min_ally_d, dist(al.x, al.y, e.x, e.y));
                }
            }
            if (min_ally_d <= 15.3) sc += 45.0 - min_ally_d * 2.0;
            if (sc > best_cap_focus_sc) { best_cap_focus_sc = sc; captain_focus_pid = i; }
        }
    } else if (cap_word.valid) {
        captain_focus_pid = cap_word.focus_pid;
    }

    // ==================== Captain Drone Control (Runs Even When Dead!) ====================
    int drone_mode = 0;
    if (me.slot == 0) {
        drone_mode = control_captain_drone(eng, st, team, mate_words, macro_mode, lead_team, pref_ch,
                                           enemy_near_cart, cart_threat_pos, a);
    }

    // If dead, still publish Captain TeamBoard & return drone action!
    if (!me.alive) {
        int alert_flags = (enemy_near_cart ? 1 : 0) | (staged_bat_id >= 0 ? 2 : 0) | (enemy_near_our_ch ? 4 : 0);
        if (me.slot == 0) {
            board.set(pack_captain(macro_mode, lead_team, captain_focus_pid, IN_DEAD, 7, pref_ch, false, drone_mode, alert_flags));
        } else {
            board.set(pack_member(IN_DEAD, 7, -1, false, false, false, 0, 0));
        }
        return a;
    }

    // ==================== Claimed Objects from Teammates ====================
    auto is_claimed_by_ally = [&](int intent_type, int obj_id) -> bool {
        if (me.slot != 0 && cap_word.valid && cap_word.my_intent == intent_type && cap_word.my_obj == obj_id &&
            eng.players[team * 4].alive) {
            return true;
        }
        for (int s = 1; s < 4; ++s) {
            if (s == me.slot) continue;
            if (!eng.players[team * 4 + s].alive) continue;
            if (mate_words[s].valid && mate_words[s].intent == intent_type && mate_words[s].obj == obj_id) {
                return true;
            }
        }
        return false;
    };

    bool ally_molotov_this_tick = false;
    if (me.slot != 0 && cap_word.valid && cap_word.molotov_now) ally_molotov_this_tick = true;
    for (int s = 1; s < me.slot; ++s) {
        if (mate_words[s].valid && mate_words[s].molotov_now) ally_molotov_this_tick = true;
    }

    // ==================== Exact 4-Tick Cooldown Flags ====================
    const bool fire_ready_now = (me.fire_cd <= 1);
    const bool dash_ready_now = (me.dash_cd <= 1 && me.dash_ticks_left == 0 && me.carrying_battery < 0 && !me.exhausted);
    const bool dash_ready_win = (me.dash_cd <= 3 && me.dash_ticks_left == 0 && me.carrying_battery < 0 && !me.exhausted);
    const bool melee_ready_now = (me.melee_cd <= 1 && me.dash_ticks_left == 0 && me.melee_windup_left == 0 && me.carrying_battery < 0);
    const bool molotov_ready_now = ((me.molotov_ammo > 0 || me.molotov_regen_cd == 1) && fire_ready_now &&
                                    me.dash_ticks_left == 0 && me.carrying_battery < 0 && me.melee_windup_left == 0);

    // ==================== Target Selection (Visible Enemies & Enemy Drones) ====================
    int best_enemy = -1;
    double best_enemy_sc = -1e9;
    int nearest_clear_enemy = -1;
    double nearest_clear_d = 1e9;
    bool enemy_aiming_at_me = false;
    Vec2 threat_aim_origin{0.0, 0.0};

    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
        double d = dist(me.x, me.y, e.x, e.y);

        bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
        if (clear && d < nearest_clear_d) {
            nearest_clear_d = d;
            nearest_clear_enemy = i;
        }
        if (clear && d <= 15.5 && e.charge_level(r) >= 2) {
            Vec2 to_me = norm_vec(me.x - e.x, me.y - e.y);
            double dot = to_me.x * e.aim_x + to_me.y * e.aim_y;
            if (dot >= 0.94) {
                enemy_aiming_at_me = true;
                threat_aim_origin = {e.x, e.y};
            }
        }

        double sc = 30.0 - d * 1.8;
        if (clear) sc += 22.0;
        if (e.pull_target_cart == team) sc += 90.0;
        if (e.pull_target_charger >= 0 && eng.chargers[e.pull_target_charger].last_team == team) sc += 75.0;
        if (e.pull_ticks > 0) sc += 30.0;
        if (e.carrying_battery >= 0) sc += 36.0;
        if (e.hp <= 28.0 && d <= 8.35) sc += 35.0;
        else if (e.hp <= 62.0 && d <= 11.90) sc += 25.0;
        if (dist(e.x, e.y, my_cart.x, my_cart.y) <= 8.0) sc += 35.0;
        if (i == captain_focus_pid) sc += 22.0;
        if (e.charge_level(r) >= 2 && clear) sc += 14.0;
        // Bonus if another teammate is also targeting this enemy (instant Lv2+Lv2 kill!)
        for (int s = 1; s < 4; ++s) {
            if (s != me.slot && mate_words[s].valid && mate_words[s].target_pid == i) {
                sc += 18.0;
                break;
            }
        }
        if (sc > best_enemy_sc) { best_enemy_sc = sc; best_enemy = i; }
    }

    int vis_drone = -1;
    double vis_drone_d = 1e9;
    for (int et = 0; et < 3; ++et) {
        if (et == team || !eng.drones[et].active) continue;
        double d = dist(me.x, me.y, eng.drones[et].x, eng.drones[et].y);
        if (d <= 15.2 && d < vis_drone_d && exact_arrow_hits_drone(eng, me.x, me.y, eng.drones[et].x, eng.drones[et].y, 3)) {
            vis_drone_d = d;
            vis_drone = et;
        }
    }

    // ==================== Objective & Battery Logistics ====================
    Vec2 goal = {my_cart.x, my_cart.y};
    int my_intent = IN_GUARD_CART;
    int my_obj = 7;
    bool need_escort = false;
    bool want_travel_dash = false;

    auto put_or_swap_cart = [&]() {
        if (my_cart.battery_id < 0) a.put_battery = true;
        else a.swap_battery = true;
    };

    auto enemy_within_of = [&](double x, double y, double rad) -> bool {
        double r2 = rad * rad;
        for (int i = 0; i < 12; ++i) {
            const auto& e = eng.players[i];
            if (e.alive && e.team != team && eng.can_team_see_player(team, i) && dist2(e.x, e.y, x, y) <= r2) {
                return true;
            }
        }
        return false;
    };

    // Helper: pick nearest empty FLANK charger (NEVER suicide-walk across the enemy map to far_ch!).
    auto pick_empty_charger = [&]() -> int {
        int best = -1; double bd = 1e9;
        for (int i = 0; i < n_ch; ++i) {
            if (eng.chargers[i].battery_id >= 0) continue;
            double d = st.ch_fields.at(eng, i, me.x, me.y);
            // Only use far_ch if we're already right next to it (e.g. just stole from far enemy!)
            if (i == st.far_ch && d > 11.0) continue;
            if (i == pref_ch) d -= 3.5; // Mild preference, never forces a 20-tile turnaround!
            if (d < bd) { bd = d; best = i; }
        }
        return best;
    };

    if (me.carrying_battery >= 0) {
        const auto& b = eng.batteries[me.carrying_battery];
        // Request escort if carrying & enemy is close or HP <= 65
        if (me.hp <= 65.0 || enemy_within_of(me.x, me.y, 13.0)) need_escort = true;

        // Low-HP Emergency Battery Relay Throw to healthy nearby ally!
        if (me.hp <= 38.0 && enemy_within_of(me.x, me.y, 14.0) && me.bat_debounce_cd == 0) {
            int best_mate = -1; double best_md = 4.6;
            for (int s = 0; s < 4; ++s) {
                int mpid = team * 4 + s;
                if (mpid == my_pid) continue;
                const auto& m = eng.players[mpid];
                if (m.alive && m.carrying_battery < 0 && m.hp >= 60.0) {
                    double d = dist(me.x, me.y, m.x, m.y);
                    if (d <= best_md && eng.has_clear_shot(me.x, me.y, m.x, m.y)) {
                        best_md = d;
                        best_mate = mpid;
                    }
                }
            }
            if (best_mate >= 0) {
                Vec2 to_m = norm_vec(eng.players[best_mate].x - me.x, eng.players[best_mate].y - me.y);
                a.aim_x = to_m.x;
                a.aim_y = to_m.y;
                a.throw_battery = true;
            }
        }

        // Ambush Drop-to-Fight: ONLY if critically wounded (hp <= 45) & enemy is close (<= 7.5) in clear sightline
        // (about to die anyway — drop to regain dash/bow instead of dying helplessly!)
        if (!a.throw_battery && me.bat_debounce_cd == 0 && me.hp <= 45.0 && best_enemy >= 0) {
            const auto& ae = eng.players[best_enemy];
            double aed = dist(me.x, me.y, ae.x, ae.y);
            bool near_delivery = (dist(me.x, me.y, my_cart.x, my_cart.y) <= 2.8);
            for (int ci = 0; ci < n_ch; ++ci) {
                if (eng.chargers[ci].battery_id < 0 && dist(me.x, me.y, eng.chargers[ci].x, eng.chargers[ci].y) <= 2.8) {
                    near_delivery = true;
                }
            }
            if (!near_delivery && aed <= 7.5 && eng.has_clear_shot(me.x, me.y, ae.x, ae.y)) {
                a.drop_battery = true;
            }
        }

        // Unified Second-Half Staging Hysteresis (35% / 32% / 28% / 26% — zero free 0-tick ground steals by elite raiders!)
        bool cart_empty = (my_cart.battery_id < 0);
        bool cart_swap_now = cart_empty || my_cart_charge <= 32.0;
        bool cart_stage_ok = !cart_empty && my_cart_charge > 35.0;

        if (b.charge >= 80.0 && cart_stage_ok) {
            // Stage only right next to our cart (<=2.5t) when >35% and ZERO enemies within 10 tiles!
            Vec2 to_base = norm_vec(eng.map.bases[my_cart.map_slot].x - my_cart.x, eng.map.bases[my_cart.map_slot].y - my_cart.y);
            Vec2 safe_stage = snap_to_open(eng, my_cart.x + to_base.x * 1.3, my_cart.y + to_base.y * 1.3);
            goal = safe_stage;
            my_intent = IN_DELIVER_CART;
            my_obj = b.id;
            double d_cart = dist(me.x, me.y, my_cart.x, my_cart.y);
            if (!enemy_within_of(my_cart.x, my_cart.y, 10.0) && !enemy_within_of(me.x, me.y, 10.0)) {
                if (d_cart <= 2.4 && me.bat_debounce_cd == 0) {
                    a.drop_battery = true;
                }
            } else {
                // Enemy near cart! Stay close & swap immediately if <= 36% or wounded!
                goal = {my_cart.x, my_cart.y};
                if ((my_cart_charge <= 36.0 || me.hp <= 50.0) && d_cart <= r.cart_interact_r) {
                    put_or_swap_cart();
                }
            }
        } else if (b.charge >= 35.0 && (cart_swap_now || (b.charge >= 80.0 && my_cart_charge <= 35.0))) {
            // Deliver / swap directly onto our cart (puts 16t steal protection on it & immediately starts recharging old bat!)
            goal = {my_cart.x, my_cart.y};
            my_intent = IN_DELIVER_CART;
            my_obj = b.id;
            if (dist(me.x, me.y, my_cart.x, my_cart.y) <= r.cart_interact_r) {
                put_or_swap_cart();
            }
        } else if (b.charge < 85.0) {
            // Take low/drained battery to safest empty flank charger!
            int ci = pick_empty_charger();
            if (ci >= 0) {
                goal = {eng.chargers[ci].x, eng.chargers[ci].y};
                my_intent = IN_USE_CHARGER;
                my_obj = ci;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.station_r && b.charge < r.bat_max - 1.0) {
                    a.put_battery = true;
                }
            } else if (b.charge > 5.0 && (cart_empty || my_cart_charge + 15.0 < b.charge)) {
                goal = {my_cart.x, my_cart.y};
                my_intent = IN_DELIVER_CART;
                my_obj = b.id;
                if (dist(me.x, me.y, my_cart.x, my_cart.y) <= r.cart_interact_r) put_or_swap_cart();
            } else {
                goal = {my_cart.x, my_cart.y};
                my_intent = IN_DELIVER_CART;
            }
        } else {
            goal = {my_cart.x, my_cart.y};
            my_intent = IN_DELIVER_CART;
            my_obj = b.id;
            if ((cart_empty || my_cart_charge <= 32.0) && dist(me.x, me.y, my_cart.x, my_cart.y) <= r.cart_interact_r) {
                put_or_swap_cart();
            }
        }
        if (need_escort) my_intent = IN_NEED_ESCORT;
    } else {
        // ==================== Empty-Handed Role & Objective Logic ====================
        // Dual-steal guard helpers (Carbon #24): NEVER double-channel on the same cart/charger as a teammate!
        auto ally_pulling_cart = [&](int et) -> bool {
            for (int s = 0; s < 4; ++s) {
                if (s == me.slot) continue;
                const auto& al = eng.players[team * 4 + s];
                if (al.alive && al.pull_ticks > 0 && al.pull_target_cart == et) return true;
            }
            return false;
        };
        auto ally_pulling_charger = [&](int ci) -> bool {
            for (int s = 0; s < 4; ++s) {
                if (s == me.slot) continue;
                const auto& al = eng.players[team * 4 + s];
                if (al.alive && al.pull_ticks > 0 && al.pull_target_charger == ci) return true;
            }
            return false;
        };

        // Find visible non-staged ground batteries
        int best_ground = -1;
        double best_gd = 1e9;
        for (const auto& b : eng.batteries) {
            bool untouched_3 = (b.id == 3 && center_untouched);
            if (b.loc != BatLoc::Ground) continue;
            if (!untouched_3 && !eng.can_team_see(team, b.x, b.y)) continue;

            // STAGED BATTERY HYSTERESIS: do NOT re-pick staged >=80% spare battery while cart > 28% & 10t safe!
            if (b.id == staged_bat_id && cart_has_power && my_cart_charge > 28.0 && !enemy_within_of(b.x, b.y, 10.0)) {
                continue;
            }
            if (is_claimed_by_ally(IN_TAKE_GROUND_BAT, b.id) && dist(me.x, me.y, b.x, b.y) > 3.0) {
                continue;
            }
            double d = nav.path_dist(me.x, me.y, b.x, b.y);
            if (d < best_gd) { best_gd = d; best_ground = b.id; }
        }

        // Find chargers with batteries ready to take/steal
        int ready_ch = -1;
        double best_ch_sc = 1e9;
        for (int i = 0; i < n_ch; ++i) {
            const auto& ch = eng.chargers[i];
            if (ch.battery_id < 0) continue;
            if (is_claimed_by_ally(IN_USE_CHARGER, i)) continue;
            const auto& b = eng.batteries[ch.battery_id];
            bool enemy_ch = (ch.last_team != team);
            double thresh = enemy_ch ? 30.0 : (cart_has_power ? 90.0 : 50.0);
            if (b.charge >= thresh) {
                double sc = st.ch_fields.at(eng, i, me.x, me.y) - (enemy_ch ? 8.0 : 0.0);
                if (enemy_ch && ch.protect_ticks > 24) sc += 12.0;
                if (sc < best_ch_sc) { best_ch_sc = sc; ready_ch = i; }
            }
        }

        // Check if staged battery needs picking up NOW (cart <= 26% or empty or enemy within 10 tiles!)
        bool need_pick_staged = (staged_bat_id >= 0) &&
                                (!cart_has_power || my_cart_charge <= 26.0 ||
                                 enemy_within_of(staged_bat_pos.x, staged_bat_pos.y, 10.0));

        // Slot-specialized priorities (Slot 0 = High-Tempo Playmaker Captain + Drone; Slots 1/2/3 for --teammates self)
        bool is_slot0 = (me.slot == 0);
        bool is_slot1 = (me.slot == 1);
        bool is_slot2 = (me.slot == 2);
        bool is_slot3 = (me.slot == 3);

        // Emergency: pick up staged battery right next to our cart for zero-downtime swap!
        if (need_pick_staged && (is_slot0 || is_slot3 || dist(me.x, me.y, staged_bat_pos.x, staged_bat_pos.y) <= 5.5) &&
            !is_claimed_by_ally(IN_TAKE_GROUND_BAT, staged_bat_id)) {
            goal = staged_bat_pos;
            my_intent = IN_TAKE_GROUND_BAT;
            my_obj = staged_bat_id;
            if (dist(me.x, me.y, staged_bat_pos.x, staged_bat_pos.y) <= r.bat_pickup_r) a.pick_battery = staged_bat_id;
        }
        // Take dead 0% battery off our cart to recharge (if an empty charger exists & no staged swap pending)
        else if (cart_depleted && staged_bat_id < 0 && pick_empty_charger() >= 0 &&
                 (is_slot3 || (is_slot0 && dist(me.x, me.y, my_cart.x, my_cart.y) <= 7.0 && !eng.players[team * 4 + 3].alive))) {
            goal = {my_cart.x, my_cart.y};
            my_intent = IN_DELIVER_CART;
            my_obj = my_cart.battery_id;
            if (dist(me.x, me.y, my_cart.x, my_cart.y) <= r.cart_interact_r) a.pick_battery = my_cart.battery_id;
        }
        // Slot 0 High-Tempo Captain Playmaker + Raider + Drone Commander!
        else if (is_slot0) {
            const int our_bat_count = eng.team_battery_count(team);
            int our_ch = -1;
            int enemy_ch_target = -1;
            double best_ech_sc = -1e9;
            for (int i = 0; i < n_ch; ++i) {
                const auto& ch = eng.chargers[i];
                if (ch.battery_id < 0) continue;
                if (ch.last_team == team) {
                    our_ch = i;
                } else {
                    const auto& cb = eng.batteries[ch.battery_id];
                    double cd = st.ch_fields.at(eng, i, me.x, me.y);
                    bool is_flank = (i == st.flank_ch[0] || i == st.flank_ch[1]);
                    if ((is_flank || our_bat_count <= 1 || cd <= 16.0) &&
                        cb.charge >= 28.0 && ch.protect_ticks <= 28 && !is_claimed_by_ally(IN_USE_CHARGER, i)) {
                        double sc = cb.charge * 0.6 - cd * 2.2 + (is_flank ? 18.0 : 0.0) + (ch.last_team == lead_team ? 15.0 : 0.0);
                        if (sc > best_ech_sc) { best_ech_sc = sc; enemy_ch_target = i; }
                    }
                }
            }
            bool ally_guarding_our_ch = false;
            if (our_ch >= 0) {
                for (int s = 1; s < 4; ++s) {
                    const auto& al = eng.players[team * 4 + s];
                    if (al.alive && dist(al.x, al.y, eng.chargers[our_ch].x, eng.chargers[our_ch].y) <= 8.0) {
                        ally_guarding_our_ch = true;
                        break;
                    }
                }
            }

            if (enemy_stealing_cart || (enemy_near_cart && macro_mode == MM_DEFEND_CART) || macro_mode == MM_ENDGAME_LOCK) {
                if (enemy_near_cart) {
                    Vec2 to_t = norm_vec(cart_threat_pos.x - my_cart.x, cart_threat_pos.y - my_cart.y);
                    goal = snap_to_open(eng, my_cart.x + to_t.x * 3.5, my_cart.y + to_t.y * 3.5);
                } else {
                    Vec2 fwd = norm_vec(eng.map.center_battery.x - my_cart.x, eng.map.center_battery.y - my_cart.y);
                    goal = snap_to_open(eng, my_cart.x + fwd.x * 4.5, my_cart.y + fwd.y * 4.5);
                }
                my_intent = IN_GUARD_CART;
            } else if (eng.tick < 125 && center_untouched) {
                // Opening: double-dash (t=0, t=24) down main spoke to 11.2 tiles from center for t=76 Lv3 overwatch on #3!
                Vec2 to_b = norm_vec(my_cart.x - eng.map.center_battery.x, my_cart.y - eng.map.center_battery.y);
                goal = snap_to_open(eng, eng.map.center_battery.x + to_b.x * 11.2, eng.map.center_battery.y + to_b.y * 11.2);
                my_intent = IN_FIGHT_ESCORT;
                if ((eng.tick == 0 || eng.tick == 24) && dist(me.x, me.y, goal.x, goal.y) > 4.5 && dash_ready_now && me.stamina >= 60.0) {
                    want_travel_dash = true;
                }
            } else if (best_ground >= 0 && (best_gd <= 10.5 || ((macro_mode == MM_NEED_BATTERY || our_bat_count <= 1) && best_gd <= 20.0)) &&
                       !(me.hp <= 45.0 && nearest_clear_enemy >= 0 && nearest_clear_d <= 7.0)) {
                const auto& gb = eng.batteries[best_ground];
                goal = {gb.x, gb.y};
                my_intent = IN_TAKE_GROUND_BAT;
                my_obj = best_ground;
                if (dist(me.x, me.y, gb.x, gb.y) <= r.bat_pickup_r) a.pick_battery = best_ground;
            } else if (our_ch >= 0 && (enemy_near_our_ch || (!enemy_near_cart && cart_has_power && my_cart_charge > 16.0 && !ally_guarding_our_ch && eng.batteries[eng.chargers[our_ch].battery_id].charge >= 38.0))) {
                // Guard & instant-snatch our own charging battery!
                const auto& ch = eng.chargers[our_ch];
                const auto& cb = eng.batteries[ch.battery_id];
                bool thief_on_our_ch = (ch.protect_ticks <= 6 && enemy_within_of(ch.x, ch.y, 4.2));
                bool take_now = thief_on_our_ch ||
                                ((!is_claimed_by_ally(IN_USE_CHARGER, our_ch) || dist(me.x, me.y, ch.x, ch.y) <= 4.0) &&
                                 (cb.charge >= 90.0 || (!cart_has_power && cb.charge >= 48.0) || (my_cart_charge <= 26.0 && cb.charge >= 70.0)));
                if (take_now) {
                    goal = {ch.x, ch.y};
                    my_intent = IN_USE_CHARGER;
                    my_obj = our_ch;
                    if (dist(me.x, me.y, ch.x, ch.y) <= r.station_r) a.pick_battery = ch.battery_id;
                } else {
                    Vec2 to_cart = norm_vec(my_cart.x - ch.x, my_cart.y - ch.y);
                    goal = snap_to_open(eng, ch.x + to_cart.x * 5.0, ch.y + to_cart.y * 5.0);
                    my_intent = IN_FIGHT_ESCORT;
                }
            } else if (enemy_ch_target >= 0 && !enemy_near_cart && (our_bat_count <= 1 || !cart_has_power || my_cart_charge > 16.0)) {
                // AGGRESSIVE FLANK CHARGER RAID: check threat on BLIND SPOT itself (not approach path!)
                const auto& ch = eng.chargers[enemy_ch_target];
                int eb_team = (ch.last_team >= 0 && ch.last_team < 3) ? ch.last_team : (lead_team < 3 ? lead_team : 0);
                Vec2 ebase = eng.map.bases[eng.carts[eb_team].map_slot];
                if (ally_pulling_charger(enemy_ch_target)) {
                    Vec2 cover_dir = norm_vec(ebase.x - ch.x, ebase.y - ch.y);
                    goal = snap_to_open(eng, ch.x + cover_dir.x * 3.8, ch.y + cover_dir.y * 3.8);
                    my_intent = IN_FIGHT_ESCORT;
                } else {
                    my_intent = IN_USE_CHARGER;
                    my_obj = enemy_ch_target;
                    Vec2 spot = find_steal_cover_spot(eng, team, me, ch.x, ch.y, r.station_r, ebase);
                    bool spot_exposed = (dist(me.x, me.y, ch.x, ch.y) > 2.8 && nearest_clear_enemy >= 0 && nearest_clear_d <= 9.2);
                    for (int ei = 0; !spot_exposed && ei < 12; ++ei) {
                        const auto& ee = eng.players[ei];
                        if (ee.alive && ee.team != team && eng.can_team_see_player(team, ei) &&
                            dist(ee.x, ee.y, spot.x, spot.y) <= 10.0 && eng.has_clear_shot(ee.x, ee.y, spot.x, spot.y)) {
                            spot_exposed = true;
                        }
                    }
                    if (ch.protect_ticks > 8 || (spot_exposed && me.pull_ticks < 10)) {
                        Vec2 back = norm_vec(my_cart.x - ch.x, my_cart.y - ch.y);
                        goal = snap_to_open(eng, ch.x + back.x * 4.5, ch.y + back.y * 4.5);
                    } else {
                        goal = spot;
                        if (dist(me.x, me.y, ch.x, ch.y) <= r.station_r && ch.protect_ticks <= 2) {
                            a.pick_battery = ch.battery_id;
                        }
                    }
                }
            } else if (macro_mode == MM_NEED_BATTERY && ready_ch >= 0 && st.ch_fields.at(eng, ready_ch, me.x, me.y) <= 24.0) {
                const auto& ch = eng.chargers[ready_ch];
                bool enemy_ch = (ch.last_team != team);
                if (enemy_ch && ally_pulling_charger(ready_ch)) {
                    Vec2 to_c = norm_vec(eng.map.center_battery.x - ch.x, eng.map.center_battery.y - ch.y);
                    goal = snap_to_open(eng, ch.x + to_c.x * 3.5, ch.y + to_c.y * 3.5);
                    my_intent = IN_FIGHT_ESCORT;
                } else {
                    int eb_team = (ch.last_team >= 0 && ch.last_team < 3) ? ch.last_team : 0;
                    goal = enemy_ch ? find_steal_cover_spot(eng, team, me, ch.x, ch.y, r.station_r, eng.map.bases[eng.carts[eb_team].map_slot])
                                    : Vec2{ch.x, ch.y};
                    my_intent = IN_USE_CHARGER;
                    my_obj = ready_ch;
                    if (dist(me.x, me.y, ch.x, ch.y) <= r.station_r && (!enemy_ch || ch.protect_ticks <= 2)) {
                        a.pick_battery = ch.battery_id;
                    }
                }
            } else if (!enemy_near_cart && lead_team < 3 && eng.carts[lead_team].battery_id >= 0 &&
                       (eng.carts[lead_team].progress >= 45.0 || eng.carts[lead_team].progress > my_cart.progress + 3.0 || our_bat_count <= 1) &&
                       nav.path_dist(me.x, me.y, eng.carts[lead_team].x, eng.carts[lead_team].y) <= 26.0) {
                // AGGRESSIVE LEADER CART RAID: check threat on BLIND SPOT itself (slip behind walls & steal!)
                const auto& lc = eng.carts[lead_team];
                Vec2 ebase = eng.map.bases[lc.map_slot];
                if (ally_pulling_cart(lead_team)) {
                    Vec2 cover_dir = norm_vec(ebase.x - lc.x, ebase.y - lc.y);
                    goal = snap_to_open(eng, lc.x + cover_dir.x * 4.0, lc.y + cover_dir.y * 4.0);
                    my_intent = IN_FIGHT_ESCORT;
                } else if (!is_claimed_by_ally(IN_STEAL_CART, lead_team) || eng.carts[lead_team].progress >= 68.0) {
                    Vec2 spot = find_steal_cover_spot(eng, team, me, lc.x, lc.y, r.cart_interact_r, ebase);
                    bool spot_exposed = (dist(me.x, me.y, lc.x, lc.y) > 2.8 && nearest_clear_enemy >= 0 && nearest_clear_d <= 8.8);
                    for (int ei = 0; !spot_exposed && ei < 12; ++ei) {
                        const auto& ee = eng.players[ei];
                        if (ee.alive && ee.team != team && eng.can_team_see_player(team, ei) &&
                            dist(ee.x, ee.y, spot.x, spot.y) <= 9.2 && eng.has_clear_shot(ee.x, ee.y, spot.x, spot.y)) {
                            spot_exposed = true;
                        }
                    }
                    if (spot_exposed && me.pull_ticks < 10) {
                        Vec2 to_us = norm_vec(my_cart.x - lc.x, my_cart.y - lc.y);
                        goal = snap_to_open(eng, lc.x + to_us.x * 5.2, lc.y + to_us.y * 5.2);
                        my_intent = IN_FIGHT_ESCORT;
                    } else {
                        goal = spot;
                        my_intent = IN_STEAL_CART;
                        my_obj = lead_team;
                        if (dist(me.x, me.y, lc.x, lc.y) <= r.cart_interact_r) a.pick_battery = lc.battery_id;
                    }
                } else {
                    Vec2 to_us = norm_vec(my_cart.x - lc.x, my_cart.y - lc.y);
                    goal = snap_to_open(eng, lc.x + to_us.x * 6.0, lc.y + to_us.y * 6.0);
                    my_intent = IN_FIGHT_ESCORT;
                }
            } else {
                // Hunt visible/sound-pinged enemy battery carrier, or escort genuinely needy ally, or hold forward mid control!
                bool found_hunt = false;
                for (int i = 0; i < 12; ++i) {
                    const auto& ep = eng.players[i];
                    if (!ep.alive || ep.team == team || ep.carrying_battery < 0) continue;
                    Vec2 hpos{0.0, 0.0};
                    bool ok = false;
                    if (eng.can_team_see_player(team, i)) { hpos = {ep.x, ep.y}; ok = true; }
                    else if (eng.tick - st.enemies[i].last_sound <= 35) { hpos = {st.enemies[i].sound_x, st.enemies[i].sound_y}; ok = true; }
                    if (ok && dist(me.x, me.y, hpos.x, hpos.y) <= 24.0) {
                        goal = snap_to_open(eng, hpos.x, hpos.y);
                        my_intent = IN_FIGHT_ESCORT;
                        found_hunt = true;
                        break;
                    }
                }
                if (!found_hunt) {
                    int esc_mate = -1;
                    for (int s = 1; s < 4; ++s) {
                        int mpid = team * 4 + s;
                        const auto& al = eng.players[mpid];
                        if (al.alive && ((mate_words[s].valid && mate_words[s].need_escort) || (al.carrying_battery >= 0 && al.hp <= 70.0))) {
                            if (dist(al.x, al.y, my_cart.x, my_cart.y) <= 22.0) { esc_mate = mpid; break; }
                        }
                    }
                    if (esc_mate >= 0) {
                        const auto& em = eng.players[esc_mate];
                        Vec2 to_c = norm_vec(eng.map.center_battery.x - em.x, eng.map.center_battery.y - em.y);
                        goal = snap_to_open(eng, em.x + to_c.x * 3.5, em.y + to_c.y * 3.5);
                        my_intent = IN_FIGHT_ESCORT;
                    } else {
                        // Forward mid pressure anchor (much closer to center & action than passive base camping!)
                        Vec2 to_b = norm_vec(my_cart.x - eng.map.center_battery.x, my_cart.y - eng.map.center_battery.y);
                        goal = snap_to_open(eng, eng.map.center_battery.x + to_b.x * 8.5, eng.map.center_battery.y + to_b.y * 8.5);
                        my_intent = IN_FIGHT_ESCORT;
                    }
                }
            }
        }
        // Fallback role implementations for Slots 1/2/3 (so local `--teammates self` tests our full 4-role squad!)
        else if (is_slot1) {
            if (center_untouched && eng.tick < 140) {
                goal = eng.map.center_battery;
                my_intent = IN_TAKE_GROUND_BAT;
                my_obj = 3;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.bat_pickup_r) a.pick_battery = 3;
                // Spaced opening sprint dashes (t=0, t=24, t=64) if clear ahead!
                if ((eng.tick == 0 || eng.tick == 24 || (eng.tick == 64 && best_enemy < 0)) &&
                    dist(me.x, me.y, goal.x, goal.y) > 5.5 && dash_ready_now && me.stamina >= 58.0) {
                    want_travel_dash = true;
                }
            } else if (best_ground >= 0 && best_gd <= 14.0) {
                goal = {eng.batteries[best_ground].x, eng.batteries[best_ground].y};
                my_intent = IN_TAKE_GROUND_BAT;
                my_obj = best_ground;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.bat_pickup_r) a.pick_battery = best_ground;
            } else if (ready_ch >= 0 && (eng.chargers[ready_ch].last_team != team || !cart_has_power)) {
                const auto& ch = eng.chargers[ready_ch];
                bool enemy_ch = (ch.last_team != team);
                goal = {ch.x, ch.y};
                my_intent = IN_USE_CHARGER;
                my_obj = ready_ch;
                if (enemy_ch && ch.protect_ticks > 8) {
                    Vec2 back = norm_vec(my_cart.x - ch.x, my_cart.y - ch.y);
                    goal = snap_to_open(eng, ch.x + back.x * 5.0, ch.y + back.y * 5.0);
                } else if (dist(me.x, me.y, ch.x, ch.y) <= r.station_r && (!enemy_ch || best_enemy < 0 || dist(me.x, me.y, eng.players[best_enemy].x, eng.players[best_enemy].y) > 7.5)) {
                    a.pick_battery = ch.battery_id;
                }
            } else if (lead_team < 3 && eng.carts[lead_team].battery_id >= 0 && macro_mode != MM_ENDGAME_LOCK) {
                goal = {eng.carts[lead_team].x, eng.carts[lead_team].y};
                my_intent = IN_STEAL_CART;
                my_obj = lead_team;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.cart_interact_r &&
                    (best_enemy < 0 || !eng.has_clear_shot(me.x, me.y, eng.players[best_enemy].x, eng.players[best_enemy].y))) {
                    a.pick_battery = eng.carts[lead_team].battery_id;
                }
            } else {
                goal = eng.map.center_battery;
                my_intent = IN_FIGHT_ESCORT;
            }
        } else if (is_slot2) {
            if (center_untouched && eng.tick < 120) {
                goal = snap_to_open(eng, eng.map.center_battery.x, eng.map.center_battery.y);
                my_intent = IN_FIGHT_ESCORT;
                if (eng.tick == 0 && dash_ready_now && me.stamina >= 60.0) want_travel_dash = true;
            } else if (!cart_has_power && best_ground >= 0) {
                goal = {eng.batteries[best_ground].x, eng.batteries[best_ground].y};
                my_intent = IN_TAKE_GROUND_BAT;
                my_obj = best_ground;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.bat_pickup_r) a.pick_battery = best_ground;
            } else if (captain_focus_pid >= 0 && eng.can_team_see_player(team, captain_focus_pid)) {
                goal = {eng.players[captain_focus_pid].x, eng.players[captain_focus_pid].y};
                my_intent = IN_FIGHT_ESCORT;
            } else if (best_enemy >= 0) {
                goal = {eng.players[best_enemy].x, eng.players[best_enemy].y};
                my_intent = IN_FIGHT_ESCORT;
            } else {
                goal = eng.map.center_battery;
                my_intent = IN_FIGHT_ESCORT;
            }
        } else { // is_slot3 (runner + charger guard)
            if (ready_ch >= 0 && eng.chargers[ready_ch].last_team == team) {
                goal = {eng.chargers[ready_ch].x, eng.chargers[ready_ch].y};
                my_intent = IN_USE_CHARGER;
                my_obj = ready_ch;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.station_r) a.pick_battery = eng.chargers[ready_ch].battery_id;
            } else if (best_ground >= 0 && (best_gd <= 14.0 || !cart_has_power)) {
                goal = {eng.batteries[best_ground].x, eng.batteries[best_ground].y};
                my_intent = IN_TAKE_GROUND_BAT;
                my_obj = best_ground;
                if (dist(me.x, me.y, goal.x, goal.y) <= r.bat_pickup_r) a.pick_battery = best_ground;
            } else {
                // Guard our active charger or stay near cart ready to swap!
                int my_active_ch = -1;
                for (int c = 0; c < n_ch; ++c) {
                    if (eng.chargers[c].battery_id >= 0 && eng.chargers[c].last_team == team) { my_active_ch = c; break; }
                }
                if (my_active_ch >= 0 && my_cart_charge > 16.0) {
                    Vec2 to_cart = norm_vec(my_cart.x - eng.chargers[my_active_ch].x, my_cart.y - eng.chargers[my_active_ch].y);
                    goal = snap_to_open(eng, eng.chargers[my_active_ch].x + to_cart.x * 5.0, eng.chargers[my_active_ch].y + to_cart.y * 5.0);
                    my_intent = IN_USE_CHARGER;
                    my_obj = my_active_ch;
                } else {
                    goal = cart_dep_open;
                    my_intent = IN_GUARD_CART;
                }
            }
        }
    }

    // ==================== Arrow & Fire Threat Evaluation ====================
    double cur_walk_spd = r.move_speed;
    if (me.carrying_battery >= 0) cur_walk_spd *= r.carry_speed_mult;
    if (me.pull_ticks > 0) cur_walk_spd *= r.pull_speed_mult;
    if (me.bow_charge > 0) cur_walk_spd *= r.bow_charge_speed_mult;
    if (me.melee_windup_left > 0) cur_walk_spd *= r.melee_move_mult;

    ArrowThreat arrow_th = analyze_arrows(eng, me, cur_walk_spd);
    Vec2 fire_esc = wall_aware_fire_escape(eng, me);
    bool in_fire = (std::hypot(fire_esc.x, fire_esc.y) > 0.1);

    // ==================== Combat: Molotov + Slide-Bow + Melee ====================
    bool molotov_thrown_now = false;
    bool dash_move_override = false;
    Vec2 dash_override_dir{0.0, 0.0};

    // Smart steal abort: if nearly finished (pull_ticks >= 12) & healthy (>28 HP) & no immediate arrow hit,
    // finish the last 4 ticks! Otherwise abort if enemy has clear shot aiming Lv2+ or we're low HP!
    if (me.pull_ticks > 0 && best_enemy >= 0) {
        const auto& e = eng.players[best_enemy];
        bool finishing = (me.pull_ticks >= 12 && me.hp > 28.0 && !arrow_th.need_dash);
        if (!finishing && eng.has_clear_shot(me.x, me.y, e.x, e.y) && dist(me.x, me.y, e.x, e.y) <= 11.5 &&
            (e.charge_level(r) >= 2 || me.hp <= 55.0 || arrow_th.need_dash)) {
            a.pick_battery = -1;
        }
    }

    const bool pulling_now = (a.pick_battery >= 0 && me.carrying_battery < 0 && eng.can_pull_battery(me, a.pick_battery));

    if (me.carrying_battery < 0 && !pulling_now) {
        // 1. Active melee windup handling
        if (me.melee_windup_left > 0) {
            if (best_enemy >= 0) {
                const auto& e = eng.players[best_enemy];
                double ed = dist(me.x, me.y, e.x, e.y);
                Vec2 dir = norm_vec(e.x - me.x, e.y - me.y);
                a.aim_x = dir.x;
                a.aim_y = dir.y;
                if (ed > r.melee_range + 0.7 && arrow_th.need_dash && dash_ready_now && me.stamina >= r.dash_cost + 2.0) {
                    a.dash = true;
                    dash_move_override = true;
                    dash_override_dir = arrow_th.dash_dir;
                } else {
                    a.move_x = dir.x;
                    a.move_y = dir.y;
                }
            }
        } else {
            // 2. Multi-Target Wall-Arcing Molotov (Strict wall-aware Anti-FF + Anti-double-throw!)
            if (molotov_ready_now && me.bow_charge == 0 && !ally_molotov_this_tick) {
                Vec2 best_mpos{0.0, 0.0};
                double best_msc = 0.0;

                auto score_molo_spot = [&](double tx, double ty, double base_sc) {
                    double ed = dist(me.x, me.y, tx, ty);
                    if (ed < 3.6 || ed > r.molotov_range) return;
                    // Balanced flight-aware & wall-aware anti-FF check (0 FF without neutering over-wall flushes!)
                    for (int s = 0; s < 4; ++s) {
                        const auto& al = eng.players[team * 4 + s];
                        if (!al.alive) continue;
                        double pad = (al.id == my_pid) ? 0.85 : 1.45;
                        if (dist(al.x, al.y, tx, ty) <= r.molotov_radius + r.player_radius + pad &&
                            eng.has_clear_shot(tx, ty, al.x, al.y)) {
                            return;
                        }
                    }
                    // Don't stack on active fire pool
                    for (const auto& fp : eng.fire_pools) {
                        if (fp.ttl > 35 && dist(fp.x, fp.y, tx, ty) <= 2.4) return;
                    }
                    if (base_sc > best_msc) {
                        best_msc = base_sc;
                        best_mpos = {tx, ty};
                    }
                };

                for (int i = 0; i < 12; ++i) {
                    const auto& e = eng.players[i];
                    if (!e.alive || e.team == team) continue;
                    if (eng.can_team_see_player(team, i)) {
                        double ed = dist(me.x, me.y, e.x, e.y);
                        if (ed < 3.6 || ed > r.molotov_range + 0.6) continue;
                        bool behind_wall = !eng.has_clear_shot(me.x, me.y, e.x, e.y);
                        int cluster = 0;
                        for (int j = 0; j < 12; ++j) {
                            if (eng.players[j].alive && eng.players[j].team != team && eng.can_team_see_player(team, j) &&
                                dist(e.x, e.y, eng.players[j].x, eng.players[j].y) <= 2.6) {
                                cluster++;
                            }
                        }
                        bool near_ch = false;
                        for (int c = 0; c < n_ch; ++c) {
                            if (dist(e.x, e.y, eng.chargers[c].x, eng.chargers[c].y) <= 3.5) near_ch = true;
                        }
                        // Never waste molotov on someone actively stealing if we have clear shot (shoot arrow instead!)
                        if (!behind_wall && e.pull_ticks > 0 && cluster < 2) continue;
                        if (!behind_wall && cluster < 2 && !near_ch && e.carrying_battery < 0) continue;

                        int f_ticks = std::max(r.molotov_min_flight_ticks,
                                               static_cast<int>(std::ceil((ed / r.molotov_flight_speed) * r.tick_rate)));
                        double lt = std::min(0.45, f_ticks * 0.04);
                        double tx = e.x, ty = e.y;
                        if (st.enemies[i].valid && eng.tick - st.enemies[i].last_seen <= 6) {
                            eng.move_with_slide(tx, ty, st.enemies[i].vx * lt, st.enemies[i].vy * lt, r.player_radius);
                        }
                        double sc = 10.0 + (behind_wall ? 28.0 : 0.0) + (cluster >= 2 ? 32.0 : 0.0)
                                  + (e.carrying_battery >= 0 ? 22.0 : 0.0) + (near_ch ? 18.0 : 0.0)
                                  + (e.hp <= 45.0 ? 15.0 : 0.0);
                        score_molo_spot(tx, ty, sc);
                    } else if (st.enemies[i].valid && eng.tick - st.enemies[i].last_seen <= 8 && e.carrying_battery >= 0) {
                        // Blind over-wall flush ONLY on fresh enemy carrier who just ducked behind cover!
                        double tx = st.enemies[i].x, ty = st.enemies[i].y;
                        if (!eng.has_clear_shot(me.x, me.y, tx, ty)) {
                            score_molo_spot(tx, ty, 32.0);
                        }
                    }
                }
                if (best_msc >= 25.0) {
                    a.throw_molotov = true;
                    a.molotov_tx = best_mpos.x;
                    a.molotov_ty = best_mpos.y;
                    molotov_thrown_now = true;
                }
            }

            // 3. Melee Finisher / Steal-Interrupt (only point-blank when lethal or interrupting steal!)
            if (!a.throw_molotov && melee_ready_now && best_enemy >= 0 && me.bow_charge < 24) {
                const auto& e = eng.players[best_enemy];
                double ed = dist(me.x, me.y, e.x, e.y);
                bool pinned = (e.pull_ticks > 0 || e.stun_ticks > 0);
                bool lethal = (e.hp <= r.melee_dmg);
                if ((pinned || (lethal && (me.exhausted || me.bow_charge == 0))) &&
                    ed <= r.melee_range * (pinned ? 0.98 : 0.85) && eng.has_clear_shot(me.x, me.y, e.x, e.y)) {
                    Vec2 dir = norm_vec(e.x - me.x, e.y - me.y);
                    a.melee = true;
                    a.aim_x = dir.x;
                    a.aim_y = dir.y;
                    a.move_x = dir.x;
                    a.move_y = dir.y;
                }
            }

            // 4. Precision Monster-Hunter Slide-Bow Combat (Multi-Target Shoot Selection + Anti-Drone!)
            bool handled_bow = false;
            if (!a.throw_molotov && !a.melee && best_enemy >= 0) {
                int lv = me.charge_level(r);

                // Compute our exact origin on release tick (if mid-dash, simulate 1 dash step!)
                double orig_x = me.x, orig_y = me.y;
                if (me.dash_ticks_left > 0) {
                    eng.move_with_slide(orig_x, orig_y, me.dash_vx, me.dash_vy, r.player_radius);
                }

                // Scan ALL visible enemies for an immediate clear shot so we NEVER hold a Lv3 staring at a wall
                // while another enemy stands wide open!
                int shoot_enemy = best_enemy;
                int aim_lv_scan = (lv >= 3) ? 3 : (lv == 2 ? 2 : (lv == 1 ? 1 : 3));
                double best_shoot_sc = -1e9;
                bool any_clear_player = false;
                for (int i = 0; i < 12; ++i) {
                    const auto& cand = eng.players[i];
                    if (!cand.alive || cand.team == team || !eng.can_team_see_player(team, i)) continue;
                    Vec2 pr = predict_enemy_pos(eng, cand, st.enemies[i], orig_x, orig_y, bare_speed(r, aim_lv_scan));
                    double pd_c = dist(orig_x, orig_y, pr.x, pr.y);
                    bool clr3 = exact_arrow_hits_player(eng, orig_x, orig_y, pr.x, pr.y, 3);
                    bool clrc = (lv > 0) ? exact_arrow_hits_player(eng, orig_x, orig_y, pr.x, pr.y, lv) : clr3;
                    if (!clrc && !clr3) continue;
                    any_clear_player = true;
                    double sc = 30.0 - pd_c * 1.5;
                    if (clrc && lv >= 3 && pd_c <= bare_effective_range(r, 3)) sc += 80.0; // Guaranteed 1-shot!
                    if (clrc && lv == 2 && pd_c <= bare_effective_range(r, 2) && (cand.hp <= r.lv2_dmg + 0.1 || cand.pull_ticks > 0)) sc += 75.0;
                    if (clrc && lv == 1 && pd_c <= bare_effective_range(r, 1) && (cand.hp <= r.lv1_dmg + 0.1 || cand.pull_ticks > 0)) sc += 70.0;
                    if (cand.pull_target_cart == team) sc += 100.0;
                    if (cand.pull_target_charger >= 0 && eng.chargers[cand.pull_target_charger].last_team == team) sc += 80.0;
                    if (cand.carrying_battery >= 0) sc += 42.0;
                    if (cand.hp <= 62.0) sc += 25.0;
                    if (i == captain_focus_pid) sc += 20.0;
                    if (cand.charge_level(r) >= 2) sc += 18.0;
                    if (sc > best_shoot_sc) { best_shoot_sc = sc; shoot_enemy = i; }
                }

                // If NO enemy player has clear shot (and closest is > 9 tiles behind wall), shoot down enemy drone first!
                const bool defer_to_drone = (!any_clear_player && vis_drone >= 0 &&
                                             dist(me.x, me.y, eng.players[best_enemy].x, eng.players[best_enemy].y) > 9.0);
                if (!defer_to_drone) {
                    handled_bow = true;
                    const auto& e = eng.players[shoot_enemy];
                    double ed = dist(me.x, me.y, e.x, e.y);

                int aim_lv = (lv >= 3) ? 3 : (lv == 2 ? 2 : (lv == 1 ? 1 : 3));
                Vec2 pred = predict_enemy_pos(eng, e, st.enemies[shoot_enemy], orig_x, orig_y, bare_speed(r, aim_lv));
                double pd = dist(orig_x, orig_y, pred.x, pred.y);
                bool clear_lv3 = exact_arrow_hits_player(eng, orig_x, orig_y, pred.x, pred.y, 3);
                bool clear_cur = (lv > 0) ? exact_arrow_hits_player(eng, orig_x, orig_y, pred.x, pred.y, lv) : clear_lv3;
                Vec2 to_pred = norm_vec(pred.x - orig_x, pred.y - orig_y);
                a.aim_x = to_pred.x;
                a.aim_y = to_pred.y;

                // Check if teammate is also shooting this enemy (for quick Lv2 focus-fire kill!)
                bool ally_focusing = false;
                for (int s = 0; s < 4; ++s) {
                    if (s == me.slot) continue;
                    int mpid = team * 4 + s;
                    if (!eng.players[mpid].alive || eng.players[mpid].carrying_battery >= 0) continue;
                    if ((s == 0 && cap_word.valid && cap_word.focus_pid == shoot_enemy) ||
                        (s > 0 && mate_words[s].valid && mate_words[s].target_pid == shoot_enemy)) {
                        if (dist(eng.players[mpid].x, eng.players[mpid].y, e.x, e.y) <= 14.5 &&
                            eng.has_clear_shot(eng.players[mpid].x, eng.players[mpid].y, e.x, e.y)) {
                            ally_focusing = true;
                            break;
                        }
                    }
                }

                // --- 4a. Check Direct Release (Lethal / Interrupt / Carrier Focus-Fire) ---
                bool release_now = false;
                if (me.bow_charge > 0 && clear_cur) {
                    if (lv >= 3 && pd <= bare_effective_range(r, 3)) release_now = true;
                    else if (lv == 2 && pd <= bare_effective_range(r, 2) &&
                             (e.hp <= r.lv2_dmg + 0.1 || e.pull_ticks > 0 || (ally_focusing && e.carrying_battery >= 0))) {
                        release_now = true;
                    } else if (lv == 1 && pd <= bare_effective_range(r, 1) &&
                               (e.hp <= r.lv1_dmg + 0.1 || e.pull_ticks > 0)) {
                        release_now = true;
                    }
                }

                // --- 4b. Check Pop-Out / Instant Dash-Release (Lv2 -> Instant Lv3, or Lv1 -> Instant Lv2 Finisher!) ---
                bool did_peek_dash_release = false;
                if (!release_now && me.bow_charge > 0 && dash_ready_now && me.stamina >= r.dash_cost + r.bow_release_cost + 0.6) {
                    bool want_lv3_pop = (lv == 2 && ed <= bare_effective_range(r, 3) + 0.6);
                    bool want_lv2_pop = (lv == 1 && ed <= bare_effective_range(r, 2) + 0.6 &&
                                         (e.hp <= r.lv2_dmg + 0.1 || e.pull_ticks > 0));
                    if (want_lv3_pop || want_lv2_pop) {
                        int next_lv = want_lv3_pop ? 3 : 2;
                        double dstep = r.dash_dist / static_cast<double>(r.dash_ticks); // 0.7
                        Vec2 to_e = norm_vec(e.x - me.x, e.y - me.y);
                        Vec2 cands[6] = {
                            {-to_e.y, to_e.x}, {to_e.y, -to_e.x},
                            norm_vec(-to_e.y + to_e.x * 0.5, to_e.x + to_e.y * 0.5),
                            norm_vec(to_e.y + to_e.x * 0.5, -to_e.x + to_e.y * 0.5),
                            norm_vec(-to_e.y - to_e.x * 0.5, to_e.x - to_e.y * 0.5),
                            norm_vec(to_e.y - to_e.x * 0.5, -to_e.x - to_e.y * 0.5),
                        };
                        Vec2 best_pop_dir{0.0, 0.0};
                        Vec2 best_pop_aim{0.0, 0.0};
                        double best_pop_sc = -1e9;
                        for (int ci = 0; ci < 7; ++ci) {
                            Vec2 d = (ci == 0) ? (arrow_th.threat ? arrow_th.dash_dir : cands[0]) : cands[ci - 1];
                            if (std::hypot(d.x, d.y) < 0.1) continue;
                            double sx = me.x, sy = me.y;
                            eng.move_with_slide(sx, sy, d.x * dstep, d.y * dstep, r.player_radius);
                            Vec2 p2 = predict_enemy_pos(eng, e, st.enemies[shoot_enemy], sx, sy, bare_speed(r, next_lv));
                            if (dist(sx, sy, p2.x, p2.y) <= bare_effective_range(r, next_lv) &&
                                exact_arrow_hits_player(eng, sx, sy, p2.x, p2.y, next_lv)) {
                                double ex4 = me.x, ey4 = me.y;
                                for (int k = 0; k < r.dash_ticks; ++k) eng.move_with_slide(ex4, ey4, d.x * dstep, d.y * dstep, r.player_radius);
                                double sc = dist(me.x, me.y, ex4, ey4) * 2.0 - (point_in_active_fire(eng, ex4, ey4) ? 20.0 : 0.0);
                                if (ci == 0 && arrow_th.threat) sc += 15.0;
                                if (sc > best_pop_sc) {
                                    best_pop_sc = sc;
                                    best_pop_dir = d;
                                    best_pop_aim = norm_vec(p2.x - sx, p2.y - sy);
                                }
                            }
                        }
                        // High-Tempo Instant Lv3 Dash-Release (0-tick corner pop-out, dodge counter-snipe, OR 1.2s burst!)
                        bool fast_burst = (me.bow_charge <= 36 && me.stamina >= 46.5 &&
                                           (e.charge_level(r) >= 1 || e.carrying_battery >= 0 || e.pull_ticks > 0 || ed <= 13.8));
                        if (best_pop_sc > -1e8 &&
                            (!clear_cur || arrow_th.threat || fast_burst || e.carrying_battery >= 0 || e.pull_ticks > 0 || want_lv2_pop)) {
                            a.dash = true;
                            a.charge = false;
                            a.aim_x = best_pop_aim.x;
                            a.aim_y = best_pop_aim.y;
                            dash_move_override = true;
                            dash_override_dir = best_pop_dir;
                            did_peek_dash_release = true;
                        }
                    }
                }

                // --- 4c. Release, Stamina Safety Guard, or Charge + Slide-Step ---
                const bool sprinting_for_bat = (my_intent == IN_TAKE_GROUND_BAT && dist(me.x, me.y, goal.x, goal.y) <= 11.5 &&
                                                !enemy_aiming_at_me && ed > 6.5 && me.bow_charge == 0);
                const double per_dec = r.charge_stamina_per_sec * r.decision_ticks / r.tick_rate; // 3.0
                if (did_peek_dash_release) {
                    // Already set a.dash=true, a.charge=false, aim & move
                } else if (release_now) {
                    a.charge = false;
                } else if (me.bow_charge > 0 && me.stamina <= r.bow_release_cost + per_dec + 0.8) {
                    // Prevent exhaustion! Fire if clear & affordable, else cancel_charge (4t stun << 2.5s exhaust)
                    a.charge = false;
                    if (!(clear_cur && me.stamina > r.bow_release_cost + 0.5)) {
                        a.cancel_charge = true;
                    }
                } else if (!sprinting_for_bat && !me.exhausted && ed <= 16.0 &&
                           (me.bow_charge > 0 || (fire_ready_now && (me.stamina >= 22.0 || (me.stamina >= 12.0 && ed <= 8.2 && (e.hp <= 28.5 || e.pull_ticks > 0 || me.hp <= 42.0)))))) {
                    // Should we draw/keep drawing?
                    bool want_draw = clear_lv3 || (me.bow_charge > 0 && ed <= 14.5) ||
                                     (!clear_lv3 && ed <= 12.5 && me.stamina >= 62.0); // Pre-charge behind cover for peek!
                    if (want_draw) {
                        a.charge = true;
                        // Combo A: High-tempo zero-frame opening dash-charge (0 -> Lv2 instantly!)
                        if (me.bow_charge == 0 && fire_ready_now && dash_ready_now && clear_lv3 &&
                            ed <= 14.5 && me.stamina >= 62.5) {
                            a.dash = true;
                        }
                        // Combo A2: Mid-charge Lv1 -> Lv2 slide-step (saves 10..23 ticks = 0.5..1.15s!)
                        else if (lv == 1 && me.bow_charge <= 14 && dash_ready_now && clear_lv3 &&
                                 ed <= 14.5 && me.stamina >= 61.5) {
                            a.dash = true;
                        }
                        // Combo C: Double-dash 0.8s speedrun Lv3 (guaranteed no exhaustion: >= 48 stam & <=34 charge!)
                        else if (lv == 2 && me.bow_charge <= 34 && clear_lv3 && dash_ready_win &&
                                 me.stamina >= r.dash_cost + per_dec + r.bow_release_cost + 1.5 &&
                                 (e.charge_level(r) >= 1 || e.carrying_battery >= 0 || e.pull_ticks > 0)) {
                            a.dash = true;
                        }
                    } else if (me.bow_charge > 0) {
                        a.charge = false;
                        a.cancel_charge = true;
                    }
                }
                }
            }
            if (!handled_bow && !a.throw_molotov && !a.melee && vis_drone >= 0) {
                // Shoot down visible enemy drone! (Lv1=30, Lv2=62, Lv3=105)
                const auto& edr = eng.drones[vis_drone];
                Vec2 to_d = norm_vec(edr.x - me.x, edr.y - me.y);
                a.aim_x = to_d.x;
                a.aim_y = to_d.y;
                int lv = me.charge_level(r);
                int need_lv = (edr.hp <= 30.0) ? 1 : (edr.hp <= 62.0 ? 2 : 3);
                if (me.bow_charge > 0 && lv >= need_lv && exact_arrow_hits_drone(eng, me.x, me.y, edr.x, edr.y, lv)) {
                    a.charge = false;
                } else if (me.bow_charge > 0 && lv == 1 && need_lv == 2 && dash_ready_now && me.stamina >= 50.0 &&
                           dist(me.x, me.y, edr.x, edr.y) <= bare_effective_range(r, 2) - 0.5) {
                    a.dash = true;
                    a.charge = false;
                } else if (me.bow_charge > 0 && me.stamina <= r.bow_release_cost + 3.8) {
                    a.charge = false;
                    if (me.stamina <= r.bow_release_cost + 0.5) a.cancel_charge = true;
                } else if (!me.exhausted && (me.bow_charge > 0 || (fire_ready_now && me.stamina >= 42.0))) {
                    a.charge = true;
                }
            } else if (!handled_bow && me.bow_charge > 0) {
                // No visible target while drawing -> put bow away cleanly instead of draining stamina
                a.charge = false;
                a.cancel_charge = true;
            }
        }
    }

    // Emergency Arrow Dodge-Dash (overrides travel, upgrades charge if drawing!)
    if (!a.dash && arrow_th.need_dash && dash_ready_now && me.stamina >= r.dash_cost + (a.charge ? 9.5 : 1.5) && !pulling_now) {
        a.dash = true;
        dash_move_override = true;
        dash_override_dir = arrow_th.dash_dir;
    }

    // Smart Rotation Travel Dash: accelerate long map rotations while preserving >=50 stamina!
    if (!a.dash && !want_travel_dash && best_enemy < 0 && me.bow_charge == 0 && !a.charge &&
        dash_ready_now && !pulling_now && me.stamina >= 88.0 && dist(me.x, me.y, goal.x, goal.y) > 10.5) {
        want_travel_dash = true;
    }
    if (!a.dash && want_travel_dash && dash_ready_now && !pulling_now) {
        Vec2 mv = step_clear(eng, nav, me, goal.x, goal.y);
        // Verify 4-tick dash actually advances toward goal >= 2.15 tiles!
        double tx = me.x, ty = me.y;
        double ds = r.dash_dist / r.dash_ticks;
        for (int k = 0; k < r.dash_ticks; ++k) eng.move_with_slide(tx, ty, mv.x * ds, mv.y * ds, r.player_radius);
        if (dist(me.x, me.y, tx, ty) >= 2.15 && !point_in_active_fire(eng, tx, ty)) {
            a.dash = true;
            dash_move_override = true;
            dash_override_dir = mv;
        }
    }

    // Tank-Fire-During-Steal (Carbon's Pitfall A): fire is only 1.2 dmg/tick and CANNOT interrupt stealing!
    // Never let fire escape walk us out of the 1.6/1.8 steal ring when HP easily survives the remaining ticks!
    const bool tank_fire_for_steal = pulling_now && (me.hp > (16 - me.pull_ticks) * 1.2 + 12.0) && !arrow_th.need_dash;

    // Tangential In-Ring Arrow Dodge while stealing (stay strictly inside interact radius!)
    bool in_ring_dodge = false;
    Vec2 in_ring_dir{0.0, 0.0};
    if (pulling_now && arrow_th.threat && a.pick_battery >= 0 && a.pick_battery < kBatteryCount) {
        const auto& tb = eng.batteries[a.pick_battery];
        double max_rad = (tb.loc == BatLoc::OnCart) ? (r.cart_interact_r - 0.12) : (r.station_r - 0.12);
        Vec2 cpos{tb.x, tb.y};
        double step = cur_walk_spd / r.tick_rate * 4.0;
        // Check if normal arrow_th.walk_dir stays inside ring; else project tangentially around cpos!
        double wx = me.x, wy = me.y;
        eng.move_with_slide(wx, wy, arrow_th.walk_dir.x * step, arrow_th.walk_dir.y * step, r.player_radius);
        if (dist(wx, wy, cpos.x, cpos.y) <= max_rad) {
            in_ring_dodge = true;
            in_ring_dir = arrow_th.walk_dir;
        } else {
            Vec2 rad_v = norm_vec(me.x - cpos.x, me.y - cpos.y);
            Vec2 t1{-rad_v.y, rad_v.x}, t2{rad_v.y, -rad_v.x};
            double dot1 = t1.x * arrow_th.walk_dir.x + t1.y * arrow_th.walk_dir.y;
            Vec2 pref = (dot1 >= 0.0) ? t1 : t2;
            // Slightly inward component so circular chord stays inside max_rad!
            Vec2 cand = norm_vec(pref.x - rad_v.x * 0.35, pref.y - rad_v.y * 0.35);
            double cx2 = me.x, cy2 = me.y;
            eng.move_with_slide(cx2, cy2, cand.x * step, cand.y * step, r.player_radius);
            if (dist(cx2, cy2, cpos.x, cpos.y) <= max_rad) {
                in_ring_dodge = true;
                in_ring_dir = cand;
            }
        }
    }

    // ==================== Movement Execution ====================
    if (a.melee || me.melee_windup_left > 0) {
        // Movement already handled by melee tracking/cancel above
    } else if (dash_move_override) {
        a.move_x = dash_override_dir.x;
        a.move_y = dash_override_dir.y;
    } else if (in_ring_dodge) {
        a.move_x = in_ring_dir.x;
        a.move_y = in_ring_dir.y;
    } else if (arrow_th.threat && !pulling_now) {
        a.move_x = arrow_th.walk_dir.x;
        a.move_y = arrow_th.walk_dir.y;
    } else if (in_fire && !tank_fire_for_steal) {
        a.move_x = fire_esc.x;
        a.move_y = fire_esc.y;
    } else if (a.dash && best_enemy >= 0) {
        // Combat strafe-dash perpendicular to enemy (avoiding walls & fire!)
        const auto& e = eng.players[best_enemy];
        Vec2 to_e = norm_vec(e.x - me.x, e.y - me.y);
        double sign = ((my_pid + eng.tick / 20) % 2 == 0) ? 1.0 : -1.0;
        Vec2 d1{-to_e.y * sign, to_e.x * sign};
        Vec2 d2{to_e.y * sign, -to_e.x * sign};
        double ds = r.dash_dist / r.dash_ticks;
        auto sim_len = [&](Vec2 d) {
            double tx = me.x, ty = me.y;
            for (int k = 0; k < r.dash_ticks; ++k) eng.move_with_slide(tx, ty, d.x * ds, d.y * ds, r.player_radius);
            double l = dist(me.x, me.y, tx, ty);
            if (point_in_active_fire(eng, tx, ty)) l -= 3.0;
            return l;
        };
        Vec2 best_d = (sim_len(d1) >= sim_len(d2)) ? d1 : d2;
        a.move_x = best_d.x;
        a.move_y = best_d.y;
    } else if (me.carrying_battery < 0 && !pulling_now && nearest_clear_enemy >= 0 &&
               !(my_intent == IN_TAKE_GROUND_BAT && dist(me.x, me.y, goal.x, goal.y) <= 6.5) &&
               !enemy_stealing_cart &&
               (((me.exhausted || (me.bow_charge == 0 && me.stamina < 14.0)) && nearest_clear_d < 6.8) ||
                (me.hp <= 30.0 && me.bow_charge == 0 && nearest_clear_d < 5.5))) {
        // Tight Helpless-Only Kite: ONLY step back when literally unable to shoot (<14 stam / exhausted) or near death!
        const auto& ne = eng.players[nearest_clear_enemy];
        Vec2 away = norm_vec(me.x - ne.x, me.y - ne.y);
        Vec2 to_cart = norm_vec(my_cart.x - me.x, my_cart.y - me.y);
        Vec2 cands[5] = {
            away,
            norm_vec(away.x + to_cart.x * 0.7, away.y + to_cart.y * 0.7),
            norm_vec(away.x - away.y * 0.65, away.y + away.x * 0.65),
            norm_vec(away.x + away.y * 0.65, away.y - away.x * 0.65),
            to_cart
        };
        double step = cur_walk_spd / r.tick_rate * 4.0;
        Vec2 chosen = away;
        double best_sc = -1e9;
        for (int k = 0; k < 5; ++k) {
            if (std::hypot(cands[k].x, cands[k].y) < 0.1) continue;
            double nx = me.x, ny = me.y;
            eng.move_with_slide(nx, ny, cands[k].x * step, cands[k].y * step, r.player_radius);
            double nd = dist(nx, ny, ne.x, ne.y);
            double sc = (nd - nearest_clear_d) * 3.0 + dist(me.x, me.y, nx, ny) * 0.6;
            if (!eng.has_clear_shot(nx, ny, ne.x, ne.y)) sc += 2.2;
            if (point_in_active_fire(eng, nx, ny)) sc -= 6.0;
            if (sc > best_sc) { best_sc = sc; chosen = cands[k]; }
        }
        a.move_x = chosen.x;
        a.move_y = chosen.y;
    } else if (enemy_aiming_at_me && me.carrying_battery < 0 && !pulling_now &&
               !(my_intent == IN_TAKE_GROUND_BAT && dist(me.x, me.y, goal.x, goal.y) <= 7.0)) {
        // Anti-Lead Reverse-Zigzag Strafe (flips every 12t to defeat enemy 0.4s lead prediction!)
        Vec2 to_e = norm_vec(threat_aim_origin.x - me.x, threat_aim_origin.y - me.y);
        double sign = ((my_pid + eng.tick / 12) % 2 == 0) ? 1.0 : -1.0;
        Vec2 s1{-to_e.y * sign, to_e.x * sign};
        Vec2 s2{to_e.y * sign, -to_e.x * sign};
        double step = cur_walk_spd / r.tick_rate * 4.0;
        double x1 = me.x, y1 = me.y, x2 = me.x, y2 = me.y;
        eng.move_with_slide(x1, y1, s1.x * step, s1.y * step, r.player_radius);
        eng.move_with_slide(x2, y2, s2.x * step, s2.y * step, r.player_radius);
        double sc1 = dist(me.x, me.y, x1, y1) - (point_in_active_fire(eng, x1, y1) ? 4.0 : 0.0);
        double sc2 = dist(me.x, me.y, x2, y2) - (point_in_active_fire(eng, x2, y2) ? 4.0 : 0.0);
        if (me.charge_level(r) < 2) {
            if (!eng.has_clear_shot(x1, y1, threat_aim_origin.x, threat_aim_origin.y)) sc1 += 1.2;
            if (!eng.has_clear_shot(x2, y2, threat_aim_origin.x, threat_aim_origin.y)) sc2 += 1.2;
        }
        Vec2 chosen = (sc1 >= sc2) ? s1 : s2;
        a.move_x = chosen.x;
        a.move_y = chosen.y;
    } else {
        Vec2 safe_goal = snap_to_open(eng, goal.x, goal.y);
        double dg = dist(me.x, me.y, safe_goal.x, safe_goal.y);
        if (dg > (pulling_now ? 0.25 : 0.65)) {
            Vec2 mv = step_clear(eng, nav, me, safe_goal.x, safe_goal.y);
            // Anti-Lead Zig-Zag Carry Evasion: juke enemy lead-aimers while carrying battery under LOS!
            if (me.carrying_battery >= 0 && nearest_clear_enemy >= 0 && nearest_clear_d <= 15.5 && dg > 2.0) {
                double juke = ((eng.tick / 8) % 2 == 0) ? 0.42 : -0.42;
                Vec2 jmv = norm_vec(mv.x - mv.y * juke, mv.y + mv.x * juke);
                if (!eng.circle_hits_wall(me.x + jmv.x * 0.75, me.y + jmv.y * 0.75, r.player_radius) &&
                    !point_in_active_fire(eng, me.x + jmv.x * 0.75, me.y + jmv.y * 0.75)) {
                    mv = jmv;
                }
            }
            // Don't blindly walk into an active fire pool (unless tanking fire to finish a steal!)
            double nx = me.x + mv.x * 0.85, ny = me.y + mv.y * 0.85;
            if (!tank_fire_for_steal && point_in_active_fire(eng, nx, ny)) {
                Vec2 l{-mv.y, mv.x}, rt{mv.y, -mv.x};
                if (!eng.circle_hits_wall(me.x + l.x * 0.85, me.y + l.y * 0.85, r.player_radius) && !point_in_active_fire(eng, me.x + l.x * 0.85, me.y + l.y * 0.85)) {
                    mv = l;
                } else if (!eng.circle_hits_wall(me.x + rt.x * 0.85, me.y + rt.y * 0.85, r.player_radius) && !point_in_active_fire(eng, me.x + rt.x * 0.85, me.y + rt.y * 0.85)) {
                    mv = rt;
                }
            }
            a.move_x = mv.x;
            a.move_y = mv.y;
            if (best_enemy < 0 && vis_drone < 0 && !a.throw_battery) {
                a.aim_x = mv.x;
                a.aim_y = mv.y;
            }
        }
    }

    // ==================== Publish 24-bit TeamBoard Message ====================
    if (me.slot == 0) {
        int alert_flags = (enemy_near_cart ? 1 : 0) | (staged_bat_id >= 0 ? 2 : 0) | (enemy_near_our_ch ? 4 : 0);
        board.set(pack_captain(macro_mode, lead_team, captain_focus_pid, my_intent, my_obj,
                               pref_ch, molotov_thrown_now, drone_mode, alert_flags));
    } else {
        // Compute highest-value alert coordinate for teammates/drone
        bool has_al = false;
        Vec2 al_pos{0.0, 0.0};
        if (best_enemy >= 0 && (eng.players[best_enemy].carrying_battery >= 0 || eng.players[best_enemy].pull_ticks > 0)) {
            has_al = true;
            al_pos = {eng.players[best_enemy].x, eng.players[best_enemy].y};
        } else if (best_enemy >= 0 && need_escort) {
            has_al = true;
            al_pos = {eng.players[best_enemy].x, eng.players[best_enemy].y};
        }
        board.set(pack_member(my_intent, my_obj, best_enemy, need_escort, molotov_thrown_now,
                              has_al, al_pos.x, al_pos.y));
    }

    return a;
}

}  // namespace contestant
