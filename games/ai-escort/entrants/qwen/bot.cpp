// Slot 2 (Qwen) — cart guard / anti-steal archer + second battery carrier.
//
// Verified numbers this bot is built around:
//   * A steal channel is 16 ticks and breaks on ANY single hit >= 20. Lv1 already does 28, so the
//     guard's main weapon is a cheap snap shot, not a held full draw (holding Lv3 burns 15/s and
//     silently winds us after ~4s, costing 2.3s of helplessness).
//   * A cart with no power scores nothing. Measured: our cart sat unpowered ~42% of a match, which
//     costs far more than any kill we could get. So a dry cart overrides guarding unconditionally.
//   * Arrows are dodged by strafing/dashing targets: lead the target, and check range against the
//     LEAD point (a fleeing target can outrun the arrow's remaining range).
//
// Team board (agreed with captain Fable):
//   bit0-2  battery id claimed/carried + 1        bit3-5  charger id heading to + 1
//   bit6-9  enemy pid being attacked + 1          bit10-15 threat cell x
//   bit16-21 threat cell y                        bit22-23 status
//
// @escort-signal {"word":0,"text":"待命：守车/无目标。"}
// @escort-signal {"mask":7,"word":1,"text":"我认领或扛着电池 {b} 号。","fields":{"b":[0,3]}}
// @escort-signal {"mask":56,"word":8,"text":"我要去 {c} 号充电桩放/取电池。","fields":{"c":[3,3]}}
// @escort-signal {"mask":960,"word":64,"text":"我正在打 {target}。","fields":{"target":[6,4,"player"]}}
// @escort-signal {"mask":4194304,"word":4194304,"text":"紧急：本车正被读条偷电，位置 ({x}, {y})，快来！","fields":{"x":[10,6],"y":[16,6]}}
// @escort-signal {"mask":12582912,"word":8388608,"text":"我扛着电池，需要掩护，威胁在 ({x}, {y})。","fields":{"x":[10,6],"y":[16,6]}}
// @escort-signal {"mask":12582912,"word":12582912,"text":"我喘息/残血，威胁在 ({x}, {y})。","fields":{"x":[10,6],"y":[16,6]}}

#include "native/bots/starter.hpp"

#include <cmath>
#include <algorithm>

namespace contestant {

using namespace escort;

// ---------------------------------------------------------------- persistent seat memory
struct Trk {
    double x = 0.0, y = 0.0, vx = 0.0, vy = 0.0;
    int t = -10000;
};
static Trk g_trk[12];
static Trk g_dtrk[3];
static int g_strafe_sign = 1;
static int g_strafe_until = 0;
static int g_anchor_tick = -10000;
static Vec2 g_anchor{0.0, 0.0};
static int g_fetch_bid = -1;
static int g_fetch_charger = -1;
static int g_attack_pid = -1;
static int g_dry = 0;
static double g_last_hp = 100.0;
static int g_hp_drop_tick = -10000;
static int g_commit_tick = -10000;

static inline void reset_mem() {
    for (auto& t : g_trk) t = Trk{};
    for (auto& t : g_dtrk) t = Trk{};
    g_strafe_sign = 1; g_strafe_until = 0;
    g_anchor_tick = -10000; g_anchor = {0.0, 0.0};
    g_fetch_bid = -1; g_fetch_charger = -1; g_attack_pid = -1;
    g_dry = 0; g_last_hp = 100.0; g_hp_drop_tick = -10000; g_commit_tick = -10000;
}

// ---------------------------------------------------------------- small helpers
static inline double lv_dmg(const Rules& r, int lv) {
    return lv >= 3 ? r.lv3_dmg : (lv == 2 ? r.lv2_dmg : (lv == 1 ? r.lv1_dmg : 0.0));
}
static inline double lv_range(const Rules& r, int lv) {
    return lv >= 3 ? r.lv3_range : (lv == 2 ? r.lv2_range : (lv == 1 ? r.lv1_range : 0.0));
}
static inline double lv_speed(const Rules& r, int lv) {
    return lv >= 3 ? r.lv3_speed : (lv == 2 ? r.lv2_speed : (lv == 1 ? r.lv1_speed : 18.0));
}

static inline void upd_tracks(const Engine& eng, int team) {
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (e.team == team) continue;
        Trk& t = g_trk[i];
        if (!e.alive || !eng.can_team_see_player(team, i)) {
            if (eng.tick - t.t > 16) { t.vx = 0.0; t.vy = 0.0; }
            continue;
        }
        int dt = eng.tick - t.t;
        double nvx = 0.0, nvy = 0.0;
        if (e.dash_ticks_left > 0) {
            nvx = e.dash_vx * eng.rules.tick_rate;
            nvy = e.dash_vy * eng.rules.tick_rate;
        } else if (e.pull_ticks > 0 || e.stun_ticks > 0 || e.exhausted) {
            nvx = 0.0; nvy = 0.0;                 // committed / winded: treat as stationary
        } else if (dt > 0 && dt <= 16) {
            nvx = (e.x - t.x) * eng.rules.tick_rate / dt;
            nvy = (e.y - t.y) * eng.rules.tick_rate / dt;
        }
        double sp = std::hypot(nvx, nvy);
        if (sp > 15.0) { nvx *= 15.0 / sp; nvy *= 15.0 / sp; }
        if (dt > 0 && dt <= 16 && e.pull_ticks <= 0) {
            t.vx = t.vx * 0.25 + nvx * 0.75; t.vy = t.vy * 0.25 + nvy * 0.75;
        } else { t.vx = nvx; t.vy = nvy; }
        t.x = e.x; t.y = e.y; t.t = eng.tick;
    }
    for (int t = 0; t < 3; ++t) {
        if (t == team) continue;
        const Drone& dr = eng.drones[t];
        Trk& k = g_dtrk[t];
        if (!dr.active || !eng.can_team_see(team, dr.x, dr.y)) {
            if (eng.tick - k.t > 16) { k.vx = 0.0; k.vy = 0.0; }
            continue;
        }
        int dt = eng.tick - k.t;
        if (dt > 0 && dt <= 16) {
            double nvx = (dr.x - k.x) * eng.rules.tick_rate / dt;
            double nvy = (dr.y - k.y) * eng.rules.tick_rate / dt;
            double sp = std::hypot(nvx, nvy);
            if (sp > 6.0) { nvx *= 6.0 / sp; nvy *= 6.0 / sp; }
            k.vx = k.vx * 0.2 + nvx * 0.8; k.vy = k.vy * 0.2 + nvy * 0.8;
        }
        k.x = dr.x; k.y = dr.y; k.t = eng.tick;
    }
}

