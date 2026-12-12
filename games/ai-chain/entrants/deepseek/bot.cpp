// AI Chain Arena bot - "Piston Whip"
// Protocol: aae-step-1 (NDJSON on stdin/stdout, logs on stderr only).
//
// Strategy:
//   * Braced stance almost always: grip holds the recoil of full whip / full reel.
//   * Piston: whip the ball at a predicted point while it is near, reel it back while far.
//     The reel also drags the body toward the ball (and thus toward the enemy).
//   * Every tick a lightweight 1-player forward simulator (same equations as engine.hpp,
//     ignoring opponent collisions) checks ground/obstacle safety of the planned action and
//     of emergency candidates; unsafe plans are replaced by a safe brake/retreat.
//   * Edge / pit / wall-crush geometry biases the aim so hits push enemies out of the arena.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------------------------
// Observation
// ---------------------------------------------------------------------------------------------

struct Ent {
    int seat = 0;
    int team = 0;
    bool alive = false;
    Vec2 pos;
    Vec2 vel;
    double hp = 100.0;
    double stamina = 100.0;
    double stance = 0.5;
    bool slipping = false;

    bool has_ball = false;
    bool ball_alive = false;
    Vec2 bpos;
    Vec2 bvel;
    double bz = 0.65;
    double bvz = 0.0;
    std::string embed = "air";
    double extract = 0.0;
};

struct Obs {
    int seat = 0;
    int tick = 0;
    double arena_radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<Ent> ents;
};

Obs parse_obs(const chain_json::Value& o) {
    Obs v;
    v.seat = static_cast<int>(o.get_int("seat", 0));
    v.tick = static_cast<int>(o.get_int("tick", 0));
    v.arena_radius = o.get_number("arena_radius", 14.0);
    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            Platform pf;
            pf.kind = pv.get_string("kind", "circle");
            pf.role = pv.get_string("role", "island");
            pf.x = pv.get_number("x");
            pf.y = pv.get_number("y");
            pf.r = pv.get_number("r", 0.0);
            pf.hx = pv.get_number("hx", 0.0);
            pf.hy = pv.get_number("hy", 0.0);
            pf.ux = u.x;
            pf.uy = u.y;
            v.platforms.push_back(pf);
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            Platform pf;
            pf.kind = pv.get_string("kind", "circle");
            pf.role = "pit";
            pf.x = pv.get_number("x");
            pf.y = pv.get_number("y");
            pf.r = pv.get_number("r", 0.0);
            pf.hx = pv.get_number("hx", 0.0);
            pf.hy = pv.get_number("hy", 0.0);
            pf.ux = u.x;
            pf.uy = u.y;
            v.pits.push_back(pf);
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (p.is_object()) v.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
        }
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& w : a->arr_val) {
            if (w.is_object()) {
                v.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                   w.get_number("y2"), w.get_number("r", 0.8)});
                if (v.walls.back().r < 0.15) v.walls.back().r = 0.15;
            }
        }
    }
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (!p.is_object()) continue;
            Ent e;
            e.seat = static_cast<int>(p.get_int("seat"));
            e.team = static_cast<int>(p.get_int("team"));
            e.alive = p.get_bool("alive", false);
            e.pos = {p.get_number("x"), p.get_number("y")};
            e.vel = {p.get_number("vx"), p.get_number("vy")};
            e.hp = p.get_number("hp", 100.0);
            e.stamina = p.get_number("stamina", 100.0);
            e.stance = p.get_number("stance", 0.5);
            e.slipping = p.get_bool("slipping", false);
            v.ents.push_back(e);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            for (auto& e : v.ents) {
                if (e.seat != owner) continue;
                e.has_ball = true;
                e.ball_alive = b.get_bool("alive", true);
                e.bpos = {b.get_number("x"), b.get_number("y")};
                e.bvel = {b.get_number("vx"), b.get_number("vy")};
                e.bz = b.get_number("z", 0.65);
                e.bvz = b.get_number("vz", 0.0);
                e.embed = b.get_string("embed", "air");
                e.extract = b.get_number("extract", 0.0);
                break;
            }
        }
    }
    return v;
}

// ---------------------------------------------------------------------------------------------
// World geometry
// ---------------------------------------------------------------------------------------------

struct World {
    double arena_radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    double player_radius = 0.82;

    bool in_pit(const Vec2& p, double radius) const {
        (void)radius;
        for (const auto& h : pits) {
            if (platform_signed_dist(h, p) >= 0.0) return true;
        }
        return false;
    }

