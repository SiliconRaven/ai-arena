#include "native/bots/starter.hpp"

namespace contestant {
namespace {
using namespace escort;

Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
Vec2 operator*(Vec2 a, double s) { return {a.x * s, a.y * s}; }
double dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
double length(Vec2 a) { return std::hypot(a.x, a.y); }
double gap(Vec2 a, Vec2 b) { return length(a - b); }
Vec2 unit(Vec2 a) { return norm_vec(a.x, a.y); }
Vec2 left(Vec2 a) { return {-a.y, a.x}; }

template<class T> Vec2 pos(const T& item) { return {item.x, item.y}; }

struct Track {
    Vec2 point, velocity, previous;
    int tick = -1000;
    int dash_tick = -1000;
};

struct GroundSighting {
    Vec2 point;
    double charge = 0.0;
    int tick = -1000;
};

struct Memory {
    std::array<Track, 12> tracks{};
    std::array<GroundSighting, kBatteryCount> ground{};
    int tick = -1;
    int claim = -1;
    int station = -1;
    int staged = -1;
    int stage_tick = -1000;
    int yielded = -1;
    int yield_until = -1;
    int target = -1;
    bool center_taken = false;
};

enum class Job { Watch, Escort, Pick, Deliver, Charge, Stash, Deny };
struct Plan {
    Job job;
    Vec2 point;
    double radius;
    int battery = -1;
    int station = -1;
    bool hostile = false;
    bool opening = false;
};

struct Enemy {
    int pid;
    double distance;
    int level;
    bool clear;
};

struct Move {
    Vec2 direction, first, end;
    double score = -1e9;
    double damage = 0.0;
    double danger = 0.0;
};

struct Shot {
    Vec2 aim{};
    double score = -1e9;
    double chance = 0.0;
    int target = -1;
    int ticks = 0;
    bool worth = false;
    bool lethal = false;
};

struct ArrowStep {
    Vec2 point;
    int arrow, ticks;
    double damage;
};

class Turn {
    static constexpr int lookahead = 8;
    const Engine& eng;
    const NavGrid& nav;
    const Rules& rules;
    const Player& me;
    const Cart& cart;
    TeamBoard& board;
    Memory& mem;
    const Vec2 here, home, center;
    const double charge_here, needed, walk_speed, carry_speed;
    std::vector<Enemy> enemies;
    std::vector<ArrowStep> missiles;
    int focus = -1, leading = -1;

    bool clear(Vec2 a, Vec2 b) const {
        return eng.has_clear_shot(a.x, a.y, b.x, b.y);
    }

    bool open(Vec2 p, double radius) const {
        return !eng.circle_hits_wall(p.x, p.y, radius);
    }

    Vec2 slide(Vec2 from, Vec2 delta) const {
        eng.move_with_slide(from.x, from.y, delta.x, delta.y, rules.player_radius);
        return from;
    }

    double path(Vec2 a, Vec2 b) const {
        return nav.path_dist(a.x, a.y, b.x, b.y);
    }

    bool owns_finish_fuel() const {
        return charge_here >= needed;
    }

    int reservation(int id) const {
        for (int s = 0; s < 4; ++s) {
            const auto& m = eng.players[me.team * 4 + s];
            if (s != me.slot && m.alive &&
                static_cast<int>((board.get(s) >> 4) & 7u) == id + 1) return m.id;
        }
        return -1;
    }

    void publish(int id) {
        mem.claim = id;
        board.set(id < 0 ? 0u : (static_cast<uint32_t>(id + 1) << 4));
    }

    double movement_speed(const Player& p) const {
        double speed = walk_speed;
        if (p.carrying_battery >= 0) speed *= rules.carry_speed_mult;
        if (p.bow_charge > 0) speed *= rules.bow_charge_speed_mult;
        if (p.pull_ticks > 0) speed *= rules.pull_speed_mult;
        if (p.melee_windup_left > 0) speed *= rules.melee_move_mult;
        return speed;
    }

    void observe() {
        for (const auto& p : eng.players) {
            auto& tr = mem.tracks[p.id];
            if (!p.alive) {
                tr = {};
                continue;
            }
            if (!eng.can_team_see_player(me.team, p.id)) continue;
            const Vec2 point = pos(p);
            const int age = eng.tick - tr.tick;
            const Vec2 delta = point - tr.point;
            Vec2 speed{};
            if (age > 0 && age <= 2 * rules.decision_ticks) {
                speed = delta * (static_cast<double>(rules.tick_rate) / age);
                if (length(speed) > walk_speed + 0.65) tr.dash_tick = eng.tick - age;
            }
            if (p.dash_ticks_left > 0) tr.dash_tick = eng.tick - 1;
            const double limit = movement_speed(p);
            tr.previous = tr.velocity;
            tr.velocity = length(speed) > limit ? unit(speed) * limit : speed;
            tr.point = point;
            tr.tick = eng.tick;
            if (p.team != me.team) {
                enemies.push_back({p.id, gap(here, point), p.charge_level(rules), clear(here, point)});
            }
        }
        for (const auto& b : eng.batteries) {
            auto& g = mem.ground[b.id];
            if (b.loc == BatLoc::Ground) g = {pos(b), b.charge, eng.tick};
            else if (b.loc != BatLoc::Hidden) g = {};
        }
        const auto& middle = eng.batteries[3];
        if (middle.loc != BatLoc::Ground || gap(pos(middle), center) > 0.02) mem.center_taken = true;
        mem.tick = eng.tick;
    }

    double exposure(Vec2 p) const {
        double risk = 0.0;
        for (const auto& s : enemies) {
            const auto& e = eng.players[s.pid];
            if (e.carrying_battery >= 0 || e.pull_ticks > 0) continue;
            const double d = gap(p, pos(e));
            const double range = s.level >= 3 ? rules.lv3_range : 11.0;
            if (d >= range || !clear(p, pos(e))) continue;
            const Vec2 forward = unit({e.aim_x, e.aim_y});
            const double lined = dot(forward, unit(p - pos(e)));
            risk += (1.0 - d / range) * (1.0 + 0.45 * s.level) * (lined > 0.92 ? 1.65 : 1.0);
        }
        return risk;
    }

    double heat(Vec2 p, int ahead = 0) const {
        double damage = 0.0;
        for (const auto& f : eng.fire_pools) {
            if (f.ttl > ahead && gap(p, pos(f)) <= f.radius + rules.player_radius && clear(pos(f), p))
                damage += rules.molotov_dps / rules.tick_rate;
        }
        for (const auto& f : eng.molotovs) {
            const Vec2 land{f.tx, f.ty};
            if (ahead + 1 >= f.total_ticks - f.elapsed &&
                gap(p, land) <= rules.molotov_radius + rules.player_radius && clear(land, p))
                damage += rules.molotov_dps / rules.tick_rate;
        }
        return damage;
    }

