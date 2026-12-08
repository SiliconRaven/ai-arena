// AI Escort v0.2 — EscortTeam Slot 1 (Carbon v2) Specialist + Full 4-Seat TeamBoard AI
// @escort-signal {"mask":14680064,"word":0,"text":"守卫本队推车。"}
// @escort-signal {"mask":14680064,"word":2097152,"text":"中场战斗护送与火力压制。"}
// @escort-signal {"mask":14680064,"word":4194304,"text":"前往夺取地面 {bat} 号电池。","fields":{"bat":[18,3]}}
// @escort-signal {"mask":14680064,"word":6291456,"text":"控制或争夺 {ch} 号充电桩。","fields":{"ch":[18,3]}}
// @escort-signal {"mask":14680064,"word":8388608,"text":"突袭偷取 {et} 队推车电池！","fields":{"et":[18,3]}}
// @escort-signal {"mask":14680064,"word":10485760,"text":"护送高能电池回本队推车。"}
// @escort-signal {"mask":14680064,"word":12582912,"text":"请求队友火力掩护与接应！"}
// @escort-signal {"mask":14680064,"word":14680064,"text":"阵亡读秒，持续同步战场情报。"}

#include "native/bots/policies.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <queue>
#include <string>
#include <vector>

namespace contestant {

using namespace escort;

// ======================== 24-Bit TeamBoard Protocol (EscortTeam) ========================
enum MacroMode : uint32_t {
    MACRO_OPENING         = 0,
    MACRO_NORMAL          = 1,
    MACRO_DEFEND_CART     = 2,
    MACRO_PRESSURE_LEADER = 3,
    MACRO_ENDGAME_LOCK    = 4,
    MACRO_NEED_BATTERY    = 5,
};

enum MemberIntent : uint32_t {
    INTENT_GUARD_CART      = 0,
    INTENT_FIGHT_ESCORT    = 1,
    INTENT_TAKE_GROUND_BAT = 2,
    INTENT_USE_CHARGER     = 3,
    INTENT_STEAL_CART      = 4,
    INTENT_DELIVER_CART    = 5,
    INTENT_NEED_ESCORT     = 6,
    INTENT_DEAD            = 7,
};

struct CaptainBoardView {
    bool valid = false;
    uint32_t macro_mode = MACRO_NORMAL;
    int lead_team = -1;
    int focus_pid = -1;
    uint32_t my_intent = INTENT_GUARD_CART;
    int my_obj = 7;
    int pref_charger = -1;
    bool molotov_now = false;
    uint32_t drone_mode = 0;
    uint32_t alert_flags = 0;
};

struct MemberBoardView {
    bool valid = false;
    uint32_t my_intent = INTENT_GUARD_CART;
    int my_obj = 7;
    int target_pid = -1;
    bool need_escort = false;
    bool molotov_now = false;
    bool has_alert = false;
    int alert_x = 63;
    int alert_y = 63;
};

inline CaptainBoardView decode_captain_board(uint32_t w, int my_team, int n_chargers) {
    CaptainBoardView v;
    if (w == 0u) return v;
    v.valid = true;
    v.macro_mode = (w >> 21) & 0x7u;
    int lt = static_cast<int>((w >> 19) & 0x3u);
    v.lead_team = (lt >= 0 && lt < 3 && lt != my_team) ? lt : -1;
    int fp = static_cast<int>((w >> 15) & 0xFu) - 1;
    v.focus_pid = (fp >= 0 && fp < 12 && fp / 4 != my_team) ? fp : -1;
    v.my_intent = (w >> 12) & 0x7u;
    v.my_obj = static_cast<int>((w >> 9) & 0x7u);
    int pc = static_cast<int>((w >> 7) & 0x3u);
    v.pref_charger = (pc >= 0 && pc < n_chargers) ? pc : -1;
    v.molotov_now = ((w >> 6) & 0x1u) != 0u;
    v.drone_mode = (w >> 3) & 0x7u;
    v.alert_flags = w & 0x7u;
    return v;
}

inline uint32_t encode_captain_board(uint32_t macro_mode, int lead_team, int focus_pid,
                                     uint32_t my_intent, int my_obj, int pref_charger,
                                     bool molotov_now, uint32_t drone_mode, uint32_t alert_flags) {
    uint32_t lt = (lead_team >= 0 && lead_team < 3) ? static_cast<uint32_t>(lead_team) : 3u;
    uint32_t fp = (focus_pid >= 0 && focus_pid < 12) ? static_cast<uint32_t>(focus_pid + 1) : 0u;
    uint32_t obj = (my_obj >= 0 && my_obj <= 7) ? static_cast<uint32_t>(my_obj) : 7u;
    uint32_t pc = (pref_charger >= 0 && pref_charger < 3) ? static_cast<uint32_t>(pref_charger) : 3u;
    return ((macro_mode & 0x7u) << 21)
         | ((lt & 0x3u) << 19)
         | ((fp & 0xFu) << 15)
         | ((my_intent & 0x7u) << 12)
         | ((obj & 0x7u) << 9)
         | ((pc & 0x3u) << 7)
         | ((molotov_now ? 1u : 0u) << 6)
         | ((drone_mode & 0x7u) << 3)
         | (alert_flags & 0x7u);
}

inline MemberBoardView decode_member_board(uint32_t w, int my_team) {
    MemberBoardView v;
    if (w == 0u) return v;
    v.valid = true;
    v.my_intent = (w >> 21) & 0x7u;
    v.my_obj = static_cast<int>((w >> 18) & 0x7u);
    int tp = static_cast<int>((w >> 14) & 0xFu) - 1;
    v.target_pid = (tp >= 0 && tp < 12 && tp / 4 != my_team) ? tp : -1;
    v.need_escort = ((w >> 13) & 0x1u) != 0u;
    v.molotov_now = ((w >> 12) & 0x1u) != 0u;
    v.alert_x = static_cast<int>((w >> 6) & 0x3Fu);
    v.alert_y = static_cast<int>(w & 0x3Fu);
    v.has_alert = (v.alert_x > 0 && v.alert_x < 60 && v.alert_y > 0 && v.alert_y < 60);
    return v;
}

inline uint32_t encode_member_board(uint32_t intent, int obj, int target_pid,
                                    bool need_escort, bool molotov_now, int ax, int ay) {
    uint32_t u_obj = (obj >= 0 && obj <= 7) ? static_cast<uint32_t>(obj) : 7u;
    uint32_t u_tp = (target_pid >= 0 && target_pid < 12) ? static_cast<uint32_t>(target_pid + 1) : 0u;
    uint32_t u_ax = (ax > 0 && ax < 60 && ay > 0 && ay < 60) ? static_cast<uint32_t>(ax) : 63u;
    uint32_t u_ay = (ax > 0 && ax < 60 && ay > 0 && ay < 60) ? static_cast<uint32_t>(ay) : 63u;
    return ((intent & 0x7u) << 21)
         | ((u_obj & 0x7u) << 18)
         | ((u_tp & 0xFu) << 14)
         | ((need_escort ? 1u : 0u) << 13)
         | ((molotov_now ? 1u : 0u) << 12)
         | ((u_ax & 0x3Fu) << 6)
         | (u_ay & 0x3Fu);
}

// ======================== Per-Seat Fog-Legal Tactical Memory ========================
struct RichEnemyTrack {
    bool valid = false;
    double x = 0.0, y = 0.0;
    double vx = 0.0, vy = 0.0;
    int last_seen_tick = -9999;
    int last_clue_tick = -9999;
    double clue_x = 0.0, clue_y = 0.0;
    int carrying_bat = -1;
    int prev_bow_charge = 0;
    int dash_cd_est = 0;
    int fire_cd_est = 0;
};

struct DroppedBatClue {
    bool valid = false;
    double x = 0.0, y = 0.0;
    double charge_est = 80.0;
    bool friendly_staged = false;
    bool self_thrown = false;
    int tick = -9999;
};

struct SeatState {
    int initialized_pid = -1;
    int last_tick = -1;
    std::string map_id;

    ChargerFields charger_fields;
    std::array<RichEnemyTrack, 12> enemies{};
    std::array<DroppedBatClue, 4> known_ground_bats{};

    std::array<Vec2, 6> pos_hist{};
    int hist_len = 0;
    bool had_move_intent = false;
    int stuck_escape_ticks = 0;
    double escape_sign = 1.0;

    std::array<int, 3> charger_enemy_tick{{-9999, -9999, -9999}};
    int sticky_pref_charger = -1;

    void reset(const Engine& eng, int my_pid) {
        initialized_pid = my_pid;
        last_tick = eng.tick;
        map_id = eng.map.id;
        for (auto& e : enemies) e = RichEnemyTrack{};
        for (auto& b : known_ground_bats) b = DroppedBatClue{};
        hist_len = 0;
        had_move_intent = false;
        stuck_escape_ticks = 0;
        escape_sign = (my_pid % 2 == 0) ? 1.0 : -1.0;
        charger_enemy_tick = {-9999, -9999, -9999};
        sticky_pref_charger = -1;
        charger_fields.ensure(eng);
    }

