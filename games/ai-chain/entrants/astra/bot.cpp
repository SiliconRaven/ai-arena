// AI Chain Arena · chain-0.3
// The protocol supplies a fresh world every tick. Navigation chooses a point
// to fight from, then short physics rollouts choose the movement, grip,
// whip and reel inputs together. No map files or per-map coordinates are used.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O3","no-math-errno")
#endif
#include "engine.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <iostream>
#include <queue>

using namespace chain;
namespace {
Engine read_world(const chain_json::Value& o, const Rules& rules) {
    Engine v;
    v.rules = rules;
    v.tick = static_cast<int>(o.get_int("tick", 0));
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
    std::sort(v.players.begin(), v.players.end(), [](const PlayerState& a, const PlayerState& b) { return a.seat < b.seat; });
    v.hit_cooldowns.assign(v.players.size(), std::vector<int>(v.players.size(), 0));
    return v;
}

Vec2 unit(Vec2 v) { return normalize(v, {0, 0}); }
Vec2 limit(Vec2 v, double cap = 1.0) {
    double l = length(v);
    return l > cap ? v * (cap/l) : v;
}
Vec2 left(Vec2 v) { return {-v.y, v.x}; }
double positive(double x) { return std::max(0.0, x); }

double solid_clearance(const Engine& e, Vec2 p) {
    double d = 50;
    for (const Pillar& c : e.pillars) d = std::min(d, length(p-Vec2{c.x,c.y})-c.r);
    for (const Wall& w : e.walls)
        d = std::min(d, length(p-closest_on_segment(p,{w.x1,w.y1},{w.x2,w.y2}))-w.r);
    return d;
}
bool clear_throw(const Engine& e, Vec2 from, Vec2 to) {
    for (const Pillar& c : e.pillars) {
        Vec2 p{c.x,c.y};
        if (len2(p-closest_on_segment(p,from,to)) < (c.r+.68)*(c.r+.68)) return false;
    }
    for (const Wall& w : e.walls)
        if (segment_segment_dist(from,to,{w.x1,w.y1},{w.x2,w.y2}) < w.r+.68) return false;
    return true;
}

// The navigation grid is built in the coordinate system of the observation.
struct Navigation {
    static constexpr double cell = .48;
    int side = 0, np = -1, nw = -1, last_update = -100, last_live = -1;
    double half = 0;
    std::vector<double> floor, wall, radius, cost;
    std::vector<Vec2> points, walk;
    std::vector<double> footing, clearance;
    bool crossing = false;

    // When a bridge skirts a solid, the walkable strip can be narrower
    // than one cell. Add samples exactly along the body's contact surface.
    static Vec2 project_free(const Engine& e,Vec2 p) {
        auto push = [&](Vec2 near,double r) {
            Vec2 delta=p-near;
            const double distance=r+e.rules.player_radius+.009;
            if (len2(delta)<distance*distance)
                p=near+normalize(delta)*distance;
        };
        for (auto& c:e.pillars) push({c.x,c.y},c.r);
        for (auto& w:e.walls) push(closest_on_segment(p,{w.x1,w.y1},{w.x2,w.y2}),w.r);
        return p;
    }
    std::vector<int> parent;
    std::vector<uint64_t> nearby;
    int index(Vec2 p) const {
        int x=static_cast<int>(std::floor((p.x+half)/cell+.5));
        int y=static_cast<int>(std::floor((p.y+half)/cell+.5));
        return x>=0 && y>=0 && x<side && y<side ? y*side+x : -1;
    }
    Vec2 waypoint{};
    int target = 0;

    void prepare(const Engine& e) {
        if (!side) {
            half = std::ceil((e.arena_radius+1.5)/cell)*cell;
            side = int(std::round(2*half/cell))+1;
            const int n = side*side;
            points.resize(n);
            walk.resize(n);
            footing.resize(n);
            clearance.resize(n);
            floor.resize(n);
            wall.resize(n);
            radius.resize(n);
            parent.resize(n);
            cost.resize(n);
            nearby.resize(n);
            for (int i=0; i<n; ++i) {
                Vec2 p{(i%side)*cell-half,(i/side)*cell-half};
                points[i]=p;
                floor[i]=e.ground_margin(p);
                radius[i]=length(p);
            }
        }
        if (np != int(e.pillars.size()) || nw != int(e.walls.size())) {
            np = e.pillars.size();
            nw = e.walls.size();
            last_update = -100;
            for (int i=0;i<side*side;++i) {
                double nearest=50;
                uint64_t mask=0;
                for (int j=0;j<np;++j) {
                    auto& c=e.pillars[j];
                    double gap=length(points[i]-Vec2{c.x,c.y})-c.r;
                    nearest=std::min(nearest,gap);
                    if (gap<1.7 && j<32) mask|=(uint64_t(1)<<j);
                }
                for (int j=0;j<nw;++j) {
                    auto& w=e.walls[j];
                    double gap=length(points[i]-closest_on_segment(points[i],{w.x1,w.y1},{w.x2,w.y2}))-w.r;
                    nearest=std::min(nearest,gap);
                    if (gap<1.7 && j<32) mask|=(uint64_t(1)<<(32+j));
                }
                nearby[i]=mask;
                wall[i]=nearest-e.rules.player_radius;
                walk[i]=points[i];
                footing[i]=floor[i];
                clearance[i]=wall[i];
                if (wall[i]<.01 && wall[i]>-.60 && floor[i]>-.65) {
                    Vec2 free=project_free(e,points[i]);
                    if (e.ground_margin(free)>.002 && solid_clearance(e,free)>=e.rules.player_radius-.001) {
                        walk[i]=free;
                        clearance[i]=.009;
                        footing[i]=e.ground_margin(free);
                    }
                }
            }
        }
    }

    double sample(const std::vector<double>& field, Vec2 p) const {
        double x=(p.x+half)/cell, y=(p.y+half)/cell;
        if (x<0 || y<0 || x>=side-1 || y>=side-1) return -3.;
        int ix=static_cast<int>(x), iy=static_cast<int>(y);
        int i=iy*side+ix;
        return lerp(lerp(field[i],field[i+1],x-ix),
                    lerp(field[i+side],field[i+side+1],x-ix),y-iy);
    }
    double margin(const Engine& e,Vec2 p) const {
        return std::min(e.arena_radius-length(p),sample(floor,p));
    }
    double obstacle(Vec2 p) const { return sample(wall,p)+.82; }

    void update(const Engine& e, int seat) {
        prepare(e);
        const auto& me=e.players[seat];
        int live=0;
        for (auto& f:e.players) live+=f.alive;
        if (e.tick-last_update < (crossing?3:6) && live==last_live && length(waypoint-me.pos)<6.0) return;
        crossing=false;
        last_update=e.tick;
        last_live=live;
        const int n=side*side;
        std::fill(cost.begin(),cost.end(),1e5);
        std::fill(parent.begin(),parent.end(),-1);
        int start=0;
        double near=1e9;
        for (int i=0;i<n;++i) {
            if (footing[i]<.002 || len2(walk[i])>e.arena_radius*e.arena_radius || clearance[i]<-.09) continue;
            double d=len2(walk[i]-me.pos);
            if (d<near) {
                near=d;
                start=i;
            }
        }
        if (near > 1e8) {
            waypoint = {0, 0};
            for (const auto& foe : e.players) {
                if (foe.alive && foe.team != me.team) {
                    target = foe.seat;
                    break;
                }
            }
            return;
        }
        using Node=std::pair<double,int>;
        std::priority_queue<Node,std::vector<Node>,std::greater<Node>> open;
        cost[start]=0;
        open.push({0,start});
        double best=-1e30;
        int goal_id=start;
        // Hold the inside angle in a crowd, but do not abandon a vulnerable
        // opponent to a third player while a single clean shot can finish it.
        bool crowded=live>=3;
        double health=clamp_val(me.hp/75.,.25,1.);
        waypoint=me.pos;
        for (auto& f:e.players) if (f.seat!=seat && f.alive && f.team!=me.team) {
            target=f.seat;
            break;
        }
        std::array<std::array<double,16>,4> push_value{};
        std::array<Vec2,4> led{};
        std::array<double,4> priority{};
        for (const auto& f:e.players) if (f.alive && f.team!=me.team) {
            led[f.seat]=f.pos+limit(f.vel*.20,1.3);
            priority[f.seat]=.036*(100-f.hp)+.013*(100-f.stamina)+(f.embed_state!="air"?1.0:0);
            if (crowded) priority[f.seat]+=.055*positive(33.-f.hp)+(f.slipping?.6:0.);
            for (int j=0;j<16;++j) {
                double angle=j*.392699081699;
                Vec2 dir{std::cos(angle),std::sin(angle)};
                double payoff=0;
                for (double range:{1.25,2.4,3.55}) {
                    Vec2 pushed=f.pos+dir*range;
                    double edge=margin(e,pushed), solid=obstacle(pushed);
                    payoff=std::max(payoff,clamp_val(1.0-edge,0.,1.8)*(2.1-.27*range));
                    payoff=std::max(payoff,clamp_val(1.4-solid,0.,1.8)*(2.5-.48*range));
                }
                push_value[f.seat][j]=payoff;
            }
        }
        while (!open.empty()) {
            auto [g,i]=open.top();
            open.pop();
            if (g>cost[i]) continue;
            Vec2 p=walk[i];
            double margin=std::min(footing[i],e.arena_radius-length(p));
            double base=-.23*g - .60*radius[i] - 3.2*positive(2.2-margin)
                       - 1.65*positive(1.40-wall[i]);
            if (e.arena_radius<5.0) base-=radius[i]*(e.tick>=685 ? 3.0 : .8);
            if (crowded) {
                double pressure=0.;
                Vec2 directions{};
                for (const auto& f:e.players) if (f.team!=me.team && f.alive) {
                    Vec2 arm=led[f.seat]-p;
                    double proximity=clamp_val((8.1-length(arm))*.24,0.,1.);
                    double strength=proximity*(f.embed_state!="air"?.32:1.)*
                                    (.7+.3*clamp_val(f.stamina/24.,0.,1.));
                    pressure+=strength;
                    directions+=unit(arm)*strength;
                }
                base-=(pressure-length(directions))*(1.9-.5*health);
                base-=positive(pressure-1.0)*1.6;
            }
            for (auto& f:e.players) {
                if (!f.alive || f.team==me.team) continue;
                Vec2 future=led[f.seat];
                double d=length(future-p);
                double preferred=f.embed_state!="air" ? 3.55 : (me.hp<36 || me.stamina<13 ? 5.15:4.25);
                double val=base -1.60*std::abs(d-preferred)
                           +priority[f.seat];
                if (d<9) {
                    int angle=int(std::floor(std::atan2(future.y-p.y,future.x-p.x)*2.54647908947+.5));
                    val+=push_value[f.seat][(angle+16)%16];
                }
                if (d<7.8 && val>best) {
                    if (!clear_throw(e,p,future)) val-=4.2;
                    if (f.embed_state=="air") {
                        Vec2 back=p+unit(p-f.ball_pos)*1.25;
                        val-=1.4*positive(1.0-obstacle(back));
                    }
                }
                if (val>best) {
                    best=val;
                    goal_id=i;
                    target=f.seat;
                }
            }
            int x=i%side, y=i/side;
            for (int dy=-1;dy<=1;++dy) for (int dx=-1;dx<=1;++dx) {
                if ((!dx&&!dy) || x+dx<0 || x+dx>=side || y+dy<0 || y+dy>=side) continue;
                int j=i+dy*side+dx;
                double ground=std::min(footing[j],e.arena_radius-length(walk[j]));
                if (ground<.002 || clearance[j]<-.09) continue;
                double step=std::max(.22,length(walk[j]-p));
                double ng=g+step*(1+.78*positive(1.15-ground)+.60*positive(.5-clearance[j]));
                if (ng<cost[j]) {
                    cost[j]=ng;
                    parent[j]=i;
                    open.push({ng,j});
                }
            }
        }
        std::vector<int> path;
        for (int p=goal_id;p>=0;p=parent[p]) path.push_back(p);
        waypoint=walk[start];
        double target_dist=length(me.pos-e.players[target].pos);
        bool passage=length(me.pos)>6.35 && target_dist>6.5 && length(walk[goal_id])+1.0<length(me.pos);
        // Look ahead along the path only as far as the chord remains walkable.
        for (auto it=path.rbegin();it!=path.rend();++it) {
            Vec2 d=walk[*it]-me.pos;
            if (length(d)>4.1) break;
            bool ok=true;
            int samples=std::max(1,int(std::ceil(length(d)/.26)));
            for (int j=1;j<=samples;++j) {
                Vec2 test=me.pos+d*(double(j)/samples);
                if (!e.is_on_ground(test) || solid_clearance(e,test)<e.rules.player_radius-.10) {
                    ok=false;
                    break;
                }
            }
            if (!ok && length(waypoint-me.pos)>.40) break;
            waypoint=walk[*it];
            if (passage && (footing[*it]<1.4 || clearance[*it]<.35)) crossing=true;
        }
    }
};

// Four-seat forward model. The step equations and simultaneous collision
// ordering are adapted from the supplied chain-0.3 engine. Fixed-size scratch
// buffers replace per-substep allocations. Event serialization is unnecessary
// for planning. Obstructed ropes still use the referee's wrap solver.
struct SearchWorld : Engine {
    const Navigation& grid;
    SearchWorld(const Engine& e,const Navigation& nav):Engine(e),grid(nav) {}

    bool is_on_ground(Vec2 p) const {
        if (len2(p)>arena_radius*arena_radius) return false;
        int x=int(std::floor((p.x+grid.half)/grid.cell+.5));
        int y=int(std::floor((p.y+grid.half)/grid.cell+.5));
        if (x>=0 && y>=0 && x<grid.side && y<grid.side) {
            double margin=grid.floor[y*grid.side+x];
            // Signed distance to the union/difference is 1-Lipschitz.
            if (margin>grid.cell*.708) return true;
            if (margin< -grid.cell*.708) return false;
        }
        return Engine::is_on_ground(p);
    }

    template<class Callback>
    void near_solids(Vec2 p,Callback contact) const {
        int i=grid.index(p);
        if (i>=0 && grid.np==int(pillars.size()) && grid.nw==int(walls.size()) && grid.np<32 && grid.nw<32) {
            uint64_t mask=grid.nearby[i];
            while (mask) {
                int j=__builtin_ctzll(mask);
                mask&=mask-1;
                if (j<32) {
                    auto& c=pillars[j];
                    Vec2 center{c.x,c.y};
                    contact(center,c.r,center,"pillar");
                } else {
                    auto& w=walls[j-32];
                    Vec2 a{w.x1,w.y1},b{w.x2,w.y2};
                    contact(closest_on_segment(p,a,b),w.r,(a+b)*.5,"wall");
                }
            }
        } else {
            for (const auto& c:pillars) contact({c.x,c.y},c.r,{c.x,c.y},"pillar");
            for (const auto& w:walls) {
                Vec2 a{w.x1,w.y1},b{w.x2,w.y2};
                contact(closest_on_segment(p,a,b),w.r,(a+b)*.5,"wall");
            }
        }
    }

    struct Rope {double total_length; Vec2 at_hand,at_ball;};
    Rope rope(PlayerState& p) const {
        Vec2 a=p.pos,b=p.ball_pos;
        double d2=len2(b-a);
        int mid=grid.index((a+b)*.5);
        // Distance at the cell centre minus the maximum interpolation error
        // bounds the whole segment away from every solid.
        if (mid>=0) {
            double gap=grid.wall[mid]+rules.player_radius-grid.cell*.708-kChainWrapClearance-.001;
            if (gap>0 && d2<4*gap*gap) {
                p.chain_wrap.clear();
                return {std::sqrt(d2),b,a};
            }
        }
        double x0=std::min(a.x,b.x),x1=std::max(a.x,b.x);
        double y0=std::min(a.y,b.y),y1=std::max(a.y,b.y);
        bool test=false;
        for (const auto& pil:pillars) {
            double r=pil.r+kChainWrapClearance;
            if (pil.x+r<x0 || pil.x-r>x1 || pil.y+r<y0 || pil.y-r>y1) continue;
            Vec2 c{pil.x,pil.y};
            if (len2(c-closest_on_segment(c,a,b))<r*r) {
                test=true;
                break;
            }
        }
        if (!test) for (const auto& w:walls) {
            double r=w.r+kChainWrapClearance;
            if (std::max(w.x1,w.x2)+r<x0 || std::min(w.x1,w.x2)-r>x1 ||
               std::max(w.y1,w.y2)+r<y0 || std::min(w.y1,w.y2)-r>y1) continue;
            if (segment_segment_dist(a,b,{w.x1,w.y1},{w.x2,w.y2})<r) {
                test=true;
                break;
            }
        }
        if (!test) {
            p.chain_wrap.clear();
            return {length(b-a),b,a};
        }
        auto path=solve_chain_path(a,b,p.chain_wrap);
        p.chain_wrap.assign(path.points.begin()+1,path.points.end()-1);
        return {path.total_length,path.points[1],path.points[path.points.size()-2]};
    }
    void advance(const std::vector<Action>& raw_actions) {
        const int n = static_cast<int>(players.size());
        std::array<Action,4> eff{};
        if (finished) return;

        ++tick;
        const double dt = 1.0 / static_cast<double>(std::max(1, rules.tick_hz));
        const int substeps = std::max(1, rules.physics_substeps);
        const double sdt = dt / static_cast<double>(substeps);

        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                if (hit_cooldowns[i][j] > 0) --hit_cooldowns[i][j];
            }
        }