    bool on_ground_r(const Vec2& p, double radius) const {
        if (len2(p) > radius * radius) return false;
        bool on_island = false;
        for (const auto& pf : platforms) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            if (pf.role == "island") on_island = true;
        }
        if (!platforms.empty() && !on_island) return false;
        return !in_pit(p, radius);
    }
    bool on_ground(const Vec2& p) const { return on_ground_r(p, arena_radius); }

    // Positive inside the survivable floor, negative in pits / off the island / outside circle.
    double ground_margin_r(const Vec2& p, double radius) const {
        double arena_m = radius - length(p);
        double island_m = -1e9;
        double bridge_m = -1e9;
        for (const auto& pf : platforms) {
            double d = platform_signed_dist(pf, p);
            if (pf.role == "bridge") {
                bridge_m = std::max(bridge_m, d);
            } else {
                island_m = std::max(island_m, d);
            }
        }
        double floor_m = std::max(island_m, bridge_m);
        if (bridge_m >= 0.0) floor_m = std::max(floor_m, bridge_m);
        double pit_m = 1e9;
        for (const auto& h : pits) pit_m = std::min(pit_m, -platform_signed_dist(h, p));
        double m = std::min(arena_m, floor_m);
        if (bridge_m < 0.0) m = std::min(m, pit_m);
        // If standing on a bridge, a pit underneath is irrelevant (bridges in this ruleset cross water).
        if (bridge_m >= 0.0) return std::min(arena_m, floor_m);
        return m;
    }
    double ground_margin(const Vec2& p) const { return ground_margin_r(p, arena_radius); }

    // Clearance between the player centre and the nearest obstacle surface (negative = overlap).
    double obstacle_clearance(const Vec2& p) const {
        double best = 1e9;
        for (const auto& pil : pillars) best = std::min(best, length(p - Vec2{pil.x, pil.y}) - pil.r);
        for (const auto& w : walls) {
            Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
            best = std::min(best, length(p - q) - w.r);
        }
        return best;
    }

    // Direction that increases ground clearance fastest (into the nearest safe interior).
    Vec2 ground_up(const Vec2& p, double radius) const {
        double m0 = ground_margin_r(p, radius);
        Vec2 acc{0.0, 0.0};
        for (int i = 0; i < 12; ++i) {
            double ang = (2.0 * kPi * i) / 12.0;
            Vec2 d{std::cos(ang), std::sin(ang)};
            double m = ground_margin_r(p + d * 0.45, radius);
            double wgt = clamp_val(m - m0, -0.4, 0.6);
            acc += d * wgt;
        }
        if (len2(acc) < 1e-6) return normalize(-p, {1.0, 0.0});
        return normalize(acc, normalize(-p, {1.0, 0.0}));
    }

    bool body_blocked(const Vec2& p, double pad) const {
        for (const auto& pil : pillars)
            if (length(p - Vec2{pil.x, pil.y}) < pil.r + player_radius + pad) return true;
        for (const auto& w : walls) {
            Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
            if (length(p - q) < w.r + player_radius + pad) return true;
        }
        return false;
    }

    // Nearest obstacle surface point to p and its distance.
    bool nearest_obstacle(const Vec2& p, Vec2& surface, double& surf_dist, double max_d) const {
        bool found = false;
        double best = max_d;
        for (const auto& pil : pillars) {
            Vec2 c{pil.x, pil.y};
            Vec2 d = p - c;
            double dist = length(d);
            double surf = dist - pil.r;
            if (surf < best) {
                best = surf;
                surface = c + normalize(d, {1.0, 0.0}) * pil.r;
                surf_dist = std::max(0.0, surf);
                found = true;
            }
        }
        for (const auto& w : walls) {
            Vec2 q = closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2});
            Vec2 d = p - q;
            double dist = length(d);
            double surf = dist - w.r;
            if (surf < best) {
                best = surf;
                surface = q + normalize(d, {1.0, 0.0}) * w.r;
                surf_dist = std::max(0.0, surf);
                found = true;
            }
        }
        return found;
    }
};

// ---------------------------------------------------------------------------------------------
// Lightweight single-player + own ball forward simulator (matches engine.hpp physics for one
// seat, ignoring opponent collisions and obstacle wrapping; obstacle clearance is scored
// separately). Used only to reject self-destructive plans.
// ---------------------------------------------------------------------------------------------

struct SimState {
    Vec2 pos;
    Vec2 vel;
    double stance = 0.5;
    double stamina = 100.0;
    Vec2 bpos;
    Vec2 bvel;
    double bz = 0.65;
    double bvz = 0.0;
    bool slipping = false;
    int slip_timer = 0;
    double extract = 0.0;
    std::string embed = "air";
    bool alive = true;
};

struct SimResult {
    bool dead = false;
    double min_ground = 1e9;
    double final_ground = 0.0;
    double min_obstacle = 1e9;
    int deep_ball_ticks = 0;
    int embed_ticks = 0;
    double end_ball_dist = 0.0;
};