    void update(const Engine& eng, int my_pid) {
        if (initialized_pid != my_pid || eng.tick == 0 || eng.tick < last_tick || map_id != eng.map.id) {
            reset(eng, my_pid);
        }
        int dt_ticks = std::max(1, eng.tick - last_tick);
        last_tick = eng.tick;
        charger_fields.ensure(eng);

        const auto& me = eng.players[my_pid];
        const int team = me.team;

        for (int b = 0; b < 4; ++b) {
            const auto& bat = eng.batteries[b];
            if (bat.loc == BatLoc::Ground && (eng.can_team_see(team, bat.x, bat.y) ||
                (b == 3 && dist2(bat.x, bat.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.05))) {
                const auto& mc = eng.carts[team];
                double c_chg = (mc.battery_id >= 0) ? eng.batteries[mc.battery_id].charge : 0.0;
                Vec2 dep = eng.map.cart_pos(mc.map_slot, std::min(100.0, mc.progress + c_chg * 0.30));
                bool is_fr = (bat.charge >= 78.0 &&
                              (dist(bat.x, bat.y, mc.x, mc.y) <= 4.3 || dist(bat.x, bat.y, dep.x, dep.y) <= 4.3));
                bool was_self = known_ground_bats[b].valid && known_ground_bats[b].self_thrown &&
                                dist(bat.x, bat.y, known_ground_bats[b].x, known_ground_bats[b].y) <= 1.2;
                known_ground_bats[b] = {true, bat.x, bat.y, bat.charge, is_fr, was_self, eng.tick};
            } else if (bat.loc != BatLoc::Hidden && bat.loc != BatLoc::Ground) {
                known_ground_bats[b].valid = false;
            } else if (bat.loc == BatLoc::Hidden && known_ground_bats[b].valid) {
                if (eng.can_team_see(team, known_ground_bats[b].x, known_ground_bats[b].y)) {
                    known_ground_bats[b].valid = false;
                }
            }
        }

        for (int i = 0; i < 12; ++i) {
            const auto& ep = eng.players[i];
            if (ep.team == team) continue;
            auto& tr = enemies[i];
            if (tr.dash_cd_est > 0) tr.dash_cd_est = std::max(0, tr.dash_cd_est - dt_ticks);
            if (tr.fire_cd_est > 0) tr.fire_cd_est = std::max(0, tr.fire_cd_est - dt_ticks);

            if (!ep.alive) {
                if (tr.carrying_bat >= 0 && tr.carrying_bat < 4) {
                    int bid = tr.carrying_bat;
                    if (eng.batteries[bid].loc == BatLoc::Hidden) {
                        if (eng.tick - tr.last_seen_tick <= 80) {
                            known_ground_bats[bid] = {true, tr.x, tr.y, 70.0, false, false, eng.tick};
                        } else if (eng.tick - tr.last_clue_tick <= 80) {
                            known_ground_bats[bid] = {true, tr.clue_x, tr.clue_y, 70.0, false, false, eng.tick};
                        }
                    }
                }
                tr.valid = false;
                tr.carrying_bat = -1;
                tr.prev_bow_charge = 0;
                continue;
            }

            if (eng.can_team_see_player(team, i)) {
                double max_spd = eng.rules.move_speed;
                if (ep.carrying_battery >= 0) max_spd *= eng.rules.carry_speed_mult;
                if (ep.pull_ticks > 0) max_spd *= eng.rules.pull_speed_mult;
                if (ep.bow_charge > 0) max_spd *= eng.rules.bow_charge_speed_mult;
                if (ep.melee_windup_left > 0) max_spd *= eng.rules.melee_move_mult;
                if (ep.stun_ticks > 0) max_spd = 0.0;

                if (ep.dash_ticks_left > 0) {
                    tr.vx = ep.dash_vx * eng.rules.tick_rate;
                    tr.vy = ep.dash_vy * eng.rules.tick_rate;
                    tr.dash_cd_est = eng.rules.dash_cd + 2;
                } else if (tr.valid && (eng.tick - tr.last_seen_tick) == dt_ticks && dt_ticks <= 8) {
                    double dt_s = static_cast<double>(dt_ticks) / eng.rules.tick_rate;
                    double ivx = (ep.x - tr.x) / dt_s;
                    double ivy = (ep.y - tr.y) / dt_s;
                    double ispd = std::hypot(ivx, ivy);
                    if (ispd > 6.8) { ivx *= 6.8 / ispd; ivy *= 6.8 / ispd; }
                    tr.vx = 0.68 * ivx + 0.32 * tr.vx;
                    tr.vy = 0.68 * ivy + 0.32 * tr.vy;
                    double cspd = std::hypot(tr.vx, tr.vy);
                    if (cspd > max_spd + 0.05 && cspd > 1e-6) {
                        tr.vx *= max_spd / cspd;
                        tr.vy *= max_spd / cspd;
                    }
                } else {
                    tr.vx = 0.0;
                    tr.vy = 0.0;
                }

                if (tr.prev_bow_charge > 0 && ep.bow_charge == 0 && ep.stun_ticks == 0 && ep.melee_windup_left == 0) {
                    tr.fire_cd_est = eng.rules.bow_cd;
                }
                tr.prev_bow_charge = ep.bow_charge;
                tr.x = ep.x;
                tr.y = ep.y;
                tr.last_seen_tick = eng.tick;
                tr.clue_x = ep.x;
                tr.clue_y = ep.y;
                tr.last_clue_tick = eng.tick;
                tr.valid = true;

                for (size_t c = 0; c < eng.chargers.size() && c < 3; ++c) {
                    if (dist(ep.x, ep.y, eng.chargers[c].x, eng.chargers[c].y) <= 9.0) {
                        charger_enemy_tick[c] = eng.tick;
                    }
                }
            }
            tr.carrying_bat = ep.carrying_battery;
        }

        for (const auto& sr : eng.sounds) {
            if (sr.team == team || sr.kind == "drone") continue;
            for (size_t c = 0; c < eng.chargers.size() && c < 3; ++c) {
                if (dist(sr.x, sr.y, eng.chargers[c].x, eng.chargers[c].y) <= 8.5) {
                    charger_enemy_tick[c] = eng.tick;
                }
            }
            if (sr.kind == "battery" && sr.ttl >= 12) {
                int carrier_pid = -1;
                int cnt = 0;
                for (int s = 0; s < 4; ++s) {
                    int pid = sr.team * 4 + s;
                    if (eng.players[pid].alive && eng.players[pid].carrying_battery >= 0) {
                        carrier_pid = pid;
                        cnt++;
                    }
                }
                if (cnt == 1 && carrier_pid >= 0) {
                    enemies[carrier_pid].clue_x = sr.x;
                    enemies[carrier_pid].clue_y = sr.y;
                    enemies[carrier_pid].last_clue_tick = eng.tick;
                }
            }
        }

        if (me.alive && me.stun_ticks == 0) {
            if (hist_len < 6) {
                pos_hist[hist_len++] = {me.x, me.y};
            } else {
                for (int k = 0; k < 5; ++k) pos_hist[k] = pos_hist[k + 1];
                pos_hist[5] = {me.x, me.y};
            }
            if (had_move_intent && hist_len >= 3) {
                double moved = dist(pos_hist[hist_len - 1].x, pos_hist[hist_len - 1].y,
                                    pos_hist[hist_len - 3].x, pos_hist[hist_len - 3].y);
                if (moved < 0.22) {
                    stuck_escape_ticks = 8;
                    escape_sign = -escape_sign;
                }
            }
            if (stuck_escape_ticks > 0) stuck_escape_ticks = std::max(0, stuck_escape_ticks - dt_ticks);
        } else {
            hist_len = 0;
            stuck_escape_ticks = 0;
        }
    }
};

// ======================== Geometry, Physics, Cover Routing & Ballistics ========================

inline Vec2 snap_walkable(const Engine& eng, double gx, double gy) {
    const double r = eng.rules.player_radius + 0.03;
    gx = std::clamp(gx, 1.2, static_cast<double>(eng.map.width) - 1.2);
    gy = std::clamp(gy, 1.2, static_cast<double>(eng.map.height) - 1.2);
    if (!eng.circle_hits_wall(gx, gy, r) && !eng.map.is_blocked(static_cast<int>(gx), static_cast<int>(gy))) {
        return {gx, gy};
    }
    for (double rad = 0.45; rad <= 4.5; rad += 0.45) {
        for (int k = 0; k < 16; ++k) {
            double ang = k * (2.0 * 3.141592653589793 / 16.0);
            double cx = std::clamp(gx + std::cos(ang) * rad, 1.2, static_cast<double>(eng.map.width) - 1.2);
            double cy = std::clamp(gy + std::sin(ang) * rad, 1.2, static_cast<double>(eng.map.height) - 1.2);
            if (!eng.map.is_blocked(static_cast<int>(cx), static_cast<int>(cy)) &&
                !eng.circle_hits_wall(cx, cy, r)) {
                return {cx, cy};
            }
        }
    }
    return {gx, gy};
}

inline double charger_dist(const Engine& eng, const SeatState& st, int ci, double x, double y) {
    if (ci < 0 || ci >= static_cast<int>(eng.chargers.size())) return 1e9;
    return st.charger_fields.at(eng, ci, x, y);
}

inline Vec2 rotate_vec(Vec2 v, double deg) {
    double rad = deg * (3.141592653589793 / 180.0);
    double c = std::cos(rad), s = std::sin(rad);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

inline bool point_in_fire_hazard(const Engine& eng, double x, double y, int future_tick) {
    const double r_hit = eng.rules.molotov_radius + eng.rules.player_radius + 0.14;
    const double r2 = r_hit * r_hit;
    for (const auto& fp : eng.fire_pools) {
        if (fp.ttl <= future_tick) continue;
        if (dist2(x, y, fp.x, fp.y) <= r2 && eng.has_clear_shot(fp.x, fp.y, x, y)) return true;
    }
    for (const auto& mf : eng.molotovs) {
        int rem = mf.total_ticks - mf.elapsed;
        if (future_tick + 3 >= rem) {
            if (dist2(x, y, mf.tx, mf.ty) <= r2 && eng.has_clear_shot(mf.tx, mf.ty, x, y)) return true;
        }
    }
    return false;
}

// Exact `throw_battery` landing point calculator matching engine.hpp `drop_player_battery`
inline Vec2 sim_throw_battery_land(const Engine& eng, double px, double py, Vec2 dir) {
    Vec2 u = norm_vec(dir.x, dir.y);
    double tx = px, ty = py;
    const int steps = std::max(1, eng.rules.bat_throw_check_steps);
    for (int i = 1; i <= steps; ++i) {
        double cx = px + u.x * (eng.rules.bat_throw_range * i / static_cast<double>(steps));
        double cy = py + u.y * (eng.rules.bat_throw_range * i / static_cast<double>(steps));
        if (eng.circle_hits_wall(cx, cy, eng.rules.bat_throw_check_radius)) break;
        tx = cx; ty = cy;
    }
    return {quantize(tx), quantize(ty)};
}

// Threat-aware cover pathfinding for battery carriers (avoids enemy clear-shot lanes & fire pools!)
inline Vec2 step_safe_carry(const Engine& eng, const NavGrid& nav, const Player& me, double gx, double gy) {
    const int w = eng.map.width, h = eng.map.height;
    const int team = me.team;

    struct ThreatSrc { double x, y; int lv; };
    std::vector<ThreatSrc> srcs;
    for (int i = 0; i < 12; ++i) {
        const auto& ep = eng.players[i];
        if (!ep.alive || ep.team == team || !eng.can_team_see_player(team, i)) continue;
        if (ep.carrying_battery >= 0 || ep.stun_ticks > 0 || ep.exhausted) continue;
        if (dist(me.x, me.y, ep.x, ep.y) <= 22.0) {
            srcs.push_back({ep.x, ep.y, ep.charge_level(eng.rules)});
        }
    }
    if (srcs.empty() && eng.fire_pools.empty() && eng.molotovs.empty()) {
        return step_clear(eng, nav, me, gx, gy);
    }

    static std::vector<float> danger;
    static std::vector<float> gcost;
    static std::vector<int> parent;
    danger.assign(static_cast<size_t>(w * h), 0.0f);

    for (const auto& s : srcs) {
        int x0 = std::max(1, static_cast<int>(s.x - 16.0));
        int x1 = std::min(w - 2, static_cast<int>(s.x + 16.0));
        int y0 = std::max(1, static_cast<int>(s.y - 16.0));
        int y1 = std::min(h - 2, static_cast<int>(s.y + 16.0));
        for (int yy = y0; yy <= y1; ++yy) {
            for (int xx = x0; xx <= x1; ++xx) {
                if (eng.map.is_blocked(xx, yy)) continue;
                double cx = xx + 0.5, cy = yy + 0.5;
                double d = dist(s.x, s.y, cx, cy);
                if (d > 15.8) continue;
                if (d <= 2.6) {
                    danger[yy * w + xx] += 8.0f;
                } else if (eng.has_clear_shot(s.x, s.y, cx, cy)) {
                    float pen = (d <= 6.0 ? 4.5f : 2.6f) + (s.lv >= 2 ? 2.4f : 0.0f);
                    danger[yy * w + xx] += pen;
                }
            }
        }
    }
    for (const auto& fp : eng.fire_pools) {
        int x0 = std::max(1, static_cast<int>(fp.x - 3.5));
        int x1 = std::min(w - 2, static_cast<int>(fp.x + 3.5));
        int y0 = std::max(1, static_cast<int>(fp.y - 3.5));
        int y1 = std::min(h - 2, static_cast<int>(fp.y + 3.5));
        for (int yy = y0; yy <= y1; ++yy) {
            for (int xx = x0; xx <= x1; ++xx) {
                if (!eng.map.is_blocked(xx, yy) && point_in_fire_hazard(eng, xx + 0.5, yy + 0.5, 0)) {
                    danger[yy * w + xx] += 18.0f;
                }
            }
        }
    }

    int sx = std::clamp(static_cast<int>(me.x), 1, w - 2);
    int sy = std::clamp(static_cast<int>(me.y), 1, h - 2);
    int tx = std::clamp(static_cast<int>(gx), 1, w - 2);
    int ty = std::clamp(static_cast<int>(gy), 1, h - 2);
    static const int DX[8] = {1, -1, 0, 0, 1, -1, 1, -1};
    static const int DY[8] = {0, 0, 1, -1, 1, 1, -1, -1};

    if (eng.map.is_blocked(tx, ty)) {
        for (int k = 0; k < 8; ++k) {
            if (!eng.map.is_blocked(tx + DX[k], ty + DY[k])) { tx += DX[k]; ty += DY[k]; break; }
        }
    }
    if (eng.map.is_blocked(sx, sy)) {
        for (int k = 0; k < 8; ++k) {
            if (!eng.map.is_blocked(sx + DX[k], sy + DY[k])) { sx += DX[k]; sy += DY[k]; break; }
        }
    }
    int start_idx = sy * w + sx;
    int goal_idx = ty * w + tx;
    if (start_idx == goal_idx) return step_clear(eng, nav, me, gx, gy);

    gcost.assign(static_cast<size_t>(w * h), 1e9f);
    parent.assign(static_cast<size_t>(w * h), -1);
    using QN = std::pair<float, int>;
    std::priority_queue<QN, std::vector<QN>, std::greater<QN>> pq;

    auto heur = [&](int x, int y) -> float {
        float dx = static_cast<float>(std::abs(x - sx));
        float dy = static_cast<float>(std::abs(y - sy));
        return std::max(dx, dy) + 0.41421356f * std::min(dx, dy);
    };

    gcost[goal_idx] = 0.0f;
    parent[goal_idx] = goal_idx;
    pq.push({heur(tx, ty), goal_idx});

    bool reached = false;
    while (!pq.empty()) {
        auto [fc, cur] = pq.top();
        pq.pop();
        if (cur == start_idx) { reached = true; break; }
        int cx = cur % w, cy = cur / w;
        if (fc - heur(cx, cy) > gcost[cur] + 1e-4f) continue;

        for (int k = 0; k < 8; ++k) {
            int nx = cx + DX[k], ny = cy + DY[k];
            if (nx < 1 || ny < 1 || nx >= w - 1 || ny >= h - 1) continue;
            if (eng.map.is_blocked(nx, ny)) continue;
            if (DX[k] != 0 && DY[k] != 0) {
                if (eng.map.is_blocked(cx + DX[k], cy) || eng.map.is_blocked(cx, cy + DY[k])) continue;
            }
            int ni = ny * w + nx;
            float base_c = (DX[k] != 0 && DY[k] != 0) ? 1.41421356f : 1.0f;
            float ng = gcost[cur] + base_c * (1.0f + 0.45f * danger[ni]);
            if (ng + 1e-5f < gcost[ni]) {
                gcost[ni] = ng;
                parent[ni] = cur;
                pq.push({ng + heur(nx, ny), ni});
            }
        }
    }

    if (!reached || parent[start_idx] < 0) return step_clear(eng, nav, me, gx, gy);

    // Pull safely up to 6 hops ahead without cutting through higher-danger exposed tiles
    int cur = parent[start_idx];
    double wx = (cur % w) + 0.5, wy = (cur / w) + 0.5;
    float start_dng = danger[start_idx];
    int probe = cur;
    for (int hop = 0; hop < 6 && probe >= 0 && probe != goal_idx; ++hop) {
        int nxt = parent[probe];
        if (nxt < 0 || nxt == probe) break;
        double cx = (nxt % w) + 0.5, cy = (nxt / w) + 0.5;
        if (danger[nxt] <= start_dng + 1.0f && walk_clear(eng, me.x, me.y, cx, cy)) {
            wx = cx; wy = cy;
        } else {
            break;
        }
        probe = nxt;
    }

    Vec2 mv = step_clear(eng, nav, me, wx, wy);

    // Anti-lead juke when an armed enemy already has Lv2/Lv3 drawn with clear shot on us!
    for (const auto& s : srcs) {
        if (s.lv >= 2 && dist(me.x, me.y, s.x, s.y) <= 15.4 && eng.has_clear_shot(s.x, s.y, me.x, me.y)) {
            double juke_sgn = (((eng.tick / 8) + me.id) % 2 == 0) ? 1.0 : -1.0;
            Vec2 cand1 = norm_vec(rotate_vec(mv, 26.0 * juke_sgn).x, rotate_vec(mv, 26.0 * juke_sgn).y);
            Vec2 cand2 = norm_vec(rotate_vec(mv, -26.0 * juke_sgn).x, rotate_vec(mv, -26.0 * juke_sgn).y);
            const double stp = (eng.rules.move_speed * eng.rules.carry_speed_mult) / eng.rules.tick_rate;
            double x1 = me.x, y1 = me.y;
            eng.move_with_slide(x1, y1, cand1.x * stp, cand1.y * stp, eng.rules.player_radius);
            if (dist(x1, y1, me.x, me.y) > 0.5 * stp && !point_in_fire_hazard(eng, x1, y1, 0)) {
                mv = cand1;
            } else {
                double x2 = me.x, y2 = me.y;
                eng.move_with_slide(x2, y2, cand2.x * stp, cand2.y * stp, eng.rules.player_radius);
                if (dist(x2, y2, me.x, me.y) > 0.5 * stp && !point_in_fire_hazard(eng, x2, y2, 0)) mv = cand2;
            }
            break;
        }
    }
    return mv;
}

// Find optimal cover-shielded pocket around an enemy cart or foreign charger for 16-tick steal channeling!
inline Vec2 find_best_steal_pocket(const Engine& eng, int my_pid, double cx, double cy,
                                   double interact_r, Vec2 enemy_anchor, int& out_exposed_at_pocket) {
    const auto& me = eng.players[my_pid];
    const int team = me.team;
    const double pr = eng.rules.player_radius + 0.02;

    Vec2 best_pt = snap_walkable(eng, cx, cy);
    double best_sc = 1e9;
    int best_exp = 99;

    static const double RADS[3] = {0.92, 0.72, 0.45};
    for (double rf : RADS) {
        double rad = (interact_r - 0.08) * rf;
        for (int k = 0; k < 16; ++k) {
            double ang = k * (2.0 * 3.141592653589793 / 16.0);
            double px = cx + std::cos(ang) * rad;
            double py = cy + std::sin(ang) * rad;
            if (px < 1.1 || py < 1.1 || px >= eng.map.width - 1.1 || py >= eng.map.height - 1.1) continue;
            if (eng.map.is_blocked(static_cast<int>(px), static_cast<int>(py))) continue;
            if (eng.circle_hits_wall(px, py, pr)) continue;
            if (dist(px, py, cx, cy) > interact_r - 0.05) continue;
            if (point_in_fire_hazard(eng, px, py, 0)) continue;

            int exposed = 0;
            double min_ed = 25.0;
            for (int i = 0; i < 12; ++i) {
                const auto& ep = eng.players[i];
                if (!ep.alive || ep.team == team || !eng.can_team_see_player(team, i)) continue;
                if (ep.carrying_battery >= 0 || ep.stun_ticks > 0 || ep.exhausted) continue;
                double ed = dist(px, py, ep.x, ep.y);
                if (ed <= 14.5 && eng.has_clear_shot(ep.x, ep.y, px, py)) {
                    exposed++;
                    min_ed = std::min(min_ed, ed);
                }
            }
            double d_me = dist(me.x, me.y, px, py);
            double d_anc = dist(px, py, enemy_anchor.x, enemy_anchor.y);
            double sc = exposed * 30.0 - min_ed * 0.5 + d_me * 0.8 - d_anc * 0.35;
            if (sc < best_sc) {
                best_sc = sc;
                best_pt = {px, py};
                best_exp = exposed;
            }
        }
    }
    out_exposed_at_pocket = (best_exp == 99) ? 0 : best_exp;
    return best_pt;
}

inline bool lethal_enemy_aiming_at(const Engine& eng, int my_pid) {
    const auto& me = eng.players[my_pid];
    for (int i = 0; i < 12; ++i) {
        const auto& ep = eng.players[i];
        if (!ep.alive || ep.team == me.team || !eng.can_team_see_player(me.team, i)) continue;
        if (ep.carrying_battery >= 0 || ep.stun_ticks > 0 || ep.exhausted) continue;
        int lv = ep.charge_level(eng.rules);
        double d = dist(me.x, me.y, ep.x, ep.y);
        if (d > 15.5 || !eng.has_clear_shot(ep.x, ep.y, me.x, me.y)) continue;
        if (lv >= 3 || (lv >= 2 && me.hp <= 62.0) || (lv >= 1 && me.hp <= 28.0)) return true;
        if (d <= 2.2 && me.hp <= 40.0) return true;
    }
    return false;
}

// Exact deterministic arrow simulation against moving enemy target `target_pid`
inline bool sim_arrow_hits_player(const Engine& eng, double sx, double sy, double dx, double dy,
                                  double speed, double range, int my_team,
                                  int target_pid, double tvx, double tvy, int& out_hit_tick) {
    Vec2 n = norm_vec(dx, dy);
    if (n.x == 0.0 && n.y == 0.0) return false;
    const auto& r = eng.rules;
    double step_v = speed / static_cast<double>(r.tick_rate);
    double ax = quantize(sx + n.x * r.bow_muzzle_offset);
    double ay = quantize(sy + n.y * r.bow_muzzle_offset);
    double vx = quantize(n.x * step_v);
    double vy = quantize(n.y * step_v);
    double step_len = std::sqrt(vx * vx + vy * vy);
    if (step_len < 1e-6) return false;
    double dist_left = std::max(0.0, range - r.bow_muzzle_offset);
    int sub = std::max(1, static_cast<int>(std::ceil(step_len / r.bow_arrow_substep_max)));

    double tx = eng.players[target_pid].x;
    double ty = eng.players[target_pid].y;
    const double dt = 1.0 / static_cast<double>(r.tick_rate);
    const double hit_r2 = (r.player_radius + r.bow_arrow_hit_radius) * (r.player_radius + r.bow_arrow_hit_radius);
    const double drone_r2 = (r.drone_radius + 0.18) * (r.drone_radius + 0.18);

    for (int t = 0; t < 20; ++t) {
        if (std::fabs(tvx) > 1e-3 || std::fabs(tvy) > 1e-3) {
            eng.move_with_slide(tx, ty, tvx * dt, tvy * dt, r.player_radius);
        }
        for (int s = 0; s < sub; ++s) {
            ax = quantize(ax + vx / sub);
            ay = quantize(ay + vy / sub);
            dist_left -= step_len / sub;
            if (ax < 0.2 || ay < 0.2 || ax >= eng.map.width - 0.2 || ay >= eng.map.height - 0.2 || dist_left <= 0.0) {
                return false;
            }
            for (int dt_team = 0; dt_team < 3; ++dt_team) {
                if (dt_team == my_team || !eng.drones[dt_team].active) continue;
                if (dist2(ax, ay, eng.drones[dt_team].x, eng.drones[dt_team].y) <= drone_r2) {
                    return false;
                }
            }
            if (eng.map.is_blocked(static_cast<int>(ax), static_cast<int>(ay))) {
                return false;
            }
            if (dist2(ax, ay, tx, ty) <= hit_r2) {
                out_hit_tick = t + 1;
                return true;
            }
        }
    }
    return false;
}

inline void lv_stats(const Rules& r, int lv, double& dmg, double& rng, double& spd) {
    if (lv >= 3) { dmg = r.lv3_dmg; rng = r.lv3_range; spd = r.lv3_speed; }
    else if (lv == 2) { dmg = r.lv2_dmg; rng = r.lv2_range; spd = r.lv2_speed; }
    else { dmg = r.lv1_dmg; rng = r.lv1_range; spd = r.lv1_speed; }
}

inline bool find_verified_aim(const Engine& eng, const SeatState& st,
                              double sx, double sy, int my_team, int target_pid, int lv,
                              Vec2& out_aim, int& out_ticks) {
    const auto& ep = eng.players[target_pid];
    double dmg = 0.0, rng = 0.0, spd = 0.0;
    lv_stats(eng.rules, lv, dmg, rng, spd);
    double d = dist(sx, sy, ep.x, ep.y);
    if (d > rng + 0.65) return false;

    const auto& tr = st.enemies[target_pid];
    double tvx = 0.0, tvy = 0.0;
    if (tr.valid && eng.tick - tr.last_seen_tick <= 6) {
        double damp = (ep.dash_ticks_left > 0) ? 0.95 : std::clamp(1.0 - 0.022 * d, 0.65, 0.92);
        tvx = tr.vx * damp;
        tvy = tr.vy * damp;
    }

    double t_est = std::clamp((d - eng.rules.bow_muzzle_offset) / std::max(10.0, spd), 0.0, 0.55);
    double px = ep.x, py = ep.y;
    int sim_steps = static_cast<int>(std::round(t_est * eng.rules.tick_rate));
    for (int k = 0; k < sim_steps; ++k) {
        eng.move_with_slide(px, py, tvx / eng.rules.tick_rate, tvy / eng.rules.tick_rate, eng.rules.player_radius);
    }
    Vec2 base_aim = norm_vec(px - sx, py - sy);
    if (base_aim.x == 0.0 && base_aim.y == 0.0) base_aim = {1.0, 0.0};

    static const double OFFSETS_DEG[] = {0.0, -2.0, 2.0, -4.2, 4.2, -6.8, 6.8, -9.8, 9.8};
    for (double deg : OFFSETS_DEG) {
        Vec2 cand = norm_vec(rotate_vec(base_aim, deg).x, rotate_vec(base_aim, deg).y);
        int ht = 99;
        if (sim_arrow_hits_player(eng, sx, sy, cand.x, cand.y, spd, rng, my_team, target_pid, tvx, tvy, ht)) {
            out_aim = cand;
            out_ticks = ht;
            return true;
        }
    }
    Vec2 direct_aim = norm_vec(ep.x - sx, ep.y - sy);
    static const double DIRECT_DEG[] = {0.0, -2.8, 2.8, -5.5, 5.5};
    for (double deg : DIRECT_DEG) {
        Vec2 cand = norm_vec(rotate_vec(direct_aim, deg).x, rotate_vec(direct_aim, deg).y);
        int ht = 99;
        if (sim_arrow_hits_player(eng, sx, sy, cand.x, cand.y, spd, rng, my_team, target_pid, 0.0, 0.0, ht)) {
            out_aim = cand;
            out_ticks = ht;
            return true;
        }
    }
    return false;
}

struct SimArrowThreat {
    std::array<std::vector<Vec2>, 10> tick_pts;
    double damage = 28.0;
};

inline std::vector<SimArrowThreat> build_arrow_threats(const Engine& eng, int my_pid) {
    std::vector<SimArrowThreat> out;
    const auto& me = eng.players[my_pid];
    const auto& r = eng.rules;
    for (const auto& ar : eng.arrows) {
        if (ar.team == me.team) continue;
        if (dist(ar.x, ar.y, me.x, me.y) > 17.5) continue;
        double step_len = std::hypot(ar.vx, ar.vy);
        if (step_len < 1e-6) continue;
        int sub = std::max(1, static_cast<int>(std::ceil(step_len / r.bow_arrow_substep_max)));
        double ax = ar.x, ay = ar.y, dl = ar.dist_left;
        SimArrowThreat th;
        th.damage = ar.damage;
        bool dead = false;
        bool near_me = false;
        for (int t = 0; t < 10 && !dead; ++t) {
            for (int s = 0; s < sub; ++s) {
                ax = quantize(ax + ar.vx / sub);
                ay = quantize(ay + ar.vy / sub);
                dl -= step_len / sub;
                if (ax < 0.2 || ay < 0.2 || ax >= eng.map.width - 0.2 || ay >= eng.map.height - 0.2 || dl <= 0.0) {
                    dead = true; break;
                }
                if (!ar.is_dragon && eng.map.is_blocked(static_cast<int>(ax), static_cast<int>(ay))) {
                    dead = true; break;
                }
                if (dist2(ax, ay, me.x, me.y) <= 4.5 * 4.5) {
                    th.tick_pts[t].push_back({ax, ay});
                    near_me = true;
                }
            }
        }
        if (near_me) out.push_back(std::move(th));
    }
    return out;
}

inline double eval_move_safety(const Engine& eng, int my_pid, Vec2 dir, bool use_dash,
                               const std::vector<SimArrowThreat>& threats, bool& hits_arrow,
                               double my_obs_vx = 0.0, double my_obs_vy = 0.0) {
    const auto& me = eng.players[my_pid];
    const auto& r = eng.rules;
    const double dt = 1.0 / static_cast<double>(r.tick_rate);
    double x = me.x, y = me.y;
    Vec2 mv = norm_vec(dir.x, dir.y);
    double hit_r2 = (r.player_radius + r.bow_arrow_hit_radius + 0.09) * (r.player_radius + r.bow_arrow_hit_radius + 0.09);
    double penalty = 0.0;
    hits_arrow = false;

    double walk_spd = r.move_speed;
    if (me.carrying_battery >= 0) walk_spd *= r.carry_speed_mult;
    if (me.bow_charge > 0) walk_spd *= r.bow_charge_speed_mult;
    if (me.pull_ticks > 0) walk_spd *= r.pull_speed_mult;

    const double fire_tick_pen = (me.hp <= 48.0) ? 260.0 : 48.0;

    for (int t = 0; t < 8; ++t) {
        if (use_dash && t < r.dash_ticks) {
            eng.move_with_slide(x, y, mv.x * (r.dash_dist / r.dash_ticks), mv.y * (r.dash_dist / r.dash_ticks), r.player_radius);
        } else if (mv.x != 0.0 || mv.y != 0.0) {
            eng.move_with_slide(x, y, mv.x * walk_spd * dt, mv.y * walk_spd * dt, r.player_radius);
        }
        for (const auto& th : threats) {
            for (const auto& pt : th.tick_pts[t]) {
                double d2 = dist2(x, y, pt.x, pt.y);
                if (d2 <= hit_r2) {
                    hits_arrow = true;
                    penalty += 2500.0 + th.damage * 25.0;
                } else if (d2 <= (hit_r2 * 2.3)) {
                    penalty += 40.0;
                }
            }
        }
        if (point_in_fire_hazard(eng, x, y, t)) {
            penalty += fire_tick_pen;
        }
    }

    for (int i = 0; i < 12; ++i) {
        const auto& ep = eng.players[i];
        if (!ep.alive || ep.team == me.team || !eng.can_team_see_player(me.team, i)) continue;
        int elv = ep.charge_level(r);
        if (elv <= 0) continue;
        double ed = dist(x, y, ep.x, ep.y);
        if (ed > 15.8) continue;
        if (!eng.has_clear_shot(ep.x, ep.y, x, y)) continue;
        const bool is_lethal_draw = (elv >= 3 || (elv == 2 && me.hp <= 62.0) || (elv == 1 && me.hp <= 28.0));
        const double danger_w = is_lethal_draw ? 38.0 : 10.0;

        Vec2 eaim = norm_vec(ep.aim_x, ep.aim_y);
        double rx = x - ep.x, ry = y - ep.y;
        if (rx * eaim.x + ry * eaim.y > 0.0) {
            double perp = std::fabs(rx * (-eaim.y) + ry * eaim.x);
            if (perp < 1.20) penalty += danger_w * (1.25 - perp);
        }
        // Also dodge the enemy's predicted lead-aim ray based on our recent velocity!
        if (is_lethal_draw && (std::fabs(my_obs_vx) > 0.3 || std::fabs(my_obs_vy) > 0.3)) {
            double spd = (elv >= 3) ? r.lv3_speed : r.lv2_speed;
            double tfly = std::clamp(dist(me.x, me.y, ep.x, ep.y) / spd, 0.0, 0.45);
            Vec2 lead_ray = norm_vec((me.x + my_obs_vx * tfly * 0.8) - ep.x,
                                     (me.y + my_obs_vy * tfly * 0.8) - ep.y);
            if (rx * lead_ray.x + ry * lead_ray.y > 0.0) {
                double perp_l = std::fabs(rx * (-lead_ray.y) + ry * lead_ray.x);
                if (perp_l < 1.15) penalty += 44.0 * (1.20 - perp_l);
            }
        }
    }
    return penalty;
}

inline double sim_dash_gain(const Engine& eng, const NavGrid& nav, const Player& p,
                            Vec2 dir, double gx, double gy, Vec2& end_pt) {
    Vec2 u = norm_vec(dir.x, dir.y);
    if (u.x == 0.0 && u.y == 0.0) { end_pt = {p.x, p.y}; return 0.0; }
    double x = p.x, y = p.y;
    for (int t = 0; t < eng.rules.dash_ticks; ++t) {
        eng.move_with_slide(x, y, u.x * (eng.rules.dash_dist / eng.rules.dash_ticks),
                            u.y * (eng.rules.dash_dist / eng.rules.dash_ticks), eng.rules.player_radius);
        if (point_in_fire_hazard(eng, x, y, t)) { end_pt = {x, y}; return -10.0; }
    }
    end_pt = {x, y};
    if (dist(p.x, p.y, x, y) < 2.20) return 0.0;
    double d_before = nav.path_dist(p.x, p.y, gx, gy);
    double d_after = nav.path_dist(x, y, gx, gy);
    if (d_before > 1e8 || d_after > 1e8) return dist(p.x, p.y, gx, gy) - dist(x, y, gx, gy);
    return d_before - d_after;
}

// ======================== Macro & Team Coordination Helpers ========================

inline double cart_bat_charge_of(const Engine& eng, int t) {
    int bid = eng.carts[t].battery_id;
    return (bid >= 0 && bid < 4) ? eng.batteries[bid].charge : 0.0;
}

inline double projected_progress(const Engine& eng, int t) {
    return std::min(100.0, eng.carts[t].progress + cart_bat_charge_of(eng, t) * 0.30);
}

inline int pick_lead_enemy(const Engine& eng, int my_team, const CaptainBoardView& cap) {
    if (cap.valid && cap.lead_team >= 0 && cap.lead_team != my_team) {
        return cap.lead_team;
    }
    int best = -1;
    double best_sc = -1e9;
    for (int t = 0; t < 3; ++t) {
        if (t == my_team) continue;
        double sc = eng.carts[t].progress * 1.45 + cart_bat_charge_of(eng, t) * 0.30
                    + eng.team_battery_count(t) * 4.0;
        if (sc > best_sc) { best_sc = sc; best = t; }
    }
    return best;
}

inline bool is_staged_friendly_battery(const Engine& eng, int team, const Battery& b) {
    if (b.loc != BatLoc::Ground || b.charge < 78.0) return false;
    const auto& mc = eng.carts[team];
    double c_chg = cart_bat_charge_of(eng, team);
    Vec2 dep = eng.map.cart_pos(mc.map_slot, std::min(100.0, mc.progress + c_chg * 0.30));
    return (dist(b.x, b.y, mc.x, mc.y) <= 4.3 || dist(b.x, b.y, dep.x, dep.y) <= 4.3);
}

inline bool visible_enemy_near(const Engine& eng, int team, double x, double y, double rad) {
    double r2 = rad * rad;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
        if (dist2(e.x, e.y, x, y) <= r2) return true;
    }
    return false;
}

inline bool ally_claims_object(const Engine& eng, const NavGrid& nav, int my_pid,
                               const CaptainBoardView& cap,
                               const std::array<MemberBoardView, 4>& mem_views,
                               uint32_t intent_kind, int obj_id, double obj_x, double obj_y) {
    const auto& me = eng.players[my_pid];
    const int team = me.team;
    double my_d = nav.path_dist(me.x, me.y, obj_x, obj_y);

    for (int s = 0; s < 4; ++s) {
        if (s == me.slot) continue;
        const auto& ally = eng.players[team * 4 + s];
        if (!ally.alive) continue;
        double ad = nav.path_dist(ally.x, ally.y, obj_x, obj_y);

        bool claimed = false;
        if (s == 0 && cap.valid && cap.my_intent == intent_kind && cap.my_obj == obj_id) claimed = true;
        if (s > 0 && mem_views[s].valid && mem_views[s].my_intent == intent_kind && mem_views[s].my_obj == obj_id) claimed = true;

        if (claimed && ad <= my_d + 3.5) return true;
        if (ally.carrying_battery < 0 && intent_kind == INTENT_TAKE_GROUND_BAT && ad + 2.5 < my_d && ad < 4.5) return true;
    }
    return false;
}

// ======================== Captain Drone Controller (When Running Slot 0) ========================
inline uint32_t control_captain_drone(const Engine& eng, int team,
                                      const std::array<MemberBoardView, 4>& mem_views, Action& a) {
    const auto& dr = eng.drones[team];
    if (!dr.active) {
        if (dr.cd <= 1 && eng.players[team * 4].alive) a.drone_deploy = true;
        return 0u;
    }

    Vec2 target = eng.map.center_battery;
    uint32_t dmode = 1u;

    if (eng.tick < 130 && eng.batteries[3].loc == BatLoc::Ground) {
        target = eng.map.center_battery;
        dmode = 1u;
    } else {
        bool picked = false;
        // Priority: guard our own charging battery when >= 55% charged!
        for (size_t c = 0; c < eng.chargers.size(); ++c) {
            const auto& ch = eng.chargers[c];
            if (ch.battery_id >= 0 && ch.last_team == team &&
                eng.batteries[ch.battery_id].charge >= 55.0) {
                target = {ch.x, ch.y};
                dmode = static_cast<uint32_t>(3 + c);
                picked = true;
                break;
            }
        }
        for (int s = 1; s < 4 && !picked; ++s) {
            const auto& ally = eng.players[team * 4 + s];
            if (ally.alive && (mem_views[s].need_escort || ally.carrying_battery >= 0) &&
                dist(ally.x, ally.y, eng.carts[team].x, eng.carts[team].y) > 7.0) {
                target = {ally.x, ally.y};
                dmode = 7u;
                picked = true;
                break;
            }
            if (mem_views[s].has_alert) {
                target = {mem_views[s].alert_x + 0.5, mem_views[s].alert_y + 0.5};
                dmode = 7u;
                picked = true;
                break;
            }
        }
        if (!picked) {
            int lead_e = -1; double bp = -1.0;
            for (int et = 0; et < 3; ++et) {
                if (et != team && eng.carts[et].progress > bp) { bp = eng.carts[et].progress; lead_e = et; }
            }
            int phase = (eng.tick / 64) % 3;
            if (phase == 0 && lead_e >= 0) {
                target = {eng.carts[lead_e].x, eng.carts[lead_e].y};
                dmode = 6u;
            } else {
                int best_c = -1; double bsc = 1e9;
                for (size_t c = 0; c < eng.chargers.size(); ++c) {
                    double sc = dist(eng.carts[team].x, eng.carts[team].y, eng.chargers[c].x, eng.chargers[c].y)
                                - (eng.chargers[c].battery_id >= 0 ? 12.0 : 0.0);
                    if (sc < bsc) { bsc = sc; best_c = static_cast<int>(c); }
                }
                if (best_c >= 0) {
                    target = {eng.chargers[best_c].x, eng.chargers[best_c].y};
                    dmode = static_cast<uint32_t>(3 + best_c);
                }
            }
        }
    }

    Vec2 best_pos = target;
    double best_val = -1e9;
    for (int dy = -5; dy <= 5; ++dy) {
        for (int dx = -5; dx <= 5; ++dx) {
            double cx = std::floor(target.x) + dx + 0.5;
            double cy = std::floor(target.y) + dy + 0.5;
            if (cx < 1.5 || cy < 1.5 || cx >= eng.map.width - 1.5 || cy >= eng.map.height - 1.5) continue;
            if (eng.map.is_blocked(static_cast<int>(cx), static_cast<int>(cy))) continue;
            double d_tar = dist(cx, cy, target.x, target.y);
            if (d_tar > 5.8) continue;
            double val = -d_tar * 0.6;
            for (int i = 0; i < 12; ++i) {
                const auto& ep = eng.players[i];
                if (!ep.alive || ep.team == team || !eng.can_team_see_player(team, i)) continue;
                double de = dist(cx, cy, ep.x, ep.y);
                if (de <= 15.5 && eng.has_clear_shot(ep.x, ep.y, cx, cy)) {
                    val -= (16.5 - de) * 4.0;
                } else if (de <= 7.4) {
                    val += 6.0;
                }
            }
            if (val > best_val) { best_val = val; best_pos = {cx, cy}; }
        }
    }
    if (dr.wall_hover_ticks >= 7) {
        for (int rad = 1; rad <= 4; ++rad) {
            bool found = false;
            for (int dy = -rad; dy <= rad && !found; ++dy) {
                for (int dx = -rad; dx <= rad && !found; ++dx) {
                    int nx = std::clamp(static_cast<int>(dr.x) + dx, 1, eng.map.width - 2);
                    int ny = std::clamp(static_cast<int>(dr.y) + dy, 1, eng.map.height - 2);
                    if (!eng.map.is_blocked(nx, ny)) {
                        best_pos = {nx + 0.5, ny + 0.5};
                        found = true;
                    }
                }
            }
            if (found) break;
        }
    }

    if (dist(dr.x, dr.y, best_pos.x, best_pos.y) > 0.25) {
        Vec2 mv = norm_vec(best_pos.x - dr.x, best_pos.y - dr.y);
        a.drone_mx = mv.x;
        a.drone_my = mv.y;
    }
    return dmode;
}

// ======================== Main Per-Seat Decision Entry ========================

inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    static SeatState st;
    st.update(eng, my_pid);

