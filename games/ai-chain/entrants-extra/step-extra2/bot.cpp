#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>
#include "engine.hpp"
using namespace chain;

static Vec2 operator*(double s, Vec2 v){return v*s;}
struct Obs {
    int seat=0, tick=0; double radius=14;
    std::vector<Platform> platforms,pits;
    std::vector<Pillar> pillars; std::vector<Wall> walls;
    std::vector<PlayerState> players;
};
static Obs parse_obs(const chain_json::Value& o){
    Obs v; v.seat=o.get_int("seat",0); v.tick=o.get_int("tick",0); v.radius=o.get_number("arena_radius",14);
    auto plats=[&](const char* key,std::vector<Platform>& out){if(auto*a=o.find(key);a&&a->is_array())for(auto&q:a->arr_val){if(!q.is_object())continue;Platform p;p.kind=q.get_string("kind","circle");p.role=q.get_string("role","island");p.x=q.get_number("x");p.y=q.get_number("y");p.r=q.get_number("r");p.hx=q.get_number("hx");p.hy=q.get_number("hy");Vec2 u=normalize({q.get_number("ux",1),q.get_number("uy",0)});p.ux=u.x;p.uy=u.y;out.push_back(p);}};
    plats("platforms",v.platforms);plats("pits",v.pits);
    if(auto*a=o.find("pillars");a&&a->is_array())for(auto&q:a->arr_val)if(q.is_object())v.pillars.push_back({q.get_number("x"),q.get_number("y"),q.get_number("r",1)});
    if(auto*a=o.find("walls");a&&a->is_array())for(auto&q:a->arr_val)if(q.is_object())v.walls.push_back({q.get_number("x1"),q.get_number("y1"),q.get_number("x2"),q.get_number("y2"),q.get_number("r",.8)});
    if(auto*a=o.find("players");a&&a->is_array())for(auto&q:a->arr_val){if(!q.is_object())continue;PlayerState p;p.seat=q.get_int("seat");p.team=q.get_int("team");p.alive=q.get_bool("alive",true);p.pos={q.get_number("x"),q.get_number("y")};p.vel={q.get_number("vx"),q.get_number("vy")};p.hp=q.get_number("hp",100);p.stamina=q.get_number("stamina",100);p.stance=q.get_number("stance",.5);p.slipping=q.get_bool("slipping",false);v.players.push_back(p);}
    if(auto*a=o.find("balls");a&&a->is_array())for(auto&q:a->arr_val){if(!q.is_object())continue;int s=q.get_int("owner_seat",-1);for(auto&p:v.players)if(p.seat==s){p.ball_pos={q.get_number("x"),q.get_number("y")};p.ball_vel={q.get_number("vx"),q.get_number("vy")};p.ball_z=q.get_number("z",.65);p.ball_vz=q.get_number("vz");p.embed_state=q.get_string("embed","air");p.extract_progress=q.get_number("extract");if(auto*w=q.find("wrap");w&&w->is_array())for(auto&z:w->arr_val)if(z.is_array()&&z.arr_val.size()>=2)p.chain_wrap.push_back({z.arr_val[0].num_val,z.arr_val[1].num_val});break;}}
    return v;
}
static double pit_dist(const Obs&v,const Vec2&p){double d=1e9;for(auto&h:v.pits)d=std::min(d,-platform_signed_dist(h,p));return d;}
static double obstacle_dist(const Obs&v,const Vec2&p){double d=1e9;for(auto&o:v.pillars)d=std::min(d,length(p-Vec2{o.x,o.y})-o.r);for(auto&w:v.walls)d=std::min(d,length(p-closest_on_segment(p,{w.x1,w.y1},{w.x2,w.y2}))-w.r);return d;}
static double ground_margin(const Obs&v,const Vec2&p){
    double m=v.radius-length(p), pd=pit_dist(v,p);
    if(v.platforms.empty())return std::min(m,pd);
    double isl=-1e9,br=-1e9;
    for(auto&p0:v.platforms){double d=platform_signed_dist(p0,p);if(p0.role=="bridge")br=std::max(br,d);else isl=std::max(isl,d);}
    return std::min(m,std::max(br,std::min(isl,pd)));
}
static bool ground(const Obs&v,const Vec2&p){return ground_margin(v,p)>=0;}