void sim_step(SimState& s, const Action& act_in, const World& w, const Rules& r, int tick, double& radius,
              bool track_ball) {
    Action act = Action::sanitized(act_in);
    const double dt = 1.0 / static_cast<double>(std::max(1, r.tick_hz));
    const int subs = std::max(1, r.physics_substeps);
    const double sdt = dt / static_cast<double>(subs);
    const double m_p = std::max(0.1, r.player_mass + 0.5 * r.chain_mass);
    const double m_b = std::max(0.1, r.ball_mass + 0.5 * r.chain_mass);

    // Radius shrink for this tick (mirrors Engine::step order: physics, then shrink).
    if (r.sudden_death_tick > 0 && tick >= r.sudden_death_tick) {
        radius = std::max(0.0, radius - r.sudden_death_rate_per_sec * dt);
    } else if (tick >= r.shrink_start_tick) {
        radius = std::max(r.min_radius, radius - r.shrink_rate_per_sec * dt);
    }

    double max_ds = std::max(0.0, r.stance_change_rate_per_sec) * dt;
    s.stance = clamp_val(s.stance + clamp_val(act.stance - s.stance, -max_ds, max_ds), 0.0, 1.0);

    double wdir_len = std::sqrt(act.whip_x * act.whip_x + act.whip_y * act.whip_y);
    double desired_whip = (s.embed == "air" && wdir_len > 1e-6 && act.whip_power > 0.01) ? act.whip_power : 0.0;
    bool blocked_braced_extract = (s.embed != "air" && s.stance >= r.extract_stance_min && s.slipping);
    double desired_reel = (!blocked_braced_extract && act.reel_power > 0.01) ? act.reel_power : 0.0;

    double whip_cost = r.whip_stamina_cost_per_sec * dt * desired_whip;
    double reel_cost = r.reel_stamina_cost_per_sec * dt * desired_reel;
    double total_cost = whip_cost + reel_cost;
    double eff_whip = 0.0, eff_reel = 0.0;
    if (total_cost > 1e-6 && s.stamina > 1e-9) {
        double scale = (s.stamina >= total_cost) ? 1.0 : std::max(0.0, s.stamina / total_cost);
        s.stamina = std::max(0.0, s.stamina - total_cost);
        eff_whip = desired_whip * scale;
        eff_reel = desired_reel * scale;
    } else {
        s.stamina = std::min(r.max_stamina, s.stamina + r.stamina_regen_per_sec * dt);
    }

    Vec2 pull{0.0, 0.0};
    if (s.embed == "air") {
        s.extract = 0.0;
        if (eff_whip > 1e-6) {
            Vec2 wdir = {act.whip_x / wdir_len, act.whip_y / wdir_len};
            double impulse = r.whip_max_impulse * eff_whip * dt;
            s.bvel += wdir * (impulse / m_b);
            s.vel -= wdir * (impulse / m_p);
            pull -= wdir * impulse;
            double lift_scale = (s.bz <= r.ball_max_z - 0.45)
                                    ? 1.0
                                    : clamp_val((r.ball_max_z - s.bz) / 0.45, 0.0, 1.0);
            s.bvz += r.whip_lift_accel * eff_whip * dt * lift_scale;
        }
        if (eff_reel > 1e-6 && track_ball) {
            Vec2 rel = s.bpos - s.pos;
            double Lh = length(rel);
            double dz = r.ball_hand_z - s.bz;
            double L3d = std::hypot(Lh, dz);
            if (L3d > 0.25) {
                double h_ratio = Lh / L3d;
                double z_ratio = dz / L3d;
                Vec2 dir_p = normalize(rel, {1.0, 0.0});
                Vec2 dir_b = -dir_p;
                double j_reel = r.reel_max_impulse * eff_reel * dt;
                double j_h = j_reel * h_ratio;
                double j_z = j_reel * z_ratio;
                s.bvel += dir_b * (j_h / m_b);
                s.bvz += j_z / m_b;
                s.vel += dir_p * (j_h / m_p);
                pull += dir_p * j_h;
            }
        }
    } else {
        s.bvel = {0.0, 0.0};
        s.bvz = 0.0;
        if (eff_reel > 1e-6) {
            if (s.stance >= r.extract_stance_min) {
                double dur = std::max(1e-6, r.extract_duration_sec);
                s.extract = std::min(1.0, s.extract + (eff_reel * dt) / dur);
                if (s.extract >= 1.0 - 1e-9) {
                    s.embed = "air";
                    s.extract = 0.0;
                    Vec2 pop_dir = normalize(s.pos - s.bpos, {1.0, 0.0});
                    s.bvel = pop_dir * r.extract_pop_speed;
                    s.bz = std::max(s.bz, 0.35);
                    s.bvz = 5.2;
                }
            } else {
                s.extract = 0.0;
                Vec2 rel = s.bpos - s.pos;
                double Lh = length(rel);
                if (Lh > 0.25) {
                    Vec2 dir_p = normalize(rel, {1.0, 0.0});
                    double j_reel = r.reel_max_impulse * eff_reel * dt;
                    s.vel += dir_p * (j_reel / m_p);
                    pull += dir_p * j_reel;
                }
            }
        } else {
            s.extract = 0.0;
        }
    }

    double grip_max = lerp(r.grip_light, r.grip_braced, s.stance);
    if ((length(pull) / dt) > grip_max) {
        s.slip_timer = r.slip_recovery_ticks;
        s.slipping = true;
    }

    Vec2 mdir{act.move_x, act.move_y};

    for (int sub = 0; sub < subs; ++sub) {
        double accel = s.slipping ? (r.move_accel_braced * 0.65)
                                  : lerp(r.move_accel_light, r.move_accel_braced, s.stance);
        if (s.embed != "air" && s.extract > 0.0) accel *= r.extract_move_scale;
        s.vel += mdir * (accel * sdt);
        double sub_drag = s.slipping ? r.slip_drag : lerp(r.ground_drag_light, r.ground_drag_braced, s.stance);
        s.vel = s.vel * std::max(0.0, 1.0 - sub_drag * sdt);
        s.pos += s.vel * sdt;

        // Body vs rigid obstacles: without this the planner walks straight into a pillar or
        // wall, believes it is moving inward, and gets pinned at the shrinking rim.
        auto push_out = [&](const Vec2& obs_pt, double obs_r) {
            Vec2 d = s.pos - obs_pt;
            double dist = length(d);
            double min_d = r.player_radius + obs_r;
            if (dist < min_d) {
                Vec2 nrm = normalize(d, {1.0, 0.0});
                s.pos += nrm * (min_d - dist);
                double vn = dot(s.vel, nrm);
                if (vn < 0.0) s.vel -= nrm * ((1.0 + r.wall_restitution) * vn);
            }
        };
        for (const auto& pil : w.pillars) push_out({pil.x, pil.y}, pil.r);
        for (const auto& wl : w.walls) {
            Vec2 q = closest_on_segment(s.pos, {wl.x1, wl.y1}, {wl.x2, wl.y2});
            push_out(q, wl.r);
        }

        bool ball_over_ground = true;
        if (s.embed == "air" && track_ball) {
            s.bpos += s.bvel * sdt;
            double vh = length(s.bvel);
            double swing_lift = std::min(r.gravity * 0.62, 0.038 * vh * vh);
            s.bvz += (swing_lift - r.gravity) * sdt;
            if (s.bz > r.ball_max_z - 0.25 && s.bvz > 0.0) {
                s.bvz *= std::max(0.0, 1.0 - 12.0 * sdt);
            }
            s.bz += s.bvz * sdt;
            if (s.bz > r.ball_max_z) {
                s.bz = r.ball_max_z;
                if (s.bvz > 0.0) s.bvz = 0.0;
            }
            ball_over_ground = w.on_ground_r(s.bpos, radius);
            if (ball_over_ground) {
                if (s.bz < -0.30) {
                    if (eff_reel > 0.1) {
                        s.bz = std::min(0.0, s.bz + 4.2 * sdt);
                        s.bvz = std::max(s.bvz, 4.2);
                    }
                } else if (s.bz <= 0.0) {
                    s.bz = 0.0;
                    if (s.bvz < -3.0) {
                        s.bvz = -s.bvz * 0.20;
                    } else {
                        s.bvz = 0.0;
                    }
                }
                double bdrag_rate =
                    (s.bz <= 0.04 && s.bz >= -0.30) ? r.ball_ground_drag : r.ball_air_drag;
                s.bvel = s.bvel * std::max(0.0, 1.0 - bdrag_rate * sdt);
            } else {
                s.bvel = s.bvel * std::max(0.0, 1.0 - r.ball_air_drag * sdt);
                s.bvz *= std::max(0.0, 1.0 - 0.15 * sdt);
            }
        }

        Vec2 rel = s.bpos - s.pos;
        double L_h = length(rel);
        double dz_c = s.bz - r.ball_hand_z;
        double L_3d = std::hypot(L_h, dz_c);

        if (s.embed == "air" && track_ball && ((!ball_over_ground && s.bz < -0.15) || s.bz < -0.30)) {
            double hang_frac = clamp_val((-s.bz - 0.15) / 1.15, 0.0, 1.0);
            double taut_scale = (L_3d >= r.chain_length - 0.20) ? 1.0 : 0.45;
            double f_hang = (r.ball_mass + 0.65 * r.chain_mass) * r.gravity * hang_frac * taut_scale;
            Vec2 dir_p = (L_h > 1e-4) ? normalize(rel, {1.0, 0.0}) : Vec2{1.0, 0.0};
            double j_hang = f_hang * sdt;
            s.vel += dir_p * (j_hang / m_p);
            pull += dir_p * j_hang;
        }

        if (track_ball && L_3d > r.chain_length && L_3d > 1e-9) {
            double excess = L_3d - r.chain_length;
            double h_ratio = L_h / L_3d;
            double z_ratio = dz_c / L_3d;
            Vec2 dir_p = (L_h > 1e-6) ? normalize(rel, {1.0, 0.0}) : Vec2{1.0, 0.0};
            Vec2 dir_b = -dir_p;
            if (s.embed != "air") {
                if (L_h > 1e-6) {
                    double max_h = std::sqrt(std::max(0.0, r.chain_length * r.chain_length - dz_c * dz_c));
                    double h_excess = std::max(0.0, L_h - max_h);
                    s.pos += dir_p * h_excess;
                    double v_rel = -dot(s.vel, dir_p);
                    if (v_rel > 0.0) {
                        double jt = v_rel * (1.0 - r.tension_damping) * m_p;
                        s.vel += dir_p * (jt / m_p);
                        pull += dir_p * jt;
                    }
                }
            } else {
                double w_body_eff = (h_ratio * h_ratio) / m_p;
                double w_ball_eff = 1.0 / m_b;
                double w_sum = w_body_eff + w_ball_eff;
                double lambda_pos = excess / w_sum;
                s.pos += dir_p * (lambda_pos * (h_ratio / m_p));
                s.bpos -= dir_p * (lambda_pos * (h_ratio / m_b));
                s.bz -= lambda_pos * (z_ratio / m_b);
                if (s.bz > r.ball_max_z) s.bz = r.ball_max_z;
                double v_rel = -h_ratio * dot(s.vel, dir_p) - h_ratio * dot(s.bvel, dir_b) +
                               z_ratio * s.bvz;
                if (v_rel > 0.0) {
                    double jt = v_rel * (1.0 - r.tension_damping) / w_sum;
                    s.vel += dir_p * (jt * h_ratio / m_p);
                    s.bvel += dir_b * (jt * h_ratio / m_b);
                    s.bvz -= jt * z_ratio / m_b;
                    pull += dir_p * (jt * h_ratio);
                }
            }
        }
    }

    double grip_final = lerp(r.grip_light, r.grip_braced, s.stance);
    double total_pull = length(pull) / dt;
    if (total_pull > grip_final) {
        s.slip_timer = std::max(s.slip_timer, r.slip_recovery_ticks);
    } else if (s.slip_timer > 0) {
        --s.slip_timer;
    }
    s.slipping = (s.slip_timer > 0);

    if (s.embed == "air" && track_ball) {
        double bd = length(s.bpos - s.pos);
        if (bd >= r.embed_min_dist && w.on_ground_r(s.bpos, radius) && s.bz <= 0.05 && s.bz >= -0.05 &&
            eff_whip <= 0.01 && eff_reel <= 0.01 && length(s.bvel) < r.ground_embed_speed) {
            s.embed = "ground";
            s.bvel = {0.0, 0.0};
            s.bz = 0.0;
            s.bvz = 0.0;
            s.extract = 0.0;
        }
    }
    if (!w.on_ground_r(s.pos, radius)) s.alive = false;
}