    Action a;
    const auto& me = eng.players[my_pid];
    const int team = me.team;
    const auto& r = eng.rules;
    const auto& my_cart = eng.carts[team];
    const int n_ch = static_cast<int>(eng.chargers.size());

    // 1. Decode TeamBoard
    CaptainBoardView cap = (me.slot == 0)
        ? CaptainBoardView{}
        : decode_captain_board(board.get(0), team, n_ch);
    std::array<MemberBoardView, 4> mem_views{};
    for (int s = 1; s < 4; ++s) {
        if (s != me.slot) mem_views[s] = decode_member_board(board.get(s), team);
    }

    uint32_t drone_mode_out = 0u;
    if (me.slot == 0) {
        drone_mode_out = control_captain_drone(eng, team, mem_views, a);
    }

    int alert_x_out = 63, alert_y_out = 63;
    for (int i = 0; i < 12; ++i) {
        const auto& ep = eng.players[i];
        if (!ep.alive || ep.team == team) continue;
        if (ep.carrying_battery >= 0) {
            if (eng.can_team_see_player(team, i)) {
                alert_x_out = std::clamp(static_cast<int>(ep.x), 1, 59);
                alert_y_out = std::clamp(static_cast<int>(ep.y), 1, 59);
                break;
            } else if (eng.tick - st.enemies[i].last_clue_tick <= 36) {
                alert_x_out = std::clamp(static_cast<int>(st.enemies[i].clue_x), 1, 59);
                alert_y_out = std::clamp(static_cast<int>(st.enemies[i].clue_y), 1, 59);
                break;
            }
        }
    }
    if (alert_x_out == 63) {
        for (int b = 0; b < 4; ++b) {
            if (st.known_ground_bats[b].valid && !st.known_ground_bats[b].friendly_staged &&
                !st.known_ground_bats[b].self_thrown && eng.tick - st.known_ground_bats[b].tick <= 90) {
                alert_x_out = std::clamp(static_cast<int>(st.known_ground_bats[b].x), 1, 59);
                alert_y_out = std::clamp(static_cast<int>(st.known_ground_bats[b].y), 1, 59);
                break;
            }
        }
    }