    Vec2 predict(const Player& p, Vec2 velocity, int ticks) const {
        Vec2 at = pos(p);
        if (ticks > 0 && p.dash_ticks_left > 0) {
            at = slide(at, {p.dash_vx, p.dash_vy});
            --ticks;
        }
        for (int t = 0; t < ticks; ++t) at = slide(at, velocity * (1.0 / rules.tick_rate));
        return at;
    }

    int empty_station(Vec2 from) const {
        int best = -1;
        double best_cost = 1e9;
        for (const auto& ch : eng.chargers) {
            if (ch.battery_id >= 0) continue;
            const Vec2 point = pos(ch);
            const double cost = path(from, point) + 0.42 * path(point, pos(cart)) +
                5.2 * exposure(point) + 2.0 * heat(point, 8) +
                (ch.id == mem.station ? -3.0 : 0.0);
            if (cost < best_cost) {
                best = ch.id;
                best_cost = cost;
            }
        }
        return best;
    }

    double replacement_threshold(double next_charge) const {
        const int station = empty_station(pos(cart));
        if (station < 0) return 7.0;
        const double leg = std::max(0.0, path(pos(eng.chargers[station]), pos(cart)) -
                                         rules.station_r - rules.cart_interact_r);
        const double roundtrip = 2.0 * leg / carry_speed;
        const double later_fuel = std::min(rules.bat_max, std::max(24.0, needed - next_charge));
        const double available = next_charge / rules.drain_per_sec - roundtrip - 1.25;
        return std::clamp(later_fuel - rules.bat_charge_per_sec * available, 4.0, 40.0);
    }

    double other_delivery() const {
        double maximum = 0.0;
        for (int s = 0; s < 4; ++s) {
            const auto& m = eng.players[me.team * 4 + s];
            if (m.id == me.id || !m.alive || m.carrying_battery < 0) continue;
            const auto& b = eng.batteries[m.carrying_battery];
            if (gap(pos(m), pos(cart)) <= 23.0)
                maximum = std::max(maximum, b.charge);
        }
        return maximum;
    }

    double finish_seconds(const Cart& target) const {
        const double seconds = (100.0 - target.progress) / rules.progress_per_sec;
        if (target.battery_id < 0 ||
            eng.batteries[target.battery_id].charge + 0.21 < seconds * rules.drain_per_sec) return 1e9;
        return seconds + static_cast<double>(target.start_delay) / rules.tick_rate;
    }

    int cart_thief() const {
        int best = -1;
        double best_rank = 1e9;
        for (const auto& s : enemies) {
            const auto& e = eng.players[s.pid];
            if (e.carrying_battery >= 0 || s.distance > 17.0) continue;
            const double to_cart = gap(pos(e), pos(cart));
            if (to_cart > 5.0 || (charge_here < 1.0 && e.pull_target_cart != me.team)) continue;
            const double score = s.distance + to_cart - (e.pull_target_cart == me.team ? 10.0 : 0.0);
            if (score < best_rank) {
                best = s.pid;
                best_rank = score;
            }
        }
        return best;
    }

    Plan carry_plan() {
        const auto& b = eng.batteries[me.carrying_battery];
        const double when = (charge_here / rules.drain_per_sec) - path(here, pos(cart)) / carry_speed;
        const int station = empty_station(here);
        const bool finishing = b.charge >= needed || (cart.battery_id < 0 && b.charge >= 8.0);
        const bool enough_to_run = b.charge >= 26.0 && (b.charge >= charge_here + 12.0 || when < 10.0);
        const bool time_short = eng.rules.max_ticks - eng.tick < 16 * rules.tick_rate;
        const bool short_push = time_short && b.charge >= 3.0 && charge_here <= 1.0;
        if (!owns_finish_fuel() && (finishing || enough_to_run || short_push ||
            (station < 0 && (b.charge >= 5.0 && charge_here <= 4.0)))) {
            return {Job::Deliver, pos(cart), rules.cart_interact_r, b.id};
        }
        if (!owns_finish_fuel() && station >= 0 && b.charge < rules.bat_max - 1.0)
            return {Job::Charge, pos(eng.chargers[station]), rules.station_r, b.id, station};
        if (!owns_finish_fuel() && b.charge >= 26.0)
            return {Job::Deliver, pos(cart), rules.cart_interact_r, b.id};
        Vec2 stash = pos(cart) + unit(home - pos(cart)) * 2.8;
        if (!open(stash, rules.player_radius + 0.03)) stash = pos(cart);
        return {Job::Stash, stash, 0.85, b.id};
    }

