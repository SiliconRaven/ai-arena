#pragma once
// Starter Baseline AI for AI Escort v0.2 (Monster-Hunter Slide-Bow 4v4v4).
//
// Design goals (per user spec):
//   1. Clean, readable starting point for AI entrants.
//   2. Knows how to use ALL arrows & coatings:
//        - Bare bow (Lv3 1-shot, avoids overcharging)
//        - Power coating (Lv1 1-shot)
//        - Close coating (Lv2 5-arrow shotgun fan at point-blank)
//        - Blast coating (AoE + knockback, basic teammate FF check)
//        - Para coating (AoE stun on battery carriers, basic teammate FF check)
//        - Dragon Piercer (wall-piercing beam at 9..17 tile sweet spot)
//   3. Dodges simple incoming visible arrows and Dragon Piercer redlines by sidestepping.
//   4. STRICTLY NEVER uses slide-step (`dash`) to build/upgrade bow charge (`a.dash = false` always),
//      leaving Monster-Hunter slide-step charge combos for contestants to discover and implement.

#include "nav.hpp"

#include <cmath>

namespace escort {

// Compute a perpendicular sidestep vector if a visible enemy arrow or active Dragon Piercer
// redline is heading toward player `pid`. Returns {0, 0} when no immediate arrow threat exists.
inline Vec2 detect_simple_arrow_dodge(const Engine& eng, int pid, double lookahead = 7.5) {
    const auto& p = eng.players[pid];
    const int team = p.team;

    // 1. Incoming visible enemy arrows (strictly respecting team fog of war)
    double best_ttc = 1e9;
    Vec2 dodge{0.0, 0.0};
    for (const auto& ar : eng.arrows) {
        if (ar.team == team) continue;
        if (!eng.can_team_see(team, ar.x, ar.y)) continue;
        double spd = std::hypot(ar.vx, ar.vy);
        if (spd < 1e-6) continue;
        double ux = ar.vx / spd, uy = ar.vy / spd;
        double rx = p.x - ar.x, ry = p.y - ar.y;
        double along = rx * ux + ry * uy;
        if (along < -0.2 || along > lookahead) continue;
        double perp = rx * (-uy) + ry * ux; // signed lateral offset from arrow ray
        double safe_r = ar.is_dragon ? (eng.rules.dp_width + 0.9) : 1.15;
        if (std::abs(perp) < safe_r) {
            double ttc = along / spd;
            if (ttc < best_ttc) {
                best_ttc = ttc;
                double side = (perp >= 0.0) ? 1.0 : -1.0;
                double sx = -uy * side, sy = ux * side;
                // Flip side if chosen sidestep runs straight into a wall
                if (eng.circle_hits_wall(p.x + sx * 0.85, p.y + sy * 0.85, eng.rules.player_radius)) {
                    sx = -sx; sy = -sy;
                }
                dodge = norm_vec(sx, sy);
            }
        }
    }
    if (best_ttc < 1e8) return dodge;

    // 2. Enemy Dragon Piercer redline telegraph (last 0.45s before release; visible if beam passes through team vision)
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team) continue;
        if (e.dp_windup_left <= 0 || e.dp_windup_left > eng.rules.dp_redline) continue;
        Vec2 dir = norm_vec(e.dp_aim_x, e.dp_aim_y);
        double rx = p.x - e.x, ry = p.y - e.y;
        double along = rx * dir.x + ry * dir.y;
        if (along < 1.0 || along > 26.0) continue;
        double proj_x = e.x + dir.x * along, proj_y = e.y + dir.y * along;
        if (!eng.can_team_see_player(team, i) && !eng.can_team_see(team, proj_x, proj_y)) continue;
        double perp = rx * (-dir.y) + ry * dir.x;
        if (std::abs(perp) < eng.rules.dp_width + 1.1) {
            double side = (perp >= 0.0) ? 1.0 : -1.0;
            double sx = -dir.y * side, sy = dir.x * side;
            if (eng.circle_hits_wall(p.x + sx * 0.9, p.y + sy * 0.9, eng.rules.player_radius)) {
                sx = -sx; sy = -sy;
            }
            return norm_vec(sx, sy);
        }
    }
    return {0.0, 0.0};
}