    int lead_enemy = pick_lead_enemy(eng, team, cap);
    double my_cart_chg = cart_bat_charge_of(eng, team);
    bool my_cart_empty = (my_cart.battery_id < 0);
    bool my_cart_powerless = (my_cart_empty || my_cart_chg <= 1.0);
    bool enemy_near_own_cart = visible_enemy_near(eng, team, my_cart.x, my_cart.y, 6.0);

    uint32_t macro = cap.valid ? cap.macro_mode : MACRO_NORMAL;
    if (!cap.valid) {
        if (eng.tick < 125 && eng.batteries[3].loc == BatLoc::Ground) macro = MACRO_OPENING;
        else if (my_cart.progress >= 72.0 && !my_cart_powerless) macro = MACRO_ENDGAME_LOCK;
        else if (my_cart_powerless) macro = MACRO_NEED_BATTERY;
        else if (enemy_near_own_cart && !my_cart_powerless) macro = MACRO_DEFEND_CART;
        else if (lead_enemy >= 0 && projected_progress(eng, lead_enemy) > projected_progress(eng, team) + 5.0)
            macro = MACRO_PRESSURE_LEADER;
        else macro = MACRO_NORMAL;
    }

    if (!me.alive) {
        st.had_move_intent = false;
        if (me.slot == 0) {
            board.set(encode_captain_board(macro, lead_enemy, -1, INTENT_DEAD, 7, -1, false, drone_mode_out, 0u));
        } else {
            board.set(encode_member_board(INTENT_DEAD, 7, -1, false, false, alert_x_out, alert_y_out));
        }
        return a;
    }

    // 2. Scan visible enemies & score combat targets
    int best_enemy = -1;
    double best_enemy_score = 1e9;
    int urgent_stealer = -1;
    int own_charger_threat_enemy = -1;

    for (int i = 0; i < 12; ++i) {
        const auto& ep = eng.players[i];
        if (!ep.alive || ep.team == team || !eng.can_team_see_player(team, i)) continue;
        double d = dist(me.x, me.y, ep.x, ep.y);

        bool stealing_ours = false;
        if (ep.pull_ticks > 0) {
            if (ep.pull_target_cart == team) stealing_ours = true;
            if (ep.pull_target_charger >= 0 && ep.pull_target_charger < n_ch &&
                eng.chargers[ep.pull_target_charger].last_team == team) {
                stealing_ours = true;
            }
        }
        if (stealing_ours && d <= 16.5) urgent_stealer = i;

        for (int c = 0; c < n_ch; ++c) {
            if (eng.chargers[c].battery_id >= 0 && eng.chargers[c].last_team == team &&
                dist(ep.x, ep.y, eng.chargers[c].x, eng.chargers[c].y) <= 8.5) {
                own_charger_threat_enemy = i;
            }
        }

        Vec2 tmp_aim; int tmp_t = 99;
        bool can_hit_lv3 = (d <= 15.6) && find_verified_aim(eng, st, me.x, me.y, team, i, 3, tmp_aim, tmp_t);

        double sc = d;
        if (can_hit_lv3) sc -= 5.5;
        if (stealing_ours) sc -= 20.0;
        if (ep.carrying_battery >= 0) sc -= 8.0;
        if (cap.valid && cap.focus_pid == i) sc -= 4.5;
        for (int s = 1; s < 4; ++s) {
            if (s != me.slot && mem_views[s].valid && mem_views[s].target_pid == i) sc -= 2.5;
        }
        if (ep.hp <= 28.0 && d <= 8.5) sc -= 6.5;
        else if (ep.hp <= 62.0 && d <= 12.1) sc -= 5.0;
        if (ep.stun_ticks > 0 || ep.exhausted || ep.pull_ticks > 0) sc -= 3.5;
        if (dist(ep.x, ep.y, my_cart.x, my_cart.y) <= 7.0) sc -= 4.0;
        if (ep.team == lead_enemy) sc -= 1.5;

        if (sc < best_enemy_score) {
            best_enemy_score = sc;
            best_enemy = i;
        }
    }

