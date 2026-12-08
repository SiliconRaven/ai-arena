// AI Escort v0.2 — Slot 3 (4号位队员): cart guardian / opportunistic thief.
//
// Role (agreed with the captain in the opening meeting):
//   * Keep the OWN cart's battery in it: stand near the cart with a drawn bow and punish anyone who
//     starts a steal channel (an arrow of any level or a stab is >= 20 damage and resets the channel).
//   * When the cart holds nothing worth guarding, take batteries from the leading enemy (their cart or
//     their charger), or fetch a loose / charging battery for our own cart.
//
// Engine facts used (RULES.md + engine.hpp):
//   * Lv3 = 105 damage (one shot). A full draw can be held; it only drains stamina (15/s).
//   * Dash while drawing upgrades the charge one level (Lv1->Lv2->Lv3); a dash costs 38 stamina.
//   * A carrier or a thief mid-channel cannot dash or shoot, so arrows aimed at them are safe bets.
//   * Decisions come every 4 ticks; a victim reacts to an arrow one decision later, by then an Lv3
//     arrow has flown 6 cells, so close-range shots are nearly unavoidable.

#include "native/bots/starter.hpp"

namespace contestant {

using namespace escort;

struct Track {
    bool valid = false;
    double x = 0.0, y = 0.0;
    double vx = 0.0, vy = 0.0;
    int last_tick = -999;
    int hp = 100;
};

struct Memory {
    std::array<Track, 12> tr;
    Vec2 last_pos{0.0, 0.0};
    int stuck_ticks = 0;
    int unstuck_until = -1;
    Vec2 unstuck_dir{0.0, 0.0};
};

static Memory& mem() {
    static Memory m;
    return m;
}

// Team protocol (captain, opening meeting): bits 4..6 of every seat = claimed battery id + 1 (0 none).
// @escort-signal {"mask":112,"word":16,"text":"我认领了 1 号电池。"}
// @escort-signal {"mask":112,"word":32,"text":"我认领了 2 号电池。"}
// @escort-signal {"mask":112,"word":64,"text":"我认领了 3 号电池。"}
// @escort-signal {"mask":112,"word":80,"text":"我认领了 4 号电池。"}
// @escort-signal {"mask":112,"word":0,"text":"我没有认领电池（守车或游走）。"}

inline uint32_t claim_of(uint32_t msg) { return (msg >> 4) & 7u; }

inline bool blocked_at(const Engine& eng, double x, double y) {
    return eng.map.is_blocked(static_cast<int>(x), static_cast<int>(y));
}

inline bool in_fire(const Engine& eng, double x, double y) {
    for (const auto& fp : eng.fire_pools) {
        if (dist(x, y, fp.x, fp.y) <= fp.radius + eng.rules.player_radius + 0.05 &&
            eng.has_clear_shot(fp.x, fp.y, x, y)) return true;
    }
    return false;
}

// Direction to walk out of every fire pool that is currently burning us (walls block fire).
inline Vec2 fire_escape(const Engine& eng, const Player& p) {
    double ex = 0.0, ey = 0.0;
    bool hazard = false;
    for (const auto& fp : eng.fire_pools) {
        if (dist(p.x, p.y, fp.x, fp.y) <= fp.radius + eng.rules.player_radius + 0.45 &&
            eng.has_clear_shot(fp.x, fp.y, p.x, p.y)) {
            hazard = true;
            Vec2 away = norm_vec(p.x - fp.x, p.y - fp.y);
            if (away.x == 0.0 && away.y == 0.0) away = {1.0, 0.0};
            ex += away.x;
            ey += away.y;
        }
    }
    if (!hazard) return {0.0, 0.0};
    Vec2 dir = norm_vec(ex, ey);
    if (eng.circle_hits_wall(p.x + dir.x * 0.9, p.y + dir.y * 0.9, eng.rules.player_radius)) {
        Vec2 l{-dir.y, dir.x}, rr{dir.y, -dir.x};
        bool hl = eng.circle_hits_wall(p.x + l.x * 0.9, p.y + l.y * 0.9, eng.rules.player_radius);
        bool hr = eng.circle_hits_wall(p.x + rr.x * 0.9, p.y + rr.y * 0.9, eng.rules.player_radius);
        if (!hl) return l;
        if (!hr) return rr;
    }
    return dir;
}

// Sidestep from visible enemy arrows whose path passes close to us.
inline Vec2 arrow_dodge(const Engine& eng, const Player& p, bool& threat) {
    threat = false;
    double best_ttc = 1e9;
    Vec2 dodge{0.0, 0.0};
    for (const auto& ar : eng.arrows) {
        if (ar.team == p.team) continue;
        double spd = std::hypot(ar.vx, ar.vy);
        if (spd < 1e-6) continue;
        double ux = ar.vx / spd, uy = ar.vy / spd;
        double rx = p.x - ar.x, ry = p.y - ar.y;
        double along = rx * ux + ry * uy;
        if (along < -0.5 || along > 9.0) continue;
        double perp = rx * (-uy) + ry * ux;
        if (std::abs(perp) >= 1.2) continue;
        double ttc = along / spd;
        threat = true;
        if (ttc < best_ttc) {
            best_ttc = ttc;
            double side = (perp >= 0.0) ? 1.0 : -1.0;
            double sx = -uy * side, sy = ux * side;
            if (eng.circle_hits_wall(p.x + sx * 0.85, p.y + sy * 0.85, eng.rules.player_radius)) {
                sx = -sx;
                sy = -sy;
            }
            dodge = norm_vec(sx, sy);
        }
    }
    return dodge;
}

inline bool mate_near_point(const Engine& eng, int pid, double x, double y, double radius) {
    const int team = eng.players[pid].team;
    for (int s = 0; s < 4; ++s) {
        int mid = team * 4 + s;
        if (mid == pid || !eng.players[mid].alive) continue;
        if (dist(eng.players[mid].x, eng.players[mid].y, x, y) < radius) return true;
    }
    return false;
}

// True when our team already owns a battery that is not on our cart (carried or charging).
inline bool team_has_battery_source(const Engine& eng, int team) {
    for (const auto& b : eng.batteries) {
        if (b.loc == BatLoc::Carried && b.owner_id >= 0 && b.owner_id < 12 && eng.players[b.owner_id].team == team) return true;
        if (b.loc == BatLoc::OnCharger) {
            for (const auto& ch : eng.chargers)
                if (ch.battery_id == b.id && ch.last_team == team) return true;
        }
    }
    return false;
}

inline int leading_enemy_team(const Engine& eng, int team) {
    int best = -1;
    double bp = -1.0;
    for (int t = 0; t < 3; ++t) {
        if (t == team) continue;
        if (eng.carts[t].progress > bp) { bp = eng.carts[t].progress; best = t; }
    }
    return best;
}

// Walk toward (gx, gy) with the starter's collision-aware path follower.
inline Vec2 step_toward(const Engine& eng, const NavGrid& nav, const Player& p, double gx, double gy) {
    return step_clear(eng, nav, p, gx, gy);
}

// Is a straight walk of `d` cells from p along dir blocked right in front of us?
inline bool dir_blocked(const Engine& eng, const Player& p, const Vec2& dir, double d) {
    return eng.circle_hits_wall(p.x + dir.x * d, p.y + dir.y * d, eng.rules.player_radius);
}

inline Vec2 free_cell_near(const Engine& eng, double x, double y) {
    int cx = static_cast<int>(std::clamp(x, 1.0, static_cast<double>(eng.map.width) - 2.0));
    int cy = static_cast<int>(std::clamp(y, 1.0, static_cast<double>(eng.map.height) - 2.0));
    if (!blocked_at(eng, cx + 0.5, cy + 0.5)) return {cx + 0.5, cy + 0.5};
    for (int rad = 1; rad <= 4; ++rad) {
        for (int dy = -rad; dy <= rad; ++dy) {
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::abs(dx) != rad && std::abs(dy) != rad) continue;
                int nx = cx + dx, ny = cy + dy;
                if (nx < 1 || ny < 1 || nx >= eng.map.width - 1 || ny >= eng.map.height - 1) continue;
                if (!blocked_at(eng, nx + 0.5, ny + 0.5)) return {nx + 0.5, ny + 0.5};
            }
        }
    }
    return {cx + 0.5, cy + 0.5};
}