    Plan choose_plan() {
        if (me.carrying_battery >= 0) return carry_plan();
        const auto& middle = eng.batteries[3];
        if (!mem.center_taken && eng.tick < 430 && middle.loc == BatLoc::Ground && reservation(3) < 0)
            return {Job::Pick, center, rules.bat_pickup_r, 3, -1, false, true};

        const double mate_fuel = other_delivery();
        const int thief = cart_thief();
        if (thief >= 0 && (gap(here, pos(cart)) < 13.0 || owns_finish_fuel())) {
            return {Job::Deny, pos(eng.players[thief]), 3.8};
        }

        Plan best{Job::Watch, pos(cart) + unit(center - pos(cart)) * 3.0, 0.85};
        double best_score = 0.0;
        for (const auto& b : eng.batteries) {
            if (b.loc == BatLoc::Carried || reservation(b.id) >= 0) continue;
            if (b.id == mem.yielded && eng.tick < mem.yield_until) continue;
            Plan plan{Job::Pick, pos(b), rules.bat_pickup_r, b.id};
            double value = 0.0, expected_charge = b.charge;
            const bool depleted = b.loc == BatLoc::OnCart && b.owner_id == me.team;
            if (b.loc == BatLoc::Ground || b.loc == BatLoc::Hidden) {
                value = 34.0;
                if (b.loc == BatLoc::Hidden) {
                    const auto& g = mem.ground[b.id];
                    if (eng.tick - g.tick > 62 || gap(here, g.point) <= 1.65 ||
                        eng.can_team_see(me.team, g.point.x, g.point.y)) continue;
                    plan.point = g.point;
                    expected_charge = g.charge;
                    value -= 12.0;
                }
                if (b.id == mem.staged &&
                    (eng.tick - mem.stage_tick < 45 || charge_here > 30.0) &&
                    expected_charge <= charge_here + 12.0) continue;
            } else if (b.loc == BatLoc::OnCharger) {
                const auto& ch = eng.chargers[b.owner_id];
                const double eta = std::max(0.0, path(here, pos(ch)) - rules.station_r) / walk_speed;
                plan.radius = rules.station_r;
                plan.station = ch.id;
                plan.hostile = ch.last_team >= 0 && ch.last_team != me.team;
                expected_charge = std::min(rules.bat_max, b.charge + rules.bat_charge_per_sec * eta);
                if (!plan.hostile && expected_charge < std::min(68.0, std::max(36.0, needed))) {
                    if (charge_here > 8.0 || expected_charge < 24.0) continue;
                }
                if (plan.hostile && expected_charge < 22.0 && charge_here > 8.0) continue;
                if (plan.hostile && ch.protect_ticks > 0)
                    value -= std::max(0.0, 0.4 * (ch.protect_ticks - eta * rules.tick_rate));
                value += plan.hostile ? 26.0 : 31.0;
            } else if (b.loc == BatLoc::OnCart) {
                plan.radius = rules.cart_interact_r;
                if (depleted) {
                    if (b.charge > 0.5 || mate_fuel >= 20.0 || empty_station(pos(cart)) < 0) continue;
                    value = 27.0;
                    const auto& recycler = eng.players[me.team * 4 + 2];
                    if (recycler.alive && recycler.carrying_battery < 0 &&
                        gap(pos(recycler), pos(cart)) < gap(here, pos(cart)) + 3.0) value -= 15.0;
                } else {
                    if (b.charge < 10.0 && (charge_here > 0.5 || mate_fuel > 20.0)) continue;
                    plan.hostile = true;
                    value = (b.owner_id == leading ? 19.0 : 8.0) +
                        std::clamp((eng.carts[b.owner_id].progress - cart.progress) * 0.32, 0.0, 18.0);
                }
            }

            const double travel = std::max(0.0, path(here, plan.point) - plan.radius);
            const double return_trip = std::max(0.0, path(plan.point, pos(cart)) - rules.cart_interact_r);
            bool deny_finish = false;
            if (b.loc == BatLoc::OnCart && plan.hostile) {
                const double eta = std::max(0.0, travel - rules.cart_interact_r) / walk_speed +
                    static_cast<double>(rules.pull_enemy_ticks) / rules.tick_rate;
                const double theirs = finish_seconds(eng.carts[b.owner_id]);
                const double ours = (100.0 - cart.progress) / rules.progress_per_sec +
                    static_cast<double>(cart.start_delay) / rules.tick_rate;
                deny_finish = theirs < 14.0 && eta < theirs - 0.25 && theirs < ours + (charge_here < 1.0 ? 2.0 : 0.0);
            }
            if (owns_finish_fuel() && !deny_finish && (depleted || !plan.hostile || travel > 13.0)) continue;
            if (travel > 60.0) continue;
            double score = value + 0.25 * std::min(expected_charge, needed + 10.0) -
                0.93 * travel - 0.32 * return_trip - exposure(plan.point) * (plan.hostile ? 8.0 : 4.2) -
                3.0 * heat(plan.point, 8);
            if (b.id == mem.claim) score += 5.0;
            if (deny_finish) score += 31.0;
            if (!depleted) {
                if (charge_here <= 3.0) score += 9.0;
                if (mate_fuel >= 32.0) score -= plan.hostile ? 13.0 : 23.0;
                if (charge_here > 35.0 && b.loc == BatLoc::OnCharger && !plan.hostile) score -= 15.0;
            }
            if (score > best_score) {
                best = plan;
                best_score = score;
            }
        }

        if (best.job != Job::Watch) return best;
        const Player* carrier = nullptr;
        for (int s = 0; s < 4; ++s) {
            const auto& m = eng.players[me.team * 4 + s];
            if (m.id != me.id && m.alive && m.carrying_battery >= 0 &&
                eng.batteries[m.carrying_battery].charge >= 26.0 &&
                (!carrier || gap(pos(m), here) < gap(pos(*carrier), here))) carrier = &m;
        }
        if (carrier && gap(here, pos(*carrier)) < 22.0 && !owns_finish_fuel())
            return {Job::Escort, pos(*carrier) + unit(center - pos(*carrier)) * 1.8, 2.0};

        // An audible battery pulse can lead a nearby interception after an enemy rounds a corner.
        if (charge_here < 25.0 && !owns_finish_fuel()) {
            double best_clue = 0.0;
            for (const auto& sound : eng.sounds) {
                if (sound.team == me.team || sound.kind != "battery" || sound.ttl < 6) continue;
                const Vec2 p = pos(sound);
                const double d = gap(here, p);
                if (d > 11.5 || d < 1.1 || eng.can_team_see(me.team, p.x, p.y)) continue;
                const double clue = 16.0 - path(here, p) + sound.ttl * 0.14;
                if (clue > best_clue) {
                    best_clue = clue;
                    best = {Job::Watch, p, 2.0};
                }
            }
        }
        return best;
    }

    Vec2 approach(const Plan& plan) const {
        const double d = gap(here, plan.point);
        if (d <= plan.radius * 0.94) return here;
        if (d > 9.5 || plan.radius < 1.0) return plan.point;
        const Vec2 outward = unit(here - plan.point);
        Vec2 best = plan.point;
        double best_value = 1e9;
        for (int i = 0; i < 8; ++i) {
            const double angle = i * 0.7853981633974483;
            const Vec2 flank = outward * std::cos(angle) + left(outward) * std::sin(angle);
            const Vec2 pt = plan.point + flank * (0.83 * plan.radius);
            if (!open(pt, rules.player_radius + 0.015)) continue;
            const double cost = path(here, pt) + exposure(pt) * (plan.hostile ? 3.0 : 0.9) + 3.0 * heat(pt, 6);
            if (cost < best_value) {
                best = pt;
                best_value = cost;
            }
        }
        return best;
    }

    int choose_enemy(const Plan& plan) const {
        int best = -1;
        double best_value = -1e9;
        for (const auto& s : enemies) {
            if (s.distance > 17.0 || (!s.clear && s.distance > 11.0)) continue;
            const auto& e = eng.players[s.pid];
            double score = 17.0 - s.distance + (s.clear ? 5.0 : 0.0) + 0.7 * s.level;
            if (e.carrying_battery >= 0) score += 4.2;
            if (e.pull_target_cart == me.team) score += 13.0;
            if (e.id == focus) score += 2.8;
            if (e.id == mem.target) score += 1.0;
            if (plan.opening && gap(pos(e), center) < 4.2) score += 5.0;
            score += (rules.max_hp - e.hp) * 0.035;
            if (score > best_value) {
                best = s.pid;
                best_value = score;
            }
        }
        return best;
    }