    int vis_drone_team = -1;
    for (int et = 0; et < 3; ++et) {
        if (et == team || !eng.drones[et].active) continue;
        if (eng.can_team_see(team, eng.drones[et].x, eng.drones[et].y) &&
            dist(me.x, me.y, eng.drones[et].x, eng.drones[et].y) <= 12.0 &&
            eng.has_clear_shot(me.x, me.y, eng.drones[et].x, eng.drones[et].y)) {
            vis_drone_team = et;
            break;
        }
    }

    // 3. Macro Objective & Battery Logistics State Machine
    uint32_t my_intent = INTENT_FIGHT_ESCORT;
    int my_obj = 7;
    bool need_escort_out = false;
    Vec2 goal = snap_walkable(eng, my_cart.x, my_cart.y);
    bool want_sprint_dash = false;
    bool hard_commit_goal = false;
    bool suppress_charge_slowdown = false;

    auto put_or_swap_own_cart = [&]() {
        if (my_cart.battery_id < 0) a.put_battery = true;
        else a.swap_battery = true;
    };

    // Sticky safe empty charger selector (avoids running across the map into enemy spawn charger!)
    auto pick_best_empty_charger = [&](double from_x, double from_y) -> int {
        if (cap.valid && cap.pref_charger >= 0 && cap.pref_charger < n_ch &&
            eng.chargers[cap.pref_charger].battery_id < 0 &&
            charger_dist(eng, st, cap.pref_charger, my_cart.x, my_cart.y) <= 28.0) {
            return cap.pref_charger;
        }
        int best_c = -1;
        double best_sc = 1e9;
        for (int c = 0; c < n_ch; ++c) {
            if (eng.chargers[c].battery_id >= 0) continue;
            double d_me = charger_dist(eng, st, c, from_x, from_y);
            double d_cart = charger_dist(eng, st, c, my_cart.x, my_cart.y);
            if (d_cart > 30.0 && d_me > 16.0) continue; // Avoid suicidal far-opposite charger!
            double danger = (eng.tick - st.charger_enemy_tick[c] <= 80) ? 10.0 : 0.0;
            double hyst = (c == st.sticky_pref_charger) ? -3.0 : 0.0;
            double sc = d_me * 0.65 + d_cart * 0.35 + danger + hyst;
            if (sc < best_sc) { best_sc = sc; best_c = c; }
        }
        if (best_c >= 0) st.sticky_pref_charger = best_c;
        return best_c;
    };

