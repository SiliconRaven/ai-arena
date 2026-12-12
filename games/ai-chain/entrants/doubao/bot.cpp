// AI Chain Arena contestant bot (C++17, protocol: aae-step-1).
// Strategy pillars:
//   1. Survival first: radius-aware ground margin, pit/edge avoidance, bridge routing between islands.
//   2. Ball safety: preemptive void rescue, embed extraction, keep the hammer aloft to avoid ground embeds.
//   3. Defense: incoming-hammer prediction -> perpendicular dodge, braced grip absorb, or ball clash.
//   4. Offense: lead-intercept whips, edge guards (knock foes off cliffs), wall-crush attempts near obstacles.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double DT = 0.05;  // 20 Hz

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
            bool alive = b.get_bool("alive", true);
            for (auto& pl : v.players) {
                if (pl.seat == owner) {
                    pl.ball_pos = {b.get_number("x"), b.get_number("y")};
                    pl.ball_vel = {b.get_number("vx"), b.get_number("vy")};
                    pl.ball_z = b.get_number("z", 0.65);
                    pl.ball_vz = b.get_number("vz", 0.0);
                    pl.embed_state = b.get_string("embed", "air");
                    pl.extract_progress = b.get_number("extract", 0.0);
                    if (!alive) pl.alive = false;
                    pl.chain_wrap.clear();
                    if (const auto* wr = b.find("wrap"); wr && wr->is_array()) {
                        for (const auto& wp : wr->arr_val) {
                            if (wp.is_array() && wp.arr_val.size() >= 2 &&
                                wp.arr_val[0].is_number() && wp.arr_val[1].is_number()) {
                                pl.chain_wrap.push_back({wp.arr_val[0].num_val, wp.arr_val[1].num_val});
                            }
                        }
                    }
                    break;
                }
            }
        }
    }
    return v;
}

// ---------- geometry ----------

double pit_margin(const Obs& v, const Vec2& p) {
    double m = 1e9;
    for (const auto& h : v.pits) m = std::min(m, -platform_signed_dist(h, p));
    return m;
}

// Mirrors Engine::ground_margin: positive when p is on solid ground, value is clearance to hazard edge.
double ground_margin(const Obs& v, const Vec2& p) {
    double m_outer = v.arena_radius - length(p);
    double m_pit = pit_margin(v, p);
    if (v.platforms.empty()) return std::min(m_outer, m_pit);
    double m_island = -1e9;
    double m_bridge = -1e9;
    for (const auto& pf : v.platforms) {
        double sd = platform_signed_dist(pf, p);
        if (pf.role == "bridge") m_bridge = std::max(m_bridge, sd);
        else m_island = std::max(m_island, sd);
    }
    double m_ground = std::max(m_bridge, std::min(m_island, m_pit));
    return std::min(m_outer, m_ground);
}

bool on_ground(const Obs& v, const Vec2& p) { return ground_margin(v, p) > 0.0; }

bool on_bridge(const Obs& v, const Vec2& p) {
    for (const auto& pf : v.platforms)
        if (pf.role == "bridge" && point_on_platform(p, pf)) return true;
    return false;
}

int platform_at(const Obs& v, const Vec2& p) {
    int best = -1;
    double best_sd = -1e9;
    for (int i = 0; i < static_cast<int>(v.platforms.size()); ++i) {
        double sd = platform_signed_dist(v.platforms[i], p);
        if (sd >= -0.05 && sd > best_sd) { best_sd = sd; best = i; }
    }
    return best;
}

double obstacle_clearance(const Obs& v, const Vec2& p) {
    double m = 1e9;
    for (const auto& pil : v.pillars)
        m = std::min(m, length(p - Vec2{pil.x, pil.y}) - pil.r);
    for (const auto& w : v.walls)
        m = std::min(m, length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) - w.r);
    return m;
}

bool body_blocked(const Obs& v, const Vec2& p, double pad) {
    for (const auto& pil : v.pillars)
        if (length(p - Vec2{pil.x, pil.y}) < pil.r + pad) return true;
    for (const auto& w : v.walls)
        if (length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) < w.r + pad) return true;
    return false;
}

// Distance from segment ab to a pillar/wall surface (negative when penetrating), used for shot blocking.
double seg_obstacle_gap(const Obs& v, const Vec2& a, const Vec2& b) {
    double m = 1e9;
    for (const auto& pil : v.pillars) {
        Vec2 c{pil.x, pil.y};
        Vec2 q = closest_on_segment(c, a, b);
        m = std::min(m, length(c - q) - pil.r);
    }
    for (const auto& w : v.walls) {
        // Capsule: sample the wall segment and measure clearance to the shot segment.
        double d = 1e9;
        for (int k = 0; k <= 6; ++k) {
            double t = static_cast<double>(k) / 6.0;
            Vec2 wp = {w.x1 + (w.x2 - w.x1) * t, w.y1 + (w.y2 - w.y1) * t};
            Vec2 q = closest_on_segment(wp, a, b);
            d = std::min(d, length(wp - q));
        }
        m = std::min(m, d - w.r);
    }
    return m;
}