SimResult eval_action(const SimState& start, const Action& act, const World& w, const Rules& r, int tick,
                      int horizon) {
    SimResult res;
    SimState s = start;
    double radius = w.arena_radius;
    for (int i = 0; i < horizon; ++i) {
        sim_step(s, act, w, r, tick + i, radius, true);
        if (!s.alive) {
            res.dead = true;
            res.min_ground = std::min(res.min_ground, w.ground_margin_r(s.pos, radius));
            break;
        }
        double gm = w.ground_margin_r(s.pos, radius);
        double om = w.obstacle_clearance(s.pos) - w.player_radius;
        res.min_ground = std::min(res.min_ground, gm);
        res.min_obstacle = std::min(res.min_obstacle, om);
        if ((!w.on_ground_r(s.bpos, radius) && s.bz < -0.15) || s.bz < -0.30) ++res.deep_ball_ticks;
        if (s.embed != "air") ++res.embed_ticks;
        res.final_ground = gm;
        res.end_ball_dist = length(s.bpos - s.pos);
    }
    if (res.min_ground > 1e8) res.min_ground = 1e8;
    return res;
}

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

double point_seg_dist(const Vec2& p, const Vec2& a, const Vec2& b) {
    return length(p - closest_on_segment(p, a, b));
}

const Ent* find_me(const Obs& o) {
    for (const auto& e : o.ents)
        if (e.seat == o.seat) return &e;
    return nullptr;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Decision
// ---------------------------------------------------------------------------------------------

namespace {

struct TargetPick {
    const Ent* e = nullptr;
    double score = -1e9;
};

TargetPick pick_target(const Obs& o, const World& w, const Ent& me, const Rules& r) {
    TargetPick best;
    for (const auto& e : o.ents) {
        if (!e.alive || e.seat == me.seat || e.team == me.team) continue;
        double d = length(e.pos - me.pos);
        double margin = w.ground_margin(e.pos);
        double edge = clamp_val((2.6 - margin) / 2.6, 0.0, 1.0);
        Vec2 surf;
        double sd = 0.0;
        bool near_obs = w.nearest_obstacle(e.pos, surf, sd, 2.4);
        double wall = near_obs ? clamp_val(1.0 - sd / 2.4, 0.0, 1.0) : 0.0;
        double low = clamp_val((100.0 - e.hp) / 80.0, 0.0, 1.0);
        double threat = (e.has_ball && length(e.bpos - me.pos) < 4.0) ? 1.0 : 0.0;
        double dscore = clamp_val(1.0 - d / 18.0, 0.0, 1.0);
        double score = 0.95 * dscore + 0.45 * low + 0.45 * edge + 0.25 * wall + 0.15 * threat;
        (void)r;
        if (score > best.score) {
            best.score = score;
            best.e = &e;
        }
    }
    return best;
}


// Aim point: predicted target position, biased past the target along the direction we want the
// victim pushed (outward / into a nearby wall), and nudged to avoid enemy balls on the flight line.
Vec2 compute_aim(const Obs& o, const World& w, const Ent& me, const Ent& target, const Rules& r) {
    (void)r;
    Vec2 aim = target.pos + target.vel * 0.10;
    Vec2 from = me.has_ball ? me.bpos : me.pos;
    for (int it = 0; it < 2; ++it) {
        double bs = me.has_ball ? length(me.bvel) : 0.0;
        double tgo = clamp_val(length(aim - from) / std::max(bs, 10.0), 0.02, 0.38);
        aim = target.pos + target.vel * tgo;
    }

    double em = w.ground_margin(target.pos);
    Vec2 outward = normalize(target.pos, {1.0, 0.0});
    if (em < 2.6) aim += outward * (0.7 * clamp_val((2.6 - em) / 2.6, 0.0, 1.0));

    Vec2 surf;
    double sd = 0.0;
    if (w.nearest_obstacle(target.pos, surf, sd, 1.8)) {
        Vec2 push = normalize(surf - target.pos, {1.0, 0.0});
        double align = 0.0;
        if (me.has_ball) align = dot(normalize(target.pos - me.bpos, outward), push);
        if (align > 0.35) aim += push * (0.45 * clamp_val(1.0 - sd / 1.8, 0.0, 1.0));
    }

    // Avoid enemy balls parked on the shot line; try small angular offsets and pick the clearest.
    if (me.has_ball) {
        auto blocked_count = [&](const Vec2& a) {
            int cnt = 0;
            double worst = 1e9;
            for (const auto& e : o.ents) {
                if (!e.alive || e.seat == me.seat || e.team == me.team || !e.has_ball) continue;
                double pd = point_seg_dist(e.bpos, me.bpos, a);
                worst = std::min(worst, pd);
                if (pd < 1.5 && dot(e.bpos - me.bpos, a - me.bpos) > 0.0) ++cnt;
            }
            for (const auto& pil : w.pillars) {
                double pd = point_seg_dist(Vec2{pil.x, pil.y}, me.bpos, a) - pil.r - 0.9;
                worst = std::min(worst, pd);
                if (pd < 0.0 && dot(Vec2{pil.x, pil.y} - me.bpos, a - me.bpos) > 0.0) cnt += 2;
            }
            for (const auto& wl : w.walls) {
                double pd = segment_segment_dist(me.bpos, a, {wl.x1, wl.y1}, {wl.x2, wl.y2}) - wl.r - 0.9;
                worst = std::min(worst, pd);
                if (pd < 0.0) cnt += 2;
            }
            return std::pair<int, double>{cnt, worst};
        };
        auto direct = blocked_count(aim);
        if (direct.second < 1.5) {
            Vec2 perp = normalize(Vec2{-(aim - me.bpos).y, (aim - me.bpos).x}, {0.0, 1.0});
            Vec2 best_aim = aim;
            double best_cost = 1e9;
            const double offs[5] = {-1.4, -0.7, 0.0, 0.7, 1.4};
            for (double off : offs) {
                Vec2 a = aim + perp * off;
                a = aim + normalize(a - aim, perp) * std::abs(off);
                auto bl = blocked_count(a);
                double cost = bl.first * 3.0 + bl.second + 0.15 * std::abs(off);
                if (cost < best_cost) {
                    best_cost = cost;
                    best_aim = a;
                }
            }
            aim = best_aim;
        }
    }
    return aim;
}

}  // namespace

namespace {

static bool g_rest = false;

Action decide(const Obs& o, const Rules& r) {
    Action act;
    const Ent* mep = find_me(o);
    if (!mep || !mep->alive) return act;
    const Ent& me = *mep;

    World w;
    w.arena_radius = o.arena_radius;
    w.platforms = o.platforms;
    w.pits = o.pits;
    w.pillars = o.pillars;
    w.walls = o.walls;
    w.player_radius = r.player_radius;

    const double gm = w.ground_margin(me.pos);
    const double me_obs = w.obstacle_clearance(me.pos) - r.player_radius;
    const TargetPick tp = pick_target(o, w, me, r);
    const Ent* target = tp.e;
    const bool has_ball = me.has_ball && me.ball_alive;
    const bool embedded = has_ball && me.embed != "air";
    const double bdist = has_ball ? length(me.bpos - me.pos) : 0.0;

    // ---- Danger assessment -------------------------------------------------------------
    bool ball_void = has_ball && !w.on_ground(me.bpos);
    bool ball_deep = has_ball &&
                     (me.bz < -0.25 || (ball_void && me.bz < 0.12) ||
                      (ball_void && bdist > 4.6));
    double caution = (me.hp < 40.0) ? 1.0 : 0.0;
    bool edge_danger = gm < 2.0 + 0.8 * caution ||
                       length(me.pos + me.vel * 0.28) > o.arena_radius - 0.60 - 0.35 * caution;
    bool edge_emergency = gm < 0.95 || length(me.pos) > o.arena_radius - 0.40 ||
                          (me.slipping && gm < 1.8);

    bool wall_danger = me_obs < 0.75;

    Vec2 inward = normalize(-me.pos, {1.0, 0.0});

    // Enemy ball threat: predict the closest approach of every hostile hammer over the next
    // ~0.3 s; dodge perpendicular and (when very close) throw our own ball into its path.
    Vec2 threat_dir{0.0, 0.0};
    double threat_w = 0.0;
    Vec2 threat_ball_pos{0.0, 0.0};
    Vec2 threat_ball_vel{0.0, 0.0};
    double threat_dist = 1e9;
    for (const auto& e : o.ents) {
        if (!e.alive || e.seat == me.seat || e.team == me.team || !e.has_ball) continue;
        double closest = 1e9;
        Vec2 closest_ball = e.bpos;
        // removed
        for (int k = 1; k <= 6; ++k) {
            double tt = 0.05 * k;
            Vec2 bp = e.bpos + e.bvel * tt;
            Vec2 mp = me.pos + me.vel * std::min(tt, 0.15);
            double dd = length(bp - mp);
            if (dd < closest) {
                closest = dd;
                closest_ball = bp;
            }
        }
        double d_now = length(e.bpos - me.pos);
        Vec2 away = normalize(me.pos - closest_ball, inward);
        // side-step is usually better than pure retreat (their aim leads our motion)
        Vec2 perp = normalize(Vec2{-e.bvel.y, e.bvel.x}, away);
        if (dot(perp, away) < 0.0) perp = -perp;
        double bs = length(e.bvel);
        double closing_now = dot(e.bvel, normalize(me.pos - e.bpos, inward));
        double w = 0.0;
        if (closest < 1.9 && bs > 3.0)
            w = clamp_val((1.9 - closest) / 1.9, 0.0, 1.0) * clamp_val(0.45 + bs / 18.0, 0.0, 1.0);
        else if (closest < 3.0 && d_now < 3.0 && bs < 3.0)
            w = 0.35 * clamp_val((3.0 - closest) / 3.0, 0.0, 1.0);
        // A charged hammer (20+ m/s one-shots half a health bar and throws us 10+ m) is
        // dangerous even when its current line looks wide; get out of the lane early.
        if (bs > 8.0 && closing_now > 3.0 && d_now < 6.5)
            w = std::max(w, clamp_val(bs / 26.0, 0.0, 1.0) * clamp_val((6.5 - d_now) / 6.5, 0.0, 1.0));
        if (bs > 14.0 && d_now < 4.5)
            w = std::max(w, 0.9);
        if (w > threat_w) {
            threat_w = w;
            threat_dir = normalize(away * 0.55 + perp * 0.75, away);
            threat_ball_pos = e.bpos;
            threat_ball_vel = e.bvel;
            threat_dist = d_now;
        }
    }

    // ---- Nominal movement desire -------------------------------------------------------
    Vec2 desired{0.0, 0.0};
    Vec2 to_target{0.0, 0.0};
    double target_dist = 0.0;
    if (target) {
        to_target = target->pos - me.pos;
        target_dist = length(to_target);
    }
    bool abandon_extract = embedded && gm < 1.45 && !ball_deep &&
                           (target ? target_dist < 9.5 : true);
    bool late = o.tick >= r.sudden_death_tick - 70;
    bool opening = o.tick < 110;  // before the first shrink there is no reason to brawl at the rim
    bool close_combat = target && target_dist <= 8.6;
    if (late) {
        double r_here = length(me.pos);
        Vec2 to_origin = -me.pos;
        if (r_here > 1.2) desired = normalize(to_origin, inward);
        else desired = normalize(Vec2{-me.pos.y, me.pos.x}, {1.0, 0.0});
    } else if (edge_danger) {
        desired = w.ground_up(me.pos, o.arena_radius);
        if (edge_emergency) desired = w.ground_up(me.pos, o.arena_radius);
    } else if (target) {
        Vec2 u = normalize(to_target, inward);
        Vec2 strafe = normalize(Vec2{-u.y, u.x});
        double stand = 5.0;
        if (opening && target_dist > 6.0) {
            // Before the first shrink, secure the interior while keeping the hammer spinning;
            // fighting at the spawn rim is how top bots get free cliff kills on us.
            desired = normalize(inward * 1.15 + u * 0.30 + strafe * 0.20, inward);
        } else if (target_dist > 7.0 && gm > 2.6) {
            desired = u * 0.92 + inward * 0.30 + strafe * 0.38;
        } else {
            double radial = clamp_val((target_dist - stand) * 0.55, -0.9, 0.9);
            desired = u * radial + strafe * 0.62 + inward * 0.55;
        }
        double em = w.ground_margin(target->pos);
        if (caution < 0.5 && (target->hp < 45.0 || em < 2.0) && target_dist < r.chain_length + 1.0)
            desired = desired + u * 0.45;
        desired = normalize(desired, u);
    } else {
        desired = inward;
    }
    if (threat_w > 0.0) {
        desired = desired + threat_dir * (3.6 * threat_w);
        if (gm < 2.6) desired = desired + inward * (2.2 * threat_w);
        desired = normalize(desired, inward);
    }
    // Strong repulsion from nearby pits: a single knockback next to one is death.
    for (const auto& pit : o.pits) {
        Vec2 c{pit.x, pit.y};
        if (pit.kind == "rect") {
            Vec2 q = closest_on_segment(me.pos, c - Vec2{pit.ux, pit.uy} * pit.hx,
                                        c + Vec2{pit.ux, pit.uy} * pit.hx);
            (void)q;
            double sd = platform_signed_dist(pit, me.pos);
            double out = -sd;  // positive when outside the pit
            if (out < 2.0 && out > -1.5) desired += normalize(me.pos - c, inward) * (2.0 - out) * 0.9;
        } else {
            double out = length(me.pos - c) - pit.r;
            if (out < 2.0 && out > -1.5) desired += normalize(me.pos - c, inward) * (2.0 - out) * 0.9;
        }
    }
    // Do not stand in a corner next to a wall while an enemy is close.
    if (wall_danger && target && target_dist < 6.0) {
        Vec2 away{0.0, 0.0};
        for (const auto& pil : o.pillars) {
            Vec2 d = me.pos - Vec2{pil.x, pil.y};
            double dd = length(d);
            if (dd < pil.r + 2.0) away += normalize(d, inward) * (pil.r + 2.0 - dd);
        }
        for (const auto& wl : o.walls) {
            Vec2 q = closest_on_segment(me.pos, {wl.x1, wl.y1}, {wl.x2, wl.y2});
            Vec2 d = me.pos - q;
            double dd = length(d);
            if (dd < wl.r + 2.0) away += normalize(d, inward) * (wl.r + 2.0 - dd);
        }
        desired = normalize(desired + away * 0.9, inward);
    }
    desired = normalize(desired, inward);

    // ---- Nominal stance -----------------------------------------------------------------
    double stance = 0.95;
    if (embedded || ball_deep || me.slipping || edge_danger || threat_w > 0.40)
        stance = 1.0;
    else if (close_combat)
        stance = 1.0;
    else if (target && target_dist < 12.5)
        stance = 0.78;
    else if (target)
        stance = 0.5;
    else
        stance = 0.45;

    // ---- Nominal ball action ------------------------------------------------------------
    Vec2 whip{0.0, 0.0};
    double whip_p = 0.0, reel_p = 0.0;
    bool ball_on_floor = has_ball && me.bz <= 0.06 && me.bz >= -0.10 && w.on_ground(me.bpos);
    bool ball_stalled = has_ball && ball_on_floor && length(me.bvel) < r.ground_embed_speed;

    if (embedded) {
        // Braced extraction. While extracting we can still be dragged by a taut chain; the
        // safety filter below sees that. If the anchor is next to the rim and an enemy is
        // close, run first: extraction movement is 4x slower and makes us a sitting duck.
        stance = 1.0;
        reel_p = abandon_extract ? 0.0 : 1.0;
        Vec2 obst_away{0.0, 0.0};
        for (const auto& pil : o.pillars) {
            Vec2 d = me.pos - Vec2{pil.x, pil.y};
            double dd = length(d);
            if (dd < pil.r + 2.2) obst_away += normalize(d, inward) * (pil.r + 2.2 - dd);
        }
        for (const auto& wl : o.walls) {
            Vec2 q = closest_on_segment(me.pos, {wl.x1, wl.y1}, {wl.x2, wl.y2});
            Vec2 d = me.pos - q;
            double dd = length(d);
            if (dd < wl.r + 2.2) obst_away += normalize(d, inward) * (wl.r + 2.2 - dd);
        }
        if (target && target_dist < 7.0)
            desired = normalize(-to_target + inward * 0.8 + obst_away * 1.2, inward);
        else
            desired = normalize(inward + obst_away * 1.2, inward);
    } else if (ball_deep) {
        // Rescue: brace, move away/tangent, moderate reel to lift the hammer back over the lip.
        stance = 1.0;
        double depth = clamp_val((-me.bz - 0.10) / 1.20, 0.0, 1.0);
        reel_p = 0.62 + 0.33 * depth;
        if (bdist < 1.4) reel_p = 0.95;
        Vec2 away = normalize(me.pos - me.bpos, inward);
        Vec2 tang = normalize(Vec2{-away.y, away.x}, {1.0, 0.0});
        double side = dot(tang, inward) >= 0.0 ? 1.0 : -1.0;
        desired = normalize(away + tang * (0.75 * side) + inward * 0.5, inward);
    } else if (target && has_ball && close_combat) {
        stance = 1.0;
        Vec2 aim = compute_aim(o, w, me, *target, r);
        Vec2 aim_dir = normalize(aim - me.bpos, normalize(target->pos - me.bpos, to_target));
        Vec2 u_t = normalize(to_target, inward);
        double bspd = length(me.bvel);
        double float_ball = me.bz > 0.10;
        double u_proj = dot(me.bpos - me.pos, u_t);
        bool passed = u_proj > target_dist + 0.9;
        bool behind = u_proj < -0.2;
        bool overspeed = bdist > 4.8 && bspd > 14.0;
        bool finisher = target->hp < 35.0;
        bool charged = bspd >= 8.5 && float_ball;
        bool good_runway = behind || (target_dist - bdist) > 2.7 || bdist < 1.5;
        bool fire = (bdist < r.chain_length - 0.35) && !passed && !overspeed &&
                    (charged || good_runway || finisher);
        if (me.stamina >= 12.0 && fire) {
            whip = aim_dir;
            whip_p = (me.stamina < 20.0) ? 0.75 : 1.0;
        } else if (bdist > 5.2) {
            reel_p = 0.92;
        } else {
            // Keep the hammer spinning at speed: a fast orbiting ball is both a shield and a
            // loaded shot. Choose the tangential direction that sweeps toward the enemy.
            Vec2 rel = me.bpos - me.pos;
            Vec2 tang = normalize(Vec2{-rel.y, rel.x}, inward);
            if (dot(tang, u_t) < 0.0) tang = -tang;
            whip = tang;
            whip_p = (me.stamina < 20.0) ? 0.70 : 0.95;
        }
        if (!edge_danger && gm > 2.4) desired = normalize(desired * 0.8 + inward * 0.6, inward);
        if (gm < 2.6 && target_dist < 9.5)
            desired = normalize(desired + inward * (1.8 * (2.6 - gm) / 2.6), inward);
    } else if (target && has_ball) {
        // Approach with the piston already running: the enemy has to respect a moving hammer,
        // and the ball is up to speed by the time it is in reach. Walking in with the ball
        // asleep at our feet is how the top players line up free hits on us.
        stance = std::max(stance, 0.78);
        Vec2 aim = compute_aim(o, w, me, *target, r);
        Vec2 aim_dir = normalize(aim - me.bpos, normalize(target->pos - me.bpos, to_target));
        double radial_v = dot(me.bvel, normalize(me.bpos - me.pos, inward));
        bool overspeed2 = bdist > 4.2 && length(me.bvel) > 13.0;
        if (bdist > 5.3 || (bdist > 3.0 && radial_v < -1.0) || overspeed2) {
            reel_p = 0.90;
        } else if (me.stamina >= 12.0) {
            whip = aim_dir;
            whip_p = (me.stamina < 18.0) ? 0.70 : 0.85;
        } else if (ball_stalled && bdist >= 2.45) {
            whip = normalize(me.bpos - me.pos, inward);
            whip_p = 0.06;
        }
    } else if (has_ball) {
        // No enemy: keep the hammer with us and off the floor.
        if (bdist > 5.2) {
            reel_p = 0.5;
        } else if (ball_stalled && bdist >= 2.45) {
            whip = normalize(me.bpos - me.pos, inward);
            whip_p = 0.06;
        }
    }

    // Last-ditch block: an incoming hammer close enough to hit us -- fling our ball at the
    // intercept point (a clash kills its momentum) while the recoil pushes us away.
    if (threat_w > 0.55 && has_ball && !embedded && !ball_deep && bdist < 5.5 &&
        threat_dist < 4.2) {
        Vec2 to_ball = normalize(threat_ball_pos - me.bpos, inward);
        Vec2 to_in = normalize(threat_ball_pos - me.pos, inward);
        Vec2 intercept = me.pos + to_in * std::min(2.2, threat_dist * 0.55);
        Vec2 dir = normalize(intercept - me.bpos, to_ball);
        whip = dir;
        whip_p = 0.95;
        reel_p = 0.0;
        stance = 1.0;
    }

    // Anti-embed guard: the engine embeds a resting ball further than 2.6 m away unless some
    // whip/reel impulse was requested this tick. A token whip costs almost nothing.
    if (!embedded && whip_p <= 0.01 && reel_p <= 0.01 && ball_stalled && bdist >= 2.45) {
        Vec2 dir = target ? normalize(target->pos - me.bpos, inward) : inward;
        whip = dir;
        whip_p = 0.05;
    }
    if (edge_danger && !embedded && !ball_deep) {
        // Near the rim keep the hammer short so chain tension cannot drag us out.
        if (bdist > 4.6) whip_p = std::min(whip_p, 0.35);
        reel_p = std::min(reel_p, 0.75);
    }
    if (edge_emergency && !ball_deep) {
        whip_p = 0.0;
        reel_p = 0.0;
        stance = 1.0;
        desired = w.ground_up(me.pos, o.arena_radius);
    }
    if (me.slipping) {
        whip_p = 0.0;
        reel_p = 0.0;
        stance = 1.0;
    }
    // Stamina hysteresis: fight in bursts, then coast/regenerate. Whipping at max drains 3/tick
    // and at zero the engine alternates spend/regen ticks, which stalls everything (including
    // extraction progress). Rest until a comfortable reserve is back.
    if (me.stamina < 15.0) g_rest = true;
    if (me.stamina > 50.0) g_rest = false;
    bool resting = g_rest && !ball_deep;
    if (resting) {
        whip_p = 0.0;
        reel_p = 0.0;
        if (!embedded && bdist > 2.35) reel_p = 0.8;  // park the hammer within no-embed range
        if (target && target_dist < 6.0) desired = normalize(-to_target + inward * 0.5, inward);
        if (!close_combat) stance = std::max(stance, 0.55);
    }

    Action nominal;
    nominal.move_x = desired.x;
    nominal.move_y = desired.y;
    nominal.stance = stance;
    nominal.whip_x = whip.x;
    nominal.whip_y = whip.y;
    nominal.whip_power = whip_p;
    nominal.reel_power = reel_p;

    // ---- Build simulation state ---------------------------------------------------------
    SimState start;
    start.pos = me.pos;
    start.vel = me.vel;
    start.stance = me.stance;
    start.stamina = me.stamina;
    start.slipping = me.slipping;
    start.slip_timer = me.slipping ? r.slip_recovery_ticks : 0;
    start.embed = has_ball ? me.embed : "air";
    start.bpos = has_ball ? me.bpos : me.pos;
    start.bvel = has_ball ? me.bvel : Vec2{0.0, 0.0};
    start.bz = has_ball ? me.bz : 0.65;
    start.bvz = has_ball ? me.bvz : 0.0;
    start.extract = has_ball ? me.extract : 0.0;

    struct Cand {
        Action a;
        double util = 0.0;
        int kind = 0;  // 0 nominal, 1 fallback
    };
    std::vector<Cand> cands;
    cands.push_back({nominal, 1.0, 0});

    // Emergency brake.
    {
        Action a;
        Vec2 brake = normalize(-me.vel, inward);
        a.move_x = brake.x;
        a.move_y = brake.y;
        a.stance = 1.0;
        cands.push_back({a, dot(brake, desired) * 0.3, 1});
    }
    // Retreat uphill along the ground-clearance gradient.
    {
        Action a;
        Vec2 up = w.ground_up(me.pos, o.arena_radius);
        a.move_x = up.x;
        a.move_y = up.y;
        a.stance = 1.0;
        cands.push_back({a, 0.6 + dot(up, desired) * 0.3, 1});
    }
    // Sample directions for an emergency escape, including tangential slides.
    for (int i = 0; i < 16; ++i) {
        double ang = (2.0 * kPi * i) / 16.0;
        Vec2 d{std::cos(ang), std::sin(ang)};
        Vec2 probe = me.pos + d * 1.5;
        if (w.ground_margin(probe) < 0.35) continue;
        if (w.body_blocked(me.pos + d * 0.9, 0.05)) continue;
        Action a;
        a.move_x = d.x;
        a.move_y = d.y;
        a.stance = 1.0;
        // reel in a bit while escaping if the ball is dragging us
        if (ball_deep) a.reel_power = 0.92;
        double util = dot(d, desired) * 0.5;
        cands.push_back({a, util, 1});
    }
    // Safer variants of the nominal plan: no whip, half whip.
    if (whip_p > 0.0) {
        Action a = nominal;
        a.whip_power = whip_p * 0.5;
        cands.push_back({a, 0.85, 1});
        Action b = nominal;
        b.whip_power = 0.0;
        b.reel_power = std::max(0.35, reel_p);
        cands.push_back({b, 0.7, 1});
    }
    if (reel_p > 0.0) {
        Action a = nominal;
        a.reel_power = reel_p * 0.5;
        cands.push_back({a, 0.85, 1});
    }

    const int horizon = 12;
    double best_score = -1e18;
    Action best_act = nominal;
    bool nominal_safe = false;
    SimResult nom_res = eval_action(start, nominal, w, r, o.tick, horizon);
    double arena_m_now = o.arena_radius - length(me.pos);
    if (!nom_res.dead && nom_res.min_ground > 0.22 && nom_res.deep_ball_ticks <= 2 &&
        (arena_m_now > 1.9 || nom_res.final_ground > 0.90)) {
        nominal_safe = true;
        best_act = nominal;
    }
    if (embedded) {
        double ex_reel = ((resting && me.stamina < 13.0) || abandon_extract) ? 0.0 : 1.0;
        for (auto& c : cands) {
            c.a.reel_power = ex_reel;
            c.a.stance = 1.0;
            c.a.whip_power = 0.0;
            c.a.whip_x = c.a.whip_y = 0.0;
        }
    }
    if (!nominal_safe || embedded) {
        for (const auto& c : cands) {
            SimResult res = eval_action(start, c.a, w, r, o.tick, horizon);
            double score = 0.0;
            if (res.dead) {
                score = -1000.0 + clamp_val(res.min_ground, -3.0, 0.0) * 5.0;
            } else {
                score = 14.0 * clamp_val(res.min_ground, -1.5, 1.1) +
                        2.0 * clamp_val(res.final_ground, -1.5, 1.5) +
                        1.6 * c.util - 5.0 * res.deep_ball_ticks -
                        0.8 * clamp_val(-res.min_obstacle, 0.0, 2.0);
                if (c.kind == 0) score += 0.8;  // prefer active play when safe enough
            }
            if (score > best_score) {
                best_score = score;
                best_act = c.a;
            }
        }
    }

    // Final anti-embed guard: a ball resting near the floor with no impulse of any kind
    // embeds at the end of the tick. A cheap pop keeps it alive (and costs little).
    if (has_ball && me.embed == "air" && !ball_deep && !edge_emergency && best_act.whip_power <= 0.01 &&
        best_act.reel_power <= 0.01 && bdist >= 2.45 && me.bz < 0.45 && length(me.bvel) < 9.0) {
        Vec2 dir = target ? normalize(target->pos - me.bpos, inward) : inward;
        best_act.whip_x = dir.x;
        best_act.whip_y = dir.y;
        // Enough lift to actually get the ball off the deck for a while, so this does not have
        // to be paid every tick.
        best_act.whip_power = (target && target_dist < 8.6) ? 0.55 : 0.62;
    }

    // If we are off the floor this very tick the engine already eliminated us; nothing to do.
    if (!w.on_ground(me.pos)) return act;
    return Action::sanitized(best_act);
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value msg = chain_json::parse(line);
        std::string t = msg.get_string("t");
        if (t == "init") {
            if (const auto* rv = msg.find("rules"); rv && rv->is_object() && !rv->obj_val.empty())
                rules = Rules::from_json(*rv);
            g_rest = false;
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) {
                act = decide(parse_obs(*obs), rules);
            }
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("act");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            r["turn"] = chain_json::Value::make_int(turn);
            r["act"] = act.to_json();
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
