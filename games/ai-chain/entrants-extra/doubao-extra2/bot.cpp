// AI Chain Arena contestant bot (C++17, protocol: aae-step-1).
//
// Layered decision loop:
//   1. Hard safety: ground-margin field (engine replica), edge/pit braking, void-ball rescue,
//      embedded-ball extraction / grapple.
//   2. Defense: incoming-ball intercept prediction, bracing, perpendicular dodge, ball clash.
//   3. Offense: lightweight forward simulation of our chained ball over candidate whip angles,
//      leading the target's velocity, scoring hits by damage and hazard (edge / wall-crush) alignment.
//   4. Macro: hold ground closer to the origin than the foes (shrink-circle radial advantage),
//      stamina and ball-tempo management, FFA target selection (weak / near-edge foes first).
//
// Compile: g++ -std=c++17 -O2 -Wall -Wextra -Iinclude submission/bot.cpp -o /tmp/bot

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDt = 0.05;
constexpr double kMP = 1.0 + 0.5 * 0.45;   // player effective mass 1.225
constexpr double kMB = 0.95 + 0.5 * 0.45;   // ball effective mass 1.175
constexpr double kHitR = 0.8 + 0.82;        // ball + player contact radius

struct Obs {
    int tick = 0;
    int seat = 0;
    double arena_radius = 14.0;
    std::vector<Platform> platforms;
    std::vector<Platform> pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PlayerState> players;
};