    Vec2 route(const Plan& plan, Vec2 spot, int opponent) const {
        const double distance = gap(here, spot);
        Vec2 mv = distance > 0.28 ? step_clear(eng, nav, me, spot.x, spot.y) : Vec2{};
        if (opponent < 0 || me.carrying_battery >= 0 || me.pull_ticks > 0 || plan.opening) return mv;
        const auto& e = eng.players[opponent];
        if (!clear(here, pos(e))) return mv;
        const double d = gap(here, pos(e));
        const Vec2 toward = unit(pos(e) - here);
        const double strafe_sign = ((eng.tick / 24 + eng.match_random + me.id) & 1u) ? 1.0 : -1.0;
        const Vec2 strafe = left(toward) * strafe_sign;
        const bool armed = e.carrying_battery < 0 && e.pull_ticks == 0;
        const bool logistics = plan.job == Job::Pick && plan.battery >= 0 && gap(here, plan.point) < 5.0;
        if (armed && d < (e.bow_charge > 0 ? 5.4 : 3.15) && !logistics)
            return unit(toward * -0.75 + strafe + mv * 0.23);
        if (plan.job == Job::Watch || plan.job == Job::Escort || plan.job == Job::Deny ||
            (logic_worthy_fight(e) && !logistics)) {
            if (armed && d < 10.0 && d > 4.0 && me.bow_charge > 0)
                return unit(mv * 0.70 + strafe * 0.80);
            if (!armed && d < 11.0 && e.carrying_battery >= 0 && !owns_finish_fuel())
                return unit(toward + mv * 0.30);
        }
        return mv;
    }

    bool logic_worthy_fight(const Player& e) const {
        return e.pull_target_cart == me.team || e.id == focus;
    }

    void ready_missiles() {
        for (const auto& a : eng.arrows) {
            if (a.team == me.team || a.is_dragon || gap(pos(a), here) > 15.0) continue;
            const Vec2 velocity{a.vx, a.vy};
            if (dot(here - pos(a), velocity) < -2.0) continue;
            const double speed = length(velocity);
            if (speed <= 0.01) continue;
            const int sub = std::max(1, static_cast<int>(std::ceil(speed / rules.bow_arrow_substep_max)));
            const Vec2 delta = velocity * (1.0 / sub);
            Vec2 point = pos(a);
            double remain = a.dist_left;
            for (int j = 0; j < lookahead * sub; ++j) {
                point = {quantize(point.x + delta.x), quantize(point.y + delta.y)};
                remain -= speed / sub;
                if (remain <= 0.0 || eng.map.is_blocked(static_cast<int>(point.x), static_cast<int>(point.y)))
                    break;
                if (gap(here, point) < 5.5) missiles.push_back({point, a.id, j / sub, a.damage});
            }
        }
    }

    Move simulate(Vec2 direction, bool dash, Vec2 preferred, const Plan& plan) const {
        Move move;
        move.direction = direction;
        Vec2 point = here;
        const double speed = movement_speed(me) / rules.tick_rate;
        const double dash_step = rules.dash_dist / rules.dash_ticks;
        const double hit_radius = rules.player_radius + rules.bow_arrow_hit_radius;
        double hot = 0.0, scrape = 0.0, future = 0.0, hits = 0.0;
        std::array<int, 16> hit_ids{};
        std::array<Vec2, lookahead> points{};
        int n_hits = 0;
        const int decisions = rules.decision_ticks;
        for (int t = 0; t < lookahead; ++t) {
            const bool dashing = dash ? t < rules.dash_ticks : t < me.dash_ticks_left;
            Vec2 delta = direction * (dashing ? dash_step : speed);
            if (!dash && dashing) delta = {me.dash_vx, me.dash_vy};
            if (me.stun_ticks > t + 1) delta = {};
            point = slide(point, delta);
            points[t] = point;
            if (t == 0) move.first = point;
            if (t + 1 == decisions) move.end = point;
            if (eng.fire_pools.size() || eng.molotovs.size()) hot += heat(point, t) * (t < decisions ? 1.0 : 0.34);
            for (const auto& a : missiles) {
                if (a.ticks != t) continue;
                const double d = gap(point, a.point);
                if (d >= hit_radius + 0.29) continue;
                if (d > hit_radius) {
                    scrape = std::max(scrape, (hit_radius + 0.29 - d) * (t < decisions ? 3.0 : 1.0));
                    continue;
                }
                if (t >= decisions) {
                    future = std::max(future, a.damage * 0.11);
                    continue;
                }
                if (std::find(hit_ids.begin(), hit_ids.begin() + n_hits, a.arrow) == hit_ids.begin() + n_hits) {
                    hits += a.damage;
                    if (n_hits < static_cast<int>(hit_ids.size())) hit_ids[n_hits++] = a.arrow;
                }
            }
        }
        double lane = 0.0;
        if (!enemies.empty()) {
            lane = exposure(move.end) * (me.carrying_battery >= 0 ? 3.2 : 1.5);
            for (const auto& s : enemies) {
                if (s.level <= 0 || s.distance > 15.0) continue;
                const auto& e = eng.players[s.pid];
                if (e.carrying_battery >= 0 || e.pull_ticks > 0 || !clear(move.end, pos(e))) continue;
                const Vec2 aim{e.aim_x, e.aim_y};
                const Vec2 relative = move.end - pos(e);
                const double along = dot(aim, relative);
                const double side = std::abs(dot(left(aim), relative));
                if (along > 0.0 && along <= 8.0 && side < 1.25)
                    lane += (1.25 - side) * (s.level == 3 ? 5.0 : 2.0);
                if (me.carrying_battery < 0 || s.level < 2 || s.distance < 2.2 ||
                    !clear(here, pos(e))) continue;
                const bool dash_chance = !e.exhausted && eng.tick - mem.tracks[e.id].dash_tick >
                    rules.dash_cd + rules.dash_ticks;
                const bool lethal = s.level == 3 || (s.level == 2 && (me.hp <= rules.lv2_dmg || dash_chance));
                const int speed_level = lethal ? 3 : 2;
                if (s.distance > projectile_range(speed_level) ||
                    dot(aim, unit(here - pos(e))) < 0.79) continue;

                // Change the carrier's velocity before a shot if a drawn bow is covering the exit.
                const double speed = projectile_speed(speed_level);
                const double seconds = std::max(0.05, (s.distance - rules.bow_muzzle_offset) / speed);
                const Vec2 fire_from = pos(e) + mem.tracks[e.id].velocity * (1.0 / rules.tick_rate);
                const Vec2 previous_velocity = mem.tracks[me.id].velocity;
                const Vec2 intercept = here + previous_velocity * seconds;
                const Vec2 line = unit(intercept - fire_from);
                const int impact = std::clamp(static_cast<int>(std::ceil(seconds * rules.tick_rate)), 2, lookahead);
                const double offset = std::abs(dot(left(line), points[impact - 1] - fire_from));
                const double weight = s.level == 3 ? 5.0 : lethal ? 2.7 : 1.15;
                lane += std::max(0.0, 1.08 - offset) * weight;
            }
        }
        move.damage = hits + hot * 0.65;
        move.danger = 3.1 * hits + 1.5 * hot + scrape + future + lane;
        if (hits > 0.0 && move.damage >= me.hp) move.danger += 100.0;
        const Vec2 traveled = move.end - here;
        const double gain = dot(traveled, preferred);
        const double useful = std::min(gain, std::max(0.0, gap(here, plan.point) - plan.radius * 0.79));
        double travel_value = 5.5 * (plan.opening ? gain : (0.66 * gain + 0.34 * useful));
        if (length(preferred) < 0.1) travel_value -= 1.25 * length(traveled);
        move.score = travel_value - move.danger;
        return move;
    }