        std::array<Vec2,4> pull_impulse{};
        const double m_p = std::max(0.1, rules.player_mass + 0.5 * rules.chain_mass);
        const double m_b = std::max(0.1, rules.ball_mass + 0.5 * rules.chain_mass);

        // 1. Sanitize actions, update stamina, apply Newton's 3rd Law whip & bidirectional reel impulses.
        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) {
                ps.whip_power_eff = 0.0;
                ps.reel_power_eff = 0.0;
                ps.chain_wrap.clear();
                continue;
            }
            Action act = Action::sanitized((i < static_cast<int>(raw_actions.size())) ? raw_actions[i] : Action{});
            eff[i] = act;
            double target_stance = clamp_val(act.stance, 0.0, 1.0);
            double max_ds = std::max(0.0, rules.stance_change_rate_per_sec) * dt;
            ps.stance = clamp_val(ps.stance + clamp_val(target_stance - ps.stance, -max_ds, max_ds), 0.0, 1.0);

            double wdir_len = std::sqrt(act.whip_x * act.whip_x + act.whip_y * act.whip_y);
            double desired_whip =
                (ps.embed_state == "air" && wdir_len > 1e-6 && act.whip_power > 0.01) ? act.whip_power : 0.0;
            bool blocked_braced_extract =
                (ps.embed_state != "air" && ps.stance >= rules.extract_stance_min && ps.slipping);
            double desired_reel = (!blocked_braced_extract && act.reel_power > 0.01) ? act.reel_power : 0.0;

            double whip_cost = rules.whip_stamina_cost_per_sec * dt * desired_whip;
            double reel_cost = rules.reel_stamina_cost_per_sec * dt * desired_reel;
            double total_cost = whip_cost + reel_cost;

            double eff_whip = 0.0;
            double eff_reel = 0.0;
            // Stamina regenerates whenever none is actually spent, so a bot that keeps requesting a
            // whip at 0 stamina recovers in pulses instead of freezing at 0 forever.
            if (total_cost > 1e-6 && ps.stamina > 1e-9) {
                double scale = (ps.stamina >= total_cost) ? 1.0 : std::max(0.0, ps.stamina / total_cost);
                ps.stamina = std::max(0.0, ps.stamina - total_cost);
                eff_whip = desired_whip * scale;
                eff_reel = desired_reel * scale;
            } else {
                ps.stamina = std::min(rules.max_stamina, ps.stamina + rules.stamina_regen_per_sec * dt);
            }
            ps.whip_power_eff = eff_whip;
            ps.reel_power_eff = eff_reel;

            if (ps.embed_state == "air") {
                ps.extract_progress = 0.0;
                if (eff_whip > 1e-6) {
                    Vec2 wdir = {act.whip_x / wdir_len, act.whip_y / wdir_len};
                    double impulse = rules.whip_max_impulse * eff_whip * dt;
                    ps.ball_vel += wdir * (impulse / m_b);
                    ps.vel -= wdir * (impulse / m_p);
                    pull_impulse[i] -= wdir * impulse;
                    // Active whip generates upward lift against gravity, tapered to zero at the ceiling
                    double lift_scale = (ps.ball_z <= rules.ball_max_z - 0.45)
                                            ? 1.0
                                            : clamp_val((rules.ball_max_z - ps.ball_z) / 0.45, 0.0, 1.0);
                    ps.ball_vz += rules.whip_lift_accel * eff_whip * dt * lift_scale;
                }
                if (eff_reel > 1e-6) {
                    Rope cpath = rope(ps);
                    double dz = rules.ball_hand_z - ps.ball_z;
                    double L_3d = std::sqrt(cpath.total_length*cpath.total_length+dz*dz);
                    if (L_3d > 0.25) {
                        double h_ratio = cpath.total_length / L_3d;
                        double z_ratio = dz / L_3d;
                        Vec2 dir_p = (cpath.total_length > 1e-6)
                                         ? normalize(cpath.at_hand - ps.pos, {1.0, 0.0})
                                         : Vec2{0.0, 0.0};
                        Vec2 dir_b = (cpath.total_length > 1e-6)
                                         ? normalize(cpath.at_ball - ps.ball_pos, -dir_p)
                                         : Vec2{0.0, 0.0};
                        double j_reel = rules.reel_max_impulse * eff_reel * dt;
                        double j_h = j_reel * h_ratio;
                        double j_z = j_reel * z_ratio;
                        ps.ball_vel += dir_b * (j_h / m_b);
                        ps.ball_vz += j_z / m_b;
                        ps.vel += dir_p * (j_h / m_p);
                        pull_impulse[i] += dir_p * j_h;
                    }
                }
            } else {
                ps.ball_vel = {0.0, 0.0};
                ps.ball_vz = 0.0;
                if (eff_reel > 1e-6) {
                    if (ps.stance >= rules.extract_stance_min) {
                        // Braced extraction (blocked_braced_extract ensures !ps.slipping when eff_reel > 0).
                        double dur = std::max(1e-6, rules.extract_duration_sec);
                        ps.extract_progress = std::min(1.0, ps.extract_progress + (eff_reel * dt) / dur);
                        if (ps.extract_progress >= 1.0 - 1e-9) {
                            Rope cpath = rope(ps);
                            ps.embed_state = "air";
                            ps.extract_progress = 0.0;
                            ps.has_embed_pillar = false;
                            Vec2 pop_dir = normalize(cpath.at_ball - ps.ball_pos, {1.0, 0.0});
                            ps.ball_vel = pop_dir * rules.extract_pop_speed;
                            ps.ball_z = std::max(ps.ball_z, 0.35);
                            ps.ball_vz = 5.2;

                        }
                    } else {
                        // Light-stance grapple (stance < extract_stance_min): anchor holds, full reel pulls player along chain.
                        ps.extract_progress = 0.0;
                        Rope cpath = rope(ps);
                        if (cpath.total_length > 0.25) {
                            Vec2 dir_p = normalize(cpath.at_hand - ps.pos, {1.0, 0.0});
                            double j_reel = rules.reel_max_impulse * eff_reel * dt;
                            ps.vel += dir_p * (j_reel / m_p);
                            pull_impulse[i] += dir_p * j_reel;
                        }
                    }
                } else {
                    ps.extract_progress = 0.0;
                }
            }
            double grip_max = lerp(rules.grip_light, rules.grip_braced, ps.stance);
            if ((length(pull_impulse[i]) / dt) > grip_max) {
                ps.slip_timer = rules.slip_recovery_ticks;
                ps.slipping = true;
            }
        }

        // Accumulate per-tick damage & hit credit simultaneously across substeps.
        std::array<double,4> tick_damage{};
        std::array<int,4> tick_attacker{{-1,-1,-1,-1}};
        std::array<std::string,4> tick_cause{};
        std::array<bool,4> tick_hit_slip{};
        std::array<int,4> tick_hit_interrupt_actor{{-1,-1,-1,-1}};
        std::array<bool,4> tick_wall_crushed{};

        // Credit goes to whoever did the most this tick, never to whichever seat index was processed
        // last; an exact tie is settled by a coin derived from the match seed.
        std::array<std::array<double,4>,4> tick_dmg_by{};
        std::array<std::array<double,4>,4> tick_touch_by{};
        auto pick_top = [&](int victim, const std::array<double,4>& by) -> int {
            double best = 0.0;
            int count = 0;
            for (int a = 0; a < n; ++a) {
                if (by[a] > best + 1e-9) {
                    best = by[a];
                    count = 1;
                } else if (by[a] > 0.0 && std::abs(by[a] - best) <= 1e-9) {
                    ++count;
                }
            }
            if (count == 0) return -1;
            uint64_t coin = seed ^ (static_cast<uint64_t>(tick) * 0x9E3779B97F4A7C15ULL) ^
                            (static_cast<uint64_t>(victim + 1) * 0xC2B2AE3D27D4EB4FULL);
            int pick = static_cast<int>(splitmix64(coin) % static_cast<uint64_t>(count));
            for (int a = 0; a < n; ++a) {
                if (by[a] > 0.0 && std::abs(by[a] - best) <= 1e-9) {
                    if (pick-- == 0) return a;
                }
            }
            return -1;
        };
        auto cause_rank = [](const std::string& c) -> int {
            if (c == "wall_crush") return 3;
            if (c == "ball_ko") return 2;
            if (c == "wall_bump") return 1;
            return 0;
        };
        auto record_damage = [&](int victim, int attacker, double dmg, const std::string& cause) {
            if (dmg <= 0.0 || !players[victim].alive) return;
            tick_damage[victim] += dmg;
            if (attacker >= 0 && attacker != victim) {
                tick_dmg_by[victim][attacker] += dmg;
                tick_attacker[victim] = pick_top(victim, tick_dmg_by[victim]);
            }
            if (cause_rank(cause) > cause_rank(tick_cause[victim])) {
                tick_cause[victim] = cause;
            }
        };
        auto record_touch = [&](int victim, int toucher, double impulse) {
            if (impulse <= 0.0 || victim == toucher || !players[victim].alive) return;
            if (players[victim].team == players[toucher].team) return;
            tick_touch_by[victim][toucher] += impulse;
        };

        // 2. Run deterministic substeps with simultaneous collision collection.
        for (int sub = 0; sub < substeps; ++sub) {
            // 2a. Move, integrate, chain constraint, traction/slip check.
            for (int i = 0; i < n; ++i) {
                PlayerState& ps = players[i];
                if (!ps.alive) continue;

                Vec2 mdir = {eff[i].move_x, eff[i].move_y};
                double accel = ps.slipping
                                   ? (rules.move_accel_braced * 0.65)
                                   : lerp(rules.move_accel_light, rules.move_accel_braced, ps.stance);
                if (ps.embed_state != "air" && ps.extract_progress > 0.0) {
                    accel *= rules.extract_move_scale;
                }
                ps.vel += mdir * (accel * sdt);
                double sub_drag = ps.slipping ? rules.slip_drag : lerp(rules.ground_drag_light, rules.ground_drag_braced, ps.stance);
                ps.vel = ps.vel * std::max(0.0, 1.0 - sub_drag * sdt);

                ps.pos += ps.vel * sdt;
                bool ball_over_ground = true;
                if (ps.embed_state == "air") {
                    ps.ball_pos += ps.ball_vel * sdt;

                    // Gravity + partial dynamic swing lift (< gravity so unpowered ball always arcs down)
                    double vh = length(ps.ball_vel);
                    double swing_lift = std::min(rules.gravity * 0.62, 0.038 * vh * vh);
                    ps.ball_vz += (swing_lift - rules.gravity) * sdt;
                    if (ps.ball_z > rules.ball_max_z - 0.25 && ps.ball_vz > 0.0) {
                        ps.ball_vz *= std::max(0.0, 1.0 - 12.0 * sdt);
                    }
                    ps.ball_z += ps.ball_vz * sdt;
                    if (ps.ball_z > rules.ball_max_z) {
                        ps.ball_z = rules.ball_max_z;
                        if (ps.ball_vz > 0.0) ps.ball_vz = 0.0;
                    }

                    ball_over_ground = is_on_ground(ps.ball_pos);
                    if (ball_over_ground) {
                        if (ps.ball_z < -0.30) {
                            // Ball is below cliff lip; active reeling guides it smoothly back up over the deck lip from any depth
                            if (ps.reel_power_eff > 0.1) {
                                ps.ball_z = std::min(0.0, ps.ball_z + 4.2 * sdt);
                                ps.ball_vz = std::max(ps.ball_vz, 4.2);
                            }
                        } else if (ps.ball_z <= 0.0) {
                            ps.ball_z = 0.0;
                            if (ps.ball_vz < -3.0) {
                                ps.ball_vz = -ps.ball_vz * 0.20;
                            } else {
                                ps.ball_vz = 0.0;
                            }
                        }
                        double bdrag_rate =
                            (ps.ball_z <= 0.04 && ps.ball_z >= -0.30) ? rules.ball_ground_drag : rules.ball_air_drag;
                        ps.ball_vel = ps.ball_vel * std::max(0.0, 1.0 - bdrag_rate * sdt);
                    } else {
                        // Over outer abyss or hazard pit: no floor clamp; ball plunges negative under gravity
                        ps.ball_vel = ps.ball_vel * std::max(0.0, 1.0 - rules.ball_air_drag * sdt);
                        ps.ball_vz *= std::max(0.0, 1.0 - 0.15 * sdt);
                    }
                } else {
                    ps.ball_vel = {0.0, 0.0};
                    ps.ball_vz = 0.0;
                    if (ps.embed_state == "ground") {
                        ps.ball_z = 0.0;
                    } else {
                        ps.ball_z = clamp_val(ps.ball_z, 0.35, 1.25);
                    }
                }

                // Taut 3D chain constraint & void hanging-weight cliff-drag (with obstacle-wrapping polyline)
                Rope cpath = rope(ps);
                double L_h = cpath.total_length;
                double dz_c = ps.ball_z - rules.ball_hand_z;
                double L_3d = std::sqrt(L_h*L_h+dz_c*dz_c);

                // Void hanging-weight cliff-drag pull whenever ball hangs below deck (over void/pit or tucked under cliff lip)
                if (ps.embed_state == "air" && ((!ball_over_ground && ps.ball_z < -0.15) || ps.ball_z < -0.30)) {
                    double hang_frac = clamp_val((-ps.ball_z - 0.15) / 1.15, 0.0, 1.0);
                    double taut_scale = (L_3d >= rules.chain_length - 0.20) ? 1.0 : 0.45;
                    double f_hang = (rules.ball_mass + 0.65 * rules.chain_mass) * rules.gravity * hang_frac * taut_scale;
                    Vec2 dir_p = (L_h > 1e-4)
                                     ? normalize(cpath.at_hand - ps.pos, {1.0, 0.0})
                                     : normalize(ps.ball_pos - ps.pos, {1.0, 0.0});
                    double j_hang = f_hang * sdt;
                    ps.vel += dir_p * (j_hang / m_p);
                    pull_impulse[i] += dir_p * j_hang;
                }

                if (L_3d > rules.chain_length && L_3d > 1e-9) {
                    double excess = L_3d - rules.chain_length;
                    double h_ratio = L_h / L_3d;
                    double z_ratio = dz_c / L_3d;
                    Vec2 dir_p = (L_h > 1e-6)
                                     ? normalize(cpath.at_hand - ps.pos, {1.0, 0.0})
                                     : Vec2{0.0, 0.0};
                    Vec2 dir_b = (L_h > 1e-6)
                                     ? normalize(cpath.at_ball - ps.ball_pos, -dir_p)
                                     : Vec2{0.0, 0.0};
                    if (ps.embed_state != "air") {
                        if (L_h > 1e-6) {
                            double max_h = std::sqrt(std::max(0.0, rules.chain_length * rules.chain_length - dz_c * dz_c));
                            double h_excess = std::max(0.0, L_h - max_h);
                            ps.pos += dir_p * h_excess;
                            double v_rel = -dot(ps.vel, dir_p);
                            if (v_rel > 0.0) {
                                double jt = v_rel * (1.0 - rules.tension_damping) * m_p;
                                ps.vel += dir_p * (jt / m_p);
                                pull_impulse[i] += dir_p * jt;
                            }
                        }
                    } else {
                        double w_body_eff = (h_ratio * h_ratio) / m_p;
                        double w_ball_eff = 1.0 / m_b;
                        double w_sum = w_body_eff + w_ball_eff;

                        double lambda_pos = excess / w_sum;
                        ps.pos += dir_p * (lambda_pos * (h_ratio / m_p));
                        ps.ball_pos += dir_b * (lambda_pos * (h_ratio / m_b));
                        ps.ball_z -= lambda_pos * (z_ratio / m_b);
                        if (ps.ball_z > rules.ball_max_z) ps.ball_z = rules.ball_max_z;

                        double v_rel = -h_ratio * dot(ps.vel, dir_p) - h_ratio * dot(ps.ball_vel, dir_b) +
                                       z_ratio * ps.ball_vz;
                        if (v_rel > 0.0) {
                            double jt = v_rel * (1.0 - rules.tension_damping) / w_sum;
                            ps.vel += dir_p * (jt * h_ratio / m_p);
                            ps.ball_vel += dir_b * (jt * h_ratio / m_b);
                            ps.ball_vz -= jt * z_ratio / m_b;
                            pull_impulse[i] += dir_p * (jt * h_ratio);
                        }
                    }
                }
            }

            // 2b. Collect collisions simultaneously before mutating velocities/states for pair interactions.
            std::array<Vec2,4> body_dpos{};
            std::array<Vec2,4> body_dvel{};
            std::array<Vec2,4> ball_dpos{};
            std::array<Vec2,4> ball_dvel{};
            std::array<bool,4> sub_hit_slip{};
            std::array<std::string,4> sub_embed_kind{};
            std::array<Vec2,4> sub_embed_ball_pos{};
            std::array<Vec2,4> sub_embed_pil_pos{};

            // Pass 1: Body vs Pillar & Wall (reads immutable pre-substep positions & embed_state)
            auto collide_body_obstacle = [&](int i, const Vec2& obs_pt, double obs_r) {
                Vec2 d = players[i].pos - obs_pt;
                double min_d = rules.player_radius + obs_r;
                if (len2(d)>=min_d*min_d) return;
                double dist = length(d);
                if (dist < min_d) {
                    Vec2 nrm = normalize(d, {1.0, 0.0});
                    body_dpos[i] += nrm * (min_d - dist);
                    double vn = dot(players[i].vel, nrm);
                    if (vn < 0.0) {
                        double impact = -vn;
                        body_dvel[i] -= nrm * ((1.0 + rules.wall_restitution) * vn);
                        if (impact >= rules.wall_min_speed && !tick_wall_crushed[i]) {
                            int atk = -1;
                            if (tick_attacker[i] >= 0) {
                                atk = tick_attacker[i];
                            } else if (players[i].last_attacker >= 0 &&
                                       (tick - players[i].last_hit_tick) <= rules.wall_smash_window_ticks) {
                                atk = players[i].last_attacker;
                            }
                            bool direct_hammer_crush = false;
                            if (rules.wall_smash_instant_kill && atk >= 0 && atk < n && players[atk].alive &&
                                players[atk].embed_state == "air" && players[atk].ball_z >= -0.65) {
                                Vec2 body_to_ball = players[atk].ball_pos - players[i].pos;
                                double b_to_body = length(body_to_ball);
                                double crush_reach =
                                    rules.ball_radius + rules.player_radius + rules.wall_crush_margin;
                                // The hammer itself must drive the victim into the obstacle: in (near)
                                // contact, on the far side from the obstacle, and still moving toward it.
                                // A victim merely knocked back into a wall takes normal wall damage.
                                double ball_push = dot(players[atk].ball_vel, nrm * -1.0);
                                if (b_to_body <= crush_reach &&
                                    dot(normalize(body_to_ball, nrm), nrm) >= 0.2 &&
                                    ball_push >= rules.wall_crush_ball_speed) {
                                    direct_hammer_crush = true;
                                }
                            }
                            double dmg = direct_hammer_crush
                                             ? rules.max_hp
                                             : (impact - rules.wall_min_speed) * rules.wall_damage_scale;
                            record_damage(i, direct_hammer_crush ? atk : -1, dmg,
                                          direct_hammer_crush ? "wall_crush" : "wall_bump");
                            if (direct_hammer_crush) {
                                tick_wall_crushed[i] = true;
                            }

                        }
                    }
                }
            };
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                near_solids(players[i].pos,[&](Vec2 q,double r,Vec2,const char*) {
                    collide_body_obstacle(i,q,r);
                });
            }

            // Pass 2: Ball vs Pillar & Wall (defer embed state/pos mutations to simultaneous commit for seat symmetry)
            auto collide_ball_obstacle = [&](int i, const Vec2& obs_pt, double obs_r, const Vec2& anchor_pos, const char* kind) {
                if (!sub_embed_kind[i].empty()) return;
                Vec2 bd = players[i].ball_pos - obs_pt;
                double bmin = rules.ball_radius + obs_r;
                if (len2(bd)>=bmin*bmin) return;
                double bdist = length(bd);
                if (bdist < bmin) {
                    Vec2 nrm = normalize(bd, {1.0, 0.0});
                    double vn = dot(players[i].ball_vel, nrm);
                    if (vn < 0.0 && (-vn) >= rules.pillar_embed_speed) {
                        sub_embed_kind[i] = kind;
                        sub_embed_pil_pos[i] = anchor_pos;
                        sub_embed_ball_pos[i] = obs_pt + nrm * (obs_r + rules.ball_radius * 0.85);
                        ball_dpos[i] = {0.0, 0.0};
                        ball_dvel[i] = {0.0, 0.0};

                    } else {
                        ball_dpos[i] += nrm * (bmin - bdist);
                        if (vn < 0.0) {
                            ball_dvel[i] -= nrm * (1.85 * vn);
                        }
                    }
                }
            };
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive || players[i].embed_state != "air" || players[i].ball_z < -0.55) continue;
                if (players[i].ball_z < -0.30 && is_on_ground(players[i].ball_pos)) continue;
                near_solids(players[i].ball_pos,[&](Vec2 q,double r,Vec2 anchor,const char* kind) {
                    collide_ball_obstacle(i,q,r,anchor,kind);
                });
            }

            // Ball i vs Body j (accumulate raw knockback per victim for seat-order symmetry & single grip resistance)
            struct PendingSandwich {
                int attacker;
                int victim;
                Vec2 nrm;
            };
            std::array<Vec2,4> sub_raw_kb_vec{};
            std::array<bool,4> sub_had_valid_hit{};
            std::array<PendingSandwich,12> pending_sandwiches;
            int sandwiches = 0;

            for (int i = 0; i < n; ++i) {
                if (!players[i].alive || players[i].embed_state != "air" || players[i].ball_z < -0.65) continue;
                if (players[i].ball_z < -0.30 && is_on_ground(players[i].ball_pos)) continue;
                for (int j = 0; j < n; ++j) {
                    if (i == j || !players[j].alive) continue;
                    if (!rules.friendly_fire && players[i].team == players[j].team) continue;

                    Vec2 d = players[j].pos - players[i].ball_pos;
                    double min_d = rules.ball_radius + rules.player_radius;
                    if (len2(d)>=min_d*min_d) continue;
                    double dist=length(d);
                    if (dist < min_d) {
                        Vec2 nrm = normalize(d, {1.0, 0.0});
                        double overlap = min_d - dist;
                        body_dpos[j] += nrm * (overlap * 0.6);
                        ball_dpos[i] -= nrm * (overlap * 0.4);

                        double v_rel = dot(players[i].ball_vel - players[j].vel, nrm);
                        if (v_rel > 0.0) {
                            double w_ball = 1.0 / rules.ball_mass;
                            double w_body = 1.0 / rules.player_mass;
                            double jimp = (1.0 + 0.65) * v_rel / (w_ball + w_body);
                            double raw_kb = jimp * rules.hit_knockback_scale;
                            record_touch(j, i, jimp);
                            sub_raw_kb_vec[j] += nrm * raw_kb;

                            // A braced target anchored by ground grip behaves as a stiffer mass, so the
                            // ball rebounds crisply instead of dribbling forward into a guarding fighter.
                            double grip_j = players[j].slipping
                                                ? 0.0
                                                : lerp(rules.grip_light, rules.grip_braced, players[j].stance);
                            double absorbed_i = grip_j * rules.hit_grip_absorb_sec;
                            double eff_kb_i = std::max(raw_kb * rules.hit_min_knockback_factor, raw_kb - absorbed_i);
                            double kb_ratio = (raw_kb > 1e-9) ? (eff_kb_i / raw_kb) : 1.0;
                            double jimp_ball = (1.0 + 0.65) * v_rel / (w_ball + w_body * kb_ratio);
                            ball_dvel[i] -= nrm * (jimp_ball * w_ball);

                            if (v_rel >= rules.hit_min_speed && hit_cooldowns[i][j] == 0) {
                                hit_cooldowns[i][j] = rules.hit_cooldown_ticks;
                                sub_had_valid_hit[j] = true;
                                tick_hit_interrupt_actor[j] = i;
                                double dmg = (v_rel - rules.hit_min_speed) * rules.hit_damage_scale;
                                record_damage(j, i, dmg, "ball_ko");

                                pending_sandwiches[sandwiches++] = {i,j,nrm};
                            }
                        }
                    }
                }
            }

            // Apply single per-substep grip absorption & guard-break to each victim's net knockback vector.
            for (int j = 0; j < n; ++j) {
                if (!players[j].alive) continue;
                double net_raw_kb = length(sub_raw_kb_vec[j]);
                if (net_raw_kb <= 1e-9) continue;
                double w_body = 1.0 / rules.player_mass;
                double grip_j = players[j].slipping
                                    ? 0.0
                                    : lerp(rules.grip_light, rules.grip_braced, players[j].stance);
                double absorbed = grip_j * rules.hit_grip_absorb_sec;
                double eff_kb = std::max(net_raw_kb * rules.hit_min_knockback_factor, net_raw_kb - absorbed);
                body_dvel[j] += sub_raw_kb_vec[j] * ((eff_kb / net_raw_kb) * w_body);
                if (sub_had_valid_hit[j] && (players[j].slipping || net_raw_kb >= grip_j * rules.hit_slip_break_sec)) {
                    sub_hit_slip[j] = true;
                }
            }

            // Evaluate direct hammer+body sandwich crushes AFTER all body_dvel[j] are accumulated (seat-order symmetric).
            double sandwich_gap = std::min(rules.wall_crush_margin, 0.45);
            if (rules.wall_smash_instant_kill && sandwich_gap > 0.0) {
                for (int k=0;k<sandwiches;++k) {
                    const auto& ps_hit=pending_sandwiches[k];
                    int i = ps_hit.attacker;
                    int j = ps_hit.victim;
                    Vec2 nrm = ps_hit.nrm;
                    if (tick_wall_crushed[j]) continue;
                    Vec2 post_vel = players[j].vel + body_dvel[j];
                    auto try_sandwich_crush = [&](const Vec2& obs_pt, double obs_r) -> bool {
                        Vec2 to_obs = obs_pt - players[j].pos;
                        double pd = length(to_obs);
                        if (pd > obs_r + rules.player_radius + sandwich_gap) return false;
                        Vec2 pdir = normalize(to_obs, nrm);
                        double align = dot(nrm, pdir);
                        if (align < 0.65) return false;
                        double perp_d = pd * std::sqrt(std::max(0.0, 1.0 - align * align));
                        if (perp_d >= obs_r + rules.player_radius) return false;
                        if (dot(post_vel, pdir) < rules.wall_min_speed) return false;

                        tick_wall_crushed[j] = true;
                        record_damage(j, i, rules.max_hp, "wall_crush");

                        return true;
                    };
                    bool crushed = false;
                    for (const auto& pil : pillars) {
                        if (try_sandwich_crush({pil.x, pil.y}, pil.r)) {
                            crushed = true;
                            break;
                        }
                    }
                    if (!crushed) {
                        for (const auto& w : walls) {
                            Vec2 q = closest_on_segment(players[j].pos, {w.x1, w.y1}, {w.x2, w.y2});
                            if (try_sandwich_crush(q, w.r)) {
                                break;
                            }
                        }
                    }
                }
            }

            // Ball i vs Ball j (elastic clash with sparks; embedded balls act as fixed anchors)
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (int j = i + 1; j < n; ++j) {
                    if (!players[j].alive) continue;
                    bool emb_i = (players[i].embed_state != "air");
                    bool emb_j = (players[j].embed_state != "air");
                    if (emb_i && emb_j) continue;
                    if (std::abs(players[i].ball_z - players[j].ball_z) > rules.clash_max_dz) continue;
                    Vec2 d = players[j].ball_pos - players[i].ball_pos;
                    double min_d = rules.ball_radius * 2.0;
                    if (len2(d)>=min_d*min_d) continue;
                    double dist=length(d);
                    if (dist < min_d) {
                        Vec2 nrm = normalize(d, {1.0, 0.0});
                        double overlap = min_d - dist;
                        if (emb_i) {
                            ball_dpos[j] += nrm * overlap;
                        } else if (emb_j) {
                            ball_dpos[i] -= nrm * overlap;
                        } else {
                            ball_dpos[i] -= nrm * (0.5 * overlap);
                            ball_dpos[j] += nrm * (0.5 * overlap);
                        }

                        Vec2 vi = emb_i ? Vec2{0.0, 0.0} : players[i].ball_vel;
                        Vec2 vj = emb_j ? Vec2{0.0, 0.0} : players[j].ball_vel;
                        double v_rel = dot(vi - vj, nrm);
                        if (v_rel > 0.0) {
                            double w = 1.0 / rules.ball_mass;
                            if (emb_i) {
                                double jimp = (1.0 + rules.ball_clash_restitution) * v_rel / w;
                                ball_dvel[j] += nrm * (jimp * w);
                            } else if (emb_j) {
                                double jimp = (1.0 + rules.ball_clash_restitution) * v_rel / w;
                                ball_dvel[i] -= nrm * (jimp * w);
                            } else {
                                double jimp = (1.0 + rules.ball_clash_restitution) * v_rel / (2.0 * w);
                                ball_dvel[i] -= nrm * (jimp * w);
                                ball_dvel[j] += nrm * (jimp * w);
                            }
                            record_touch(i, j, v_rel);
                            record_touch(j, i, v_rel);
                            if (v_rel >= rules.hit_min_speed) {

                            }
                        }
                    }
                }
            }

            // Body i vs Body j
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                for (int j = i + 1; j < n; ++j) {
                    if (!players[j].alive) continue;
                    Vec2 d = players[j].pos - players[i].pos;
                    double min_d = rules.player_radius * 2.0;
                    if (len2(d)>=min_d*min_d) continue;
                    double dist=length(d);
                    if (dist < min_d) {
                        Vec2 nrm = normalize(d, {1.0, 0.0});
                        double overlap = min_d - dist;
                        body_dpos[i] -= nrm * (0.5 * overlap);
                        body_dpos[j] += nrm * (0.5 * overlap);

                        double v_rel = dot(players[i].vel - players[j].vel, nrm);
                        if (v_rel > 0.0) {
                            double w = 1.0 / rules.player_mass;
                            double jimp = 1.35 * v_rel / (2.0 * w);
                            body_dvel[i] -= nrm * (jimp * w);
                            body_dvel[j] += nrm * (jimp * w);
                            record_touch(i, j, jimp);
                            record_touch(j, i, jimp);
                        }
                    }
                }
            }

            // Apply all accumulated collision updates simultaneously.
            for (int i = 0; i < n; ++i) {
                if (!players[i].alive) continue;
                players[i].pos += body_dpos[i];
                players[i].vel += body_dvel[i];
                if (sub_hit_slip[i]) {
                    players[i].slip_timer = std::max(players[i].slip_timer, rules.hit_slip_ticks);
                    players[i].slipping = true;
                    tick_hit_slip[i] = true;
                }
                if (!sub_embed_kind[i].empty()) {
                    players[i].embed_state = sub_embed_kind[i];
                    players[i].extract_progress = 0.0;
                    players[i].embed_pillar_pos = sub_embed_pil_pos[i];
                    players[i].has_embed_pillar = true;
                    players[i].ball_pos = sub_embed_ball_pos[i];
                    players[i].ball_vel = {0.0, 0.0};
                    players[i].ball_z = clamp_val(players[i].ball_z, 0.35, 1.25);
                    players[i].ball_vz = 0.0;
                } else if (players[i].embed_state == "air") {
                    players[i].ball_pos += ball_dpos[i];
                    players[i].ball_vel += ball_dvel[i];
                }
            }
        }

        // 3. Finalize slip recovery timer (using net vector pull force across whip, reel, and chain tension).
        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) continue;
            double grip_max = lerp(rules.grip_light, rules.grip_braced, ps.stance);
            double total_pull = length(pull_impulse[i]) / dt;
            if (total_pull > grip_max) {
                ps.slip_timer = std::max(ps.slip_timer, rules.slip_recovery_ticks);
            } else if (!tick_hit_slip[i] && ps.slip_timer > 0) {
                --ps.slip_timer;
            }
            ps.slipping = (ps.slip_timer > 0);
        }

        // 4. Shrink arena, collapse outer pillars, & apply damage / cliff eliminations simultaneously.
        if (rules.sudden_death_tick > 0 && tick >= rules.sudden_death_tick) {
            arena_radius = std::max(0.0, arena_radius - rules.sudden_death_rate_per_sec * dt);
        } else if (tick >= rules.shrink_start_tick) {
            arena_radius = std::max(rules.min_radius, arena_radius - rules.shrink_rate_per_sec * dt);
        }
        pillars.erase(std::remove_if(pillars.begin(),pillars.end(),[&](const Pillar& p) {
            return len2({p.x,p.y}) > (arena_radius+.25)*(arena_radius+.25);
        }),pillars.end());
        walls.erase(std::remove_if(walls.begin(),walls.end(),[&](const Wall& w) {
            return len2({.5*(w.x1+w.x2),.5*(w.y1+w.y2)}) > (arena_radius+.25)*(arena_radius+.25);
        }),walls.end());

        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) continue;

            if (tick_damage[i] > 0.0 || tick_hit_interrupt_actor[i] >= 0) {
                ps.hp = std::max(0.0, ps.hp - tick_damage[i]);
                if (ps.extract_progress > 0.0) {
                    ps.extract_progress = 0.0;

                }
                if (tick_damage[i] > 0.0 && tick_attacker[i] >= 0) {
                    ps.last_attacker = tick_attacker[i];
                    ps.last_hit_tick = tick;
                    ps.last_hit_cause = tick_cause[i];
                }
            }
            {
                int toucher = pick_top(i, tick_touch_by[i]);
                if (toucher >= 0) {
                    ps.last_toucher = toucher;
                    ps.last_touch_tick = tick;
                }
            }
            if (ps.slipping && ps.extract_progress > 0.0) {
                ps.extract_progress = 0.0;
            }

            bool off_cliff = !is_on_ground(ps.pos);
            bool hp_zero = ps.hp <= 0.0;
            if (off_cliff || hp_zero) {
                ps.alive = false;
                ps.elim_tick = tick;
                ++ps.deaths;

                // Kill credit: the enemy who last damaged this player (within kill_credit_ticks) or,
                // if more recent, the enemy who last pushed them without damage (within
                // touch_credit_ticks): a clash or bump that sends someone into a pit is a kill.
                bool dmg_ok = (ps.last_attacker >= 0 && (tick - ps.last_hit_tick) <= rules.kill_credit_ticks);
                bool touch_ok = (ps.last_toucher >= 0 && (tick - ps.last_touch_tick) <= rules.touch_credit_ticks);
                int killer = -1;
                if (dmg_ok && touch_ok) {
                    killer = (ps.last_touch_tick > ps.last_hit_tick) ? ps.last_toucher : ps.last_attacker;
                } else if (dmg_ok) {
                    killer = ps.last_attacker;
                } else if (touch_ok) {
                    killer = ps.last_toucher;
                }
                bool credited = killer >= 0;
                if (off_cliff) {
                    ps.elim_cause = credited ? "cliff_ko" : "self_cliff";
                } else if (tick_cause[i] == "wall_crush") {
                    ps.elim_cause = "wall_ko";
                } else if (tick_cause[i] == "wall_bump") {
                    ps.elim_cause = credited ? "slam_ko" : "self_wall";
                } else {
                    ps.elim_cause = "ball_ko";
                }

                if (credited) {
                    ++players[killer].kills;
                } else {
                    ++ps.suicides;
                }

            }
        }

        // 4b. Dead-state cleanup, ground/pillar crumble release & ground-embed stall check.
        for (int i = 0; i < n; ++i) {
            PlayerState& ps = players[i];
            if (!ps.alive) {
                ps.slipping = false;
                ps.slip_timer = 0;
                ps.embed_state = "air";
                ps.extract_progress = 0.0;
                ps.has_embed_pillar = false;
                ps.whip_power_eff = 0.0;
                ps.reel_power_eff = 0.0;
                ps.chain_wrap.clear();
                continue;
            }
            if (ps.embed_state == "ground") {
                if (!is_on_ground(ps.ball_pos)) {
                    ps.embed_state = "air";
                    ps.extract_progress = 0.0;
                    ps.has_embed_pillar = false;
                }
            } else if (ps.embed_state == "pillar") {
                bool still_anchored = false;
                for (const auto& pil : pillars) {
                    if (ps.has_embed_pillar) {
                        if (length(ps.embed_pillar_pos - Vec2{pil.x, pil.y}) < 1e-3) {
                            still_anchored = true;
                            break;
                        }
                    } else if (length(ps.ball_pos - Vec2{pil.x, pil.y}) <= pil.r + rules.ball_radius * 0.85 + 0.05) {
                        still_anchored = true;
                        break;
                    }
                }
                if (!still_anchored) {
                    ps.embed_state = "air";
                    ps.extract_progress = 0.0;
                    ps.has_embed_pillar = false;
                }
            } else if (ps.embed_state == "wall") {
                bool still_anchored = false;
                for (const auto& w : walls) {
                    Vec2 mid = {0.5 * (w.x1 + w.x2), 0.5 * (w.y1 + w.y2)};
                    if (ps.has_embed_pillar) {
                        if (length(ps.embed_pillar_pos - mid) < 1e-3) {
                            still_anchored = true;
                            break;
                        }
                    } else {
                        Vec2 q = closest_on_segment(ps.ball_pos, {w.x1, w.y1}, {w.x2, w.y2});
                        if (length(ps.ball_pos - q) <= w.r + rules.ball_radius * 0.85 + 0.05) {
                            still_anchored = true;
                            break;
                        }
                    }
                }
                if (!still_anchored) {
                    ps.embed_state = "air";
                    ps.extract_progress = 0.0;
                    ps.has_embed_pillar = false;
                }
            } else if (ps.embed_state == "air") {
                if (length(ps.ball_pos - ps.pos) >= rules.embed_min_dist &&
                    is_on_ground(ps.ball_pos) &&
                    ps.ball_z <= 0.05 &&
                    ps.ball_z >= -0.05 &&
                    ps.whip_power_eff <= 0.01 &&
                    ps.reel_power_eff <= 0.01 &&
                    length(ps.ball_vel) < rules.ground_embed_speed) {
                    ps.embed_state = "ground";
                    ps.ball_vel = {0.0, 0.0};
                    ps.ball_z = 0.0;
                    ps.ball_vz = 0.0;
                    ps.extract_progress = 0.0;

                }
            }
        }

        // 5. Quantize state at end of tick for bit-identical determinism.
        arena_radius = quantize(arena_radius);
        for (auto& ps : players) {
            ps.pos.x = quantize(ps.pos.x);
            ps.pos.y = quantize(ps.pos.y);
            ps.vel.x = quantize(ps.vel.x);
            ps.vel.y = quantize(ps.vel.y);
            ps.ball_pos.x = quantize(ps.ball_pos.x);
            ps.ball_pos.y = quantize(ps.ball_pos.y);
            ps.ball_vel.x = quantize(ps.ball_vel.x);
            ps.ball_vel.y = quantize(ps.ball_vel.y);
            if (ps.ball_z > rules.ball_max_z) {
                ps.ball_z = rules.ball_max_z;
                if (ps.ball_vz > 0.0) ps.ball_vz = 0.0;
            }
            ps.ball_z = quantize(ps.ball_z);
            ps.ball_vz = quantize(ps.ball_vz);
            ps.hp = quantize(ps.hp);
            ps.stamina = quantize(ps.stamina);
            ps.stance = quantize(ps.stance);
            ps.extract_progress = quantize(ps.extract_progress);
            if (ps.alive) {
                rope(ps);
                for (auto& wp:ps.chain_wrap) wp={quantize(wp.x),quantize(wp.y)};
            } else {
                ps.chain_wrap.clear();
            }
        }

        // 6. Check match termination.
        int team=-1;
        finished=true;
        for (const auto& p:players) if (p.alive) {
            if (team>=0 && team!=p.team) {
                finished=false;
                break;
            }
            team=p.team;
        }
        if (tick>=rules.max_ticks) finished=true;
    }
};