bool shot_blocked(const Obs& v, const Vec2& from, const Vec2& to, double ball_r) {
    if (length(to - from) < 0.5) return false;
    return seg_obstacle_gap(v, from, to) < ball_r + 0.05;
}

// ---------- platform graph routing (for bridge maps) ----------

std::vector<Vec2> platform_samples(const Platform& pf) {
    std::vector<Vec2> pts;
    auto push = [&](Vec2 p) { pts.push_back(p); };
    push({pf.x, pf.y});
    if (pf.kind == "circle") {
        for (int k = 0; k < 10; ++k) {
            double a = 2.0 * PI * k / 10.0;
            push({pf.x + std::cos(a) * pf.r, pf.y + std::sin(a) * pf.r});
        }
    } else {
        Vec2 u{pf.ux, pf.uy}, e{-pf.uy, pf.ux};
        for (double sx : {-1.0, 0.0, 1.0})
            for (double sy : {-1.0, 0.0, 1.0})
                push(Vec2{pf.x, pf.y} + u * (sx * pf.hx) + e * (sy * pf.hy));
    }
    return pts;
}

struct Router {
    std::vector<std::vector<int>> adj;
    std::vector<Vec2> center;
    int n = 0;

    Router() = default;

    explicit Router(const Obs& v) {
        n = static_cast<int>(v.platforms.size());
        adj.assign(n, {});
        center.resize(n);
        std::vector<std::vector<Vec2>> samples(n);
        for (int i = 0; i < n; ++i) {
            center[i] = {v.platforms[i].x, v.platforms[i].y};
            samples[i] = platform_samples(v.platforms[i]);
        }
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                bool linked = false;
                for (const Vec2& p : samples[i])
                    if (platform_signed_dist(v.platforms[j], p) > -2.3) { linked = true; break; }
                if (!linked)
                    for (const Vec2& p : samples[j])
                        if (platform_signed_dist(v.platforms[i], p) > -2.3) { linked = true; break; }
                if (linked) { adj[i].push_back(j); adj[j].push_back(i); }
            }
        }
    }

    // Next waypoint toward target point; empty when already on the target platform or unreachable.
    Vec2 waypoint(const Obs& v, const Vec2& from, const Vec2& target) const {
        int a = platform_at(v, from);
        int b = platform_at(v, target);
        if (a < 0 || b < 0 || a == b) return {0.0, 0.0};
        std::vector<int> prev(n, -1);
        std::queue<int> q;
        q.push(a);
        prev[a] = a;
        while (!q.empty()) {
            int cur = q.front(); q.pop();
            if (cur == b) break;
            for (int nx : adj[cur]) {
                if (prev[nx] >= 0) continue;
                prev[nx] = cur;
                q.push(nx);
            }
        }
        if (prev[b] < 0) return {0.0, 0.0};
        int cur = b;
        while (prev[cur] != a) cur = prev[cur];
        return center[cur];
    }
};

// ---------- memory ----------

struct Memory {
    int orbit_sign = 1;
    int last_whip_tick = -999;
    Vec2 anchor{0.0, 0.0};
    bool have_anchor = false;
    int anchor_tick = -999;
    bool router_ready = false;
    Router router;
    Vec2 last_move{0.0, 0.0};
    bool have_last_move = false;
};

// ---------- movement ----------

// Extra clearance demanded from hazard pits (lava/ice holes/quicksand): a 3 cm lip drift is enough
// to die, so never plan a step whose near-term path enters this radius of a pit edge.
double pit_clearance(const Obs& v, const Vec2& p) {
    double m = 1e9;
    for (const auto& h : v.pits) m = std::min(m, -platform_signed_dist(h, p));
    return m;
}

bool move_ok(const Obs& v, const PlayerState& me, const Vec2& dir, double dist,
             double m1 = 0.85, double m2 = 1.05) {
    Vec2 p1 = me.pos + me.vel * 0.22 + dir * dist * 0.6;
    Vec2 p2 = me.pos + me.vel * 0.38 + dir * dist * 1.15;
    if (ground_margin(v, p1) < m1 || ground_margin(v, p2) < m2) return false;
    if (!v.pits.empty() && (pit_clearance(v, p1) < 0.55 || pit_clearance(v, p2) < 0.55))
        return false;
    if (body_blocked(v, p1, 0.78)) return false;
    return true;
}