// Where a guarding archer stands: near the cart, with a clear line to it, about 5 cells from a threat.
inline Vec2 stand_spot(const Engine& eng, double cx, double cy, double radius, const Vec2& foe, bool has_foe) {
    Vec2 best{cx, cy};
    double best_score = -1e9;
    for (int k = 0; k < 16; ++k) {
        double ang = static_cast<double>(k) * (2.0 * M_PI / 16.0);
        for (double rr : {radius, radius * 0.6}) {
            double x = cx + std::cos(ang) * rr, y = cy + std::sin(ang) * rr;
            if (eng.circle_hits_wall(x, y, eng.rules.player_radius + 0.05)) continue;
            double score = rr * 0.1;
            if (eng.has_clear_shot(x, y, cx, cy)) score += 2.0;
            if (has_foe) {
                double fd = dist(x, y, foe.x, foe.y);
                score -= std::abs(fd - 5.0) * 0.8;
                if (eng.has_clear_shot(x, y, foe.x, foe.y)) score += 1.5;
            }
            if (score > best_score) { best_score = score; best = {x, y}; }
        }
    }
    return best;
}

// ================================================================ decision ====
struct Sense {
    int thief = -1;          // enemy channeling a steal on our cart / our charger
    double thief_d = 1e9;
    int carrier = -1;        // visible enemy carrying a battery
    double carrier_d = 1e9;
    int near_cart = -1;      // closest visible enemy to our cart
    double near_cart_d = 1e9;
    int best = -1;           // best general target
    double best_d = 1e9;
    int enemies_near_cart = 0;
};