struct Navigator{
    struct Node{Vec2 p;double c;int parent;bool open;};
    std::vector<Node> nodes; std::vector<int> path; int lastTick=-999; double cs=.45; Vec2 goal, cachedGoal; bool valid=false;
    void build(const Obs&v,Vec2 g){
        (void)g;
        double R=std::max(17.0,v.radius+3.0); int n=(int)std::ceil(2*R/cs);
        nodes.clear();nodes.reserve((n+1)*(n+1));
        for(int iy=0;iy<=n;++iy)for(int ix=0;ix<=n;++ix){Vec2 p{-R+ix*cs,-R+iy*cs};double gm=ground_margin(v,p),od=obstacle_dist(v,p);double rr=length(p);double walk=std::min(gm-.84,od-.84);double cost=1+3.0/(1.0+std::max(0.0,std::min(gm,od)))+2.0*std::max(0.0,rr-(v.radius-1.5))/2.0;nodes.push_back({p,cost,-1,walk>=0});}
    }
    int nearest(const Obs&v,Vec2 p,bool walk){(void)v;int bi=-1;double bd=1e9;for(int i=0;i<(int)nodes.size();++i){if(walk&&!nodes[i].open)continue;double d=len2(nodes[i].p-p);if(d<bd){bd=d;bi=i;}}return bi;}
    Vec2 direction(const Obs&v,Vec2 g,int tick){
        if(tick-lastTick<5&&len2(g-cachedGoal)<1.0&&!path.empty()){
            Vec2 p=v.players[v.seat].pos;int pick=path.back();for(int k=0;k<(int)path.size();++k){if(length(nodes[path[k]].p-p)>0.55){pick=path[k];break;}pick=path[k];}
            return normalize(nodes[pick].p-p,{0,0});
        }
        lastTick=tick;cachedGoal=g;valid=false;
        build(v,g);
        int gi=nearest(v,g,true);if(gi<0)return normalize(-v.players[v.seat].pos,{1,0});
        int start=nearest(v,v.players[v.seat].pos,false);int end=nearest(v,g,true);if(start<0||end<0)return normalize(g-v.players[v.seat].pos);
        int n=(int)nodes.size();std::vector<double>f(n,1e30);std::vector<int>par(n,-1);std::vector<char>closed(n,0);auto idx=[&](int x,int y){return y*((int)std::ceil(2*std::max(17.0,v.radius+3.0)/cs)+1)+x;};
        f[start]=0;int W=(int)std::ceil(2*std::max(17.0,v.radius+3.0)/cs)+1;
        for(int it=0;it<9000;++it){int cur=-1;double bf=1e30;for(int i=0;i<n;++i)if(!closed[i]&&f[i]<bf){bf=f[i];cur=i;}if(cur<0)break;if(cur==end)break;closed[cur]=1;int x=cur%W,y=cur/W;for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){if(!dx&&!dy)continue;int xx=x+dx,yy=y+dy;if(xx<0||yy<0||xx>=W||yy>=W)continue;int j=idx(xx,yy);if(closed[j]||!nodes[j].open)continue;if(dx&&dy&&(!nodes[idx(x+dx,y)].open||!nodes[idx(x,y+dy)].open))continue;double nf=f[cur]+nodes[j].c*((dx&&dy)?1.4142:1.0);if(nf<f[j]){f[j]=nf;par[j]=cur;}}}
        if(par[end]<0&&start!=end){
            Vec2 bp;double bs=1e100;bool has=false;
            for(const auto&pf:v.platforms)if(pf.role=="bridge"){Vec2 c{pf.x,pf.y};double s=length(c-v.players[v.seat].pos)+.30*length(c);if(s<bs){bs=s;bp=c;has=true;}}
            if(has){if(length(bp-v.players[v.seat].pos)<1.1)bp=v.players[v.seat].pos+normalize(g-v.players[v.seat].pos)*1.5;valid=true;return normalize(bp-v.players[v.seat].pos,{0,0});}
            return normalize(g-v.players[v.seat].pos);
        }
        std::vector<int> rev;int q=end;while(q>=0&&rev.size()<500){rev.push_back(q);if(q==start)break;q=par[q];}path.clear();for(auto it=rev.rbegin();it!=rev.rend();++it)path.push_back(*it);
        if(path.empty())return {0,0};
        valid=true;
        Vec2 p=v.players[v.seat].pos;int pick=path.back();for(int k=0;k<(int)path.size();++k){if(length(nodes[path[k]].p-p)>0.55){pick=path[k];break;}pick=path[k];}
        return normalize(nodes[pick].p-p,{0,0});
    }
};