// Returns a safe unit-ish move direction closest to desired; never zero unless truly stuck.
// When already near an edge, relax the margin gates so an inward step is not rejected for having
// a low (but improving) intermediate margin, and bias toward last tick's move to avoid oscillation.
Vec2 safe_move(const Obs& v, const PlayerState& me, const Vec2& desired, double dist = 1.5,
               Memory* mem = nullptr) {
    Vec2 want = normalize(desired, {0.0, 0.0});
    double here = ground_margin(v, me.pos);
    // Near a rim/pit, relax the lookahead gates so inward steps are never rejected (the candidate
    // itself is still checked against the relaxed margin and explicit pit clearance).
    double m1 = here < 1.6 ? 0.3 : 0.85;
    double m2 = here < 1.6 ? 0.45 : 1.05;
    Vec2 prev = (mem && mem->have_last_move) ? normalize(mem->last_move, {0.0, 0.0}) : Vec2{0.0, 0.0};
    auto ok = [&](const Vec2& d) { return move_ok(v, me, d, dist, m1, m2); };
    if (len2(want) > 1e-6 && ok(want)) {
        if (mem) { mem->last_move = want; mem->have_last_move = true; }
        return want;
    }
    if (len2(prev) > 1e-6 && ok(prev) && dot(prev, want) > -0.2) {
        return prev;  // keep momentum: do not flip to an opposite rim direction
    }
    Vec2 best = normalize(-me.pos, {1.0, 0.0});
    double best_score = -1e9;
    for (int i = 0; i < 32; ++i) {
        double ang = 2.0 * PI * i / 32.0;
        Vec2 c{std::cos(ang), std::sin(ang)};
        if (!ok(c)) continue;
        double sc = dot(c, want) - 0.18 * length(me.pos + c * 1.5) / std::max(1.0, v.arena_radius)
                    + 0.05 * ground_margin(v, me.pos + c * 1.2);
        if (len2(prev) > 1e-6) sc += 0.22 * dot(c, prev);  // hysteresis against per-tick flips
        if (sc > best_score) { best_score = sc; best = c; }
    }
    if (best_score < -1e8) {
        // Last resort: pick the direction maximizing the ground/pit margin of the next point.
        double best_margin = -1e9;
        for (int i = 0; i < 32; ++i) {
            double ang = 2.0 * PI * i / 32.0;
            Vec2 c{std::cos(ang), std::sin(ang)};
            Vec2 p1 = me.pos + me.vel * 0.15 + c * 0.6;
            if (body_blocked(v, p1, 0.75)) continue;
            double mg = ground_margin(v, p1);
            if (!v.pits.empty()) mg = std::min(mg, pit_clearance(v, p1));
            if (mg > best_margin) { best_margin = mg; best = c; }
        }
    }
    if (mem) { mem->last_move = best; mem->have_last_move = true; }
    return best;
}

// Worst ground margin along a coasting slide from p with velocity v (slip drag is weak, so a pure
// velocity line over ~0.7 s is a conservative prediction of where an uncontrolled slide ends).
double slide_path_margin(const Obs& v, const Vec2& p, const Vec2& vel) {
    double worst = ground_margin(v, p);
    if (length(vel) < 0.5) return worst;
    for (int k = 1; k <= 10; ++k) {
        double t = 0.07 * k;
        worst = std::min(worst, ground_margin(v, p + vel * t));
    }
    return worst;
}

// Pick a robust interior anchor point: solid margin, obstacle clearance, away from the outer circle.
Vec2 choose_anchor(const Obs& v, const PlayerState& me, const std::vector<const PlayerState*>& foes) {
    Vec2 cands[1 + 3 * 8];
    int nc = 0;
    cands[nc++] = {0.0, 0.0};
    for (double rad : {2.2, 3.6, 5.0}) {
        for (int k = 0; k < 8; ++k) {
            double a = 2.0 * PI * k / 8.0 + rad;
            cands[nc++] = {std::cos(a) * rad, std::sin(a) * rad};
        }
    }
    Vec2 best = me.pos;
    double best_score = -1e9;
    double anchor_floor = v.pits.size() >= 3 ? 1.65 : 1.25;
    for (int i = 0; i < nc; ++i) {
        Vec2 p = cands[i];
        double gm = ground_margin(v, p);
        if (gm < anchor_floor) continue;
        double oc = obstacle_clearance(v, p);
        if (oc < 0.75) continue;
        double score = gm * 0.35 - length(p) * 0.18 + std::min(2.0, oc) * 0.15;
        double foe_pen = 0.0;
        for (const PlayerState* f : foes) {
            double d = length(f->pos - p);
            if (d < 3.2) foe_pen += (3.2 - d) * 0.5;
        }
        score -= foe_pen;
        if (score > best_score) { best_score = score; best = p; }
    }
    return best;
}

// ---------- main decision ----------