// Straight walk from (x0, y0) to (x1, y1) that the real body (engine collision radius) can make.
inline bool walk_clear(const Engine& eng, double x0, double y0, double x1, double y1) {
    double d = dist(x0, y0, x1, y1);
    int n = std::max(1, static_cast<int>(std::ceil(d / 0.3)));
    for (int i = 1; i <= n; ++i) {
        double f = static_cast<double>(i) / n;
        if (d * f < 0.35) continue;    // the body may already touch a wall where it stands
        if (eng.circle_hits_wall(x0 + (x1 - x0) * f, y0 + (y1 - y0) * f, eng.rules.player_radius + 0.02)) return false;
    }
    return true;
}

// Path-following step for any map orientation. nav.step_toward() pulls the octile A* path only
// 8 cells ahead with a probe thinner than the body: on rotated (staircase) walls that can aim the
// body head-on into a corner, where the engine's axis-by-axis slide makes no progress, and the
// leftover zig-zag makes a walk's length depend on its heading relative to the grid. Here the A*
// path is pulled up to 48 cells ahead with the engine's own collision test; a one-tick movement
// check then falls back to the next A* cell and to headings turned by 45 / 90 degrees.
inline Vec2 step_clear(const Engine& eng, const NavGrid& nav, const Player& p, double gx, double gy) {
    Vec2 mv = norm_vec(gx - p.x, gy - p.y);
    int s_idx = 0, g_idx = 0;
    double pd = 0.0;
    int next_cell = -1;
    if (!walk_clear(eng, p.x, p.y, gx, gy) &&
        nav.compute_astar(p.x, p.y, gx, gy, s_idx, g_idx, pd) && s_idx != g_idx && nav.prev[s_idx] >= 0) {
        int chain[48];
        int n = 0;
        for (int cur = nav.prev[s_idx]; cur >= 0 && n < 48; cur = nav.prev[cur]) {
            chain[n++] = cur;
            if (cur == g_idx || nav.prev[cur] == cur) break;
        }
        next_cell = chain[0];
        mv = norm_vec((chain[0] % nav.w) + 0.5 - p.x, (chain[0] / nav.w) + 0.5 - p.y);
        static const int PROBE[] = {47, 36, 28, 22, 17, 13, 10, 8, 6, 4, 3, 2, 1};
        for (int k : PROBE) {
            if (k >= n) continue;
            double cx = (chain[k] % nav.w) + 0.5, cy = (chain[k] / nav.w) + 0.5;
            if (walk_clear(eng, p.x, p.y, cx, cy)) { mv = norm_vec(cx - p.x, cy - p.y); break; }
        }
    }
    const double step = eng.rules.move_speed / eng.rules.tick_rate;
    auto moves = [&](Vec2 d) {
        double x = p.x, y = p.y;
        eng.move_with_slide(x, y, d.x * step, d.y * step, eng.rules.player_radius);
        return dist(x, y, p.x, p.y) > 0.3 * step;
    };
    if (moves(mv)) return mv;
    if (next_cell >= 0) {
        Vec2 cell = norm_vec((next_cell % nav.w) + 0.5 - p.x, (next_cell / nav.w) + 0.5 - p.y);
        if (moves(cell)) return cell;
    }
    const double C45 = 0.70710678;
    const Vec2 turns[4] = {{C45, C45}, {C45, -C45}, {0.0, 1.0}, {0.0, -1.0}};   // (cos, sin) of +-45, +-90
    for (const auto& t : turns) {
        Vec2 d = norm_vec(mv.x * t.x - mv.y * t.y, mv.x * t.y + mv.y * t.x);
        if (moves(d)) return d;
    }
    return mv;
}

// Helper: whether player `p` can currently pick up supply pad `sp`
inline bool can_take_supply(const Engine& eng, const Player& p, const SupplyPad& sp) {
    if (!sp.available) return false;
    if (sp.kind == SupplyKind::Medkit) return !p.has_medkit;
    if (sp.kind == SupplyKind::Molotov) return p.molotov_ammo < eng.rules.molotov_max_count;
    if (sp.kind == SupplyKind::Grenade) return p.grenade_ammo < eng.rules.grenade_max_count;
    int ck = static_cast<int>(sp.kind);
    return p.coat_bonus[ck] < eng.rules.coat_bonus_max;
}