static Vec2 safe_dir(const Obs&v,const PlayerState&me,Vec2 want){
    auto ok=[&](Vec2 d){for(double t:{.12,.25,.4}){Vec2 p=me.pos+me.vel*t+d*(2.8*t);if(ground_margin(v,p)<.40)return false;if(obstacle_dist(v,p)<.9)return false;}return true;};
    if(ok(want))return want;
    double bs=-1e30;Vec2 best={0,0};
    for(int i=0;i<24;++i){double a=i*6.28318530718/24;Vec2 d{std::cos(a),std::sin(a)};if(!ok(d))continue;double s=dot(d,want)+.12*ground_margin(v,me.pos+d*1.5)-.08*length(me.pos+d);if(s>bs){bs=s;best=d;}}
    if(len2(best)>1e-12)return best;
    // No direction satisfies the strict lookahead at a wall/circle corner. Move along the
    // safest arc instead of freezing on the death boundary.
    bs=-1e30;
    for(int i=0;i<32;++i){double a=i*6.283185307179586/32;Vec2 d{std::cos(a),std::sin(a)};double mg=1e9,od=1e9;for(double t:{.12,.25,.4,.65,.9}){Vec2 p=me.pos+me.vel*t+d*(2.8*t);mg=std::min(mg,ground_margin(v,p));od=std::min(od,obstacle_dist(v,p));}double s=mg*5.0+od*4.0+dot(d,want)*.25+dot(d,normalize(-me.pos))*2.0;if(s>bs){bs=s;best=d;}}
    return best;
}

static Vec2 escape_dir(const Obs&v,const PlayerState&me,Vec2 center,Vec2 want){
    Vec2 best=normalize(center,{1,0});double bs=-1e100;
    for(int i=0;i<64;++i){double a=i*6.283185307179586/64;Vec2 d{std::cos(a),std::sin(a)};double mg=1e9,od=1e9;for(double t:{.12,.25,.4,.6,.8,1.0}){Vec2 p=me.pos+me.vel*t+d*2.6*t;mg=std::min(mg,ground_margin(v,p));od=std::min(od,obstacle_dist(v,p));}double s=mg*6.0+od*2.0+dot(d,normalize(want))*4.0+dot(d,normalize(center))*1.5-.05*length(me.pos+d);if(s>bs){bs=s;best=d;}}
    return best;
}

static Vec2 dir_for(const PlayerState&me,const PlayerState*foe);