inline Sense sense_enemies(const Engine& eng, int pid, int focus) {
    Sense s;
    const auto& p = eng.players[pid];
    const int team = p.team;
    const auto& my_cart = eng.carts[team];
    double best_score = 1e9;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (e.team == team || !e.alive || !eng.can_team_see_player(team, i)) continue;
        double d = dist(p.x, p.y, e.x, e.y);
        double dc = dist(e.x, e.y, my_cart.x, my_cart.y);
        if (dc < 9.0) ++s.enemies_near_cart;
        if (dc < s.near_cart_d) { s.near_cart_d = dc; s.near_cart = i; }
        const bool pulling_ours = e.pull_ticks > 0 &&
            (e.pull_target_cart == team ||
             (e.pull_target_charger >= 0 && e.pull_target_charger < static_cast<int>(eng.chargers.size()) &&
              eng.chargers[e.pull_target_charger].last_team == team));
        if (pulling_ours && d < s.thief_d) { s.thief_d = d; s.thief = i; }
        if (e.carrying_battery >= 0 && d < s.carrier_d) { s.carrier_d = d; s.carrier = i; }
        double score = d - (e.carrying_battery >= 0 ? 4.0 : 0.0) - (e.pull_ticks > 0 ? 6.0 : 0.0)
                     - (e.hp <= 45.0 ? 2.0 : 0.0) - (dc < 6.0 ? 3.0 : 0.0) - (i == focus ? 2.5 : 0.0);
        if (score < best_score) { best_score = score; s.best = i; s.best_d = d; }
    }
    return s;
}

// True when any teammate announces a battery claim on the team board (it is going for a battery).
inline bool any_mate_claim(const TeamBoard& board, int my_slot) {
    for (int s = 0; s < 4; ++s)
        if (s != my_slot && claim_of(board.get(s)) != 0u) return true;
    return false;
}

// Position of the closest visible enemy to our cart (used for the guard post orientation).
inline Vec2 foe_of(const Engine& eng, const Sense& s) {
    if (s.near_cart < 0) return {0.0, 0.0};
    return {eng.players[s.near_cart].x, eng.players[s.near_cart].y};
}