enum class Motion { Route, Close, Retreat, Left, Right, Center, Brake, EvadeL, EvadeR, Inside };
enum class Stroke { Rest, Fire, Drive, Reel, Recall, Wind, SweepL, SweepR, Dash, Lift, Coast, Volley, Burst, Grapple, Block, SpinL, SpinR, Run, FlankL, FlankR, Gather, Pulse, Juke, Strike, Reload, Cover, Snap, Hold };
struct Plan {
    Stroke stroke=Stroke::Rest;
    Motion motion=Motion::Route;
    double brace=.75;
    int setup=0;
    int target=-1;
    double aim_shift=0;
    int switch_at=40;
    Stroke follow=Stroke::Drive;
    double steer=0, move_steer=0, extra_reel=0, power=1;
    Vec2 dodge{};
};
struct Readback {
    Action act;
    double alignment=0;
    int foe=-1;
};

int closest_enemy(const Engine& e, int seat) {
    int t=-1;
    double best=1e30;
    auto& p=e.players[seat];
    for (auto& q:e.players) {
        if (!q.alive || q.team==p.team) continue;
        double d=len2(q.pos-p.pos)+.22*len2(q.pos-p.ball_pos);
        if (d<best) {
            best=d;
            t=q.seat;
        }
    }
    return t;
}

