// AI Escort v0.2 — Slot 3 (4 号位, MiniMax) slide-bow archer.
//
// Built on the official starter policy (which measured best for team score in the local suite) and layered with
// the slide-bow specific pieces this seat was asked for:
//   * slide-step charge upgrade: start the draw and slide on the same decision to jump straight to Lv2,
//     and slide again at Lv2 to reach the one-shot Lv3 in about half the time;
//   * lead aiming from tracked enemy velocity;
//   * a thief (channelling a steal on our cart or on one of our chargers) always outranks the nearest enemy;
//   * a slide-shot that fires the upgraded Lv2 arrow on the same tick to break a channel.
// Team message (24 bits): bit0-2 = battery id+1 I carry, bit3-5 = charger id+1, bit6-9 = enemy pid+1 I attack.

#include "native/bots/starter.hpp"

namespace contestant {

using namespace escort;

namespace {

struct Track {
    bool valid = false;
    double x = 0.0, y = 0.0, vx = 0.0, vy = 0.0;
    int tick = -100000;
};

struct Mem {
    Track tr[12];
    int last_tick = -1;
    int strafe_sign = 1;
};

Mem& mem() { static Mem m; return m; }

inline bool foe_visible(const Engine& eng, int team, int i) {
    const auto& e = eng.players[i];
    return e.alive && e.team != team && eng.can_team_see_player(team, i);
}

// A visible enemy channelling a steal on our cart, or on a charger that holds one of our batteries.
inline bool steals_from_us(const Engine& eng, int team, const Player& e) {
    if (e.pull_ticks <= 0) return false;
    if (e.pull_target_cart == team) return true;
    if (e.pull_target_charger >= 0 && e.pull_target_charger < static_cast<int>(eng.chargers.size()))
        return eng.chargers[e.pull_target_charger].last_team == team;
    return false;
}

inline void update_tracks(const Engine& eng, int team, Mem& M) {
    for (int i = 0; i < 12; ++i) {
        if (i / 4 == team) continue;
        Track& t = M.tr[i];
        if (!eng.players[i].alive) { t.valid = false; continue; }
        if (!eng.can_team_see_player(team, i)) continue;
        const auto& e = eng.players[i];
        if (t.valid && eng.tick > t.tick && eng.tick - t.tick <= 8) {
            double dt = static_cast<double>(eng.tick - t.tick) / eng.rules.tick_rate;
            double vx = (e.x - t.x) / dt, vy = (e.y - t.y) / dt;
            if (std::hypot(vx, vy) > 7.5) { vx = t.vx; vy = t.vy; }  // slide-step spike, not a walk
            t.vx = t.vx * 0.3 + vx * 0.7;
            t.vy = t.vy * 0.3 + vy * 0.7;
        } else {
            t.vx = 0.0;
            t.vy = 0.0;
        }
        t.x = e.x;
        t.y = e.y;
        t.tick = eng.tick;
        t.valid = true;
    }
}

inline Vec2 lead_aim(const Engine& eng, const Mem& M, double sx, double sy, int ti, double proj_speed) {
    const auto& e = eng.players[ti];
    const Track& t = M.tr[ti];
    double px = e.x, py = e.y;
    if (t.valid && eng.tick - t.tick <= 8) {
        double tt = std::max(0.0, dist(sx, sy, e.x, e.y) - eng.rules.bow_muzzle_offset) / std::max(8.0, proj_speed);
        for (int it = 0; it < 2; ++it) {
            double lx = e.x + t.vx * tt, ly = e.y + t.vy * tt;
            if (eng.map.is_blocked(static_cast<int>(lx), static_cast<int>(ly))) break;
            if (!eng.has_clear_shot(sx, sy, lx, ly)) break;
            px = lx;
            py = ly;
            tt = std::max(0.0, dist(sx, sy, px, py) - eng.rules.bow_muzzle_offset) / std::max(8.0, proj_speed);
        }
    }
    return norm_vec(px - sx, py - sy);
}

}  // namespace

inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    Mem& M = mem();
    if (eng.tick == 0 || eng.tick < M.last_tick) M = Mem{};
    M.last_tick = eng.tick;

    const auto& me = eng.players[my_pid];
    const auto& R = eng.rules;
    const int team = me.team;
    if (!me.alive) { board.set(0); return Action{}; }
    update_tracks(eng, team, M);