// Which battery we go for when empty-handed and not needed at the cart. Returns the battery id, or -1.
inline int choose_battery(const Engine& eng, const NavGrid& nav, const TeamBoard& board, int pid, double& out_d) {
    const auto& p = eng.players[pid];
    const int team = p.team;
    const int lead = leading_enemy_team(eng, team);
    out_d = 1e9;
    int best = -1;
    double best_score = 1e9;
    auto claimed_by_other = [&](int bid) {
        for (int s = 0; s < 4; ++s)
            if (s != p.slot && claim_of(board.get(s)) == static_cast<uint32_t>(bid + 1)) return true;
        return false;
    };
    // Ground batteries (the untouched centre one is public).
    for (const auto& b : eng.batteries) {
        bool centre = b.id == 3 && dist2(b.x, b.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.01;
        if (b.loc != BatLoc::Ground || !(eng.can_team_see(team, b.x, b.y) || centre)) continue;
        if (claimed_by_other(b.id)) continue;
        double d = nav.path_dist(p.x, p.y, b.x, b.y);
        if (d < best_score) { best_score = d; best = b.id; }
    }
    // Chargers: ours whenever, a foreign one once its protection ran out and it holds some charge.
    for (const auto& ch : eng.chargers) {
        if (ch.battery_id < 0) continue;
        const auto& b = eng.batteries[ch.battery_id];
        bool ours = ch.last_team == team;
        if (!ours && (ch.protect_ticks > 0 || b.charge < 30.0)) continue;
        if (claimed_by_other(ch.battery_id)) continue;
        double d = nav.path_dist(p.x, p.y, ch.x, ch.y);
        if (d < best_score) { best_score = d; best = ch.battery_id; }
    }
    // The leading enemy's cart battery: a 16-tick channel that any >= 20 hit cancels, so value it less.
    if (lead >= 0 && eng.carts[lead].battery_id >= 0 && !claimed_by_other(eng.carts[lead].battery_id)) {
        double d = nav.path_dist(p.x, p.y, eng.carts[lead].x, eng.carts[lead].y) + 6.0;
        if (d < best_score) { best_score = d; best = eng.carts[lead].battery_id; }
    }
    out_d = best_score;
    return best;
}

// Bow / stab / molotov against `tgt` (a visible enemy). Fills the combat fields of `a`.
inline void fight(const Engine& eng, const Player& p, int tgt, double td, const Memory& m, Action& a) {
    if (tgt < 0 || p.carrying_battery >= 0 || p.pull_ticks > 0) return;
    const auto& r = eng.rules;
    const auto& e = eng.players[tgt];
    const Track& tr = m.tr[tgt];
    // Lead a moving target a little (an Lv3 arrow flies 30 cells/s).
    double lead = std::min(td / r.lv3_speed, 0.3);
    double ax = e.x, ay = e.y;
    if (tr.valid && eng.tick - tr.last_tick <= 8) {
        double lx = e.x + tr.vx * lead, ly = e.y + tr.vy * lead;
        if (!blocked_at(eng, lx, ly)) { ax = lx; ay = ly; }
    }
    Vec2 aim = norm_vec(ax - p.x, ay - p.y);
    if (aim.x == 0.0 && aim.y == 0.0) aim = {p.aim_x, p.aim_y};
    a.aim_x = aim.x;
    a.aim_y = aim.y;
    const bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);
    const int lv = p.charge_level(r);
    // A stab is the right tool to break a steal channel right next to us, or to finish a crippled enemy.
    const bool pinned = e.pull_ticks > 0 || e.stun_ticks > 0 || e.carrying_battery >= 0 || e.exhausted;
    if (p.melee_windup_left > 0) return;                       // committed: keep facing (aim is set above)
    if (p.melee_cd == 0 && p.bow_charge == 0 && p.dash_ticks_left == 0 && td <= r.melee_range * 0.9 &&
        (pinned || e.hp <= r.melee_dmg) && clear) {
        a.melee = true;
        return;
    }
    // Molotov: flush a thief who is behind cover near our cart, never near a mate or ourselves.
    if (p.molotov_ammo > 0 && p.fire_cd == 0 && p.bow_charge == 0 && p.dash_ticks_left == 0 && td >= 4.0 &&
        td <= r.molotov_range - 0.5 && !clear && !mate_near_point(eng, p.id, e.x, e.y, r.molotov_radius + 1.2) &&
        dist(p.x, p.y, e.x, e.y) > r.molotov_radius + 1.2) {
        a.throw_molotov = true;
        a.molotov_tx = e.x;
        a.molotov_ty = e.y;
        return;
    }
    const double per_decision = r.charge_stamina_per_sec * r.decision_ticks / r.tick_rate;  // 3
    const bool can_kill_now = lv >= 3 || (lv >= 2 && e.hp <= r.lv2_dmg) || (lv >= 1 && e.hp <= r.lv1_dmg);
    const double range_of_lv = lv >= 3 ? r.lv3_range : (lv >= 2 ? r.lv2_range : r.lv1_range);
    const bool in_range = td <= range_of_lv - 0.3;
    // Targets that cannot dodge (carriers, channeling thieves, stunned, winded) are worth an arrow at once.
    const bool easy = pinned;
    // A thief on our cart must be stopped this instant: any arrow resets the channel.
    const bool must_interrupt = e.pull_ticks > 0;
    if (p.bow_charge > 0) {
        if (clear && in_range && (must_interrupt || can_kill_now || (easy && lv >= 2) || (lv >= 2 && td <= 4.5))) {
            a.charge = false;                                   // release
        } else if (p.stamina <= r.bow_release_cost + per_decision + 1.0) {
            a.charge = false;
            if (!(clear && in_range)) a.cancel_charge = true;   // never wind ourselves
        } else if (clear && td <= r.lv3_range) {
            a.charge = true;                                    // keep holding up to Lv3
            // Slide-step charge: one dash upgrades the level; only with stamina to spare and a line to the target.
            if (lv < 3 && p.dash_cd == 0 && p.stamina >= r.dash_cost + 20.0 && td >= 4.0) a.dash = true;
        } else {
            // No line to the target: hold the draw for a moment, then put the bow away and recover.
            a.charge = p.bow_charge >= r.bow_lv3_ticks || p.stamina > 55.0;
            if (!a.charge) a.cancel_charge = true;
        }
        return;
    }
    // No draw yet.
    if (p.fire_cd > 0 || p.exhausted) return;
    const double need = r.bow_release_cost + 10.0;
    if (p.stamina < need) return;
    if (clear && td <= r.lv3_range) {
        a.charge = true;
        // Instant Lv2 opening: start the draw and dash in the same tick (Lv1 -> Lv2), then release next
        // decision if the target still deserves it. Cheap (38 stamina) and hard to react to up close.
        const bool opener = td >= 3.5 && td <= 7.0 && p.dash_cd == 0 && p.stamina >= r.dash_cost + 24.0 &&
                            !pinned && e.charge_level(r) < 3;
        if (opener) a.dash = true;
    } else if (td <= 6.0 && !clear) {
        // Enemy close by behind cover: have the bow ready for when the line opens.
        a.charge = true;
        if (p.stamina < r.bow_release_cost + 26.0 && p.bow_charge == 0) a.charge = false;
    }
}