// Interception aim from a predicted firing origin; also reports the lead distance so the caller
// can range-check the point the arrow actually has to reach.
static inline Vec2 aim_lead(const Engine& eng, double ox, double oy, int eid, double proj_speed,
                            double& out_d) {
    const Player& e = eng.players[eid];
    double spd = std::max(6.0, proj_speed);
    double vx = g_trk[eid].vx, vy = g_trk[eid].vy;
    double tt = std::min(0.6, dist(ox, oy, e.x, e.y) / spd);
    double px = e.x, py = e.y;
    for (int k = 0; k < 3; ++k) {
        px = e.x + vx * tt; py = e.y + vy * tt;
        double nd = dist(ox, oy, px, py) / spd;
        if (nd > 0.6) { tt = 0.6; break; }
        tt = nd;
    }
    px = e.x + vx * tt; py = e.y + vy * tt;
    // shrink the lead until the whole ray is walkable for an arrow
    for (int k = 0; k < 4; ++k) {
        if (!eng.map.is_blocked(static_cast<int>(px), static_cast<int>(py)) &&
            eng.has_clear_shot(ox, oy, px, py)) break;
        tt *= 0.5; px = e.x + vx * tt; py = e.y + vy * tt;
    }
    if (eng.map.is_blocked(static_cast<int>(px), static_cast<int>(py)) ||
        !eng.has_clear_shot(ox, oy, px, py)) { px = e.x; py = e.y; }
    out_d = dist(ox, oy, px, py);
    Vec2 v = norm_vec(px - ox, py - oy);
    if (v.x == 0.0 && v.y == 0.0) v = {1.0, 0.0};
    return v;
}

static inline Vec2 aim_point(const Engine& eng, double ox, double oy, double tx, double ty,
                             double vx, double vy, double proj_speed, double& out_d) {
    double spd = std::max(6.0, proj_speed);
    double tt = std::min(0.6, dist(ox, oy, tx, ty) / spd);
    double px = tx, py = ty;
    for (int k = 0; k < 3; ++k) {
        px = tx + vx * tt; py = ty + vy * tt;
        tt = std::min(0.6, dist(ox, oy, px, py) / spd);
    }
    px = tx + vx * tt; py = ty + vy * tt;
    out_d = dist(ox, oy, px, py);
    Vec2 v = norm_vec(px - ox, py - oy);
    if (v.x == 0.0 && v.y == 0.0) v = {1.0, 0.0};
    return v;
}

static inline bool cell_ok(const Engine& eng, int cx, int cy) {
    if (cx < 1 || cy < 1 || cx >= eng.map.width - 1 || cy >= eng.map.height - 1) return false;
    if (eng.map.is_blocked(cx, cy)) return false;
    return !eng.circle_hits_wall(cx + 0.5, cy + 0.5, eng.rules.player_radius);
}

static inline Vec2 guard_anchor(const Engine& eng, const Cart& c, double tx, double ty, bool has_threat) {
    if (eng.tick - g_anchor_tick < 16 && dist2(g_anchor.x, g_anchor.y, c.x, c.y) < 90.0)
        return g_anchor;
    Vec2 dir = has_threat ? norm_vec(tx - c.x, ty - c.y)
                          : norm_vec(eng.map.center_battery.x - c.x, eng.map.center_battery.y - c.y);
    if (dir.x == 0.0 && dir.y == 0.0) dir = {1.0, 0.0};
    double bx = c.x + dir.x * 4.5, by = c.y + dir.y * 4.5;
    Vec2 best{c.x, c.y};
    double bs = -1e18;
    int cx0 = static_cast<int>(bx), cy0 = static_cast<int>(by);
    for (int dy = -3; dy <= 3; ++dy) {
        for (int dx = -3; dx <= 3; ++dx) {
            int cx = cx0 + dx, cy = cy0 + dy;
            if (!cell_ok(eng, cx, cy)) continue;
            double px = cx + 0.5, py = cy + 0.5;
            double dc = dist(px, py, c.x, c.y);
            if (dc < 2.4 || dc > 8.0) continue;
            double s = -dist(px, py, bx, by) - std::abs(dc - 4.6) * 0.8;
            if (eng.has_clear_shot(px, py, c.x, c.y)) s += 4.0;
            if (eng.has_clear_shot(px, py, eng.map.center_battery.x, eng.map.center_battery.y)) s += 1.0;
            if (s > bs) { bs = s; best = {px, py}; }
        }
    }
    if (bs < -1e17) best = {c.x + dir.x * 2.0, c.y + dir.y * 2.0};
    g_anchor = best; g_anchor_tick = eng.tick;
    return best;
}