    Action a = decide_starter(eng, nav, my_pid);
    if (me.carrying_battery >= 0 || me.stun_ticks > 0) { board.set(0); return a; }

    // A thief outranks whatever the base policy picked.
    int tgt = -1;
    double best_s = 1e9;
    for (int i = 0; i < 12; ++i) {
        if (!foe_visible(eng, team, i)) continue;
        const auto& e = eng.players[i];
        double s = dist(me.x, me.y, e.x, e.y);
        if (steals_from_us(eng, team, e)) s -= 12.0;
        if (e.carrying_battery >= 0) s -= 3.5;
        if (s < best_s) { best_s = s; tgt = i; }
    }

    if (tgt >= 0) {
        const auto& e = eng.players[tgt];
        double td = dist(me.x, me.y, e.x, e.y);
        bool clear = eng.has_clear_shot(me.x, me.y, e.x, e.y);
        const int lv = me.charge_level(R);
        double spd = (lv >= 3) ? R.lv3_speed : (lv == 2 ? R.lv2_speed : R.lv1_speed);
        Vec2 aim = lead_aim(eng, M, me.x, me.y, tgt, spd);
        if (aim.x != 0.0 || aim.y != 0.0) { a.aim_x = aim.x; a.aim_y = aim.y; }

        const bool free_to_slide = me.dash_cd == 0 && !me.exhausted && me.dash_ticks_left == 0 &&
                                   !a.melee && !a.throw_molotov && me.melee_windup_left == 0;
        // Slide-step charge upgrade: a slide while drawing jumps one level.
        if (a.charge && clear && td <= 12.5 && free_to_slide) {
            bool want = (lv < 2 && me.stamina >= R.dash_cost + 18.0) ||
                        (lv == 2 && me.stamina >= R.dash_cost + 30.0 && td <= R.lv3_range);
            if (want) {
                Vec2 to_e = norm_vec(e.x - me.x, e.y - me.y);
                if (to_e.x == 0.0 && to_e.y == 0.0) to_e = {1.0, 0.0};
                Vec2 perp{-to_e.y, to_e.x};
                for (int k = 0; k < 2; ++k) {
                    double s = (k == 0) ? M.strafe_sign : -M.strafe_sign;
                    double nx = me.x + perp.x * s * R.dash_dist, ny = me.y + perp.y * s * R.dash_dist;
                    if (!eng.circle_hits_wall(nx, ny, R.player_radius) && eng.has_clear_shot(nx, ny, e.x, e.y)) {
                        M.strafe_sign = (s > 0.0) ? 1 : -1;
                        a.dash = true;
                        a.move_x = perp.x * s;
                        a.move_y = perp.y * s;
                        break;
                    }
                }
            }
        }
        // Slide-shot to break a channel that is out of Lv1 reach: the slide upgrades to Lv2 and the engine
        // releases the 62-damage arrow on the same tick.
        if (me.bow_charge > 0 && lv == 1 && clear && td > R.lv1_range && td <= R.lv2_range &&
            steals_from_us(eng, team, e) && free_to_slide && me.stamina >= R.dash_cost + 12.0 && !a.dash) {
            Vec2 to_e = norm_vec(e.x - me.x, e.y - me.y);
            Vec2 perp{-to_e.y, to_e.x};
            for (int k = 0; k < 2; ++k) {
                double s = (k == 0) ? M.strafe_sign : -M.strafe_sign;
                double nx = me.x + perp.x * s * R.dash_dist, ny = me.y + perp.y * s * R.dash_dist;
                if (!eng.circle_hits_wall(nx, ny, R.player_radius) && eng.has_clear_shot(nx, ny, e.x, e.y)) {
                    a.dash = true;
                    a.charge = false;
                    a.move_x = perp.x * s;
                    a.move_y = perp.y * s;
                    Vec2 aim2 = lead_aim(eng, M, me.x + a.move_x * (R.dash_dist / R.dash_ticks),
                                         me.y + a.move_y * (R.dash_dist / R.dash_ticks), tgt, R.lv2_speed);
                    if (aim2.x != 0.0 || aim2.y != 0.0) { a.aim_x = aim2.x; a.aim_y = aim2.y; }
                    break;
                }
            }
        }
    }

    uint32_t word = 0;
    if (tgt >= 0) word |= (static_cast<uint32_t>(tgt + 1) & 15u) << 6;
    board.set(word);
    return a;
}

}  // namespace contestant