// Helper: if standing inside an active Molotov fire pool OR near a landed live Grenade, return an escape direction!
inline Vec2 detect_fire_escape(const Engine& eng, int pid) {
    const auto& p = eng.players[pid];
    if (!p.alive) return {0.0, 0.0};
    double ex = 0.0, ey = 0.0;
    bool hazard = false;
    for (const auto& fp : eng.fire_pools) {
        double d = dist(p.x, p.y, fp.x, fp.y);
        if (d <= fp.radius + eng.rules.player_radius + 0.55) {
            hazard = true;
            Vec2 away = norm_vec(p.x - fp.x, p.y - fp.y);
            if (away.x == 0.0 && away.y == 0.0) away = {1.0, 0.0};
            ex += away.x;
            ey += away.y;
        }
    }
    for (const auto& gr : eng.grenades) {
        if (gr.elapsed < gr.flight_ticks) continue; // react once landed/telegraphed
        double d = dist(p.x, p.y, gr.tx, gr.ty);
        if (d <= eng.rules.grenade_radius + eng.rules.player_radius + 0.5) {
            hazard = true;
            Vec2 away = norm_vec(p.x - gr.tx, p.y - gr.ty);
            if (away.x == 0.0 && away.y == 0.0) away = {1.0, 0.0};
            ex += away.x * 1.4;
            ey += away.y * 1.4;
        }
    }
    if (!hazard) return {0.0, 0.0};
    Vec2 dir = norm_vec(ex, ey);
    if (eng.circle_hits_wall(p.x + dir.x * 0.9, p.y + dir.y * 0.9, eng.rules.player_radius)) {
        Vec2 l{-dir.y, dir.x}, r{dir.y, -dir.x};
        if (!eng.circle_hits_wall(p.x + l.x * 0.9, p.y + l.y * 0.9, eng.rules.player_radius)) return l;
        if (!eng.circle_hits_wall(p.x + r.x * 0.9, p.y + r.y * 0.9, eng.rules.player_radius)) return r;
    }
    return dir;
}

// A draw must not run stamina dry. True when one more decision of drawing plus the release would empty it.
inline bool draw_runs_dry(const Engine& eng, const Player& p) {
    const double per_decision = eng.rules.charge_stamina_per_sec * eng.rules.decision_ticks / eng.rules.tick_rate;
    return p.bow_charge > 0 && p.stamina <= eng.rules.bow_release_cost + per_decision + 1.0;
}

// End a draw before it winds the player: fire if there is a clear shot and the arrow can be paid for,
// otherwise put the bow away (Action::cancel_charge).
inline void stop_draw_before_exhaustion(const Engine& eng, const Player& p, bool clear, Action& a) {
    a.charge = false;
    if (!(clear && p.stamina > eng.rules.bow_release_cost + 0.5)) a.cancel_charge = true;
}

// Enough stamina to make starting a draw worthwhile (a Lv1 arrow and its release, with a little to spare).
inline bool can_start_draw(const Engine& eng, const Player& p) {
    return p.stamina >= eng.rules.bow_release_cost + 12.0;
}