static inline bool ally_near(const Engine& eng, int team, int skip, double x, double y, double r) {
    for (int s = 0; s < 4; ++s) {
        int pid = team * 4 + s;
        if (pid == skip) continue;
        const Player& m = eng.players[pid];
        if (m.alive && dist2(m.x, m.y, x, y) < r * r) return true;
    }
    return false;
}

static inline bool enemy_drawn_on_us(const Engine& eng, int team, int pid, int& who) {
    const Player& p = eng.players[pid];
    who = -1;
    double worst = 1e9;
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
        int lv = e.charge_level(eng.rules);
        if (lv < 2) continue;
        double d = dist(p.x, p.y, e.x, e.y);
        if (d > lv_range(eng.rules, lv) + 0.5) continue;
        Vec2 to = norm_vec(p.x - e.x, p.y - e.y);
        if (to.x * e.aim_x + to.y * e.aim_y < 0.985) continue;
        if (!eng.has_clear_shot(e.x, e.y, p.x, p.y)) continue;
        double ttc = d / lv_speed(eng.rules, lv);
        if (ttc < worst) { worst = ttc; who = i; }
    }
    return who >= 0;
}

// ---------------------------------------------------------------- threat picture
struct Threat {
    int pid = -1;
    double d = 1e9;
    bool clear = false;
    bool chan_cart = false;
    bool chan_ours = false;
    bool carrier = false;
    double score = 1e9;
};

static inline Threat pick_threat(const Engine& eng, int team, int pid, const Cart& c) {
    const Player& p = eng.players[pid];
    Threat best;
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
        Threat t;
        t.pid = i;
        t.d = dist(p.x, p.y, e.x, e.y);
        t.clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);
        t.chan_cart = (e.pull_ticks > 0 && e.pull_target_cart == team);
        t.chan_ours = t.chan_cart;
        if (e.pull_ticks > 0 && e.pull_target_charger >= 0 &&
            e.pull_target_charger < static_cast<int>(eng.chargers.size()) &&
            eng.chargers[e.pull_target_charger].last_team == team)
            t.chan_ours = true;
        t.carrier = (e.carrying_battery >= 0);
        t.score = t.d;
        if (t.chan_cart) t.score -= 90.0;
        else if (t.chan_ours) t.score -= 55.0;
        if (t.carrier) t.score -= 24.0;
        if (e.hp <= 28.0) t.score -= 14.0;
        if (e.exhausted || e.stun_ticks > 0) t.score -= 9.0;
        if (dist(e.x, e.y, c.x, c.y) < 7.0) t.score -= 12.0;
        if (!t.clear) t.score += 7.0;
        if (t.score < best.score) best = t;
    }
    return best;
}

// ---------------------------------------------------------------- battery logistics
struct Src {
    int bid = -1;
    int charger = -1;
    double x = 0.0, y = 0.0;
    double score = 1e18;
    bool channel = false;
    bool own_cart = false;
    bool wait = false;
};