// Recover last tick's horizontal inputs from momentum and the two stamina costs.
// Contacts and taut chains introduce residuals, so this is a predictor only.
Readback infer(const Engine& e, int i, const PlayerState& q) {
    auto& p=e.players[i];
    Readback b;
    auto& a=b.act;
    a.stance = q.stance;
    if (std::abs(q.stance-p.stance)>.195) a.stance=q.stance>p.stance ? 1.0:0.0;
    double spend=positive(p.stamina-q.stamina);
    Vec2 chain=unit((p.chain_wrap.empty()?p.pos:p.chain_wrap.back())-p.ball_pos);
    double dz=.85-p.ball_z;
    double planar=length(p.ball_pos-p.pos);
    double hr=planar/std::max(.01,std::hypot(planar,dz));
    double ball_drag=(q.ball_z<.045 && q.ball_z>=-.30 ? .72:.988);
    Vec2 impulse=q.ball_vel/ball_drag-p.ball_vel;
    double best=1e10;
    if (p.embed_state!="air") {
        a.reel_power=clamp_val(spend/1.1,0.,1.);
    } else if (spend>.0001) {
        for (int k=0;k<=20;++k) {
            double reel=k*.05;
            double whip=(spend-1.1*reel)/3.0;
            if (whip<-.01 || whip>1.01) continue;
            Vec2 w=impulse-chain*(3.617*reel*hr);
            double diff=std::abs(length(w)-3.064*whip);
            // At a height ceiling the vertical impulse is no longer observable.
            if (p.ball_z>.08 && q.ball_z>.08 && p.ball_z<.95 && q.ball_z<1.10) {
                double vz=p.ball_vz+(std::min(9.92,.038*len2(q.ball_vel))-16)*.05
                           +1.8*whip+3.617*reel*dz/std::max(.25,std::hypot(planar,dz));
                diff+=.4*std::abs(vz-q.ball_vz);
            }
            if (diff<best) {
                best=diff;
                a.reel_power=reel;
                a.whip_power=clamp_val(whip,0.,1.);
                Vec2 dir=unit(w);
                a.whip_x=dir.x;
                a.whip_y=dir.y;
            }
        }
    }
    Vec2 pull= -Vec2{a.whip_x,a.whip_y}*(2.939*a.whip_power);
    if (p.embed_state=="air" || q.stance<.55) {
        Vec2 rope=unit((p.chain_wrap.empty()?p.ball_pos:p.chain_wrap.front())-p.pos);
        pull+=rope*(3.47*a.reel_power*hr);
    }
    bool slip=p.slipping || length(pull)*1.225/.05>15+85*q.stance;
    double drag=slip?.65:lerp(4.2,10.5,q.stance);
    double drag_step=1.0-drag*.0125;
    double damp=drag_step*drag_step*drag_step*drag_step;
    double acc=slip?15.6:lerp(30.,24.,q.stance);
    double gain=acc*drag_step*(1-damp)/drag;
    Vec2 move=limit((q.vel-(p.vel+pull)*damp)/std::max(.1,gain));
    a.move_x=move.x;
    a.move_y=move.y;
    b.foe=closest_enemy(e,i);
    double best_focus=-1e30;
    for (const auto& f:e.players) if (f.team!=p.team && f.alive) {
        Vec2 aim=unit(f.pos+f.vel*.16-p.ball_pos-p.ball_vel*.18);
        Vec2 go=unit(f.pos-p.pos);
        double focus=-.80*length(f.pos-p.pos)-.16*length(f.pos-p.ball_pos)
                   +2.85*a.whip_power*dot(aim,{a.whip_x,a.whip_y})+.55*dot(go,{a.move_x,a.move_y});
        if (focus>best_focus) {
            best_focus=focus;
            b.foe=f.seat;
        }
    }
    if (b.foe>=0) b.alignment=dot(unit(e.players[b.foe].pos-p.ball_pos),{a.whip_x,a.whip_y});
    return b;
}

Vec2 aim_at(const PlayerState& p, const PlayerState& f, double shift=0.0) {
    Vec2 delta=f.pos-p.ball_pos;
    Vec2 direct=unit(delta);
    double d=length(delta);
    Vec2 relative=p.ball_vel - limit(f.vel*(f.slipping?.85:.57),14.);
    double along=dot(relative,direct);
    double flight=clamp_val((std::sqrt(along*along+130.0*std::max(.10,d-.53))-along)/65.0,.045,.58);
    // Keep pushing through a direct hit. Cancel lateral drift without braking
    // an already fast ball in the last few centimetres before contact.
    Vec2 sideways=relative-direct*along;
    double forward=std::max(.38,d-along*flight);
    return unit(direct*forward - sideways*(flight*.95) + left(direct)*shift);
}

struct Pilot {
    Navigation nav;
    Engine previous;
    std::vector<Readback> seen;
    Action last_action;
    Plan saved;
    std::clock_t tick_start=0;
    int seat=0;
    int responder=-1;
    struct Example {
        std::array<float,12> x{};
        Action local;
    };
    struct Intent {
        Action a;
        Vec2 body,ball,foe;
        int target=-1;
        bool airborne=false;
    };
    std::array<std::array<Example,144>,4> examples{};
    std::array<int,4> count{};
    std::array<Action,4> trend{};
    std::array<std::array<Intent,4>,16> forecast{};
    bool forecasting=false, ready_forecast=false;

    Example features(const PlayerState& p,const PlayerState& f,const Action& a) const {
        Vec2 axis=unit(f.pos-p.pos),perp=left(axis),arm=p.ball_pos-p.pos, incoming=f.ball_pos-p.pos;
        Example out;
        auto& x=out.x;
        x[0]=std::min(16.,length(f.pos-p.pos))*.32;
        x[1]=dot(arm,axis)*.31;
        x[2]=dot(arm,perp)*.31;
        x[3]=dot(p.ball_vel,axis)*.082;
        x[4]=dot(p.ball_vel,perp)*.082;
        x[5]=p.stamina*.034;
        x[6]=p.ball_z*.75;
        x[7]=dot(p.vel,axis)*.084;
        x[8]=dot(p.vel,perp)*.084;
        x[9]=clamp_val(dot(incoming,axis),-7.,7.)*.14;
        x[10]=clamp_val(dot(incoming,perp),-7.,7.)*.14;
        x[11]=p.slipping ? 1:0;
        out.local=a;
        out.local.move_x=dot({a.move_x,a.move_y},axis);
        out.local.move_y=dot({a.move_x,a.move_y},perp);
        out.local.whip_x=dot({a.whip_x,a.whip_y},axis)*a.whip_power;
        out.local.whip_y=dot({a.whip_x,a.whip_y},perp)*a.whip_power;
        return out;
    }