inline Action decide_starter_core(const Engine& eng, const NavGrid& nav, int pid) {
    Action a;
    const auto& p = eng.players[pid];
    const int team = p.team;
    const auto& my_cart = eng.carts[team];

    const int n_chargers = static_cast<int>(eng.chargers.size());

    // 1. Captain drone (slot 0): deploy when ready and patrol the center, then each charger in turn.
    //    This runs while the captain is dead too: a drone already out keeps flying during the respawn wait.
    if (p.slot == 0) {
        const auto& dr = eng.drones[team];
        if (!dr.active && dr.cd == 0 && eng.tick >= 20) {
            a.drone_deploy = true;
        } else if (dr.active) {
            int phase = (eng.tick / 90 + team) % (n_chargers + 1);
            Vec2 dgoal = eng.map.center_battery;
            if (phase > 0) dgoal = {eng.chargers[phase - 1].x, eng.chargers[phase - 1].y};
            Vec2 mv = norm_vec(dgoal.x - dr.x, dgoal.y - dr.y);
            a.drone_mx = mv.x;
            a.drone_my = mv.y;
        }
    }
    if (!p.alive) return a;

    // 2. Medkit: heal self below 55 HP
    if (p.has_medkit && p.medkit_cd == 0 && p.hp <= 55.0) {
        a.use_medkit = true;
    }

    // 3. Sense visible enemies & enemy drones (strictly respecting fog of war)
    int best_enemy = -1;
    double best_score = 1e9;
    int dp_target = -1;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team) continue;
        if (!eng.can_team_see_player(team, i)) continue;
        double d = dist(p.x, p.y, e.x, e.y);
        if (dp_target < 0 && d >= eng.rules.dp_sweet_min && d <= eng.rules.dp_sweet_max) {
            dp_target = i;
        }
        double score = d - (e.carrying_battery >= 0 ? 3.5 : 0.0);
        if (score < best_score) { best_score = score; best_enemy = i; }
    }

    int vis_drone = -1;
    for (int et = 0; et < 3; ++et) {
        if (et != team && eng.drones[et].active &&
            eng.can_team_see(team, eng.drones[et].x, eng.drones[et].y) &&
            dist(p.x, p.y, eng.drones[et].x, eng.drones[et].y) <= 10.5) {
            vis_drone = et;
            break;
        }
    }

    // 4. Objective selection: battery logistics, supply pads, and cart escort
    Vec2 goal = {my_cart.x, my_cart.y};
    // Battery actions: pick_battery names the battery to take; put_battery / swap_battery act on the carried one.
    // At the own cart, put only works when the cart is empty and swap only when it holds a battery.
    auto put_or_swap_at_cart = [&]() {
        if (my_cart.battery_id < 0) a.put_battery = true;
        else a.swap_battery = true;
    };

    // Walking distance (around walls) to the nearest charger that passes `ok`; the scan starts at a
    // rotating index so near-ties do not always favour the same charger.
    auto nearest_charger = [&](double x, double y, auto ok) -> int {
        int best = -1; double bd = 1e9;
        int first = (pid + eng.tick / 120) % std::max(1, n_chargers);
        for (int k = 0; k < n_chargers; ++k) {
            int i = (first + k) % n_chargers;
            if (!ok(eng.chargers[i])) continue;
            double d = nav.path_dist(x, y, eng.chargers[i].x, eng.chargers[i].y);
            if (d + 0.5 < bd) { bd = d; best = i; }
        }
        return best;
    };
    auto nearest_empty_charger = [&](double x, double y) -> int {
        return nearest_charger(x, y, [](const Charger& ch) { return ch.battery_id < 0; });
    };

    if (p.carrying_battery >= 0) {
        const auto& b = eng.batteries[p.carrying_battery];
        bool cart_needs = (my_cart.battery_id < 0) ||
                          (eng.batteries[my_cart.battery_id].charge + 20.0 < b.charge);
        if (b.charge >= 45.0 && cart_needs) {
            goal = {my_cart.x, my_cart.y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) put_or_swap_at_cart();
        } else if (b.charge < 80.0) {
            int ci = nearest_empty_charger(p.x, p.y);
            if (ci >= 0) {
                goal = {eng.chargers[ci].x, eng.chargers[ci].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.station_r) a.put_battery = true;
            } else {
                goal = {my_cart.x, my_cart.y};
                // Every battery put on stops the cart for a moment, so only do it when that is an improvement.
                bool better = (my_cart.battery_id < 0) || (eng.batteries[my_cart.battery_id].charge < b.charge);
                if (b.charge > 5.0 && better && dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r)
                    put_or_swap_at_cart();
            }
        } else {
            goal = {my_cart.x, my_cart.y};
        }
    } else {
        bool cart_has_power = (my_cart.battery_id >= 0 && eng.batteries[my_cart.battery_id].charge > 1.0);
        bool cart_depleted = (my_cart.battery_id >= 0 && eng.batteries[my_cart.battery_id].charge <= 1.0);

        int best_ground = -1; double best_gd = 1e9;
        for (const auto& b : eng.batteries) {
            bool untouched_center = (b.id == 3 && dist2(b.x, b.y, eng.map.center_battery.x, eng.map.center_battery.y) < 0.01);
            if (b.loc == BatLoc::Ground && (eng.can_team_see(team, b.x, b.y) || untouched_center)) {
                double d = dist(p.x, p.y, b.x, b.y);
                if (d < best_gd) { best_gd = d; best_ground = b.id; }
            }
        }
        // Nearest charger holding a battery worth grabbing (ours when full, an enemy's from 65%)
        int ready_ch = nearest_charger(p.x, p.y, [&](const Charger& ch) {
            if (ch.battery_id < 0) return false;
            const auto& b = eng.batteries[ch.battery_id];
            bool enemy_ch = (ch.last_team != team);
            return (enemy_ch && b.charge >= 65.0) || (!enemy_ch && b.charge >= 95.0);
        });
        int near_supply = -1; double ns_d = 9.5;
        for (size_t i = 0; i < eng.supplies.size(); ++i) {
            if (!can_take_supply(eng, p, eng.supplies[i])) continue;
            double d = dist(p.x, p.y, eng.supplies[i].x, eng.supplies[i].y);
            if (d < ns_d) { ns_d = d; near_supply = static_cast<int>(i); }
        }

        if (cart_depleted && (p.slot == 3 || dist(p.x, p.y, my_cart.x, my_cart.y) < 5.5)) {
            goal = {my_cart.x, my_cart.y};
            // Take the dead battery off the cart.
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.cart_interact_r) a.pick_battery = my_cart.battery_id;
        } else if (ready_ch >= 0 && (p.slot == 1 || !cart_has_power)) {
            goal = {eng.chargers[ready_ch].x, eng.chargers[ready_ch].y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.station_r) a.pick_battery = eng.chargers[ready_ch].battery_id;
        } else if (best_ground >= 0 && (!cart_has_power || best_gd < 9.0 || p.slot == 1)) {
            goal = {eng.batteries[best_ground].x, eng.batteries[best_ground].y};
            if (dist(p.x, p.y, goal.x, goal.y) <= eng.rules.bat_pickup_r) a.pick_battery = best_ground;
        } else if (near_supply >= 0) {
            goal = {eng.supplies[near_supply].x, eng.supplies[near_supply].y};
        } else if (p.slot == 0 || p.slot == 3) {
            goal = {my_cart.x, my_cart.y};
        } else {
            goal = eng.map.center_battery;
        }
    }

    // 5. Combat: use ALL arrows & coatings, NO slide-step charging (`a.dash = false` always)
    a.dash = false;
    if (p.carrying_battery < 0) {
        // 5a. Dragon Piercer at 9..17 tile sweet spot (works through walls & glass)
        if (eng.rules.dp_enabled && p.dp_cd == 0 && p.bow_charge == 0 && dp_target >= 0) {
            const auto& de = eng.players[dp_target];
            Vec2 to_d = norm_vec(de.x - p.x, de.y - p.y);
            a.aim_x = to_d.x;
            a.aim_y = to_d.y;
            a.dragon_piercer = true;
        }

        // 5b. Wall-arcing Grenade (burst finish/carrier) & Molotov (area flush) against enemies behind cover!
        if (!a.dragon_piercer && p.bow_charge == 0 && p.fire_cd == 0 && best_enemy >= 0) {
            const auto& e = eng.players[best_enemy];
            double ed = dist(p.x, p.y, e.x, e.y);
            if (ed >= 3.2 && ed <= eng.rules.grenade_range && !eng.has_clear_shot(p.x, p.y, e.x, e.y)) {
                bool ally_near = false;
                for (int s = 0; s < 4; ++s) {
                    int mid = team * 4 + s;
                    if (eng.players[mid].alive && dist(eng.players[mid].x, eng.players[mid].y, e.x, e.y) < eng.rules.grenade_radius + 0.7) {
                        ally_near = true; break;
                    }
                }
                if (!ally_near) {
                    if (p.grenade_ammo > 0 && (e.hp <= 75.0 || e.carrying_battery >= 0 || p.molotov_ammo == 0)) {
                        a.throw_grenade = true;
                        a.grenade_tx = e.x;
                        a.grenade_ty = e.y;
                    } else if (p.molotov_ammo > 0) {
                        a.throw_molotov = true;
                        a.molotov_tx = e.x;
                        a.molotov_ty = e.y;
                    }
                }
            }
        }

        // 5c. Bare bow + all 4 coatings (Power, Close, Blast, Para)
        if (!a.dragon_piercer && !a.throw_molotov && !a.throw_grenade && best_enemy >= 0) {
            const auto& e = eng.players[best_enemy];
            double ed = dist(p.x, p.y, e.x, e.y);
            Vec2 to_e = norm_vec(e.x - p.x, e.y - p.y);
            a.aim_x = to_e.x;
            a.aim_y = to_e.y;
            bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);

            bool ally_near = false;
            for (int s = 0; s < 4; ++s) {
                int mid = team * 4 + s;
                if (mid != pid && eng.players[mid].alive &&
                    dist(eng.players[mid].x, eng.players[mid].y, e.x, e.y) < 2.6) {
                    ally_near = true;
                    break;
                }
            }

            Coating chosen = (p.bow_charge > 0) ? p.active_coating : Coating::None;
            if (p.bow_charge == 0) {
                if (ed <= 4.5 && p.coat_ammo[static_cast<int>(Coating::Close)] > 0) {
                    chosen = Coating::Close;
                } else if (e.carrying_battery >= 0 && !ally_near && ed > eng.rules.para_radius + 0.6 &&
                           p.coat_ammo[static_cast<int>(Coating::Para)] > 0 && ed <= eng.rules.para_range) {
                    chosen = Coating::Para;
                } else if (!ally_near && ed > eng.rules.blast_radius + 0.6 &&
                           p.coat_ammo[static_cast<int>(Coating::Blast)] > 0 && ed <= eng.rules.blast_range) {
                    chosen = Coating::Blast;
                } else if (p.coat_ammo[static_cast<int>(Coating::Power)] > 0 && ed <= eng.rules.power_range) {
                    chosen = Coating::Power;
                } else if (!ally_near && ed > eng.rules.para_radius + 0.6 &&
                           p.coat_ammo[static_cast<int>(Coating::Para)] > 0 && ed <= eng.rules.para_range) {
                    chosen = Coating::Para;
                }
            }
            a.coating = chosen;

            int lv = p.charge_level(eng.rules);
            // Only a Power draw has a limit (it is put away at power_overcharge_ticks); other draws can be held.
            bool near_overcharge = chosen == Coating::Power && p.coat_ammo[static_cast<int>(Coating::Power)] > 0 &&
                                   p.bow_charge >= eng.rules.power_overcharge_ticks - 6;
            bool ready_to_fire = false;
            if (clear) {
                if (chosen == Coating::Power && lv >= 1 && ed <= eng.rules.power_range) ready_to_fire = true;
                else if (chosen == Coating::Close && lv >= 2 && ed <= eng.rules.close_range) ready_to_fire = true;
                else if ((chosen == Coating::Blast || chosen == Coating::Para) && lv >= 1 && ed <= 11.0) ready_to_fire = true;
                else if (lv >= 3 && ed <= eng.rules.lv3_range) ready_to_fire = true;
                else if (lv >= 2 && e.hp <= 60.0 && ed <= eng.rules.lv2_range) ready_to_fire = true;
            }

            if (p.bow_charge > 0 && (ready_to_fire || near_overcharge)) {
                a.charge = false; // release arrow
            } else if (draw_runs_dry(eng, p)) {
                stop_draw_before_exhaustion(eng, p, clear, a);  // never draw until winded
            } else if (ed <= 14.5 && !p.exhausted && (p.bow_charge > 0 || can_start_draw(eng, p))) {
                a.charge = true;  // hold to charge naturally (NO slide-step!)
            }
        } else if (!a.dragon_piercer && vis_drone >= 0) {
            const auto& dr = eng.drones[vis_drone];
            Vec2 to_d = norm_vec(dr.x - p.x, dr.y - p.y);
            a.aim_x = to_d.x;
            a.aim_y = to_d.y;
            if (eng.has_clear_shot(p.x, p.y, dr.x, dr.y)) {
                a.charge = (p.charge_level(eng.rules) < 2);
            }
        }
    }

    // 6. Movement: escape fire & simple arrow dodge take priority, otherwise path toward goal
    Vec2 fire_esc = detect_fire_escape(eng, pid);
    Vec2 dodge = detect_simple_arrow_dodge(eng, pid, 7.5);
    if (std::hypot(dodge.x, dodge.y) > 0.1) {
        a.move_x = dodge.x;
        a.move_y = dodge.y;
    } else if (std::hypot(fire_esc.x, fire_esc.y) > 0.1) {
        a.move_x = fire_esc.x;
        a.move_y = fire_esc.y;
    } else if (dist(p.x, p.y, goal.x, goal.y) > 0.7) {
        Vec2 mv = step_clear(eng, nav, p, goal.x, goal.y);
        a.move_x = mv.x;
        a.move_y = mv.y;
        if (best_enemy < 0 && vis_drone < 0 && !a.dragon_piercer) {
            a.aim_x = mv.x;
            a.aim_y = mv.y;
        }
    }

    return a;
}

