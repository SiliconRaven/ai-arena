#include "native/bots/policies.hpp"

namespace contestant {

using namespace escort;

static bool claimed_by_other(const TeamBoard& board, int my_slot, int bid) {
    if (bid < 0) return false;
    int code = bid + 1;
    for (int s = 0; s < 4; ++s) {
        if (s != my_slot && ((board.get(s) >> 4) & 7u) == static_cast<unsigned>(code)) return true;
    }
    return false;
}

static bool point_is_safe_for_fire(const Engine& eng, int team, double x, double y) {
    if (eng.map.is_blocked(static_cast<int>(x), static_cast<int>(y))) return false;
    for (int s = 0; s < 4; ++s) {
        const auto& m = eng.players[team * 4 + s];
        if (m.alive && dist(m.x, m.y, x, y) < eng.rules.molotov_radius + 0.8) return false;
    }
    return true;
}

// @escort-signal {"word":0,"text":"我没有认领电池。"}
// @escort-signal {"mask":112,"word":16,"text":"我认领 0 号电池。"}
// @escort-signal {"mask":112,"word":32,"text":"我认领 1 号电池。"}
// @escort-signal {"mask":112,"word":48,"text":"我认领 2 号电池。"}
// @escort-signal {"mask":112,"word":64,"text":"我认领 3 号电池。"}
inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
    static TeamMemory mem;
    if (eng.tick == 0) mem = TeamMemory{};
    mem.update(eng, eng.players[my_pid].team);

    Action a;
    const auto& p = eng.players[my_pid];
    const auto& r = eng.rules;
    const int team = p.team;
    const int slot = p.slot;
    const auto& cart = eng.carts[team];

    if (!p.alive) {
        board.set(0);
        return a;
    }

