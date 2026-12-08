#include "native/bots/starter.hpp"

namespace contestant {
using namespace escort;

template<typename T> inline Vec2 xy(const T& a) { return {a.x, a.y}; }
inline Vec2 add(Vec2 a, Vec2 b, double scale = 1) { return {a.x + b.x*scale, a.y + b.y*scale}; }
inline Vec2 dir(Vec2 a, Vec2 b) { return norm_vec(b.x-a.x, b.y-a.y); }
inline double gap(Vec2 a, Vec2 b) { return dist(a.x,a.y,b.x,b.y); }
inline double dot(Vec2 a, Vec2 b) { return a.x*b.x + a.y*b.y; }
inline double cross(Vec2 a, Vec2 b) { return a.x*b.y - a.y*b.x; }
inline bool shot(const Engine& e, Vec2 a, Vec2 b) { return e.has_clear_shot(a.x,a.y,b.x,b.y); }

struct Track {
    int tick = -200;
    Vec2 p{}, v{}; // cells per tick
};
enum class Task { Guard, Support, Hunt, Fetch, Deliver, Refill };
struct Job {
    Task task = Task::Guard;
    Vec2 goal{};
    int battery = -1, person = -1;
    double score = -1e6;
};
struct Memory {
    std::array<Track,12> track{};
    std::array<Vec2,4> ground{};
    std::array<int,4> ground_seen{{-1000,-1000,-1000,-1000}};
    Job last{};
    Vec2 drone_goal{};
    int drone_plan = -100;
    int route_tick=-100, route_battery=-1;
    Vec2 route_goal{}, waypoint{};
    int focus=-1;
    int focus_since=-100;
    int passed=-1, pass_tick=-1000;
};

inline void observe(const Engine& e, const Player& me, Memory& m) {
    for (const Player& p : e.players) {
        auto& tr = m.track[p.id];
        if (!p.alive) { tr = Track{}; continue; }
        if (p.team != me.team && !e.can_team_see_player(me.team,p.id)) continue;
        int dt = e.tick-tr.tick;
        Vec2 v{};
        if (dt > 0 && dt <= 8) {
            v = {(p.x-tr.p.x)/dt,(p.y-tr.p.y)/dt};
            if (std::hypot(v.x,v.y) > 0.26) {
                // A just-completed slide seldom continues at its observed speed.
                v = p.dash_ticks_left > 0 ? Vec2{p.dash_vx,p.dash_vy} : Vec2{};
            }
        }
        tr.tick=e.tick; tr.p=xy(p); tr.v=v;
    }
    for (const auto& b:e.batteries) {
        if (b.loc==BatLoc::Ground) { m.ground[b.id]=xy(b); m.ground_seen[b.id]=e.tick; }
        else if (b.loc!=BatLoc::Hidden) m.ground_seen[b.id]=-1000;
    }
}

// Fast conservative movement projection, used only to compare possible future positions.
inline Vec2 slide(const Engine& e, Vec2 p, Vec2 d) {
    if (!e.circle_hits_wall(p.x+d.x,p.y,e.rules.player_radius)) p.x+=d.x;
    if (!e.circle_hits_wall(p.x,p.y+d.y,e.rules.player_radius)) p.y+=d.y;
    return p;
}
inline Vec2 future(const Engine& e, const Track& tr, double ticks) {
    Vec2 p=tr.p, v=tr.v;
    if (std::hypot(v.x,v.y)>.3) ticks=std::min(ticks,2.);
    for (; ticks>0; ticks-=2) p=slide(e,p,{v.x*std::min(2.,ticks),v.y*std::min(2.,ticks)});
    return p;
}
inline double path(const NavGrid& n, Vec2 a, Vec2 b) { return n.path_dist(a.x,a.y,b.x,b.y); }
inline double cart_charge(const Engine& e,const Cart& c) {
    return c.battery_id<0 ? 0.0 : e.batteries[c.battery_id].charge;
}
inline double needed(const Cart& c) { return (100.0-c.progress)/.3; }

inline Job objective(const Engine& e,const NavGrid& nav,const Player& p,TeamBoard& board,const Memory& m) {
    const Vec2 me=xy(p), center=e.map.center_battery;
    const auto& home=e.carts[p.team];
    double power=cart_charge(e,home);
    bool winning=power>=needed(home) && power>0;
    double inbound=0;
    for (const auto& a:e.players) if (a.team==p.team && a.id!=p.id && a.alive && a.carrying_battery>=0) {
        const auto& b=e.batteries[a.carrying_battery];
        if (b.charge>=20 && gap(xy(a),xy(home))<14) inbound=std::max(inbound,b.charge);
    }
    // A close last-second interception can matter even when our own car already
    // has enough charge: compare both finish clocks before leaving the home route.
    if (p.carrying_battery<0) {
        double own_time=winning ? home.start_delay/20.+(100.-home.progress)/1.5 : 1e4;
        double best_time=std::min(own_time,(e.rules.max_ticks-e.tick)/20.+.01);
        int target=-1;
        for (const auto& c:e.carts) if (c.team!=p.team && c.progress>88 && c.battery_id>=0 &&
              cart_charge(e,c)>=needed(c) && gap(me,xy(c))<6.2) {
            double finish=c.start_delay/20.+(100.-c.progress)/1.5;
            if (finish>=best_time-.2) continue;
            bool teammate_pulling=false;
            for (const auto& a:e.players) if (a.team==p.team && a.id!=p.id && a.alive && a.pull_target_cart==c.team)
                teammate_pulling=true;
            if (teammate_pulling) continue;
            double d=path(nav,me,xy(c));
            double eta=std::max(0.,d-1.6)/4.2 + (16-(p.pull_target_cart==c.team?p.pull_ticks:0))/20.;
            if (eta+.15<finish && d<7.5) { target=c.team; best_time=finish; }
        }
        if (target>=0) {
            const auto& c=e.carts[target];
            return {Task::Fetch,xy(c),c.battery_id,-1,150.};
        }
    }
    Job best;
    auto offer=[&](Task t,Vec2 point,int bat,int pid,double value) {
        if (m.last.task==t && m.last.battery==bat && m.last.person==pid && gap(m.last.goal,point)<4) value+=2.2;
        if (value>best.score) best={t,point,bat,pid,value};
    };
    auto guards=[&](Vec2 q,int team,double range) {
        int n=0;
        for (const auto& v:e.players)
            if (v.team==team && v.alive && e.can_team_see_player(p.team,v.id) &&
                v.carrying_battery<0 && gap(xy(v),q)<range) ++n;
        return n;
    };
    if (p.carrying_battery>=0) {
        const auto& b=e.batteries[p.carrying_battery];
        double d=path(nav,me,xy(home)), arrival=std::max(0.,power-5.*d/3.36);
        bool can_finish=b.charge>0 && b.charge+.00001>=needed(home);
        if (!winning && b.charge>0 && (can_finish || b.charge+power+.00001>=needed(home))) return {Task::Deliver,xy(home),b.id,-1,100};
        bool useful=b.charge>arrival+3.0 && !winning;
        bool deliver=useful && (b.charge>=45 || (arrival<5 && b.charge>=17));
        if (deliver || b.charge>=98.9 || winning) return {Task::Deliver,xy(home),b.id,-1,100};
        for (const auto& ch:e.chargers) if (ch.battery_id<0) {
            double cost=path(nav,me,xy(ch))+.36*path(nav,xy(ch),xy(home));
            for (int team=0;team<3;++team) if (team!=p.team) cost+=guards(xy(ch),team,6)*3.2;
            offer(Task::Refill,xy(ch),b.id,-1,60-cost);
        }
        if (best.score< -1e5 || (useful && b.charge>7 && d<2.5)) return {Task::Deliver,xy(home),b.id,-1,100};
        return best;
    }

    auto claimed=[&](int bid,Vec2 q) {
        double penalty=0;
        for (const auto& mate:e.players) if (mate.team==p.team && mate.id!=p.id && mate.alive) {
            if (mate.carrying_battery>=0) continue;
            bool theirs=int((board.get(mate.slot)>>4)&7)==bid+1;
            if (theirs) penalty=std::max(penalty,gap(me,q)+5<gap(xy(mate),q) ? 5. : 28.);
        }
        return penalty;
    };

    Vec2 station=add(xy(home),dir(xy(home),center),3.1);
    if (e.circle_hits_wall(station.x,station.y,.4)) station=xy(home);
    offer(Task::Guard,station,-1,-1,(winning ? 55. : 14.)-.25*gap(me,station));

    bool center_open=e.batteries[3].loc==BatLoc::Ground && gap(xy(e.batteries[3]),center)<.05 && e.tick<280;
    if (center_open) {
        Vec2 post=add(center,dir(center,xy(home)),2.8);
        if (e.circle_hits_wall(post.x,post.y,.4)) post=center;
        offer(Task::Support,post,-1,-1,48-.35*gap(me,post));
    }
    for (const auto& b:e.batteries) {
        Vec2 q=xy(b);
        double value;
        if (b.loc==BatLoc::Ground || (b.loc==BatLoc::Hidden && e.tick-m.ground_seen[b.id]<80)) {
            if (b.loc==BatLoc::Hidden) q=m.ground[b.id];
            value=42+.16*b.charge - (b.loc==BatLoc::Hidden?7.:0.);
            if (m.passed==b.id && e.tick-m.pass_tick<27 && b.loc==BatLoc::Ground) value-=26;
            if (b.id==3 && center_open) {
                const auto& sol=e.players[p.team*4+1];
                if (sol.alive && sol.carrying_battery<0 && gap(xy(sol),q)<gap(me,q)+3.)
                    continue;
            }
        } else if (b.loc==BatLoc::OnCharger) {
            const auto& ch=e.chargers[b.owner_id];
            bool foreign=ch.last_team!=p.team;
            double arrival=std::min(100.,b.charge+7*gap(me,q)/4.2);
            if (!foreign && arrival<std::min(needed(home),power>8 ? 73. : 50.)) {
                offer(Task::Support,q,-1,-1,29.-.45*gap(me,q));
                continue;
            }
            value=(foreign ? 48. : 39.)+.12*arrival;
            double return_len=path(nav,q,xy(home));
            if (!foreign && arrival<98 && power-5*(return_len/3.36+gap(me,q)/4.2)>arrival-9) continue;
            value-=.22*return_len;
            if (foreign) value-=std::max(0.,double(ch.protect_ticks)/8-gap(me,q));
        } else if (b.loc==BatLoc::OnCart) {
            const auto& cart=e.carts[b.owner_id];
            if (b.owner_id==p.team) {
                if (b.charge>1 || winning) continue;
                value=33.;
            } else {
                double arrival=std::max(0.,b.charge-5*gap(me,q)/4.2);
                value=33.+.17*arrival+.15*(cart.progress-home.progress);
                if (arrival<5 && cart.progress<80) value-=6;
                if (cart.progress>77 && b.charge>=needed(cart)) value+=32;
                value-=guards(q,cart.team,6)*4.;
            }
        } else continue;
        if (winning) value-=38;
        if (b.loc!=BatLoc::OnCart && b.loc!=BatLoc::Hidden) {
            double back=gap(q,xy(home));
            if (b.charge>=18 && power<10 && inbound<18) value+=8-.20*back;
            if (inbound>50 && b.charge>40 && b.loc!=BatLoc::OnCharger) value-=3;
        }
        double pd=path(nav,me,q);
        value-=.86*pd+claimed(b.id,q);
        if (gap(me,q)<1.9 && e.tick>20) value+=9;
        offer(Task::Fetch,q,b.id,-1,value);
    }
    for (const auto& f:e.players) {
        if (!f.alive || f.id==p.id) continue;
        if (f.team==p.team) {
            if (f.carrying_battery<0) continue;
            Vec2 escort_point=xy(f);
            double threat=0;
            for (const auto& v:e.players)
                if (v.team!=p.team && v.alive && e.can_team_see_player(p.team,v.id))
                    threat=std::max(threat, std::max(0.,12.-gap(xy(f),xy(v))));
            offer(Task::Support,escort_point,-1,f.id,21.+1.2*threat-.53*gap(me,escort_point));
        } else {
            const auto& tr=m.track[f.id];
            int age=e.tick-tr.tick;
            if (age>52 || (age>0 && f.carrying_battery<0)) continue;
            Vec2 q=tr.p;
            double d=gap(me,q), home_dist=gap(xy(home),q);
            double value=23.+(f.carrying_battery>=0?17.:0.)+(age==0 && f.pull_target_cart==p.team?33.:0.);
            if (home_dist<13 && power>5) value+=(13-home_dist)*1.65;
            if (winning && home_dist<15) value+=17;
            if (f.carrying_battery>=0 && e.carts[f.team].progress>75) value+=17;
            if (f.carrying_battery>=0 && e.tick==tr.tick && gap(q,xy(e.carts[f.team]))<7) value+=5;
            value-=.21*age+.7*d+(shot(e,me,q)?0:3);
            offer(Task::Hunt,q,-1,f.id,value);
        }
    }
    return best;
}

inline void drone(const Engine& e,const Player& p,const Job& job,Memory& m,Action& a) {
    if (p.slot!=0) return;
    const auto& dr=e.drones[p.team];
    a.drone_deploy=!dr.active && dr.cd<=4 && p.alive;
    if (!dr.active) return;
    Vec2 here=xy(dr), goal{};
    double best=0;
    // A drone between an archer and a carrier can absorb the incoming arrow.
    for (const auto& mate:e.players) if (mate.alive && mate.team==p.team) {
        for (const auto& foe:e.players) {
            if (foe.team==p.team || !foe.alive || !e.can_team_see_player(p.team,foe.id) || foe.bow_charge<=0) continue;
            Vec2 v=dir(xy(foe),xy(mate));
            double d=gap(xy(foe),xy(mate));
            if (d>15.5 || dot(v,{foe.aim_x,foe.aim_y})<.955 || !shot(e,xy(foe),xy(mate))) continue;
            double w=13+3*foe.charge_level(e.rules)+(mate.carrying_battery>=0 ? 10 : 0)-.7*gap(here,xy(mate))-.28*d;
            if (w>best) {
                best=w; goal=add(future(e,m.track[mate.id],3),v,-1.05);
            }
        }
    }
    if (best<=0) {
        if (e.tick-m.drone_plan>=16) {
            m.drone_plan=e.tick;
            std::vector<std::pair<Vec2,double>> points;
            auto interest=[&](Vec2 q,double w) {
                int eyes=0;
                for (const auto& ally:e.players) if (ally.team==p.team && ally.alive && e.has_los(ally.x,ally.y,q.x,q.y)) ++eyes;
                points.push_back({q,w*(eyes ? .45 : 1.)});
            };
            Vec2 center=e.map.center_battery;
            interest(center,e.tick<160?16:4);
            interest(xy(e.carts[p.team]),cart_charge(e,e.carts[p.team])>4?8:3);
            interest(job.goal,10);
            for (const auto& c:e.chargers) interest(xy(c),c.battery_id>=0?9:3);
            for (const auto& c:e.carts) if (c.team!=p.team)
                interest(xy(c),c.progress>72?11:5);
            for (const auto& s:e.sounds) if (s.team!=p.team && s.kind=="battery") interest(xy(s),7);
            double top=-1e9;
            for (const auto& anchor:points) for (int k=-1;k<8;++k) {
                Vec2 q=anchor.first;
                if (k>=0) q=add(q,{std::cos(k*.785398),std::sin(k*.785398)},4.6);
                if (e.map.is_blocked(int(q.x),int(q.y))) continue;
                double score=-.27*gap(here,q);
                for (const auto& v:points) score+=v.second*std::clamp((8.-gap(q,v.first))/3.,0.,1.);
                if (gap(q,m.drone_goal)<1.) score+=1.5;
                if (score>top) { top=score; m.drone_goal=q; }
            }
        }
        goal=m.drone_goal;
    }
    if (gap(here,goal)>.52) { Vec2 v=dir(here,goal); a.drone_mx=v.x; a.drone_my=v.y; }
}

struct Target {
    int pid=-1;
    double d=100, score=-1e6;
    bool clear=false;
};
inline Target choose_target(const Engine& e,const Player& p,const Job& job) {
    Target best;
    int lv=p.charge_level(e.rules);
    for (const auto& f:e.players) {
        if (f.team==p.team || !f.alive || !e.can_team_see_player(p.team,f.id)) continue;
        double d=gap(xy(f),xy(p));
        if (d>22) continue;
        bool clear=shot(e,xy(p),xy(f));
        double sc=18-.82*d+(clear && d<15.5?19:0)+(f.carrying_battery>=0?8:0);
        sc+=(f.pull_target_cart==p.team ? 20 : f.pull_ticks>0?7:0)+(f.id==job.person?4:0);
        if (d<15.4 && clear) {
            if (f.hp<=28 && d<8.2) sc+=11;
            else if (f.hp<=62 && d<11.7) sc+=7;
            if (f.bow_charge>0 && f.carrying_battery<0) sc+=2*f.charge_level(e.rules);
            if (lv==3 && f.hp>62) sc+=3;
        }
        if (sc>best.score) best={f.id,d,sc,clear};
    }
    return best;
}
inline int team_focus(const Engine& e,const Player& me,const Target& t,const Memory& mem) {
    int who=-1;
    double best=1;
    for (const auto& f:e.players) {
        if (f.team==me.team || !f.alive || !e.can_team_see_player(me.team,f.id)) continue;
        double shooters=0;
        for (const auto& a:e.players) if (a.team==me.team && a.alive && a.carrying_battery<0) {
            double d=gap(xy(a),xy(f));
            if (d<15.5 && shot(e,xy(a),xy(f))) shooters+=1.+.25*a.charge_level(e.rules);
        }
        if (shooters<=0) continue;
        double s=shooters*7.+(f.id==t.pid?4.:0)+(f.carrying_battery>=0?8.:0)+(f.pull_target_cart==me.team?27.:0)+.035*(100.-f.hp);
        if (f.id==mem.focus) s+=e.tick-mem.focus_since<16?7.:3.;
        if (s>best) { best=s; who=f.id; }
    }
    return who;
}

// A carrier cannot dash or attack. Price exposed cells and fire on the way to its
// destination, then follow a short section of the selected path before replanning.
inline Vec2 carrier_route(const Engine& e,const NavGrid& nav,const Player& p,const Job& j,Memory& m,Vec2 direct) {
    Vec2 me=xy(p);
    if (p.carrying_battery<0 || gap(me,j.goal)<2.2) { m.route_tick=-100; return direct; }
    if (m.route_battery==p.carrying_battery && e.tick-m.route_tick<16 &&
        gap(m.route_goal,j.goal)<1.2 && gap(me,m.waypoint)>.9 &&
        walk_clear(e,p.x,p.y,m.waypoint.x,m.waypoint.y)) return dir(me,m.waypoint);
    m.route_tick=-100;
    std::vector<const Player*> threats;
    for (const auto& f:e.players) if (f.team!=p.team && f.alive && f.carrying_battery<0 &&
        e.can_team_see_player(p.team,f.id) && gap(me,xy(f))<21) threats.push_back(&f);
    if (threats.empty() && e.fire_pools.empty() && e.molotovs.empty()) return direct;

    int w=nav.w,h=nav.h, from=int(p.y)*w+int(p.x);
    const double inf=1e9;
    std::vector<double> cost(w*h,inf), price(w*h,-1.);
    std::vector<int> parent(w*h,-1);
    auto point=[&](int i)->Vec2 {return {i%w+.5,i/w+.5};};
    auto hazard=[&](int i) {
        double& value=price[i];
        if (value>=0) return value;
        Vec2 q=point(i);
        value=0;
        for (auto f:threats) {
            double d=gap(q,xy(*f));
            if (d>=15.3 || !shot(e,q,xy(*f))) continue;
            double near=std::clamp((16-d)/9.,.1,1.4);
            value+=near*(f->bow_charge>=24 ? 2.4 : 1.35);
        }
        for (const auto& fire:e.fire_pools)
            if (fire.ttl>5 && gap(xy(fire),q)<3.05 && shot(e,xy(fire),q)) value+=7;
        for (const auto& f:e.molotovs)
            if (gap({f.tx,f.ty},q)<3.05 && shot(e,{f.tx,f.ty},q)) value+=6;
        return value;
    };
    using Entry=std::pair<double,int>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> queue;
    cost[from]=0; queue.push({gap(me,j.goal),from});
    int to=-1;
    while (!queue.empty()) {
        auto [priority,i]=queue.top(); queue.pop();
        Vec2 c=point(i);
        if (priority>cost[i]+gap(c,j.goal)+.001 && i!=from) continue;
        if (gap(c,j.goal)<1.12) { to=i; break; }
        for (int dy=-1;dy<=1;++dy) for (int dx=-1;dx<=1;++dx) {
            if (!dx && !dy) continue;
            int x=i%w,y=i/w,nx=x+dx,ny=y+dy;
            if (e.map.is_blocked(nx,ny) || (dx && dy && (e.map.is_blocked(nx,y)||e.map.is_blocked(x,ny)))) continue;
            int next=ny*w+nx;
            double g=cost[i]+(dx && dy?1.41421356:1.)*(1+hazard(next));
            if (g>=cost[next]-.0001) continue;
            cost[next]=g; parent[next]=i; queue.push({g+gap(point(next),j.goal),next});
        }
    }
    if (to<0 || to==from) return direct;
    std::vector<int> chain;
    for (int i=to;i!=from && i>=0;i=parent[i]) chain.push_back(i);
    std::reverse(chain.begin(),chain.end());
    Vec2 follow=point(chain[0]);
    for (size_t k=1;k<chain.size() && k<7;++k) {
        Vec2 q=point(chain[k]);
        if (!walk_clear(e,me.x,me.y,q.x,q.y)) break;
        // Don't cut through a hazardous shortcut at the inside of a turn.
        Vec2 middle={(me.x+q.x)/2,(me.y+q.y)/2};
        int mid=int(middle.y)*w+int(middle.x);
        if (hazard(mid)>hazard(chain[k/2])+0.75) break;
        follow=q;
    }
    m.route_tick=e.tick; m.route_battery=p.carrying_battery; m.route_goal=j.goal; m.waypoint=follow;
    return dir(me,follow);
}

struct ArrowRay {
    std::array<Vec2,9> point{};
    int ticks=0;
    double damage=0;
};
inline double segment_distance(Vec2 p,Vec2 a,Vec2 b) {
    Vec2 v{b.x-a.x,b.y-a.y}, w{p.x-a.x,p.y-a.y};
    double f=std::clamp(dot(w,v)/(dot(v,v)+1e-12),0.,1.);
    return gap(p,add(a,v,f));
}
inline std::vector<ArrowRay> incoming(const Engine& e,const Player& p) {
    std::vector<ArrowRay> rays;
    for (const auto& ar:e.arrows) {
        if (ar.team==p.team || gap(xy(ar),xy(p))>16) continue;
        Vec2 v{ar.vx,ar.vy};
        Vec2 end=add(xy(ar),v,std::min(8.,ar.dist_left/(std::hypot(v.x,v.y)+.001)));
        if (segment_distance(xy(p),xy(ar),end)>4.4) continue;
        ArrowRay r; r.point[0]=xy(ar); r.damage=ar.damage;
        double left=ar.dist_left;
        for (int k=1;k<=8 && left>.03;++k) {
            double sp=std::hypot(v.x,v.y), f=std::min(1.,left/(sp+.00001));
            Vec2 next=add(r.point[k-1],v,f);
            if (!shot(e,r.point[k-1],next)) break;
            r.point[k]=next; r.ticks=k; left-=sp;
        }
        if (r.ticks) rays.push_back(r);
    }
    return rays;
}

struct Motion { Vec2 v{}; bool dash=false; };
inline Motion move_choice(const Engine& e,const Player& p,const Job& j,
                          const Target& t,Vec2 route,bool boost,bool charge,bool urgent_battery) {
    const Vec2 me=xy(p);
    auto rays=incoming(e,p);
    bool fire=false;
    for (const auto& f:e.fire_pools) if (gap(me,xy(f))<7) fire=true;
    for (const auto& f:e.molotovs) if (gap(me,{f.tx,f.ty})<6) fire=true;
    bool walk_on=gap(j.goal,me)>(j.task==Task::Fetch?.55:j.task==Task::Support&&j.person>=0?2.4:.65);
    if (!walk_on) route={};
    bool can_dash=p.dash_cd<=1 && p.stamina>38.4 && !p.exhausted && p.carrying_battery<0 && !urgent_battery;
    if (rays.empty() && !fire && (t.pid<0 || t.d>17)) {
        bool transit=can_dash && p.stamina>93 && gap(me,j.goal)>8 && !charge &&
                     walk_clear(e,p.x,p.y,p.x+3.1*route.x,p.y+3.1*route.y);
        return {route,transit};
    }
    struct Aimer { Vec2 at, aim; int lv; double projected; };
    std::vector<Aimer> aimers;
    for (const auto& f:e.players) if (f.team!=p.team && f.alive && f.carrying_battery<0 &&
             e.can_team_see_player(p.team,f.id) && f.bow_charge>0 && gap(me,xy(f))<16 && shot(e,me,xy(f))) {
        Vec2 v=dir(xy(f),me), aim{f.aim_x,f.aim_y};
        if (dot(v,aim)>.93) aimers.push_back({xy(f),aim,f.charge_level(e.rules),gap(me,xy(f))});
    }
    double speed=e.rules.move_speed/e.rules.tick_rate;
    if (p.carrying_battery>=0) speed*=e.rules.carry_speed_mult;
    if ((charge && p.fire_cd<=2) || p.bow_charge>0) speed*=e.rules.bow_charge_speed_mult;
    if (p.pull_ticks>0) speed*=e.rules.pull_speed_mult;

    Motion winner;
    double top=-1e9;
    constexpr double pi=3.14159265358979323846;
    for (int k=-2;k<12;++k) {
        Vec2 v=k==-2?route:k==-1?Vec2{}:Vec2{std::cos(k*pi/6),std::sin(k*pi/6)};
        bool idle=dot(v,v)<.2;
        for (int dd=0;dd<=int(can_dash && !idle);++dd) {
            std::array<Vec2,9> pos; pos[0]=me;
            for (int h=1;h<=8;++h) {
                double step=(dd && h<=4)?.7:speed;
                pos[h]=slide(e,pos[h-1],{v.x*step,v.y*step});
            }
            Vec2 displacement{pos[4].x-me.x,pos[4].y-me.y};
            double score=(walk_on?2.8*dot(displacement,route):-1.7*gap(pos[4],j.goal));
            if (urgent_battery) {
                double radius=j.task==Task::Fetch && j.battery>=0 && e.batteries[j.battery].loc==BatLoc::Ground?1.18:1.55;
                score-=18*std::max(0.,gap(pos[4],j.goal)-radius);
            }
            if (dd) score+=(boost?14.:0.)-(p.stamina<48?18.:p.stamina<62?12.:8.);
            for (const auto& ray:rays) {
                double risk=0;
                for (int h=1;h<=ray.ticks;++h) {
                    double sep=segment_distance(pos[h],ray.point[h-1],ray.point[h]);
                    double danger=sep<=.54?1.:.12*std::max(0.,(.95-sep)/.41);
                    risk=std::max(risk,danger*(h<=4?1.:.40));
                }
                score-=risk*(ray.damage>=p.hp ? 145. : 17.+.55*ray.damage);
            }
            for (const auto& aim:aimers) {
                Vec2 q=pos[4], offset{q.x-aim.at.x,q.y-aim.at.y};
                double perp=std::abs(cross(aim.aim,offset));
                double danger=std::max(0.,1.45-perp)*(aim.lv>=2?4.8:1.3);
                if (aim.projected<7) danger*=1.35;
                if (danger>0 && shot(e,aim.at,q)) score-=danger;
            }
            if (fire) {
                for (auto& f:e.fire_pools) {
                    for (int h:{2,4,8}) if (f.ttl>=h && gap(pos[h],xy(f))<f.radius+.38 && shot(e,pos[h],xy(f)))
                        score-=3.+1.9*(f.radius+.4-gap(pos[h],xy(f)));
                }
                for (auto& f:e.molotovs) if (f.total_ticks-f.elapsed<=14 && gap(pos[8],{f.tx,f.ty})<3.15 &&
                       shot(e,pos[8],{f.tx,f.ty})) score-=9;
            }
            if (t.pid>=0 && t.d<15.6 && p.carrying_battery<0 && !urgent_battery) {
                const auto& foe=e.players[t.pid];
                Vec2 towards=dir(me,xy(foe));
                if (foe.carrying_battery<0 && t.d<5 && foe.bow_charge && j.task!=Task::Fetch)
                    score-=1.7*dot(towards,displacement);
                if (!t.clear && shot(e,pos[4],xy(foe))) score+=charge?6.:3.;
                if (t.clear && p.bow_charge>=20 && !shot(e,pos[4],xy(foe))) score-=4.;
                if (aimers.size() && !idle && t.d<12) {
                    double side=((e.tick/16+p.id)%2?1.:-1.);
                    score+=.6*side*cross(towards,displacement);
                }
            }
            if (k==-2) score+=.2;
            if (score>top) { top=score; winner={v,bool(dd)}; }
        }
    }
    return winner;
}

inline bool throw_fire(const Engine& e,const Player& p,const Memory& m,const Target& target,Action& a) {
    if (p.molotov_ammo==0 || p.fire_cd>1 || p.dash_ticks_left || p.carrying_battery>=0 || p.pull_ticks>0) return false;
    double high=p.bow_charge>=20 && target.clear?4.5:1.65;
    bool use=false;
    for (const auto& f:e.players) {
        if (f.team==p.team || !f.alive || !e.can_team_see_player(p.team,f.id) || gap(xy(p),xy(f))>12) continue;
        int flight=std::max(8,int(std::ceil(gap(xy(p),xy(f))/.75)));
        Vec2 goal=future(e,m.track[f.id],std::min(17,flight+3));
        if (gap(xy(p),goal)>10.36) goal=add(xy(p),dir(xy(p),goal),10.36);
        if (e.map.is_blocked(int(goal.x),int(goal.y)) || gap(xy(p),goal)<3.8) continue;
        bool safe=true;
        for (const auto& mate:e.players) if (mate.team==p.team && mate.alive) {
            Vec2 next=future(e,m.track[mate.id],std::min(16,flight+3));
            if ((gap(next,goal)<3.65 && shot(e,next,goal)) ||
                (gap(xy(mate),goal)<3.45 && shot(e,xy(mate),goal))) safe=false;
        }
        if (gap(xy(e.carts[p.team]),goal)<3.4 || (e.tick<160 && gap(e.map.center_battery,goal)<3.25)) safe=false;
        for (const auto& fire:e.fire_pools) if (gap(xy(fire),goal)<2.9 && fire.ttl>25) safe=false;
        for (const auto& bottle:e.molotovs) if (gap({bottle.tx,bottle.ty},goal)<3.1) safe=false;
        if (!safe) continue;
        double value=!shot(e,xy(p),xy(f))?.85:0.;
        for (const auto& foe:e.players) if (foe.team!=p.team && foe.alive && e.can_team_see_player(p.team,foe.id)) {
            Vec2 next=future(e,m.track[foe.id],flight);
            if (gap(next,goal)<2.85 && shot(e,goal,next))
                value+=1.+(foe.carrying_battery>=0?.85:0)+(foe.bow_charge?.45:0)+(foe.hp<35?.7:0);
        }
        for (const auto& c:e.chargers) if (c.battery_id>=0 && c.last_team!=p.team && gap(xy(c),goal)<2.7) value+=.75;
        if (value>high) { high=value; use=true; a.molotov_tx=goal.x; a.molotov_ty=goal.y; }
    }
    return use;
}

inline bool aim_shot(const Engine& e,const Player& p,const Memory& m,const Target& t,
                     const Motion& mv,int lv,Action& a) {
    const Track& tr=m.track[t.pid];
    Vec2 origin=xy(p);
    double step=mv.dash?.7:.21*(p.bow_charge?.55:1.);
    e.move_with_slide(origin.x,origin.y,mv.v.x*step,mv.v.y*step,e.rules.player_radius);
    const double speed=lv==3?1.5:lv==2?1.15:.9;
    const double range=lv==3?15.:lv==2?11.5:8.;
    double ticks=std::max(1.,(gap(origin,tr.p)-.55)/speed);
    Vec2 target=future(e,tr,ticks);
    ticks=std::max(1.,(gap(origin,target)-.55)/speed);
    target=future(e,tr,ticks);
    if (!shot(e,origin,target)) target=tr.p;
    Vec2 aim=dir(origin,target); a.aim_x=aim.x; a.aim_y=aim.y;
    return gap(origin,target)<range+.13 && shot(e,origin,target);
}

// @escort-signal {"word":0,"text":"暂无认领或集火目标。"}
// @escort-signal {"mask":128,"word":128,"text":"我已准备同拍接中央电池。"}
// @escort-signal {"mask":15,"word":1,"text":"优先集火全局 0 号弓手。"}
// @escort-signal {"mask":15,"word":2,"text":"优先集火全局 1 号弓手。"}
// @escort-signal {"mask":15,"word":3,"text":"优先集火全局 2 号弓手。"}
// @escort-signal {"mask":15,"word":4,"text":"优先集火全局 3 号弓手。"}
// @escort-signal {"mask":15,"word":5,"text":"优先集火全局 4 号弓手。"}
// @escort-signal {"mask":15,"word":6,"text":"优先集火全局 5 号弓手。"}
// @escort-signal {"mask":15,"word":7,"text":"优先集火全局 6 号弓手。"}
// @escort-signal {"mask":15,"word":8,"text":"优先集火全局 7 号弓手。"}
// @escort-signal {"mask":15,"word":9,"text":"优先集火全局 8 号弓手。"}
// @escort-signal {"mask":15,"word":10,"text":"优先集火全局 9 号弓手。"}
// @escort-signal {"mask":15,"word":11,"text":"优先集火全局 10 号弓手。"}
// @escort-signal {"mask":15,"word":12,"text":"优先集火全局 11 号弓手。"}
// @escort-signal {"mask":112,"word":16,"text":"我去处理 0 号电池。"}
// @escort-signal {"mask":112,"word":32,"text":"我去处理 1 号电池。"}
// @escort-signal {"mask":112,"word":48,"text":"我去处理 2 号电池。"}
// @escort-signal {"mask":112,"word":64,"text":"我去处理中央 3 号电池。"}
inline Action decide_self(const Engine& e,const NavGrid& nav,int pid,TeamBoard& board) {
    const Player& p=e.players[pid];
    static Memory mem;
    if (e.tick==0) mem=Memory{};
    observe(e,p,mem);
    Action a;
    if (!p.alive) {
        Job watch{Task::Guard,xy(e.carts[p.team])};
        drone(e,p,watch,mem,a);
        board.set(team_focus(e,p,Target{},mem)+1);
        mem.last=watch;
        return a;
    }
    Job j=objective(e,nav,p,board,mem);
    mem.last=j;
    drone(e,p,j,mem,a);
    Target t=choose_target(e,p,j);
    int focus=team_focus(e,p,t,mem);
    if (focus!=mem.focus) { mem.focus=focus; mem.focus_since=e.tick; }
    board.set(((j.battery+1)<<4)|(focus+1));
    Vec2 route=step_clear(e,nav,p,j.goal.x,j.goal.y);
    route=carrier_route(e,nav,p,j,mem,route);
    double jd=gap(xy(p),j.goal);
    bool pickup=j.task==Task::Fetch && j.battery>=0;
    bool protected_station=pickup && e.batteries[j.battery].loc==BatLoc::OnCharger &&
        e.chargers[e.batteries[j.battery].owner_id].last_team!=p.team &&
        e.chargers[e.batteries[j.battery].owner_id].protect_ticks>4;
    int lv=p.charge_level(e.rules);
    bool opening_shot=pickup && jd<2.7 && p.pull_ticks==0 && lv>=2 && t.pid>=0 && t.clear &&
        t.d<(lv==3?15.:11.5) && (lv==3 || e.players[t.pid].hp<=62) &&
        e.players[t.pid].carrying_battery<0 && e.players[t.pid].bow_charge>0;
    bool picking=pickup && !protected_station && !opening_shot && p.bat_debounce_cd<=3;
    if (picking && jd<2.7) a.pick_battery=j.battery;
    if (a.pick_battery<0 && p.carrying_battery<0 && e.tick<250 && e.batteries[3].loc==BatLoc::Carried) {
        const auto& runner=e.players[e.batteries[3].owner_id];
        if (runner.team==p.team && runner.id!=p.id && gap(xy(runner),xy(p))<5.4 &&
            gap(xy(p),xy(e.carts[p.team]))>3.1 && gap(xy(runner),xy(e.carts[p.team]))>4.0)
            a.pick_battery=3;  // catch a pass if it actually lands in reach this tick
    }
    if (j.task==Task::Deliver && jd<2.38) {
        const auto& c=e.carts[p.team];
        double charge=e.batteries[p.carrying_battery].charge, power=cart_charge(e,c);
        if (c.battery_id<0 && charge>0) a.put_battery=true;
        else if (power>=needed(c)) a.drop_battery=true;
        else {
            // If these two batteries suffice, finish with a single changeover.
            bool final_pair=power>0 && power+charge+.00001>=needed(c);
            if ((charge>0 && charge+.00001>=needed(c)) || (charge>power+4 && !final_pair))
                a.swap_battery=true;
        }
    }
    if (j.task==Task::Refill && jd<2.55) a.put_battery=true;
    bool interact=picking && jd<2.15;
    bool can_fight=p.carrying_battery<0 && p.pull_ticks==0 && !interact;
    const Player* foe=t.pid>=0?&e.players[t.pid]:nullptr;
    bool relevant=foe && (t.d<17.3 && (t.clear || t.d<9.5 || j.person==t.pid));
    bool ambush=e.tick<150 && j.task==Task::Support && gap(xy(p),e.map.center_battery)<10.;
    bool charging=can_fight && !p.exhausted && (relevant || ambush) &&
                  (lv>0?p.stamina>10.2:p.stamina>(relevant && t.d<8?13.:28.));
    bool boost=false;
    if (can_fight && foe && t.clear && p.dash_cd<=1 && p.fire_cd<=1) {
        if (lv==0) boost=p.stamina>=80 && t.d<14. && foe->hp>28.;
        else if (lv==1) boost=p.stamina>56 && t.d<11.6 && (foe->hp<=62 || foe->bow_charge>=24);
        else if (lv==2) boost=p.stamina>48 && t.d<15.2 && foe->hp>62;
    }
    Motion mv=move_choice(e,p,j,t,route,boost,charging,interact);
    if (a.pick_battery==3 && e.batteries[3].loc==BatLoc::Carried && e.tick<250) {
        const auto& runner=e.players[e.batteries[3].owner_id];
        double d=gap(xy(runner),xy(p));
        if (runner.team==p.team && runner.bat_debounce_cd<=4 && d>2.6 && d<4.35 &&
            gap(xy(p),xy(e.carts[p.team]))+1.7<gap(xy(runner),xy(e.carts[p.team])) && incoming(e,p).empty()) {
            // Leave our centre predictable for the runner's same-tick throw.
            // A ground pickup is unavailable during every movement tick of a dash.
            bool burning=false;
            for (const auto& fire:e.fire_pools) if (gap(xy(fire),xy(p))<3.1 && shot(e,xy(fire),xy(p))) burning=true;
            if (!burning && mv.dash) mv={route,false};
        }
    }
    if (p.carrying_battery>=0 && p.bat_debounce_cd<=1 && jd>4.5 && !a.put_battery && !a.swap_battery) {
        // Pass a threatened battery only when the projected landing spot is clear
        // and a free teammate really can reach it ahead of the opposition.
        bool threatened=false;
        for (const auto& f:e.players) if (f.team!=p.team && f.alive && e.can_team_see_player(p.team,f.id) &&
              f.bow_charge>=24 && gap(xy(f),xy(p))<13 && shot(e,xy(f),xy(p)) &&
              dot({f.aim_x,f.aim_y},dir(xy(f),xy(p)))>.94) threatened=true;
        if (threatened) {
            double best=1.5;
            for (const auto& mate:e.players) if (mate.team==p.team && p.id!=mate.id && mate.alive &&
                 mate.carrying_battery<0 && mate.bat_debounce_cd<=4 && gap(xy(mate),xy(p))<6.2) {
                Vec2 v=dir(xy(p),future(e,mem.track[mate.id],3)), landing=xy(p);
                for (int step=1;step<=14;++step) {
                    Vec2 q=add(xy(p),v,step*.25);
                    if (e.circle_hits_wall(q.x,q.y,.28)) break;
                    landing=q;
                }
                double ally=gap(xy(mate),landing);
                if (ally>2.5 || gap(landing,xy(p))<1.6) continue;
                double enemy=10;
                for (const auto& f:e.players) if (f.team!=p.team && f.alive && e.can_team_see_player(p.team,f.id))
                    enemy=std::min(enemy,gap(xy(f),landing));
                double score=enemy-2*ally+.45*(jd-gap(landing,j.goal));
                if (score>best) {
                    best=score; a.throw_battery=true; a.aim_x=v.x; a.aim_y=v.y;
                    mem.passed=p.carrying_battery; mem.pass_tick=e.tick;
                }
            }
        }
        if (a.throw_battery) {
            a.move_x=mv.v.x; a.move_y=mv.v.y; return a;
        }
    }
    a.move_x=mv.v.x; a.move_y=mv.v.y; a.dash=mv.dash;
    a.aim_x=mv.v.x; a.aim_y=mv.v.y; a.charge=charging;
    if (can_fight && foe) {
        int effective=lv>0 && mv.dash?std::min(3,lv+1):std::max(1,lv);
        bool has_shot=aim_shot(e,p,mem,t,mv,effective,a);
        double dmg=effective==3?105.:effective==2?62.:28.;
        bool fire=lv>0 && has_shot && (foe->hp<=dmg || foe->pull_ticks>0 || opening_shot ||
                     (effective==2 && (p.stamina<30 || (foe->bow_charge>=24 && t.d<7.5))) ||
                     (effective==1 && t.d<5.4 && p.stamina<44) || p.stamina<10);
        if (fire) a.charge=false;
        else if (!mv.dash && throw_fire(e,p,mem,t,a)) { a.throw_molotov=true; a.charge=false; }
        else if (!charging && lv>0 && !has_shot) a.cancel_charge=true;
        if (!a.charge && !fire && !a.throw_molotov && lv==0 && p.melee_cd<=1 &&
            t.d<1.46 && (foe->hp<=20 || foe->pull_ticks>0) && !mv.dash) a.melee=true;
    } else if (lv>0 && !charging && !interact) a.cancel_charge=true;
    if (a.pick_battery==3 && p.carrying_battery<0 && e.batteries[3].loc==BatLoc::Carried &&
        e.players[e.batteries[3].owner_id].team==p.team && p.bat_debounce_cd==0 &&
        !a.dash && p.dash_ticks_left==0 && p.stun_ticks<=1 && !a.melee && p.melee_windup_left==0)
        board.set(board.mine() | 128u);
    return a;
}
} // namespace contestant