static Engine make_engine(const Obs&v,const Rules&r){
    Engine e;e.rules=r;e.tick=v.tick;e.arena_radius=v.radius;e.pillars=v.pillars;e.walls=v.walls;e.platforms=v.platforms;e.pits=v.pits;e.players=v.players;
    e.hit_cooldowns.assign(v.players.size(),std::vector<int>(v.players.size(),0));e.last_events.clear();return e;
}
static std::vector<Action> idle_actions(const Obs&v,const Action&self){std::vector<Action> aa(v.players.size());for(auto&p:v.players)if(p.seat==v.seat){for(auto&a:aa)a.stance=p.stance;}int k=0;for(auto&p:v.players){if(p.seat==v.seat)aa[k]=self;else{double l=length(p.vel);if(l>1e-6){aa[k].move_x=p.vel.x/l;aa[k].move_y=p.vel.y/l;}aa[k].stance=p.stance;}++k;}return aa;}
static Action plan_attack(const Obs&v,const Rules&r,const PlayerState&me,const Action&base,int tick){
    (void)tick;Engine initial=make_engine(v,r);int si=-1;for(int i=0;i<(int)v.players.size();++i)if(v.players[i].seat==v.seat)si=i;
    if(si<0)return base;
    double best=-1e100;Action bestA=base;int nd=14;
    for(int k=-1;k<nd;++k){Action a=base;a.whip_power=(k<0?0:.72);if(k>=0){double ang=6.283185307179586*k/nd;a.whip_x=std::cos(ang);a.whip_y=std::sin(ang);}
        Engine e=initial;auto acts=idle_actions(v,a);double minHp=me.hp,minMargin=ground_margin(v,me.pos),damage=0,kills=0,embedTicks=0;
        for(int h=0;h<9&&!e.finished;++h){
            e.step(acts);
            if(e.players[si].embed_state!="air")++embedTicks;
            minMargin=std::min(minMargin,ground_margin(v,e.players[si].pos));
            minHp=std::min(minHp,e.players[si].hp);
            for(int j=0;j<(int)e.players.size();++j)if(j!=si){
                damage+=std::max(0.0,v.players[j].hp-e.players[j].hp);
                if(!v.players[j].alive&&!e.players[j].alive)kills+=100;
            }
        }
        double sc=damage*3.5+kills-(me.hp-minHp)*6.0+std::min(8.0,minMargin)*1.8-embedTicks*7.0;
        if(e.players[si].embed_state!="air")sc-=12.0;
        if(!e.players[si].alive)sc-=600;
        sc-=.35*length(e.players[si].ball_pos-e.players[si].pos);
        if(sc>best){best=sc;bestA=a;}
    }
    return bestA;
}
static Action plan_dodge(const Obs&v,const Rules&r,const PlayerState&me,const Action&base,int tick){
    (void)tick;Engine initial=make_engine(v,r);int si=-1;for(int i=0;i<(int)v.players.size();++i)if(v.players[i].seat==v.seat)si=i;
    if(si<0)return base;
    double best=-1e100;Action bestA=base;int nd=12;
    std::vector<Action> candidates;candidates.push_back(base);
    for(int k=0;k<nd;++k){Action a=base;a.whip_power=0;double ang=6.283185307179586*k/nd;a.move_x=std::cos(ang);a.move_y=std::sin(ang);candidates.push_back(a);}
    if(me.embed_state=="air"&&me.stamina>16){
        for(const auto&e:v.players)if(e.seat!=v.seat&&e.alive&&e.ball_z>-.3&&length(e.ball_vel)<12&&length(e.ball_pos-me.ball_pos)<5.0){
            Vec2 aim=e.ball_pos+e.ball_vel*.10-me.ball_pos;
            for(int k=0;k<8;++k){Action a=base;double ang=6.283185307179586*k/8;Vec2 w=normalize(aim,{std::cos(ang),std::sin(ang)});a.whip_x=w.x;a.whip_y=w.y;a.whip_power=.52;candidates.push_back(a);}
            break;
        }
    }
    for(const auto&a:candidates){
        Engine e=initial;auto acts=idle_actions(v,a);double minHp=me.hp,minMargin=ground_margin(v,me.pos),minSep=20;
        for(int h=0;h<7&&!e.finished;++h){
            e.step(acts);
            minMargin=std::min(minMargin,ground_margin(v,e.players[si].pos));
            minHp=std::min(minHp,e.players[si].hp);
            for(int j=0;j<(int)e.players.size();++j)if(j!=si&&e.players[j].alive)
                minSep=std::min(minSep,length(e.players[j].ball_pos-e.players[si].pos)-1.62);
        }
        double sc=-(me.hp-minHp)*12.0+std::min(8.0,minMargin)*4.0+std::min(2.0,minSep)*.8;
        sc+=std::min(4.0,ground_margin(v,e.players[si].ball_pos))*.8-std::max(0.0,-e.players[si].ball_z)*2.0;
        if(!e.players[si].alive)sc-=1000;
        if(sc>best){best=sc;bestA=a;}
    }
    return bestA;
}

