// AI Chain Arena: measured-physics survival / attack bot (chain-0.3).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>
#include "engine.hpp"
using namespace chain;
namespace {
struct Obs {
    int tick=0, seat=0;
    double arena_radius=14;
    std::vector<Platform> platforms,pits;
    std::vector<Pillar> pillars;
    std::vector<Wall> walls;
    std::vector<PlayerState> players;
};
Obs parse_obs(const chain_json::Value& o) {
    Obs v; v.tick=(int)o.get_int("tick",0); v.seat=(int)o.get_int("seat",0);
    v.arena_radius=o.get_number("arena_radius",14);
    auto platforms=[&](const char* key,std::vector<Platform>& out,bool pit) {
        if(const auto* a=o.find(key);a&&a->is_array()) for(const auto& p:a->arr_val) if(p.is_object()) {
            Vec2 u=normalize({p.get_number("ux",1),p.get_number("uy",0)},{1,0});
            out.push_back({p.get_string("kind","circle"),pit?"pit":p.get_string("role","island"),
                p.get_number("x"),p.get_number("y"),p.get_number("r"),p.get_number("hx"),p.get_number("hy"),u.x,u.y});
        }
    };
    platforms("platforms",v.platforms,false); platforms("pits",v.pits,true);
    if(const auto* a=o.find("pillars");a&&a->is_array()) for(const auto& p:a->arr_val) if(p.is_object())
        v.pillars.push_back({p.get_number("x"),p.get_number("y"),p.get_number("r",1)});
    if(const auto* a=o.find("walls");a&&a->is_array()) for(const auto& w:a->arr_val) if(w.is_object())
        v.walls.push_back({w.get_number("x1"),w.get_number("y1"),w.get_number("x2"),w.get_number("y2"),w.get_number("r",.8)});
    if(const auto* a=o.find("players");a&&a->is_array()) for(const auto& p:a->arr_val) if(p.is_object()) {
        PlayerState s; s.seat=(int)p.get_int("seat"); s.team=(int)p.get_int("team"); s.alive=p.get_bool("alive",true);
        s.pos={p.get_number("x"),p.get_number("y")}; s.vel={p.get_number("vx"),p.get_number("vy")};
        s.hp=p.get_number("hp",100); s.stamina=p.get_number("stamina",100); s.stance=p.get_number("stance",.5);
        s.slipping=p.get_bool("slipping",false); v.players.push_back(s);
    }
    if(const auto* a=o.find("balls");a&&a->is_array()) for(const auto& b:a->arr_val) if(b.is_object()) {
        int owner=(int)b.get_int("owner_seat",-1);
        for(auto& p:v.players) if(p.seat==owner) {
            p.ball_pos={b.get_number("x"),b.get_number("y")}; p.ball_vel={b.get_number("vx"),b.get_number("vy")};
            p.ball_z=b.get_number("z",.65); p.ball_vz=b.get_number("vz",0); p.embed_state=b.get_string("embed","air");
            p.extract_progress=b.get_number("extract",0); p.chain_wrap.clear();
            if(const auto* w=b.find("wrap");w&&w->is_array()) for(const auto& q:w->arr_val)
                if(q.is_array()&&q.arr_val.size()>=2&&q.arr_val[0].is_number()&&q.arr_val[1].is_number())
                    p.chain_wrap.push_back({q.arr_val[0].num_val,q.arr_val[1].num_val});
            break;
        }
    }
    return v;
}
bool in_pit(const Obs& o,const Vec2& p,double pad=0) {
    for(const auto& h:o.pits) {
        if(platform_signed_dist(h,p)>=-pad) return true;
    }
    return false;
}
bool on_ground(const Obs& o,const Vec2& p,double pad=0) {
    if(length(p)>o.arena_radius-pad) return false;
    if(!o.platforms.empty()) { bool island=false;
        for(const auto& f:o.platforms) if(point_on_platform(p,f)) { if(f.role=="bridge") return true; if(f.role=="island") island=true; }
        return island&&!in_pit(o,p,pad);
    } return !in_pit(o,p,pad);
}
int me_index(const Obs& o) { for(size_t i=0;i<o.players.size();++i) if(o.players[i].seat==o.seat) return (int)i; return -1; }
int nearest_foe(const Obs& o,int mi) {
    int best=-1; double bd=1e100;
    for(int i=0;i<(int)o.players.size();++i) if(i!=mi&&o.players[i].alive&&o.players[i].team!=o.players[mi].team) {
        double d=len2(o.players[i].pos-o.players[mi].pos); if(d<bd) {bd=d;best=i;}
    } return best;
}
Action movement(Vec2 v,double stance=.95) { Action a; a.move_x=v.x;a.move_y=v.y;a.stance=stance;return a; }
Action aimed(const PlayerState& me,const PlayerState& foe,Vec2 mv,double power) {
    Action a=movement(mv,.98); Vec2 d=foe.pos-me.ball_pos; double dist=length(d);
    double lead=clamp_val(dist/24.0,.04,.24);
    Vec2 w=normalize(foe.pos+foe.vel*lead-me.ball_pos-me.ball_vel*lead*.55,normalize(d,{1,0}));
    a.whip_x=w.x;a.whip_y=w.y;a.whip_power=power;return a;
}
Action heuristics(const Obs& o) {
    int mi=me_index(o); if(mi<0||!o.players[mi].alive) return Action{}; const auto& me=o.players[mi];
    if(me.embed_state!="air") { Action a=movement(normalize(-me.pos,{1,0}),1);a.reel_power=1;return a; }
    bool danger=!on_ground(o,me.pos+me.vel*.32,.5)||length(me.pos)>o.arena_radius-1.5;
    bool rescue=me.ball_z<-.05||(!on_ground(o,me.ball_pos)&&me.ball_z<.25&&me.ball_vz<-1);
    if(rescue) {
        Action a=movement(normalize(me.pos-me.ball_pos,normalize(-me.pos,{1,0})),1);
        double gs=lerp(15,100,std::min(1.0,me.stance+.2)); a.reel_power=clamp_val((gs-23)/85.0,.20,.52);
        a.move_x=clamp_val(a.move_x,-1.0,1.0);a.move_y=clamp_val(a.move_y,-1.0,1.0);return a;
    }
    Vec2 inward=normalize(-me.pos,{1,0}); Vec2 mv=danger?inward:normalize(-me.vel*.7-me.pos*.05,{0,0});
    int fi=nearest_foe(o,mi);
    if(fi>=0&&length(o.players[fi].pos-me.pos)<10&&me.stamina>10&&!danger) return aimed(me,o.players[fi],mv,.92);
    Action a=movement(mv,danger?1.0:.85); Vec2 r=me.ball_pos-me.pos;Vec2 t=normalize({-r.y,r.x},{1,0});
    if(me.ball_z<.3&&me.stamina>8) {a.whip_x=t.x;a.whip_y=t.y;a.whip_power=.4;} return a;
}
Engine reconstruct(const Obs& o,const Rules& rules) {
    Engine e;e.rules=rules;e.tick=o.tick;e.arena_radius=o.arena_radius;e.finished=false;
    e.platforms=o.platforms;e.pits=o.pits;e.pillars=o.pillars;e.walls=o.walls;
    int n=0;for(const auto& p:o.players)n=std::max(n,p.seat+1);n=std::max(n,2);
    e.players.assign(n,PlayerState{});for(int i=0;i<n;++i){e.players[i].seat=i;e.players[i].team=i;e.players[i].alive=false;}
    for(const auto& p:o.players)if(p.seat>=0&&p.seat<n)e.players[p.seat]=p;
    e.hit_cooldowns.assign(n,std::vector<int>(n,0));e.last_events.clear();return e;
}
Action opponent_model(const Engine& e,int i,int mi) {
    const auto& p=e.players[i]; if(!p.alive)return Action{};
    if(p.embed_state!="air") {Action a=movement({0,0},1);a.reel_power=.8;return a;}
    if(p.ball_z<-.05) {Action a=movement(normalize(p.pos-p.ball_pos,{0,0}),1);a.reel_power=.35;return a;}
    const auto& me=e.players[mi];Vec2 d=me.pos-p.pos;double dist=length(d);
    Vec2 mv=dist>4.6?normalize(d,{0,0}):normalize(Vec2{-d.y,d.x}*.55,{0,0});
    if(e.ground_margin(p.pos+mv*.8+p.vel*.25)<.55)mv=normalize(-p.pos,{0,0});
    Action a=movement(mv,.95);
    if(dist<10&&p.stamina>7&&p.embed_state=="air") {
        double lead=clamp_val(dist/25.0,.04,.22);Vec2 w=normalize(me.pos+me.vel*lead-p.ball_pos-p.ball_vel*lead*.5,normalize(d,{1,0}));
        a.whip_x=w.x;a.whip_y=w.y;a.whip_power=.72;
    } return a;
}
struct Cand {Action first,follow,brake;double prior=0;};
double evaluate(Engine e,const Obs& o,const Cand& c,int mi,int fi,int attack_ticks=6,int brake_ticks=6) {
    const int n=e.players.size();std::vector<double> oldhp(n);std::vector<bool> wasalive(n);
    for(int i=0;i<n;++i){oldhp[i]=e.players[i].hp;wasalive[i]=e.players[i].alive;}
    double score=c.prior,minmargin=1e9,closest=1e9;bool died=false;int deathstep=99;
    for(int s=0;s<attack_ticks+brake_ticks;++s) {
        std::vector<Action> acts(n);acts[mi]=s==0?c.first:(s<attack_ticks?c.follow:c.brake);
        for(int i=0;i<n;++i)if(i!=mi)acts[i]=opponent_model(e,i,mi);
        e.step(acts);if(!e.players[mi].alive){died=true;deathstep=s;break;}
        double m=e.ground_margin(e.players[mi].pos);minmargin=std::min(minmargin,m);
        score-=std::max(0.0,.65-m)*65; if(m<0)score-=1000;
        if(e.players[mi].slipping)score-=2.5;
        if(e.players[mi].embed_state!="air"&&s>0)score-=8.0;
        for(int j=0;j<n;++j)if(j!=mi&&e.players[j].team!=e.players[mi].team&&e.players[j].alive) {
            double bd=length(e.players[mi].ball_pos-e.players[j].pos);
            if(std::abs(e.players[mi].ball_z-.75)<1.6)closest=std::min(closest,bd);
        }
        double hd=e.players[mi].hp-oldhp[mi];score+=hd*13;oldhp[mi]=e.players[mi].hp;
        for(int j=0;j<n;++j)if(j!=mi&&e.players[j].team!=e.players[mi].team) {
            double d=e.players[j].hp-oldhp[j];score-=d*8.0/(1+.08*s);oldhp[j]=e.players[j].hp;
            if(!e.players[j].alive&&wasalive[j])score+=400;
            wasalive[j]=e.players[j].alive;
        }
        if(e.finished&&e.players[mi].alive){score+=600;break;}
    }
    if(died)return -100000+deathstep*300+score*.02;
    score+=std::min(3.0,std::max(-1.0,minmargin))*13;
    score-=std::max(0.0,1.0-minmargin)*65;
    score+=std::max(0.0,3.4-closest)*5;
    double sp=length(e.players[mi].vel);score-=std::max(0.0,sp-3.5)*3.5;
    if(fi>=0&&e.players[fi].alive) {
        double fd=length(e.players[fi].pos-e.players[mi].pos);
        score-=std::max(0.0,fd-5.5)*1.6;
    }
    score-=(100-e.players[mi].stamina)*.018;
    // Anticipate the closing circle rather than walking out to a disappearing ledge.
    if(o.tick>620)score-=length(e.players[mi].pos)*(o.tick>690?3.0:.4);
    return score;
}
Action decide(const Obs& o,const Rules& rules) {
    auto begin=std::chrono::steady_clock::now();Action fallback=heuristics(o);int mi=me_index(o);
    if(mi<0||!o.players[mi].alive)return Action{};
    const PlayerState me=o.players[mi];int fi=nearest_foe(o,mi);
    bool rescue=me.ball_z<-.05||(!on_ground(o,me.ball_pos)&&me.ball_z<.25&&me.ball_vz<-1);
    if(me.embed_state!="air"||rescue||o.players.size()<2)return fallback;
    Engine base=reconstruct(o,rules);std::vector<Cand> cs;
    Vec2 inward=normalize(-me.pos,{1,0}),brake=normalize(-me.vel*.85-me.pos*.08,inward);
    auto add=[&](Vec2 mv,int attack,double power=.95,double prior=0) {
        Cand c;c.first=movement(mv,.98);c.follow=c.first;c.brake=movement(brake,1);c.prior=prior;
        if(attack==1&&fi>=0)c.first=c.follow=aimed(me,o.players[fi],mv,power);
        else if(attack==2) {Vec2 r=me.ball_pos-me.pos,t=normalize({-r.y,r.x},{1,0});c.first.whip_x=t.x;c.first.whip_y=t.y;c.first.whip_power=power;c.follow=c.first;}
        else if(attack==3) {c.first.reel_power=c.follow.reel_power=.32;}
        cs.push_back(c);
    };
    add(brake,fi>=0?1:0,.95,3);add({0,0},fi>=0?1:0,.95,1);add(brake,0,.9,4);add(inward,0,.9,2);
    // Optional interception candidates: strike a sufficiently fast incoming ball itself.
    // Physics scoring may reject the clash if its transmitted impulse would be unsafe.
    for(int i=0;i<(int)o.players.size();++i) if(i!=mi&&o.players[i].alive&&o.players[i].team!=me.team) {
        const auto& p=o.players[i];if(p.embed_state!="air"||p.ball_z<-.65)continue;
        Vec2 rel=p.ball_pos-me.ball_pos;double db=length(rel);
        Vec2 tome=me.pos-p.ball_pos;double closing=dot(tome,p.ball_vel-me.vel)/std::max(.1,length(tome));
        if(db>7||closing<3)continue;
        Vec2 tohit=p.ball_pos+p.ball_vel*.12-me.ball_pos-me.ball_vel*.07;
        Vec2 wd=normalize(tohit,normalize(rel,{1,0}));
        Cand c;c.first=movement(brake,.98);c.follow=c.first;c.brake=movement(brake,1);
        c.first.whip_x=wd.x;c.first.whip_y=wd.y;c.first.whip_power=.88;c.follow=c.first;
        cs.push_back(c);
    }
    Vec2 tf={0,0},away={0,0},tan={0,0};double dist=99;
    if(fi>=0) {tf=normalize(o.players[fi].pos-me.pos,{0,0});away=-tf;tan={-tf.y,tf.x};dist=length(o.players[fi].pos-me.pos);
        add(tf,1,1);add(tan,1,1,1);add(-tan,1,1);add(away,1,1);add(tf*.35+tan,1,1);add(tf*.35-tan,1,1);
        add(tf,2,.48);add(brake,2,.48);add(brake,3,.3);
    }
    for(int k=0;k<12;++k) {double a=6.283185307179586*k/12;Vec2 d={std::cos(a),std::sin(a)};add(d,0);if(fi>=0&&dist<9)add(d,1,1);}
    if(me.ball_z<.35||length(me.ball_vel)<4)add(brake,2,.48,2);
    double best=-1e100;Action bestact=fallback;int done=0;
    for(const auto& c:cs) {
        if(done>=4&&std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count()>23)break;
        double v=evaluate(base,o,c,mi,fi);++done;
        if(v>best) {best=v;bestact=c.first;}
    }
    return bestact;
}
}
int main(){std::ios::sync_with_stdio(false);std::cin.tie(nullptr);Rules rules;std::string line;
    while(std::getline(std::cin,line)){if(line.empty())continue;auto msg=chain_json::parse(line);std::string t=msg.get_string("t");
        if(t=="init") {if(const auto*r=msg.find("rules");r&&r->is_object()&&!r->obj_val.empty())rules=Rules::from_json(*r);
            chain_json::Value::Object r;r["t"]=chain_json::Value::make_string("ready");r["proto"]=chain_json::Value::make_string("aae-step-1");
            std::cout<<chain_json::dump(chain_json::Value::make_object(std::move(r)))<<'\n'<<std::flush;
        } else if(t=="obs") {int64_t turn=msg.get_int("turn",0);Action a;if(const auto*ob=msg.find("obs");ob&&ob->is_object())a=decide(parse_obs(*ob),rules);
            chain_json::Value::Object r;r["t"]=chain_json::Value::make_string("act");r["proto"]=chain_json::Value::make_string("aae-step-1");r["turn"]=chain_json::Value::make_int(turn);r["act"]=a.to_json();
            std::cout<<chain_json::dump(chain_json::Value::make_object(std::move(r)))<<'\n'<<std::flush;
        } else if(t=="end")break;
    }return 0;
}