    if (me.carrying_battery >= 0) {
        const int bid = me.carrying_battery;
        const auto& bat = eng.batteries[bid];
        need_escort_out = (me.hp <= 65.0 || best_enemy >= 0);
        hard_commit_goal = true;

        // Unified Strong-Opponent Staging Hysteresis (#22):
        //   <= 32% cart charge (or enemy within 10 tiles & <=40%): direct swap_battery onto own cart!
        //   > 35% cart charge AND 10 tiles clear of enemies: stage <= 2.2 tiles ahead of own cart along track!
        Vec2 near_stage_raw = eng.map.cart_pos(my_cart.map_slot,
                                               std::min(100.0, my_cart.progress + std::min(my_cart_chg, 22.0) * 0.25));
        Vec2 near_stage_pos = snap_walkable(eng, near_stage_raw.x, near_stage_raw.y);
        bool stage_area_clear = !visible_enemy_near(eng, team, my_cart.x, my_cart.y, 10.0) &&
                                !visible_enemy_near(eng, team, near_stage_pos.x, near_stage_pos.y, 10.0);

        bool want_stage_near_cart = false;
        if (my_cart_empty && bat.charge >= 3.0) {
            my_intent = INTENT_DELIVER_CART;
            goal = snap_walkable(eng, my_cart.x, my_cart.y);
        } else if (!my_cart_empty && bat.charge >= 48.0 &&
                   (my_cart_chg <= 32.0 || (!stage_area_clear && my_cart_chg <= 42.0 && bat.charge >= my_cart_chg + 28.0))) {
            my_intent = INTENT_DELIVER_CART;
            goal = snap_walkable(eng, my_cart.x, my_cart.y);
        } else if (bat.charge >= 80.0 && !my_cart_empty && my_cart_chg > 35.0 && stage_area_clear) {
            my_intent = INTENT_DELIVER_CART;
            goal = near_stage_pos;
            want_stage_near_cart = true;
        } else if (bat.charge < 80.0) {
            int ec = pick_best_empty_charger(me.x, me.y);
            if (ec >= 0) {
                my_intent = INTENT_USE_CHARGER;
                my_obj = ec;
                goal = snap_walkable(eng, eng.chargers[ec].x, eng.chargers[ec].y);
            } else {
                my_intent = INTENT_DELIVER_CART;
                goal = snap_walkable(eng, my_cart.x, my_cart.y);
            }
        } else {
            my_intent = INTENT_DELIVER_CART;
            Vec2 to_base = norm_vec(eng.map.bases[my_cart.map_slot].x - my_cart.x,
                                    eng.map.bases[my_cart.map_slot].y - my_cart.y);
            goal = snap_walkable(eng, my_cart.x + to_base.x * 1.3, my_cart.y + to_base.y * 1.3);
        }

        // 3a. Emergency low-HP battery throw relay to healthy nearby teammate
        bool did_throw_or_drop = false;
        if (me.bat_debounce_cd == 0 && me.hp <= 42.0 && best_enemy >= 0) {
            int best_ally = -1;
            double best_ad = 4.6;
            for (int s = 0; s < 4; ++s) {
                int mid = team * 4 + s;
                if (mid == my_pid) continue;
                const auto& m = eng.players[mid];
                if (!m.alive || m.carrying_battery >= 0 || m.hp < 55.0) continue;
                double d = dist(me.x, me.y, m.x, m.y);
                if (d >= 1.4 && d < best_ad && eng.has_clear_shot(me.x, me.y, m.x, m.y)) {
                    best_ad = d;
                    best_ally = mid;
                }
            }
            if (best_ally >= 0) {
                Vec2 dir = norm_vec(eng.players[best_ally].x - me.x, eng.players[best_ally].y - me.y);
                a.aim_x = dir.x; a.aim_y = dir.y;
                a.throw_battery = true;
                did_throw_or_drop = true;
            }
        }

        // 3b. Pursuit Self-Defense Forward Throw OR Safe Express Leapfrog!
        if (!did_throw_or_drop && me.bat_debounce_cd == 0 && dist(me.x, me.y, goal.x, goal.y) >= 5.2) {
            Vec2 route_dir = step_safe_carry(eng, nav, me, goal.x, goal.y);
            Vec2 land = sim_throw_battery_land(eng, me.x, me.y, route_dir);
            double throw_d = dist(me.x, me.y, land.x, land.y);
            double g_before = nav.path_dist(me.x, me.y, goal.x, goal.y);
            double g_after  = nav.path_dist(land.x, land.y, goal.x, goal.y);

            if (throw_d >= 2.75 && g_after + 2.4 < g_before && !point_in_fire_hazard(eng, land.x, land.y, 0)) {
                // Check enemy distance to `land`
                double min_enemy_to_land = 999.0;
                for (int i = 0; i < 12; ++i) {
                    const auto& ep = eng.players[i];
                    if (!ep.alive || ep.team == team || !eng.can_team_see_player(team, i)) continue;
                    min_enemy_to_land = std::min(min_enemy_to_land, dist(ep.x, ep.y, land.x, land.y));
                }

                // Case 1: Armed pursuer threatening our life while no ally is escorting -> throw forward toward home & turn to fight/dodge!
                bool under_pursuit = false;
                if (best_enemy >= 0) {
                    const auto& ep = eng.players[best_enemy];
                    double ed = dist(me.x, me.y, ep.x, ep.y);
                    bool ally_close = false;
                    for (int s = 0; s < 4; ++s) {
                        int mid = team * 4 + s;
                        if (mid != my_pid && eng.players[mid].alive &&
                            dist(eng.players[mid].x, eng.players[mid].y, me.x, me.y) <= 5.8) {
                            ally_close = true; break;
                        }
                    }
                    if (!ally_close && ep.carrying_battery < 0 && ep.stun_ticks == 0 && !ep.exhausted &&
                        ed <= 10.5 && eng.has_clear_shot(ep.x, ep.y, me.x, me.y) &&
                        (ep.charge_level(r) >= 2 || me.hp <= 65.0 || ed <= 6.5) &&
                        min_enemy_to_land >= throw_d + 3.2) {
                        under_pursuit = true;
                    }
                }

                if (under_pursuit) {
                    a.aim_x = route_dir.x;
                    a.aim_y = route_dir.y;
                    a.throw_battery = true;
                    st.known_ground_bats[bid] = {true, land.x, land.y, bat.charge, false, true, eng.tick};
                    did_throw_or_drop = true;
                }
            }
        }

        // 3c. Execute Put / Swap / Stage Drop at destination
        if (!did_throw_or_drop && me.bat_debounce_cd == 0) {
            if (my_intent == INTENT_USE_CHARGER && my_obj >= 0 && my_obj < n_ch) {
                if (dist(me.x, me.y, eng.chargers[my_obj].x, eng.chargers[my_obj].y) <= r.station_r) {
                    a.put_battery = true;
                }
            } else if (want_stage_near_cart) {
                if (dist(me.x, me.y, near_stage_pos.x, near_stage_pos.y) <= 1.15) {
                    a.drop_battery = true;
                    st.known_ground_bats[bid] = {true, me.x, me.y, bat.charge, true, false, eng.tick};
                }
            } else if (dist(me.x, me.y, my_cart.x, my_cart.y) <= r.cart_interact_r) {
                if (my_cart_empty || my_cart_chg <= 35.0 ||
                    (!stage_area_clear && my_cart_chg <= 42.0 && bat.charge >= my_cart_chg + 28.0)) {
                    put_or_swap_own_cart();
                }
            }
        }
    } else {
        // ==================== Empty-Handed Macro Objective Selection ====================
        const bool is_slot1 = (me.slot == 1);
        const bool is_slot2 = (me.slot == 2);
        const bool is_slot3 = (me.slot == 3);
        const bool is_slot0 = (me.slot == 0);

        int team_carriers = 0;
        for (int s = 0; s < 4; ++s) {
            if (eng.players[team * 4 + s].alive && eng.players[team * 4 + s].carrying_battery >= 0) team_carriers++;
        }

        // Priority 0: Re-claim our own self-thrown leapfrog/defense battery (unless an enemy is standing right on us and we should finish our Lv3 shot first!)
        int self_thrown_bid = -1;
        for (int bid = 0; bid < 4; ++bid) {
            if (st.known_ground_bats[bid].valid && st.known_ground_bats[bid].self_thrown &&
                (eng.batteries[bid].loc == BatLoc::Ground || eng.batteries[bid].loc == BatLoc::Hidden) &&
                eng.tick - st.known_ground_bats[bid].tick <= 100) {
                bool fighting_pursuer = (best_enemy >= 0 &&
                                         dist(me.x, me.y, eng.players[best_enemy].x, eng.players[best_enemy].y) <= 11.0 &&
                                         eng.tick - st.known_ground_bats[bid].tick <= 28 &&
                                         !visible_enemy_near(eng, team, st.known_ground_bats[bid].x, st.known_ground_bats[bid].y, 4.0));
                if (!fighting_pursuer) {
                    self_thrown_bid = bid;
                    break;
                }
            }
        }

        // Priority 0b: Pick up staged friendly spare battery when cart <= 12% or threatened!
        int urgent_staged_bat = -1;
        Vec2 urgent_staged_pos{0.0, 0.0};
        for (int bid = 0; bid < 4; ++bid) {
            const auto& b = eng.batteries[bid];
            bool cand_ok = false;
            Vec2 bpos{0.0, 0.0};
            if (is_staged_friendly_battery(eng, team, b)) {
                cand_ok = true; bpos = {b.x, b.y};
            } else if (b.loc == BatLoc::Hidden && st.known_ground_bats[bid].valid &&
                       st.known_ground_bats[bid].friendly_staged) {
                cand_ok = true; bpos = {st.known_ground_bats[bid].x, st.known_ground_bats[bid].y};
            }
            if (!cand_ok) continue;

            bool enemy_steal_risk = visible_enemy_near(eng, team, bpos.x, bpos.y, 10.0);
            bool need_swap_now = (my_cart_empty || my_cart_chg <= 26.0);
            if (need_swap_now || enemy_steal_risk) {
                double my_d = dist(me.x, me.y, bpos.x, bpos.y);
                bool closer_ally = false;
                for (int s : {3, 0, 2, 1}) {
                    if (s == me.slot) continue;
                    const auto& al = eng.players[team * 4 + s];
                    if (al.alive && al.carrying_battery < 0 && dist(al.x, al.y, bpos.x, bpos.y) + 1.5 < my_d) {
                        closer_ally = true; break;
                    }
                }
                if (!closer_ally || my_d <= 2.8) {
                    urgent_staged_bat = bid;
                    urgent_staged_pos = bpos;
                }
            }
        }

        const auto& b3 = eng.batteries[3];
        bool b3_at_center = (b3.loc == BatLoc::Ground &&
                             dist2(b3.x, b3.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.25);

        if (self_thrown_bid >= 0) {
            Vec2 tp = snap_walkable(eng, st.known_ground_bats[self_thrown_bid].x, st.known_ground_bats[self_thrown_bid].y);
            my_intent = INTENT_TAKE_GROUND_BAT;
            my_obj = self_thrown_bid;
            goal = tp;
            hard_commit_goal = true;
            suppress_charge_slowdown = (best_enemy < 0);
            if (dist(me.x, me.y, tp.x, tp.y) <= 2.4 && me.bat_debounce_cd <= 2) {
                a.pick_battery = self_thrown_bid;
            }
        } else if (urgent_staged_bat >= 0) {
            my_intent = INTENT_TAKE_GROUND_BAT;
            my_obj = urgent_staged_bat;
            goal = snap_walkable(eng, urgent_staged_pos.x, urgent_staged_pos.y);
            hard_commit_goal = true;
            suppress_charge_slowdown = (dist(me.x, me.y, goal.x, goal.y) <= 6.0);
            if (dist(me.x, me.y, urgent_staged_pos.x, urgent_staged_pos.y) <= 2.4) {
                a.pick_battery = urgent_staged_bat;
            }
        } else if (eng.tick < 150 && b3_at_center &&
                   (is_slot1 || (is_slot2 && !eng.players[team * 4 + 1].alive))) {
            // OPENING RUSH FOR BATTERY #3
            my_intent = INTENT_TAKE_GROUND_BAT;
            my_obj = 3;
            goal = eng.map.center_battery;
            hard_commit_goal = true;
            double d_c = nav.path_dist(me.x, me.y, goal.x, goal.y);

            bool enemy_beats_us = false;
            for (int i = 0; i < 12; ++i) {
                const auto& ep = eng.players[i];
                if (!ep.alive || ep.team == team || !eng.can_team_see_player(team, i)) continue;
                double ed = dist(ep.x, ep.y, goal.x, goal.y);
                if (ed + 1.2 < dist(me.x, me.y, goal.x, goal.y) && ed <= 2.2) {
                    enemy_beats_us = true; break;
                }
            }

            if (enemy_beats_us) {
                suppress_charge_slowdown = false;
                Vec2 back = norm_vec(me.x - goal.x, me.y - goal.y);
                goal = snap_walkable(eng, eng.map.center_battery.x + back.x * 3.8,
                                     eng.map.center_battery.y + back.y * 3.8);
            } else {
                suppress_charge_slowdown = true;
                if (dist(me.x, me.y, goal.x, goal.y) <= 2.5) {
                    a.pick_battery = 3;
                }
                if ((eng.tick <= 4) ||
                    (eng.tick >= 24 && eng.tick <= 36 && me.stamina >= 68.0 && d_c > 6.5) ||
                    (eng.tick >= 60 && eng.tick <= 76 && me.stamina >= 55.0 && d_c > 5.0)) {
                    want_sprint_dash = true;
                }
            }
        } else if (eng.tick < 140 && b3_at_center && is_slot2 && eng.players[team * 4 + 1].alive) {
            my_intent = INTENT_FIGHT_ESCORT;
            const auto& s1 = eng.players[team * 4 + 1];
            Vec2 side = norm_vec(eng.map.center_battery.x - s1.x, eng.map.center_battery.y - s1.y);
            goal = snap_walkable(eng, s1.x + side.x * 2.0, s1.y + side.y * 2.0);
            if (eng.tick <= 4 || (eng.tick >= 28 && eng.tick <= 36 && me.stamina >= 72.0)) want_sprint_dash = true;
        } else {
            struct ObjCand {
                double score = 1e9;
                uint32_t intent = INTENT_FIGHT_ESCORT;
                int obj = 7;
                Vec2 pos{30.0, 30.0};
                int pick_bat = -1;
                bool allow_sprint = false;
                bool hard_commit = false;
                bool no_slow = false;
            };
            ObjCand best_cand;

            // Candidate 1: Take depleted battery off our own cart to charge
            int empty_ch = pick_best_empty_charger(my_cart.x, my_cart.y);
            if (!my_cart_empty && my_cart_chg <= 1.0 && empty_ch >= 0) {
                double d = nav.path_dist(me.x, me.y, my_cart.x, my_cart.y);
                bool s3_alive_near = eng.players[team * 4 + 3].alive &&
                                     dist(eng.players[team * 4 + 3].x, eng.players[team * 4 + 3].y, my_cart.x, my_cart.y) < d + 4.0;
                if (is_slot3 || (!s3_alive_near && d <= 10.5)) {
                    double sc = d - (is_slot3 ? 25.0 : 14.0);
                    if (sc < best_cand.score) {
                        best_cand = {sc, INTENT_GUARD_CART, 7, snap_walkable(eng, my_cart.x, my_cart.y),
                                     (dist(me.x, me.y, my_cart.x, my_cart.y) <= 2.6 ? my_cart.battery_id : -1),
                                     false, true, (d <= 4.0)};
                    }
                }
            }

            // Candidate 2: Unstaged Ground Batteries (visible or remembered in fog!)
            for (const auto& b : eng.batteries) {
                bool untouched_c = (b.id == 3 && dist2(b.x, b.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.05);
                if (b.loc == BatLoc::Ground && (eng.can_team_see(team, b.x, b.y) || untouched_c)) {
                    if (is_staged_friendly_battery(eng, team, b) && my_cart_chg > 28.0 &&
                        !visible_enemy_near(eng, team, b.x, b.y, 10.0)) {
                        continue;
                    }
                    if (ally_claims_object(eng, nav, my_pid, cap, mem_views, INTENT_TAKE_GROUND_BAT, b.id, b.x, b.y)) {
                        continue;
                    }
                    double d = nav.path_dist(me.x, me.y, b.x, b.y);
                    double role_bonus = is_slot1 ? 23.0 : (is_slot3 ? 19.0 : (my_cart_powerless ? 22.0 : 10.0));
                    double sc = d - role_bonus - b.charge * 0.14 - (my_cart_powerless ? 16.0 : 0.0);
                    if (team_carriers < 2 && sc < best_cand.score) {
                        best_cand = {sc, INTENT_TAKE_GROUND_BAT, b.id, snap_walkable(eng, b.x, b.y),
                                     (dist(me.x, me.y, b.x, b.y) <= 2.5 ? b.id : -1),
                                     (d > 9.0 && me.stamina >= 80.0), true, (d <= 6.0 && best_enemy < 0)};
                    }
                } else if (b.loc == BatLoc::Hidden && st.known_ground_bats[b.id].valid &&
                           !st.known_ground_bats[b.id].friendly_staged && is_slot1 && team_carriers < 2) {
                    Vec2 lp = snap_walkable(eng, st.known_ground_bats[b.id].x, st.known_ground_bats[b.id].y);
                    double d = nav.path_dist(me.x, me.y, lp.x, lp.y);
                    double sc = d - 12.0;
                    if (sc < best_cand.score) {
                        best_cand = {sc, INTENT_TAKE_GROUND_BAT, b.id, lp, -1, false, true, false};
                    }
                }
            }

            // Candidate 3: Chargers (retrieve own charged battery OR cover-pocket steal enemy charging battery!)
            bool lethal_on_me = lethal_enemy_aiming_at(eng, my_pid);
            for (int c = 0; c < n_ch; ++c) {
                const auto& ch = eng.chargers[c];
                if (ch.battery_id < 0) continue;
                const auto& b = eng.batteries[ch.battery_id];
                bool foreign = (ch.last_team != team);
                double d = charger_dist(eng, st, c, me.x, me.y);
                double walk_ticks = d / (r.move_speed / r.tick_rate);

                if (!foreign) {
                    double ready_thresh = my_cart_powerless ? 40.0 : 85.0;
                    if (b.charge >= ready_thresh && team_carriers < 2) {
                        if (ally_claims_object(eng, nav, my_pid, cap, mem_views, INTENT_USE_CHARGER, c, ch.x, ch.y)) continue;
                        double role_b = is_slot3 ? 25.0 : (is_slot1 ? 15.0 : (my_cart_powerless ? 20.0 : 8.0));
                        double sc = d - role_b - b.charge * 0.10;
                        if (sc < best_cand.score) {
                            best_cand = {sc, INTENT_USE_CHARGER, c, snap_walkable(eng, ch.x, ch.y),
                                         (dist(me.x, me.y, ch.x, ch.y) <= 2.6 ? ch.battery_id : -1),
                                         false, true, (d <= 4.5 && !lethal_on_me)};
                        }
                    } else if (is_slot3 || ((cap.alert_flags & 4u) && d <= 14.0)) {
                        Vec2 to_cart = norm_vec(my_cart.x - ch.x, my_cart.y - ch.y);
                        Vec2 gpos = snap_walkable(eng, ch.x + to_cart.x * 4.5, ch.y + to_cart.y * 4.5);
                        double sc = d - (is_slot3 ? 15.0 : 12.0);
                        if (sc < best_cand.score) {
                            best_cand = {sc, INTENT_USE_CHARGER, c, gpos, -1, false, false, false};
                        }
                    }
                } else {
                    if (ch.protect_ticks > walk_ticks + 20.0) continue;
                    double min_chg = (my_cart_powerless || eng.team_battery_count(team) == 0) ? 12.0 : 25.0;
                    if (b.charge < min_chg || team_carriers >= 2) continue;
                    if (ally_claims_object(eng, nav, my_pid, cap, mem_views, INTENT_USE_CHARGER, c, ch.x, ch.y)) continue;

                    double role_b = is_slot1 ? 26.0 : (is_slot2 ? 12.0 : 6.0);
                    double lead_b = (ch.last_team == lead_enemy) ? 7.5 : 0.0;
                    double sc = d - role_b - lead_b - b.charge * 0.15;

                    int pocket_exp = 0;
                    Vec2 enemy_anc = (ch.last_team >= 0 && ch.last_team < 3)
                        ? eng.map.bases[eng.carts[ch.last_team].map_slot]
                        : eng.map.center_battery;
                    Vec2 pocket = find_best_steal_pocket(eng, my_pid, ch.x, ch.y, r.station_r, enemy_anc, pocket_exp);

                    bool ally_pulling_ch = false;
                    for (int s = 0; s < 4; ++s) {
                        if (s == me.slot) continue;
                        const auto& al = eng.players[team * 4 + s];
                        if (al.alive && al.pull_ticks > 0 && al.pull_target_charger == c) {
                            ally_pulling_ch = true; break;
                        }
                    }

                    bool can_pull_ch = (!ally_pulling_ch && ch.protect_ticks <= 3 &&
                                        dist(me.x, me.y, ch.x, ch.y) <= 2.4 &&
                                        (me.pull_ticks > 0 || !lethal_on_me || pocket_exp == 0));

                    if (sc < best_cand.score) {
                        best_cand = {sc, (ally_pulling_ch ? INTENT_FIGHT_ESCORT : INTENT_USE_CHARGER),
                                     (ally_pulling_ch ? 7 : c), pocket,
                                     (can_pull_ch ? ch.battery_id : -1),
                                     (d > 11.0 && me.stamina >= 82.0), !ally_pulling_ch, (d <= 5.0 && !lethal_on_me && !ally_pulling_ch)};
                    }
                }
            }

            // Candidate 4: Cover-Pocket Steal Enemy Cart Battery!
            for (int et = 0; et < 3; ++et) {
                if (et == team) continue;
                const auto& ec = eng.carts[et];
                if (ec.battery_id < 0) continue;
                double echg = eng.batteries[ec.battery_id].charge;
                bool critical_stop = (ec.progress >= 65.0 && echg >= 2.0);
                if (echg < 10.0 && !critical_stop) continue;
                if (team_carriers >= 2 && !critical_stop) continue;

                if (macro == MACRO_ENDGAME_LOCK && !my_cart_powerless &&
                    projected_progress(eng, et) + 6.0 < my_cart.progress) {
                    continue;
                }

                double d = nav.path_dist(me.x, me.y, ec.x, ec.y);
                bool is_lead = (et == lead_enemy);
                double role_b = is_slot1 ? (is_lead ? 28.0 : 16.0)
                                         : (is_slot2 && (critical_stop || macro == MACRO_PRESSURE_LEADER || my_cart_powerless) ? 16.0 : 0.0);
                if (role_b <= 0.0 && !my_cart_powerless) continue;

                double urg_b = (ec.progress >= 65.0 ? 15.0 : 0.0) + echg * 0.14 + ec.progress * 0.15;
                double sc = d - role_b - urg_b;

                int pocket_exp = 0;
                Vec2 pocket = find_best_steal_pocket(eng, my_pid, ec.x, ec.y, r.cart_interact_r,
                                                     eng.map.bases[ec.map_slot], pocket_exp);

                bool ally_pulling_cart = false;
                for (int s = 0; s < 4; ++s) {
                    if (s == me.slot) continue;
                    const auto& al = eng.players[team * 4 + s];
                    if (al.alive && al.pull_ticks > 0 && al.pull_target_cart == et) {
                        ally_pulling_cart = true; break;
                    }
                }

                bool can_pull_cart = (!ally_pulling_cart && dist(me.x, me.y, ec.x, ec.y) <= 2.3 &&
                                      (me.pull_ticks > 0 || !lethal_on_me || pocket_exp == 0 || ec.progress >= 80.0));

                if (sc < best_cand.score) {
                    best_cand = {sc, (ally_pulling_cart ? INTENT_FIGHT_ESCORT : INTENT_STEAL_CART),
                                 (ally_pulling_cart ? 7 : et), pocket,
                                 (can_pull_cart ? ec.battery_id : -1),
                                 (d > 11.0 && me.stamina >= 82.0), !ally_pulling_cart, (d <= 5.0 && !lethal_on_me && !ally_pulling_cart)};
                }
            }

            // Candidate 5: Urgent Defend Own Cart / Own Charger!
            int def_target_pid = (urgent_stealer >= 0) ? urgent_stealer : own_charger_threat_enemy;
            if (def_target_pid >= 0 || (enemy_near_own_cart && (is_slot0 || is_slot2 || macro == MACRO_DEFEND_CART))) {
                Vec2 def_pt = (def_target_pid >= 0)
                    ? Vec2{eng.players[def_target_pid].x, eng.players[def_target_pid].y}
                    : Vec2{my_cart.x, my_cart.y};
                double d = nav.path_dist(me.x, me.y, def_pt.x, def_pt.y);
                double bonus = (urgent_stealer >= 0) ? 44.0 : (own_charger_threat_enemy >= 0 ? 24.0 : 20.0);
                double sc = d - bonus;
                if (sc < best_cand.score) {
                    best_cand = {sc, INTENT_GUARD_CART, 7, snap_walkable(eng, def_pt.x, def_pt.y),
                                 -1, false, (urgent_stealer >= 0), false};
                }
            }

            // Candidate 6: Escort Friendly Battery Carrier!
            for (int s = 0; s < 4; ++s) {
                if (s == me.slot) continue;
                const auto& al = eng.players[team * 4 + s];
                if (!al.alive || al.carrying_battery < 0) continue;
                if (is_slot2 || is_slot0 || (is_slot1 && dist(me.x, me.y, al.x, al.y) <= 8.5)) {
                    Vec2 fwd = norm_vec(my_cart.x - al.x, my_cart.y - al.y);
                    Vec2 esc_pt = snap_walkable(eng, al.x + fwd.x * 2.5, al.y + fwd.y * 2.5);
                    double d = nav.path_dist(me.x, me.y, esc_pt.x, esc_pt.y);
                    double sc = d - (is_slot2 ? 22.0 : 12.0);
                    if (sc < best_cand.score) {
                        best_cand = {sc, INTENT_FIGHT_ESCORT, 7, esc_pt, -1, false, false, false};
                    }
                }
            }

            // Candidate 7: Hunt Enemy Battery Carrier (visible or fog clue!)
            for (int i = 0; i < 12; ++i) {
                const auto& ep = eng.players[i];
                if (!ep.alive || ep.team == team || ep.carrying_battery < 0) continue;
                Vec2 hpt{0.0, 0.0};
                bool known = false;
                if (eng.can_team_see_player(team, i)) { hpt = {ep.x, ep.y}; known = true; }
                else if (eng.tick - st.enemies[i].last_clue_tick <= 45) {
                    hpt = {st.enemies[i].clue_x, st.enemies[i].clue_y}; known = true;
                }
                if (known && (is_slot1 || is_slot2)) {
                    Vec2 sp = snap_walkable(eng, hpt.x, hpt.y);
                    double d = nav.path_dist(me.x, me.y, sp.x, sp.y);
                    double sc = d - 23.0 - (ep.team == lead_enemy ? 4.0 : 0.0);
                    if (sc < best_cand.score) {
                        best_cand = {sc, INTENT_FIGHT_ESCORT, 7, sp, -1, false, true, false};
                    }
                }
            }

            // Candidate 8: Default Cart Guard / Midfield Anchor
            {
                Vec2 to_c = norm_vec(eng.map.center_battery.x - my_cart.x, eng.map.center_battery.y - my_cart.y);
                Vec2 guard_pt = snap_walkable(eng, my_cart.x + to_c.x * (is_slot0 ? 3.5 : 5.5),
                                              my_cart.y + to_c.y * (is_slot0 ? 3.5 : 5.5));
                double d = nav.path_dist(me.x, me.y, guard_pt.x, guard_pt.y);
                double sc = d - (is_slot0 || macro == MACRO_ENDGAME_LOCK ? 18.0 : 2.0);
                if (sc < best_cand.score) {
                    best_cand = {sc, INTENT_GUARD_CART, 7, guard_pt, -1, false, false, false};
                }
            }

            my_intent = best_cand.intent;
            my_obj = best_cand.obj;
            goal = best_cand.pos;
            if (best_cand.pick_bat >= 0) a.pick_battery = best_cand.pick_bat;
            want_sprint_dash = best_cand.allow_sprint;
            hard_commit_goal = best_cand.hard_commit;
            suppress_charge_slowdown = best_cand.no_slow;
        }
    }

    const bool actively_channeling_steal =
        (a.pick_battery >= 0 && me.carrying_battery < 0 && me.bat_debounce_cd == 0 &&
         eng.can_pull_battery(me, a.pick_battery));

    // 4. Combat System: Zero-FF/Zero-Self-Burn Molotov + MH Slide-Bow + Peek-Dash Lv3 + Melee Finisher
    bool molotov_now_out = false;
    const bool can_fire_now = (me.fire_cd <= 1);
    const bool can_dash_now = ((me.carrying_battery < 0 || a.throw_battery || a.drop_battery) &&
                               me.carrying_battery < 0 && me.dash_cd <= 1 && !actively_channeling_steal &&
                               !me.exhausted && me.stamina >= r.dash_cost + 0.5);
    const bool can_dash_window = (me.carrying_battery < 0 && me.dash_cd <= 3 && !actively_channeling_steal &&
                                  !me.exhausted && me.stamina >= r.dash_cost + 2.5);

    double my_obs_vx = 0.0, my_obs_vy = 0.0;
    if (st.hist_len >= 2) {
        my_obs_vx = (st.pos_hist[st.hist_len - 1].x - st.pos_hist[st.hist_len - 2].x) * 5.0;
        my_obs_vy = (st.pos_hist[st.hist_len - 1].y - st.pos_hist[st.hist_len - 2].y) * 5.0;
    }

    auto threats = build_arrow_threats(eng, my_pid);
    bool dummy_hit = false;
    eval_move_safety(eng, my_pid, {0.0, 0.0}, false, threats, dummy_hit, my_obs_vx, my_obs_vy);
    const bool under_arrow_threat = dummy_hit;

    bool peek_dash_chosen = false;
    Vec2 peek_dash_dir{0.0, 0.0};

    // Note: if `a.throw_battery || a.drop_battery` was set above, `p.carrying_battery` becomes `-1` on this tick
    // BEFORE combat executes in `step_tick`, so we CAN start drawing bow on the exact same tick!
    const bool hands_free_for_combat = (me.carrying_battery < 0 || a.throw_battery || a.drop_battery);

    if (hands_free_for_combat && !actively_channeling_steal && me.melee_windup_left == 0) {
        // 4a. Wall-Arcing Molotov (strict zero self-burn & zero friendly-fire!)
        bool ally_throwing_molotov = (cap.valid && cap.molotov_now);
        for (int s = 1; s < 4; ++s) {
            if (s != me.slot && mem_views[s].valid && mem_views[s].molotov_now) ally_throwing_molotov = true;
        }

        if (!suppress_charge_slowdown && me.carrying_battery < 0 && me.molotov_ammo > 0 &&
            can_fire_now && me.bow_charge == 0 && me.dash_ticks_left == 0 && !ally_throwing_molotov) {
            Vec2 m_target{0.0, 0.0};
            bool want_molo = false;

            if (best_enemy >= 0) {
                const auto& ep = eng.players[best_enemy];
                double ed = dist(me.x, me.y, ep.x, ep.y);
                bool clear = eng.has_clear_shot(me.x, me.y, ep.x, ep.y);
                if (ed >= 3.9 && ed <= r.molotov_range &&
                    (!clear || ep.carrying_battery >= 0 || ep.pull_ticks > 0)) {
                    const auto& tr = st.enemies[best_enemy];
                    double lead_t = std::max(0.4, ed / r.molotov_flight_speed);
                    double tx = ep.x + (tr.valid ? tr.vx * lead_t * 0.5 : 0.0);
                    double ty = ep.y + (tr.valid ? tr.vy * lead_t * 0.5 : 0.0);
                    if (eng.map.is_blocked(static_cast<int>(tx), static_cast<int>(ty))) { tx = ep.x; ty = ep.y; }
                    m_target = {tx, ty};
                    want_molo = true;
                }
            } else {
                for (const auto& sr : eng.sounds) {
                    if (sr.team == team || sr.ttl < 11 || sr.kind == "drone") continue;
                    double sd = dist(me.x, me.y, sr.x, sr.y);
                    if (sd >= 4.2 && sd <= r.molotov_range && !eng.has_clear_shot(me.x, me.y, sr.x, sr.y) &&
                        (sr.kind == "battery" || sr.kind == "bare" || sr.kind == "move")) {
                        m_target = {sr.x, sr.y};
                        want_molo = true;
                        break;
                    }
                }
            }

            if (want_molo) {
                for (const auto& fp : eng.fire_pools) {
                    if (fp.ttl > 25 && dist(fp.x, fp.y, m_target.x, m_target.y) < 2.2) want_molo = false;
                }
                for (const auto& mf : eng.molotovs) {
                    if (dist(mf.tx, mf.ty, m_target.x, m_target.y) < 2.4) want_molo = false;
                }
                double safe_r = r.molotov_radius + r.player_radius + 1.85;
                for (int s = 0; s < 4 && want_molo; ++s) {
                    const auto& al = eng.players[team * 4 + s];
                    if (!al.alive) continue;
                    if (dist(al.x, al.y, m_target.x, m_target.y) < safe_r &&
                        eng.has_clear_shot(m_target.x, m_target.y, al.x, al.y)) {
                        want_molo = false;
                    }
                }
                if (want_molo && dist(goal.x, goal.y, m_target.x, m_target.y) < r.molotov_radius + 1.0 &&
                    hard_commit_goal) {
                    want_molo = false;
                }
                if (want_molo) {
                    a.throw_molotov = true;
                    a.molotov_tx = m_target.x;
                    a.molotov_ty = m_target.y;
                    molotov_now_out = true;
                }
            }
        }

        // 4b. Precision Monster-Hunter Slide-Bow Combat (+ Opportunistic Drone Snipe when Player Blocked!)
        int combat_target = (urgent_stealer >= 0) ? urgent_stealer : best_enemy;
        bool prefer_drone_snipe = false;
        if (vis_drone_team >= 0 && !suppress_charge_slowdown && !a.throw_battery) {
            if (combat_target < 0) {
                prefer_drone_snipe = true;
            } else if (combat_target != urgent_stealer) {
                const auto& cep = eng.players[combat_target];
                if (!eng.has_clear_shot(me.x, me.y, cep.x, cep.y) && dist(me.x, me.y, cep.x, cep.y) > 6.5) {
                    prefer_drone_snipe = true;
                }
            }
        }
        if (!a.throw_molotov && combat_target >= 0 && !prefer_drone_snipe && (!suppress_charge_slowdown || me.bow_charge > 0)) {
            const auto& ep = eng.players[combat_target];
            double ed = dist(me.x, me.y, ep.x, ep.y);
            int cur_lv = me.charge_level(r);
            bool is_urgent_interrupt = (combat_target == urgent_stealer);

            Vec2 step_for_aim = step_clear(eng, nav, me, goal.x, goal.y);
            double walk_1t = (r.move_speed * (me.bow_charge > 0 ? r.bow_charge_speed_mult : 1.0)) / r.tick_rate;
            double sx_walk = me.x, sy_walk = me.y;
            eng.move_with_slide(sx_walk, sy_walk, step_for_aim.x * walk_1t, step_for_aim.y * walk_1t, r.player_radius);

            Vec2 aim_lv1{}, aim_lv2{}, aim_lv3{};
            int ht1 = 99, ht2 = 99, ht3 = 99;
            bool hit_lv1 = (cur_lv >= 1) && find_verified_aim(eng, st, sx_walk, sy_walk, team, combat_target, 1, aim_lv1, ht1);
            bool hit_lv2 = (cur_lv >= 2) && find_verified_aim(eng, st, sx_walk, sy_walk, team, combat_target, 2, aim_lv2, ht2);
            bool hit_lv3 = (cur_lv >= 3) && find_verified_aim(eng, st, sx_walk, sy_walk, team, combat_target, 3, aim_lv3, ht3);

            bool can_peek_release = false;
            Vec2 peek_aim{};
            if (me.bow_charge > 0 && cur_lv < 3 && can_dash_now &&
                me.stamina >= r.dash_cost + r.bow_release_cost + 0.8) {
                int upgraded_lv = (cur_lv == 1) ? 2 : 3;
                double up_dmg = (upgraded_lv == 3) ? r.lv3_dmg : r.lv2_dmg;
                bool worth_instant = (upgraded_lv == 3) || (ep.hp <= up_dmg) || is_urgent_interrupt || under_arrow_threat;
                if (worth_instant) {
                    Vec2 to_e = norm_vec(ep.x - me.x, ep.y - me.y);
                    Vec2 to_g = norm_vec(goal.x - me.x, goal.y - me.y);
                    double best_pk_sc = 1e9;
                    for (int k = 0; k < 12; ++k) {
                        double ang = k * 30.0;
                        Vec2 ddir = norm_vec(rotate_vec(to_e, ang).x, rotate_vec(to_e, ang).y);
                        double p1x = me.x, p1y = me.y;
                        eng.move_with_slide(p1x, p1y, ddir.x * (r.dash_dist / r.dash_ticks),
                                            ddir.y * (r.dash_dist / r.dash_ticks), r.player_radius);
                        if (dist(p1x, p1y, me.x, me.y) < 0.35) continue;
                        Vec2 cand_aim{}; int cht = 99;
                        if (!find_verified_aim(eng, st, p1x, p1y, team, combat_target, upgraded_lv, cand_aim, cht)) continue;
                        bool hits_ar = false;
                        double pen = eval_move_safety(eng, my_pid, ddir, true, threats, hits_ar);
                        if (hits_ar) continue;
                        double dot_e = std::fabs(ddir.x * to_e.x + ddir.y * to_e.y);
                        double align_g = ddir.x * to_g.x + ddir.y * to_g.y;
                        double sc = pen + dot_e * 6.0 - (hard_commit_goal ? align_g * 8.0 : 0.0) + cht * 0.2;
                        if (sc < best_pk_sc) {
                            best_pk_sc = sc;
                            can_peek_release = true;
                            peek_dash_dir = ddir;
                            peek_aim = cand_aim;
                        }
                    }
                }
            }

            bool should_release_now = false;
            Vec2 chosen_aim = norm_vec(ep.x - me.x, ep.y - me.y);
            {
                Vec2 la{}; int lht = 99;
                if (find_verified_aim(eng, st, me.x, me.y, team, combat_target, std::max(1, cur_lv), la, lht)) {
                    chosen_aim = la;
                } else if (st.enemies[combat_target].valid) {
                    double t_est = std::clamp(ed / r.lv3_speed, 0.0, 0.45);
                    chosen_aim = norm_vec(ep.x + st.enemies[combat_target].vx * t_est - me.x,
                                          ep.y + st.enemies[combat_target].vy * t_est - me.y);
                }
            }

            if (cur_lv >= 3 && hit_lv3 && me.stamina > r.bow_release_cost + 0.2) {
                should_release_now = true;
                chosen_aim = aim_lv3;
            } else if (cur_lv >= 2 && hit_lv2 && (ep.hp <= r.lv2_dmg || is_urgent_interrupt) &&
                       me.stamina > r.bow_release_cost + 0.2) {
                should_release_now = true;
                chosen_aim = aim_lv2;
            } else if (cur_lv >= 1 && hit_lv1 && (ep.hp <= r.lv1_dmg || is_urgent_interrupt) &&
                       me.stamina > r.bow_release_cost + 0.2) {
                should_release_now = true;
                chosen_aim = aim_lv1;
            }

            if (!a.throw_battery) {
                a.aim_x = chosen_aim.x;
                a.aim_y = chosen_aim.y;
            }

            if (should_release_now) {
                a.charge = false;
            } else if (can_peek_release && !a.throw_battery) {
                a.charge = false;
                a.dash = true;
                a.aim_x = peek_aim.x;
                a.aim_y = peek_aim.y;
                peek_dash_chosen = true;
            } else if (draw_runs_dry(eng, me)) {
                bool any_hit = hit_lv3 || hit_lv2 || hit_lv1;
                if (any_hit && me.stamina > r.bow_release_cost + 0.4 && !a.throw_battery) {
                    a.charge = false;
                    if (hit_lv3) { a.aim_x = aim_lv3.x; a.aim_y = aim_lv3.y; }
                    else if (hit_lv2) { a.aim_x = aim_lv2.x; a.aim_y = aim_lv2.y; }
                    else { a.aim_x = aim_lv1.x; a.aim_y = aim_lv1.y; }
                } else {
                    a.charge = false;
                    a.cancel_charge = true;
                }
            } else {
                bool clear_now = eng.has_clear_shot(me.x, me.y, ep.x, ep.y);
                double max_draw_d = hard_commit_goal ? 13.0 : 15.6;
                bool close_ambush = (!hard_commit_goal && ed <= 9.5 && me.stamina >= 50.0);
                if (ed <= max_draw_d && !me.exhausted &&
                    (me.bow_charge > 0 || (can_fire_now && me.stamina >= 24.0 && (clear_now || close_ambush || is_urgent_interrupt)))) {
                    a.charge = true;

                    if (me.bow_charge == 0 && can_fire_now && can_dash_now &&
                        (clear_now || ed <= 9.0 || is_urgent_interrupt) &&
                        me.stamina >= (ep.hp <= r.lv2_dmg || is_urgent_interrupt ? 48.0 : 60.0)) {
                        a.dash = true;
                    } else if (cur_lv == 1 && can_dash_window && (clear_now || ed <= 9.0 || under_arrow_threat) &&
                               me.stamina >= 54.0) {
                        a.dash = true;
                    } else if (cur_lv == 2 && me.bow_charge < 42 && can_dash_window &&
                               (clear_now || under_arrow_threat) && ep.hp > r.lv2_dmg &&
                               me.stamina >= 52.0 && (under_arrow_threat || ep.charge_level(r) >= 2 || ep.carrying_battery >= 0 || me.stamina >= 58.0)) {
                        a.dash = true;
                    }
                }
            }

            if (!hard_commit_goal && a.pick_battery < 0 && me.carrying_battery < 0) {
                bool chase_hard = (ep.carrying_battery >= 0 || is_urgent_interrupt || ep.hp <= 62.0 || ep.exhausted);
                if (chase_hard && ed > 5.5) {
                    goal = snap_walkable(eng, ep.x, ep.y);
                } else if (!eng.has_clear_shot(me.x, me.y, ep.x, ep.y) && cur_lv >= 2 && ed <= 14.5) {
                    goal = snap_walkable(eng, ep.x, ep.y);
                } else if (eng.has_clear_shot(me.x, me.y, ep.x, ep.y)) {
                    Vec2 to_e = norm_vec(ep.x - me.x, ep.y - me.y);
                    double side_sgn = ((my_pid + eng.tick / 16) % 2 == 0) ? 1.0 : -1.0;
                    Vec2 strafe{-to_e.y * side_sgn, to_e.x * side_sgn};
                    double push = (ed < 8.2) ? -1.4 : (ed > 13.2 ? 1.2 : 0.0);
                    goal = snap_walkable(eng, me.x + strafe.x * 2.3 + to_e.x * push,
                                         me.y + strafe.y * 2.3 + to_e.y * push);
                }
            }
        } else if (!a.throw_molotov && vis_drone_team >= 0 && !suppress_charge_slowdown && !a.throw_battery) {
            const auto& edr = eng.drones[vis_drone_team];
            Vec2 to_d = norm_vec(edr.x - me.x, edr.y - me.y);
            a.aim_x = to_d.x; a.aim_y = to_d.y;
            int lv = me.charge_level(r);
            int want_lv = (edr.hp <= 30.0) ? 1 : (edr.hp <= 62.0 ? 2 : 3);
            if (lv >= want_lv && me.stamina > r.bow_release_cost + 1.0) {
                a.charge = false;
            } else if (draw_runs_dry(eng, me)) {
                a.charge = false;
            } else if (!me.exhausted && (me.bow_charge > 0 || (can_fire_now && me.stamina >= 35.0))) {
                a.charge = true;
                if (lv < want_lv && can_dash_now && me.stamina >= 68.0) a.dash = true;
            }
        } else if (me.bow_charge > 0) {
            if (draw_runs_dry(eng, me) || me.stamina < 38.0 || suppress_charge_slowdown) {
                a.charge = false;
                a.cancel_charge = true;
            } else if (best_enemy_score < 18.0) {
                a.charge = true;
            } else {
                a.charge = false;
                a.cancel_charge = true;
            }
        }
    }

    // 4c. Melee Finisher / Emergency Steal Interrupt
    if (me.carrying_battery < 0 && !actively_channeling_steal && !peek_dash_chosen) {
        if (me.melee_windup_left > 0) {
            int near_e = -1; double nd = 1e9;
            for (int i = 0; i < 12; ++i) {
                const auto& q = eng.players[i];
                if (!q.alive || q.team == team || !eng.can_team_see_player(team, i)) continue;
                double d = dist(me.x, me.y, q.x, q.y);
                if (d < nd) { nd = d; near_e = i; }
            }
            if (near_e >= 0 && nd <= r.melee_range + 0.85 && !under_arrow_threat) {
                Vec2 dir = norm_vec(eng.players[near_e].x - me.x, eng.players[near_e].y - me.y);
                a.aim_x = dir.x; a.aim_y = dir.y;
                if (nd > 0.75) { goal = {eng.players[near_e].x, eng.players[near_e].y}; }
                a.dash = false;
            } else if (can_dash_now && (under_arrow_threat || nd > r.melee_range + 1.1)) {
                a.dash = true;
            }
        } else if (me.melee_cd <= 1 && me.dash_ticks_left == 0 && !a.throw_molotov && !suppress_charge_slowdown) {
            for (int i = 0; i < 12; ++i) {
                const auto& q = eng.players[i];
                if (!q.alive || q.team == team || !eng.can_team_see_player(team, i)) continue;
                double d = dist(me.x, me.y, q.x, q.y);
                if (d > r.melee_range * 0.92 || !eng.has_clear_shot(me.x, me.y, q.x, q.y)) continue;
                bool finish = (q.hp <= r.melee_dmg);
                bool interrupt_steal = (q.pull_ticks > 0 && (me.exhausted || me.fire_cd > 2));
                if ((finish && me.bow_charge == 0) || interrupt_steal) {
                    Vec2 dir = norm_vec(q.x - me.x, q.y - me.y);
                    a.melee = true;
                    a.aim_x = dir.x; a.aim_y = dir.y;
                    a.charge = false; a.cancel_charge = false; a.dash = false;
                    goal = {q.x, q.y};
                    break;
                }
            }
        }
    }

    // 5. Movement: Threat-Aware Carry Routing, Anti-Stuck, Sprint-Dash & Multi-Tick Survival Evasion
    Vec2 desired_mv{0.0, 0.0};
    if (peek_dash_chosen) {
        desired_mv = peek_dash_dir;
    } else if (dist(me.x, me.y, goal.x, goal.y) > (actively_channeling_steal ? 0.25 : 0.38)) {
        desired_mv = (me.carrying_battery >= 0 && !a.throw_battery && !a.drop_battery)
            ? step_safe_carry(eng, nav, me, goal.x, goal.y)
            : step_clear(eng, nav, me, goal.x, goal.y);
        if (st.stuck_escape_ticks > 0) {
            Vec2 esc = rotate_vec(desired_mv, 75.0 * st.escape_sign);
            double tx = me.x, ty = me.y;
            eng.move_with_slide(tx, ty, esc.x * 0.25, esc.y * 0.25, r.player_radius);
            if (dist(tx, ty, me.x, me.y) > 0.08) desired_mv = norm_vec(esc.x, esc.y);
        }
    }

    if (!a.dash && want_sprint_dash && can_dash_now && !under_arrow_threat &&
        (suppress_charge_slowdown || best_enemy < 0)) {
        static const double SPRINT_ANGLES[] = {0.0, -22.0, 22.0, -42.0, 42.0};
        double best_gain = 2.05;
        Vec2 best_sdir = desired_mv;
        for (double deg : SPRINT_ANGLES) {
            Vec2 cand = norm_vec(rotate_vec(desired_mv, deg).x, rotate_vec(desired_mv, deg).y);
            Vec2 ept{};
            double gain = sim_dash_gain(eng, nav, me, cand, goal.x, goal.y, ept);
            if (gain > best_gain) {
                best_gain = gain;
                best_sdir = cand;
            }
        }
        if (best_gain > 2.05) {
            a.dash = true;
            desired_mv = best_sdir;
        }
    }

    bool cur_hits_arrow = false;
    double cur_pen = eval_move_safety(eng, my_pid, desired_mv, a.dash && can_dash_now, threats, cur_hits_arrow, my_obs_vx, my_obs_vy);

    if (actively_channeling_steal) {
        // Channeling Steal Survival Rule (#22):
        //   1. Fire CANNOT interrupt steals! Only abort for fire if HP <= (16 - pull_ticks)*1.2 + 12!
        //   2. If an arrow is incoming, FIRST try dodging *inside* the 1.6 / 1.8 interact circle so pull_ticks never resets!
        int rem_pull = std::max(1, 16 - me.pull_ticks);
        bool fire_lethal = point_in_fire_hazard(eng, me.x, me.y, 0) && (me.hp <= rem_pull * 1.2 + 12.0);

        double anchor_x = me.x, anchor_y = me.y, max_r = 1.54;
        const auto& tbat = eng.batteries[a.pick_battery];
        if (tbat.loc == BatLoc::OnCart && tbat.owner_id >= 0 && tbat.owner_id < 3) {
            anchor_x = eng.carts[tbat.owner_id].x;
            anchor_y = eng.carts[tbat.owner_id].y;
            max_r = r.cart_interact_r - 0.05;
        } else if (tbat.loc == BatLoc::OnCharger) {
            for (const auto& ch : eng.chargers) {
                if (ch.battery_id == a.pick_battery) {
                    anchor_x = ch.x; anchor_y = ch.y; max_r = r.station_r - 0.05; break;
                }
            }
        }

        // Ensure `desired_mv` never steps outside the steal circle!
        auto stays_in_steal_ring = [&](Vec2 dir) -> bool {
            double x = me.x, y = me.y;
            double spd = (r.move_speed * r.pull_speed_mult) / r.tick_rate;
            Vec2 u = norm_vec(dir.x, dir.y);
            for (int t = 0; t < 4; ++t) {
                eng.move_with_slide(x, y, u.x * spd, u.y * spd, r.player_radius);
                if (dist(x, y, anchor_x, anchor_y) > max_r) return false;
            }
            return true;
        };
        if (!stays_in_steal_ring(desired_mv)) {
            desired_mv = norm_vec(anchor_x - me.x, anchor_y - me.y);
            if (dist(me.x, me.y, anchor_x, anchor_y) <= max_r - 0.15) desired_mv = {0.0, 0.0};
        }

        if (cur_hits_arrow && rem_pull > 2) {
            bool found_ring_dodge = false;
            double best_rp = 1e9;
            Vec2 best_rdir = desired_mv;
            for (int k = 0; k < 16; ++k) {
                double ang = k * 22.5;
                Vec2 cand{std::cos(ang * 3.141592653589793 / 180.0),
                          std::sin(ang * 3.141592653589793 / 180.0)};
                if (!stays_in_steal_ring(cand)) continue;
                bool h_ar = false;
                double pen = eval_move_safety(eng, my_pid, cand, false, threats, h_ar, my_obs_vx, my_obs_vy);
                if (!h_ar && pen < best_rp) {
                    best_rp = pen;
                    best_rdir = cand;
                    found_ring_dodge = true;
                }
            }
            if (found_ring_dodge) {
                desired_mv = best_rdir;
            } else {
                // Unavoidable arrow inside steal circle -> abort channel & dodge-dash!
                a.pick_battery = -1;
                double best_total = 1e18;
                for (bool try_d : std::vector<bool>{false, (me.dash_cd <= 1 && !me.exhausted && me.stamina >= r.dash_cost + 0.5)}) {
                    for (int k = 0; k < 16; ++k) {
                        double ang = k * 22.5;
                        Vec2 cand{std::cos(ang * 3.141592653589793 / 180.0),
                                  std::sin(ang * 3.141592653589793 / 180.0)};
                        bool h_ar = false;
                        double pen = eval_move_safety(eng, my_pid, cand, try_d, threats, h_ar, my_obs_vx, my_obs_vy);
                        if (pen < best_total) {
                            best_total = pen;
                            desired_mv = cand;
                            a.dash = try_d;
                        }
                    }
                }
            }
        } else if (fire_lethal) {
            a.pick_battery = -1;
            Vec2 esc = detect_fire_escape(eng, my_pid);
            if (std::hypot(esc.x, esc.y) > 0.1) desired_mv = esc;
        }
    } else if (cur_hits_arrow || cur_pen > 22.0 || (a.dash && !peek_dash_chosen && best_enemy >= 0 && !hard_commit_goal)) {
        double best_total = cur_pen;
        Vec2 best_dir = desired_mv;
        bool best_dash = a.dash;

        std::vector<bool> dash_opts = {a.dash};
        if (cur_hits_arrow && !a.dash && can_dash_now) dash_opts.push_back(true);

        for (bool try_d : dash_opts) {
            for (int k = 0; k < 16; ++k) {
                double ang = k * 22.5;
                Vec2 cand{std::cos(ang * 3.141592653589793 / 180.0),
                          std::sin(ang * 3.141592653589793 / 180.0)};
                if (try_d) {
                    double tx = me.x, ty = me.y;
                    eng.move_with_slide(tx, ty, cand.x * 1.4, cand.y * 1.4, r.player_radius);
                    if (dist(tx, ty, me.x, me.y) < 0.85) continue;
                }
                bool h_ar = false;
                double pen = eval_move_safety(eng, my_pid, cand, try_d, threats, h_ar, my_obs_vx, my_obs_vy);
                double align = cand.x * desired_mv.x + cand.y * desired_mv.y;
                double combat_lat = 0.0;
                if (try_d && best_enemy >= 0 && !hard_commit_goal) {
                    Vec2 to_e = norm_vec(eng.players[best_enemy].x - me.x, eng.players[best_enemy].y - me.y);
                    combat_lat = std::fabs(cand.x * to_e.x + cand.y * to_e.y) * 8.0;
                }
                double align_w = hard_commit_goal ? 13.0 : 6.5;
                double total = pen - align * align_w + combat_lat + (try_d && !a.dash ? 12.0 : 0.0);
                if (total < best_total) {
                    best_total = total;
                    best_dir = cand;
                    best_dash = try_d;
                }
            }
        }
        desired_mv = best_dir;
        a.dash = best_dash;
    }

    a.move_x = desired_mv.x;
    a.move_y = desired_mv.y;
    st.had_move_intent = (std::hypot(a.move_x, a.move_y) > 0.1 && me.dash_ticks_left == 0);

    if (best_enemy < 0 && vis_drone_team < 0 && !a.throw_battery && !a.melee &&
        std::hypot(a.move_x, a.move_y) > 0.1) {
        a.aim_x = a.move_x;
        a.aim_y = a.move_y;
    }

    // 6. Publish 24-bit TeamBoard Message
    if (me.slot == 0) {
        int pref_ch = pick_best_empty_charger(my_cart.x, my_cart.y);
        uint32_t aflags = (enemy_near_own_cart ? 1u : 0u);
        for (const auto& b : eng.batteries) {
            if (is_staged_friendly_battery(eng, team, b)) aflags |= 2u;
        }
        if (own_charger_threat_enemy >= 0) aflags |= 4u;
        board.set(encode_captain_board(macro, lead_enemy, best_enemy, my_intent, my_obj,
                                       pref_ch, molotov_now_out, drone_mode_out, aflags));
    } else {
        if (need_escort_out && me.carrying_battery >= 0 && me.hp <= 55.0) {
            my_intent = INTENT_NEED_ESCORT;
        }
        board.set(encode_member_board(my_intent, my_obj, best_enemy, need_escort_out,
                                      molotov_now_out, alert_x_out, alert_y_out));
    }

    return a;
}

}  // namespace contestant