static Action decide(const Obs&v,const Rules&r,const PlayerState&me,const std::vector<PlayerState>&foes,Navigator&nav){
    Action a; a.stance=1.0;
    Vec2 center=-me.pos;double rad=length(me.pos);double margin=ground_margin(v,me.pos);
    // Incoming hammer prediction, including all live opponents' current ball velocity.
    double threat=999;Vec2 incoming;Vec2 intercept;
    for(auto&e:foes){Vec2 q=e.ball_pos-me.pos;Vec2 rv=e.ball_vel-me.vel;double aa=len2(rv);double t=aa>1e-6?clamp_val(-dot(q,rv)/aa,0,.65):9;double d=length(q+rv*t);if(d<2.5&&t<threat){threat=t;incoming=normalize(rv,{1,0});intercept=e.ball_pos+e.ball_vel*t;}}
    double earlyThreat=.42;
    // The weight of a sunken ball is the dominant self-elimination source.
    bool voidball=(!ground(v,me.ball_pos)&&me.ball_z<.30)||me.ball_z<-.15;
    bool ball_escape=me.embed_state=="air"&&length(me.ball_pos-me.pos)>4.5&&
        (!ground(v,me.ball_pos+me.ball_vel*.32)||dot(me.ball_pos-me.pos,me.ball_vel)>15);
    bool ball_incoming_void=me.embed_state=="air"&&length(me.ball_vel)>6&&me.ball_z<1.15&&
        !ground(v,me.ball_pos+me.ball_vel*.38);
    bool chain_risk=me.embed_state=="air"&&length(me.ball_pos-me.pos)>5.4&&length(me.ball_vel)>6&&
        (dot(me.ball_pos-me.pos,me.ball_vel)>8||ground_margin(v,me.ball_pos)<1.0);
    if(me.embed_state!="air"){
        a.stance=1;
        bool has_bridge=false;for(const auto&pf:v.platforms)if(pf.role=="bridge"){has_bridge=true;break;}
        bool postpone=(threat<.60&&length(intercept-me.pos)<3.5)||
            (me.embed_state=="ground"&&v.tick<(has_bridge?55:40))||
            (me.embed_state=="ground"&&v.tick<120&&margin<2.5);
        if(postpone){
            a.reel_power=0;
            Vec2 want=nav.direction(v,center,v.tick);
            Vec2 mv=nav.valid?want:escape_dir(v,me,center,want);a.move_x=mv.x;a.move_y=mv.y;
            if(margin<1.5){a.move_x=escape_dir(v,me,center,center).x;a.move_y=escape_dir(v,me,center,center).y;return a;}
            if(threat<.80&&length(intercept-me.pos)<3.5)return plan_dodge(v,r,me,a,v.tick);
            return a;
        }
        a.reel_power=1;
        Vec2 bestMove=normalize(center);double bestScore=-1e99;
        for(int k=0;k<16;++k){double ang=6.283185307179586*k/16;Vec2 d{std::cos(ang),std::sin(ang)};Vec2 p=me.pos+d*.9;double sc=std::min(ground_margin(v,p),obstacle_dist(v,p))*2.0+dot(d,normalize(center))*.5;if(sc>bestScore){bestScore=sc;bestMove=d;}}
        Vec2 mv=safe_dir(v,me,bestMove);a.move_x=mv.x;a.move_y=mv.y;
        return a;
    }
    if(voidball||ball_escape||ball_incoming_void||chain_risk){
        Vec2 away=normalize(me.pos-me.ball_pos,center);
        Vec2 inward=normalize(center);
        Vec2 want=(dot(away,inward)<.25)?away:normalize(away*.7+inward*.8,away);
        bool prefer_center=dot(away,inward)<.25;
        bool on_bridge=false;for(const auto&pf:v.platforms)if(pf.role=="bridge"&&point_on_platform(me.pos,pf)){on_bridge=true;break;}
        if(on_bridge||(!prefer_center&&(margin<2.0||rad>v.radius-1.4)))want=nav.direction(v,center,v.tick);
        Vec2 mv=(prefer_center||margin<2.0||rad>v.radius-1.4)?(nav.valid?want:escape_dir(v,me,center,want)):safe_dir(v,me,want);a.move_x=mv.x;a.move_y=mv.y;a.stance=1;
        double hang=clamp_val((-me.ball_z-.1)/1.2,0,1);
        bool receding=dot(me.ball_pos-me.pos,me.ball_vel)>2.0;
        a.reel_power=receding?0.0:(me.ball_z>.55?.12:clamp_val(.40-.15*hang,.25,.40));
        if(threat<.20&&length(intercept-me.pos)<3.0)return plan_dodge(v,r,me,a,v.tick);
        return a;
    }
    double speed=length(me.vel);
    bool urgent=margin<1.8||rad>v.radius-1.25||speed>5.0||(threat>=0&&threat<earlyThreat&&length(intercept-me.pos)<2.8)||(threat>=0&&threat<.22&&length(intercept-me.pos)<3.5);

    if(urgent){
        if(margin<1.2){
            Vec2 safe=escape_dir(v,me,center,center);a.move_x=safe.x;a.move_y=safe.y;return a;
        }
        Vec2 want=normalize(center*.9-me.vel*.45,normalize(center));
        if(threat>=0&&threat<.42&&length(incoming)>1e-6){
            Vec2 side{-incoming.y,incoming.x};
            if(ground_margin(v,me.pos+side*1.4)<ground_margin(v,me.pos-side*1.4))side=-side;
            want=normalize(side*.9+normalize(center)*.35,side);
        }
        if(voidball){want=normalize(me.pos-me.ball_pos,center);a.reel_power=.34;}
        else if(threat>=999)want=nav.direction(v,center,v.tick);
        Vec2 mv=(threat>=999&&(margin<1.8||rad>v.radius-1.25))?(nav.valid?want:escape_dir(v,me,center,want)):safe_dir(v,me,want);a.move_x=mv.x;a.move_y=mv.y;a.stance=1;
        if(threat>=0&&threat<.50&&me.embed_state=="air")return plan_dodge(v,r,me,a,v.tick);
        return a;
    }
    const PlayerState* foe=nullptr;double fd=1e9;
    for(auto&e:foes){double d=length(e.pos-me.pos);if(d<fd){fd=d;foe=&e;}}
    // Fight only on substantial ground. Otherwise use the connected-ground navigator toward the middle.
    bool fight=foe&&fd<8.0&&margin>2.0&&obstacle_dist(v,me.pos)>1.3;
    Vec2 goal=normalize(center);
    double targetR=std::max(.25,v.radius-1.6);
    if(rad>targetR||v.tick>140)goal=center;
    if(v.tick>140&&v.radius<6.0&&foe){
        double orbit=std::max(.15,v.radius*.43);
        Vec2 away=normalize(me.pos-foe->pos,center);
        goal=away*orbit;
    }
    if(fight){
        Vec2 to=foe->pos-me.pos;Vec2 dir=normalize(to);
        // Keep a useful hammer distance and circle rather than crowd the enemy's swing.
        double desired=(v.tick>140?3.0:4.4);
        Vec2 tangent=normalize({-dir.y,dir.x},{1,0});
        if(dot(tangent,center)>0)tangent=-tangent;
        Vec2 go=dir*(fd-desired)*.55+tangent*.42;
        // If the opponent is near a hole or edge, close in to finish.
        if(ground_margin(v,foe->pos)<1.4||length(foe->pos)>v.radius-1.5)go=dir;
        // Do not pursue across disconnected islands.
        Vec2 mid=me.pos+normalize(go)*1.3;
        if(ground_margin(v,mid)>.45&&obstacle_dist(v,mid)>.95)goal=normalize(go);else goal=normalize(center);
    }
    Vec2 mv;
    Vec2 nd=nav.direction(v,goal,v.tick);
    mv=nav.valid?nd:safe_dir(v,me,nd);
    if(fd<2.2){Vec2 push=normalize(me.pos-foe->pos,{1,0});mv=safe_dir(v,me,normalize(mv*.35+push*.8,push));}
    if(speed>3.8)mv=safe_dir(v,me,normalize(mv-speed*0*normalize(me.vel)-me.vel*.35,mv));
    a.move_x=mv.x;a.move_y=mv.y;
    // Maintain a high, useful stance; heavy stance prevents almost all self-induced slips.
    a.stance=1;
    if(foe&&fd<8.5&&length(foe->pos-me.ball_pos)<7.2&&me.stamina>24&&margin>1.8){
        Vec2 rel=me.ball_pos-me.pos;double bd=length(rel);
        // Intercept solution: iterate time of flight with current horizontal ball speed.
        Vec2 aim=foe->pos+foe->vel*.18-me.ball_pos;
        double bs=length(me.ball_vel),t=length(aim)/std::max(12.0,bs+12.0);
        for(int k=0;k<3;++k)t=length(foe->pos+foe->vel*t-me.ball_pos)/std::max(12.0,bs+12.0);
        aim=foe->pos+foe->vel*t-me.ball_pos-me.ball_vel*(.18+.12*t);
        Vec2 w=normalize(aim,normalize(rel));
        bool unsafe=ground_margin(v,me.ball_pos+w*2.8)<.1&&me.ball_z<.4;
        // Keep hammer on the near side of us, rather than whipping it into a gap behind us.
        bool badside=dot(w,dir_for(me,foe))<-.72&&bd>3.8;
        bool swing_escape=ground_margin(v,me.ball_pos+w*4.0)<.15&&me.ball_z<.8;
        if(!unsafe&&!badside&&!swing_escape&&margin>2.3&&me.ball_z>-.25){
            a.whip_x=w.x;a.whip_y=w.y;a.whip_power=.72;
            // Counter recoil while maintaining our position.
            Vec2 counter=safe_dir(v,me,normalize(mv-w*.22,mv));a.move_x=counter.x;a.move_y=counter.y;
        }
    }
    double bd=length(me.ball_pos-me.pos);
    if(a.whip_power==0&&bd>5.2&&length(me.ball_vel)<6&&me.stamina>22&&!me.slipping&&margin>3.0){
        Vec2 toward=normalize(me.ball_pos-me.pos,{1,0});
        if(dot(toward,center)>-.25&&ground_margin(v,me.pos+toward*1.3)>.9&&obstacle_dist(v,me.pos+toward*1.3)>.95){a.reel_power=.40;a.stance=1;}
    }
    if(a.whip_power==0&&a.reel_power==0&&me.ball_z<.18&&me.ball_vz<1.0&&me.stamina>20&&bd>1.7){
        Vec2 rel=me.ball_pos-me.pos;Vec2 tang=normalize({-rel.y,rel.x},{1,0});
        if(ground_margin(v,me.ball_pos+tang*1.8)>.2){a.whip_x=tang.x;a.whip_y=tang.y;a.whip_power=.45;a.stance=1;}
    }
    if(margin<2.2)a.stance=1;
    if(foe&&fd<8.5&&length(foe->pos-me.ball_pos)<7.2&&margin>2.0&&a.whip_power>0)return plan_attack(v,r,me,a,v.tick);
    return a;
}
// helper kept separate to make the main policy easy to audit
static Vec2 dir_for(const PlayerState&me,const PlayerState*foe){return normalize(foe->pos-me.pos,{1,0});}