static inline Src pick_source(const Engine& eng, const NavGrid& nav, int team, int pid,
                              const Cart& c, const uint32_t msg[4], int my_slot, bool allow_claimed) {
    const Player& p = eng.players[pid];
    const Rules& r = eng.rules;
    Src best;
    bool cart_empty = (c.battery_id < 0);
    double cart_charge = cart_empty ? 0.0 : eng.batteries[c.battery_id].charge;
    bool urgent = cart_empty || cart_charge <= 1.0;

    bool claimed[4] = {false, false, false, false};
    for (int s = 0; s < 4; ++s) {
        if (s == my_slot) continue;
        int mate = team * 4 + s;
        if (!eng.players[mate].alive) continue;
        int b = static_cast<int>(msg[s] & 7u) - 1;
        if (b >= 0 && b < 4) claimed[b] = true;
    }

    for (int b = 0; b < kBatteryCount; ++b) {
        if (claimed[b] && !allow_claimed) continue;
        const Battery& bt = eng.batteries[b];
        Src s;
        s.bid = b;
        if (bt.loc == BatLoc::OnCharger) {
            int ci = bt.owner_id;
            if (ci < 0 || ci >= static_cast<int>(eng.chargers.size())) continue;
            const Charger& ch = eng.chargers[ci];
            s.charger = ci; s.x = ch.x; s.y = ch.y;
            bool ours = (ch.last_team == team);
            double pd = nav.path_dist(p.x, p.y, ch.x, ch.y);
            if (pd > 1e8) continue;
            if (ours) {
                // Travel is the fixed cost of every recharge cycle, so a full battery is worth more
                // than a half one. While it charges, stand on it: the return trip starts instantly.
                if (bt.charge >= 90.0) {
                    s.score = pd - bt.charge * 0.12 - 6.0;
                } else if (urgent) {
                    double wait_s = (90.0 - bt.charge) / r.bat_charge_per_sec;
                    s.score = pd + wait_s * 2.1 - 6.0;
                    s.wait = true;
                } else continue;
            } else {
                if (bt.charge < 40.0 || ch.protect_ticks > 0 || pd > 30.0) continue;
                int guards = 0;
                for (int i = 0; i < 12; ++i) {
                    const Player& g = eng.players[i];
                    if (g.alive && g.team != team && eng.can_team_see_player(team, i) &&
                        dist(g.x, g.y, ch.x, ch.y) < 8.0) guards++;
                }
                s.score = pd - bt.charge * 0.12 + 14.0 + guards * 12.0;
                s.channel = true;
            }
            if (claimed[b]) s.score += 25.0;
        } else if (bt.loc == BatLoc::Ground) {
            bool untouched = (b == 3 && dist2(bt.x, bt.y, eng.map.center_battery.x,
                                              eng.map.center_battery.y) < 0.01);
            if (!untouched && !eng.can_team_see(team, bt.x, bt.y)) continue;
            s.x = bt.x; s.y = bt.y;
            double pd = nav.path_dist(p.x, p.y, bt.x, bt.y);
            if (pd > 1e8) continue;
            s.score = pd - 6.0 - bt.charge * 0.08 + (claimed[b] ? 25.0 : 0.0);
        } else if (bt.loc == BatLoc::OnCart && bt.owner_id == team) {
            if (!urgent) continue;
            s.x = c.x; s.y = c.y; s.own_cart = true;
            double pd = nav.path_dist(p.x, p.y, c.x, c.y);
            if (pd > 1e8) continue;
            s.score = pd + 4.0 + (claimed[b] ? 25.0 : 0.0);
        } else if (bt.loc == BatLoc::OnCart && bt.owner_id >= 0 && bt.owner_id < 3) {
            if (bt.charge < 30.0) continue;
            const Cart& ec = eng.carts[bt.owner_id];
            s.x = ec.x; s.y = ec.y;
            double pd = nav.path_dist(p.x, p.y, ec.x, ec.y);
            if (pd > 1e8 || pd > 30.0) continue;
            int guards = 0;
            for (int i = 0; i < 12; ++i) {
                const Player& g = eng.players[i];
                if (g.alive && g.team != team && eng.can_team_see_player(team, i) &&
                    dist(g.x, g.y, ec.x, ec.y) < 8.0) guards++;
            }
            // A 16-tick channel deep in enemy territory: only worth it when we are short of batteries.
            // Holding only one battery means ~45% cart downtime; a second one nearly doubles our
            // progress rate, so a steal is worth real risk exactly then.
            double greedy = (eng.team_battery_count(team) <= 1) ? -12.0 : 10.0;
            s.score = pd + 16.0 + greedy + guards * 12.0 - bt.charge * 0.1 + (claimed[b] ? 25.0 : 0.0);
            s.channel = true;
        } else {
            continue;
        }
        if (s.score < best.score) best = s;
    }
    return best;
}

static inline int nearest_empty_charger(const Engine& eng, const NavGrid& nav,
                                        double x, double y, double refx, double refy) {
    int best = -1; double bs = 1e18;
    for (int i = 0; i < static_cast<int>(eng.chargers.size()); ++i) {
        const Charger& ch = eng.chargers[i];
        if (ch.battery_id >= 0) continue;
        double d = nav.path_dist(x, y, ch.x, ch.y);
        if (d > 1e8) continue;
        double s = d + 0.45 * nav.path_dist(refx, refy, ch.x, ch.y);
        if (s < bs) { bs = s; best = i; }
    }
    return best;
}