    static Action blend(Action a,Action b,double u) {
        Vec2 w=Vec2{a.whip_x,a.whip_y}*(a.whip_power*(1-u))+
               Vec2{b.whip_x,b.whip_y}*(b.whip_power*u);
        a.whip_power=length(w);
        w=unit(w);
        a.whip_x=w.x;
        a.whip_y=w.y;
        a.reel_power=lerp(a.reel_power,b.reel_power,u);
        a.stance=lerp(a.stance,b.stance,u);
        a.move_x=lerp(a.move_x,b.move_x,u);
        a.move_y=lerp(a.move_y,b.move_y,u);
        return a;
    }
    Action analog(const PlayerState& p,const PlayerState& f,Action prior,int step) const {
        int n=std::min(144,count[p.seat]);
        if (n<7 || p.embed_state!="air") return prior;
        const auto key=features(p,f,{}).x;
        int nearest=-1;
        double best=1e9;
        for (int i=0;i<n;++i) {
            const auto& sample=examples[p.seat][i];
            double d=0;
            for (int k=0;k<int(key.size());++k) {
                double v=key[k]-sample.x[k];
                d+=v*v;
            }
            if (d<best) {
                best=d;
                nearest=i;
            }
        }
        double weight=clamp_val((3.7-best)/3.7,0.,1.)*(step<2?.16:.57);
        if (weight<.02) return prior;
        Action a=examples[p.seat][nearest].local;
        Vec2 axis=unit(f.pos-p.pos),perp=left(axis);
        Vec2 m=axis*a.move_x+perp*a.move_y,w=unit(axis*a.whip_x+perp*a.whip_y);
        a.move_x=m.x;
        a.move_y=m.y;
        a.whip_x=w.x;
        a.whip_y=w.y;
        return blend(prior,a,weight);
    }

    void prepare_forecast(const Engine& e,int target) {
        forecasting=true;
        ready_forecast=false;
        SearchWorld s(e,nav);
        std::vector<Action> acts(e.players.size());
        for (int k=0;k<16;++k) {
            if (s.finished || !s.players[seat].alive) {
                for (int t=k;t<16;++t) for (auto& row:forecast[t]) row.target=-1;
                break;
            }
            Plan ours=saved.target>=0 ? saved : Plan{Stroke::Volley,Motion::Route,.78,0,target};
            acts[seat]=command(s,ours,k,seat);
            for (auto& p:s.players) if (p.seat!=seat) {
                auto& row=forecast[k][p.seat];
                row.target=-1;
                if (!p.alive) continue;
                int t=seen[p.seat].foe;
                if (t<0 || !s.players[t].alive) t=closest_enemy(s,p.seat);
                if (t<0) continue;
                auto& f=s.players[t];
                acts[p.seat]=analog(p,f,opponent(s,p.seat,k,0),k);
                row={acts[p.seat],p.pos,p.ball_pos,f.pos,t,p.embed_state=="air"};
            }
            s.advance(acts);
        }
        forecasting=false;
        ready_forecast=true;
    }

    Plan reply, second_reply;
    struct Habit {
        double mass=0, whip=.78, reel=.12, brace=.78;
    };
    std::array<std::array<Habit,3>,4> habits{};

    int band(double distance) const { return distance<4.2 ? 0 : (distance<8.0 ? 1:2); }

    void reconstruct(Engine& e) {
        seen.assign(e.players.size(),{});
        if (previous.players.size()!=e.players.size() || previous.tick+1!=e.tick) return;
        std::vector<Action> a(e.players.size());
        for (int i=0;i<int(a.size());++i) if (e.players[i].alive) {
            seen[i]=infer(previous,i,e.players[i]);
            a[i]=seen[i].act;
            const auto& p=previous.players[i];
            trend[i]=previous.tick>0 ? blend(trend[i],a[i],.46) : a[i];
            int t=seen[i].foe;
            if (i!=seat && t>=0 && p.embed_state=="air" && e.players[i].embed_state=="air" && p.stamina>3) {
                examples[i][count[i]%144]=features(p,previous.players[t],a[i]);
                ++count[i];
            }
            if (t>=0 && p.embed_state=="air" && p.stamina>16 && !p.slipping) {
                auto& h=habits[i][band(length(previous.players[t].pos-p.pos))];
                h.mass=std::min(16.0,h.mass+1.0);
                double eta=1.0/(h.mass+1.5);
                h.whip+=eta*(a[i].whip_power-h.whip);
                h.reel+=eta*(a[i].reel_power-h.reel);
                h.brace+=eta*(a[i].stance-h.brace);
            }
        }
        a[seat]=last_action;
        Engine estimate=previous;
        estimate.step(a);
        e.hit_cooldowns=estimate.hit_cooldowns;
        for (int i=0;i<int(a.size());++i) {
            auto& p=e.players[i];
            auto& s=estimate.players[i];
            p.slip_timer=p.slipping ? (s.slip_timer>0?s.slip_timer:4):0;
            p.last_attacker=s.last_attacker;
            p.last_hit_tick=s.last_hit_tick;
            p.last_toucher=s.last_toucher;
            p.last_touch_tick=s.last_touch_tick;
            p.kills=s.kills;
            p.elim_tick=s.elim_tick;
        }
    }

    Action opponent(const Engine& e,int i,int step,int model) const {
        auto& p=e.players[i];
        const Readback& b=seen[i];
        int t= b.foe>=0 && e.players[b.foe].alive ? b.foe:closest_enemy(e,i);
        if (t<0) return {};
        auto& f=e.players[t];
        double d=length(f.pos-p.pos);
        if (!forecasting && ready_forecast && model==0 && step<16) {
            const auto& ref=forecast[step][i];
            if (ref.target==t && ref.airborne==(p.embed_state=="air") &&
               len2(p.pos-ref.body)<.49 && len2(p.ball_pos-ref.ball)<1.0 && len2(f.pos-ref.foe)<.81)
                return ref.a;
        }
        Action a=b.act;
        if (!model && b.foe>=0 && step<4) a=blend(a,trend[i],step==0?.23:.40);
        Vec2 go=unit(f.pos-p.pos);
        if (p.embed_state!="air") {
            a.stance=.9;
            a.reel_power=1;
            a.whip_power=0;
        } else if (model==1 || step>=4) {
            if (d<8.5 && (model==1 || b.act.whip_power>.18 || step>=7) && (p.stamina>7 || b.act.whip_power>.3)) {
                Vec2 dir=aim_at(p,f);
                const auto& h=habits[i][band(d)];
                double normal=(h.mass>=3 ? clamp_val(.38*b.act.whip_power+.72*h.whip,0.,1.0)
                                         : std::max(.78,b.act.whip_power));
                a.whip_power=model==1 ? 1.0:normal;
                a.whip_x=dir.x;
                a.whip_y=dir.y;
                a.stance=model==1?.85:(h.mass>4 ? h.brace:std::max(.67,a.stance));
                a.reel_power=dot(dir,unit(p.pos-p.ball_pos))>.70 ?
                    (model==1 ? .9:clamp_val(.45*b.act.reel_power+.75*h.reel,0.,1.)):0;
            } else if (d>9.2 || p.stamina<4) {
                a.whip_power=0;
                a.reel_power=p.ball_z<-.50 ? .65:0;
            }
        } else if (b.alignment>.64 && a.whip_power>.10) {
            Vec2 dir=unit(Vec2{a.whip_x,a.whip_y}*.55+aim_at(p,f)*.45);
            a.whip_x=dir.x;
            a.whip_y=dir.y;
        }
        Vec2 mv{a.move_x,a.move_y};
        if (model==1 || b.foe<0) mv = d>4.0 ? go : left(go)*.6;
        if ((model==1 || step>=3) && nav.margin(e,p.pos+p.vel*.19+mv*.68)<.24) mv=unit(-p.pos-p.vel*.45);
        a.move_x=mv.x;
        a.move_y=mv.y;
        return a;
    }

    Vec2 flank(const Engine& e,const PlayerState& p,const PlayerState& foe,int side) const {
        Vec2 goal=foe.pos+limit(foe.vel*.17,1.8);
        Vec2 delta=goal-p.ball_pos;
        double distance=length(delta);
        Vec2 axis=unit(delta), normal=left(axis)*side;
        Vec2 waypoint=goal+normal*.55;
        double nearest=distance;
        auto around=[&](Vec2 center,double radius) {
            Vec2 rel=center-p.ball_pos;
            double along=dot(rel,axis), offset=dot(rel,normal);
            if (along<.30 || along>nearest+.05 || along>distance-.45 || std::abs(offset)>radius+.18) return;
            nearest=along;
            waypoint=center+normal*(radius+.22)+axis*.50;
        };
        for (auto& q:e.players) if (q.team!=p.team && q.alive && q.ball_z>-.55)
            around(q.ball_pos+limit(q.ball_vel*.10,1.65),1.62);
        for (auto& c:e.pillars) around({c.x,c.y},c.r+.80);
        for (auto& w:e.walls) {
            Vec2 a{w.x1,w.y1},b{w.x2,w.y2};
            if (segment_segment_dist(p.ball_pos,goal,a,b)>w.r+.93) continue;
            Vec2 end=dot(a,normal)>dot(b,normal) ? a:b;
            if (dot(end-p.ball_pos,axis)<nearest) {
                nearest=std::max(.3,dot(end-p.ball_pos,axis));
                waypoint=end+normal*(w.r+1.0)+axis*.45;
            }
        }
        Vec2 to=waypoint-p.ball_pos;
        Vec2 direct=unit(to);
        double along=dot(p.ball_vel,direct);
        double t=clamp_val((std::sqrt(along*along+130*std::max(.05,length(to)-.35))-along)/65,.04,.48);
        return unit(direct*std::max(.36,length(to)-along*t)-(p.ball_vel-direct*along)*t);
    }

    // Bound the vector sum of both reactions at the stance attainable
    // this tick. Preserve the planned horizontal direction when scaling.
    static void plant(const PlayerState& p, Action& a) {
        const double stance=clamp_val(a.stance,p.stance-.20,p.stance+.20);
        const double budget=14.5+85*stance;
        Vec2 arm=(p.chain_wrap.empty() ? p.ball_pos : p.chain_wrap.front()) - p.pos;
        const double span=length(arm);
        const double dz=.85-p.ball_z;
        const double horizontal=span/std::sqrt(std::max(.0625,span*span+dz*dz));
        const double reel=85*a.reel_power*horizontal;
        Vec2 force=unit(arm)*reel-Vec2{a.whip_x,a.whip_y}*(72*a.whip_power);
        double total=length(force);
        if (total<=budget) return;
        const double scale=budget/total;
        a.whip_power*=scale;
        a.reel_power*=scale;
    }

    // Solve for a straight flight under almost constant acceleration and
    // substep drag. Use minimum-cost reel when the shot goes through the hand.
    static void strike(const PlayerState& p,const PlayerState& f,double offset,Vec2 rope,
                       Vec2& dir,Action& a) {
        Vec2 delta=f.pos-p.ball_pos;
        const double along=dot(p.ball_vel,unit(delta));
        const double range=length(delta);
        double time=clamp_val((std::sqrt(along*along+130*positive(range-1.10))-along)/65,.04,.65);
        const double drag=f.slipping ? 1.4 : 4.0+5.0*f.stance;
        const Vec2 aim_offset=left(unit(delta))*offset;
        for (int j=0;j<3;++j) {
            Vec2 future=delta+aim_offset+f.vel*(time/(1+.58*drag*time));
            Vec2 needed=future-p.ball_vel*(time*(1.-.117*time));
            double impulse=std::max(.01,length(needed)-1.12);
            dir=normalize(needed,unit(delta));
            double accel=60+22*clamp_val((dot(dir,rope)-.10)*1.6,0.,1.);
            double guess=std::sqrt(2*impulse/accel+.000625)-.025;
            time=clamp_val(time*.52+guess*.48,.035,.68);
        }
        // Prefer steering across the line of flight over braking just before impact.
        if (time<.10 && along>8) dir=unit(dir+unit(delta)*.5);
        const double alignment=dot(rope,dir);
        const double desired=72+25*clamp_val((alignment-.1)*1.5,0.,1.);
        const double arm=length(p.ball_pos-p.pos);
        const double dz=.85-p.ball_z;
        const double reel_gain=85*arm/std::sqrt(std::max(.0625,arm*arm+dz*dz));
        const double reel=clamp_val(desired*alignment,0.,reel_gain);
        a.reel_power=reel_gain>.1 ? reel/reel_gain : 0.;
        Vec2 whip=dir*desired-rope*reel;
        a.whip_power=std::min(1.,length(whip)/72);
        dir=unit(whip);
    }

    static void protect_landing(const PlayerState& p,Action& a) {
        if (p.stamina<.45 || a.reel_power>.01 || a.whip_power>.01) return;
        // A low, slowing hammer beyond the passive length will stick if
        // released. Draw it back just enough to bring the next rest in range.
        if (p.ball_z+p.ball_vz*.05>.081 || p.ball_z<-.25 || len2(p.ball_vel)>57.) return;
        Vec2 arm=p.ball_pos-p.pos;
        Vec2 next=arm+(p.ball_vel-p.vel)*.05;
        if (len2(next)<2.57*2.57) return;
        Vec2 direction=unit(arm);
        double returning=dot(p.vel-p.ball_vel,direction);
        double speed=clamp_val(3.5*(length(next)-2.15),1.5,6.6);
        a.reel_power=clamp_val((speed-returning)*.18,.12,1.);
        a.stance=1.;
        plant(p,a);
    }