int main(){std::ios::sync_with_stdio(false);std::cin.tie(nullptr);Rules rules;Navigator nav;std::string line;
while(std::getline(std::cin,line)){if(line.empty())continue;auto msg=chain_json::parse(line);std::string t=msg.get_string("t");if(t=="init"){if(auto*r=msg.find("rules");r&&r->is_object())rules=Rules::from_json(*r);chain_json::Value::Object o;o["t"]=chain_json::Value::make_string("ready");o["proto"]=chain_json::Value::make_string("aae-step-1");std::cout<<chain_json::dump(chain_json::Value::make_object(std::move(o)))<<'\n'<<std::flush;}
else if(t=="obs"){int64_t turn=msg.get_int("turn");Action act;if(auto*o=msg.find("obs");o&&o->is_object()){Obs v=parse_obs(*o);const PlayerState*me=nullptr;for(auto&p:v.players)if(p.seat==v.seat){me=&p;break;}if(me&&me->alive){std::vector<PlayerState> fs;for(auto&p:v.players)if(p.seat!=v.seat&&p.team!=me->team&&p.alive)fs.push_back(p);act=decide(v,rules,*me,fs,nav);}}
chain_json::Value::Object o;o["t"]=chain_json::Value::make_string("act");o["proto"]=chain_json::Value::make_string("aae-step-1");o["turn"]=chain_json::Value::make_int(turn);o["act"]=act.to_json();std::cout<<chain_json::dump(chain_json::Value::make_object(std::move(o)))<<'\n'<<std::flush;}
else if(t=="end")break;}
return 0;}
