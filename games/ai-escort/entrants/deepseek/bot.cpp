// AI Escort v0.2 - Slot 3 (member / 4th seat): cart battery cyclist + charger overwatch.
//
// Core loop: keep the own cart running by cycling a spare battery between the cart and the safest
// nearby public charger; while a battery is charging, hold a line-of-sight overwatch post and shoot
// anyone who comes to steal it; interrupt enemy pulls on our cart/charger with any >=20 damage hit.
//
// TeamBoard (24-bit, agreed with the captain Neon):
//   [23:21] intent: 0 GUARD_CART, 1 FIGHT_ESCORT, 2 TAKE_GROUND_BAT, 3 USE_CHARGER,
//                   4 STEAL_CART, 5 DELIVER_CART, 6 NEED_ESCORT, 7 DEAD
//   [20:18] obj   : battery id / charger id / enemy team, 7 = none
//   [17:14] target_pid1 : enemy I am fighting/focusing, 0 = none
//   [13]    need_escort
//   [12]    molotov_now
//   [11:6]  alert_x, [5:0] alert_y : enemy carrier / dropped battery / dangerous enemy cell, 63 = none
//
// @escort-signal {"mask":14680064,"word":0,"text":"Slot3：守车/架枪待命。"}
// @escort-signal {"mask":14680064,"word":2097152,"text":"Slot3：战斗护送/交战。"}
// @escort-signal {"mask":14680064,"word":4194304,"text":"Slot3：去捡地上电池 #{b}。","fields":{"b":[18,3]}}
// @escort-signal {"mask":14680064,"word":6291456,"text":"Slot3：去充电桩 #{c} 做电池循环。","fields":{"c":[18,3]}}
// @escort-signal {"mask":14680064,"word":8388608,"text":"Slot3：去偷敌队 {t} 车上的电池。","fields":{"t":[18,3]}}
// @escort-signal {"mask":14680064,"word":10485760,"text":"Slot3：运电池回自车。"}
// @escort-signal {"mask":14680064,"word":12582912,"text":"Slot3：需要掩护/接应！"}
// @escort-signal {"mask":14680064,"word":14680064,"text":"Slot3：阵亡读秒。"}

#include "native/bots/starter.hpp"

namespace contestant {

using namespace escort;

namespace {

// ------------------------------------------------------------------ tunables
constexpr double kCartDangerChg = 24.0;    // cart battery below this = about to die
constexpr double kCartVeryLow = 10.0;      // pick the staged battery from here on
constexpr double kStageMinChg = 55.0;      // only stage a battery at least this charged
constexpr double kTakeChargerChg = 82.0;   // pull our battery off the charger from here
constexpr double kGuardDist = 4.6;         // preferred overwatch distance from the anchor
constexpr double kMaxShootDist = 16.0;     // do not bother aiming beyond this

// ------------------------------------------------------------------ memory
struct ETrack {
    bool valid = false;
    double x = 0.0, y = 0.0;
    double vx = 0.0, vy = 0.0;   // tiles per second (smoothed)
    int last_tick = -9999;
    bool carrying = false;
    double hp = 100.0;
};

struct GState {
    int last_tick = -1;
    std::array<ETrack, 12> et{};
    int my_word = -1;
    int staged_bat = -1;          // battery I dropped on the cart's future position
    double staged_x = 0.0, staged_y = 0.0, staged_chg = 0.0;
    int staged_tick = -1000;
    int steal_cart = -1;          // enemy cart team id I am committed to stealing from
    int steal_until = -1;
    int solo_bat = -1;            // cart battery I am personally taking to the charger (solo cycle)
    int sabotage_until = -1;
    Vec2 gs{0.0, 0.0};            // cached guard spot
    int gs_tick = -1000;
    Vec2 gs_anchor{0.0, 0.0};
    int no_charge_until = -1;     // after a cancel, do not re-draw for a while
    int no_target_since = -1000;  // last tick an enemy with a clear shot existed
    int focus_pid = -1;
    int focus_tick = -1000;
};

inline GState& G() {
    static GState s;
    return s;
}

// ------------------------------------------------------------------ small helpers
inline double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline Vec2 vsub(const Vec2& a, const Vec2& b) { return Vec2{a.x - b.x, a.y - b.y}; }
inline double vlen(const Vec2& a) { return std::hypot(a.x, a.y); }
inline Vec2 vnorm(const Vec2& a) { return norm_vec(a.x, a.y); }
inline double vdot(const Vec2& a, const Vec2& b) { return a.x * b.x + a.y * b.y; }

// ------------------------------------------------------------------ enemy tracking
inline void update_tracks(const Engine& eng, int team) {
    auto& g = G();
    const double dt_scale = 20.0;  // ticks per second (rules.tick_rate)
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (e.team == team) continue;
        auto& t = g.et[i];
        if (!e.alive) { t.valid = false; continue; }
        if (!eng.can_team_see_player(team, i)) continue;  // keep the stale record, do not extrapolate
        int dt = eng.tick - t.last_tick;
        if (t.valid && dt > 0 && dt <= 20) {
            double dt_s = static_cast<double>(dt) / dt_scale;
            double nvx = (e.x - t.x) / dt_s, nvy = (e.y - t.y) / dt_s;
            double sp = std::hypot(nvx, nvy);
            if (sp > 8.0) { nvx *= 8.0 / sp; nvy *= 8.0 / sp; }
            t.vx = 0.6 * nvx + 0.4 * t.vx;
            t.vy = 0.6 * nvy + 0.4 * t.vy;
        } else {
            t.vx = 0.0;
            t.vy = 0.0;
        }
        t.x = e.x; t.y = e.y;
        t.last_tick = eng.tick;
        t.carrying = (e.carrying_battery >= 0);
        t.hp = e.hp;
        t.valid = true;
    }
}

// ------------------------------------------------------------------ aiming
inline Vec2 lead_point(const Engine& eng, const Player& me, int pid, const ETrack& tr,
                       double sx, double sy, double arrow_speed) {
    const Player& e = eng.players[pid];
    Vec2 direct = norm_vec(e.x - sx, e.y - sy);
    double d0 = dist(sx, sy, e.x, e.y);
    double vx = tr.vx, vy = tr.vy;
    bool fresh = tr.valid && (eng.tick - tr.last_tick) <= 10 &&
                 (std::fabs(vx) + std::fabs(vy)) > 0.08;
    if (!fresh) return direct;
    double t = clampd((d0 - 0.45) / std::max(6.0, arrow_speed), 0.0, 0.9);
    double px = e.x, py = e.y;
    for (int k = 0; k < 2; ++k) {
        px = e.x + vx * t;
        py = e.y + vy * t;
        double d = dist(sx, sy, px, py);
        t = clampd((d - 0.45) / std::max(6.0, arrow_speed), 0.0, 0.9);
    }
    // Only trust the lead if that point is still on this side of a wall and reachable.
    if (eng.circle_hits_wall(px, py, 0.05)) return direct;
    if (!eng.has_clear_shot(sx, sy, px, py)) return direct;
    return norm_vec(px - sx, py - sy);
}

// Where will an arrow fired from (sx,sy) with this level be able to hit? Effective stand-off range
// (includes the +0.35 grace from the hit radius / sub-step quantisation).
inline double eff_range(const Rules& r, int lv) {
    if (lv >= 3) return r.lv3_range + 0.40;
    if (lv == 2) return r.lv2_range + 0.35;
    if (lv == 1) return r.lv1_range + 0.30;
    return 0.0;
}

// ------------------------------------------------------------------ incoming arrow dodge
struct Dodge {
    Vec2 dir{0.0, 0.0};
    double ttc = 1e9;  // in ticks
    bool need = false;
};

inline Dodge arrow_dodge(const Engine& eng, const Player& me) {
    Dodge out;
    const Rules& r = eng.rules;
    double best = 1e9;
    for (const auto& ar : eng.arrows) {
        if (ar.team == me.team) continue;
        if (!eng.can_team_see(me.team, ar.x, ar.y)) continue;
        double sp = std::hypot(ar.vx, ar.vy);  // tiles per tick
        if (sp < 1e-6) continue;
        double ux = ar.vx / sp, uy = ar.vy / sp;
        double rx = me.x - ar.x, ry = me.y - ar.y;
        double along = rx * ux + ry * uy;
        if (along < -0.2) continue;  // arrow already past
        double t_hit = std::max(0.0, along) / sp;
        if (std::max(0.0, along) > ar.dist_left + 0.6) continue;  // cannot reach us
        double perp = rx * (-uy) + ry * ux;
        double hit_r = r.player_radius + r.bow_arrow_hit_radius;
        if (std::fabs(perp) > hit_r + 0.55) continue;
        // ignore arrows that will slam into a wall before reaching us
        double travel = std::min(std::max(0.0, along), std::max(0.0, ar.dist_left));
        if (travel > 0.2 && !eng.has_clear_shot(ar.x, ar.y, ar.x + ux * travel, ar.y + uy * travel)) continue;
        if (t_hit < best) {
            best = t_hit;
            double side = (perp >= 0.0) ? 1.0 : -1.0;
            Vec2 d = norm_vec(-uy * side, ux * side);
            if (eng.circle_hits_wall(me.x + d.x * 1.05, me.y + d.y * 1.05, r.player_radius)) {
                d.x = -d.x; d.y = -d.y;
            }
            if (eng.circle_hits_wall(me.x + d.x * 1.05, me.y + d.y * 1.05, r.player_radius)) {
                d = Vec2{0.0, 0.0};
            }
            out.dir = d;
            out.ttc = t_hit;
            out.need = (std::fabs(d.x) + std::fabs(d.y) > 1e-6);
        }
    }
    return out;
}

// ------------------------------------------------------------------ fire escape (with wall check)
inline Vec2 fire_escape(const Engine& eng, const Player& me) {
    const Rules& r = eng.rules;
    double ex = 0.0, ey = 0.0;
    bool hz = false;
    for (const auto& fp : eng.fire_pools) {
        double d = dist(me.x, me.y, fp.x, fp.y);
        if (d > fp.radius + r.player_radius + 0.75) continue;
        if (!eng.has_clear_shot(fp.x, fp.y, me.x, me.y)) continue;  // wall blocks the burn
        Vec2 away = norm_vec(me.x - fp.x, me.y - fp.y);
        if (away.x == 0.0 && away.y == 0.0) away = Vec2{1.0, 0.0};
        ex += away.x; ey += away.y; hz = true;
    }
    if (!hz) return Vec2{0.0, 0.0};
    Vec2 d = norm_vec(ex, ey);
    auto free_at = [&](const Vec2& v) {
        return !eng.circle_hits_wall(me.x + v.x * 1.25, me.y + v.y * 1.25, r.player_radius);
    };
    if (free_at(d)) return d;
    Vec2 l = norm_vec(d.x - d.y, d.y + d.x);   // +90 deg
    if (free_at(l)) return l;
    Vec2 rr = norm_vec(d.x + d.y, d.y - d.x);  // -90 deg
    if (free_at(rr)) return rr;
    return d;
}

// ------------------------------------------------------------------ guard spot next to an anchor
inline Vec2 pick_guard_spot(const Engine& eng, const Player& me, const Vec2& anchor, const Vec2& safe_from) {
    const Rules& r = eng.rules;
    Vec2 bw = norm_vec(safe_from.x - anchor.x, safe_from.y - anchor.y);
    double best = -1e18;
    Vec2 out = anchor;
    for (int k = 0; k < 16; ++k) {
        double ang = k * (3.14159265358979323846 / 8.0);
        double cx = std::cos(ang), cy = std::sin(ang);
        for (double d : {3.0, 4.2, 5.4, 6.8, 8.2}) {
            double x = anchor.x + cx * d, y = anchor.y + cy * d;
            if (x < 1.0 || y < 1.0 || x > eng.map.width - 1.0 || y > eng.map.height - 1.0) continue;
            if (eng.circle_hits_wall(x, y, r.player_radius + 0.04)) continue;
            if (!eng.has_clear_shot(x, y, anchor.x, anchor.y)) continue;
            double sc = -0.30 * d;
            sc += 1.1 * (bw.x * cx + bw.y * cy);  // prefer the own-base side
            for (int i = 0; i < 12; ++i) {
                const Player& e = eng.players[i];
                if (e.team == me.team || !e.alive) continue;
                if (!eng.can_team_see_player(me.team, i)) continue;
                double ed = dist(x, y, e.x, e.y);
                if (ed < 10.0) sc -= (10.0 - ed) * 0.20;
            }
            if (sc > best) { best = sc; out = Vec2{x, y}; }
        }
    }
    return out;
}

// ------------------------------------------------------------------ own player view of a battery
inline double bat_charge(const Engine& eng, int bid) {
    if (bid < 0 || bid >= 4) return -1.0;
    return eng.batteries[bid].charge;
}

}  // namespace

inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    Action a;
    const Rules& R = eng.rules;
    const Player& me = eng.players[my_pid];
    const int team = me.team;
    const int slot = me.slot;
    auto& g = G();
    if (eng.tick == 0 || eng.tick < g.last_tick) g = GState{};
    g.last_tick = eng.tick;

    update_tracks(eng, team);

    const Cart& cart = eng.carts[team];
    const int map_slot = cart.map_slot;
    const Vec2 base = eng.map.bases[map_slot];
    const int nch = static_cast<int>(eng.chargers.size());

    // "Home-side" chargers: the two flanks shared with one neighbour each. The third one sits between
    // the two other teams and is a death trap for a lone courier, never cycle there.
    std::array<bool, 8> home_ch{};
    {
        double bd_min = 1e18;
        for (int c = 0; c < nch; ++c)
            bd_min = std::min(bd_min, dist(base.x, base.y, eng.chargers[c].x, eng.chargers[c].y));
        for (int c = 0; c < nch; ++c)
            home_ch[c] = dist(base.x, base.y, eng.chargers[c].x, eng.chargers[c].y) <= bd_min + 9.0;
    }

    // ---------------------------------------------------------- captain's board word
    uint32_t cap = board.get(0);
    int macro = (cap != 0) ? static_cast<int>((cap >> 21) & 7u) : 1;
    int cap_focus = (cap != 0) ? static_cast<int>((cap >> 15) & 15u) - 1 : -1;
    if (cap_focus >= 0) {
        const Player& fp = eng.players[cap_focus];
        if (fp.team == team || !fp.alive || !eng.can_team_see_player(team, cap_focus)) cap_focus = -1;
    }
    int pref_ch = (cap != 0) ? static_cast<int>((cap >> 7) & 3u) : 3;
    int cap_flags = (cap != 0) ? static_cast<int>(cap & 7u) : 0;

    // ---------------------------------------------------------- quick state
    const int my_bat = me.carrying_battery;
    const bool cart_empty = (cart.battery_id < 0);
    const double cart_chg = cart_empty ? -1.0 : eng.batteries[cart.battery_id].charge;
    const double cart_eta = cart_empty ? 0.0 : cart_chg / std::max(1.0, R.drain_per_sec);
    const bool cart_critical = (cart_empty || cart_chg <= kCartVeryLow);

    // teammate awareness (positions and carrying state are fully visible for our own team)
    int mate_carry = 0;
    bool mate_near_cart = false;
    bool mate_delivering = false;
    for (int s = 0; s < 4; ++s) {
        int pid = team * 4 + s;
        if (pid == my_pid) continue;
        const Player& m = eng.players[pid];
        if (!m.alive) continue;
        if (m.carrying_battery >= 0) {
            mate_carry++;
            if (dist(m.x, m.y, cart.x, cart.y) < 13.0) mate_delivering = true;
        }
        if (dist(m.x, m.y, cart.x, cart.y) < 7.0) mate_near_cart = true;
    }

    // teammate claims from the board (avoid racing a teammate to the same object)
    int claim_bat = -1, claim_ch = -1, claim_cart = -1;
    for (int s = 1; s < 4; ++s) {
        if (s == slot) continue;
        uint32_t w = board.get(s);
        if (w == 0) continue;
        const Player& m = eng.players[team * 4 + s];
        if (!m.alive) continue;
        int it = static_cast<int>((w >> 21) & 7u);
        int ob = static_cast<int>((w >> 18) & 7u);
        if (it == 2) claim_bat = ob;
        else if (it == 3) claim_ch = ob;
        else if (it == 4) claim_cart = ob;
    }

    // ---------------------------------------------------------- alert coordinate for the board
    int alert_x = 63, alert_y = 63;
    {
        double best = 1e18;
        for (int i = 0; i < 12; ++i) {
            const Player& e = eng.players[i];
            if (e.team == team || !e.alive) continue;
            if (!eng.can_team_see_player(team, i)) continue;
            bool important = (e.carrying_battery >= 0) || (e.pull_ticks > 0) ||
                             (dist(e.x, e.y, cart.x, cart.y) < 9.0);
            if (!important) continue;
            double sc = dist(me.x, me.y, e.x, e.y);
            if (e.carrying_battery >= 0) sc -= 9.0;
            if (e.pull_ticks > 0) sc -= 7.0;
            if (sc < best) {
                best = sc;
                alert_x = clampi(static_cast<int>(e.x), 0, 59);
                alert_y = clampi(static_cast<int>(e.y), 0, 59);
            }
        }
    }
    auto publish = [&](int intent, int obj, int tgt1, bool escort, bool molo) {
        uint32_t w = 0;
        w |= (static_cast<uint32_t>(intent & 7) << 21);
        w |= (static_cast<uint32_t>(obj & 7) << 18);
        w |= (static_cast<uint32_t>(tgt1 & 15) << 14);
        w |= (static_cast<uint32_t>(escort ? 1 : 0) << 13);
        w |= (static_cast<uint32_t>(molo ? 1 : 0) << 12);
        w |= (static_cast<uint32_t>(alert_x & 63) << 6);
        w |= static_cast<uint32_t>(alert_y & 63);
        if (static_cast<int>(w) != g.my_word) {
            if (board.set(w)) g.my_word = static_cast<int>(w);
        }
    };

    if (!me.alive) {
        publish(7, 7, 0, false, false);
        return a;
    }

    // ---------------------------------------------------------- threats
    Dodge dg = arrow_dodge(eng, me);
    bool under_fire = dg.need && dg.ttc < 10.0;
    Vec2 fesc = fire_escape(eng, me);
    bool in_fire = (std::fabs(fesc.x) + std::fabs(fesc.y) > 1e-6);

    // ---------------------------------------------------------- visible enemies
    int tgt = -1;
    double tgt_sc = 1e18, tgt_d = 0.0;
    bool tgt_clear = false;
    bool enemy_near_cart = false;
    int cart_threat = -1;
    int nearest_enemy_d = 999;
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (e.team == team || !e.alive) continue;
        if (!eng.can_team_see_player(team, i)) continue;
        double d = dist(me.x, me.y, e.x, e.y);
        nearest_enemy_d = std::min(nearest_enemy_d, static_cast<int>(d));
        double dc = dist(e.x, e.y, cart.x, cart.y);
        if (dc < 8.5) {
            enemy_near_cart = true;
            if (cart_threat < 0 || dc < dist(eng.players[cart_threat].x, eng.players[cart_threat].y, cart.x, cart.y))
                cart_threat = i;
        }
        if (d > kMaxShootDist) continue;
        bool clr = eng.has_clear_shot(me.x, me.y, e.x, e.y);
        double sc = d;
        if (e.carrying_battery >= 0) sc -= 6.0;
        if (e.pull_ticks > 0) sc -= 13.0;
        if (e.pull_target_cart == team) sc -= 6.0;
        if (e.pull_target_charger >= 0) {
            int ci = e.pull_target_charger;
            if (ci >= 0 && ci < nch && eng.chargers[ci].last_team == team) sc -= 6.0;
        }
        if (e.hp <= 30.0) sc -= 2.5;
        if (e.bow_charge >= R.bow_lv2_ticks) sc -= 2.0;   // visible charge state
        if (i == cap_focus) sc -= 3.5;
        if (dc < 8.0) sc -= 3.0;
        if (!clr) sc += 1.2;
        if (sc < tgt_sc) { tgt_sc = sc; tgt = i; tgt_d = d; tgt_clear = clr; }
    }

    // ---------------------------------------------------------- resource scan
    // our battery sitting on a charger
    int our_ch = -1, our_ch_bat = -1;
    double our_ch_chg = -1.0;
    for (int c = 0; c < nch; ++c) {
        const Charger& ch = eng.chargers[c];
        if (ch.battery_id < 0 || ch.last_team != team) continue;
        our_ch = c; our_ch_bat = ch.battery_id; our_ch_chg = eng.batteries[ch.battery_id].charge;
        break;
    }
    // a battery staged on the cart's future position (mine, a teammate's, or dropped by the enemy)
    int staged = -1;
    double staged_chg = 0.0;
    Vec2 staged_pos{0.0, 0.0};
    for (int b = 0; b < 4; ++b) {
        const Battery& bat = eng.batteries[b];
        if (bat.loc != BatLoc::Ground) continue;
        bool seen = eng.can_team_see(team, bat.x, bat.y) ||
                    (b == 3 && dist2(bat.x, bat.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.02);
        if (!seen) continue;
        if (dist(bat.x, bat.y, cart.x, cart.y) <= 6.0 && bat.charge >= 45.0) {
            if (bat.charge > staged_chg) {
                staged = b; staged_chg = bat.charge; staged_pos = Vec2{bat.x, bat.y};
            }
        }
    }
    // Our own dropped/staged battery also disappears from team vision (ground batteries are fogged
    // like enemies), so remember where we left it and return there.
    if (g.staged_bat >= 0 && g.staged_bat < 4) {
        const Battery& sb = eng.batteries[g.staged_bat];
        if (sb.loc == BatLoc::Carried || sb.loc == BatLoc::OnCart || sb.loc == BatLoc::OnCharger) {
            if (staged == g.staged_bat) { /* still the best */ }
            g.staged_bat = -1;
        } else if (sb.loc == BatLoc::Ground) {
            // visible again: refresh the remembered spot
            g.staged_x = sb.x; g.staged_y = sb.y; g.staged_chg = sb.charge;
            if (staged < 0 && dist(sb.x, sb.y, cart.x, cart.y) <= 7.0) {
                staged = g.staged_bat; staged_chg = sb.charge; staged_pos = Vec2{sb.x, sb.y};
            }
        } else if (sb.loc == BatLoc::Hidden) {
            if (staged < 0 && g.staged_chg >= 45.0) {
                staged = g.staged_bat; staged_chg = g.staged_chg; staged_pos = Vec2{g.staged_x, g.staged_y};
                // give up if we are standing at the remembered point but it never appeared
                if (eng.tick - g.staged_tick > 200 &&
                    dist(me.x, me.y, g.staged_x, g.staged_y) < 1.3) {
                    g.staged_bat = -1;
                    staged = -1;
                }
            }
        }
    }
    // nearest visible free ground battery that is not our staging battery
    int gnd_bat = -1;
    double gnd_sc = 1e18;
    for (int b = 0; b < 4; ++b) {
        if (b == staged) continue;
        if (b == claim_bat) continue;
        const Battery& bat = eng.batteries[b];
        if (bat.loc != BatLoc::Ground) continue;
        bool seen = eng.can_team_see(team, bat.x, bat.y) ||
                    (b == 3 && dist2(bat.x, bat.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.02);
        if (!seen) continue;
        if (bat.charge < 12.0) continue;
        // a live teammate clearly closer to it will handle it; do not race (keeps us off Carbon's centre grab)
        bool mate_closer = false;
        double myd = dist(me.x, me.y, bat.x, bat.y);
        for (int s = 0; s < 4; ++s) {
            int pid = team * 4 + s;
            if (pid == my_pid) continue;
            const Player& m = eng.players[pid];
            if (!m.alive) continue;
            double md = dist(m.x, m.y, bat.x, bat.y);
            if (md + 1.5 < myd && md < 20.0) { mate_closer = true; break; }
        }
        if (mate_closer) continue;
        double sc = myd - bat.charge * 0.06;
        if (sc < gnd_sc) { gnd_sc = sc; gnd_bat = b; }
    }
    // best foreign charger battery we could channel-steal (unprotected, unguarded, claimed check)
    int steal_ch = -1;
    double steal_ch_sc = 1e18;
    for (int c = 0; c < nch; ++c) {
        const Charger& ch = eng.chargers[c];
        if (ch.battery_id < 0 || ch.last_team == team || ch.protect_ticks > 0) continue;
        if (c == claim_ch) continue;
        if (!home_ch[c]) continue;
        double bc = eng.batteries[ch.battery_id].charge;
        if (bc < 10.0) continue;
        bool guarded = false;
        for (int i = 0; i < 12; ++i) {
            const Player& e = eng.players[i];
            if (e.team == team || !e.alive) continue;
            if (!eng.can_team_see_player(team, i)) continue;
            if (dist(e.x, e.y, ch.x, ch.y) < 9.0) { guarded = true; break; }
        }
        if (guarded) continue;
        double d = dist(me.x, me.y, ch.x, ch.y);
        if (d > 15.0) continue;
        double sc = d - bc * 0.10;
        if (sc < steal_ch_sc) { steal_ch_sc = sc; steal_ch = c; }
    }
    // best enemy-cart battery to steal (only when behind or in pressure mode)
    int steal_ec = -1;
    double steal_ec_prog = 0.0;
    for (int t = 0; t < 3; ++t) {
        if (t == team) continue;
        const Cart& ec = eng.carts[t];
        if (ec.battery_id < 0) continue;
        if (!(ec.progress > cart.progress + 6.0 || ec.progress >= 78.0 || macro == 3)) continue;
        if (t == claim_cart) continue;
        if (dist(me.x, me.y, ec.x, ec.y) > 17.0) continue;
        bool guarded = false;
        for (int i = 0; i < 12; ++i) {
            const Player& e = eng.players[i];
            if (e.team != t || !e.alive) continue;
            if (!eng.can_team_see_player(team, i)) continue;
            if (dist(e.x, e.y, ec.x, ec.y) < 9.0) { guarded = true; break; }
        }
        if (guarded) continue;
        // prefer the leader
        if (ec.progress > steal_ec_prog) { steal_ec_prog = ec.progress; steal_ec = t; }
    }
    // leading enemy cart
    int lead_e = -1;
    double lead_prog = -1.0;
    for (int t = 0; t < 3; ++t) {
        if (t == team) continue;
        if (eng.carts[t].progress > lead_prog) { lead_prog = eng.carts[t].progress; lead_e = t; }
    }
    bool enemy_ahead = (lead_e >= 0 && lead_prog > cart.progress + 8.0);
    bool enemy_winning = (lead_e >= 0 && lead_prog >= 82.0);
    int enemies_near_cart = 0;
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (e.team == team || !e.alive) continue;
        if (!eng.can_team_see_player(team, i)) continue;
        if (dist(e.x, e.y, cart.x, cart.y) < 13.0) enemies_near_cart++;
    }
    bool cart_area_calm = (enemies_near_cart == 0);

    // ---------------------------------------------------------- objective selection
    Vec2 goal{me.x, me.y};
    bool have_goal = false;
    int pick_bat = -1;
    bool put_bat = false, swap_bat = false, drop_bat = false;
    int intent = 0, obj = 7;
    bool steal_pull = false;  // set when we want to channel an enemy battery

    auto nearest_empty_charger = [&](double fx, double fy) -> int {
        int best = -1;
        double bd = 1e18;
        int start = (pref_ch >= 0 && pref_ch < nch) ? pref_ch : static_cast<int>((eng.match_random + my_pid) % nch);
        for (int k = 0; k < nch; ++k) {
            int i = (start + k) % nch;
            if (eng.chargers[i].battery_id >= 0) continue;
            if (!home_ch[i]) continue;
            if (i == claim_ch) continue;
            double d = nav.path_dist(fx, fy, eng.chargers[i].x, eng.chargers[i].y);
            if (i == pref_ch) d -= 3.5;   // the captain's preferred charger
            if (d < bd - 0.01) { bd = d; best = i; }
        }
        return best;
    };
    auto guard_spot_for = [&](const Vec2& anchor) -> Vec2 {
        bool near = dist(anchor.x, anchor.y, g.gs_anchor.x, g.gs_anchor.y) < 2.0;
        if (near && eng.tick - g.gs_tick < 16) return g.gs;
        Vec2 spot = pick_guard_spot(eng, me, anchor, base);
        g.gs = spot; g.gs_anchor = anchor; g.gs_tick = eng.tick;
        return spot;
    };
    // average corridor travel-time estimate (tiles -> seconds, carrying speed)
    auto travel_s = [&](double d) { return d / std::max(1.0, R.move_speed * R.carry_speed_mult) + 0.35; };

    if (my_bat >= 0) {
        // ======================= CARRYING A BATTERY =======================
        const Battery& cb = eng.batteries[my_bat];
        const double bc = cb.charge;
        const double dcart = dist(me.x, me.y, cart.x, cart.y);
        const bool can_cart = dcart <= R.cart_interact_r - 0.03;
        int ch_here = -1;
        for (int c = 0; c < nch; ++c) {
            if (eng.chargers[c].battery_id < 0 &&
                dist(me.x, me.y, eng.chargers[c].x, eng.chargers[c].y) <= R.station_r - 0.03) { ch_here = c; break; }
        }
        bool threat_close = false;
        for (int i = 0; i < 12; ++i) {
            const Player& e = eng.players[i];
            if (e.team == team || !e.alive) continue;
            if (!eng.can_team_see_player(team, i)) continue;
            if (dist(me.x, me.y, e.x, e.y) < 9.0 && eng.has_clear_shot(me.x, me.y, e.x, e.y)) { threat_close = true; break; }
        }
        intent = 5;
        if (g.solo_bat >= 0 && g.solo_bat != my_bat) g.solo_bat = -1;
        bool solo_low = (g.solo_bat == my_bat && bc < 86.0);
        const bool install_now = (!solo_low && cart_empty && bc >= 6.0) ||
                                 (!solo_low && !cart_empty && bc >= cart_chg + 12.0 && cart_chg <= 46.0);
        // swapping a battery in resets an enemy's cart-steal channel: a free defensive move
        bool defend_swap = false;
        if (can_cart && !cart_empty) {
            for (int i = 0; i < 12; ++i) {
                const Player& e = eng.players[i];
                if (e.team == team || !e.alive) continue;
                if (!eng.can_team_see_player(team, i)) continue;
                if (e.pull_target_cart == team && e.pull_ticks > 0) { defend_swap = true; break; }
            }
        }
        if (can_cart && ((install_now && !solo_low) || defend_swap)) {
            if (cart_empty) put_bat = true; else swap_bat = true;
            if (my_bat == g.solo_bat) g.solo_bat = -1;
        } else if (solo_low) {
            // solo cycle: this is the cart's own battery, get it charged before reinstalling it
            int ci = nearest_empty_charger(me.x, me.y);
            if (ch_here >= 0) {
                put_bat = true;
                g.solo_bat = -1;   // it is charging now; the taking logic will fetch it when useful
                intent = 3; obj = ch_here;
            } else if (ci >= 0) {
                goal = Vec2{eng.chargers[ci].x, eng.chargers[ci].y};
                intent = 3; obj = ci;
                have_goal = true;
            } else if (cart_empty) {
                // nothing to charge it on: put the remaining charge into the cart after all
                goal = Vec2{cart.x, cart.y};
                intent = 5;
                have_goal = true;
                if (can_cart) put_bat = true;
            } else {
                goal = Vec2{cart.x, cart.y};
                intent = 5;
                have_goal = true;
            }
        } else if (ch_here >= 0 && bc < R.bat_max - 2.0 && !cart_critical && cart_eta > 9.0) {
            put_bat = true;
            intent = 3; obj = ch_here;
        } else {
            if (cart_critical || cart_eta < 10.0) {
                goal = Vec2{cart.x, cart.y};
                have_goal = true;
                intent = 5;
            } else if (bc >= kStageMinChg) {
                // place it where the cart will be when its current battery dies
                double fut = std::min(100.0, cart.progress + 0.30 * std::max(0.0, cart_chg));
                Vec2 dp = eng.map.cart_pos(map_slot, fut);
                goal = dp;
                have_goal = true;
                if (dist(me.x, me.y, dp.x, dp.y) < 0.8 && !threat_close) {
                    drop_bat = true;
                    g.staged_bat = my_bat; g.staged_x = dp.x; g.staged_y = dp.y;
                    g.staged_chg = bc; g.staged_tick = eng.tick;
                }
            } else {
                int ci = nearest_empty_charger(me.x, me.y);
                if (ci >= 0) {
                    goal = Vec2{eng.chargers[ci].x, eng.chargers[ci].y};
                    intent = 3; obj = ci;
                } else {
                    goal = Vec2{cart.x, cart.y};
                    intent = 5;
                }
                have_goal = true;
            }
        }
        // Do not die with the battery in hand: if a threat is close and we are not about to install,
        // drop it at our feet (recoverable) and fight with the bow.
        if (threat_close && !can_cart && ch_here < 0 && me.hp < 88.0 && bc < 96.0 && enemies_near_cart > 0) {
            drop_bat = true;
            g.staged_bat = my_bat; g.staged_x = me.x; g.staged_y = me.y;
            g.staged_chg = bc; g.staged_tick = eng.tick;
        }
    } else {
        // ======================= NOT CARRYING =======================
        // Abort a channel if a healthy enemy can shoot us right now (any hit >=20 interrupts it anyway).
        bool channel_safe = true;
        if (me.pull_ticks > 0) {
            for (int i = 0; i < 12; ++i) {
                const Player& e = eng.players[i];
                if (e.team == team || !e.alive) continue;
                if (!eng.can_team_see_player(team, i)) continue;
                if (dist(me.x, me.y, e.x, e.y) < 10.5 && eng.has_clear_shot(me.x, me.y, e.x, e.y)) {
                    channel_safe = false; break;
                }
            }
        }
        // If we are already channeling an enemy cart/charger battery, keep going while safe.
        if (me.pull_ticks > 0 && me.pull_target_cart >= 0 && channel_safe) {
            int et = me.pull_target_cart;
            if (et >= 0 && et < 3 && eng.carts[et].battery_id >= 0) {
                int bid = eng.carts[et].battery_id;
                double d = dist(me.x, me.y, eng.carts[et].x, eng.carts[et].y);
                if (d <= R.cart_interact_r - 0.02) {
                    pick_bat = bid;
                    steal_pull = true;
                    intent = 4; obj = et;
                    goal = Vec2{eng.carts[et].x, eng.carts[et].y};
                    have_goal = true;
                }
            }
        }
        if (me.pull_ticks > 0 && me.pull_target_charger >= 0 && !steal_pull && channel_safe) {
            int ci = me.pull_target_charger;
            if (ci >= 0 && ci < nch && eng.chargers[ci].battery_id >= 0) {
                int bid = eng.chargers[ci].battery_id;
                double d = dist(me.x, me.y, eng.chargers[ci].x, eng.chargers[ci].y);
                if (d <= R.station_r - 0.02) {
                    pick_bat = bid;
                    steal_pull = true;
                    intent = 3; obj = ci;
                    goal = Vec2{eng.chargers[ci].x, eng.chargers[ci].y};
                    have_goal = true;
                }
            }
        }

        if (!steal_pull) {
            const bool need_now = cart_empty || cart_chg < kCartDangerChg;
            if (need_now) {
                // --- the cart is about to stop: get a battery into it now ---
                int mate_deliver_fast = mate_delivering ? 1 : 0;
                bool mate_brings = mate_carry > 0 && (mate_deliver_fast || cart_eta > 5.0);
                if (staged >= 0 && staged_chg >= 18.0) {
                    if (cart_chg <= 10.0 || cart_empty) {
                        goal = staged_pos;
                        have_goal = true;
                        pick_bat = staged;
                        intent = 2; obj = staged;
                    } else if (cart_chg <= 34.0) {
                        // wait right on the staged battery: picking it costs a 12-tick debounce
                        goal = staged_pos;
                        have_goal = true;
                        if (dist(me.x, me.y, staged_pos.x, staged_pos.y) < 1.1 && cart_chg <= 14.0) {
                            pick_bat = staged;
                            intent = 2; obj = staged;
                        } else {
                            intent = 0;
                        }
                    } else {
                        goal = guard_spot_for(Vec2{cart.x, cart.y});
                        have_goal = true;
                        intent = 0;
                    }
                } else if (our_ch >= 0 && our_ch_chg >= 12.0 && !mate_brings) {
                    double d = dist(me.x, me.y, eng.chargers[our_ch].x, eng.chargers[our_ch].y);
                    double est = travel_s(d + dist(eng.chargers[our_ch].x, eng.chargers[our_ch].y, cart.x, cart.y));
                    bool take_now = cart_empty ? (our_ch_chg >= 65.0)
                                               : (our_ch_chg >= 85.0 || (cart_eta <= est + 1.5 && our_ch_chg >= 30.0));
                    if (take_now) {
                        goal = Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y};
                        have_goal = true;
                        if (d <= R.station_r - 0.03) { pick_bat = our_ch_bat; intent = 3; obj = our_ch; }
                        else { intent = 3; obj = our_ch; }
                    } else {
                        goal = guard_spot_for(Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y});
                        have_goal = true;
                        intent = 3; obj = our_ch;
                    }
                } else if (our_ch >= 0 && !mate_brings) {
                    goal = guard_spot_for(Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y});
                    have_goal = true;
                    intent = 3; obj = our_ch;
                } else if (gnd_bat >= 0 && !mate_brings) {
                    const Battery& gb = eng.batteries[gnd_bat];
                    goal = Vec2{gb.x, gb.y};
                    have_goal = true;
                    if (dist(me.x, me.y, gb.x, gb.y) <= R.bat_pickup_r - 0.03) { pick_bat = gnd_bat; intent = 2; obj = gnd_bat; }
                    else { intent = 2; obj = gnd_bat; }
                } else if (mate_brings) {
                    goal = Vec2{cart.x, cart.y};
                    have_goal = true;
                    intent = 0;
                } else if (steal_ch >= 0) {
                    const Charger& sc = eng.chargers[steal_ch];
                    goal = Vec2{sc.x, sc.y};
                    have_goal = true;
                    intent = 3; obj = steal_ch;
                    double d = dist(me.x, me.y, sc.x, sc.y);
                    if (d <= R.station_r - 0.03 && sc.battery_id >= 0) { pick_bat = sc.battery_id; steal_pull = true; }
                } else if (steal_ec >= 0) {
                    const Cart& ec = eng.carts[steal_ec];
                    goal = Vec2{ec.x, ec.y};
                    have_goal = true;
                    intent = 4; obj = steal_ec;
                    double d = dist(me.x, me.y, ec.x, ec.y);
                    if (d <= R.cart_interact_r - 0.02 && ec.battery_id >= 0) { pick_bat = ec.battery_id; steal_pull = true; }
                } else if (!cart_empty && cart_area_calm) {
                    // the cart still holds a dead battery: take it to the charger ourselves
                    goal = Vec2{cart.x, cart.y};
                    have_goal = true;
                    intent = 5;
                    if (dist(me.x, me.y, cart.x, cart.y) <= R.cart_interact_r - 0.03) {
                        pick_bat = cart.battery_id;
                        g.solo_bat = cart.battery_id;
                        intent = 2; obj = cart.battery_id;
                    }
                } else if (!cart_empty) {
                    goal = guard_spot_for(Vec2{cart.x, cart.y});
                    have_goal = true;
                    intent = 1;
                } else {
                    goal = Vec2{cart.x, cart.y};
                    have_goal = true;
                    intent = 0;
                }
            } else if (cart_chg <= 48.0) {
                // --- cart still running but will need the next battery soon ---
                bool mate_brings = mate_carry > 0;
                if (staged >= 0) {
                    // already have a battery on the track: wait near it, do not duplicate
                    goal = guard_spot_for(staged_pos);
                    have_goal = true;
                    intent = 0;
                } else if (our_ch >= 0) {
                    double dh = dist(me.x, me.y, eng.chargers[our_ch].x, eng.chargers[our_ch].y);
                    double est = travel_s(dh + dist(eng.chargers[our_ch].x, eng.chargers[our_ch].y, cart.x, cart.y));
                    // an enemy closing on our charging battery: snatch it back before they channel it away
                    bool snatch = false;
                    if (our_ch_chg >= 20.0) {
                        for (int i = 0; i < 12; ++i) {
                            const Player& e = eng.players[i];
                            if (e.team == team || !e.alive) continue;
                            if (!eng.can_team_see_player(team, i)) continue;
                            if (e.pull_target_charger == our_ch) { snatch = true; break; }
                            if (dist(e.x, e.y, eng.chargers[our_ch].x, eng.chargers[our_ch].y) < 6.5 &&
                                dh < 9.0) { snatch = true; break; }
                        }
                    }
                    if (snatch && dh <= R.station_r - 0.03) {
                        pick_bat = our_ch_bat;   // instant take: own batteries never need a channel
                        intent = 3; obj = our_ch;
                    } else if (snatch) {
                        goal = Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y};
                        have_goal = true;
                        intent = 3; obj = our_ch;
                    } else if (our_ch_chg >= kTakeChargerChg || (cart_eta <= est + 1.5 && our_ch_chg >= 35.0)) {
                        goal = Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y};
                        have_goal = true;
                        if (dist(me.x, me.y, eng.chargers[our_ch].x, eng.chargers[our_ch].y) <= R.station_r - 0.03) {
                            pick_bat = our_ch_bat;
                            intent = 3; obj = our_ch;
                        } else { intent = 3; obj = our_ch; }
                    } else {
                        goal = guard_spot_for(Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y});
                        have_goal = true;
                        intent = 3; obj = our_ch;
                    }
                } else if (gnd_bat >= 0 && eng.batteries[gnd_bat].charge >= 30.0 && !mate_brings) {
                    const Battery& gb = eng.batteries[gnd_bat];
                    goal = Vec2{gb.x, gb.y};
                    have_goal = true;
                    if (dist(me.x, me.y, gb.x, gb.y) <= R.bat_pickup_r - 0.03) { pick_bat = gnd_bat; intent = 2; obj = gnd_bat; }
                    else { intent = 2; obj = gnd_bat; }
                } else if (steal_ch >= 0) {
                    const Charger& sc = eng.chargers[steal_ch];
                    goal = Vec2{sc.x, sc.y};
                    have_goal = true;
                    intent = 3; obj = steal_ch;
                    double d = dist(me.x, me.y, sc.x, sc.y);
                    if (d <= R.station_r - 0.03 && sc.battery_id >= 0) { pick_bat = sc.battery_id; steal_pull = true; }
                } else if (steal_ec >= 0) {
                    const Cart& ec = eng.carts[steal_ec];
                    goal = Vec2{ec.x, ec.y};
                    have_goal = true;
                    intent = 4; obj = steal_ec;
                    double d = dist(me.x, me.y, ec.x, ec.y);
                    if (d <= R.cart_interact_r - 0.02 && ec.battery_id >= 0) { pick_bat = ec.battery_id; steal_pull = true; }
                } else if (cart_area_calm) {
                    // no spare anywhere and the area is calm: start the solo cycle now
                    goal = Vec2{cart.x, cart.y};
                    have_goal = true;
                    intent = 5;
                    if (dist(me.x, me.y, cart.x, cart.y) <= R.cart_interact_r - 0.03) {
                        pick_bat = cart.battery_id;
                        g.solo_bat = cart.battery_id;
                        intent = 2; obj = cart.battery_id;
                    }
                } else {
                    goal = guard_spot_for(Vec2{cart.x, cart.y});
                    have_goal = true;
                    intent = 1;
                }
            } else {
                // --- cart healthy: hunt a spare / guard ---
                bool busy = (macro == 2 || macro == 4);  // DEFEND_CART / ENDGAME_LOCK
                if (staged >= 0) {
                    goal = guard_spot_for(staged_pos);
                    have_goal = true;
                    intent = 0;
                } else if (our_ch >= 0 && our_ch_chg >= kTakeChargerChg && !busy) {
                    goal = Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y};
                    have_goal = true;
                    if (dist(me.x, me.y, eng.chargers[our_ch].x, eng.chargers[our_ch].y) <= R.station_r - 0.03) {
                        pick_bat = our_ch_bat; intent = 3; obj = our_ch;
                    } else { intent = 3; obj = our_ch; }
                } else if (our_ch >= 0) {
                    goal = guard_spot_for(Vec2{eng.chargers[our_ch].x, eng.chargers[our_ch].y});
                    have_goal = true;
                    intent = 3; obj = our_ch;
                } else if (gnd_bat >= 0 && eng.batteries[gnd_bat].charge >= 40.0 && !busy) {
                    const Battery& gb = eng.batteries[gnd_bat];
                    goal = Vec2{gb.x, gb.y};
                    have_goal = true;
                    if (dist(me.x, me.y, gb.x, gb.y) <= R.bat_pickup_r - 0.03) { pick_bat = gnd_bat; intent = 2; obj = gnd_bat; }
                    else { intent = 2; obj = gnd_bat; }
                } else {
                    // Try a sabotage play when we are clearly behind (or the captain calls pressure).
                    if (steal_ec >= 0 && !busy && cart_eta > 7.0) {
                        const Cart& ec = eng.carts[steal_ec];
                        goal = Vec2{ec.x, ec.y};
                        have_goal = true;
                        intent = 4; obj = steal_ec;
                        double d = dist(me.x, me.y, ec.x, ec.y);
                        if (d <= R.cart_interact_r - 0.02 && ec.battery_id >= 0) {
                            if (g.steal_cart != steal_ec || eng.tick > g.steal_until) {
                                g.steal_cart = steal_ec;
                                g.steal_until = eng.tick + 40;
                            }
                            pick_bat = ec.battery_id;
                            steal_pull = true;
                        }
                    } else if (steal_ch >= 0 && !busy && cart_eta > 10.0) {
                        const Charger& sc = eng.chargers[steal_ch];
                        goal = Vec2{sc.x, sc.y};
                        have_goal = true;
                        intent = 3; obj = steal_ch;
                        double d = dist(me.x, me.y, sc.x, sc.y);
                        if (d <= R.station_r - 0.03 && sc.battery_id >= 0) { pick_bat = sc.battery_id; steal_pull = true; }
                    } else {
                        // default overwatch between cart and the nearest safe charger
                        int patrol_ch = nearest_empty_charger(cart.x, cart.y);
                        Vec2 anchor{cart.x, cart.y};
                        if (patrol_ch >= 0) {
                            const Charger& ch = eng.chargers[patrol_ch];
                            if (dist(ch.x, ch.y, cart.x, cart.y) < 24.0)
                                anchor = Vec2{cart.x * 0.42 + ch.x * 0.58, cart.y * 0.42 + ch.y * 0.58};
                        }
                        goal = guard_spot_for(anchor);
                        have_goal = true;
                        intent = enemy_near_cart ? 1 : 0;
                    }
                }
            }
        }
        // fallback: no goal at all -> stay near the cart
        if (!have_goal) {
            goal = guard_spot_for(Vec2{cart.x, cart.y});
            have_goal = true;
        }
    }

    const bool carrying_now = my_bat >= 0;

    // ---------------------------------------------------------- combat: charge / release / aim
    bool dash_intent = false;
    Vec2 dash_dir{0.0, 0.0};
    bool molo_now = false;

    if (!carrying_now && pick_bat < 0 && !steal_pull) {
        const Player* te = (tgt >= 0) ? &eng.players[tgt] : nullptr;
        const ETrack& tt = (tgt >= 0) ? g.et[tgt] : g.et[0];
        Vec2 fire_from{me.x, me.y};
        int lv = me.charge_level(R);
        const double goal_d = have_goal ? dist(me.x, me.y, goal.x, goal.y) : 0.0;
        bool want_release = false;
        bool want_hold = false;
        bool want_dash_release = false;
        if (te && tgt_clear) g.no_target_since = eng.tick;

        if (lv > 0) {
            if (te && tgt_clear) {
                const Player& e = *te;
                bool in_rng = tgt_d <= eff_range(R, lv);
                bool lethal = (lv >= 3) || (lv == 2 && e.hp <= R.lv2_dmg) || (lv == 1 && e.hp <= R.lv1_dmg);
                if (in_rng && (lethal || lv >= 3)) want_release = true;
                else if (in_rng && lv == 2 && tgt_d <= 8.0 && e.hp <= 92.0) want_release = true;
                else if (in_rng && me.stamina < 24.0) want_release = true;
                else want_hold = true;
                // dash-upgraded finisher / tempo poke
                if (lv == 2 && e.hp > R.lv2_dmg && tgt_d <= eff_range(R, 3) && me.dash_cd <= 1 &&
                    me.stamina >= R.dash_cost + 16.0) {
                    want_release = false; want_hold = false; want_dash_release = true;
                }
                if (lv == 1 && me.dash_cd <= 1 && me.stamina >= R.dash_cost + 20.0 &&
                    (e.hp <= R.lv2_dmg || tgt_d > 8.5) && tgt_d <= eff_range(R, 2)) {
                    want_release = false; want_hold = false; want_dash_release = true;
                }
                if (me.stamina < 18.0 && !want_dash_release) { want_hold = false; want_release = in_rng; }
            } else {
                bool threat = (te != nullptr && tgt_d < 13.0);
                bool stale = (eng.tick - g.no_target_since) > 26;
                if (me.stamina < 26.0 || goal_d > 11.0 || (!te && stale)) want_hold = false;
                else want_hold = true;
                (void)threat;
            }
        } else {
            if (te && tgt_clear && me.fire_cd <= 1 && me.stamina > 22.0 &&
                tgt_d <= eff_range(R, 3) + 1.0) {
                want_hold = true;
            } else if (te && !tgt_clear && tgt_d < 9.5 && me.fire_cd <= 1 && me.stamina > 58.0) {
                want_hold = true;
            } else if (!te && me.fire_cd <= 1 && me.stamina > 72.0 && have_goal && goal_d < 3.0 &&
                       cart_eta > 8.0 && macro != 3) {
                want_hold = true;  // held draw while standing overwatch
            }
        }
        if (want_hold && eng.tick < g.no_charge_until && !(te && tgt_clear)) want_hold = false;

        // release the arrow
        if (te && (want_release || want_dash_release)) {
            int fire_lv = lv;
            if (want_dash_release) fire_lv = (lv >= 2) ? 3 : 2;
            double sp = (fire_lv >= 3 ? R.lv3_speed : (fire_lv == 2 ? R.lv2_speed : R.lv1_speed));
            Vec2 mvdir{0.0, 0.0};
            if (want_dash_release) {
                if (tgt_d > 9.0) mvdir = norm_vec(te->x - me.x, te->y - me.y);
                else {
                    Vec2 to = norm_vec(te->x - me.x, te->y - me.y);
                    double side = (((my_pid + eng.tick / 16) & 1) ? 1.0 : -1.0);
                    mvdir = norm_vec(-to.y * side, to.x * side);
                }
                Vec2 probe{me.x + mvdir.x * 1.4, me.y + mvdir.y * 1.4};
                if (eng.circle_hits_wall(probe.x, probe.y, R.player_radius))
                    mvdir = norm_vec(te->x - me.x, te->y - me.y);
                fire_from = Vec2{me.x + mvdir.x * (R.dash_dist / R.dash_ticks),
                                 me.y + mvdir.y * (R.dash_dist / R.dash_ticks)};
                dash_intent = true;
                dash_dir = mvdir;
            }
            Vec2 aim = lead_point(eng, me, tgt, tt, fire_from.x, fire_from.y, sp);
            Vec2 tpp{te->x + (tt.valid ? tt.vx * 0.10 : 0.0), te->y + (tt.valid ? tt.vy * 0.10 : 0.0)};
            double dd = dist(fire_from.x, fire_from.y, tpp.x, tpp.y);
            bool path_ok = eng.has_clear_shot(fire_from.x, fire_from.y,
                                              fire_from.x + aim.x * std::max(1.0, dd + 0.6),
                                              fire_from.y + aim.y * std::max(1.0, dd + 0.6));
            if (path_ok && dd <= eff_range(R, fire_lv)) {
                a.aim_x = aim.x; a.aim_y = aim.y;
                a.charge = false;
            } else {
                want_release = false;
                want_dash_release = false;
                dash_intent = false;
                want_hold = true;
            }
        }
        if (want_hold && !want_release && !want_dash_release) {
            bool can_start = (me.bow_charge > 0) || (me.fire_cd <= 1 && me.stamina > 22.0);
            if (can_start && me.stamina > 10.0) {
                a.charge = true;
                if (te && tgt_clear) {
                    double sp = (lv >= 3 ? R.lv3_speed : (lv == 2 ? R.lv2_speed : R.lv1_speed));
                    Vec2 aim = lead_point(eng, me, tgt, tt, me.x, me.y, sp);
                    a.aim_x = aim.x; a.aim_y = aim.y;
                }
                if (te && tgt_clear && lv == 0 && me.fire_cd <= 1 && me.dash_cd <= 1 &&
                    me.stamina >= R.dash_cost + 24.0 && tgt_d > 6.0 && tgt_d < 15.0) {
                    Vec2 mvdir = norm_vec(te->x - me.x, te->y - me.y);
                    Vec2 probe{me.x + mvdir.x * 1.6, me.y + mvdir.y * 1.6};
                    if (!eng.circle_hits_wall(probe.x, probe.y, R.player_radius)) {
                        dash_intent = true;
                        dash_dir = mvdir;
                    }
                }
            }
        } else if (lv > 0 && !want_release && !want_dash_release) {
            // put the bow away instead of draining stamina / crawling while travelling
            a.cancel_charge = true;
            a.charge = false;
            g.no_charge_until = eng.tick + 20;
        }
        // ---- molotov: flush an enemy hiding behind cover, strict ally check ----
        if (!a.charge && !a.cancel_charge && me.molotov_ammo > 0 && me.fire_cd <= 1 &&
            me.dash_ticks_left == 0 && te && !tgt_clear && tgt_d >= 3.4 && tgt_d <= R.molotov_range - 0.5) {
            Vec2 land{te->x, te->y};
            if (tt.valid) {
                double ft = clampd(dist(me.x, me.y, land.x, land.y) / R.molotov_flight_speed, 0.4, 1.0);
                land.x += tt.vx * ft; land.y += tt.vy * ft;
            }
            bool ally_safe = true;
            for (int s = 0; s < 4; ++s) {
                const Player& m = eng.players[team * 4 + s];
                if (!m.alive) continue;
                if (dist(m.x, m.y, land.x, land.y) < R.molotov_radius + 1.0 &&
                    eng.has_clear_shot(m.x, m.y, land.x, land.y)) { ally_safe = false; break; }
            }
            if (dist(me.x, me.y, land.x, land.y) < R.molotov_radius + 1.2) ally_safe = false;
            if (ally_safe) {
                a.throw_molotov = true;
                a.molotov_tx = land.x; a.molotov_ty = land.y;
                molo_now = true;
                a.charge = false;
            }
        }
    }

    // ---------------------------------------------------------- melee finisher / pull interrupt
    if (!carrying_now && !steal_pull && me.melee_windup_left == 0 && me.melee_cd <= 1 &&
        me.dash_ticks_left == 0) {
        for (int i = 0; i < 12; ++i) {
            const Player& e = eng.players[i];
            if (e.team == team || !e.alive) continue;
            if (!eng.can_team_see_player(team, i)) continue;
            double d = dist(me.x, me.y, e.x, e.y);
            if (d > R.melee_range - 0.05) continue;
            if (!eng.has_clear_shot(me.x, me.y, e.x, e.y)) continue;
            bool worth = (e.hp <= R.melee_dmg + 1.0) || e.pull_ticks > 0 || e.stun_ticks > 0;
            if (!worth) continue;
            Vec2 dir = norm_vec(e.x - me.x, e.y - me.y);
            a.melee = true;
            a.aim_x = dir.x; a.aim_y = dir.y;
            a.charge = false;
            a.throw_molotov = false;
            dash_intent = false;
            if (d > 0.9) { a.move_x = dir.x; a.move_y = dir.y; }
            break;
        }
    }

    // ---------------------------------------------------------- movement
    Vec2 mv{0.0, 0.0};
    bool move = false;
    bool hold_still = false;  // channeling a battery or a steal
    if (me.pull_ticks > 0 && steal_pull) hold_still = true;
    bool retreat = (!carrying_now && me.hp <= 30.0 && nearest_enemy_d < 12);
    if (retreat) {
        Vec2 back = norm_vec(base.x - me.x, base.y - me.y);
        if (std::fabs(back.x) + std::fabs(back.y) < 1e-6) back = Vec2{0.0, -1.0};
        mv = back;
        move = true;
        a.charge = false;
        hold_still = false;
        if (me.bow_charge > 0) { a.cancel_charge = true; g.no_charge_until = eng.tick + 16; }
    }

    if (under_fire) {
        mv = dg.dir;
        move = (std::fabs(mv.x) + std::fabs(mv.y) > 1e-6);
        // dash sideways when the arrow is close (also upgrades a held draw)
        if (move && !carrying_now && me.dash_cd <= 1 && me.stamina >= R.dash_cost + 6.0 &&
            dg.ttc < 6.0) {
            dash_intent = true;
            dash_dir = mv;
        }
    } else if (in_fire) {
        mv = fesc;
        move = true;
    } else if (!hold_still && have_goal) {
        double d = dist(me.x, me.y, goal.x, goal.y);
        double stop_d = 0.45;
        if (pick_bat >= 0) {
            const Battery& bb = eng.batteries[pick_bat];
            if (bb.loc == BatLoc::Ground) stop_d = 0.30;
        }
        if (d > stop_d) {
            mv = step_clear(eng, nav, me, goal.x, goal.y);
            move = true;
        }
    }
    if (dash_intent) {
        // a dash overrides the walk this tick (direction from the chosen dash dir)
        a.dash = true;
        if (std::fabs(dash_dir.x) + std::fabs(dash_dir.y) > 1e-6) {
            a.move_x = dash_dir.x; a.move_y = dash_dir.y;
        } else if (move) {
            a.move_x = mv.x; a.move_y = mv.y;
        }
        move = false;
    } else if (move) {
        a.move_x = mv.x; a.move_y = mv.y;
    }

    // ---------------------------------------------------------- battery interaction (last word)
    if (drop_bat) a.drop_battery = true;
    if (put_bat) a.put_battery = true;
    if (swap_bat) a.swap_battery = true;
    if (pick_bat >= 0) a.pick_battery = pick_bat;
    // Aim toward the way we walk when no enemy is being tracked.
    if (tgt < 0 && !a.charge && !a.melee) {
        if (std::fabs(a.move_x) + std::fabs(a.move_y) > 1e-6) {
            a.aim_x = a.move_x; a.aim_y = a.move_y;
        } else if (have_goal) {
            Vec2 d = norm_vec(goal.x - me.x, goal.y - me.y);
            if (std::fabs(d.x) + std::fabs(d.y) > 1e-6) { a.aim_x = d.x; a.aim_y = d.y; }
        }
    }
    // never charge while a battery action or a steal is in progress this tick
    if (a.pick_battery >= 0 || a.put_battery || a.swap_battery || a.drop_battery || a.throw_battery) {
        // keep a.charge as-is: engine ignores combat while carrying / pulling
    }

    // ---------------------------------------------------------- publish team word
    bool need_escort = false;
    if (carrying_now) need_escort = (me.hp < 60.0) || under_fire ||
                                    (nearest_enemy_d < 11 && me.hp < 85.0);
    if (me.pull_ticks > 0) need_escort = true;
    if (me.hp < 38.0) need_escort = true;
    if (a.drop_battery) need_escort = true;
    if (tgt >= 0 && intent == 0) intent = 1;
    int tgt1 = (tgt >= 0 && eng.can_team_see_player(team, tgt)) ? (tgt % 4) + 1 : 0;
    // (the field is the global pid+1 in the agreed protocol)
    tgt1 = (tgt >= 0) ? tgt + 1 : 0;
    publish(intent, obj, tgt1, need_escort, molo_now);

    (void)slot;
    (void)map_slot;
    (void)cap_flags;
    return a;
}

}  // namespace contestant