    Action command(const Engine& e,const Plan& plan,int step,int actor) const {
        const auto& p=e.players[actor];
        int t=plan.target;
        if (t<0 || !e.players[t].alive) t=closest_enemy(e,actor);
        if (t<0) return {};
        auto& f=e.players[t];
        Vec2 toward=unit(f.pos-p.pos);
        Vec2 mv;
        switch (plan.motion) {
        case Motion::Route:
            mv=actor==seat ? limit((nav.waypoint-p.pos)*1.5-p.vel*.16)
                           : limit(Vec2{seen[actor].act.move_x,seen[actor].act.move_y}*.55+toward*.45);
            break;
        case Motion::Close: mv=toward;
        break;
        case Motion::Retreat: mv=-toward;
        break;
        case Motion::Left: mv=left(toward);
        break;
        case Motion::Right: mv=-left(toward);
        break;
        case Motion::Inside: {
            Vec2 point=unit(f.pos)*clamp_val(.45*(length(f.pos)-1.64),-.24,.28);
            mv=limit((point-p.pos)*3.5-p.vel*.34);
            break;
        }
        case Motion::Center: mv=limit(-p.pos*1.6-p.vel*.20);
        break;
        case Motion::Brake: mv=limit(-p.vel*.65);
        break;
        case Motion::EvadeL: case Motion::EvadeR: {
            Vec2 line=unit(p.pos-f.ball_pos);
            Vec2 incoming=unit(f.ball_vel-p.vel);
            if (dot(incoming,line)>.65) line=unit(incoming+line);
            mv=left(line)*(plan.motion==Motion::EvadeL ? 1:-1);
            break;
        }
        }
        bool opening=step<plan.switch_at;
        if (opening && plan.move_steer!=0) mv=limit(mv+left(mv)*plan.move_steer);
        Action a;
        a.stance=opening ? plan.brace : .78;
        a.move_x=mv.x;
        a.move_y=mv.y;
        if (plan.stroke==Stroke::Juke && opening) {
            Vec2 escape=plan.dodge;
            a.move_x=escape.x;
            a.move_y=escape.y;
            a.stance=1;
            if (p.embed_state!="air") {
                a.reel_power=p.extract_progress>0 ? 1:0;
                if (plan.extra_reel>.9) {
                    a.stance=.05;
                    a.reel_power=1;
                }
                return a;
            }
            a.whip_x=-escape.x;
            a.whip_y=-escape.y;
            a.whip_power=plan.power;
            a.reel_power=plan.extra_reel;
            if (plan.brace>.5) plant(p,a);
            else a.stance=.08;
            if (actor==seat) protect_landing(p,a);
            return a;
        }
        if (p.embed_state!="air") {
            bool can_leave = p.extract_progress==0 || p.slipping;
            if (can_leave && plan.stroke==Stroke::Run && step<plan.setup) {
                a.stance=plan.brace;
                return a;
            }
            if (can_leave && plan.stroke==Stroke::Grapple && step<plan.setup) {
                a.stance=.15;
                a.reel_power=1;
                return a;
            }
            a.stance=1;
            a.reel_power=(p.stance+.20>=.55 && (p.extract_progress>0 || p.stamina>=8.8)) ? 1:0;
            return a;
        }
        Stroke stroke=opening ? plan.stroke:plan.follow;
        if (step>=plan.setup && (stroke==Stroke::Recall || stroke==Stroke::Wind ||
            stroke==Stroke::SweepL || stroke==Stroke::SweepR || stroke==Stroke::Coast ||
            stroke==Stroke::Burst || stroke==Stroke::Run || stroke==Stroke::Grapple || stroke==Stroke::SpinL || stroke==Stroke::SpinR)) stroke=Stroke::Drive;
        Vec2 dir=aim_at(p,f,plan.aim_shift);
        Vec2 rope=unit((p.chain_wrap.empty()?p.pos:p.chain_wrap.back())-p.ball_pos);
        switch (stroke) {
        case Stroke::Rest: case Stroke::Coast: case Stroke::Run: case Stroke::Juke: break;
        case Stroke::Hold: {
            // Reserve quick corrections for the final circles. An impulse
            // against a radial error also makes room for a body check.
            Vec2 miss=p.pos+p.vel*(p.slipping?.16:.085);
            Vec2 toward_center=unit(-miss);
            double distance=length(miss);
            double angle=dot(-rope,toward_center);
            if (distance>.58 || (distance>.28 && length(p.vel)>2.8)) {
                Vec2 correction=toward_center*clamp_val((distance-.20)*1.5,0.,1.24);
                a.reel_power=clamp_val(.83*dot(correction,-rope),0.,1.);
                Vec2 whip=-correction-rope*(a.reel_power*1.15);
                dir=unit(whip);
                a.whip_power=clamp_val(length(whip),0.,1.);
            } else if (p.ball_z<-.2 && angle>-.30) a.reel_power=.56;
            break;
        }
        case Stroke::Strike: case Stroke::Snap: case Stroke::Reload: {
            bool cooling=e.hit_cooldowns[actor][t]>2;
            if (stroke==Stroke::Reload && step<plan.setup) {
                Vec2 back=-toward*2.7;
                Vec2 err=p.pos+back-p.ball_pos-p.ball_vel*.18;
                if (length(err)>.82) {
                    dir=unit(err);
                    a.reel_power=clamp_val((dot(dir,rope)-.27)*1.5,0.,1.);
                    Vec2 tap=dir*std::min(1.,.52*length(err))-rope*a.reel_power;
                    a.whip_power=std::min(1.,length(tap));
                    dir=unit(tap);
                }
            } else if (cooling || (stroke==Stroke::Snap && step>=plan.setup)) {
                Vec2 predicted=p.ball_pos+p.ball_vel*.12-p.pos;
                if (length(predicted)>2.38 && dot(p.ball_vel,rope)<3.9)
                    a.reel_power=clamp_val((5.5-dot(p.ball_vel,rope))*.26,.20,1.);
            } else strike(p,f,plan.aim_shift,rope,dir,a);
            break;
        }
        case Stroke::Cover: {
            Vec2 rel=f.ball_pos-p.pos;
            double distance=length(rel);
            Vec2 aim=p.pos+limit(rel+limit(f.ball_vel*.11,1.8),1.85);
            Vec2 correction=aim-p.ball_pos-p.ball_vel*.135;
            if (length(correction)>.56 || distance<2.9) {
                dir=unit(correction);
                a.reel_power=clamp_val((dot(dir,rope)-.22)*1.80,0.,1.);
                Vec2 turn=dir*std::min(1.,.72*length(correction))-rope*a.reel_power;
                a.whip_power=std::min(1.,length(turn));
                dir=unit(turn);
            }
            break;
        }
        case Stroke::Gather: case Stroke::Pulse: {
            // Recover stamina whenever the ball is returning fast enough.
            // Otherwise a short pull keeps the next approach off the ground.
            Vec2 delta=f.pos-p.ball_pos;
            double distance=length(delta);
            double closing=dot(p.ball_vel-f.vel*.65,unit(delta));
            double arm=length(p.ball_pos-p.pos);
            double back=dot(p.ball_vel-p.vel,rope);
            bool on_course=closing>8 && distance<closing*.35+1.6;
            if (stroke==Stroke::Pulse && distance<8.5 && (step>=plan.setup || on_course)) {
                if (dot(rope,dir)>.82 && distance>3.6 && arm>1.) {
                    a.reel_power=1;
                    a.whip_power=.32;
                } else if (p.stamina>12 || closing>4) a.whip_power=1;
            } else if (arm>2.20 && back<5.4) {
                a.reel_power=clamp_val((6.4-back)/3.62,.24,1.);
            } else if (arm>2.7 && p.ball_z<.20 && p.ball_vz<.1) {
                a.reel_power=.42;
            }
            break;
        }
        case Stroke::Volley: {
            Vec2 delta=f.pos-p.ball_pos, rv=p.ball_vel-f.vel*.66;
            double lead=dot(delta,rv)/(len2(rv)+.0001);
            double separation=length(delta-rv*clamp_val(lead,0.,.42));
            bool coasting=lead>0 && lead<.40 && separation<1.10 &&
                          dot(rv,unit(delta))>14 && p.ball_z>-.25;
            if (!coasting) {
                double align=dot(dir,rope);
                a.reel_power=clamp_val((align-.28)*1.8,0.,1.);
                dir=unit(dir-rope*(.62*a.reel_power));
                a.whip_power=align>.84 && length(delta)>4.4 ? .60:1;
            }
            break;
        }
        case Stroke::FlankL: case Stroke::FlankR:
            dir=flank(e,p,f,stroke==Stroke::FlankL?1:-1);
            a.reel_power=clamp_val((dot(dir,rope)-.32)*1.8,0.,1.);
            dir=unit(dir-rope*(.48*a.reel_power));
            a.whip_power=1;
            break;
        case Stroke::SpinL: case Stroke::SpinR: {
            Vec2 arm=p.ball_pos-p.pos;
            dir=unit(left(unit(arm))*(stroke==Stroke::SpinL ? 1:-1) + unit(arm)*.14);
            a.whip_power=1;
            a.reel_power=clamp_val((length(arm)-3.4)*.26,0.,.68);
            break;
        }
        case Stroke::Block: {
            Vec2 dest=f.ball_pos+limit(f.ball_vel*.18,3);
            dir=unit(dest-p.ball_pos-p.ball_vel*.17);
            a.whip_power=1;
            a.reel_power=dot(dir,rope)>.68 ? 1:0;
            break;
        }
        case Stroke::Grapple: a.reel_power=1;
        break;
        case Stroke::Fire: a.whip_power=1;
        break;
        case Stroke::Drive: {
            double align=dot(dir,rope);
            a.reel_power=clamp_val((align-.28)*1.9,0.,1.);
            dir=unit(dir-rope*(.46*a.reel_power));
            a.whip_power=1;
            break;
        }
        case Stroke::Recall: case Stroke::Reel: a.reel_power=1;
        break;
        case Stroke::Wind: dir=unit(-toward-p.ball_vel*.07);
        a.whip_power=1;
        break;
        case Stroke::SweepL: dir=unit(left(toward)-p.ball_vel*.035);
        a.whip_power=1;
        break;
        case Stroke::SweepR: dir=unit(-left(toward)-p.ball_vel*.035);
        a.whip_power=1;
        break;
        case Stroke::Burst: case Stroke::Dash:
            dir=-unit(mv);
            a.whip_power=1;
            if (stroke==Stroke::Burst && dot(dir,rope)>.56) a.reel_power=1;
            break;
        case Stroke::Lift: a.reel_power=p.ball_z<.1?.73:.38;
        break;
        }
        if (opening) {
            if (plan.steer!=0) dir=unit(dir+left(dir)*plan.steer);
            a.whip_power*=plan.power;
            a.reel_power=clamp_val(a.reel_power+plan.extra_reel,0.,1.);
        }
        a.whip_x=dir.x;
        a.whip_y=dir.y;
        if (stroke!=Stroke::Burst && stroke!=Stroke::Dash) {
            if (a.whip_power>.01 || a.reel_power>.01 || a.stance>=.60) a.stance=1.;
            if (a.whip_power>.01 || a.reel_power>.01) plant(p,a);
        }
        if (actor==seat && (plan.stroke!=Stroke::Rest ||
             (p.stamina>4 && length(p.pos-f.pos)<8.1 && p.ball_z<.15))) protect_landing(p,a);
        return a;
    }
    double strike_potential(const Engine& e,const PlayerState& attacker,const PlayerState& victim) const {
        if (attacker.embed_state!="air" || attacker.ball_z<-.65) return 0;
        double reach=length(attacker.pos-victim.pos);
        if (reach>9.6) return 0;
        Vec2 delta=victim.pos-attacker.ball_pos;
        double d=length(delta);
        if (d>13.3) return 0;
        Vec2 direction=unit(delta);
        Vec2 relative=attacker.ball_vel-victim.vel*.72;
        double along=dot(relative,direction);
        double lateral=std::abs(cross2(relative,direction));
        Vec2 inward=unit(attacker.pos-attacker.ball_pos);
        double accel=(56.+51.*positive(dot(direction,inward)))*
                     (.43+.57*clamp_val(attacker.stamina/19.,0.,1.));
        double run=positive(d-1.42);
        double impact=std::sqrt(along*along+2*accel*run);
        double time=(impact-along)/accel;
        if (time>.76) return 0;
        double steer=clamp_val(1.12-.13*positive(lateral*time-.34*accel*time*time),.23,1.);
        double chance=clamp_val((.78-time)/.58,0.,1.)*steer*
                      clamp_val((9.3-reach)/2.8,0.,1.);
        if (chance<.06) return 0;
        // A shield on the firing line and a solid obstacle each disrupt a
        // straight shot. The rollout separately handles swings around them.
        Vec2 shield=victim.ball_pos+limit(victim.ball_vel*std::min(.15,time*.48),1.6);
        double proj=dot(shield-attacker.ball_pos,direction);
        if (victim.ball_z>-.55 && proj>.15 && proj<d-.18) {
            double gap=length((shield-attacker.ball_pos)-direction*proj);
            chance*=.30+.70*clamp_val((gap-.6)/1.30,0.,1.);
        }
        if (!clear_throw(e,attacker.ball_pos,victim.pos)) chance*=.36;
        double cost=positive(std::min(35.0,impact)-6.)*1.1;
        double depth=nav.margin(e,victim.pos+direction*2.7);
        double wall=nav.obstacle(victim.pos+direction*1.30);
        cost+=2.9*positive(1.1-depth)+7.1*positive(1.2-wall);
        if (victim.hp<32) cost*=1.23;
        return chance*cost;
    }

    double evaluate(const Engine& e,const Engine& root) const {
        const auto& p=e.players[seat];
        const auto& start=root.players[seat];
        double points=p.alive ? 0 : -195.0+1.6*(p.elim_tick-root.tick);
        const bool duel=nav.last_live==2;
        double conserve=clamp_val((40.-start.hp)/40.,0.,1.);
        points+=83*(p.kills-start.kills) - (1.02+.32*conserve)*(start.hp-p.hp);
        for (auto& q:e.players) if (q.team!=p.team && root.players[q.seat].alive) {
            double damage=root.players[q.seat].hp-q.hp;
            double conversion=duel ? .82 : .64+.23*clamp_val((44.-q.hp)/44.,0.,1.);
            points+=damage*(q.last_attacker==seat ? conversion:.04);
            if (!q.alive) points+=16;
            else if (q.last_toucher==seat || q.last_attacker==seat) {
                double margin=nav.margin(e,q.pos+q.vel*(q.slipping?.23:.09));
                points+=std::min(16.0,positive(1.0-margin)*(q.slipping?4.8:1.6));
            }
        }
        if (!p.alive) return points;
        if (e.finished) return points+60;
        double margin=nav.margin(e,p.pos);
        double speed=length(p.vel);
        double forward=nav.margin(e,p.pos+limit(p.vel*(p.slipping?.23:.095),3.7));
        double ground=std::min(margin,forward+.42);
        double focus_distance=length(root.players[nav.target].pos-start.pos);
        double route_weight=clamp_val(1.92+.19*(focus_distance-4.1),1.65,3.15);
        if (nav.crossing) {
            points-=8.5*length(nav.waypoint-p.pos)+.75*length(p.pos);
            points-=1.1*positive(.6-margin)+4.0*positive(-forward);
        } else {
            points-=route_weight*length(nav.waypoint-p.pos) + .56*length(p.pos);
            points-=5.8*positive(1.65-ground)+6.0*positive(.40-ground);
        }
        if (e.tick>640) {
            double urgency=clamp_val((e.tick-640)/60.,0.,1.);
            double late=positive(4.-e.arena_radius);
            double distance=length(p.pos);
            double outside=positive(dot(unit(p.pos),p.vel));
            points-=urgency*((4.2+late*4.8)*distance+.60*outside);
            points-=urgency*.45*positive(27-p.stamina);
            for (const auto& f:e.players) if (f.team!=p.team && f.alive)
                points+=urgency*(1.9+late)*std::min(e.arena_radius,length(f.pos));
        }
        if (!nav.crossing) points-=1.4*positive(.85-(nav.obstacle(p.pos)-.82));
        points-=.23*positive(speed-8)*(p.slipping?1:.35);
        points+=.080*p.stamina - .39*positive(58-p.stamina) - .67*positive(25-p.stamina);
        if (p.embed_state!="air") {
            points-=16.0*(1-p.extract_progress)+4.;
            if (p.slipping) points-=2+.55*p.slip_timer;
        }
        if (p.slipping) points-=2.0+.42*p.slip_timer+.24*positive(speed-4);
        points-=1.1*(1-p.stance);
        if (p.ball_z<-.25) points-=std::min(8.0,2.1*(-p.ball_z));
        double attack=-20, opportunity=0, exposure=0;
        double pressure=0;
        Vec2 lines{};
        for (auto& f:e.players) {
            if (!f.alive || f.team==p.team) continue;
            double d=length(f.pos-p.pos);
            if (d>13) continue;
            opportunity=std::max(opportunity,strike_potential(e,p,f));
            double fthreat=strike_potential(e,f,p);
            exposure=std::max(exposure,fthreat);
            points-=.09*fthreat;
            double proximity=clamp_val((8.-d)*.24,0.,1.);
            if (f.embed_state=="air" && f.ball_z>-.65) {
                double weight=proximity*(.7+.3*clamp_val(f.stamina/24.,0.,1.));
                pressure+=weight;
                lines+=unit(f.pos-p.pos)*weight;
            }
            Vec2 delta=f.pos-p.ball_pos;
            double ball_d=length(delta);
            Vec2 dir=unit(delta);
            double closing=dot(p.ball_vel-f.vel,dir);
            double attack_value=-.34*positive(d-6.0) +.30*std::min(15.0,positive(closing))
                                 *clamp_val((9.7-ball_d)/7.,0.,1.);
            if (p.embed_state!="air" || p.ball_z<-.65) attack_value-=2.5;
            attack=std::max(attack,attack_value);
            if (f.embed_state!="air" || f.ball_z<-.68) continue;
            Vec2 rel=p.pos-f.ball_pos, rv=f.ball_vel-p.vel;
            double t=clamp_val(dot(rel,rv)/(len2(rv)+.001),0.,.26);
            double miss=length(rel-rv*t);
            double approach=dot(rv,unit(rel));
            if (d<9.0) {
                double danger=positive(3.20-miss)*(.75+.19*clamp_val(approach,0.,20.));
                danger*=1+.32*positive(1.6-margin)+.3*(1-p.stance);
                points-=danger;
                if (length(rel)<7.8 && approach>1.0) {
                    Vec2 behind=p.pos+unit(rel)*1.05;
                    double wall_risk=positive(1.05-nav.obstacle(behind));
                    points-=3.9*wall_risk*clamp_val((7.8-length(rel))*.27,0.0,1.0);
                    double exit=nav.margin(e,p.pos+unit(rel)*2.65);
                    points-=1.4*positive(1.0-exit)*clamp_val((7.8-length(rel))*.27,0.0,1.0);
                }
            }
        }
        double crossfire=pressure-length(lines);
        points-=(1.9+conserve)*positive(pressure-1.0)+1.55*crossfire;
        double clearance=nav.obstacle(p.pos)-.82;
        if (exposure>2.) points-=5.8*positive(.64-clearance);
        // Keep enough distance to absorb an unpredicted hit from a second
        // direction. A long rope behind us also reduces dodging options.
        if (!nav.crossing && e.arena_radius>4.5) {
            double exposed=clamp_val(.45*pressure+.09*exposure,0.,1.4);
            points-=exposed*(4.8*positive(1.95-margin)+3.6*positive(.75-clearance));
            double reserve=clamp_val((40.-p.stamina)/27.,0.,1.);
            points-=exposed*reserve*(.98*positive(length(p.ball_pos-p.pos)-3.4)
                                    +.35*positive(14.-p.stamina));
        }
        return points+std::max(-2.8,attack)+.30*opportunity-.38*exposure;
    }