// Melee stab as a finisher (a.melee). It is slow (windup, then one strike at the nearest enemy in front), so it is
// only started when it is likely to land and to matter: a visible enemy within reach who either dies to it
// (hp <= melee damage) or is pinned (stealing a battery, which the hit also interrupts, or stunned). While the windup
// runs the bot keeps facing and closing on that enemy, because the strike uses the aim on its last tick.
inline void apply_melee_finisher(const Engine& eng, int pid, Action& a) {
    const auto& p = eng.players[pid];
    const auto& r = eng.rules;
    if (!p.alive || p.carrying_battery >= 0 || p.pull_ticks > 0) return;
    int best = -1;
    double best_d = 1e9;
    for (int i = 0; i < 12; ++i) {
        const auto& q = eng.players[i];
        if (!q.alive || q.team == p.team || !eng.can_team_see_player(p.team, i)) continue;
        double d = dist(p.x, p.y, q.x, q.y);
        if (d < best_d) { best_d = d; best = i; }
    }
    if (best < 0) return;
    const auto& q = eng.players[best];
    Vec2 dir = norm_vec(q.x - p.x, q.y - p.y);
    if (p.melee_windup_left > 0) {
        if (best_d <= r.melee_range + 1.0) {
            a.aim_x = dir.x; a.aim_y = dir.y;
            if (best_d > 0.8) { a.move_x = dir.x; a.move_y = dir.y; }
        }
        // A dash cancels the stab: keep it unless the target is already out of reach (the stab would whiff),
        // in which case a dash the base policy chose (e.g. to dodge) may cancel it.
        if (best_d <= r.melee_range) a.dash = false;
        return;
    }
    if (p.melee_cd > 0 || p.bow_charge > 0 || p.dash_ticks_left > 0 || p.dp_windup_left > 0) return;
    const bool pinned = q.pull_ticks > 0 || q.stun_ticks > 0;
    const bool finish = q.hp <= r.melee_dmg;
    if (!finish && !pinned) return;
    if (best_d > r.melee_range * (pinned ? 1.0 : 0.8)) return;
    if (!eng.has_clear_shot(p.x, p.y, q.x, q.y)) return;
    a.melee = true;
    a.aim_x = dir.x; a.aim_y = dir.y;
    a.charge = false; a.dash = false; a.dragon_piercer = false;
    a.throw_molotov = false; a.throw_grenade = false;   // these would take priority over the stab
    a.move_x = dir.x; a.move_y = dir.y;
}

// The official starter: decide_starter_core plus the melee finisher.
inline Action decide_starter(const Engine& eng, const NavGrid& nav, int pid) {
    Action a = decide_starter_core(eng, nav, pid);
    apply_melee_finisher(eng, pid, a);
    return a;
}

}  // namespace escort