    bool dash_ready() const {
        return me.carrying_battery < 0 && me.dash_ticks_left == 0 && me.dash_cd <= 1 &&
            me.stun_ticks <= 1 && !me.exhausted && me.stamina >= rules.dash_cost + 2.5;
    }

    Move choose_move(bool dash, Vec2 preferred, const Plan& plan, int opponent) const {
        const bool tactical = !missiles.empty() || !eng.molotovs.empty() || !eng.fire_pools.empty() ||
            (opponent >= 0 && gap(here, pos(eng.players[opponent])) < 13.0);
        Move best = simulate(preferred, dash, preferred, plan);
        if (!tactical && (!dash || length(preferred) < 0.05)) return best;
        const Vec2 base = length(preferred) > 0.05 ? preferred : Vec2{1.0, 0.0};
        for (int i = 0; i < 16; ++i) {
            const double angle = i * 0.3926990816987241;
            const Vec2 direction = unit(base * std::cos(angle) + left(base) * std::sin(angle));
            const auto option = simulate(direction, dash, preferred, plan);
            if (option.score > best.score + 0.015) best = option;
        }
        if (!dash && length(preferred) > 0.05) {
            const auto hold = simulate({}, false, preferred, plan);
            if (hold.score > best.score) best = hold;
        }
        return best;
    }

    double damage(int level) const {
        return level == 3 ? rules.lv3_dmg : level == 2 ? rules.lv2_dmg : rules.lv1_dmg;
    }

    double projectile_speed(int level) const {
        return level == 3 ? rules.lv3_speed : level == 2 ? rules.lv2_speed : rules.lv1_speed;
    }

    double projectile_range(int level) const {
        return level == 3 ? rules.lv3_range : level == 2 ? rules.lv2_range : rules.lv1_range;
    }

    Shot find_shot(Vec2 origin, int level, const Plan& plan) const {
        Shot best;
        if (level <= 0) return best;
        const double speed = projectile_speed(level) / rules.tick_rate;
        const double range = projectile_range(level), dmg = damage(level);
        const double hit_r = rules.bow_arrow_hit_radius + rules.player_radius;
        constexpr int horizon = 19;
        const int steps = std::max(1, static_cast<int>(std::ceil(speed / rules.bow_arrow_substep_max)));
        const double increment = speed / steps;
        for (const auto& s : enemies) {
            const auto& e = eng.players[s.pid];
            if (gap(origin, pos(e)) > range + 1.4) continue;
            const auto& tr = mem.tracks[e.id];
            const bool thief = e.pull_target_cart == me.team ||
                (e.pull_target_charger >= 0 && eng.chargers[e.pull_target_charger].last_team == me.team);
            const bool passive = e.carrying_battery >= 0 || e.pull_ticks > 0 ||
                e.exhausted || e.stun_ticks > 0;
            const Vec2 mean = tr.velocity * 0.72 + tr.previous * 0.28;
            std::array<std::array<Vec2, horizon + 1>, 3> paths{};
            for (auto& motion : paths) motion[0] = pos(e);
            const std::array<Vec2, 3> velocities{tr.velocity, mean, tr.velocity * 0.22};
            for (int j = 1; j <= horizon; ++j) {
                for (int k = 0; k < 3; ++k) {
                    Vec2 delta = velocities[k] * (1.0 / rules.tick_rate);
                    if (j == 1 && e.dash_ticks_left > 0) delta = {e.dash_vx, e.dash_vy};
                    if (e.pull_ticks > 0 && length(tr.velocity) < 0.4) delta = {};
                    paths[k][j] = slide(paths[k][j - 1], delta);
                }
            }
            int at = 1;
            while (at < horizon && gap(origin, paths[0][at]) > rules.bow_muzzle_offset + speed * at + 0.15)
                ++at;
            const std::array<Vec2, 6> aims{
                paths[0][at], paths[1][at], paths[2][at], pos(e),
                paths[0][std::max(1, at - 1)], paths[0][std::min(horizon, at + 1)]
            };
            for (const Vec2 point : aims) {
                const Vec2 aim = unit(point - origin);
                if (length(aim) < 0.01) continue;
                std::array<double, 3> match{};
                int impact = horizon + 1;
                Vec2 arrow = origin + aim * rules.bow_muzzle_offset;
                for (int j = 0; j < horizon * steps; ++j) {
                    arrow = arrow + aim * increment;
                    if (rules.bow_muzzle_offset + (j + 1) * increment >= range ||
                        eng.map.is_blocked(static_cast<int>(arrow.x), static_cast<int>(arrow.y))) break;
                    const int t = j / steps + 1;
                    for (int k = 0; k < 3; ++k) {
                        const double miss = gap(arrow, paths[k][t]);
                        match[k] = std::max(match[k], std::clamp((hit_r + 0.09 - miss) / 0.29, 0.0, 1.0));
                        if (miss <= hit_r) impact = std::min(impact, t);
                    }
                }
                if (impact > horizon) continue;
                double chance = 0.56 * match[0] + 0.27 * match[1] + 0.17 * match[2];
                if (!passive && impact > rules.decision_ticks) {
                    const bool dash_recent = eng.tick - tr.dash_tick <= rules.dash_cd + rules.dash_ticks;
                    const Vec2 side = left(aim) * 0.85;
                    const bool cramped = !open(paths[0][at] + side, rules.player_radius) &&
                                         !open(paths[0][at] - side, rules.player_radius);
                    const double penalty = cramped ? 0.025 : dash_recent ? 0.048 : 0.076;
                    chance *= std::max(0.40, 1.0 - penalty * (impact - rules.decision_ticks));
                }
                const bool lethal = e.hp <= dmg + 0.001;
                const bool contest = plan.opening && gap(pos(e), center) < 4.2;
                const bool urgent = thief || (s.distance < 5.3 && (s.level >= 2 || contest));
                const bool useful = lethal || urgent || (level >= 2 &&
                    (e.carrying_battery >= 0 || s.distance < 6.7 || e.id == focus ||
                     (e.hp <= 90.0 && impact <= 7)));
                const double utility = (lethal ? 54.0 : 0.30 * dmg) + (thief ? 44.0 : 0.0) +
                    (e.carrying_battery >= 0 ? 15.0 : 0.0) + (e.id == focus ? 5.0 : 0.0) +
                    (s.level >= 2 && s.distance < 8.0 ? 8.0 : 0.0) + (contest ? 7.0 : 0.0);
                const double score = utility * chance - 0.44 * impact + (useful ? 6.0 : 0.0);
                const double threshold = thief ? 0.40 : lethal ? 0.53 : 0.69;
                const bool worth = useful && chance >= threshold && (level >= 2 || lethal || thief || urgent);
                if ((worth && !best.worth) || (worth == best.worth && score > best.score))
                    best = {aim, score, chance, e.id, impact, worth, lethal};
            }
        }
        if (best.worth) return best;
        // A drone that is supporting the fight is worth a spare lethal shot.
        for (const auto& d : eng.drones) {
            if (!d.active || d.team == me.team || best.score >= 22.0) continue;
            const double distance = gap(origin, pos(d));
            if (distance > std::min(10.0, range - 0.15) || distance < 0.65 ||
                !clear(origin, pos(d)) || d.hp > std::max(30.0, dmg)) continue;
            best = {unit(pos(d) - origin), 24.0, 0.83, -1, static_cast<int>(std::ceil(distance / speed)), true, true};
        }
        return best;
    }