    int focus_code = static_cast<int>(board.get(0) & 15u) - 1;
    int best_enemy = -1;
    double best_score = 1e18;
    int carrier_enemy = -1;
    double carrier_d = 1e18;
    int own_cart_threat = -1;
    double threat_d = 1e18;
    for (int i = 0; i < 12; ++i) {
        const auto& e = eng.players[i];
        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
        double d = dist(p.x, p.y, e.x, e.y);
        bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);
        bool pulls_ours = e.pull_ticks > 0 && e.pull_target_cart == team;
        double score = d - (clear ? 4.0 : 0.0) - (e.carrying_battery >= 0 ? 6.0 : 0.0)
                       - (pulls_ours ? 14.0 : 0.0) - (e.hp <= r.lv2_dmg ? 2.5 : 0.0)
                       - (dist(e.x, e.y, cart.x, cart.y) < 7.0 ? 4.0 : 0.0)
                       - (i == focus_code ? 5.0 : 0.0);
        if (score < best_score) {
            best_score = score;
            best_enemy = i;
        }
        if (e.carrying_battery >= 0 && d < carrier_d) {
            carrier_d = d;
            carrier_enemy = i;
        }
        if (pulls_ours && d < threat_d) {
            threat_d = d;
            own_cart_threat = i;
        }
    }

    int team_carriers = 0;
    for (int s = 0; s < 4; ++s) {
        const auto& m = eng.players[team * 4 + s];
        if (m.alive && m.carrying_battery >= 0) team_carriers++;
    }

    int claim_bid = -1;
    Vec2 goal{cart.x, cart.y};
    bool force_still = false;

    auto put_or_swap = [&]() {
        if (cart.battery_id < 0) a.put_battery = true;
        else a.swap_battery = true;
    };

    if (p.pull_ticks > 0) {
        if (p.pull_target_cart >= 0) {
            goal = {eng.carts[p.pull_target_cart].x, eng.carts[p.pull_target_cart].y};
            a.pick_battery = eng.carts[p.pull_target_cart].battery_id;
            claim_bid = a.pick_battery;
        } else if (p.pull_target_charger >= 0) {
            const auto& ch = eng.chargers[p.pull_target_charger];
            claim_bid = ch.battery_id;
            goal = {ch.x, ch.y};
            a.pick_battery = ch.battery_id;
        }
        force_still = true;
    } else if (p.carrying_battery >= 0) {
        claim_bid = p.carrying_battery;
        const auto& b = eng.batteries[p.carrying_battery];
        double cart_charge = cart.battery_id >= 0 ? eng.batteries[cart.battery_id].charge : 0.0;
        bool cart_needs = cart.battery_id < 0 ||
                          (cart_charge <= 24.0 && b.charge >= 42.0) ||
                          (cart_charge + 24.0 < b.charge);
        double need_to_finish = std::max(0.0, (100.0 - cart.progress) / 0.3);
        bool enough_to_finish = cart.battery_id >= 0 && cart_charge >= need_to_finish;

        if (p.hp <= 34.0 && best_enemy >= 0) {
            int mate = -1;
            double mate_d = 5.5;
            for (int s = 0; s < 4; ++s) {
                int mid = team * 4 + s;
                const auto& m = eng.players[mid];
                if (mid == my_pid || !m.alive || m.carrying_battery >= 0 || m.hp < 65.0) continue;
                double d = dist(p.x, p.y, m.x, m.y);
                if (d < mate_d && eng.has_clear_shot(p.x, p.y, m.x, m.y)) {
                    mate_d = d;
                    mate = mid;
                }
            }
            if (mate >= 0) {
                Vec2 dir = norm_vec(eng.players[mate].x - p.x, eng.players[mate].y - p.y);
                a.aim_x = dir.x;
                a.aim_y = dir.y;
                a.throw_battery = true;
            }
        }

        if (!enough_to_finish && b.charge >= 42.0 && cart_needs) {
            goal = {cart.x, cart.y};
            if (dist(p.x, p.y, goal.x, goal.y) <= r.cart_interact_r) put_or_swap();
        } else if (b.charge < 86.0) {
            int ci = detail::nearest_empty_charger(eng, mem, team, p.x, p.y, slot + eng.tick / 120);
            if (ci >= 0) {
                goal = {eng.chargers[ci].x, eng.chargers[ci].y};
                if (dist(p.x, p.y, goal.x, goal.y) <= r.station_r) a.put_battery = true;
            } else if (!enough_to_finish && cart_needs && b.charge > 8.0) {
                goal = {cart.x, cart.y};
                if (dist(p.x, p.y, goal.x, goal.y) <= r.cart_interact_r) put_or_swap();
            } else {
                Vec2 to_center = norm_vec(eng.map.center_battery.x - cart.x,
                                          eng.map.center_battery.y - cart.y);
                goal = {cart.x + to_center.x * 3.0, cart.y + to_center.y * 3.0};
            }
        } else {
            Vec2 to_center = norm_vec(eng.map.center_battery.x - cart.x,
                                      eng.map.center_battery.y - cart.y);
            goal = {cart.x + to_center.x * 2.5, cart.y + to_center.y * 2.5};
        }
    } else {
        double cart_charge = cart.battery_id >= 0 ? eng.batteries[cart.battery_id].charge : 0.0;
        bool cart_empty = cart.battery_id < 0;
        bool cart_low = cart.battery_id >= 0 && cart_charge <= 22.0;
        bool enough_to_finish = cart.battery_id >= 0 &&
                                cart_charge >= std::max(0.0, (100.0 - cart.progress) / 0.3);

        int source_bid = -1;
        Vec2 source_pos{cart.x, cart.y};
        double source_score = 1e18;
        bool source_pull = false;

        auto consider = [&](int bid, double x, double y, bool pull, double bonus) {
            if (bid < 0 || claimed_by_other(board, slot, bid)) return;
            if (eng.batteries[bid].loc == BatLoc::Carried) return;
            double d = nav.path_dist(p.x, p.y, x, y);
            double sc = d - bonus;
            if (sc < source_score) {
                source_score = sc;
                source_bid = bid;
                source_pos = {x, y};
                source_pull = pull;
            }
        };

        if (!enough_to_finish && team_carriers < 2) {
            for (const auto& ch : eng.chargers) {
                if (ch.battery_id < 0) continue;
                const auto& b = eng.batteries[ch.battery_id];
                bool ours = ch.last_team == team;
                if (ours && b.charge >= 58.0) {
                    consider(ch.battery_id, ch.x, ch.y, false,
                             (cart_empty || cart_low) ? 18.0 : 7.0);
                } else if (!ours && ch.protect_ticks <= 0 && b.charge >= 52.0) {
                    consider(ch.battery_id, ch.x, ch.y, true,
                             (cart_empty || cart_low) ? 14.0 : 4.0);
                }
            }
            for (const auto& b : eng.batteries) {
                if (b.loc != BatLoc::Ground) continue;
                bool center = b.id == 3 && dist2(b.x, b.y, eng.map.center_battery.x,
                                                 eng.map.center_battery.y) < 0.01;
                if (!center && !eng.can_team_see(team, b.x, b.y)) continue;
                consider(b.id, b.x, b.y, false,
                         (cart_empty || cart_low) ? 16.0 : 5.0);
            }

            int lead_team = detail::leading_enemy_team(eng, team, true);
            if (lead_team >= 0 && (cart_empty || cart_low ||
                eng.carts[lead_team].progress >= 58.0 ||
                eng.carts[lead_team].progress > cart.progress + 5.0)) {
                int bid = eng.carts[lead_team].battery_id;
                consider(bid, eng.carts[lead_team].x, eng.carts[lead_team].y, true,
                         (cart_empty || cart_low) ? 12.0 : 2.0);
            }
        }

        if (source_bid >= 0 && !(own_cart_threat >= 0 && threat_d < 10.0)) {
            claim_bid = source_bid;
            goal = source_pos;
            double d = dist(p.x, p.y, goal.x, goal.y);
            if (source_pull) {
                if (d <= (eng.batteries[source_bid].loc == BatLoc::OnCart ? r.cart_interact_r : r.station_r)) {
                    bool dangerous = false;
                    for (int i = 0; i < 12; ++i) {
                        const auto& e = eng.players[i];
                        if (!e.alive || e.team == team || !eng.can_team_see_player(team, i)) continue;
                        if (dist(e.x, e.y, p.x, p.y) < 4.2 &&
                            eng.has_clear_shot(e.x, e.y, p.x, p.y)) dangerous = true;
                    }
                    if (!dangerous) a.pick_battery = source_bid;
                }
            } else if (d <= (eng.batteries[source_bid].loc == BatLoc::Ground ? r.bat_pickup_r : r.station_r)) {
                a.pick_battery = source_bid;
            }
        } else if (own_cart_threat >= 0 && dist(p.x, p.y, eng.players[own_cart_threat].x,
                                                eng.players[own_cart_threat].y) < 13.0) {
            goal = {eng.players[own_cart_threat].x, eng.players[own_cart_threat].y};
        } else if (carrier_enemy >= 0 && carrier_d < 18.0) {
            const auto& e = eng.players[carrier_enemy];
            const auto& tr = mem.enemies[carrier_enemy];
            goal = {e.x + tr.vx * 0.45, e.y + tr.vy * 0.45};
        } else if (best_enemy >= 0 && best_score < 8.0) {
            goal = {eng.players[best_enemy].x, eng.players[best_enemy].y};
        } else {
            Vec2 fog_clue{0.0, 0.0};
            bool clue_carry = false;
            if (detail::find_fog_clue(eng, team, p.x, p.y, fog_clue, clue_carry) && clue_carry &&
                dist(p.x, p.y, fog_clue.x, fog_clue.y) < 18.0) {
                goal = fog_clue;
            } else {
                Vec2 to_center = norm_vec(eng.map.center_battery.x - cart.x,
                                          eng.map.center_battery.y - cart.y);
                if (eng.tick < 100) {
                    int flank = detail::flank_charger(eng, team, 1);
                    if (flank >= 0) goal = {eng.chargers[flank].x, eng.chargers[flank].y};
                } else {
                    goal = {cart.x + to_center.x * 4.5, cart.y + to_center.y * 4.5};
                }
            }
        }
    }

    Vec2 dodge = detect_simple_arrow_dodge(eng, my_pid, 9.0);
    bool under_arrow = std::hypot(dodge.x, dodge.y) > 0.1;
    Vec2 fire_escape = detect_fire_escape(eng, my_pid);

    if (p.carrying_battery < 0 && p.pull_ticks <= 0 && p.melee_windup_left <= 0) {
        if (p.molotov_ammo > 0 && p.fire_cd == 0 && p.bow_charge == 0 &&
            p.dash_ticks_left <= 0 && best_enemy >= 0) {
            const auto& e = eng.players[best_enemy];
            double d = dist(p.x, p.y, e.x, e.y);
            bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);
            if (d >= 3.2 && d <= r.molotov_range && (!clear || e.pull_ticks > 0) &&
                point_is_safe_for_fire(eng, team, e.x, e.y)) {
                a.throw_molotov = true;
                a.molotov_tx = e.x;
                a.molotov_ty = e.y;
            }
        }

        if (!a.throw_molotov && best_enemy >= 0) {
            const auto& e = eng.players[best_enemy];
            double d = dist(p.x, p.y, e.x, e.y);
            bool clear = eng.has_clear_shot(p.x, p.y, e.x, e.y);
            Vec2 aim = norm_vec(e.x - p.x, e.y - p.y);
            a.aim_x = aim.x;
            a.aim_y = aim.y;
            int lv = p.charge_level(r);

            auto release = [&]() { a.charge = false; };
            auto cancel = [&]() { a.charge = false; a.cancel_charge = true; };
            auto low_stamina = [&]() {
                return p.bow_charge > 0 && p.stamina <= r.bow_release_cost + 4.5;
            };

            if (p.bow_charge > 0) {
                if (clear && lv >= 3 && d <= r.lv3_range) {
                    release();
                } else if (clear && lv >= 2 && d <= r.lv2_range &&
                           (e.hp <= r.lv2_dmg || e.carrying_battery >= 0 || e.pull_ticks > 0 ||
                            p.stamina < 49.0)) {
                    release();
                } else if (clear && lv >= 1 && d <= r.lv1_range && e.hp <= r.lv1_dmg) {
                    release();
                } else if (!clear || d > r.lv3_range) {
                    cancel();
                } else if (low_stamina()) {
                    if (clear && ((lv >= 2 && d <= r.lv2_range) || (lv >= 1 && d <= r.lv1_range))) release();
                    else cancel();
                } else if (lv >= 1 && lv < 3 && p.dash_cd == 0 && p.stamina >= (lv == 1 ? 46.0 : 49.0)) {
                    bool finish_with_lv2 = clear && lv == 1 && e.hp <= r.lv2_dmg && d <= r.lv2_range;
                    a.dash = true;
                    a.charge = !finish_with_lv2;
                } else {
                    a.charge = true;
                }
            } else if (clear && d <= r.lv3_range && p.fire_cd == 0 && !p.exhausted && !under_arrow) {
                bool lv2_enough = d <= r.lv2_range && e.hp <= r.lv2_dmg;
                if (lv2_enough) {
                    if (p.dash_cd == 0 && p.stamina >= 53.0) {
                        a.dash = true;
                        a.charge = true;
                    } else if (p.stamina >= 25.0) {
                        a.charge = true;
                    }
                } else if (p.dash_cd == 0 && p.stamina >= 92.0) {
                    a.dash = true;
                    a.charge = true;
                } else if (p.stamina >= 43.0 && !under_arrow) {
                    a.charge = true;
                }
            }
        } else if (!a.throw_molotov && best_enemy < 0) {
            for (int t = 0; t < 3; ++t) {
                if (t == team || !eng.drones[t].active) continue;
                const auto& dr = eng.drones[t];
                if (!eng.can_team_see(team, dr.x, dr.y)) continue;
                double d = dist(p.x, p.y, dr.x, dr.y);
                if (d <= r.lv2_range && eng.has_clear_shot(p.x, p.y, dr.x, dr.y)) {
                    Vec2 aim = norm_vec(dr.x - p.x, dr.y - p.y);
                    a.aim_x = aim.x;
                    a.aim_y = aim.y;
                    if (p.bow_charge == 0 && p.dash_cd == 0 && p.stamina >= 53.0) {
                        a.dash = true;
                        a.charge = true;
                    } else if (p.charge_level(r) < 2 && p.stamina >= 20.0) {
                        a.charge = true;
                    } else if (p.charge_level(r) >= 2) {
                        a.charge = false;
                    }
                    break;
                }
            }
        }
    }

    apply_melee_finisher(eng, my_pid, a);

    if (a.dash && !under_arrow && best_enemy >= 0) {
        const auto& e = eng.players[best_enemy];
        Vec2 to_e = norm_vec(e.x - p.x, e.y - p.y);
        if (dist(p.x, p.y, e.x, e.y) > 10.0 && eng.has_clear_shot(p.x, p.y, e.x, e.y)) {
            a.move_x = to_e.x;
            a.move_y = to_e.y;
        } else {
            double sign = ((my_pid + eng.tick / 16) & 1) ? 1.0 : -1.0;
            double sx = -to_e.y * sign, sy = to_e.x * sign;
            if (eng.circle_hits_wall(p.x + sx * 1.5, p.y + sy * 1.5, r.player_radius)) {
                sx = -sx;
                sy = -sy;
            }
            a.move_x = sx;
            a.move_y = sy;
        }
    } else if (under_arrow && p.carrying_battery < 0 && p.pull_ticks <= 0) {
        a.move_x = dodge.x;
        a.move_y = dodge.y;
        if (p.bow_charge == 0 && p.dash_cd == 0 && p.stamina >= 46.0 && !a.melee) a.dash = true;
    } else if (std::hypot(fire_escape.x, fire_escape.y) > 0.1) {
        a.move_x = fire_escape.x;
        a.move_y = fire_escape.y;
    } else if (!force_still && dist(p.x, p.y, goal.x, goal.y) > 0.7) {
        Vec2 mv = step_clear(eng, nav, p, goal.x, goal.y);
        a.move_x = mv.x;
        a.move_y = mv.y;
        if (best_enemy < 0 && !a.throw_battery) {
            a.aim_x = mv.x;
            a.aim_y = mv.y;
        }
    }

    if (p.carrying_battery >= 0 && a.move_x == 0.0 && a.move_y == 0.0 &&
        dist(p.x, p.y, goal.x, goal.y) > 0.7) {
        Vec2 mv = step_clear(eng, nav, p, goal.x, goal.y);
        a.move_x = mv.x;
        a.move_y = mv.y;
    }

    board.set(claim_bid >= 0 ? static_cast<uint32_t>(claim_bid + 1) << 4 : 0u);
    return a;
}

}  // namespace contestant