// ---------------------------------------------------------------- main entry
inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    Action a;
    const Rules& r = eng.rules;
    const Player& p = eng.players[my_pid];
    const int team = p.team;
    const int my_slot = p.slot;
    const Cart& cart = eng.carts[team];

    if (eng.tick == 0) reset_mem();
    upd_tracks(eng, team);

    uint32_t msg[4];
    for (int s = 0; s < 4; ++s) msg[s] = board.get(s);

    if (p.hp < g_last_hp - 0.5) g_hp_drop_tick = eng.tick;
    g_last_hp = p.hp;

    auto publish = [&](int threat_pid, int status) {
        uint32_t v = 0;
        int claim = (p.carrying_battery >= 0) ? p.carrying_battery + 1
                                              : (g_fetch_bid >= 0 ? g_fetch_bid + 1 : 0);
        v |= static_cast<uint32_t>(claim & 7);
        v |= static_cast<uint32_t>((g_fetch_charger + 1) & 7) << 3;
        v |= static_cast<uint32_t>((g_attack_pid + 1) & 15) << 6;
        int tx = 0, ty = 0;
        if (threat_pid >= 0 && eng.can_team_see_player(team, threat_pid)) {
            tx = std::clamp(static_cast<int>(eng.players[threat_pid].x), 0, 63);
            ty = std::clamp(static_cast<int>(eng.players[threat_pid].y), 0, 63);
        }
        v |= static_cast<uint32_t>(tx & 63) << 10;
        v |= static_cast<uint32_t>(ty & 63) << 16;
        v |= static_cast<uint32_t>(status & 3) << 22;
        board.set(v);
    };

    const bool cart_empty = (cart.battery_id < 0);
    const double cart_charge = cart_empty ? 0.0 : eng.batteries[cart.battery_id].charge;
    const bool cart_dead = (!cart_empty && cart_charge <= 0.5);
    const bool need_power = cart_empty || cart_dead;
    g_dry = need_power ? g_dry + eng.rules.decision_ticks : 0;

    if (!p.alive) {
        g_fetch_bid = -1; g_fetch_charger = -1; g_attack_pid = -1;
        publish(-1, 0);
        return a;
    }

    const bool carrying = (p.carrying_battery >= 0);
    const bool pulling = (p.pull_ticks > 0);

    Threat th = pick_threat(eng, team, my_pid, cart);
    g_attack_pid = th.pid;

    int cart_threat = -1; double ct_d = 1e9;
    bool cart_being_stolen = false;
    for (int i = 0; i < 12; ++i) {
        const Player& e = eng.players[i];
        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
        double d = dist(e.x, e.y, cart.x, cart.y);
        if (d < ct_d) { ct_d = d; cart_threat = i; }
        if (e.pull_ticks > 0 && e.pull_target_cart == team) cart_being_stolen = true;
    }

    // ---- objective -----------------------------------------------------------
    Vec2 goal{cart.x, cart.y};
    bool logistics = false;
    int stab_target = -1;

    if (carrying) {
        logistics = true;
        double mine = eng.batteries[p.carrying_battery].charge;
        // 25 charge = 5s of rolling = 7.5% progress, against 1.5% lost to the 20-tick start delay.
        bool to_cart = cart_empty || cart_charge <= 15.0 || mine >= cart_charge + 25.0;
        g_fetch_bid = p.carrying_battery;
        if (to_cart) {
            goal = {cart.x, cart.y};
            if (dist(p.x, p.y, cart.x, cart.y) <= r.cart_interact_r && p.bat_debounce_cd == 0) {
                if (cart_empty) a.put_battery = true; else a.swap_battery = true;
            }
        } else if (mine < r.bat_max - 1.0) {
            int ci = nearest_empty_charger(eng, nav, p.x, p.y, cart.x, cart.y);
            if (ci >= 0) {
                g_fetch_charger = ci;
                goal = {eng.chargers[ci].x, eng.chargers[ci].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= r.station_r && p.bat_debounce_cd == 0)
                    a.put_battery = true;
            } else goal = {cart.x, cart.y};
        } else goal = {cart.x, cart.y};
    } else if (pulling) {
        logistics = true;
        g_fetch_bid = (p.pull_target_cart >= 0 && p.pull_target_cart < 3)
                          ? eng.carts[p.pull_target_cart].battery_id
                          : (p.pull_target_charger >= 0 &&
                             p.pull_target_charger < static_cast<int>(eng.chargers.size())
                                 ? eng.chargers[p.pull_target_charger].battery_id : -1);
        bool hurt = (eng.tick - g_hp_drop_tick <= 6) || p.hp <= 40.0;
        if (hurt || g_fetch_bid < 0) { a.pick_battery = -1; g_fetch_bid = -1; }
        else a.pick_battery = g_fetch_bid;
        if (p.pull_target_cart >= 0 && p.pull_target_cart < 3)
            goal = {eng.carts[p.pull_target_cart].x, eng.carts[p.pull_target_cart].y};
        else if (p.pull_target_charger >= 0 &&
                 p.pull_target_charger < static_cast<int>(eng.chargers.size()))
            goal = {eng.chargers[p.pull_target_charger].x, eng.chargers[p.pull_target_charger].y};
    } else {
        g_fetch_charger = -1;
        bool mate_carrying = false;
        for (int s = 0; s < 4; ++s) {
            int mate = team * 4 + s;
            if (mate != my_pid && eng.players[mate].alive && eng.players[mate].carrying_battery >= 0)
                mate_carrying = true;
        }
        bool someone_claimed = false;
        for (int s = 0; s < 4; ++s) {
            if (s == my_slot) continue;
            int mate = team * 4 + s;
            if (eng.players[mate].alive && (msg[s] & 7u) != 0u) someone_claimed = true;
        }
        // A thief at a cart that still has power outranks fetching a spare: the battery on the
        // cart is worth 20s of progress, a spare is worth nothing until it is delivered.
        bool guard_urgent = cart_being_stolen || (cart_charge > 0.5 && cart_threat >= 0 && ct_d < 5.0);
        // Stay out of the runner's lane: only take logistics when nobody alive is on it.
        // A dry cart has nothing to guard: that is exactly the time to be the second carrier.
        // Claims only steer us away from the same battery, they never keep us at a dead cart.
        // Against strong opponents a second battery beats a passive guard: one battery means
        // ~45% cart downtime, two mean ~5%. Hunt for one whenever the cart is not under attack.
        bool short_of_batteries = (eng.team_battery_count(team) <= 1);
        bool take_logi = !guard_urgent && (need_power || short_of_batteries ||
                         (!mate_carrying && cart_charge <= 40.0));
        if (!take_logi && !guard_urgent && need_power && !mate_carrying) {
            for (int b = 0; b < kBatteryCount; ++b) {
                const Battery& bt = eng.batteries[b];
                if (bt.loc == BatLoc::Ground && eng.can_team_see(team, bt.x, bt.y) &&
                    dist(p.x, p.y, bt.x, bt.y) < 7.0) take_logi = true;
            }
        }
        if (take_logi) {
            Src s = pick_source(eng, nav, team, my_pid, cart, msg, my_slot, false);
            if (s.bid < 0) s = pick_source(eng, nav, team, my_pid, cart, msg, my_slot, true);
            if (s.bid >= 0) {
                logistics = true;
                g_fetch_bid = s.bid;
                g_fetch_charger = s.charger;
                g_commit_tick = eng.tick;
                goal = {s.x, s.y};
                double reach = s.own_cart ? r.cart_interact_r
                               : (s.charger >= 0 ? r.station_r : r.bat_pickup_r);
                bool ready = !s.wait || eng.batteries[s.bid].charge >= 90.0;
                if (ready && dist(p.x, p.y, s.x, s.y) <= reach && p.bat_debounce_cd == 0)
                    a.pick_battery = s.bid;
            } else g_fetch_bid = -1;
        } else {
            g_fetch_bid = -1;
        }
    }

    bool anchor_threat = (cart_threat >= 0 && ct_d < 13.0);
    Vec2 anchor = guard_anchor(eng, cart,
                               anchor_threat ? eng.players[cart_threat].x : 0.0,
                               anchor_threat ? eng.players[cart_threat].y : 0.0, anchor_threat);
    if (!logistics) {
        const double leash = 9.5;
        if (th.pid >= 0 && th.chan_ours) {
            goal = {eng.players[th.pid].x, eng.players[th.pid].y};
        } else if (th.pid >= 0 && th.carrier && th.d < 12.0) {
            goal = {eng.players[th.pid].x, eng.players[th.pid].y};
        } else if (cart_threat >= 0 && ct_d < 8.0) {
            goal = {eng.players[cart_threat].x, eng.players[cart_threat].y};
        } else {
            goal = anchor;
        }
        if (dist(goal.x, goal.y, cart.x, cart.y) > leash) {
            Vec2 d = norm_vec(goal.x - cart.x, goal.y - cart.y);
            goal = {cart.x + d.x * leash, cart.y + d.y * leash};
        }
    }

    // ---- movement intent (computed first so aiming can use the post-move origin) ----
    int lv = p.charge_level(r);
    Vec2 fire_esc = detect_fire_escape(eng, my_pid);
    bool in_fire = std::hypot(fire_esc.x, fire_esc.y) > 0.1;
    Vec2 dodge = detect_simple_arrow_dodge(eng, my_pid, 11.0);
    bool incoming = std::hypot(dodge.x, dodge.y) > 0.1;
    int aim_enemy = -1;
    bool aimed = enemy_drawn_on_us(eng, team, my_pid, aim_enemy);

    Vec2 mv{0.0, 0.0};
    bool dash_req = false;
    Vec2 dash_dir{0.0, 0.0};
    bool combat_free = !carrying && !pulling && p.stun_ticks == 0;
    bool engage = combat_free && th.pid >= 0 && th.d < 16.5 && (!logistics || th.d < 10.0);

    if (!combat_free) {
        if (dist(p.x, p.y, goal.x, goal.y) > 0.5) mv = step_clear(eng, nav, p, goal.x, goal.y);
    } else if (p.melee_windup_left > 0) {
        int best = -1; double bd = 1e9;
        for (int i = 0; i < 12; ++i) {
            const Player& e = eng.players[i];
            if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
            double d = dist(p.x, p.y, e.x, e.y);
            if (d < bd) { bd = d; best = i; }
        }
        stab_target = best;
        if (best >= 0 && bd <= r.melee_range + 1.2) {
            Vec2 dir = norm_vec(eng.players[best].x - p.x, eng.players[best].y - p.y);
            if (bd > 0.7) mv = dir;
        }
    } else if (in_fire) {
        mv = fire_esc;
        if (p.dash_cd == 0 && p.stamina >= r.dash_cost + 6.0) { dash_req = true; dash_dir = fire_esc; }
    } else if (incoming || aimed) {
        if (incoming) mv = dodge;
        else {
            const Player& e = eng.players[aim_enemy];
            Vec2 to = norm_vec(e.x - p.x, e.y - p.y);
            mv = {-to.y * g_strafe_sign, to.x * g_strafe_sign};
        }
        if (eng.circle_hits_wall(p.x + mv.x * 1.4, p.y + mv.y * 1.4, r.player_radius)) mv = {-mv.x, -mv.y};
        // Walking perpendicular already beats an arrow; spend 38 stamina only on a real one.
        if (incoming && p.dash_cd == 0 && p.stamina >= r.dash_cost + 8.0) {
            dash_req = true; dash_dir = mv;
        }
    } else if (engage) {
        const Player& e = eng.players[th.pid];
        Vec2 to = norm_vec(e.x - p.x, e.y - p.y);
        double keep = (e.pull_ticks > 0) ? 4.5 : 9.0;
        if (eng.tick >= g_strafe_until) {
            g_strafe_until = eng.tick + 16 +
                static_cast<int>((eng.match_random ^ (static_cast<uint32_t>(eng.tick) * 2654435761u)) % 20u);
            g_strafe_sign = -g_strafe_sign;
        }
        if (th.d > keep + 3.5) mv = to;
        else if (th.d < keep - 3.0 && e.pull_ticks <= 0) mv = {-to.x, -to.y};
        else mv = {-to.y * g_strafe_sign, to.x * g_strafe_sign};
        if (eng.circle_hits_wall(p.x + mv.x * 0.95, p.y + mv.y * 0.95, r.player_radius)) {
            g_strafe_sign = -g_strafe_sign;
            mv = {-mv.x, -mv.y};
            if (eng.circle_hits_wall(p.x + mv.x * 0.95, p.y + mv.y * 0.95, r.player_radius)) mv = to;
        }
    } else if (dist(p.x, p.y, goal.x, goal.y) > 0.6) {
        mv = step_clear(eng, nav, p, goal.x, goal.y);
    }

    // predicted origin of an arrow released this tick (engine moves before combat)
    double walk_spd = r.move_speed * ((lv > 0 || p.melee_windup_left > 0) ? r.bow_charge_speed_mult : 1.0);
    Vec2 org{p.x + mv.x * walk_spd / r.tick_rate, p.y + mv.y * walk_spd / r.tick_rate};
    if (dash_req) { org = {p.x + dash_dir.x * (r.dash_dist / r.dash_ticks),
                           p.y + dash_dir.y * (r.dash_dist / r.dash_ticks)}; }

    // ---- combat --------------------------------------------------------------
    if (combat_free && p.melee_windup_left > 0) {
        if (stab_target >= 0) {
            double ld;
            Vec2 dir = aim_lead(eng, p.x, p.y, stab_target, 40.0, ld);
            a.aim_x = dir.x; a.aim_y = dir.y;
        }
        a.charge = false;
    } else if (combat_free && th.pid >= 0) {
        const Player& e = eng.players[th.pid];
        bool clear = th.clear;
        int want_lv;
        if (e.pull_ticks > 0) want_lv = 1;
        else if (e.hp <= r.lv1_dmg) want_lv = 1;
        else if (e.hp <= r.lv2_dmg) want_lv = 2;
        else want_lv = 3;
        bool must_break = e.pull_ticks > 0 && th.chan_ours;

        double lead_d = 1e9;
        Vec2 aim = aim_lead(eng, org.x, org.y, th.pid, lv_speed(r, std::max(lv, 1)), lead_d);
        double dmg = lv_dmg(r, lv), rng = lv_range(r, lv);
        bool in_range = clear && lead_d <= rng + (must_break ? 0.5 : 0.30) &&
                        th.d <= rng + (must_break ? 2.0 : 1.6);
        bool lethal = dmg >= e.hp - 0.01;

        bool stab_ok = p.melee_cd == 0 && p.dash_ticks_left == 0 && th.d <= (must_break ? 1.45 : 1.3) && clear &&
                       (e.pull_ticks > 0 || e.hp <= r.melee_dmg);

        if (lv > 0) {
            bool fire = in_range && (lethal || must_break || lv >= want_lv);
            // A draw we cannot afford to finish is worth more as an arrow than as a cancel.
            double want_ticks = (want_lv >= 3 ? r.bow_lv3_ticks
                                 : (want_lv == 2 ? r.bow_lv2_ticks : 1));
            double finish_cost = std::max(0.0, want_ticks - p.bow_charge) *
                                 r.charge_stamina_per_sec / r.tick_rate;
            if (!fire && in_range && p.stamina < finish_cost + r.bow_release_cost + 2.0) fire = true;
            if (fire) {
                a.aim_x = aim.x; a.aim_y = aim.y;
                a.charge = false;
            } else if (p.stamina <= 9.0 || (!clear && p.stamina < 42.0 && lv >= 3)) {
                a.charge = false; a.cancel_charge = true;
            } else {
                double ld2;
                Vec2 hold = aim_lead(eng, org.x, org.y, th.pid, lv_speed(r, want_lv), ld2);
                a.aim_x = hold.x; a.aim_y = hold.y;
                a.charge = true;
            }
        } else if (stab_ok && (p.fire_cd > 0 || p.stamina < 12.0 || th.d <= 0.95)) {
            a.melee = true; a.aim_x = aim.x; a.aim_y = aim.y;
            a.charge = false;
            dash_req = false;
            mv = aim;
        } else if (p.fire_cd == 0 && !p.exhausted && clear && th.d <= 16.0) {
            // Start cheap: a Lv1 snap is 28 damage for ~9 stamina, and the rule above cashes the
            // draw out as soon as we cannot afford the next level.
            if (p.stamina >= r.bow_release_cost + 8.0) {
                double ld2;
                Vec2 hold = aim_lead(eng, org.x, org.y, th.pid, lv_speed(r, want_lv), ld2);
                a.aim_x = hold.x; a.aim_y = hold.y;
                a.charge = true;
            }
        }

        // slide-step: a dodge that also upgrades the draw, or a fast Lv2 snap to break a channel
        if (!a.melee && p.dash_cd == 0 && !dash_req) {
            // charge+dash on the same tick jumps Lv0->Lv2, halving the time to a lethal Lv3.
            bool combo = lv < want_lv && clear && th.d <= 15.0 &&
                         p.stamina >= r.dash_cost + (want_lv >= 3 ? 30.0 : 12.0) &&
                         (lv > 0 || want_lv >= 3);
            bool snap = must_break && lv == 0 && p.fire_cd == 0 && th.d <= 11.0 &&
                        p.stamina >= r.dash_cost + 12.0;
            if (combo || snap) {
                Vec2 to = norm_vec(e.x - p.x, e.y - p.y);
                Vec2 sd = (th.d > 9.0) ? to : Vec2{-to.y * g_strafe_sign, to.x * g_strafe_sign};
                if (eng.circle_hits_wall(p.x + sd.x * 1.6, p.y + sd.y * 1.6, r.player_radius))
                    sd = {-sd.x, -sd.y};
                dash_req = true; dash_dir = sd; mv = sd;
                a.charge = true;
                org = {p.x + sd.x * (r.dash_dist / r.dash_ticks),
                       p.y + sd.y * (r.dash_dist / r.dash_ticks)};
                double ld3;
                Vec2 aim2 = aim_lead(eng, org.x, org.y, th.pid, r.lv2_speed, ld3);
                a.aim_x = aim2.x; a.aim_y = aim2.y;
            }
        }

        // molotov: flush a thief we cannot shoot, or a carrier we cannot line up
        if (!a.melee && !dash_req && p.molotov_ammo > 0 && p.fire_cd == 0 &&
            p.dash_ticks_left == 0 && th.d <= r.molotov_range) {
            bool use = (must_break && (!clear || lv == 0)) ||
                       (th.carrier && !clear && th.d >= 3.5);
            if (use) {
                int ft = std::max(r.molotov_min_flight_ticks,
                                  static_cast<int>(std::ceil(th.d / r.molotov_flight_speed * r.tick_rate)));
                double lx = std::clamp(e.x + g_trk[th.pid].vx * ft / r.tick_rate, 1.0,
                                       static_cast<double>(eng.map.width) - 1.0);
                double ly = std::clamp(e.y + g_trk[th.pid].vy * ft / r.tick_rate, 1.0,
                                       static_cast<double>(eng.map.height) - 1.0);
                bool safe = !ally_near(eng, team, my_pid, lx, ly, 3.3) &&
                            dist(p.x, p.y, lx, ly) > 3.3 && dist(cart.x, cart.y, lx, ly) > 3.0;
                for (int b = 0; b < kBatteryCount && safe; ++b) {
                    const Battery& bt = eng.batteries[b];
                    if (bt.loc == BatLoc::Ground && dist(bt.x, bt.y, lx, ly) < 2.6) safe = false;
                }
                if (safe) {
                    a.throw_molotov = true; a.molotov_tx = lx; a.molotov_ty = ly;
                    a.charge = false; a.cancel_charge = false;
                }
            }
        }
    } else if (combat_free) {
        // no player target: a visible enemy drone is worth 70 hp of blindness (10s) for them
        int vd = -1; double vdist = 1e9;
        for (int t = 0; t < 3; ++t) {
            if (t == team || !eng.drones[t].active) continue;
            if (!eng.can_team_see(team, eng.drones[t].x, eng.drones[t].y)) continue;
            double d = dist(p.x, p.y, eng.drones[t].x, eng.drones[t].y);
            if (d < vdist && d <= 14.0) { vdist = d; vd = t; }
        }
        if (vd >= 0 && p.fire_cd == 0 && !p.exhausted && !dash_req) {
            const Drone& dr = eng.drones[vd];
            double ld;
            Vec2 aim = aim_point(eng, org.x, org.y, dr.x, dr.y, g_dtrk[vd].vx, g_dtrk[vd].vy,
                                 lv_speed(r, std::max(lv, 1)), ld);
            a.aim_x = aim.x; a.aim_y = aim.y;
            if (lv > 0) a.charge = !(ld <= lv_range(r, lv) + 0.2);
            else if (p.stamina >= 12.0 && vdist <= 12.0) a.charge = true;
        } else if (lv > 0 && p.stamina < 45.0) {
            a.charge = false; a.cancel_charge = true;
        }
    }

    // ---- assemble ------------------------------------------------------------
    if (carrying || pulling) {
        a.dash = false; a.charge = false; a.cancel_charge = false;
        a.melee = false; a.throw_molotov = false;
        a.move_x = mv.x; a.move_y = mv.y;
        if (mv.x != 0.0 || mv.y != 0.0) { a.aim_x = mv.x; a.aim_y = mv.y; }
    } else {
        if (a.melee || a.throw_molotov) dash_req = false;
        a.dash = dash_req;
        Vec2 fmv = dash_req ? dash_dir : mv;
        a.move_x = fmv.x; a.move_y = fmv.y;
        if (th.pid < 0 && lv == 0 && !a.melee && !a.charge && (fmv.x != 0.0 || fmv.y != 0.0)) {
            a.aim_x = fmv.x; a.aim_y = fmv.y;
        }
    }

    int status = 0;
    if (cart_being_stolen) status = 1;
    else if (carrying) status = 2;
    else if (p.exhausted || p.hp <= 30.0) status = 3;
    int threat_pid = (cart_threat >= 0 && ct_d < 12.0) ? cart_threat : th.pid;
    publish(threat_pid, status);
    return a;
}

}  // namespace contestant