Obs parse_obs(const chain_json::Value& o) {
    Obs v;
    v.tick = static_cast<int>(o.get_int("tick", 0));
    v.seat = static_cast<int>(o.get_int("seat", 0));
    v.arena_radius = o.get_number("arena_radius", 14.0);
    if (const auto* a = o.find("platforms"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            v.platforms.push_back({pv.get_string("kind", "circle"), pv.get_string("role", "island"),
                                   pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                                   pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pits"); a && a->is_array()) {
        for (const auto& pv : a->arr_val) {
            if (!pv.is_object()) continue;
            Vec2 u = normalize({pv.get_number("ux", 1.0), pv.get_number("uy", 0.0)}, {1.0, 0.0});
            v.pits.push_back({pv.get_string("kind", "circle"), "pit",
                              pv.get_number("x"), pv.get_number("y"), pv.get_number("r"),
                              pv.get_number("hx"), pv.get_number("hy"), u.x, u.y});
        }
    }
    if (const auto* a = o.find("pillars"); a && a->is_array()) {
        for (const auto& p : a->arr_val)
            if (p.is_object()) v.pillars.push_back({p.get_number("x"), p.get_number("y"), p.get_number("r", 1.0)});
    }
    if (const auto* a = o.find("walls"); a && a->is_array()) {
        for (const auto& w : a->arr_val)
            if (w.is_object())
                v.walls.push_back({w.get_number("x1"), w.get_number("y1"), w.get_number("x2"),
                                   w.get_number("y2"), w.get_number("r", 0.8)});
    }
    if (const auto* a = o.find("players"); a && a->is_array()) {
        for (const auto& p : a->arr_val) {
            if (!p.is_object()) continue;
            PlayerState st;
            st.seat = static_cast<int>(p.get_int("seat"));
            st.team = static_cast<int>(p.get_int("team"));
            st.alive = p.get_bool("alive", true);
            st.pos = {p.get_number("x"), p.get_number("y")};
            st.vel = {p.get_number("vx"), p.get_number("vy")};
            st.hp = p.get_number("hp", 100.0);
            st.stamina = p.get_number("stamina", 100.0);
            st.stance = p.get_number("stance", 0.5);
            st.slipping = p.get_bool("slipping", false);
            v.players.push_back(st);
        }
    }
    if (const auto* a = o.find("balls"); a && a->is_array()) {
        for (const auto& b : a->arr_val) {
            if (!b.is_object()) continue;
            int owner = static_cast<int>(b.get_int("owner_seat", -1));
            for (auto& pl : v.players) {
                if (pl.seat == owner) {
                    pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                    pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                    pl.ball_z = b.get_number("z", 0.65);
                    pl.ball_vz = b.get_number("vz", 0.0);
                    pl.embed_state = b.get_string("embed", "air");
                    pl.extract_progress = b.get_number("extract", 0.0);
                    break;
                }
            }
        }
    }
    return v;
}

// ---------------------------------------------------------------------------
// Geometry / safety field (mirrors Engine::is_on_ground / ground_margin)
// ---------------------------------------------------------------------------

bool in_any_pit(const Obs& v, const Vec2& p) {
    for (const auto& h : v.pits)
        if (platform_signed_dist(h, p) >= 0.0) return true;
    return false;
}

bool on_ground(const Obs& v, const Vec2& p) {
    if (len2(p) > v.arena_radius * v.arena_radius) return false;
    if (!v.platforms.empty()) {
        bool on_island = false;
        for (const auto& pf : v.platforms) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            if (pf.role == "island") on_island = true;
        }
        return on_island && !in_any_pit(v, p);
    }
    return !in_any_pit(v, p);
}

// Positive = clearance to the nearest ground boundary (outer circle, pit or island edge).
double ground_margin(const Obs& v, const Vec2& p) {
    double m_outer = v.arena_radius - length(p);
    double m_pit_safe = 1e9;
    for (const auto& h : v.pits)
        m_pit_safe = std::min(m_pit_safe, -platform_signed_dist(h, p));
    if (!v.platforms.empty()) {
        double m_island = -1e9;
        double m_bridge = -1e9;
        for (const auto& pf : v.platforms) {
            double sd = platform_signed_dist(pf, p);
            if (pf.role == "bridge") m_bridge = std::max(m_bridge, sd);
            else m_island = std::max(m_island, sd);
        }
        double m_ground = std::max(m_bridge, std::min(m_island, m_pit_safe));
        return std::min(m_outer, m_ground);
    }
    return std::min(m_outer, m_pit_safe);
}

// Clearance to nearest obstacle surface (negative means overlapping).
double obstacle_clearance(const Obs& v, const Vec2& p) {
    double best = 1e9;
    for (const auto& pil : v.pillars)
        best = std::min(best, length(p - Vec2{pil.x, pil.y}) - pil.r);
    for (const auto& w : v.walls)
        best = std::min(best, length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) - w.r);
    return best;
}

bool blocked(const Obs& v, const Vec2& p, double pad) {
    return obstacle_clearance(v, p) < pad;
}

// Check that moving in direction d from me keeps us on solid ground and out of obstacles.
bool move_is_safe(const Obs& v, const PlayerState& me, const Vec2& d, double margin_need, double obs_pad) {
    Vec2 q1 = me.pos + me.vel * 0.15 + d * 0.75;
    Vec2 q2 = me.pos + me.vel * 0.30 + d * 1.35;
    if (ground_margin(v, q1) < margin_need || ground_margin(v, q2) < margin_need + 0.12) return false;
    if (blocked(v, q1, obs_pad) || blocked(v, q2, obs_pad)) return false;
    return true;
}

// Persistent per-process combat memory (decide() runs sequentially, one tick at a time).
struct Memory {
    int embed_ticks = 0;
    int rescue_ticks = 0;
    int grapple_ticks = 0;
    Vec2 last_move{0.0, 0.0};
    int last_move_age = 99;
};
Memory g_mem;

// Pick a safe movement direction closest to desired; inward bias keeps us off edges.
// Never returns zero while a ground-bearing direction exists: freezing on a shrinking
// island while every strict check fails is a guaranteed cliff death (seen in P3/m12).
Vec2 safe_dir(const Obs& v, const PlayerState& me, const Vec2& desired, double r) {
    Vec2 want = normalize(desired, normalize(-me.pos, {1.0, 0.0}));
    if (len2(want) < 1e-6) want = normalize(-me.pos, {1.0, 0.0});
    // Hysteresis: blend in the previously committed heading so that borderline scans do
    // not flip-flop between opposite sectors every tick (observed: 300-tick full stall).
    if (g_mem.last_move_age < 6 && len2(g_mem.last_move) > 0.1)
        want = normalize(want * 0.65 + g_mem.last_move * 0.55, want);
    if (move_is_safe(v, me, want, 0.5, r * 0.9)) return want;
    Vec2 best = {0.0, 0.0};
    double best_score = -1e9;
    // Tier 1-2: strict margin scans.
    for (int round = 0; round < 2; ++round) {
        double need = (round == 0) ? 0.5 : 0.12;
        for (int i = 0; i < 24; ++i) {
            double ang = kPi * 2.0 * (static_cast<double>(i) / 24.0);
            Vec2 c = {std::cos(ang), std::sin(ang)};
            if (!move_is_safe(v, me, c, need, r * 0.9)) continue;
            Vec2 q2 = me.pos + me.vel * 0.30 + c * 1.35;
            double sc = dot(c, want) * 2.0 + ground_margin(v, q2) * 0.12 -
                        0.05 * length(me.pos + c * 1.35) / std::max(1.0, v.arena_radius);
            if (sc > best_score) { best_score = sc; best = c; }
        }
        if (best_score > -1e8) return best;
    }
    // Tier 3: relaxed -- just require solid ground and no obstacle at a short probe.
    for (int i = 0; i < 24; ++i) {
        double ang = kPi * 2.0 * (static_cast<double>(i) / 24.0);
        Vec2 c = {std::cos(ang), std::sin(ang)};
        Vec2 q = me.pos + me.vel * 0.10 + c * 0.55;
        if (!on_ground(v, q) || blocked(v, q, r * 0.7)) continue;
        double sc = dot(c, want) * 2.0 + ground_margin(v, q) * 0.25;
        if (sc > best_score) { best_score = sc; best = c; }
    }
    if (best_score > -1e8) return best;
    // Tier 4: every probe fails (already at the lip): move toward the single most solid point.
    for (int i = 0; i < 24; ++i) {
        double ang = kPi * 2.0 * (static_cast<double>(i) / 24.0);
        Vec2 c = {std::cos(ang), std::sin(ang)};
        Vec2 q = me.pos + c * 0.5;
        double sc = ground_margin(v, q) * 3.0 + dot(c, want);
        if (sc > best_score) { best_score = sc; best = c; }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Ball forward simulation for whip aiming (engine-equations approximation, 2D chain)
// ---------------------------------------------------------------------------

struct ShotResult {
    double score = -1e9;
    double approach = 1e9;
    bool valid_hit = false;
    double hit_vrel = 0.0;
    int hit_tick = -1;
};

struct AimTarget {
    Vec2 pos;
    Vec2 vel;
    double vel_keep = 0.75;  // fraction of velocity assumed retained
    double radius = kHitR;
    double min_vrel = 6.0;
};

ShotResult simulate_shot(const Obs& v, const PlayerState& me, const AimTarget& tgt,
                         Vec2 wdir, double power, int horizon) {
    ShotResult out;
    Vec2 bp = me.ball_pos;
    Vec2 bv = me.ball_vel;
    double bz = me.ball_z;
    double vz = me.ball_vz;
    const Vec2 body = me.pos;
    double penalty = 0.0;
    const double air_f = std::pow(1.0 - 0.25 * 0.0125, 4.0);
    const double ground_f = std::pow(1.0 - 6.5 * 0.0125, 4.0);

    for (int t = 1; t <= horizon; ++t) {
        // Per-tick whip impulse (ball only; our braced body is treated as nearly stationary).
        bv += wdir * (72.0 * power * kDt / kMB);
        double lift_scale = (bz <= 1.35 - 0.45) ? 1.0 : clamp_val((1.35 - bz) / 0.45, 0.0, 1.0);
        vz += 36.0 * power * kDt * lift_scale;

        bv = bv * air_f;
        bp += bv * kDt;

        double vh = length(bv);
        double swing_lift = std::min(16.0 * 0.62, 0.038 * vh * vh);
        vz += (swing_lift - 16.0) * kDt;
        bz += vz * kDt;
        if (bz > 1.35) { bz = 1.35; if (vz > 0.0) vz = 0.0; }
        bool ground = on_ground(v, bp);
        if (ground) {
            if (bz <= 0.0) {
                bz = 0.0;
                if (vz < -3.0) vz = -vz * 0.20;
                else vz = 0.0;
            }
            if (bz <= 0.04) bv = bv * ground_f;  // heavy ground drag
        }

        // Ball-obstacle interaction: fast impact embeds (shot dead), slow impact reflects.
        bool dead = false;
        for (const auto& pil : v.pillars) {
            Vec2 d = bp - Vec2{pil.x, pil.y};
            double dist = length(d);
            double min_d = pil.r + 0.8;
            if (dist < min_d) {
                Vec2 nrm = normalize(d, {1.0, 0.0});
                if (dot(bv, nrm) < 0.0) {
                    if (-dot(bv, nrm) >= 13.0) { dead = true; break; }
                    bv -= nrm * (1.85 * dot(bv, nrm));
                }
                bp = Vec2{pil.x, pil.y} + nrm * min_d;
            }
        }
        if (!dead) {
            for (const auto& w : v.walls) {
                Vec2 q = closest_on_segment(bp, {w.x1, w.y1}, {w.x2, w.y2});
                Vec2 d = bp - q;
                double dist = length(d);
                double min_d = w.r + 0.8;
                if (dist < min_d) {
                    Vec2 nrm = normalize(d, {1.0, 0.0});
                    if (dot(bv, nrm) < 0.0) {
                        if (-dot(bv, nrm) >= 13.0) { dead = true; break; }
                        bv -= nrm * (1.85 * dot(bv, nrm));
                    }
                    bp = q + nrm * min_d;
                }
            }
        }
        if (dead) { out.score = -100.0 - t; return out; }
        // Soft penalties: grazing obstacles wraps/deflects the chain, low balls over void fall.
        double obs_clear = 1e9;
        for (const auto& pil : v.pillars)
            obs_clear = std::min(obs_clear, length(bp - Vec2{pil.x, pil.y}) - pil.r);
        for (const auto& w : v.walls)
            obs_clear = std::min(obs_clear, length(bp - closest_on_segment(bp, {w.x1, w.y1}, {w.x2, w.y2})) - w.r);
        if (obs_clear < 1.05) penalty += 14.0 * (1.05 - obs_clear);
        if (!on_ground(v, bp) && bz < 0.25) penalty += 10.0;

        // 3D chain length constraint (horizontal projection).
        double dz = bz - 0.85;
        double lmax_h = std::sqrt(std::max(0.0, 6.5 * 6.5 - dz * dz));
        Vec2 d = bp - body;
        double hd = length(d);
        if (hd > lmax_h && hd > 1e-6) {
            Vec2 nrm = d / hd;
            bp = body + nrm * lmax_h;
            double vr = dot(bv, nrm);
            if (vr > 0.0) bv -= nrm * (vr * 0.96);
        }

        Vec2 e = tgt.pos + tgt.vel * (t * kDt) * tgt.vel_keep;
        double approach = length(bp - e);
        out.approach = std::min(out.approach, approach);
        if (!out.valid_hit && approach <= tgt.radius) {
            Vec2 nrm = normalize(e - bp, {1.0, 0.0});
            Vec2 tvel = tgt.vel * tgt.vel_keep;
            double vrel = dot(bv - tvel, nrm);
            if (vrel >= tgt.min_vrel) {
                out.valid_hit = true;
                out.hit_vrel = vrel;
                out.hit_tick = t;
                double score = 120.0 - t * 1.5 + vrel * 1.5 - penalty;
                // Hazard alignment: what is directly behind the target along the hit?
                Vec2 behind = e + nrm * 2.2;
                if (ground_margin(v, behind) <= 0.15) score += 28.0;       // knock-off opportunity
                if (obstacle_clearance(v, behind) < 1.25) score += 18.0;   // wall-crush opportunity
                out.score = score;
                return out;
            }
        }
    }
    out.score = 30.0 - out.approach * 9.0 - penalty;
    return out;
}

// ---------------------------------------------------------------------------
// Threat detection: enemy ball on a collision course with our body.
// ---------------------------------------------------------------------------

struct Threat {
    int seat = -1;
    double t_hit = 1e9;
    bool confirmed = false;  // quadratic intercept predicts an actual hit
    Vec2 ball_pos{0, 0};
    Vec2 ball_vel{0, 0};
};

Threat detect_threat(const Obs& v, const PlayerState& me) {
    Threat best;
    for (const auto& p : v.players) {
        if (!p.alive || p.seat == me.seat || p.team == me.team) continue;
        if (p.embed_state != "air" || p.ball_z < -0.65) continue;
        Vec2 d = p.ball_pos - me.pos;
        Vec2 rv = p.ball_vel - me.vel;
        double a = len2(rv);
        if (a < 1e-6) continue;
        double b = 2.0 * dot(d, rv);
        double c = len2(d) - 1.75 * 1.75;
        double disc = b * b - 4.0 * a * c;
        double t = -1.0;
        bool confirmed = false;
        if (disc >= 0.0 && b <= 0.0) {
            double tq = (-b - std::sqrt(disc)) / (2.0 * a);
            if (tq >= 0.0) { t = tq; confirmed = true; }
        }
        // Fallback for curved / re-aimed / chain-wrapped shots: any fast-closing
        // nearby ball, and any high-speed ball already inside 5.5 m.
        double dist = length(d);
        double closing = -dot(rv, normalize(d, {1.0, 0.0}));
        if (t < 0.0 && dist < 4.5 && closing > 3.0) t = dist / std::max(1.0, length(rv));
        if (t < 0.0 && dist < 5.5 && length(p.ball_vel) >= 7.0 && closing > 1.0)
            t = dist / std::max(1.0, length(rv));
        if (t >= 0.0 && t < 0.95 && t < best.t_hit) {
            best = {p.seat, t, confirmed, p.ball_pos, p.ball_vel};
        }
    }
    return best;
}

const PlayerState* find_me(const Obs& v) {
    for (const auto& p : v.players)
        if (p.seat == v.seat) return &p;
    return nullptr;
}

// Enemy worth attacking: close, hurt, or standing near a hazard.
const PlayerState* pick_target(const Obs& v, const PlayerState& me) {
    const PlayerState* best = nullptr;
    double best_s = 1e9;
    for (const auto& p : v.players) {
        if (!p.alive || p.seat == me.seat || p.team == me.team) continue;
        double dist = length(p.pos - me.pos);
        double s = dist - (100.0 - p.hp) * 0.035;
        if (ground_margin(v, p.pos) < 1.7) s -= 6.0;
        if (p.slipping) s -= 3.0;
        if (s < best_s) { best_s = s; best = &p; }
    }
    return best;
}

Action decide_inner(const Obs& v, const Rules& rules) {
    Action a;
    const PlayerState* me_ptr = find_me(v);
    if (!me_ptr || !me_ptr->alive) return a;
    const PlayerState& me = *me_ptr;

    double my_margin = ground_margin(v, me.pos);
    double speed = length(me.vel);
    Vec2 inward = normalize(-me.pos, {1.0, 0.0});
    double bdist = length(me.ball_pos - me.pos);
    Vec2 ball_dir = normalize(me.ball_pos - me.pos, inward);

    // Predicted ground margin if we keep drifting with current velocity.
    double drift_margin = ground_margin(v, me.pos + me.vel * 0.30);
    bool edge_danger = my_margin < 1.7 || drift_margin < 0.45 ||
                       length(me.pos) > v.arena_radius - 2.0;
    // Narrow peaks/bridges rarely offer 2 m of margin; gating all offense on it made us
    // camp passively for whole matches (P4/m12: 486 move-only ticks). 1.4 m still leaves
    // room for one dodge step while letting the weapon work.
    double safety_floor = (me.hp < 45.0) ? 1.8 : 1.4;

    Threat threat = detect_threat(v, me);

    // ---------------------------------------------------------------
    // 1. Embedded ball: survive first, then grapple inward or extract.
    //    Being anchored too long is a death sentence, so every branch must
    //    either move us to safety or make extraction progress.
    // ---------------------------------------------------------------
    if (me.embed_state != "air") {
        ++g_mem.embed_ticks;
        // 1a. Incoming hammer while anchored: brace and dodge (extract can wait).
        //     Only confirmed intercepts interrupt extraction; heuristic calls just brace.
        if (threat.seat >= 0 && threat.t_hit < 0.7 &&
            (threat.confirmed || threat.t_hit < 0.4)) {
            Vec2 rv_n = normalize(threat.ball_vel, {1.0, 0.0});
            Vec2 perp = {-rv_n.y, rv_n.x};
            Vec2 dodge = ground_margin(v, me.pos + perp * 1.4) >= ground_margin(v, me.pos - perp * 1.4)
                             ? perp : -perp;
            if (my_margin < 1.6) dodge = inward;
            Vec2 mv = safe_dir(v, me, dodge, rules.player_radius);
            a.move_x = mv.x; a.move_y = mv.y;
            a.stance = 1.0;
            // Keep extraction progressing even while dodging: an anchored ball is the
            // bigger danger, and the engine itself zeroes reel while slipping.
            if (!me.slipping) a.reel_power = 1.0;
            g_mem.grapple_ticks = 0;
            return a;
        }
        // 1b. About to slide off: plant and stabilize, keep the ball anchored.
        // A light-stance grapple while slipping accelerates uncapped and has thrown
        // us clean off islands before, so never grapple during a slip -- brace only.
        if (me.slipping || speed > 6.0 || my_margin < 1.0) {
            Vec2 mv = safe_dir(v, me, normalize(-me.vel * 0.8 + inward * 0.5, inward), rules.player_radius);
            a.move_x = mv.x; a.move_y = mv.y;
            a.stance = 1.0;
            g_mem.grapple_ticks = 0;
            return a;
        }
        double anchor_margin = ground_margin(v, me.ball_pos);
        bool ball_inward = dot(ball_dir, inward) > 0.05;  // anchor lies closer to center
        // Full grapple path must stay on solid ground (bridges count) and clear of obstacles.
        bool path_ok = on_ground(v, me.ball_pos);
        if (path_ok) {
            for (double d = 1.2; d < bdist - 0.4; d += 1.2) {
                Vec2 q = me.pos + ball_dir * d;
                if (ground_margin(v, q) < 0.85 || blocked(v, q, rules.player_radius * 0.75)) { path_ok = false; break; }
            }
        }
        // Grapple is now an EXCEPTIONAL escape: critically tight footing, anchor clearly
        // safer and inward, far enough that the 14 m/s extraction pop would be dangerous.
        // It is time-capped so it can never strand us anchored again (the 131-tick bug).
        bool grapple_ok = my_margin < 1.2 && ball_inward && anchor_margin > my_margin + 0.8 &&
                          bdist > 3.5 && path_ok && speed <= 4.0 && g_mem.grapple_ticks < 20;
        if (grapple_ok) {
            ++g_mem.grapple_ticks;
            Vec2 mv = safe_dir(v, me, ball_dir, rules.player_radius);
            a.move_x = mv.x; a.move_y = mv.y;
            a.stance = 0.15;
            // Emit reel regardless of current stance: braced ticks build extraction, light
            // ticks grapple-pull -- either way the anchor situation makes progress.
            double grapple_p = clamp_val(0.8 - std::max(0.0, speed - 2.0) * 0.18, 0.35, 0.8);
            a.reel_power = grapple_p;
            return a;
        }
        g_mem.grapple_ticks = 0;
        // Default policy: BRACED EXTRACTION. An 0.4 s extraction is the fastest way to get
        // the weapon back; sitting anchored while enemies farm us is the bigger danger than
        // the pop, so extract on every non-slipping tick regardless of local margin.
        bool can_extract = !me.slipping;
        Vec2 reposition = (my_margin < 2.0)
                              ? inward
                              : normalize(ball_dir * 0.5 + inward * 0.8, inward);
        Vec2 mv = safe_dir(v, me, edge_danger ? inward : reposition, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 0.92;
        a.reel_power = can_extract ? 1.0 : 0.0;
        return a;
    }
    g_mem.embed_ticks = 0;
    g_mem.grapple_ticks = 0;

    // ---------------------------------------------------------------
    // 2. Void-ball rescue: start early, before the hanging weight builds.
    // ---------------------------------------------------------------
    bool ball_over_void = !on_ground(v, me.ball_pos);
    bool ball_fleeing = dot(me.ball_vel, ball_dir) > 1.0;  // moving farther from us
    bool edge_skim = ground_margin(v, me.ball_pos) < 0.9 && bdist > 3.2 && me.ball_z < 0.8;
    bool void_drop = me.ball_z < -0.15 ||
                     (ball_over_void && (me.ball_z < 0.5 || bdist > 5.0 || ball_fleeing)) ||
                     edge_skim;
    if (void_drop) g_mem.rescue_ticks = 8;
    else if (g_mem.rescue_ticks > 0) --g_mem.rescue_ticks;
    if (void_drop || (g_mem.rescue_ticks > 0 && edge_skim)) {
        Vec2 away = normalize(me.pos - me.ball_pos, inward);
        Vec2 mv = safe_dir(v, me, normalize(away * 0.55 + inward * 0.65, inward), rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 1.0;
        double next_stance = std::min(1.0, me.stance + rules.stance_change_rate_per_sec / rules.tick_hz);
        double grip_est = lerp(rules.grip_light, rules.grip_braced, next_stance);
        double reel_p = clamp_val((grip_est - 24.0) / rules.reel_max_impulse, 0.0, 1.0);
        // High ball: safe to reel hard; deep hanging ball: gentler so hang-drag + reel cannot
        // exceed braced grip and make us slide.
        double cap = (me.ball_z < -0.15 || edge_danger) ? 0.45 : (me.ball_z < 0.0 ? 0.6 : 0.85);
        reel_p = std::min(reel_p, cap);
        if (me.slipping) reel_p = 0.0;
        a.reel_power = reel_p;
        return a;
    }

    // ---------------------------------------------------------------
    // 3. Immediate self danger: slipping / sliding toward an edge.
    // ---------------------------------------------------------------
    if (me.slipping || speed > 6.5 || (edge_danger && speed > 2.5)) {
        Vec2 brake = normalize(-me.vel * 0.8 + inward * 0.35, inward);
        Vec2 mv = safe_dir(v, me, brake, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 1.0;
        // Keep the ball from making the slip worse.
        if (!me.slipping && bdist > 5.0 && ground_margin(v, me.pos + ball_dir * 1.4) > 0.7)
            a.reel_power = 0.35;
        return a;
    }

    // ---------------------------------------------------------------
    // 4. Incoming hammer: brace, dodge perpendicular, clash if able.
    // ---------------------------------------------------------------
    if (threat.seat >= 0) {
        Vec2 rv_n = normalize(threat.ball_vel, {1.0, 0.0});
        Vec2 perp = {-rv_n.y, rv_n.x};
        Vec2 opt1 = perp;
        Vec2 opt2 = -perp;
        double m1 = ground_margin(v, me.pos + opt1 * 1.4 + me.vel * 0.2);
        double m2 = ground_margin(v, me.pos + opt2 * 1.4 + me.vel * 0.2);
        Vec2 dodge = (m1 >= m2) ? opt1 : opt2;
        Vec2 mv = safe_dir(v, me, edge_danger ? inward : dodge, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 1.0;
        // Try to intercept the incoming ball with ours (clash) when impact is imminent.
        if (threat.t_hit < 0.45 && me.stamina > 12.0 && bdist < 5.5) {
            AimTarget tgt;
            tgt.pos = threat.ball_pos;
            tgt.vel = threat.ball_vel;
            tgt.vel_keep = 1.0;
            tgt.radius = 1.6;
            tgt.min_vrel = 3.0;
            ShotResult best;
            Vec2 best_dir = {0.0, 0.0};
            for (int i = 0; i < 30; ++i) {
                double ang = kPi * 2.0 * (static_cast<double>(i) / 30.0);
                Vec2 wdir = {std::cos(ang), std::sin(ang)};
                ShotResult r = simulate_shot(v, me, tgt, wdir, 0.85, std::min(14, 5 + static_cast<int>(threat.t_hit / kDt)));
                if (r.valid_hit && r.score > best.score) { best = r; best_dir = wdir; }
            }
            if (best.valid_hit) {
                a.whip_x = best_dir.x; a.whip_y = best_dir.y;
                a.whip_power = 0.85;
            }
        }
        return a;
    }

    const PlayerState* foe = pick_target(v, me);
    double foe_dist = foe ? length(foe->pos - me.pos) : 1e9;
    bool sudden_death = v.tick >= 700;

    // ---------------------------------------------------------------
    // 4b. Low-HP disengage: survival is worth more than a risky trade.
    // ---------------------------------------------------------------
    if (me.hp < 40.0 && foe && !sudden_death) {
        Vec2 away = normalize(me.pos - foe->pos, inward);
        Vec2 desired = normalize(away * 1.2 + inward * 0.4, inward);
        Vec2 mv = safe_dir(v, me, desired, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 1.0;
        if (bdist > 3.5 && ground_margin(v, me.pos + ball_dir * 1.4) > 0.7 && me.stamina > 10.0)
            a.reel_power = 0.5;
        return a;
    }
    // In sudden death no point has a large margin anymore; the origin is the only safe zone.
    bool can_engage = foe && foe_dist <= 9.5 && obstacle_clearance(v, me.pos) > 1.0 &&
                      (sudden_death || my_margin > safety_floor);

    // ---------------------------------------------------------------
    // 5. Offense: predictive whip through a forward ball simulation.
    // ---------------------------------------------------------------
    if (can_engage && me.stamina > 10.0) {
        AimTarget tgt;
        tgt.pos = foe->pos;
        tgt.vel = foe->vel;
        tgt.vel_keep = 0.75;
        double power = clamp_val(0.6 + foe_dist * 0.035, 0.6, 0.88);
        // A far or already-fast ball (e.g. right after an extraction pop) must not be
        // punched at full force -- it sails past the fight and ground-embeds far away.
        double ball_speed_now = length(me.ball_vel);
        if (bdist > 4.5) power = std::min(power, 0.62);
        if (ball_speed_now > 8.0) power = std::min(power, 0.55);
        int horizon = 26;
        ShotResult best;
        Vec2 best_dir = {0.0, 0.0};
        for (int i = 0; i < 36; ++i) {
            double ang = kPi * 2.0 * (static_cast<double>(i) / 36.0);
            Vec2 wdir = {std::cos(ang), std::sin(ang)};
            ShotResult r = simulate_shot(v, me, tgt, wdir, power, horizon);
            if (r.score > best.score) { best = r; best_dir = wdir; }
        }
        bool worth = best.valid_hit || best.approach < 2.05;
        // Footwork: keep ideal spacing, stay on the center side of the fight.
        Vec2 to_foe = normalize(foe->pos - me.pos, {1.0, 0.0});
        Vec2 desired;
        if (sudden_death) {
            // Cling to the origin: knockback then carries foes outward, not us.
            desired = inward * 1.35 + to_foe * 0.25;
        } else if (foe_dist > 7.2) desired = to_foe;
        else if (foe_dist < 3.1) desired = -to_foe * 0.85 + inward * 0.3;
        else {
            Vec2 strafe = {-to_foe.y, to_foe.x};
            desired = strafe * 0.7 + inward * 0.35;
        }
        if (edge_danger) desired = inward;
        Vec2 mv = safe_dir(v, me, desired, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 0.92;
        if (worth && me.stamina > (best.valid_hit ? 10.0 : 22.0)) {
            a.whip_x = best_dir.x; a.whip_y = best_dir.y;
            a.whip_power = power;
        }
        return a;
    }

    // ---------------------------------------------------------------
    // 6. Ball tempo: retrieve a distant / resting ball, keep it aloft.
    //    The shrinking circle makes a far ball increasingly dangerous, so the
    //    keep-distance tightens as the arena does; any reel also blocks ground embed.
    //    Skip all tempo tricks when the footing is tight: macro movement comes first.
    // ---------------------------------------------------------------
    if (my_margin < 1.75) {
        Vec2 mv = safe_dir(v, me, inward, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 0.9;
        return a;
    }
    double ball_speed = length(me.ball_vel);
    double keep_dist = clamp_val(v.arena_radius * 0.42, 3.2, 4.9);
    if (sudden_death) keep_dist = 3.0;
    bool reel_path_safe = ground_margin(v, me.pos + ball_dir * 1.5) > 0.65;
    if (bdist > keep_dist && ball_speed < 5.5 && reel_path_safe && me.stamina > 12.0) {
        Vec2 mv = safe_dir(v, me, edge_danger ? inward : Vec2{0.0, 0.0}, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 0.88;
        a.reel_power = 0.62;
        return a;
    }
    // Anti-embed: a ball about to settle far enough to anchor would lock us out of attacks.
    if (on_ground(v, me.ball_pos) && me.ball_z <= 0.35 && me.ball_vz < 0.8 && bdist > 2.2 &&
        ball_speed < 6.0 && me.stamina > 10.0 && reel_path_safe) {
        a.stance = 0.85;
        a.reel_power = me.slipping ? 0.2 : 0.32;
        Vec2 mv = safe_dir(v, me, edge_danger ? inward : Vec2{0.0, 0.0}, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        return a;
    }
    if (me.ball_z <= 0.12 && me.ball_vz < 0.6 && bdist > 2.4 && me.stamina > 18.0 && !edge_danger) {
        // Tangential whip keeps the heavy ball airborne and ready instead of embedding.
        Vec2 tang = {-ball_dir.y, ball_dir.x};
        Vec2 mv = safe_dir(v, me, Vec2{0.0, 0.0}, rules.player_radius);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 0.85;
        a.whip_x = tang.x; a.whip_y = tang.y;
        a.whip_power = 0.45;
        return a;
    }

    // ---------------------------------------------------------------
    // 7. Macro repositioning: hold central ground, avoid crowds.
    // ---------------------------------------------------------------
    double target_r = clamp_val(v.arena_radius - 3.6, 0.6, 7.0);
    if (sudden_death) target_r = clamp_val(v.arena_radius * 0.4, 0.4, 2.2);
    Vec2 desired = {0.0, 0.0};
    if (length(me.pos) > target_r) desired = inward;
    // Platform/pit edges can be well inside the safe circle: margin drives retreat too.
    // Small outer peaks/bridges never give big margins, so treat <2.8 as "leave now" --
    // camping there for hundreds of ticks with no firing angle is how rank-3 games happen.
    if (my_margin < 2.8) desired = normalize(desired + inward * 1.6, inward);
    if (foe && foe_dist < 3.2) {
        Vec2 away = normalize(me.pos - foe->pos, inward);
        desired = normalize(desired + away * 1.2, inward);
    }
    // No fight available: close the distance on the nearest foe instead of camping the rim.
    if (foe && foe_dist > 6.0 && !edge_danger && my_margin > 1.4)
        desired = normalize(foe->pos - me.pos, desired);
    Vec2 mv = safe_dir(v, me, desired, rules.player_radius);
    a.move_x = mv.x; a.move_y = mv.y;
    // Rivals that survive (Step/Sol/GLM) brace ~95-100% of ticks; a light stance here
    // only makes the next hammer hit throw us farther. Keep a solid braced floor.
    if (edge_danger || me.hp < 60.0 || (foe && foe_dist < 6.0)) a.stance = 0.85;
    else a.stance = 0.55;
    return a;
}

// Outer policy wrapper: enforces the two halftime fixes on top of every inner branch.
//  (A) universal anti-embed: any reel > 0.01 blocks a ground embed, so whenever the ball
//      is slow and resting on the ground at bdist >= 2.4 we top up reel power.
//  (B) sudden-death origin clamp: outside 0.6 * arena_radius the origin is mandatory.
Action decide(const Obs& v, const Rules& rules) {
    Action a = decide_inner(v, rules);
    const PlayerState* me_ptr = find_me(v);
    if (!me_ptr || !me_ptr->alive) return a;
    const PlayerState& me = *me_ptr;

    // Sudden-death origin clamp starts slightly before tick 700 so we already hold the
    // inner zone when the radius begins its 1.2 m/s collapse to zero.
    if (v.tick >= 690) {
        double r = length(me.pos);
        double R = v.arena_radius;
        double inner = std::max(0.55 * R, 0.6);
        if (r > inner || r > R - 0.6) {
            Vec2 inward = normalize(-me.pos, {1.0, 0.0});
            a.move_x = inward.x;
            a.move_y = inward.y;
            a.stance = std::max(a.stance, 0.88);
            // Whip recoil pushes us outward; stop attacking until back inside the zone.
            if (r > inner) {
                a.whip_power = 0.0;
                a.whip_x = 0.0;
                a.whip_y = 0.0;
            }
        }
    }

    if (me.embed_state == "air" && a.whip_power <= 0.01 && me.stamina > 8.0) {
        double bdist = length(me.ball_pos - me.pos);
        double bspeed = length(me.ball_vel);
        Vec2 bdir = normalize(me.ball_pos - me.pos, {1.0, 0.0});
        bool path_safe = ground_margin(v, me.pos + bdir * 1.4) > 0.5;
        // Reeling toward a far ball also pulls US toward it; on tight footing that can
        // drag us off an island edge (post-clash cliff death, P8/m06). Hold the ball in
        // place until our own footing is solid again.
        bool footing_ok = ground_margin(v, me.pos) > 1.8;
        // Ground-rest prevention: trigger BEFORE the ball actually touches down (z<=0.4),
        // since at z=0 the embed settles on the same tick. The engine embeds at bdist>=2.6,
        // so start reeling at 2.2 to keep a safety margin. Gentler while slipping.
        if (me.ball_z <= 0.4 && me.ball_vz < 0.8 && bdist >= 2.2 && bspeed < 6.0 &&
            path_safe && a.reel_power < 0.25) {
            a.reel_power = me.slipping ? 0.2 : 0.3;
            a.stance = std::max(a.stance, 0.72);
        }
        // Far-ball recall: pull it home before it can land far away and anchor us.
        // Gated on our own footing: the reel pull is what dragged us off edges post-clash.
        if (bdist > 3.6 && path_safe && footing_ok && a.reel_power < 0.4) {
            a.reel_power = std::max(a.reel_power, me.slipping ? 0.25 : 0.4);
            a.stance = std::max(a.stance, 0.7);
        }
        // A fully resting ball just inside the embed distance is dead weight: keep it close.
        if (me.ball_z <= 0.1 && bspeed < 1.5 && bdist > 1.8 && path_safe && footing_ok &&
            a.reel_power < 0.2)
            a.reel_power = 0.2;
    }

    // Persist the committed heading for the safe_dir hysteresis next tick.
    Vec2 mv = {a.move_x, a.move_y};
    if (len2(mv) > 0.1) {
        g_mem.last_move = normalize(mv, g_mem.last_move);
        g_mem.last_move_age = 0;
    } else {
        ++g_mem.last_move_age;
    }
    return a;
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
            chain_json::Value::Object r;
            r["t"] = chain_json::Value::make_string("ready");
            r["proto"] = chain_json::Value::make_string("aae-step-1");
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(r))) << '\n' << std::flush;
        } else if (t == "obs") {
            int64_t turn = msg.get_int("turn", 0);
            Action act;
            if (const auto* obs = msg.find("obs"); obs && obs->is_object())
                act = decide(parse_obs(*obs), rules);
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
