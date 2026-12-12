// AI Chain Arena starter bot (C++17, protocol: aae-step-1).
//
// Protocol (NDJSON on stdin/stdout, 1 JSON object per line, flush every reply; logs to stderr only):
//   init: recv {"t":"init","rules":{...},...}
//         send {"t":"ready","proto":"aae-step-1"}
//   obs:  recv {"t":"obs","turn":N,"obs":{"tick","seat","arena_radius","platforms","pits","pillars","walls","players","balls"}}
//         send {"t":"act","proto":"aae-step-1","turn":N,"act":{"move_x","move_y","stance","whip_x","whip_y","whip_power","reel_power"}}
//   end:  recv {"t":"end"} -> exit 0
//
// Build from the repository root with: python -m arena.public_match --game chain --bot games/ai-chain/workspace/my-bot --opponents brawler anchor whipmaster

#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

namespace {

struct Obs {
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

bool in_pit(const Obs& v, const Vec2& p, double pad = 0.0) {
    for (const auto& h : v.pits)
        if (platform_signed_dist(h, p) >= -pad) return true;
    return false;
}

bool on_ground(const Obs& v, const Vec2& p, double pad = 0.0) {
    if (length(p) > v.arena_radius - pad) return false;
    if (!v.platforms.empty()) {
        bool on_island = false;
        for (const auto& pf : v.platforms) {
            if (!point_on_platform(p, pf)) continue;
            if (pf.role == "bridge") return true;
            if (pf.role == "island") on_island = true;
        }
        return on_island && !in_pit(v, p, pad);
    }
    return !in_pit(v, p, pad);
}

bool blocked(const Obs& v, const Vec2& p, double pad) {
    for (const auto& pil : v.pillars)
        if (length(p - Vec2{pil.x, pil.y}) < pil.r + pad) return true;
    for (const auto& w : v.walls)
        if (length(p - closest_on_segment(p, {w.x1, w.y1}, {w.x2, w.y2})) < w.r + pad) return true;
    return false;
}

Vec2 safe_move(const Obs& v, const PlayerState& me, const Vec2& desired, double r) {
    auto ok = [&](const Vec2& d) {
        Vec2 p1 = me.pos + me.vel * 0.20 + d * 0.85;
        Vec2 p2 = me.pos + me.vel * 0.35 + d * 1.60;
        return on_ground(v, p1, 0.35) && on_ground(v, p2, 0.55) && !blocked(v, p1, r * 0.85);
    };
    if (len2(desired) > 1e-6 && ok(desired)) return desired;
    Vec2 best = {0.0, 0.0};
    double best_score = -1e9;
    for (int i = 0; i < 16; ++i) {
        double ang = 6.28318530717958647692 * (static_cast<double>(i) / 16.0);
        Vec2 c = {std::cos(ang), std::sin(ang)};
        if (!ok(c)) continue;
        double sc = dot(c, desired) - 0.15 * length(me.pos + c * 1.6) / std::max(1.0, v.arena_radius);
        if (sc > best_score) { best_score = sc; best = c; }
    }
    return best;
}

Action decide(const Obs& v, const Rules& rules) {
    Action a;
    const PlayerState* me = nullptr;
    for (const auto& p : v.players)
        if (p.seat == v.seat) { me = &p; break; }
    if (!me || !me->alive) return a;

    // Embedded in ground/pillar/wall: brace and pull full reel_power to extract.
    if (me->embed_state != "air") {
        a.stance = 0.85;
        a.reel_power = 1.0;
        return a;
    }

    const PlayerState* foe = nullptr;
    double best_d2 = std::numeric_limits<double>::max();
    for (const auto& p : v.players) {
        if (p.seat == me->seat || p.team == me->team || !p.alive) continue;
        double d2 = len2(p.pos - me->pos);
        if (d2 < best_d2) { best_d2 = d2; foe = &p; }
    }

    bool edge_danger = !on_ground(v, me->pos + me->vel * 0.32, 0.5) || length(me->pos) > v.arena_radius - 1.8;
    Vec2 want = edge_danger ? normalize(-me->pos, {1.0, 0.0}) : Vec2{0.0, 0.0};
    if (!edge_danger && foe) {
        Vec2 d = foe->pos - me->pos;
        want = (length(d) > rules.chain_length * 0.55) ? normalize(d) : normalize({-d.y, d.x});
    }
    Vec2 mv = safe_move(v, *me, want, rules.player_radius);
    a.move_x = mv.x;
    a.move_y = mv.y;

    double bdist = length(me->ball_pos - me->pos);
    // Emergency void-ball rescue: brace first so stance grip holds, then haul with ledge-safe reel tension!
    bool ball_void_drop = (me->ball_z < -0.05) || (!on_ground(v, me->ball_pos) && me->ball_z < 0.25 && me->ball_vz < -1.0);
    if (ball_void_drop) {
        Vec2 pull_away = safe_move(v, *me, normalize(me->pos - me->ball_pos, normalize(-me->pos)), rules.player_radius);
        a.move_x = pull_away.x;
        a.move_y = pull_away.y;
        a.stance = 1.0;
        double next_stance = std::min(1.0, me->stance + rules.stance_change_rate_per_sec / std::max(1, rules.tick_hz));
        double grip_est = lerp(rules.grip_light, rules.grip_braced, next_stance);
        double max_p = me->slipping ? 0.0 : clamp_val((grip_est - 24.0) / std::max(1.0, rules.reel_max_impulse), 0.0, 1.0);
        if (edge_danger || !on_ground(v, me->pos + normalize(me->ball_pos - me->pos) * 1.4, 0.2)) {
            max_p = std::min(max_p, 0.38);
        }
        a.reel_power = max_p;
        return a;
    }

    // Brake when moving fast (recoil, slingshot or a hit): plant the feet and steer back toward
    // safe ground instead of adding more force. Most self-falls start with an uncontrolled slide.
    double speed = length(me->vel);
    bool chain_taut = bdist > rules.chain_length * 0.9 && length(me->ball_vel) > 8.0;
    if (speed > 6.5 || (chain_taut && !on_ground(v, me->pos + normalize(me->ball_pos - me->pos) * 1.2, 0.3))) {
        Vec2 back = safe_move(v, *me, normalize(-me->vel * 0.7 - me->pos * 0.3, normalize(-me->pos)), rules.player_radius);
        a.move_x = back.x;
        a.move_y = back.y;
        a.stance = 1.0;
        return a;
    }

    if (foe && std::sqrt(best_d2) <= rules.chain_length + 1.8 && me->stamina >= 18.0 && !edge_danger) {
        Vec2 aim = foe->pos + foe->vel * 0.12 - me->ball_pos;
        Vec2 w = normalize(aim - me->ball_vel * 0.2, normalize(aim));
        a.stance = 0.85;
        a.whip_x = w.x;
        a.whip_y = w.y;
        a.whip_power = 0.78;
    } else if (bdist > rules.chain_length * 0.75 && length(me->ball_vel) < rules.ground_embed_speed + 1.5 &&
               me->stamina >= 15.0 && !me->slipping &&
               on_ground(v, me->pos + normalize(me->ball_pos - me->pos) * 1.4, 0.3)) {
        // Reeling pulls us toward the ball as well: only when that direction is safe ground.
        a.stance = 0.85;
        a.reel_power = 0.65;
    } else if (me->ball_z < 0.22 && me->ball_vz < 0.5 && me->stamina >= 20.0 && !edge_danger) {
        // Keep heavy ball aloft against gravity & avoid ground drag
        Vec2 rel = me->ball_pos - me->pos;
        Vec2 tang = normalize({-rel.y, rel.x}, {1.0, 0.0});
        a.stance = 0.85;
        a.whip_x = tang.x;
        a.whip_y = tang.y;
        a.whip_power = 0.52;
    } else {
        a.stance = edge_danger ? 0.90 : 0.25;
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
            if (const auto* obs = msg.find("obs"); obs && obs->is_object()) act = decide(parse_obs(*obs), rules);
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