    bool lob(Action& a, const Move& move, const Plan& plan) const {
        if (me.fire_cd > 1 || me.dash_ticks_left > 1 || me.molotov_ammo == 0 ||
            me.melee_windup_left > 0 || me.pull_ticks > 0) return false;
        Vec2 winner{};
        double best = 15.0;
        const double radius = rules.molotov_radius + rules.player_radius;
        for (const auto& s : enemies) {
            if (s.distance > rules.molotov_range + 1.15) continue;
            const auto& e = eng.players[s.pid];
            const int flight = std::max(rules.molotov_min_flight_ticks,
                static_cast<int>(std::ceil(s.distance * rules.tick_rate / rules.molotov_flight_speed)));
            const Vec2 future = predict(e, mem.tracks[e.id].velocity, flight + 3);
            const Vec2 mid = (pos(e) + future) * 0.5;
            for (const auto& land : {future, mid, pos(e)}) {
                if (gap(move.first, land) > rules.molotov_range - 0.08 ||
                    gap(here, land) < 3.6 || !open(land, 0.16) || heat(land, flight) > 0.1) continue;
                if ((plan.opening || plan.job == Job::Pick || plan.job == Job::Deliver) &&
                    gap(plan.point, land) < radius + 0.68 && clear(land, plan.point)) continue;
                bool friendly = false;
                for (int j = 0; j < 4; ++j) {
                    const auto& ally = eng.players[me.team * 4 + j];
                    if (!ally.alive) continue;
                    const Vec2 lead = ally.id == me.id ? move.end :
                        predict(ally, mem.tracks[ally.id].velocity, flight + 5);
                    const bool present = gap(pos(ally), land) < radius + 0.72 && clear(land, pos(ally));
                    const bool approaching = gap(lead, land) < radius + 0.92 && clear(land, lead);
                    if (present || approaching) { friendly = true; break; }
                }
                if (friendly) continue;
                double score = 0.0;
                for (const auto& x : enemies) {
                    const auto& target = eng.players[x.pid];
                    const Vec2 lead = predict(target, mem.tracks[target.id].velocity, flight);
                    const double d = gap(lead, land);
                    if (d >= radius || !clear(lead, land)) continue;
                    double value = 8.0 + (radius - d) * 2.7;
                    if (!x.clear) value += 5.0;
                    if (target.carrying_battery >= 0) value += 6.0;
                    if (target.hp <= 28.0) value += 4.0;
                    if (target.pull_ticks > 0) value -= 3.0;
                    if (length(mem.tracks[target.id].velocity) > 3.5) value -= 3.0;
                    score += value;
                }
                if (score > best) { best = score; winner = land; }
            }
        }
        if (best <= 15.0) return false;
        a.throw_molotov = true;
        a.molotov_tx = winner.x;
        a.molotov_ty = winner.y;
        return true;
    }

    bool pick(Action& a, const Plan& plan, const Move& move) const {
        if (plan.job != Job::Pick || me.melee_windup_left > 0 ||
            me.bat_debounce_cd >= rules.decision_ticks || me.dash_ticks_left > 0) return false;
        const auto& b = eng.batteries[plan.battery];
        if (b.loc == BatLoc::Hidden || gap(move.end, plan.point) > plan.radius + 0.12) return false;
        if (move.damage >= me.hp * 0.70) return false;
        if (plan.hostile) {
            if (b.loc == BatLoc::OnCharger && eng.chargers[b.owner_id].protect_ticks >= rules.decision_ticks)
                return false;
            const double exposed = exposure(move.end);
            const int duration = b.loc == BatLoc::OnCart ? rules.pull_enemy_ticks : rules.charger_steal_ticks;
            if (me.pull_ticks + rules.decision_ticks < duration &&
                ((me.pull_ticks == 0 && exposed > 2.25) || move.damage >= rules.pull_interrupt_dmg ||
                 (me.pull_ticks > 0 && exposed > 3.25))) return false;
        }
        a.pick_battery = plan.battery;
        return true;
    }

