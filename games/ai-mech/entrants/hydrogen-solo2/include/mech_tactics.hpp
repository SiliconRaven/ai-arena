#pragma once
#include "mech_nav.hpp"
#include "mech_state.hpp"
#include <cmath>
#include <limits>
#include <vector>

namespace mech_ai {

struct BotContext {
  NavGraph nav;
};

struct DangerEval {
  double total_risk = 0.0;
  bool urgent_shield = false;
  Vec2 shield_threat_dir{1.0, 0.0};
  double shield_threat_value = 0.0;
};

inline Vec2 predict_mech_pos(const GameState &st, const Mech &m, int ticks) {
  if (ticks <= 0 || m.out) return m.pos;
  Vec2 p = m.pos;
  Vec2 v = m.vel;
  double speed = m.move_speed;
  for (int t = 1; t <= ticks; ++t) {
    if (m.stagger >= t) {
      continue; // staggered: zero move
    }
    if (m.pull_ticks >= t && m.pulled_by >= 0 && !st.mechs[m.pulled_by].out) {
      Vec2 diff = st.mechs[m.pulled_by].pos - p;
      double ps = st.mechs[m.pulled_by].module.pull_speed;
      Vec2 step = diff.norm2() <= ps * ps ? diff : safe_unit(diff) * ps;
      p = sim_move(p, step, m.radius, st.half_arena, st.cover, {});
      continue;
    }
    if (m.melee_windup >= t && m.melee.lunge_speed > 0.0) {
      Vec2 step = m.aim * m.melee.lunge_speed;
      p = sim_move(p, step, m.radius, st.half_arena, st.cover, {});
      continue;
    }
    Vec2 step = v;
    if (t > 3 && m.dash < t) {
      // Damp velocity prediction slightly over longer horizons unless dashing
      double vmag = v.norm();
      double cap = speed * (m.slow >= t ? m.module.speed_mult : 1.0) * (m.windup >= t ? m.charge_move : 1.0);
      if (vmag > cap) step = safe_unit(v) * cap;
      step = step * 0.68;
    }
    p = sim_move(p, step, m.radius, st.half_arena, st.cover, {});
  }
  return p;
}

inline Vec2 solve_lead_aim(const GameState &st, Vec2 shooter_pos, const Mech &target,
                           double proj_speed, int windup, double proj_radius,
                           bool fallback_if_blocked = true) {
  double t_est = windup + (target.pos - shooter_pos).norm() / std::max(0.1, proj_speed);
  Vec2 pred = target.pos;
  for (int iter = 0; iter < 3; ++iter) {
    int ticks = std::clamp(int(std::round(t_est)), windup, 30);
    pred = predict_mech_pos(st, target, ticks);
    // If straight line to pred is blocked by cover, optionally fall back toward current pos
    if (cover_blocks(st.cover, shooter_pos, pred, proj_radius)) {
      if (!fallback_if_blocked) return pred;
      pred = target.pos;
      break;
    }
    t_est = windup + (pred - shooter_pos).norm() / std::max(0.1, proj_speed);
  }
  return pred;
}

inline bool target_has_front_shield(const Mech &target, Vec2 attacker_pos, int ticks_until_hit) {
  if (target.shield <= ticks_until_hit) return false;
  Vec2 offset = attacker_pos - target.pos;
  if (offset.norm2() < 1e-12) return false;
  return safe_unit(offset).dot(target.aim) >= target.module.arc_cos - 0.02;
}

inline DangerEval evaluate_trajectory_danger(const GameState &st, const Mech &me,
                                             const std::vector<Vec2> &path3,
                                             bool assume_shield, Vec2 shield_aim) {
  DangerEval eval;
  auto add_shield_threat = [&](Vec2 from_pos, double val) {
    if (val > eval.shield_threat_value) {
      eval.shield_threat_value = val;
      eval.shield_threat_dir = safe_unit(from_pos - path3[0], {1.0, 0.0});
    }
  };

  auto is_shielded_at = [&](int t, Vec2 threat_pos) -> bool {
    bool up = (me.shield >= t) || (assume_shield && t <= me.module.duration);
    if (!up) return false;
    Vec2 dir_aim = (me.shield >= t) ? me.aim : shield_aim;
    Vec2 pos_t = path3[std::min(t, int(path3.size()) - 1)];
    Vec2 off = threat_pos - pos_t;
    if (off.norm2() < 1e-12) return false;
    double d = off.norm();
    return safe_unit(off).dot(dir_aim) >= me.module.arc_cos && d >= 0.1;
  };

  // 1. In-flight enemy shots
  double close_sg_dmg[4] = {0, 0, 0, 0};
  Vec2 close_sg_pos[4];
  double close_rep_dmg = 0.0;
  Vec2 close_rep_pos = path3[0];
  for (const ShotInfo &s : st.shots) {
    if (s.team == me.team || s.kind == "slowfield") continue;
    Vec2 sp = s.pos;
    Vec2 sv = s.vel;
    int max_t = std::min(s.ttl, 10);
    for (int t = 1; t <= max_t; ++t) {
      if (s.kind == "missile") {
        // Approximate steering toward nearest enemy in front
        double best_d2 = st.mechs[s.owner].module.lock_range;
        best_d2 *= best_d2;
        const Mech *lock_t = nullptr;
        for (int i = 0; i < 4; ++i) {
          if (st.mechs[i].out || st.mechs[i].team == s.team) continue;
          Vec2 p_i = (i == me.seat) ? path3[std::min(t, int(path3.size()) - 1)] : st.mechs[i].pos;
          Vec2 off = p_i - sp;
          double d2 = off.norm2();
          if (d2 < best_d2 && off.dot(sv) > 0.0) { best_d2 = d2; lock_t = &st.mechs[i]; }
        }
        if (lock_t) {
          Vec2 p_i = (lock_t->seat == me.seat) ? path3[std::min(t, int(path3.size()) - 1)] : lock_t->pos;
          double steer = st.mechs[s.owner].module.steer;
          Vec2 heading = safe_unit(sv) * (1.0 - steer) + safe_unit(p_i - sp) * steer;
          sv = safe_unit(heading) * st.mechs[s.owner].module.speed;
        }
      }
      if (first_cover_t(st.cover, sp, sv, s.radius) <= 1.0) break;
      Vec2 my_p = path3[std::min(t, int(path3.size()) - 1)];
      double hit_r = me.radius + s.radius;
      double d_seg = dist_to_segment(my_p, sp, sp + sv);
      if (d_seg <= hit_r + 0.18) {
        if (!is_shielded_at(t, sp)) {
          double w = (s.kind == "hook") ? 110.0 : (s.damage + s.impact * 0.7);
          if (d_seg <= hit_r + 0.03) {
            eval.total_risk += w * 1.4;
            if (t <= 4 && (s.kind == "cannon" || s.kind == "hook" || s.kind == "missile")) {
              eval.urgent_shield = true;
              add_shield_threat(sp, w);
            } else if (t <= 5 && s.kind == "hook") {
              eval.urgent_shield = true;
              add_shield_threat(sp, w);
            } else if (t <= 4 && s.kind == "shotgun") {
              close_sg_dmg[s.owner] += w;
              close_sg_pos[s.owner] = sp;
            } else if (t <= 6 && s.kind == "repeater") {
              close_rep_dmg += w;
              close_rep_pos = sp;
            }
          } else {
            eval.total_risk += w * 0.45 * (1.0 - (d_seg - hit_r) / 0.18);
          }
        }
      }
      sp = sp + sv;
      if (std::abs(sp.x) > st.half_arena.x || std::abs(sp.y) > st.half_arena.y) break;
    }
  }
  for (int i = 0; i < 4; ++i) {
    if (close_sg_dmg[i] >= 18.0) {
      eval.urgent_shield = true;
      add_shield_threat(close_sg_pos[i], close_sg_dmg[i]);
    }
  }
  bool enemy_hook_ready = false;
  for (int i = 0; i < 4; ++i) {
    if (!st.mechs[i].out && st.mechs[i].team != me.team && st.mechs[i].module.name == "hook" && st.mechs[i].module_cd <= 12) {
      enemy_hook_ready = true;
    }
  }
  if (!enemy_hook_ready &&
      ((close_rep_dmg >= 28.0 && (me.energy >= 42.0 || me.eff_hp() < 260.0)) ||
       (close_rep_dmg >= 16.0 && me.eff_hp() < 180.0 && me.energy >= 28.0))) {
    eval.urgent_shield = true;
    add_shield_threat(close_rep_pos, close_rep_dmg + 12.0);
  }

  // 2. Winding-up enemy lasers, cannons, and melees
  for (int i = 0; i < 4; ++i) {
    const Mech &e = st.mechs[i];
    if (e.out || e.team == me.team) continue;

    if (e.windup > 0) {
      int tf = e.windup;
      Vec2 ep = predict_mech_pos(st, e, tf);
      if (e.weapon.name == "laser") {
        Vec2 beam_end = ep + e.aim * e.weapon.range;
        double ct = first_cover_t(st.cover, ep, beam_end - ep, e.weapon.radius);
        Vec2 actual_end = ep + (beam_end - ep) * std::min(1.0, ct);
        Vec2 my_p = path3[std::min(tf, int(path3.size()) - 1)];
        double d = dist_to_segment(my_p, ep, actual_end);
        double hit_r = me.radius + e.weapon.radius;
        if (d <= hit_r + 0.20) {
          if (!is_shielded_at(tf, ep)) {
            eval.total_risk += (d <= hit_r + 0.04) ? 52.0 : 18.0;
            if (tf == 1 && d <= hit_r + 0.08) {
              eval.urgent_shield = true;
              add_shield_threat(ep, 42.0);
            }
          }
        }
      } else if (e.weapon.name == "cannon") {
        Vec2 ray_end = ep + e.aim * 28.0;
        double ct = first_cover_t(st.cover, ep, ray_end - ep, e.weapon.radius);
        Vec2 actual_end = ep + (ray_end - ep) * std::min(1.0, ct);
        double t_along = 0.0;
        Vec2 my_p = path3[std::min(tf + 2, int(path3.size()) - 1)];
        double d = dist_to_segment(my_p, ep, actual_end, &t_along);
        double hit_r = me.radius + e.weapon.radius;
        if (d <= hit_r + 0.30) {
          double dist_hit = t_along * (actual_end - ep).norm();
          int t_arr = tf + int(std::ceil(dist_hit / e.weapon.speed));
          Vec2 my_p_arr = path3[std::min(t_arr, int(path3.size()) - 1)];
          double d_arr = dist_to_segment(my_p_arr, ep, actual_end);
          if (d_arr <= hit_r + 0.25 && !is_shielded_at(t_arr, ep)) {
            eval.total_risk += (d_arr <= hit_r + 0.05) ? 75.0 : 28.0;
            if (tf <= 2 && t_arr <= 5 && d_arr <= hit_r + 0.08) {
              eval.urgent_shield = true;
              add_shield_threat(ep, 65.0);
            }
          }
        }
      }
    }

    if (e.melee_windup > 0) {
      int tm = e.melee_windup;
      Vec2 ep = predict_mech_pos(st, e, tm);
      Vec2 my_p = path3[std::min(tm, int(path3.size()) - 1)];
      Vec2 off = my_p - ep;
      double dist = off.norm();
      bool in_cone = (dist < 1e-6) || (safe_unit(off).dot(e.aim) >= e.melee.arc_cos - 0.06);
      if (dist <= e.melee.range + 0.30 && in_cone && !cover_blocks(st.cover, ep, my_p)) {
        bool blocked = !e.melee.pierce_shield && is_shielded_at(tm, ep);
        if (!blocked) {
          double threat = e.melee.damage * (me.stagger > 0 ? e.melee.stagger_mult : 1.0) + e.melee.impact * 0.8;
          if (dist <= e.melee.range + 0.05) {
            eval.total_risk += threat * 1.25;
            if (tm <= 3 && !e.melee.pierce_shield && threat >= 30.0) {
              eval.urgent_shield = true;
              add_shield_threat(ep, threat);
            }
          } else {
            eval.total_risk += threat * 0.4;
          }
        }
      }
    }

    // Threat aura from close non-CD enemies (especially shotgun / pulseblade / pilebunker)
    if (e.stagger == 0) {
      double d3 = (path3.back() - e.pos).norm();
      bool clear_e = !cover_blocks(st.cover, e.pos, path3.back());
      if (clear_e && e.melee.name == "pilebunker" && e.melee_cd <= 8 && d3 < 3.8 &&
          me.weapon.name != "shotgun" && e.eff_hp() > 45.0) {
        eval.total_risk += 32.0 * (1.0 - d3 / 3.8);
      } else if (clear_e && e.melee_cd <= 4 && d3 < e.melee.range + 1.2) {
        eval.total_risk += 14.0 * (1.0 - d3 / (e.melee.range + 1.2));
      }
      if (clear_e && e.weapon.name == "shotgun" && e.weapon_cd <= 10 && d3 < 6.6 &&
          me.weapon.name != "shotgun" && e.eff_hp() > 45.0) {
        eval.total_risk += 24.0 * (1.0 - d3 / 6.6);
      }
    }
  }

  // 3. Slowfields (active and incoming)
  for (const FieldInfo &f : st.fields) {
    if (f.team == me.team) continue;
    double pen = (me.slow == 0) ? 22.0 : 15.0;
    for (size_t t = 1; t < path3.size(); ++t) {
      if ((path3[t] - f.pos).norm() <= f.radius + 0.15) eval.total_risk += pen;
    }
  }
  for (const ShotInfo &s : st.shots) {
    if (s.team == me.team || s.kind != "slowfield") continue;
    if (s.ttl <= 12) {
      double pen = 8.0 + (12 - s.ttl) * 1.6;
      for (size_t t = 1; t < path3.size(); ++t) {
        if ((path3[t] - s.pos).norm() <= s.radius + 0.20) eval.total_risk += pen;
      }
    }
  }

  // 4. Shrinking zone
  for (size_t t = 1; t < path3.size(); ++t) {
    if (std::abs(path3[t].x) > st.zone_future.x - 0.15 ||
        std::abs(path3[t].y) > st.zone_future.y - 0.15) {
      eval.total_risk += 120.0;
    } else if (std::abs(path3[t].x) > st.zone_future.x - 0.45 ||
               std::abs(path3[t].y) > st.zone_future.y - 0.45) {
      eval.total_risk += 18.0;
    }
  }

  return eval;
}

inline int choose_primary_target(const GameState &st) {
  const Mech &me = st.me();
  const Mech &ally = st.ally();
  Vec2 team_mid = ally.out ? me.pos : (me.pos + ally.pos) * 0.5;

  struct Key {
    int stag_prio;
    int no_shield_prio;
    double eff_hp;
    double mid_dist;
    int seat;
    bool operator<(const Key &o) const {
      if (stag_prio != o.stag_prio) return stag_prio < o.stag_prio;
      if (no_shield_prio != o.no_shield_prio) return no_shield_prio < o.no_shield_prio;
      if (std::abs(eff_hp - o.eff_hp) > 1e-6) return eff_hp < o.eff_hp;
      if (std::abs(mid_dist - o.mid_dist) > 1e-6) return mid_dist < o.mid_dist;
      return seat < o.seat;
    }
  };

  int focus = -1;
  Key best_key{9, 9, 1e18, 1e18, 99};
  for (int i = 0; i < 4; ++i) {
    const Mech &e = st.mechs[i];
    if (e.out || e.team == me.team) continue;
    double md = std::round((e.pos - team_mid).norm() / 0.5) * 0.5;
    int nsp = (e.module.name != "shield" && e.shield == 0) ? 0 : 1;
    Key k{e.stagger >= 8 ? 0 : 1, nsp, e.eff_hp(), md, i};
    if (focus < 0 || k < best_key) {
      best_key = k;
      focus = i;
    }
  }
  if (focus < 0) return -1;

  // If ally is already eliminated (1v2 clutch), focus the closest killable/threatening enemy instead of chasing a far kiter!
  if (ally.out) {
    int best_clutch = focus;
    double best_cscore = -1e18;
    for (int i = 0; i < 4; ++i) {
      const Mech &e = st.mechs[i];
      if (e.out || e.team == me.team) continue;
      double d = (e.pos - me.pos).norm();
      double sc = 1800.0 / (e.eff_hp() + 55.0) - 6.0 * d + (e.eff_hp() <= 75.0 ? 35.0 : 0.0) +
                  (e.stagger > 0 ? 120.0 : 0.0) + (!cover_blocks(st.cover, me.pos, e.pos) ? 35.0 : 0.0);
      if (sc > best_cscore) { best_cscore = sc; best_clutch = i; }
    }
    return best_clutch;
  }

  // Self-peel exception agreed with teammate: if focus is far (>10) and other enemy is hugging (<4), peel!
  double d_focus = (st.mechs[focus].pos - me.pos).norm();
  if (d_focus > 10.0) {
    for (int i = 0; i < 4; ++i) {
      const Mech &e = st.mechs[i];
      if (!e.out && e.team != me.team && i != focus && (e.pos - me.pos).norm() < 4.0) {
        return i;
      }
    }
  }
  return focus;
}

inline double desired_combat_range(const Mech &me, const Mech &target) {
  // If melee ready and we can realistically fight up close
  bool good_melee = (me.melee_cd <= 4 && me.energy >= me.melee.energy + 6.0);
  if (me.weapon.name == "shotgun") {
    return good_melee ? 2.1 : 3.8;
  }
  if (me.weapon.name == "cannon") {
    if (target.stagger > 0 && me.melee.name == "pilebunker" && good_melee) return 1.8;
    if (me.weapon_cd <= 5) return 9.0;
    return 11.5;
  }
  if (me.weapon.name == "laser") {
    if (target.stagger > 0 && good_melee && (target.pos - me.pos).norm() < 6.0) return 2.2;
    if (target.weapon.name == "shotgun" || target.melee.name == "pilebunker") return 11.0;
    return 10.5;
  }
  // Repeater
  if (good_melee && (me.melee.name == "pulseblade" || me.melee.name == "lance" || me.melee.name == "baton")) {
    if (target.eff_hp() <= 140.0 || target.shield > 0 || target.weapon.name == "cannon" || target.weapon.name == "laser") {
      return 2.3;
    }
    if ((target.pos - me.pos).norm() < 6.5) return 2.3;
  }
  if (target.weapon.name == "shotgun") return 8.8;
  return 7.5;
}

inline J decide_turn(const GameState &st, BotContext &ctx) {
  const Mech &me = st.me();
  if (me.out) return J::object{};

  std::vector<Vec2> extra_pts;
  for (const PickupInfo &pk : st.pickups) extra_pts.push_back(pk.pos);
  ctx.nav.ensure_built(st.map_name, me.radius, st.half_arena, st.cover, extra_pts);

  int target_seat = choose_primary_target(st);
  if (target_seat < 0) return J::object{};
  const Mech &target = st.mechs[target_seat];
  const Mech &ally = st.ally();

  std::vector<std::pair<Vec2, double>> other_mechs;
  for (int i = 0; i < 4; ++i) {
    if (i != me.seat && !st.mechs[i].out) {
      other_mechs.push_back({st.mechs[i].pos, st.mechs[i].radius});
    }
  }

  // 1. Evaluate Macro Navigation Goal (zone return / pickup / combat range)
  Vec2 macro_goal = target.pos;
  bool must_enter_zone = std::abs(me.pos.x) > st.zone_future.x - me.radius - 0.5 ||
                         std::abs(me.pos.y) > st.zone_future.y - me.radius - 0.5;
  bool hunting_pickup = false;

  if (must_enter_zone) {
    macro_goal = {std::clamp(me.pos.x, -st.zone_future.x + me.radius + 1.2, st.zone_future.x - me.radius - 1.2),
                  std::clamp(me.pos.y, -st.zone_future.y + me.radius + 1.2, st.zone_future.y - me.radius - 1.2)};
  } else {
    double best_pk_score = 0.0;
    Vec2 best_pk_pos = target.pos;
    for (const PickupInfo &pk : st.pickups) {
      if (std::abs(pk.pos.x) > st.zone_future.x - 0.8 || std::abs(pk.pos.y) > st.zone_future.y - 0.8) continue;
      double d_me = (pk.pos - me.pos).norm();
      int eta = int(std::ceil(d_me / std::max(0.08, me.move_speed)));
      if (!pk.ready && (pk.next_tick < 0 || pk.next_tick > st.tick + eta + 6)) continue;

      double val = 0.0;
      if (pk.kind == "repair") {
        double missing = me.max_hp - me.hp;
        if (missing >= 50.0) val = std::min(90.0, missing) * 1.4;
        else if (missing >= 25.0 && d_me < 4.5) val = missing * 0.8;
        if (!ally.out) {
          double r_me = me.hp / std::max(1.0, me.max_hp);
          double r_al = ally.hp / std::max(1.0, ally.max_hp);
          double d_al = (pk.pos - ally.pos).norm();
          if (r_me > r_al + 0.05 || (std::abs(r_me - r_al) <= 0.05 && d_al + 0.25 < d_me)) {
            val = 0.0;
          }
        }
      } else {
        double gain = 70.0 - me.barrier;
        if (gain >= 35.0) val = gain * 1.1;
        if (!ally.out) {
          double d_al = (pk.pos - ally.pos).norm();
          if (me.barrier > ally.barrier + 5.0 || (std::abs(me.barrier - ally.barrier) <= 5.0 && d_al + 0.25 < d_me)) {
            val = 0.0;
          }
        }
      }
      double min_enemy_d = 1e9;
      for (int i = 0; i < 4; ++i) {
        if (!st.mechs[i].out && st.mechs[i].team != me.team) {
          min_enemy_d = std::min(min_enemy_d, (pk.pos - st.mechs[i].pos).norm());
        }
      }
      if (d_me > min_enemy_d + 4.0) val *= 0.2;
      double pk_score = val - d_me * 4.5 - (pk.ready ? 0.0 : std::max(0, pk.next_tick - st.tick) * 1.5);
      if (pk_score > 18.0 && pk_score > best_pk_score) {
        best_pk_score = pk_score;
        best_pk_pos = pk.pos;
        hunting_pickup = true;
      }
    }
    if (hunting_pickup) macro_goal = best_pk_pos;
  }

  Vec2 nav_wp = ctx.nav.next_waypoint(me.pos, macro_goal, st.zone_future);
  Vec2 nav_dir = safe_unit(nav_wp - me.pos, safe_unit(target.pos - me.pos));
  // 1-band ideal range [min, max] so bot orbits freely inside band without freezing at a single radius!
  auto ideal_band = [&](const Mech &m, const Mech &tgt) -> std::pair<double, double> {
    bool good_melee = (m.melee_cd <= 4 && m.energy >= m.melee.energy + 6.0);
    if (m.weapon.name == "shotgun") return good_melee ? std::make_pair(1.4, 2.4) : std::make_pair(2.8, 4.6);
    if (m.weapon.name == "cannon") {
      if (tgt.stagger > 0 && m.melee.name == "pilebunker" && good_melee) return {1.4, 2.0};
      bool enemy_brawler = (tgt.weapon.name == "shotgun" || tgt.melee.name == "pilebunker" || tgt.melee.name == "pulseblade");
      if (m.weapon_cd <= 5) return enemy_brawler ? std::make_pair(6.5, 10.0) : std::make_pair(5.0, 8.8);
      return enemy_brawler ? std::make_pair(7.5, 11.0) : std::make_pair(5.5, 9.5);
    }
    if (m.weapon.name == "laser") {
      if (tgt.eff_hp() <= 16.0 && good_melee && (tgt.pos - m.pos).norm() < 3.4) return {1.5, 2.2};
      if (m.melee.damage >= 30.0 && tgt.stagger > 0 && good_melee && (tgt.pos - m.pos).norm() < 5.5) return {1.5, 2.4};
      bool scary_close = (tgt.weapon.name == "shotgun" || tgt.melee.name == "pilebunker" ||
                          tgt.module.name == "hook" || tgt.melee.name == "pulseblade");
      if (scary_close) return {10.0, 14.5};
      if (tgt.eff_hp() <= 75.0 && m.hp >= 180.0) return {7.5, 11.8};
      return {8.6, 13.5};
    }
    // Repeater + Pulseblade / Lance / Baton
    if (m.melee.name == "pulseblade" || m.melee.name == "lance") {
      bool nearby_sg_pk = false;
      for (int i = 0; i < 4; ++i) {
        const Mech &e = st.mechs[i];
        if (!e.out && e.team != m.team && e.eff_hp() > 45.0 && e.stagger == 0 &&
            (e.weapon.name == "shotgun" || e.melee.name == "pilebunker") &&
            (e.pos - m.pos).norm() < 7.5) {
          nearby_sg_pk = true;
        }
      }
      bool enemy_close_burst = (tgt.weapon.name == "shotgun" || tgt.melee.name == "pilebunker" || nearby_sg_pk);
      bool enemy_pb = (tgt.melee.name == "pulseblade" && tgt.stagger == 0 && tgt.eff_hp() > 45.0 && tgt.melee_cd <= 12);
      if (!enemy_close_burst) {
        if (m.melee_cd <= 5 && m.energy >= m.melee.energy + 10.0) return {1.4, 2.35};
        if (tgt.stagger > 0 || tgt.eff_hp() <= 90.0 || tgt.shield > 0) return {1.8, 3.4};
        if (enemy_pb) return {4.2, 6.6};
        return {2.2, 4.2};
      }
      if (good_melee && (tgt.stagger > 0 || tgt.eff_hp() <= 45.0 || tgt.slow > 0 ||
                         (tgt.weapon.name != "shotgun" && tgt.melee.name != "pilebunker" && tgt.shield > 0))) {
        return {1.4, 2.35};
      }
      return {6.6, 9.4};
    }
    if (good_melee && m.melee.name == "baton" &&
        (tgt.eff_hp() <= 90.0 || tgt.weapon.name == "cannon" || tgt.weapon.name == "laser" || (tgt.pos - m.pos).norm() < 4.5)) {
      return {1.5, 2.4};
    }
    if (tgt.weapon.name == "shotgun") return {7.8, 11.0};
    return {5.0, 8.8};
  };
  auto [ideal_min, ideal_max] = ideal_band(me, target);
  double los_pad = std::max(0.12, me.weapon.radius + 0.05);

  // 2. Determine Candidate Move Directions and Score 1-Turn (3-Tick) Trajectories
  std::vector<Vec2> cand_dirs;
  cand_dirs.push_back({0.0, 0.0});
  cand_dirs.push_back(nav_dir);
  Vec2 to_t = safe_unit(target.pos - me.pos);
  Vec2 r_me = me.pos - target.pos;
  Vec2 orbit_cand = (me.seat % 2 == 0) ? safe_unit({r_me.y, -r_me.x}) : safe_unit({-r_me.y, r_me.x});
  cand_dirs.push_back(to_t);
  cand_dirs.push_back(-to_t);
  cand_dirs.push_back(orbit_cand);
  cand_dirs.push_back((to_t + orbit_cand));
  cand_dirs.push_back((-to_t + orbit_cand));
  for (int k = 0; k < 16; ++k) {
    double ang = k * (2.0 * 3.14159265358979323846 / 16.0);
    cand_dirs.push_back({std::cos(ang), std::sin(ang)});
  }
  // Add perpendiculars to incoming fast threats
  for (const ShotInfo &s : st.shots) {
    if (s.team != me.team && (s.kind == "cannon" || s.kind == "hook" || s.kind == "missile")) {
      Vec2 p = safe_unit(s.vel.perp());
      cand_dirs.push_back(p);
      cand_dirs.push_back(-p);
    }
  }
  for (int i = 0; i < 4; ++i) {
    if (!st.mechs[i].out && st.mechs[i].team != me.team && (st.mechs[i].windup > 0 || st.mechs[i].melee_windup > 0)) {
      Vec2 p = st.mechs[i].aim.perp();
      cand_dirs.push_back(p);
      cand_dirs.push_back(-p);
    }
  }

  auto sim_3ticks = [&](Vec2 mv_dir, bool use_boost) -> std::vector<Vec2> {
    std::vector<Vec2> pts;
    pts.push_back(me.pos);
    Vec2 p = me.pos;
    Vec2 norm_mv = engine_dir(mv_dir, true);
    int dash_rem = use_boost ? me.booster.duration : me.dash;
    int slow_rem = me.slow;
    for (int t = 1; t <= 3; ++t) {
      if (me.stagger >= t) {
        pts.push_back(p);
        continue;
      }
      if (me.pull_ticks >= t && me.pulled_by >= 0 && !st.mechs[me.pulled_by].out) {
        Vec2 diff = st.mechs[me.pulled_by].pos - p;
        double ps = st.mechs[me.pulled_by].module.pull_speed;
        Vec2 step = diff.norm2() <= ps * ps ? diff : safe_unit(diff) * ps;
        p = sim_move(p, step, me.radius, st.half_arena, st.cover, other_mechs);
        pts.push_back(p);
        continue;
      }
      if (me.melee_windup >= t && me.melee.lunge_speed > 0.0) {
        p = sim_move(p, me.aim * me.melee.lunge_speed, me.radius, st.half_arena, st.cover, other_mechs);
        pts.push_back(p);
        continue;
      }
      Vec2 desired = norm_mv * me.move_speed;
      if (slow_rem > 0) {
        desired = desired * me.module.speed_mult;
        --slow_rem;
      }
      if (me.windup >= t) desired = desired * me.charge_move;
      if (dash_rem > 0) {
        Vec2 dd = (norm_mv.norm2() < 1e-12) ? me.aim : engine_dir(norm_mv, false);
        desired = dd * me.booster.speed;
        --dash_rem;
      }
      p = sim_move(p, desired, me.radius, st.half_arena, st.cover, other_mechs);
      pts.push_back(p);
    }
    return pts;
  };

  bool can_boost = (me.boost_cd <= 1 && me.energy >= me.booster.energy && me.stagger == 0 && me.pull_ticks == 0 &&
                    me.windup == 0 && !(me.melee_windup > 0 && me.melee.lunge_speed > 0.0));

  double best_move_score = -1e18;
  Vec2 best_move = {0.0, 0.0};
  bool best_boost = false;
  DangerEval best_no_boost_danger;
  std::vector<Vec2> best_path3 = sim_3ticks({0.0, 0.0}, false);

  // If currently in melee_windup (not lance), heavily reward tracking the target!
  Vec2 target_at_3 = predict_mech_pos(st, target, 3);
  bool weapon_soon = (me.weapon_cd <= 4);
  bool on_long_cd = (me.weapon_cd >= 7 && (me.melee_cd >= 7 || (target.pos - me.pos).norm() > 6.5));

  auto score_candidate = [&](Vec2 mv, bool use_boost, DangerEval &out_danger, std::vector<Vec2> &out_path3) -> double {
    out_path3 = sim_3ticks(mv, use_boost);
    Vec2 p3 = out_path3.back();
    out_danger = evaluate_trajectory_danger(st, me, out_path3, false, me.aim);

    double s = -out_danger.total_risk * 2.2;
    if (me.windup == 1 && me.weapon.name == "laser") {
      double d_tgt = std::max(0.5, (target.pos - out_path3[1]).norm());
      if (cover_blocks(st.cover, out_path3[1], out_path3[1] + me.aim * d_tgt, me.weapon.radius + 0.01)) {
        s -= 140.0;
      }
    }

    if (me.melee_windup > 0 && me.melee.lunge_speed == 0.0) {
      // Stay within melee range & cone of target
      Vec2 t_swing = predict_mech_pos(st, target, me.melee_windup);
      double d = (t_swing - p3).norm();
      double dot_aim = safe_unit(t_swing - p3).dot(me.aim);
      s -= std::abs(d - me.melee.range * 0.6) * 28.0;
      if (d <= me.melee.range - 0.1) s += 80.0;
      if (dot_aim >= me.melee.arc_cos + 0.05) s += 60.0;
      else s -= (me.melee.arc_cos + 0.05 - dot_aim) * 200.0;
    } else if (must_enter_zone || hunting_pickup) {
      double d_wp = (nav_wp - p3).norm();
      s -= d_wp * 32.0;
      if (must_enter_zone) {
        double out_pen = std::max(0.0, std::abs(p3.x) - (st.zone_future.x - me.radius - 0.5)) +
                         std::max(0.0, std::abs(p3.y) - (st.zone_future.y - me.radius - 0.5));
        s -= out_pen * 180.0;
      }
    } else {
      double d_t = (target_at_3 - p3).norm();
      bool has_los = !cover_blocks(st.cover, p3, target_at_3, los_pad);
      bool body_clear = !cover_blocks(st.cover, p3, target_at_3, me.radius * 0.90);
      bool need_nav_around = !has_los || (d_t > ideal_max + 0.35 && !body_clear);
      double range_err = 0.0;
      if (d_t < ideal_min) range_err = ideal_min - d_t;
      else if (d_t > ideal_max) range_err = d_t - ideal_max;

      bool want_peek_cover = (me.module.name != "shield" && me.weapon.name == "laser" && me.weapon_cd >= 5 &&
                              me.hp < me.max_hp * 0.85 && target.eff_hp() > 90.0 && d_t >= 7.0 && !ally.out && st.tick < 620) ||
                             (on_long_cd && me.shield == 0 && me.hp < me.max_hp * 0.55 &&
                              target.eff_hp() > 140.0 && d_t >= 5.5 && !ally.out && st.tick < 620);
      if (!need_nav_around) {
        s -= range_err * 15.0;
        if (weapon_soon) s += 55.0;
        if (want_peek_cover) {
          for (int i = 0; i < 4; ++i) {
            const Mech &e = st.mechs[i];
            if (!e.out && e.team != me.team && e.weapon_cd <= 5 &&
                (e.weapon.name == "laser" || e.weapon.name == "cannon" ||
                 (e.weapon.name == "repeater" && e.weapon_cd <= 3)) &&
                !cover_blocks(st.cover, e.pos, p3)) {
              s -= (me.weapon.name == "laser" ? 7.5 : 6.0);
            }
          }
        }
      } else {
        // Use visibility graph waypoint to get cleanly around cover walls without oscillating on razor corners!
        double d_wp = (nav_wp - p3).norm();
        s -= d_wp * 24.0;
        if (has_los && weapon_soon) s += 30.0;
        if (!want_peek_cover) s -= range_err * 4.0;
      }

      // Light + laser kiter: strongly repel dangerous melee/shotgun proximity!
      if (me.weapon.name == "laser" && me.melee.damage < 25.0 && target.eff_hp() > 28.0) {
        for (int i = 0; i < 4; ++i) {
          const Mech &e = st.mechs[i];
          if (e.out || e.team == me.team) continue;
          double de = (p3 - e.pos).norm();
          double keepout = (e.melee.range >= 2.2 || e.weapon.name == "shotgun") ? 6.4 : 5.0;
          if (de < keepout) s -= (keepout - de) * 22.0;
        }
      }

      // Coordinated orbit & crossfire: seat 0 orbits clockwise, seat 1 orbits counter-clockwise
      // Suppress orbit pull when navigating around an obstacle wall so it never pins us back behind cover!
      double lim_x = std::min(st.half_arena.x, st.zone_future.x) - me.radius;
      double lim_y = std::min(st.half_arena.y, st.zone_future.y) - me.radius;
      double mx = std::max(0.0, 2.2 - (lim_x - std::abs(p3.x)));
      double my = std::max(0.0, 2.2 - (lim_y - std::abs(p3.y)));
      bool kiter_role = (me.weapon.name == "laser" || me.weapon.name == "cannon");
      if (kiter_role && (mx > 0.0 || my > 0.0)) {
        s -= (mx * mx + my * my) * 2.5;
      }
      Vec2 r_old = me.pos - target_at_3;
      Vec2 cw_dir = safe_unit({r_old.y, -r_old.x});
      Vec2 ccw_dir = safe_unit({-r_old.y, r_old.x});
      Vec2 orbit_dir = (me.seat % 2 == 0) ? cw_dir : ccw_dir;
      if (ally.out || (kiter_role && mx > 1.2 && my > 1.2)) {
        Vec2 to_center = safe_unit(-me.pos, {0.0, 0.0});
        orbit_dir = (ccw_dir.dot(to_center) >= cw_dir.dot(to_center)) ? ccw_dir : cw_dir;
      }
      double orbit_w = need_nav_around ? (orbit_dir.dot(nav_dir) > 0.0 ? 5.0 : 0.0) : 14.0;
      s += (p3 - me.pos).dot(orbit_dir) * orbit_w;
      if (!ally.out) {
        double d_ally = (p3 - ally.pos).norm();
        if (d_ally < 2.2) s -= (2.2 - d_ally) * 18.0;
        Vec2 u_me = safe_unit(p3 - target_at_3);
        Vec2 u_ally = safe_unit(ally.pos - target_at_3);
        s += std::abs(u_me.cross(u_ally)) * 9.0;
      }
    }

    // Penalize getting pinned with near-zero actual displacement into walls/cover, plus small preference against freezing still
    double actual_moved = (p3 - me.pos).norm();
    if (me.windup == 0 && me.melee_windup == 0 && me.stagger == 0 && me.pull_ticks == 0) {
      if (actual_moved < 0.04) s -= 8.0;
      else if (mv.norm2() < 1e-12) s -= 2.5;
    }
    if (use_boost) {
      // Preserve reserve, EXCEPT allow high-value danger dodges (hook/cannon/laser/zone) or heavy pulseblade gap-close!
      double risk_saved = best_no_boost_danger.total_risk - out_danger.total_risk;
      double pen = (me.energy < 38.0 ? 38.0 : 24.0);
      if (risk_saved >= 28.0) pen = 8.0;
      double d_before = (target_at_3 - me.pos).norm();
      double d_after = (target_at_3 - p3).norm();
      if (me.melee.name == "pulseblade" && me.melee_cd <= 4 &&
          me.energy >= me.booster.energy + me.melee.energy + 6.0 &&
          d_before >= 2.6 && d_before <= 6.2 && d_before - d_after >= 0.85) {
        pen = std::min(pen, 11.0);
      }
      s -= pen;
    }
    return s;
  };

  for (const Vec2 &dir : cand_dirs) {
    DangerEval d0;
    std::vector<Vec2> p0;
    double sc0 = score_candidate(dir, false, d0, p0);
    if (sc0 > best_move_score) {
      best_move_score = sc0;
      best_move = dir;
      best_boost = false;
      best_no_boost_danger = d0;
      best_path3 = p0;
    }
  }
  if (can_boost) {
    // Allow boost early game for map tempo or when high payoff
    double boost_bias = (st.tick < 24 && (target.pos - me.pos).norm() > 16.0) ? 26.0 : 0.0;
    for (const Vec2 &dir : cand_dirs) {
      if (dir.norm2() < 1e-12) continue;
      DangerEval d1;
      std::vector<Vec2> p1;
      double sc1 = score_candidate(dir, true, d1, p1) + boost_bias;
      if (sc1 > best_move_score) {
        best_move_score = sc1;
        best_move = dir;
        best_boost = true;
        best_path3 = p1;
      }
    }
  }

  // 3. Action Selection: Shield -> Melee -> Module -> Ranged Fire
  bool act_fire = false;
  bool act_melee = false;
  bool act_activate = false;
  Vec2 act_aim = safe_unit(target.pos - me.pos);
  bool has_target_pt = false;
  Vec2 act_target_pt = {0.0, 0.0};

  // Re-evaluate danger on chosen path3
  DangerEval chosen_danger = evaluate_trajectory_danger(st, me, best_path3, false, me.aim);

  bool can_act_weapon_melee = (me.stagger == 0 && me.windup == 0 && me.melee_windup == 0);
  bool can_module = (me.stagger == 0 && me.module.name != "none" && me.module_cd <= 1);

  // 3a. Reactive Shield Check
  if (can_module && me.module.name == "shield" && me.shield <= 1 && me.energy >= me.module.energy) {
    if (chosen_danger.urgent_shield && chosen_danger.shield_threat_value >= 25.0) {
      act_activate = true;
      act_aim = chosen_danger.shield_threat_dir;
      // Don't let melee or boost starve shield energy!
      if (best_boost && me.energy - me.booster.energy < me.module.energy) best_boost = false;
      return J{{"move", J::array{best_move.x, best_move.y}},
               {"aim", J::array{act_aim.x, act_aim.y}},
               {"fire", false},
               {"melee", false},
               {"activate", true},
               {"boost", best_boost}};
    }
    // Check if ally is low HP and we can shield-bodyblock nearby
    if (!ally.out && ally.eff_hp() < 160.0 && (ally.pos - me.pos).norm() < 3.5) {
      for (int i = 0; i < 4; ++i) {
        const Mech &e = st.mechs[i];
        if (!e.out && e.team != me.team && e.windup == 1 && (e.weapon.name == "laser" || e.weapon.name == "cannon")) {
          if (dist_to_segment(me.pos, e.pos, e.pos + e.aim * 20.0) <= me.module.range + 0.3) {
            act_activate = true;
            act_aim = safe_unit(e.pos - me.pos);
            return J{{"move", J::array{best_move.x, best_move.y}},
                     {"aim", J::array{act_aim.x, act_aim.y}},
                     {"fire", false},
                     {"melee", false},
                     {"activate", true},
                     {"boost", false}};
          }
        }
      }
    }
  }

  double energy_rem = me.energy;

  // 3b. Melee Check (prioritize high-value melee hits; note melee + boost combo!)
  // Defer low-damage baton whenever cannon/laser is ready unless baton secures an immediate kill!
  bool defer_baton = (me.melee.name == "baton" && (me.weapon.name == "cannon" || me.weapon.name == "laser") &&
                      me.weapon_cd <= 1 && me.energy >= me.weapon.energy && target.eff_hp() > 12.0 &&
                      !target_has_front_shield(target, me.pos, me.weapon.windup + 1));
  if (can_act_weapon_melee && me.melee_cd <= 1 && energy_rem >= me.melee.energy && !defer_baton) {
    int best_m_seat = -1;
    double best_m_val = -1e9;
    Vec2 best_m_aim = act_aim;
    bool best_m_boost = false;
    Vec2 best_m_move = best_move;

    for (int i = 0; i < 4; ++i) {
      const Mech &e = st.mechs[i];
      if (e.out || e.team == me.team) continue;

      int wu = me.melee.windup;
      Vec2 ep_w = predict_mech_pos(st, e, wu);

      if (me.melee.name == "lance") {
        // Simulate 6-tick lunge along direction toward ep_w
        Vec2 aim_try = safe_unit(ep_w - me.pos);
        Vec2 lp = me.pos;
        for (int t = 1; t <= wu; ++t) {
          lp = sim_move(lp, aim_try * me.melee.lunge_speed, me.radius, st.half_arena, st.cover, other_mechs);
        }
        double d_end = (ep_w - lp).norm();
        bool in_zone = std::abs(lp.x) <= st.zone_future.x - 0.1 && std::abs(lp.y) <= st.zone_future.y - 0.1;
        if (in_zone && d_end <= me.melee.range - 0.15 && safe_unit(ep_w - lp).dot(aim_try) >= me.melee.arc_cos + 0.01 &&
            !cover_blocks(st.cover, lp, ep_w) && !target_has_front_shield(e, lp, wu)) {
          double val = me.melee.damage * (e.stagger > wu + 1 ? me.melee.stagger_mult : 1.0);
          if (val > best_m_val) {
            best_m_val = val;
            best_m_seat = i;
            best_m_aim = aim_try;
            best_m_boost = false;
          }
        }
      } else {
        // Test without boost, and with boost toward ep_w
        for (int try_b = 0; try_b <= 1; ++try_b) {
          if (try_b == 1 && (!can_boost || energy_rem < me.melee.energy + me.booster.energy)) continue;
          Vec2 mv_try = try_b ? safe_unit(ep_w - me.pos) : best_move;
          Vec2 mp = me.pos;
          int d_rem = try_b ? me.booster.duration : me.dash;
          int s_rem = me.slow;
          for (int t = 1; t <= wu; ++t) {
            Vec2 step = engine_dir(mv_try, true) * me.move_speed;
            if (s_rem > 0) { step = step * me.module.speed_mult; --s_rem; }
            if (d_rem > 0) { step = engine_dir(mv_try, false) * me.booster.speed; --d_rem; }
            mp = sim_move(mp, step, me.radius, st.half_arena, st.cover, other_mechs);
          }
          double d_end = (ep_w - mp).norm();
          bool e_controlled = (e.stagger > 0 || e.slow > 0 || e.pull_ticks > 0 || e.windup > 0 || e.melee_windup > 0);
          bool e_dash_ready = (e.boost_cd <= 2 && e.energy >= e.booster.energy && !e_controlled);
          bool e_retreating_fast = (!e_controlled && e.move_speed > me.move_speed + 0.03 &&
                                    (e.pos - mp).dot(e.vel) > 0.04 && e.shield <= 2 && e.eff_hp() > 40.0);
          double req_range = me.melee.range - 0.12;
          if (wu >= 5 && !e_controlled && e.shield == 0) {
            req_range = me.melee.range - (e_retreating_fast ? (e_dash_ready ? 0.62 : 0.45) : (e_dash_ready ? 0.40 : 0.22));
          }
          if (d_end <= req_range && !cover_blocks(st.cover, mp, ep_w)) {
            if (!me.melee.pierce_shield && target_has_front_shield(e, mp, wu)) continue;
            bool shield_tight = (me.module.name == "shield" && me.module_cd <= 12 &&
                                 energy_rem - me.melee.energy - (try_b ? me.booster.energy : 0.0) < 16.0);
            if (try_b == 1 && shield_tight && (e_dash_ready || d_end > me.melee.range - 0.50) && e.eff_hp() > 45.0) {
              continue;
            }
            if (try_b == 1 && wu >= 5 && e_dash_ready && d_end > me.melee.range - 0.55 && e.shield == 0 && e.eff_hp() > 40.0) {
              continue;
            }
            if (me.melee.name == "pilebunker") {
              // Pilebunker: guaranteed hit if staggered >= wu+2, or close enough that target can't easily walk out
              if (e.stagger > 0 && e.stagger < wu + 2) continue;
              if (e.stagger == 0 && d_end > me.melee.range - 0.35 && e.slow == 0 && e.pull_ticks == 0 && e.windup == 0) continue;
            }
            double val = me.melee.damage * (e.stagger >= wu + 2 ? me.melee.stagger_mult : 1.0);
            if (e.eff_hp() <= val) val += 150.0;
            if (me.melee.pierce_shield && e.shield > wu) val += 55.0;
            if (e.stagger == 0 && e.stagger_immune <= wu && e.strain + me.melee.impact >= e.stability) val += 50.0;
            if (try_b == 1) val -= (me.melee.name == "pulseblade" ? 10.0 : 18.0);
            if (val > best_m_val) {
              best_m_val = val;
              best_m_seat = i;
              best_m_aim = safe_unit(ep_w - mp, safe_unit(e.pos - me.pos));
              best_m_boost = (try_b == 1);
              if (try_b == 1) best_m_move = mv_try;
            }
          }
        }
      }
    }

    if (best_m_seat >= 0) {
      act_melee = true;
      act_aim = best_m_aim;
      best_boost = best_m_boost;
      if (best_m_boost) best_move = best_m_move;
      energy_rem -= me.melee.energy;
      if (best_boost) energy_rem -= me.booster.energy;
    }
  }

  // Reserve energy for shield if we have shield module and could need it soon
  double shield_reserve = (me.module.name == "shield" && me.module_cd <= 4) ? me.module.energy * 0.6 : 0.0;

  // 3c. Module Offensive/Control Check (hook / missile / slowfield)
  if (can_module && me.module.name != "shield") {
    if (me.module.name == "slowfield" && energy_rem >= me.module.energy) {
      // Throw slowfield over cover at best enemy cluster, intercept point, or self-peel
      std::vector<Vec2> sf_cands;
      Vec2 e_preds[4];
      int ft = me.module.flight_ticks;
      for (int i = 0; i < 4; ++i) {
        const Mech &e = st.mechs[i];
        if (e.out || e.team == me.team) continue;
        e_preds[i] = predict_mech_pos(st, e, std::max(8, ft - 2));
        sf_cands.push_back(e_preds[i]);
        // Lead intercept slightly toward ally heavy or away from self
        if ((e.pos - me.pos).norm() < 5.8) {
          sf_cands.push_back((e_preds[i] + me.pos) * 0.5);
        }
      }
      // Midpoint candidate when both enemies are close together
      int e_idxs[2] = {-1, -1}, ec = 0;
      for (int i = 0; i < 4; ++i) {
        if (!st.mechs[i].out && st.mechs[i].team != me.team && ec < 2) e_idxs[ec++] = i;
      }
      if (ec == 2 && (e_preds[e_idxs[0]] - e_preds[e_idxs[1]]).norm() <= 5.2) {
        sf_cands.push_back((e_preds[e_idxs[0]] + e_preds[e_idxs[1]]) * 0.5);
      }

      Vec2 best_sf = {0.0, 0.0};
      double best_sf_score = -1e9;
      for (Vec2 pred : sf_cands) {
        Vec2 diff = pred - me.pos;
        if (diff.norm() > me.module.range) {
          pred = me.pos + safe_unit(diff) * (me.module.range - 0.1);
        }
        pred.x = std::clamp(pred.x, -st.half_arena.x + 0.1, st.half_arena.x - 0.1);
        pred.y = std::clamp(pred.y, -st.half_arena.y + 0.1, st.half_arena.y - 0.1);

        double sc = 0.0;
        // Fields don't stack: avoid throwing on top of an active friendly field
        for (const FieldInfo &f : st.fields) {
          if (f.team == me.team && f.ttl >= 25 && (f.pos - pred).norm() < f.radius * 0.85) {
            sc -= 36.0;
          }
        }
        for (int j = 0; j < 4; ++j) {
          const Mech &ej_m = st.mechs[j];
          if (ej_m.out || ej_m.team == me.team) continue;
          double dj = (e_preds[j] - pred).norm();
          if (dj <= me.module.radius - 0.15) {
            sc += 42.0;
            if (ej_m.energy < ej_m.booster.energy || ej_m.boost_cd > 6) sc += 20.0;
            if (ej_m.slow == 0) sc += 14.0;
            if (ej_m.stagger > 0 || ej_m.pull_ticks > 0) sc += 16.0;
            if ((ej_m.pos - me.pos).norm() < 6.0) sc += 16.0;
            if (!ally.out && (ej_m.pos - ally.pos).norm() < 5.2 && (ally.hp < ally.max_hp * 0.65 || ally.melee.range >= 2.2)) {
              sc += 20.0;
            }
            if (st.tick >= 720) sc += 20.0;
          } else if (dj <= me.module.radius + 0.65) {
            sc += 14.0;
          }
        }
        if (sc > best_sf_score) {
          best_sf_score = sc;
          best_sf = pred;
        }
      }
      bool urgent_sf = (best_sf_score >= 62.0);
      if (best_sf_score >= 38.0 && (urgent_sf || energy_rem >= me.module.energy + 6.0)) {
        act_activate = true;
        has_target_pt = true;
        act_target_pt = best_sf;
        energy_rem -= me.module.energy;
      }
    } else if (!act_melee && me.module.name == "hook" && energy_rem >= me.module.energy + (best_boost ? me.booster.energy : 0.0)) {
      int best_h = -1;
      double best_h_sc = -1e9;
      Vec2 best_h_aim = act_aim;
      for (int i = 0; i < 4; ++i) {
        const Mech &e = st.mechs[i];
        if (e.out || e.team == me.team) continue;
        double d = (e.pos - me.pos).norm();
        if (d > me.module.speed * me.module.ttl - 1.2 || d < 2.2) continue;
        Vec2 lead = solve_lead_aim(st, me.pos, e, me.module.speed, 0, me.module.radius);
        int t_fly = int(std::ceil((lead - me.pos).norm() / me.module.speed));
        if (cover_blocks(st.cover, me.pos, lead, me.module.radius + 0.02)) continue;
        if (target_has_front_shield(e, me.pos, t_fly)) continue;
        double sc = 100.0 - d * 3.5;
        if (e.windup > 0 || e.melee_windup > 0 || e.slow > 0 || e.stagger > 0) sc += 45.0;
        if (e.energy < e.booster.energy || e.boost_cd > 5) sc += 25.0;
        if (i == target_seat) sc += 20.0;
        if (sc > best_h_sc) {
          best_h_sc = sc;
          best_h = i;
          best_h_aim = safe_unit(lead - me.pos);
        }
      }
      if (best_h >= 0 && best_h_sc >= 75.0) {
        act_activate = true;
        act_aim = best_h_aim;
        energy_rem -= me.module.energy;
      }
    } else if (!act_melee && me.module.name == "missile" && energy_rem >= me.module.energy + (best_boost ? me.booster.energy : 0.0)) {
      // Find missile aim that clears local cover and locks onto target
      double d = (target.pos - me.pos).norm();
      if (d <= 18.0) {
        Vec2 base_dir = safe_unit(target.pos - me.pos);
        bool found_dir = false;
        Vec2 chosen_mdir = base_dir;
        for (double deg : {0.0, 22.0, -22.0, 42.0, -42.0, 65.0, -65.0}) {
          double rad = deg * 3.14159265358979323846 / 180.0;
          Vec2 cand{base_dir.x * std::cos(rad) - base_dir.y * std::sin(rad),
                    base_dir.x * std::sin(rad) + base_dir.y * std::cos(rad)};
          if (!cover_blocks(st.cover, me.pos, me.pos + cand * std::min(d, 4.5), me.module.radius + 0.03)) {
            found_dir = true;
            chosen_mdir = cand;
            break;
          }
        }
        if (found_dir) {
          act_activate = true;
          act_aim = chosen_mdir;
          energy_rem -= me.module.energy;
        }
      }
    }
  }

  // 3d. Ranged Fire Check (can share turn with slowfield or zero-windup shot if aim matches!)
  if (can_act_weapon_melee && !act_melee && me.weapon_cd <= 1 && energy_rem >= me.weapon.energy + (best_boost ? me.booster.energy : 0.0)) {
    // Wait: if we already activated hook or curved missile with specific aim, only fire if compatible!
    bool aim_locked_by_module = (act_activate && (me.module.name == "hook" || me.module.name == "missile"));

    // Reserve energy for shield if low (do not starve ranged laser DPS while kiting at safe range!)
    bool energy_ok = (me.weapon.energy == 0.0) || (energy_rem - me.weapon.energy >= shield_reserve) || (target.eff_hp() <= 70.0);

    if (energy_ok) {
      int best_f_seat = -1;
      double best_f_sc = -1e9;
      Vec2 best_f_aim = act_aim;

      // Predict our own position when windup finishes (laser beams resolve on tick 0 of next turn AFTER 1 normal move tick!)
      Vec2 fire_origin = me.pos;
      int lead_windup = (me.weapon.name == "laser") ? (me.weapon.windup + 1) : me.weapon.windup;
      if (me.weapon.windup > 0) {
        Vec2 norm_mv = engine_dir(best_move, true);
        int s_rem = me.slow;
        for (int t = 1; t <= lead_windup; ++t) {
          double mult = (t <= me.weapon.windup) ? me.charge_move : 1.0;
          Vec2 step = norm_mv * (me.move_speed * mult);
          if (s_rem > 0) { step = step * me.module.speed_mult; --s_rem; }
          fire_origin = sim_move(fire_origin, step, me.radius, st.half_arena, st.cover, other_mechs);
        }
      }

      for (int i = 0; i < 4; ++i) {
        const Mech &e = st.mechs[i];
        if (e.out || e.team == me.team) continue;
        double d = (e.pos - fire_origin).norm();
        if (me.weapon.name == "shotgun" && d > 6.4) continue;
        if (me.weapon.name == "laser" && d > me.weapon.range - 0.3) continue;
        if (me.weapon.name == "repeater" && d > me.weapon.range - 0.5) continue;

        double p_spd = (me.weapon.name == "laser") ? 1000.0 : me.weapon.speed;
        bool allow_fb = (me.weapon.energy == 0.0);
        Vec2 lead = solve_lead_aim(st, fire_origin, e, p_spd, lead_windup, me.weapon.radius, allow_fb);
        double hit_d = (lead - fire_origin).norm();
        if (me.weapon.name == "laser" && hit_d > me.weapon.range - 0.2) continue;
        if (me.weapon.name == "repeater" && hit_d > me.weapon.range - 0.3) continue;
        if (cover_blocks(st.cover, fire_origin, lead, me.weapon.radius + 0.01)) continue;

        int t_impact = lead_windup + ((me.weapon.name == "laser") ? 0 : int(std::ceil(hit_d / p_spd)));
        if (target_has_front_shield(e, fire_origin, t_impact)) continue;

        if (me.weapon.name == "cannon") {
          // Avoid low-probability cross-map cannon shots unless enemy is controlled or slow
          bool high_prob = (hit_d <= 16.5) || (e.stagger > 0) || (e.pull_ticks > 0) || (e.slow > 0) ||
                           (e.windup > 0) || (e.melee_windup > 0) || (e.radius > 0.75 && hit_d <= 20.0);
          if (!high_prob) continue;
        }

        Vec2 cand_aim = safe_unit(lead - fire_origin);
        if (aim_locked_by_module && cand_aim.dot(act_aim) < 0.96) continue;

        double sc = (i == target_seat ? 85.0 : 45.0) - hit_d * 2.2;
        if (e.stagger > 0) sc += 70.0;
        if (e.eff_hp() <= me.weapon.damage * 1.25) sc += 80.0;
        if (me.weapon.name == "cannon") {
          bool dash_ready = (e.boost_cd <= 2 && e.energy >= e.booster.energy && e.stagger == 0 && e.pull_ticks == 0);
          if (dash_ready && hit_d > 10.5 && e.windup == 0 && e.melee_windup == 0) sc -= 65.0;
          if (!dash_ready || e.windup > 0 || e.melee_windup > 0 || e.slow > 0 || hit_d <= 9.0) sc += 35.0;
        }
        if (sc > best_f_sc) {
          best_f_sc = sc;
          best_f_seat = i;
          best_f_aim = cand_aim;
        }
      }

      if (best_f_seat >= 0) {
        act_fire = true;
        if (!aim_locked_by_module) act_aim = best_f_aim;
      }
    }
  }

  // Account for energy ordering (weapon/melee -> boost -> activate): avoid starving boost or shield
  if (best_boost && me.energy < (act_melee ? me.melee.energy : (act_fire ? me.weapon.energy : 0.0)) + me.booster.energy) {
    best_boost = false;
  }

  // If shield is already active and we aren't attacking this turn, face incoming high-value threat!
  if (me.shield > 1 && !act_fire && !act_melee && !act_activate && chosen_danger.shield_threat_value > 0.0) {
    act_aim = chosen_danger.shield_threat_dir;
  }

  J order{{"move", J::array{best_move.x, best_move.y}},
          {"aim", J::array{act_aim.x, act_aim.y}},
          {"fire", act_fire},
          {"melee", act_melee},
          {"activate", act_activate},
          {"boost", best_boost}};
  if (has_target_pt) {
    order["target"] = J::array{act_target_pt.x, act_target_pt.y};
  }
  return order;
}

} // namespace mech_ai