Action decide(const Obs& v, const Rules& rules, Memory& mem) {
    Action a;
    const PlayerState* mep = nullptr;
    for (const auto& p : v.players)
        if (p.seat == v.seat) { mep = &p; break; }
    if (!mep || !mep->alive) return a;
    const PlayerState& me = *mep;

    std::vector<const PlayerState*> foes;
    for (const auto& p : v.players)
        if (p.alive && p.seat != me.seat && p.team != me.team) foes.push_back(&p);

    const double chain = rules.chain_length;
    const double my_gm = ground_margin(v, me.pos);
    // Pit-heavy maps (ice holes, lava pools): a fast knockback into a hole is un-survivable, so
    // keep a wider personal margin from every hazard instead of hugging the rim while orbiting.
    bool pit_heavy = static_cast<int>(v.pits.size()) >= 3;
    double margin_floor = pit_heavy ? 2.1 : 1.7;
    bool edge_danger = my_gm < margin_floor || length(me.pos) > v.arena_radius - 2.1;
    bool bridge = on_bridge(v, me.pos);
    double next_stance = std::min(1.0, me.stance + rules.stance_change_rate_per_sec / rules.tick_hz);
    double grip_est = lerp(rules.grip_light, rules.grip_braced, next_stance);

    Vec2 inward = normalize(-me.pos, {1.0, 0.0});

    // ---- 1. Embedded hammer: braced extraction, or a light-stance grapple ONLY in a true edge
    //         emergency (a light-stance full reel nearly always starts a slip, so it must never
    //         fire on open ground) where the whole pull path stays on solid floor. ----
    if (me.embed_state != "air") {
        double ball_gm = ground_margin(v, me.ball_pos);
        Vec2 gdir = normalize(me.ball_pos - me.pos, inward);
        double grapple_impulse = rules.reel_max_impulse * DT /
                                 (rules.player_mass + 0.5 * rules.chain_mass);
        bool grapple_path_safe =
            slide_path_margin(v, me.pos, me.vel + gdir * grapple_impulse) > 0.5;
        bool grapple_escape = (my_gm < 0.85 || length(me.pos) > v.arena_radius - 1.6) &&
                              ball_gm > my_gm + 1.5 && ball_gm > 2.5 &&
                              length(me.ball_pos) < length(me.pos) - 0.6 &&
                              !me.slipping && grapple_path_safe;
        if (grapple_escape) {
            a.stance = 0.15;  // stay below extract_stance_min so the anchor holds
            a.reel_power = 1.0;
            Vec2 mv = safe_move(v, me, gdir, 1.2, &mem);
            a.move_x = mv.x; a.move_y = mv.y;
        } else {
            a.stance = 0.9;
            a.reel_power = 1.0;
            // Keep drifting toward safety while extracting (movement is scaled 0.25 by the engine).
            Vec2 wp = inward;
            if (len2(mem.anchor) > 1e-6) wp = normalize(mem.anchor - me.pos, inward);
            // Extraction cannot whip, but an incoming shot can still be sidestepped: blend in a
            // direction away from the predicted impact line.
            for (const PlayerState* f : foes) {
                if (f->embed_state != "air" || f->ball_z < -0.65) continue;
                Vec2 rel = me.pos - f->ball_pos;
                double dd = length(rel);
                if (dd > 6.0 || dd < 1e-6) continue;
                Vec2 n = rel / dd;
                double vc = dot(f->ball_vel - me.vel, n);
                if (vc <= 6.0) continue;
                Vec2 bv = normalize(f->ball_vel, n);
                Vec2 side = normalize(Vec2{-bv.y, bv.x}, inward);
                if (ground_margin(v, me.pos + side * 1.2) < ground_margin(v, me.pos - side * 1.2))
                    side = -side;
                wp = normalize(wp + side * 1.1, inward);
                break;
            }
            Vec2 mv = safe_move(v, me, wp, 1.2, &mem);
            a.move_x = mv.x; a.move_y = mv.y;
        }
        return a;
    }

    // ---- 2. Void-ball rescue: brace, walk away from the edge, haul with grip-limited reel ----
    bool ball_over_ground = on_ground(v, me.ball_pos);
    bool ball_void_drop = (me.ball_z < -0.05) ||
                          (!ball_over_ground && me.ball_z < 0.25 && me.ball_vz < -1.0);
    bool ball_void_pre = !ball_over_ground && me.ball_z < 0.85 && me.ball_z >= -0.05;
    if (ball_void_drop || ball_void_pre) {
        Vec2 away = normalize(me.pos - me.ball_pos, inward);
        Vec2 mv = safe_move(v, me, normalize(away * 0.7 + inward * 0.6, inward), 1.4, &mem);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 1.0;
        if (!me.slipping) {
            double max_p = clamp_val((grip_est - 22.0) / rules.reel_max_impulse, 0.0, 1.0);
            if (edge_danger || ground_margin(v, me.pos + normalize(me.ball_pos - me.pos, inward) * 1.3) < 0.55)
                max_p = std::min(max_p, 0.4);
            if (ball_void_pre) max_p = std::min(max_p, 0.45);
            // A sunken ball only rises when reel > 0.1.
            if (me.ball_z < -0.30) max_p = std::max(max_p, 0.12);
            a.reel_power = max_p;
        }
        return a;
    }

    // ---- 2b. Impending-fall emergency: only when the coasting path actually runs out of ground.
    //          A slip barely responds to steering, so commit every control to the safest exit. ----
    double path_gm = slide_path_margin(v, me.pos, me.vel);
    if ((me.slipping || length(me.vel) > 6.5) && path_gm < 0.7) {
        Vec2 best_dir = normalize(-me.vel - me.pos * 0.4, inward);
        double best_path = -1e9;
        for (int i = 0; i < 24; ++i) {
            double ang = 2.0 * PI * i / 24.0;
            Vec2 c{std::cos(ang), std::sin(ang)};
            Vec2 corrected = me.vel + c * (15.6 * 0.45);
            double sc = slide_path_margin(v, me.pos, corrected)
                        + 0.4 * ground_margin(v, me.pos + c * 1.2);
            if (sc > best_path) { best_path = sc; best_dir = c; }
        }
        Vec2 mv = safe_move(v, me, best_dir, 1.3, &mem);
        a.move_x = mv.x; a.move_y = mv.y;
        a.stance = 1.0;
        return a;  // no whip/reel: both add pull impulses that extend the slide
    }

    // ---- 3. Threat assessment: enemy hammers closing on me ----
    struct Threat {
        const PlayerState* foe = nullptr;
        Vec2 ball_pos;
        Vec2 ball_vel;
        double eta_ticks = 0.0;
        double dist = 0.0;
    };
    const PlayerState* threat_foe = nullptr;
    Threat threat;
    double best_threat = 1e9;
    for (const PlayerState* f : foes) {
        if (f->embed_state != "air" || f->ball_z < -0.65) continue;
        Vec2 rel = me.pos - f->ball_pos;
        double dist = length(rel);
        if (dist > 7.5 || dist < 1e-6) continue;
        Vec2 n = rel / dist;
        double vclose = dot(f->ball_vel - me.vel, n);
        if (vclose <= 5.0) continue;
        double eta_sec = (dist - (rules.ball_radius + rules.player_radius)) / vclose;
        double eta_ticks = eta_sec / DT;
        // Fast winding shots cross 7 m in ~10 ticks: keep a ~0.65 s reaction window.
        if (eta_ticks > 13.0) continue;
        double key = eta_ticks + dist * 1.5;
        if (key < best_threat) {
            best_threat = key;
            threat_foe = f;
            threat = {f, f->ball_pos, f->ball_vel, eta_ticks, dist};
        }
    }

    // ---- 4. Target selection ----
    const PlayerState* target = nullptr;
    double best_tgt = -1e9;
    for (const PlayerState* f : foes) {
        double d = length(f->pos - me.pos);
        double gm = ground_margin(v, f->pos);
        double score = -d;
        if (gm < 1.8) score += 2.6;                       // edge-guard opportunity
        if (f->hp < 55.0) score += 1.6;
        if (f->slipping) score += 1.2;
        if (d > chain + 2.4) score -= 3.0;
        if (score > best_tgt) { best_tgt = score; target = f; }
    }

    // ---- 5. Defensive response to an incoming hammer ----
    bool defensive = false;
    if (threat_foe && threat.eta_ticks <= 13.0) {
        Vec2 bv = normalize(threat.ball_vel, {1.0, 0.0});
        double horizon = std::clamp(threat.eta_ticks, 0.0, 10.0) * DT;
        // Try a ball clash: drive my hammer into the predicted intercept point.
        Vec2 intercept = threat.ball_pos + threat.ball_vel * horizon;
        double clash_d = length(intercept - me.ball_pos);
        Vec2 clash_dir0 = normalize(intercept - me.ball_pos, bv);
        Vec2 clash_recoil = me.pos - clash_dir0 * 1.4;
        bool clash_footing = my_gm > 1.7 && ground_margin(v, clash_recoil) > 0.8 &&
                             slide_path_margin(v, me.pos, me.vel - clash_dir0 * 2.5) > 0.5;
        bool can_clash = (me.embed_state == "air" && clash_d < 3.4 &&
                          length(me.ball_pos - me.pos) <= chain + 0.3 && me.stamina > 14.0 &&
                          me.stance > 0.65 && clash_footing);
        if (can_clash) {
            a.whip_x = clash_dir0.x; a.whip_y = clash_dir0.y;
            a.whip_power = 0.9;
            mem.last_whip_tick = v.tick;
            defensive = true;
        } else {
            // Enumerate escape directions and simulate both bodies over the impact horizon:
            // score by predicted miss distance, then by the ground margin along my own path
            // (never dodge into a pit, hole or off the rim). Fall back to a perpendicular dodge.
            double accel = me.slipping ? 15.6 : lerp(rules.move_accel_light, rules.move_accel_braced, me.stance);
            double t_hor = std::clamp(horizon + 0.15, 0.1, 0.6);
            Vec2 best_dodge{0.0, 0.0};
            double best_score = -1e9;
            for (int i = 0; i < 24; ++i) {
                double ang = 2.0 * PI * i / 24.0;
                Vec2 c{std::cos(ang), std::sin(ang)};
                if (dot(c, bv) > 0.55) continue;  // don't run along the shot toward the ball
                double miss = 1e9;
                double min_gm = 1e9;
                for (int k = 1; k <= 8; ++k) {
                    double t = t_hor * k / 8.0;
                    Vec2 my_p = me.pos + me.vel * t + c * (0.5 * accel * t * t);
                    Vec2 ball_p = threat.ball_pos + threat.ball_vel * t;
                    miss = std::min(miss, length(my_p - ball_p));
                    min_gm = std::min(min_gm, ground_margin(v, my_p));
                }
                if (min_gm < 0.55 || body_blocked(v, me.pos + c * 1.0, 0.75)) continue;
                double score = miss + 0.6 * min_gm + 0.25 * dot(c, inward);
                if (score > best_score) { best_score = score; best_dodge = c; }
            }
            Vec2 dodge;
            if (len2(best_dodge) > 1e-6) {
                // The enumeration already simulated full-path ground clearance: commit at full
                // strength instead of letting safe_move water the dodge down near the rim.
                dodge = normalize(best_dodge * 0.9 + inward * 0.25, inward);
            } else {
                Vec2 side1 = normalize(Vec2{-bv.y, bv.x}, inward);
                Vec2 side2 = -side1;
                Vec2 side = ground_margin(v, me.pos + side2 * 1.6) > ground_margin(v, me.pos + side1 * 1.6)
                                ? side2 : side1;
                dodge = normalize(side * 0.8 + inward * 0.35, inward);
            }
            Vec2 mv = safe_move(v, me, dodge, 1.4, &mem);
            // If safe_move bailed to a near-zero/opposite vector, trust the validated dodge anyway.
            if (dot(mv, dodge) < 0.35) mv = dodge;
            a.move_x = mv.x; a.move_y = mv.y;
            defensive = true;
        }
        a.stance = 1.0;
    }

    // ---- 6. Navigation / positioning ----
    // Refresh the interior anchor every ~0.5s.
    if (!mem.have_anchor || v.tick - mem.anchor_tick > 10) {
        mem.anchor = choose_anchor(v, me, foes);
        mem.have_anchor = true;
        mem.anchor_tick = v.tick;
    }

    Vec2 desired{0.0, 0.0};
    double r_cap = std::max(1.05, v.arena_radius - 2.4);
    bool must_inward = length(me.pos) > r_cap || edge_danger || bridge;

    if (!defensive) {
        if (target && !must_inward) {
            Vec2 to = target->pos - me.pos;
            double d = length(to);
            double d_pref = (foes.size() <= 1) ? 4.0 : 4.6;
            if (d > 0.01) {
                Vec2 radial = to / d;
                Vec2 tang = Vec2{-radial.y, radial.x} * mem.orbit_sign;
                double range_err = clamp_val((d - d_pref) / 2.2, -1.0, 1.0);
                // Pick the orbit side that keeps safer ground; keep it stable across ticks.
                Vec2 tang_alt = -tang;
                if (ground_margin(v, me.pos + tang_alt * 1.5) > ground_margin(v, me.pos + tang * 1.5) + 0.6)
                    mem.orbit_sign = -mem.orbit_sign;
                tang = Vec2{-radial.y, radial.x} * mem.orbit_sign;
                desired = normalize(tang * 0.75 + radial * range_err, radial);
            }
        } else {
            Vec2 goal = must_inward ? mem.anchor : (target ? target->pos : mem.anchor);
            // Bridge-map routing: never step off an island into water. Platforms never collapse,
            // so the graph is built once and cached.
            if (!mem.router_ready) { mem.router = Router(v); mem.router_ready = true; }
            Vec2 wp = mem.router.waypoint(v, me.pos, goal);
            Vec2 goalin = (len2(wp) > 1e-6) ? wp : goal;
            if (length(goalin - me.pos) > 0.7) desired = normalize(goalin - me.pos, inward);
        }
        if (must_inward) {
            Vec2 in = normalize(mem.anchor - me.pos, inward);
            desired = normalize(desired * 0.35 + in * 0.9, inward);
        }
        Vec2 mv = safe_move(v, me, desired, 1.5, &mem);
        a.move_x = mv.x; a.move_y = mv.y;
    }

    // ---- 7. Offense ----
    bool whipped = (a.whip_power > 0.01);
    // Stance starts at 0.5: spend the first ~0.7 s bracing so early whip recoil cannot start a slide.
    bool stance_ready = me.stance >= 0.8 || v.tick > 20;
    if (!defensive && target && !edge_danger && me.stamina > 16.0 && me.embed_state == "air" && stance_ready) {
        double d = length(target->pos - me.pos);
        if (d <= chain + 2.5) {
            // Lead-intercept search: choose horizon minimizing ball->target closure.
            double best_score2 = 1e9;
            Vec2 best_pt = target->pos;
            for (int tt = 0; tt <= 14; ++tt) {
                double t = tt * DT;
                Vec2 ep = target->pos + target->vel * t;
                Vec2 bp = me.ball_pos + me.ball_vel * t;
                double sc = length(ep - bp);
                if (sc < best_score2) { best_score2 = sc; best_pt = ep; }
            }
            Vec2 aim = best_pt - me.ball_pos;
            // Edge guard: bias the shot past the foe toward the void.
            double foe_gm = ground_margin(v, target->pos);
            if (foe_gm < 1.9) {
                Vec2 out = normalize(target->pos, {1.0, 0.0});
                aim = aim + out * 1.1;
            }
            Vec2 dir = normalize(aim - me.ball_vel * 0.18, normalize(aim, {1.0, 0.0}));
            // Recoil safety: whipping shoves me opposite the whip direction. Verify both the landing
            // spot and the whole coasting path after the recoil impulse stay on solid ground.
            Vec2 recoil_pt = me.pos - dir * 1.4;
            double recoil_impulse = rules.whip_max_impulse * DT / (rules.player_mass + 0.5 * rules.chain_mass);
            Vec2 post_recoil_vel = me.vel - dir * recoil_impulse;
            bool recoil_safe = ground_margin(v, recoil_pt) > 0.8 && !body_blocked(v, recoil_pt, 0.7) &&
                               slide_path_margin(v, me.pos, post_recoil_vel) > 0.6;
            bool clear = !shot_blocked(v, me.ball_pos, best_pt, rules.ball_radius);
            double ball_commit = dot(normalize(me.ball_vel, dir), dir);
            bool need_push = ball_commit < 11.0 || length(me.ball_vel) < 7.0;
            if (clear && recoil_safe && need_push) {
                double power = 0.85;
                if (d < 4.6 || foe_gm < 1.9 || target->hp < 55.0) power = 1.0;
                if (me.stamina < 34.0) power = std::min(power, 0.62);
                a.whip_x = dir.x; a.whip_y = dir.y;
                a.whip_power = power;
                a.stance = std::max(a.stance, 0.85);
                whipped = true;
                mem.last_whip_tick = v.tick;
            }
        }
    }

    // ---- 7b. Ball protection: an enemy hammer about to smash my slow ball wins the clash and
    //          yanks my chain. Evade by flicking my ball aside (recoil-checked) or reeling it home.
    if (!whipped && a.reel_power <= 0.01 && me.embed_state == "air" && me.stamina > 18.0 &&
        v.tick > 20 && !me.slipping) {
        for (const PlayerState* f : foes) {
            if (f->embed_state != "air" || f->ball_z < -0.65) continue;
            Vec2 rel = me.ball_pos - f->ball_pos;
            double dd = length(rel);
            if (dd > 2.0 || dd < 1e-6) continue;
            Vec2 n = rel / dd;
            double vclose = dot(f->ball_vel - me.ball_vel, n);
            if (vclose < 10.0 || length(me.ball_vel) > length(f->ball_vel) * 0.85) continue;
            Vec2 evade = normalize(n + Vec2{-n.y, n.x} * 0.7, n);
            double ev_impulse = rules.whip_max_impulse * 0.7 * DT /
                                (rules.player_mass + 0.5 * rules.chain_mass);
            Vec2 ev_recoil = me.vel - evade * ev_impulse;
            bool ev_safe = my_gm > 1.1 && slide_path_margin(v, me.pos, ev_recoil) > 0.6 &&
                           ground_margin(v, me.pos - evade * 1.2) > 0.6 &&
                           !body_blocked(v, me.pos - evade * 1.0, 0.7);
            if (ev_safe) {
                a.whip_x = evade.x; a.whip_y = evade.y;
                a.whip_power = 0.7;
                a.stance = std::max(a.stance, 0.75);
                whipped = true;
            } else {
                Vec2 home = normalize(me.pos - me.ball_pos, inward);
                if (ground_margin(v, me.pos + home * 1.2) > 0.5) {
                    a.reel_power = 0.7;
                    a.stance = std::max(a.stance, 0.85);
                }
            }
            break;
        }
    }

    // ---- 8. Hammer maintenance: keep the ball ALIVE (no ground embeds) and close enough to
    //         re-attack. A ground-embed needs: dist>=2.6, |z|<=0.05, no whip/reel, speed<5, so a
    //         single powered action on every settling tick makes embedding nearly impossible.
    //         While dodging, only reels are allowed (no maintenance whip recoil). ----
    if (!whipped && a.reel_power <= 0.01 && !(defensive)) {
        double bd = length(me.ball_pos - me.pos);
        Vec2 ball_dir = normalize(me.ball_pos - me.pos, inward);
        bool reel_safe = ground_margin(v, me.pos + ball_dir * 1.4) > 0.7 &&
                         !body_blocked(v, me.pos + ball_dir * 1.0, 0.7);
        bool ball_slow = length(me.ball_vel) < rules.ground_embed_speed + 1.5;
        if (bd > chain * 0.68 && ball_slow && me.stamina > 14.0 && !me.slipping && reel_safe) {
            // Keep the hammer near home: shorter chain -> faster re-attack and less clash leverage.
            a.reel_power = edge_danger ? 0.4 : 0.6;
            a.stance = std::max(a.stance, 0.8);
        } else if (me.ball_z < 0.7 && ball_slow && me.stamina > 16.0 &&
                   v.tick > 12 && me.stance > 0.55) {
            // The ball is settling: a ground-embed needs BOTH whip and reel idle, so guarantee a
            // powered action. No vertical-velocity gate: a fast-descending ball needs lifting most.
            Vec2 rel = me.ball_pos - me.pos;
            Vec2 tang = normalize(Vec2{-rel.y, rel.x}, {1.0, 0.0});
            double lift_impulse = rules.whip_max_impulse * 0.5 * DT /
                                  (rules.player_mass + 0.5 * rules.chain_mass);
            Vec2 lift_recoil_vel = me.vel - tang * lift_impulse;
            bool lift_safe = my_gm > 0.8 &&
                             slide_path_margin(v, me.pos, lift_recoil_vel) > 0.4 &&
                             ground_margin(v, me.pos - tang * 1.0) > 0.4;
            if (lift_safe) {
                a.whip_x = tang.x; a.whip_y = tang.y;
                a.whip_power = 0.5;
                a.stance = std::max(a.stance, 0.72);
            } else {
                // Whip unsafe near an edge: reel instead (also blocks embedding and pulls home).
                Vec2 home = normalize(me.pos - me.ball_pos, inward);
                if (ground_margin(v, me.pos + home * 0.9) > 0.35) {
                    a.reel_power = edge_danger ? 0.4 : 0.55;
                    a.stance = std::max(a.stance, 0.8);
                }
            }
        } else if (me.ball_z <= 0.1 && on_ground(v, me.ball_pos) && me.stamina > 10.0) {
            // Last guard against a ground embed: any powered reel keeps the ball un-anchored.
            Vec2 home = normalize(me.pos - me.ball_pos, inward);
            if (ground_margin(v, me.pos + home * 0.8) > 0.3) {
                a.reel_power = edge_danger ? 0.4 : 0.55;
                a.stance = std::max(a.stance, 0.8);
            }
        }
    }

    // ---- 9. Stance policy ----
    if (a.stance <= 0.01) {
        if (edge_danger || bridge || me.slipping || v.tick < 15 || my_gm < 2.4) a.stance = 1.0;
        else if (target && length(target->pos - me.pos) < chain + 1.0) a.stance = 0.55;
        else a.stance = 0.28;  // lighter default -> faster footwork, keeps up with mobile opponents
    }
    // High speed / uncontrolled slide: plant and steer back to safe ground.
    double speed = length(me.vel);
    double bd_now = length(me.ball_pos - me.pos);
    bool taut_drag = bd_now > chain * 0.9 && length(me.ball_vel) > 8.0 &&
                     ground_margin(v, me.pos + normalize(me.ball_pos - me.pos, inward) * 1.2) < 0.4;
    if (speed > 6.2 || taut_drag) {
        Vec2 back = safe_move(v, me, normalize(-me.vel * 0.7 - me.pos * 0.35, inward), 1.3, &mem);
        a.move_x = back.x; a.move_y = back.y;
        a.stance = 1.0;
        a.whip_power = 0.0; a.whip_x = 0.0; a.whip_y = 0.0;
    }

    return a;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    Memory mem;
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
                act = decide(parse_obs(*obs), rules, mem);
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