    bool relay_to_captain(Action& a, const Plan& plan, const Move& move, const Battery& battery) {
        // The captain sets bit 7 only on a decision where he has actually requested battery 3.
        constexpr uint32_t accepts_relay = 1u << 7;
        if ((board.get(0) & accepts_relay) == 0 || me.bat_debounce_cd != 0 ||
            me.stun_ticks > 1 || battery.id != 3 || battery.charge <= 95.0 ||
            eng.tick >= 8 * rules.tick_rate || gap(here, center) >= 11.0 ||
            gap(here, pos(cart)) <= 4.5) return false;
        if (heat(here, 2) <= 0.1 && heat(move.end, 5) <= 0.1 && move.danger <= 6.1) return false;

        const auto& captain = eng.players[me.team * 4];
        if (!captain.alive || captain.carrying_battery >= 0 || captain.bat_debounce_cd > 0) return false;
        const Vec2 receiver = predict(captain, mem.tracks[captain.id].velocity, 1);
        const Vec2 heading = unit(receiver - move.first);
        Vec2 landing = move.first;
        for (int i = 1; i <= rules.bat_throw_check_steps; ++i) {
            const Vec2 pt = move.first + heading * (rules.bat_throw_range * i / rules.bat_throw_check_steps);
            if (!open(pt, rules.bat_throw_check_radius)) break;
            landing = pt;
        }
        const double receiver_gap = gap(landing, receiver);
        if (receiver_gap > rules.bat_pickup_r - 0.26 ||
            gap(here, plan.point) - gap(landing, plan.point) < 2.15 ||
            exposure(landing) > exposure(here) || heat(landing, 5) > 0.1) return false;
        for (const auto& seen : enemies) {
            if (gap(landing, pos(eng.players[seen.pid])) < receiver_gap + 1.0) return false;
        }
        a.throw_battery = true;
        aim(a, heading);
        a.charge = !me.exhausted && me.stamina > 25.0 && !enemies.empty();
        mem.yielded = battery.id;
        mem.yield_until = eng.tick + 26;
        publish(-1);
        return true;
    }

    void carry(Action& a, const Plan& plan, const Move& move) {
        const auto& b = eng.batteries[me.carrying_battery];
        const bool available = me.bat_debounce_cd < rules.decision_ticks;
        const double d = std::min(gap(here, plan.point), gap(move.end, plan.point));
        if (available && d <= plan.radius + 0.02) {
            if (plan.job == Job::Charge) {
                a.put_battery = true;
                return;
            }
            if (plan.job == Job::Deliver) {
                if (cart.battery_id < 0 && b.charge > 0.25) {
                    a.put_battery = true;
                    return;
                }
                const bool new_finish = b.charge >= needed;
                const bool restart = charge_here <= 0.025 && b.charge > 0.25;
                const bool useful_swap = b.charge > charge_here + 8.0 &&
                    (charge_here <= replacement_threshold(b.charge) || cart_thief() >= 0 || move.damage >= me.hp);
                if (!owns_finish_fuel() && (new_finish || restart || useful_swap)) {
                    a.swap_battery = true;
                    return;
                }
            }
            if (plan.job == Job::Stash && gap(here, plan.point) <= plan.radius + 0.16) {
                a.drop_battery = true;
                mem.staged = b.id;
                mem.stage_tick = eng.tick;
                return;
            }
        }
        if (relay_to_captain(a, plan, move, b)) return;
        if (!available || (move.damage < me.hp * 0.78 && move.danger < 10.0)) return;
        double best = 0.0;
        for (int s = 0; s < 4; ++s) {
            const auto& mate = eng.players[me.team * 4 + s];
            const double dmate = gap(move.first, pos(mate));
            if (s == me.slot || !mate.alive || mate.carrying_battery >= 0 ||
                dmate > rules.bat_throw_range + rules.bat_pickup_r + 0.6 || dmate < 1.3) continue;
            if (s == 0 && b.id == 3 && eng.tick < 8 * rules.tick_rate && move.damage < me.hp * 0.78) continue;
            const Vec2 dir = unit(pos(mate) - move.first);
            const Vec2 land = move.first + dir * rules.bat_throw_range;
            if (!open(land, rules.bat_throw_check_radius) || !clear(move.first, land)) continue;
            const double advance = gap(here, plan.point) - gap(land, plan.point);
            if (move.damage < me.hp * 0.78 && (advance < 2.2 || exposure(land) > exposure(here))) continue;
            double separation = 6.0;
            for (const auto& e : enemies) separation = std::min(separation, gap(land, pos(eng.players[e.pid])));
            const double score = separation - 2.0 * gap(land, pos(mate));
            if (score > best) {
                best = score;
                a.throw_battery = true;
                a.aim_x = dir.x;
                a.aim_y = dir.y;
            }
        }
        if (a.throw_battery) {
            mem.yielded = b.id;
            mem.yield_until = eng.tick + 26;
            publish(-1);
        }
    }

    bool prepare(const Plan& plan, int opponent, const Move& move) const {
        if (opponent < 0) return false;
        const auto& e = eng.players[opponent];
        const double d = gap(here, pos(e));
        if (clear(here, pos(e)) || clear(move.end, pos(e))) {
            if (plan.opening && gap(here, center) > 1.5 &&
                gap(pos(e), center) > gap(here, center) + 2.65 &&
                (e.charge_level(rules) <= 1 || d > 9.0)) return false;
            return d <= (me.bow_charge > 0 ? 15.8 : 13.6);
        }
        if (d > 7.8 || plan.opening) return false;
        const Vec2 next = predict(e, mem.tracks[e.id].velocity, 8);
        return clear(move.end, next) || e.pull_target_cart == me.team ||
            (d < 5.2 && plan.job != Job::Pick && path(here, pos(e)) < 7.0);
    }

    bool wait_for_lethal(const Shot& shot, const Move& walking, int level) const {
        if (level != 2 || !shot.worth || shot.lethal || shot.target < 0 || walking.damage > 1.0) return false;
        const auto& e = eng.players[shot.target];
        const double d = gap(here, pos(e));
        if (e.pull_target_cart == me.team || e.pull_target_charger >= 0 || d < 4.3 ||
            (d < 7.0 && e.charge_level(rules) >= 3 && e.carrying_battery < 0)) return false;
        const int time = 2 * rules.decision_ticks;
        const double draw_cost = rules.charge_stamina_per_sec * time / rules.tick_rate;
        if (me.bow_charge + time >= rules.bow_lv3_ticks && me.stamina > draw_cost + rules.bow_release_cost + 8.0)
            return true;
        return me.dash_cd <= time + 1 && me.stamina > rules.dash_cost + draw_cost + rules.bow_release_cost + 4.0;
    }

    void aim(Action& a, Vec2 direction) const {
        if (length(direction) < 0.01) return;
        a.aim_x = direction.x;
        a.aim_y = direction.y;
    }

public:
    Turn(const Engine& e, const NavGrid& n, int pid, TeamBoard& b, Memory& m)
        : eng(e), nav(n), rules(e.rules), me(e.players[pid]), cart(e.carts[me.team]), board(b), mem(m),
          here(pos(me)), home(e.map.bases[e.seat_map[me.team]]), center(e.map.center_battery),
          charge_here(cart.battery_id >= 0 ? e.batteries[cart.battery_id].charge : 0.0),
          needed(std::max(0.0, (std::ceil((100.0 - cart.progress - 1e-8) * rules.tick_rate /
              rules.progress_per_sec) - 1.0) * rules.drain_per_sec / rules.tick_rate + 0.0001)),
          walk_speed(rules.move_speed), carry_speed(walk_speed * rules.carry_speed_mult) {
        focus = static_cast<int>(board.get(0) & 15u) - 1;
        for (const auto& c : eng.carts) {
            if (c.team != me.team && (leading < 0 || c.progress > eng.carts[leading].progress)) leading = c.team;
        }
    }