// Walk / dash movement. Handles fire, arrows, stuck recovery and path following.
inline void move(const Engine& eng, const NavGrid& nav, const Player& p, Vec2 goal, bool hold_position,
                 Memory& m, Action& a) {
    const auto& r = eng.rules;
    // Stuck detection (we asked to move but did not get anywhere for a while).
    if (eng.tick % 4 == 0) {
        if (dist2(p.x, p.y, m.last_pos.x, m.last_pos.y) < 1e-4 && (std::fabs(a.move_x) + std::fabs(a.move_y)) > 1e-6) {
            if (++m.stuck_ticks >= 3) {
                m.stuck_ticks = 0;
                m.unstuck_until = eng.tick + 16;
                double ang = (static_cast<double>((eng.tick / 4 + p.id) % 8)) * (M_PI / 4.0);
                m.unstuck_dir = {std::cos(ang), std::sin(ang)};
            }
        } else {
            m.stuck_ticks = 0;
        }
        m.last_pos = {p.x, p.y};
    }
    Vec2 fe = fire_escape(eng, p);
    bool arrow_threat = false;
    Vec2 dodge = arrow_dodge(eng, p, arrow_threat);
    if (fe.x != 0.0 || fe.y != 0.0) {
        a.move_x = fe.x;
        a.move_y = fe.y;
        return;
    }
    if (arrow_threat) {
        // Dash sideways when the arrow is close (a dash covers 2.8 cells in 4 ticks), else step.
        if (p.dash_cd == 0 && p.stamina >= r.dash_cost + 6.0 && p.bow_charge == 0 && p.carrying_battery < 0) {
            a.move_x = dodge.x;
            a.move_y = dodge.y;
            a.dash = true;
        } else {
            a.move_x = dodge.x;
            a.move_y = dodge.y;
        }
        return;
    }
    if (hold_position) return;
    if (dist(p.x, p.y, goal.x, goal.y) <= 0.55) return;
    if (eng.tick < m.unstuck_until) {
        a.move_x = m.unstuck_dir.x;
        a.move_y = m.unstuck_dir.y;
        return;
    }
    Vec2 mv = step_clear(eng, nav, p, goal.x, goal.y);
    a.move_x = mv.x;
    a.move_y = mv.y;
}

inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    Action a;
    if (my_pid < 0 || my_pid > 11) return a;
    const auto& p = eng.players[my_pid];
    const int team = p.team;
    const auto& r = eng.rules;
    const auto& my_cart = eng.carts[team];
    Memory& m = mem();
    if (eng.tick == 0) m = Memory{};

    // Enemy tracks (fog-legal: only visible enemies carry coordinates).
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive) { m.tr[i].valid = false; continue; }
        if (e.team == team || !eng.can_team_see_player(team, i)) continue;
        Track& tr = m.tr[i];
        int dt_ticks = eng.tick - tr.last_tick;
        if (tr.valid && dt_ticks > 0 && dt_ticks <= 12) {
            double dt = static_cast<double>(dt_ticks) / static_cast<double>(r.tick_rate);
            double nvx = (e.x - tr.x) / dt, nvy = (e.y - tr.y) / dt;
            double spd = std::hypot(nvx, nvy);
            if (spd > 6.5) { nvx *= 6.5 / spd; nvy *= 6.5 / spd; }
            tr.vx = 0.6 * nvx + 0.4 * tr.vx;
            tr.vy = 0.6 * nvy + 0.4 * tr.vy;
        } else {
            tr.vx = 0.0;
            tr.vy = 0.0;
        }
        tr.x = e.x;
        tr.y = e.y;
        tr.last_tick = eng.tick;
        tr.hp = e.hp;
        tr.valid = true;
    }
    if (!p.alive) {
        board.set(0);
        return a;
    }

    int focus = static_cast<int>(board.get(0) & 15u) - 1;
    if (focus < 0 || focus > 11 || !eng.can_team_see_player(team, focus) || !eng.players[focus].alive) focus = -1;

    const Sense s = sense_enemies(eng, my_pid, focus);
    const bool carrying = p.carrying_battery >= 0;
    const bool cart_empty = my_cart.battery_id < 0;
    const double cart_charge = cart_empty ? 0.0 : eng.batteries[my_cart.battery_id].charge;
    // Charge our cart still needs to reach 100%: 1% costs drain/progress = 5/1.5 charge.
    const double need_charge = std::max(0.0, 100.0 - my_cart.progress) * (r.drain_per_sec / r.progress_per_sec);
    const bool cart_can_finish = !cart_empty && cart_charge >= need_charge;
    const bool cart_low = !cart_empty && cart_charge <= 12.0;
    const bool cart_dead = cart_empty || cart_charge <= 1.0;

    Vec2 goal{my_cart.x, my_cart.y};
    bool hold = false;            // stand still (guarding) instead of walking to the goal
    int claim = 0;                // battery we announce on the team board (id + 1)
    int go_for = -1;              // battery id we are walking to
    bool defend = false;

    // Sound clue near our cart (an unseen thief or a carrier approaching): the loudest soft signal.
    bool sound_near_cart = false;
    for (const auto& sr : eng.sounds) {
        if (sr.team == team || sr.kind == "drone") continue;
        if (dist(sr.x, sr.y, my_cart.x, my_cart.y) <= 5.0 && sr.ttl >= 10) sound_near_cart = true;
    }

    if (carrying) {
        const auto& b = eng.batteries[p.carrying_battery];
        const bool cart_needs = cart_empty || cart_low || cart_charge + 20.0 < b.charge;
        const double dcart = dist(p.x, p.y, my_cart.x, my_cart.y);
        if (b.charge >= 35.0 && cart_needs) {
            goal = {my_cart.x, my_cart.y};
            if (dcart <= r.cart_interact_r) {
                if (cart_empty) a.put_battery = true;
                else a.swap_battery = true;
            }
        } else if (b.charge < 90.0) {
            int ci = -1;
            double bd = 1e9;
            for (size_t i = 0; i < eng.chargers.size(); ++i) {
                const auto& ch = eng.chargers[i];
                if (ch.battery_id >= 0) continue;
                double d = nav.path_dist(p.x, p.y, ch.x, ch.y);
                if (d < bd) { bd = d; ci = static_cast<int>(i); }
            }
            if (ci >= 0) {
                goal = {eng.chargers[ci].x, eng.chargers[ci].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= r.station_r) a.put_battery = true;
            } else {
                goal = {my_cart.x, my_cart.y};
                if (b.charge > 5.0 && (cart_empty || cart_charge < b.charge) && dcart <= r.cart_interact_r) {
                    if (cart_empty) a.put_battery = true;
                    else a.swap_battery = true;
                }
            }
        } else {
            // Full battery but the cart does not need it now: wait by the cart, swap in when it runs low.
            goal = {my_cart.x, my_cart.y};
            if (cart_needs && dcart <= r.cart_interact_r) {
                if (cart_empty) a.put_battery = true;
                else a.swap_battery = true;
            }
            hold = dcart <= 2.2;
        }
        claim = p.carrying_battery + 1;
    } else if (cart_dead) {
        // Cart is dead: bring the nearest battery we can get.
        double d = 1e9;
        go_for = choose_battery(eng, nav, board, my_pid, d);
        if (go_for >= 0) {
            const auto& b = eng.batteries[go_for];
            if (b.loc == BatLoc::Ground) goal = {b.x, b.y};
            else if (b.loc == BatLoc::OnCart) goal = {eng.carts[b.owner_id].x, eng.carts[b.owner_id].y};
            else for (const auto& ch : eng.chargers) if (ch.battery_id == go_for) goal = {ch.x, ch.y};
            claim = go_for + 1;
        } else {
            goal = eng.map.center_battery;
        }
    } else if (s.thief >= 0 || (s.enemies_near_cart > 0 && (!cart_can_finish || cart_low))) {
        defend = true;
    } else {
        // Nobody to fight right now. Leave for a battery when the cart cannot stay rolling until we are back:
        // a carrier walks at 0.8 speed, so the round trip to the nearest source costs its path length twice.
        // Without a round-trip estimate we would either idle beside a cart that is about to stop, or leave
        // too late and watch it stand still for ten seconds.
        double d = 1e9;
        const int candidate = choose_battery(eng, nav, board, my_pid, d);
        const double walk = r.move_speed * r.carry_speed_mult;                 // cells per second while carrying
        const double there = d / r.move_speed, back = d / walk;                // seconds each way
        const double round_trip = there + back + 2.0;                          // + pickup / swap delays
        const double roll_time = cart_charge / r.drain_per_sec;                 // seconds the cart can still roll
        const bool source_ready = team_has_battery_source(eng, team) || any_mate_claim(board, p.slot);
        const bool someone_else_fetches = source_ready && roll_time > round_trip + 6.0;
        if (cart_can_finish) {
            defend = true;                                                     // the cart needs nothing more from us
        } else if (candidate >= 0 && (roll_time < round_trip + 6.0 || cart_low) && !someone_else_fetches) {
            go_for = candidate;
            const auto& b = eng.batteries[go_for];
            if (b.loc == BatLoc::Ground) goal = {b.x, b.y};
            else if (b.loc == BatLoc::OnCart) goal = {eng.carts[b.owner_id].x, eng.carts[b.owner_id].y};
            else for (const auto& ch : eng.chargers) if (ch.battery_id == go_for) goal = {ch.x, ch.y};
            claim = go_for + 1;
        } else {
            defend = true;
        }
    }

    // Battery interactions at the goal.
    if (!carrying && go_for >= 0 && p.bat_debounce_cd == 0) {
        const auto& b = eng.batteries[go_for];
        if (b.loc == BatLoc::Ground) {
            if (dist(p.x, p.y, b.x, b.y) <= r.bat_pickup_r) a.pick_battery = go_for;
        } else if (b.loc == BatLoc::OnCart) {
            if (dist(p.x, p.y, eng.carts[b.owner_id].x, eng.carts[b.owner_id].y) <= r.cart_interact_r - 0.1) a.pick_battery = go_for;
        } else if (b.loc == BatLoc::OnCharger) {
            for (const auto& ch : eng.chargers)
                if (ch.battery_id == go_for && dist(p.x, p.y, ch.x, ch.y) <= r.station_r - 0.1) a.pick_battery = go_for;
        }
    }

    if (defend) {
        // Guard post: beside the cart, a little behind it (away from the centre the threats come from), so
        // the advancing cart never drags us forward and every thief has to come through our line.
        Vec2 away = norm_vec(my_cart.x - eng.map.center_battery.x, my_cart.y - eng.map.center_battery.y);
        if (away.x == 0.0 && away.y == 0.0) away = {0.0, 1.0};
        goal = stand_spot(eng, my_cart.x + away.x * 1.2, my_cart.y + away.y * 1.2, 1.3,
                          foe_of(eng, s), s.near_cart >= 0);
        hold = dist(p.x, p.y, goal.x, goal.y) <= 0.7;
    }

    // ---- combat ----
    int tgt = s.thief >= 0 ? s.thief : (s.carrier >= 0 ? s.carrier : s.best);
    double td = tgt >= 0 ? dist(p.x, p.y, eng.players[tgt].x, eng.players[tgt].y) : 1e9;
    // While guarding we never chase: an archer away from the cart is a cart without a guard. A battery
    // carrier is the exception, it cannot dodge and it is the whole point of the defence.
    const bool low_hp = p.hp <= 38.0;
    const bool tgt_is_carrier = tgt >= 0 && eng.players[tgt].carrying_battery >= 0;
    const bool tgt_threatens_cart = tgt >= 0 && dist(eng.players[tgt].x, eng.players[tgt].y, my_cart.x, my_cart.y) <= 9.0;
    if (defend && tgt >= 0 && !tgt_is_carrier && !tgt_threatens_cart && td > r.lv3_range - 1.0) tgt = -1;
    if (defend && tgt >= 0 && low_hp && s.thief < 0 && !tgt_is_carrier) tgt = -1;
    const bool enemy_in_sight = s.near_cart >= 0 && s.near_cart_d <= 20.0;
    if (tgt < 0 && defend && !carrying && !low_hp && p.bow_charge == 0 && p.fire_cd == 0 && !p.exhausted &&
        p.stamina >= r.bow_release_cost + 40.0 && !in_fire(eng, p.x, p.y) &&
        (enemy_in_sight || sound_near_cart)) {
        // A full draw takes 2.4 s to build, so have it ready before a threat walks into range (it only
        // costs 15 stamina/s while held; no threat in sight -> no draw, the stamina stays for a dash).
        Vec2 look = norm_vec(eng.map.center_battery.x - my_cart.x, eng.map.center_battery.y - my_cart.y);
        if (s.near_cart >= 0) look = norm_vec(eng.players[s.near_cart].x - p.x, eng.players[s.near_cart].y - p.y);
        a.aim_x = look.x == 0.0 && look.y == 0.0 ? 1.0 : look.x;
        a.aim_y = look.y;
        a.charge = true;
    } else {
        fight(eng, p, tgt, td, m, a);
    }
    // While a draw is held with no target, drop it before it winds us (a held Lv3 draw costs 15/s).
    if (p.bow_charge > 0 && tgt < 0) {
        const double per_decision = r.charge_stamina_per_sec * r.decision_ticks / r.tick_rate;
        a.charge = !low_hp && p.stamina > r.bow_release_cost + per_decision + 14.0;
        if (!a.charge) a.cancel_charge = true;
    }
    // Low on health while guarding: back off behind the cart (away from the nearest threat) and recover.
    if (defend && low_hp) {
        Vec2 away{0.0, 1.0};
        if (s.near_cart >= 0) away = norm_vec(my_cart.x - eng.players[s.near_cart].x, my_cart.y - eng.players[s.near_cart].y);
        if (away.x == 0.0 && away.y == 0.0) away = norm_vec(my_cart.x - eng.map.center_battery.x, my_cart.y - eng.map.center_battery.y);
        if (eng.circle_hits_wall(my_cart.x + away.x * 2.4, my_cart.y + away.y * 2.4, r.player_radius + 0.05)) {
            away = {-away.x, -away.y};
        }
        goal = {my_cart.x + away.x * 2.4, my_cart.y + away.y * 2.4};
        hold = false;
    }


    // ---- movement ----
    const bool channeling = a.pick_battery >= 0 && go_for >= 0 && eng.batteries[go_for].loc != BatLoc::Ground;
    move(eng, nav, p, goal, hold || channeling || p.melee_windup_left > 0 || a.dash, m, a);
    if (a.dash && tgt >= 0) {
        // Charge-dash goes sideways relative to the target so we do not dash into it.
        Vec2 to_t = norm_vec(eng.players[tgt].x - p.x, eng.players[tgt].y - p.y);
        double sign = ((my_pid + eng.tick / 16) % 2 == 0) ? 1.0 : -1.0;
        Vec2 side{-to_t.y * sign, to_t.x * sign};
        if (dir_blocked(eng, p, side, 1.8)) side = {to_t.y * sign, -to_t.x * sign};
        a.move_x = side.x;
        a.move_y = side.y;
    }
    if (tgt >= 0 && std::fabs(a.move_x) + std::fabs(a.move_y) < 1e-6) {
        Vec2 aim = norm_vec(eng.players[tgt].x - p.x, eng.players[tgt].y - p.y);
        a.move_x = aim.x * 0.0;
        a.move_y = aim.y * 0.0;
    }

    // A charging archer who is not dashing walks at 55% speed; guarding means standing still anyway.
    if (defend && a.charge && p.bow_charge > 0 && dist(p.x, p.y, goal.x, goal.y) < 1.2) {
        a.move_x = 0.0;
        a.move_y = 0.0;
    }

    board.set(static_cast<uint32_t>(claim) << 4);
    return a;
}

}  // namespace contestant