    double rollout(const Engine& root,const Plan& plan,int ticks,int model, int watch=-1) const {
        SearchWorld e(root,nav);
        std::vector<Action> acts(e.players.size());
        double accum=0, weight=0;
        for (int k=0;k<ticks;++k) {
            if (k%4==3 && double(std::clock()-tick_start)/CLOCKS_PER_SEC>.023) {
                if (watch>=0) return -1e6;
                return accum+(1-weight)*evaluate(e,root);
            }
            acts[seat]=command(e,plan,k,seat);
            for (auto& f:e.players) if (f.seat!=seat && f.alive)
                acts[f.seat]=(model>=2 && f.seat==responder) ? command(e,model==2?reply:second_reply,k,f.seat) :
                             opponent(e,f.seat,k,model>=2?0:model);
            e.advance(acts);
            if (watch<0 && k==0) {
                const auto& now=e.players[seat];
                const auto& then=root.players[seat];
                if (!then.slipping && now.slipping) accum-=3.4;
                if (then.embed_state=="air" && now.embed_state!="air") accum-=10.5;
                if (then.embed_state!="air" && !then.slipping && now.extract_progress==0 &&
                    now.embed_state!="air" && then.stamina>=8.8) accum-=4.5;
                if (now.stamina<then.stamina) {
                    double reserve=clamp_val((44.-then.stamina)*.165,0.,6.4);
                    accum-=.78+reserve;
                }
            }
            if (watch>=0) {
                if (e.finished || !e.players[seat].alive || !e.players[watch].alive || k==ticks-1) {
                    auto& q=e.players[watch];
                    auto& p=e.players[seat];
                    double s=1.05*(root.players[seat].hp-p.hp)+.88*(q.hp-root.players[watch].hp);
                    if (!q.alive) s-=175;
                    if (!p.alive) s+=155;
                    s+= .19*q.stamina - .20*positive(22-q.stamina);
                    s-=6.2*positive(2.-nav.margin(e,q.pos+q.vel*(q.slipping?.25:.12)));
                    s-=1.4*positive(1.6-nav.obstacle(q.pos));
                    s-=.50*positive(length(q.pos-p.pos)-5.8);
                    return s;
                }
                continue;
            }
            if (!e.players[seat].alive || e.finished) {
                // Earlier eliminations resolve more of this trajectory with certainty.
                double terminal=evaluate(e,root);
                return (accum + terminal*(1-weight));
            }
            if (k<5) {
                const auto& p=e.players[seat];
                accum-=.115*positive(20.-p.stamina);
                double clear=nav.obstacle(p.pos)-.82;
                if (clear<.48) accum-=1.85*(.48-clear);
                if (!nav.crossing && e.arena_radius>4.5) {
                    double ground=nav.margin(e,p.pos);
                    accum-=1.65*positive(.88-ground)+.9*positive(.52-clear);
                }
            }
            if (k==3 || k==7 || k==10) {
                double w=(k==3?.13:(k==7?.23:.17));
                accum+=w*evaluate(e,root);
                weight+=w;
            }
        }
        return accum+(1-weight)*evaluate(e,root);
    }

    // Near contact the opponent may change targets, or stop accelerating
    // altogether. Test short evasions against both of those possibilities.
    double contact_result(const Engine& root,const Plan& plan,int focus,int variant,int depth) const {
        SearchWorld e(root,nav);
        std::vector<Action> a(e.players.size());
        const auto& start=root.players[seat];
        double cost=0;
        double best_hit=0.;
        for (int k=0;k<depth;++k) {
            a[seat]=command(e,plan,k,seat);
            for (auto& f:e.players) if (f.seat!=seat && f.alive) {
                int i=f.seat;
                a[i]=opponent(e,i,k,0);
                if (variant==1 && f.embed_state=="air" &&
                    (i==focus || length(f.ball_pos-e.players[seat].pos)<4.0)) {
                    Vec2 dir=aim_at(f,e.players[seat]);
                    a[i].whip_power=1;
                    a[i].whip_x=dir.x;
                    a[i].whip_y=dir.y;
                    a[i].reel_power=dot(unit(f.pos-f.ball_pos),dir)>.75?.85:0;
                    a[i].stance=1;
                    plant(f,a[i]);
                }
                if (variant==2 && i==focus && f.embed_state=="air") {
                    a[i].whip_power=0;
                    a[i].reel_power=0;
                }
            }
            e.advance(a);
            auto& p=e.players[seat];
            if (!p.alive) return 185.-2*k-35.*(p.kills-start.kills);
            if (e.finished) return -72.;
            if (k==0 && p.slipping && !start.slipping) cost+=1.3;
            for (const auto& foe:e.players) if (foe.team!=p.team && foe.last_attacker==seat)
                best_hit=std::max(best_hit,(root.players[foe.seat].hp-foe.hp)*(.36-.055*k));
            double m=nav.margin(e,p.pos);
            cost+=1.3*positive(.42-m);
        }
        const auto& p=e.players[seat];
        cost+=(start.hp-p.hp)*1.25-45*(p.kills-start.kills)-best_hit;
        cost+=(start.stamina-p.stamina)*.20+.14*positive(16-p.stamina);
        if (root.tick>670) cost+=length(p.pos)*5.5;
        cost+=p.slipping ? 3.5+.55*positive(length(p.vel)-5.):0.;
        cost+=1.85*positive(1.70-nav.obstacle(p.pos));
        if (p.embed_state!="air") cost+=9*(1.-p.extract_progress);
        double ground=nav.margin(e,p.pos+limit(p.vel*(p.slipping?.19:.075),3.0));
        cost+=5.1*positive(1.45-ground)+9.*positive(-ground);
        if (!nav.crossing && e.arena_radius>4.5)
            cost+=3.9*positive(1.8-nav.margin(e,p.pos))+4.5*positive(1.30-nav.obstacle(p.pos));
        for (auto& f:e.players) if (f.team!=p.team && root.players[f.seat].alive) {
            if (f.last_attacker==seat) cost-=.84*(root.players[f.seat].hp-f.hp);
            if (!f.alive || f.embed_state!="air" || f.ball_z<-.65) continue;
            Vec2 delta=p.pos-f.ball_pos, rv=f.ball_vel-p.vel;
            double t=clamp_val(dot(delta,rv)/(len2(rv)+.0001),0.,.18);
            double closing=dot(rv,unit(delta));
            double miss=length(delta-rv*t);
            if (closing>0 && miss<2.8) {
                double threat=(2.8-miss)*(.75+.46*positive(closing-3.));
                if (e.hit_cooldowns[f.seat][seat]>3) threat*=.15;
                Vec2 dir=unit(delta);
                threat*=1+.32*positive(1.-nav.margin(e,p.pos+dir*2.35));
                threat*=1+1.5*positive(1.25-nav.obstacle(p.pos+dir*.94));
                cost+=threat;
            }
        }
        return cost;
    }

    Plan close_control(const Engine& e,const Plan& primary) const {
        const auto& me=e.players[seat];
        double nearest=1e9;
        int focus=-1;
        for (const auto& f:e.players) if (f.alive && f.team!=me.team && f.embed_state=="air" && f.ball_z>-.65) {
            Vec2 delta=me.pos-f.ball_pos,rv=f.ball_vel-me.vel;
            double approach=dot(rv,unit(delta));
            if (length(delta)>6.7 || length(f.pos-me.pos)>9.7) continue;
            if (e.hit_cooldowns[f.seat][seat]>3 && nav.obstacle(me.pos)>1.85 && nav.margin(e,me.pos)>1.55) continue;
            double t=clamp_val(dot(delta,rv)/(len2(rv)+.01),0.,.24);
            double miss=length(delta-rv*t);
            if (miss>3.1 || (approach<3.0 && length(delta)>2.35)) continue;
            double risk=miss+.25*length(delta)-.075*approach;
            if (risk<nearest) {nearest=risk;focus=f.seat;}
        }
        if (e.tick>=690 && me.hp>24) return primary;
        int target=-1;
        double best_contact=0.;
        if (me.embed_state=="air" && me.ball_z>-.6) {
            for (const auto& enemy:e.players) if (enemy.alive && enemy.team!=me.team) {
                if (e.hit_cooldowns[seat][enemy.seat]>3) continue;
                Vec2 delta=enemy.pos-me.ball_pos;
                Vec2 relative=me.ball_vel-enemy.vel;
                double approach=dot(relative,unit(delta));
                double dist=length(delta);
                if (dist>7.5 || dist>3.1+.23*approach || approach<1.) continue;
                double t=clamp_val(dot(delta,relative)/(len2(relative)+.01),0.,.26);
                double miss=length(delta-relative*t);
                if (miss>3.05) continue;
                double value=approach+positive(30.-enemy.hp)*.23-1.6*miss;
                if (value>best_contact) {target=enemy.seat;best_contact=value;}
            }
        }
        bool threatened=focus>=0;
        if (!threatened) focus=target;
        if (focus<0) return primary;
        auto& f=e.players[focus];
        Vec2 line=unit(me.pos-f.ball_pos), tangent=left(line);
        Vec2 rel=f.ball_vel-me.vel;
        if (dot(tangent,rel)>0) tangent=-tangent;
        int ticks=6;
        auto risk=[&](const Plan& plan) {
            double normal=contact_result(e,plan,focus,0,ticks);
            double chase=contact_result(e,plan,focus,1,ticks);
            double coast=contact_result(e,plan,focus,2,ticks);
            return .36*normal+.32*chase+.12*coast+.20*std::max({normal,chase,coast});
        };
        double first=risk(primary);
        if (first<9. && target<0) return primary;
        double best=first;
        Plan result=primary;
        auto consider=[&](const Plan& plan) {
            if (double(std::clock()-tick_start)/CLOCKS_PER_SEC>.024) return;
            double candidate=risk(plan);
            if (candidate<best) {best=candidate; result=plan;}
        };
        if (target>=0 && first> -45.) {
            for (double side : {0.,-.48,.48,-1.15,1.15}) {
                Plan drive{Stroke::Strike,Motion::Center,1,0,target,side};
                drive.switch_at=3;
                drive.follow=Stroke::Gather;
                consider(drive);
                drive.stroke=Stroke::Fire;
                drive.motion=Motion::Close;
                consider(drive);
            }
            Plan drive{Stroke::Drive,Motion::Route,1,0,target};
            drive.switch_at=2;
            drive.follow=Stroke::Gather;
            consider(drive);
            drive.extra_reel=1;
            consider(drive);
            drive.stroke=Stroke::Reel;
            consider(drive);
        }
        if (!threatened || first<7.) return best+4.0<first ? result:primary;
        for (Vec2 dir:{line,tangent,-tangent,unit(line+tangent),unit(line-tangent),-line,unit(-me.vel),unit(-me.pos)}) {
            Plan dodge{Stroke::Juke,Motion::Route,1,0,focus};
            dodge.switch_at=2;
            dodge.dodge=dir;
            consider(dodge);
            dodge.switch_at=4;
            dodge.power=.0;
            consider(dodge);
            dodge.power=1;
            dodge.extra_reel=1;
            dodge.brace=.1;
            dodge.switch_at=2;
            if (me.embed_state!="air" && dot(dir,me.ball_pos-me.pos)>.2) consider(dodge);
        }
        consider({Stroke::Block,Motion::Route,1,0,focus});
        consider({Stroke::Fire,Motion::Retreat,1,0,focus});
        consider({Stroke::Drive,Motion::Close,1,0,focus});
        consider({Stroke::Strike,Motion::Center,1,0,focus});
        consider({Stroke::Cover,Motion::EvadeL,1,0,focus});
        consider({Stroke::Cover,Motion::EvadeR,1,0,focus});
        return best+6.5<first ? result:primary;
    }

    // With less than a few metres of ground left, keeping the inside
    // position decides a duel even when neither player can land a clean hit.
    Action circle_opponent(const Engine& e,int foe,int step,int model) const {
        const auto& q=e.players[foe];
        if (model==0 && step<4) return opponent(e,foe,step,0);
        if (model==1 && q.stamina>12 && step%8<4)
            return command(e,{Stroke::Strike,Motion::Inside,1,0,seat},step,foe);
        Action a;
        a.stance=1;
        Vec2 mv=limit(-q.pos*5.-q.vel*.25);
        if (model==2 && length(q.pos)<.5) mv=unit(e.players[seat].pos-q.pos);
        a.move_x=mv.x;
        a.move_y=mv.y;
        if (q.embed_state!="air") a.reel_power=1;
        else if (q.ball_z<-.35) a.reel_power=.64;
        else if (model==2 && length(q.pos)>.42 && q.stamina>3.) {
            Vec2 dir=unit(q.pos+q.vel*.082);
            a.whip_x=dir.x;
            a.whip_y=dir.y;
            a.whip_power=clamp_val(length(q.pos)*.84,0.,1.);
        }
        return a;
    }

    double circle_trial(const Engine& root,int foe,const Plan& plan,int model) const {
        SearchWorld e(root,nav);
        std::vector<Action> acts(e.players.size());
        const auto& p=e.players[seat];
        const auto& q=e.players[foe];
        double cum=0;
        const int steps=std::min(22,std::max(11,8+int((e.arena_radius-.78)/.06)));
        for (int k=0;k<steps;++k) {
            acts[seat]=command(e,plan,k,seat);
            acts[foe]=circle_opponent(e,foe,k,model);
            e.advance(acts);
            if (!p.alive || !q.alive) {
                if (q.alive==p.alive) return 0.;
                return (p.alive ? 1:-1)*(205.-3.2*k)+.1*cum;
            }
            double d=length(p.pos), other=length(q.pos);
            double diff=other-d;
            double health=(root.players[foe].hp-q.hp)-(root.players[seat].hp-p.hp);
            double score=(14.+12.*positive(3.-e.arena_radius))*diff+.96*health;
            score-=8.*positive(.60+d-e.arena_radius);
            score+=.28*(p.stamina-q.stamina);
            score+=2.8*(std::min(0.,p.ball_z)-std::min(0.,q.ball_z));
            score-=.75*positive(length(p.vel)-4.);
            cum+=score/steps;
            if (k==steps-1) cum+=score*.65;
        }
        return cum;
    }

    Plan contest_center(const Engine& e,int foe,const std::vector<Plan>& initial) const {
        std::vector<Plan> plans=initial;
        for (Stroke st:{Stroke::Wind,Stroke::Reel,Stroke::Cover,Stroke::Fire,Stroke::Rest,
                        Stroke::Burst,Stroke::Gather,Stroke::Strike,Stroke::Reload,Stroke::Block}) {
            for (int turns:{2,4,7}) {
                Plan plan{st,Motion::Inside,1,turns,foe};
                plan.switch_at=turns;
                plan.follow=st==Stroke::Wind || st==Stroke::Reload ? Stroke::Strike:Stroke::Hold;
                plans.push_back(plan);
            }
        }
        Vec2 inward=unit(-e.players[seat].pos);
        if (len2(inward)<.01) inward=unit(e.players[foe].pos);
        for (double offset:{0.,.66,-.66,1.65,-1.65}) {
            for (int n:{2,4,6}) {
                Plan p{Stroke::Juke,Motion::Inside,1,0,foe};
                p.dodge=unit(inward+left(inward)*offset);
                p.switch_at=n;
                p.follow=n==2 ? Stroke::Strike:Stroke::Hold;
                plans.push_back(p);
            }
        }
        Plan choice=plans.front();
        auto elapsed=[&](){return double(std::clock()-tick_start)/CLOCKS_PER_SEC;};
        double best=-1e30;
        std::vector<std::pair<double,int>> scores;
        auto evaluate_plan=[&](int i) {
            const auto& plan=plans[i];
            double base=circle_trial(e,foe,plan,0);
            double check=circle_trial(e,foe,plan,2);
            double attack=circle_trial(e,foe,plan,1);
            double score=.34*base+.24*check+.20*attack+.22*std::min({base,check,attack});
            if (score>best) {best=score;choice=plan;}
            scores.emplace_back(score,i);
        };
        for (int i=0;i<int(plans.size()) && elapsed()<.017;++i) evaluate_plan(i);
        std::sort(scores.rbegin(),scores.rend());
        uint64_t state=0x9E3779B97F4A7C15ULL*(e.tick+1);
        auto random=[&](){return (splitmix64(state)>>11)*(1./9007199254740992.);};
        int elite=std::min(7,int(scores.size()));
        for (int i=0;elite>0 && i<72 && elapsed()<.021;++i) {
            Plan p=plans[scores[i%elite].second];
            p.move_steer=(random()-.5)*1.5;
            p.steer=(random()-.5)*1.5;
            p.power=.35+random()*.65;
            p.switch_at=1+int(random()*7);
            p.follow=(i%2==0?Stroke::Hold:Stroke::Strike);
            if (i%3==0) p.extra_reel=random();
            plans.push_back(p);
            evaluate_plan(int(plans.size())-1);
        }
        return choice;
    }