    Action run() {
        observe();
        Action a;
        if (!me.alive) {
            publish(-1);
            mem.station = -1;
            return a;
        }
        const Plan plan = choose_plan();
        const int opponent = choose_enemy(plan);
        const Vec2 preferred = route(plan, approach(plan), opponent);
        ready_missiles();
        const Move walking = choose_move(false, preferred, plan, opponent);
        a.move_x = walking.direction.x;
        a.move_y = walking.direction.y;
        aim(a, length(preferred) > 0.1 ? preferred : Vec2{me.aim_x, me.aim_y});
        mem.target = opponent;
        mem.station = plan.job == Job::Charge ? plan.station : -1;
        publish(me.carrying_battery >= 0 ? me.carrying_battery : plan.job == Job::Pick ? plan.battery : -1);
        if (me.carrying_battery >= 0) {
            carry(a, plan, walking);
            return a;
        }

        const int level = me.charge_level(rules);
        const bool shooting = me.stun_ticks <= 1 && me.fire_cd <= 1 &&
            me.melee_windup_left == 0 && me.stamina > rules.bow_release_cost + 0.35;
        const Shot shot = shooting && level > 0 ? find_shot(walking.first, level, plan) : Shot{};
        const Vec2 target_dir = opponent >= 0 ? unit(pos(eng.players[opponent]) - here) : Vec2{};
        const bool draw = prepare(plan, opponent, walking);
        const bool can_pick = pick(a, plan, walking);
        const bool pick_now = can_pick && gap(here, plan.point) <= plan.radius + 0.45;
        if (pick_now && (!plan.hostile || me.pull_ticks > 0 || !shot.worth)) return a;
        a.pick_battery = -1;

        const bool use_dash = dash_ready() && !pick_now;
        if (use_dash) {
            const Move sliding = choose_move(true, preferred, plan, opponent);
            const bool room = gap(sliding.end, here) > 1.65;
            const bool escape = gap(sliding.end, here) > 0.9 &&
                (walking.damage > sliding.damage + 10.0 ||
                 (walking.danger - sliding.danger > 8.0 && sliding.danger < 8.0));
            const double race_reserve = me.dashes < 2 ? 56.0 : 46.0;
            const bool race = plan.opening && me.dashes < 3 && me.stamina >= race_reserve &&
                gap(here, plan.point) >= 3.6 && !draw && room && sliding.score > walking.score + 5.5;
            const bool makes_shot = shooting && level > 0 &&
                me.stamina > rules.dash_cost + rules.bow_release_cost + 3.8;
            const Shot snap = makes_shot && (opponent >= 0 || escape) ?
                find_shot(sliding.first, std::min(3, level + 1), plan) : Shot{};
            const bool upgrade = snap.worth && level < 3 && room &&
                sliding.damage <= walking.damage + 0.01 &&
                (!shot.worth || snap.score > shot.score + 19.0) && snap.score >= 40.0;
            const bool fast_draw = !shot.worth && draw && room && opponent >= 0 &&
                gap(here, pos(eng.players[opponent])) < 10.5 && sliding.danger <= walking.danger + 1.0 &&
                ((level == 0 && me.stamina >= 94.0 && me.fire_cd <= 1) ||
                 (level == 1 && me.bow_charge + 8 < rules.bow_lv2_ticks && me.stamina >= 83.0) ||
                 (level == 2 && me.bow_charge + 10 < rules.bow_lv3_ticks && me.stamina >= 69.0));
            if (escape || race || upgrade || fast_draw) {
                a.dash = true;
                a.move_x = sliding.direction.x;
                a.move_y = sliding.direction.y;
                aim(a, sliding.direction);
                if (snap.worth && (level > 0 || upgrade)) aim(a, snap.aim);
                else if (!race && (draw || level > 0) && !me.exhausted &&
                         me.stamina >= rules.dash_cost + 4.2) a.charge = true;
                return a;
            }
        }

        if (shot.worth && !(draw && wait_for_lethal(shot, walking, level)) &&
            (walking.damage < me.hp || shot.ticks <= 2)) {
            aim(a, shot.aim);
            return a;
        }
        if (can_pick && (!plan.hostile || !draw)) {
            a.pick_battery = plan.battery;
            return a;
        }

        if (opponent >= 0) {
            const auto& e = eng.players[opponent];
            if (me.melee_windup_left > 0) {
                aim(a, target_dir);
                return a;
            }
            if (me.melee_cd <= 1 && me.dash_ticks_left == 0 &&
                (e.hp <= rules.melee_dmg || e.pull_target_cart == me.team) && clear(here, pos(e)) &&
                gap(walking.end, predict(e, mem.tracks[e.id].velocity, rules.melee_windup)) <
                    rules.melee_range - 0.10) {
                a.melee = true;
                aim(a, target_dir);
                return a;
            }
            if (level < 2 && lob(a, walking, plan)) return a;
        }

        const bool emergency = opponent >= 0 && (eng.players[opponent].pull_target_cart == me.team ||
                                                  gap(here, pos(eng.players[opponent])) < 5.6);
        const double start = emergency ? 19.0 : 44.0;
        const double reserve = level == 3 ? 17.5 : 12.5;
        if (draw && !me.exhausted && me.stamina >= (level == 0 ? start : reserve)) {
            a.charge = true;
        } else if (level > 0) {
            if (shooting && shot.chance >= 0.56 && (level >= 2 || emergency)) aim(a, shot.aim);
            else if (walking.danger < 7.5) a.cancel_charge = true;
            else if (level > 0 && shot.target >= 0) aim(a, shot.aim);
        }
        return a;
    }
};

}  // namespace

// @escort-signal {"word":0,"text":"没有认领电池。"}
// @escort-signal {"mask":112,"word":16,"text":"认领 0 号电池。"}
// @escort-signal {"mask":112,"word":32,"text":"认领 1 号电池。"}
// @escort-signal {"mask":112,"word":48,"text":"认领 2 号电池。"}
// @escort-signal {"mask":112,"word":64,"text":"认领 3 号电池。"}
inline escort::Action decide_self(const escort::Engine& eng, const escort::NavGrid& nav,
                                  int my_pid, escort::TeamBoard& board) {
    static Memory memory;
    if (eng.tick <= memory.tick) memory = Memory{};
    return Turn(eng, nav, my_pid, board, memory).run();
}

}  // namespace contestant