    Action decide(Engine& e,int id,std::clock_t start_tick) {
        seat=id;
        tick_start=start_tick;
        if (seat<0 || seat>=int(e.players.size()) || !e.players[seat].alive) return {};
        reconstruct(e);
        nav.update(e,seat);
        const auto& me=e.players[seat];
        int t=nav.target, near=closest_enemy(e,seat);
        if (near<0) return {};
        if (t<0 || t==seat || !e.players[t].alive) t=near;
        double d=length(me.pos-e.players[near].pos);
        prepare_forecast(e,t);
        std::vector<Plan> plans;
        auto add=[&](Stroke st,Motion mv,double brace,int setup=0,int target=-1,double offset=0) {
            plans.push_back({st,mv,brace,setup,target<0?t:target,offset});
        };
        if (saved.target>=0 && e.players[saved.target].alive && saved.stroke!=Stroke::Juke) {
            Plan warm=saved;
            warm.setup=std::max(0,warm.setup-1);
            if (warm.switch_at<=16) warm.switch_at=std::max(0,warm.switch_at-1);
            plans.push_back(warm);
        }
        add(Stroke::Rest,Motion::Route,.03);
        if (e.tick>640) {
            add(Stroke::Hold,Motion::Inside,1,0,near);
            add(Stroke::Rest,Motion::Inside,1,0,near);
            add(Stroke::Strike,Motion::Inside,1,0,near);
            add(Stroke::Pulse,Motion::Inside,1,5,near);
            add(Stroke::Cover,Motion::Inside,1,0,near);
            add(Stroke::Gather,Motion::Inside,1,0,near);
            add(Stroke::Reel,Motion::Inside,1,0,near);
            add(Stroke::Rest,Motion::Inside,.08,0,near);
        }
        add(Stroke::Strike,Motion::Close,.98);
        add(Stroke::Strike,Motion::Route,1);
        add(Stroke::Snap,Motion::Route,1,4);
        add(Stroke::Reload,Motion::Close,1,4);
        add(Stroke::Reload,Motion::Route,1,6);
        if (d<9.5) {
            add(Stroke::Cover,Motion::Center,1,0,near);
            add(Stroke::Cover,Motion::Route,1,0,near);
            add(Stroke::Strike,Motion::Left,1,0,near,.70);
            add(Stroke::Strike,Motion::Right,1,0,near,-.70);
        }
        add(Stroke::Gather,Motion::Route,1);
        add(Stroke::Gather,Motion::Retreat,1);
        add(Stroke::Pulse,Motion::Route,1,2);
        add(Stroke::Pulse,Motion::Close,1,6);
        add(Stroke::Pulse,Motion::Center,1,8);
        add(Stroke::Coast,Motion::Center,1,6);
        add(Stroke::Rest,Motion::Route,1);
        add(Stroke::Rest,Motion::Center,1);
        add(Stroke::Rest,Motion::EvadeL,1,0,near);
        add(Stroke::Rest,Motion::EvadeR,1,0,near);
        for (auto& f:e.players) if (f.team!=me.team && f.alive && f.seat!=t && length(f.pos-me.pos)<9.7)
            add(Stroke::Strike,Motion::Close,.99,0,f.seat);
        add(Stroke::Coast,Motion::Route,.78,4);
        add(Stroke::Volley,Motion::Route,.76);
        if (me.embed_state!="air") {
            add(Stroke::Run,Motion::Center,.10,4,near);
            add(Stroke::Run,Motion::Route,.10,3,near);
            add(Stroke::Run,Motion::EvadeL,.03,8,near);
            add(Stroke::Run,Motion::EvadeR,.03,8,near);
            add(Stroke::Run,Motion::Route,.04,9);
            add(Stroke::Run,Motion::Retreat,.05,6);
            add(Stroke::Grapple,Motion::Route,.20,4);
            add(Stroke::Grapple,Motion::Center,.20,9);
            add(Stroke::Coast,Motion::Center,1,6);
        }
        add(Stroke::Drive,Motion::Route,.75);
        add(Stroke::Recall,Motion::Route,.80,4);
        add(Stroke::Volley,Motion::Retreat,1);
        add(Stroke::Dash,Motion::Route,.15);
        add(Stroke::Fire,Motion::Close,.74);
        add(Stroke::Wind,Motion::Close,.75,4);
        add(Stroke::Reel,Motion::Route,.92);
        if (me.ball_z<.20) add(Stroke::Lift,Motion::Route,1);
        add(Stroke::Drive,Motion::Center,1);
        add(Stroke::Snap,Motion::Close,1,7);
        add(Stroke::SweepL,Motion::Left,.75,3);
        add(Stroke::SweepR,Motion::Right,.75,3);
        if (d<11) {
            add(Stroke::Burst,Motion::EvadeL,.15,3,near);
            add(Stroke::Burst,Motion::EvadeR,.15,3,near);
            add(Stroke::FlankL,Motion::Right,.76);
            add(Stroke::FlankR,Motion::Left,.76);
            add(Stroke::SpinL,Motion::Close,.72,6);
            add(Stroke::SpinR,Motion::Close,.72,6);
            add(Stroke::Volley,Motion::Brake,.96);
            add(Stroke::Coast,Motion::Close,.68,7);
            add(Stroke::Burst,Motion::Route,.20,3);
            add(Stroke::Coast,Motion::Left,.15,4);
            add(Stroke::Coast,Motion::Right,.15,4);
            add(Stroke::Block,Motion::Route,.76);
            add(Stroke::Volley,Motion::Close,.78);
            add(Stroke::Drive,Motion::Left,.78);
            add(Stroke::Drive,Motion::Right,.78);
            add(Stroke::Recall,Motion::Close,.86,7);
            add(Stroke::Fire,Motion::Route,.98);
            add(Stroke::Fire,Motion::Retreat,.72);
            add(Stroke::Rest,Motion::Center,.10);
            add(Stroke::Dash,Motion::Left,.15);
            add(Stroke::Dash,Motion::Right,.15);
            add(Stroke::Wind,Motion::Route,.15,3);
            add(Stroke::SweepL,Motion::Close,.84,5);
            add(Stroke::SweepR,Motion::Close,.84,5);
            add(Stroke::Drive,Motion::Route,.72,0,t,.85);
            add(Stroke::Drive,Motion::Route,.72,0,t,-.85);
            add(Stroke::Recall,Motion::Left,.85,3);
            add(Stroke::Recall,Motion::Right,.85,3);
            add(Stroke::Rest,Motion::Left,0);
            add(Stroke::Rest,Motion::Right,0);
            add(Stroke::Dash,Motion::Retreat,.05);
            add(Stroke::Strike,Motion::Center,1,0,near);
            add(Stroke::Drive,Motion::Retreat,.03);
            for (auto& f:e.players) if (f.team!=me.team && f.alive && f.seat!=t && length(f.pos-me.pos)<10) {
                add(Stroke::Drive,Motion::Route,.75,0,f.seat);
                add(Stroke::Fire,Motion::Close,.96,0,f.seat);
                add(Stroke::Recall,Motion::Center,.86,3,f.seat);
            }
        } else {
            add(Stroke::Dash,Motion::Route,.83);
            add(Stroke::Wind,Motion::Route,.74,6);
        }
        auto elapsed=[&](){return double(std::clock()-tick_start)/CLOCKS_PER_SEC;};
        if (e.tick>=681 && nav.last_live==2 && e.arena_radius<5.) {
            saved=contest_center(e,near,plans);
            previous=e;
            last_action=command(e,saved,0,seat);
            return last_action;
        }
        int horizon=e.tick>=690 ? 12 : (d>10.0?13:15);
        std::vector<std::pair<double,int>> scores;
        for (int j=0;j<int(plans.size());++j) {
            if (j>=1 && elapsed()>.0078) break;
            double s=rollout(e,plans[j],horizon,0);
            scores.emplace_back(s,j);
        }
        std::sort(scores.rbegin(),scores.rend());
        // Find an offensive or evasive reply to the leading plan. Re-evaluate
        // alternatives against that reply, including actions which change our
        // own bearing enough to invalidate the opponent's original forecast.
        responder=-1;
        double threat=-1e9;
        for (auto& f:e.players) if (f.team!=me.team && f.alive) {
            double dist=length(f.pos-me.pos);
            double bdist=length(f.ball_pos-me.pos);
            double closing=dot(f.ball_vel-me.vel,unit(me.pos-f.ball_pos));
            double rating=-.46*dist-.41*bdist+(f.seat==t?.38:0)
                          +.12*clamp_val(closing,-5.,20.)-(f.embed_state!="air"?2.4:0);
            if (dist<10 && rating>threat) {
                threat=rating;
                responder=f.seat;
            }
        }
        bool found_reply=false;
        if (responder>=0) {
            const std::array<Plan,17> reactions={{
                {Stroke::Strike,Motion::Route,1}, {Stroke::Strike,Motion::Close,1},
                {Stroke::Reload,Motion::Route,1,4},
                {Stroke::Drive,Motion::Close,.76}, {Stroke::Rest,Motion::Center,.12},
                {Stroke::Recall,Motion::Close,.83,4}, {Stroke::Wind,Motion::Close,.72,4},
                {Stroke::Burst,Motion::EvadeL,.12,3}, {Stroke::Burst,Motion::EvadeR,.12,3},
                {Stroke::Volley,Motion::Route,.86}, {Stroke::Reel,Motion::Left,.9},
                {Stroke::Coast,Motion::Right,.14,4}, {Stroke::Drive,Motion::Left,.72},
                {Stroke::Drive,Motion::Right,.72}, {Stroke::SweepL,Motion::Close,.76,4},
                {Stroke::SweepR,Motion::Close,.76,4}, {Stroke::Grapple,Motion::Center,.20,5}
            }};
            double high=-1e30, second=-1e30;
            Plan best_reply;
            for (auto& reaction:reactions) {
                if (elapsed()>.0101) break;
                reply=reaction;
                reply.target=seat;
                double s=rollout(e,plans[scores[0].second],12,2,responder);
                if (s>high) {
                    second=high;
                    second_reply=best_reply;
                    high=s;
                    best_reply=reply;
                    found_reply=true;
                } else if (s>second) {second=s;second_reply=reply;}
            }
            reply=best_reply;
            if (second< -1e20) second_reply=reply;
        }
        // Filter using a second opponent model before refining the aim. This
        // keeps a shot which only works against one forecast from monopolizing
        // the search.
        auto ordinary=scores;
        scores.clear();
        std::vector<double> observed(plans.size(),-1e9), adverse(plans.size(),-1e9);
        auto combine=[](double s,double a) { return .55*s+.23*a+.22*std::min(s,a); };
        for (auto [s,idx]:ordinary) observed[idx]=s;
        for (int j=0;j<int(ordinary.size());++j) {
            if (!scores.empty() && elapsed()>.0129) break;
            if (j>=18 && j%4!=0) continue;
            auto [s,idx]=ordinary[j];
            double a=rollout(e,plans[idx],horizon,found_reply?2:1);
            adverse[idx]=a;
            scores.emplace_back(combine(s,a),idx);
        }
        std::sort(scores.rbegin(),scores.rend());
        // Locally refine promising controls. A different first impulse can be
        // followed by a coasting interval or a directed follow-through.
        auto leaders=scores;
        uint64_t random=0x9e3779b97f4a7c15ULL*(e.tick+17)+seat;
        auto sample=[&](){return double(splitmix64(random)>>11)*(1.0/9007199254740992.0);};
        for (int iter=0;iter<45 && elapsed()<.0175;++iter) {
            int rank=(iter<8 ? iter%std::min(4,int(leaders.size())) :
                         int(sample()*sample()*std::min(10,int(leaders.size()))));
            Plan trial=plans[leaders[rank].second];
            int style=iter%9;
            if (style==0 || style==1) {
                trial.switch_at=2+int(sample()*5);
                trial.follow=(style==0 ? Stroke::Strike:Stroke::Rest);
                if (trial.stroke==Stroke::Rest && style==1) trial.follow=Stroke::Reel;
            } else if (style==2) {
                trial.move_steer=1.6*(sample()-.5);
                trial.brace=sample()>.5 ? 1.0:clamp_val(trial.brace-.36,0.,1.);
            } else if (style==3) {
                trial.extra_reel=sample()>.5 ? .68:-.60;
                trial.switch_at=3+int(sample()*5);
                trial.follow=Stroke::Volley;
            } else if (style==4) {
                trial.steer=(sample()>.5 ? 1:-1)*(.24+.78*sample());
                trial.switch_at=3+int(sample()*5);
            } else if (style==5) {
                trial.aim_shift=3.0*(sample()-.5);
                trial.power=.50+.5*sample();
                trial.move_steer=sample()-.5;
            } else if (style==6) {
                trial.stroke=sample()>.5 ? Stroke::Volley:Stroke::Reel;
                trial.switch_at=2+int(sample()*5);
                trial.follow=Stroke::Rest;
            } else if (style==7) {
                trial.switch_at=2+int(sample()*6);
                trial.follow=(sample()>.5 ? Stroke::FlankL:Stroke::FlankR);
                trial.steer=(sample()-.5)*.8;
            } else {
                trial.switch_at=1+int(sample()*3);
                trial.brace=.12;
                trial.stroke=Stroke::Burst;
                trial.setup=trial.switch_at;
                trial.motion=(sample()>.5 ? Motion::EvadeR:Motion::EvadeL);
                trial.follow=Stroke::Drive;
            }
            int idx=plans.size();
            plans.push_back(trial);
            double s=rollout(e,trial,horizon,0);
            double a=rollout(e,trial,horizon,found_reply?2:1);
            observed.push_back(s);
            adverse.push_back(a);
            double merit=combine(s,a);
            scores.emplace_back(merit,idx);
            auto it=std::lower_bound(leaders.begin(),leaders.end(),std::make_pair(merit,idx),std::greater<std::pair<double,int>>());
            leaders.insert(it,{merit,idx});
        }
        std::sort(scores.rbegin(),scores.rend());
        double best=-1e30;
        int choice=scores[0].second;
        std::vector<Action> checked;
        for (auto [s,idx]:scores) {
            if (checked.size()>=11 || elapsed()>.0209) break;
            Action first=command(e,plans[idx],0,seat);
            auto similar=[&](const Action& a) {
                double d=std::hypot(a.move_x-first.move_x,a.move_y-first.move_y)
                      +std::abs(a.stance-first.stance)+std::abs(a.reel_power-first.reel_power)
                      +std::hypot(a.whip_x*a.whip_power-first.whip_x*first.whip_power,
                                  a.whip_y*a.whip_power-first.whip_y*first.whip_power);
                return d<.16;
            };
            if (std::any_of(checked.begin(),checked.end(),similar)) continue;
            checked.push_back(first);
            double direct=rollout(e,plans[idx],horizon,1);
            double counter=found_reply ? rollout(e,plans[idx],horizon,3):adverse[idx];
            double low=std::min({observed[idx],adverse[idx],direct,counter});
            double combined=.43*s+.20*observed[idx]+.13*direct+.10*counter+.14*low;
            if (combined>best) {
                best=combined;
                choice=idx;
            }
        }
        saved=close_control(e,plans[choice]);
        previous=e;
        last_action=command(e,saved,0,seat);
        return last_action;
    }
};
} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Rules rules;
    Pilot pilot;
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto start = std::clock();
        if (line.empty()) continue;
        auto message = chain_json::parse(line);
        const auto type = message.get_string("t");
        if (type == "init") {
            if (message.find("rules")) {
                auto& rule_json = message.obj_val.at("rules");
                auto arena = rule_json.obj_val.find("arena");
                if (arena != rule_json.obj_val.end()) {
                    for (const char* key : {"platforms", "pits", "pillars", "walls", "spawns", "spawns_3"}) {
                        arena->second.obj_val.erase(key);
                    }
                }
                rules = Rules::from_json(rule_json);
            }
            pilot = Pilot{};
            std::cout << "{\"t\":\"ready\",\"proto\":\"aae-step-1\"}\n" << std::flush;
        } else if (type == "obs") {
            Action action;
            if (const auto* obs = message.find("obs")) {
                auto world = read_world(*obs, rules);
                action = pilot.decide(world, static_cast<int>(obs->get_int("seat")), start);
            }
            std::cout << "{\"t\":\"act\",\"proto\":\"aae-step-1\",\"turn\":"
                      << message.get_int("turn") << ",\"act\":" << chain_json::dump(action.to_json())
                      << "}\n" << std::flush;
        } else if (type == "end") {
            break;
        }
    }
    return 0;
}
