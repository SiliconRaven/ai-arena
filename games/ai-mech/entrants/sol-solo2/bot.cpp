#include "include/step_worker.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <queue>
#include <string>
#include <vector>

using J = mini_json::Json;
constexpr double PI = 3.14159265358979323846;
struct V {
    double x=0,y=0;
    V operator+(V b)const{return {x+b.x,y+b.y};}
    V operator-(V b)const{return {x-b.x,y-b.y};}
    V operator*(double k)const{return {x*k,y*k};}
    double dot(V b)const{return x*b.x+y*b.y;}
    double norm()const{return std::sqrt(dot(*this));}
    V unit()const{double d=norm();return d>1e-9?(*this)*(1/d):V{};}
};
double dist(V a,V b){return (a-b).norm();}
double sq(double x){return x*x;}
double n(const J&j,const char*k,double fallback=0){return j.contains(k)&&j.at(k).is_number()?j.at(k).as_double():fallback;}
int ni(const J&j,const char*k,int f=0){return (int)n(j,k,f);}
V pos(const J&j){return {n(j,"x"),n(j,"y")};}
J vec(V v){return J::array{v.x,v.y};}
struct Rect{V p,h;};
double rectEntry(V p,V d,const Rect&r,double pad){
    double enter=0,leave=1;
    for(int k=0;k<2;++k){
        double z=k?p.y-r.p.y:p.x-r.p.x, h=(k?r.h.y:r.h.x)+pad,v=k?d.y:d.x;
        if(std::abs(v)<1e-10){if(std::abs(z)>=h)return 2;continue;}
        double a=(-h-z)/v,b=(h-z)/v;
        enter=std::max(enter,std::min(a,b));leave=std::min(leave,std::max(a,b));
        if(enter>=leave-1e-9)return 2;
    }
    return enter;
}
double circleEntry(V p,V d,V c,double r){
    V q=p-c;double cc=q.dot(q)-r*r;if(cc<0)return 0;
    double a=d.dot(d),b=q.dot(d);if(a<1e-12||b>=0)return 2;
    double dd=b*b-a*cc;if(dd<0)return 2;double t=(-b-std::sqrt(dd))/a;return t<=1?t:2;
}
struct Player{
    V p,v,aim;int team=0,id=0;bool out=false;
    double hp=0,maxhp=400,barrier=0,r=.62,speed=.2,energy=0;
    int wc=0,mc=0,modc=0,bc=0,w=0,mw=0,shield=0,dash=0,stagger=0,immune=0,slow=0,pull=0,puller=-1;
    double strain=0,stability=45;
    std::string weapon,melee,module,booster;
    const J *wp=nullptr,*mp=nullptr,*mod=nullptr,*bp=nullptr,*cp=nullptr;
};
struct Shot{V p,v;int owner,ttl;std::string kind;double radius,damage;};
struct Area{V p;double radius;int start,end;bool enemy;};
bool front(const Player& p){return p.maxhp>450&&p.melee=="pulseblade";}
struct World{
    const J &obs,&rules;std::array<Player,4> p;std::vector<Rect> cover;std::vector<Shot> shots;
    std::vector<Area> areas;
    mutable std::array<std::vector<V>,4> forecasts;
    int seat,ally,team,tick;double hx,hy,zw,zh;V goal;int focus=-1;
    World(const J&o):obs(o),rules(o.at("rules")){
        seat=ni(o,"seat");ally=seat^1;tick=ni(o,"tick");
        const auto&parts=rules.at("parts");
        for(int i=0;i<4;++i){
            const auto&j=o.at("players").at(i);auto&f=p[i];f.id=i;f.p=pos(j);f.v={n(j,"vx"),n(j,"vy")};f.aim={n(j,"dx"),n(j,"dy")};
            f.team=ni(j,"team");f.out=j.at("out").as_bool();f.hp=n(j,"hp");f.maxhp=n(j,"max_hp",400);f.barrier=n(j,"barrier");f.energy=n(j,"energy");
            f.wc=ni(j,"weapon_cd");f.mc=ni(j,"melee_cd");f.modc=ni(j,"module_cd");f.bc=ni(j,"boost_cd");f.w=ni(j,"windup");f.mw=ni(j,"melee_windup");
            f.shield=ni(j,"shield");f.dash=ni(j,"dash");f.stagger=ni(j,"stagger");f.immune=ni(j,"stagger_immune");f.slow=ni(j,"slow");f.pull=ni(j,"pull_ticks");
            if(j.contains("pulled_by")&&!j.at("pulled_by").is_null())f.puller=ni(j,"pulled_by",-1);
            f.strain=n(j,"strain");f.stability=n(j,"stability",45);
            const auto&l=j.at("loadout");f.weapon=l.at("weapon").as_string();f.melee=l.at("melee").as_string();f.module=l.at("module").as_string();f.booster=l.at("booster").as_string();
            f.wp=&parts.at("weapon").at(f.weapon);f.mp=&parts.at("melee").at(f.melee);f.mod=&parts.at("module").at(f.module);f.bp=&parts.at("booster").at(f.booster);f.cp=&parts.at("chassis").at(l.at("chassis").as_string());
            double mass=0;for(const auto&kv:l.as_object())mass+=n(parts.at(kv.first).at(kv.second.as_string()),"mass");
            f.r=n(*f.cp,"radius");f.speed=n(*f.cp,"speed")*(1-.18*mass/n(*f.cp,"load_limit",42));
        }
        team=p[seat].team;
        const auto&s=rules.at("stage");hx=n(s,"width",36)/2;hy=n(s,"height",24)/2;
        zw=n(o.at("zone"),"half_width",hx);zh=n(o.at("zone"),"half_height",hy);
        for(const auto&c:s.at("cover").as_array())cover.push_back({pos(c),{n(c,"width")/2,n(c,"height")/2}});
        if(o.contains("fields"))for(const auto&f:o.at("fields").as_array())
            areas.push_back({pos(f),n(f,"radius",2.6),0,ni(f,"ttl"),ni(f,"team")!=team});
        for(const auto&s:o.at("shots").as_array()){
            Shot sh{pos(s),{n(s,"vx"),n(s,"vy")},ni(s,"owner"),ni(s,"ttl"),s.at("kind").as_string(),0,0};
            if(sh.kind=="slowfield"){
                areas.push_back({sh.p,2.6,sh.ttl,sh.ttl+75,p[sh.owner].team!=team});
                continue;
            }
            const auto &spec=rules.at("parts").at(sh.kind=="missile"||sh.kind=="hook"?"module":"weapon").at(sh.kind);
            sh.radius=n(spec,"radius");sh.damage=n(spec,"damage",15);if(sh.kind=="hook")sh.damage=38;
            if(p[sh.owner].team!=team)shots.push_back(sh);
        }
    }
    bool line(V a,V b,double pad=0)const{for(const auto&r:cover)if(rectEntry(a,b-a,r,pad)<=1)return false;return true;}
    bool valid(V a,double pad)const{
        if(std::abs(a.x)>hx-pad||std::abs(a.y)>hy-pad)return false;
        for(auto&r:cover)if(std::abs(a.x-r.p.x)<r.h.x+pad&&std::abs(a.y-r.p.y)<r.h.y+pad)return false;
        return true;
    }
    V move(V a,V delta,double radius,int id,bool bodies=true)const{
        for(int axis=0;axis<2;++axis){
            V d=axis?V{0,delta.y}:V{delta.x,0};
            if(axis)d.y=std::clamp(a.y+d.y,-hy+radius,hy-radius)-a.y;else d.x=std::clamp(a.x+d.x,-hx+radius,hx-radius)-a.x;
            double length=d.norm();if(length<1e-9)continue;double t=2;
            for(const auto&r:cover)t=std::min(t,rectEntry(a,d,r,radius));
            if(bodies)for(auto&f:p)if(f.id!=id&&!f.out)t=std::min(t,circleEntry(a,d,f.p,radius+f.r));
            if(t<=1)d=d*std::max(0.,t-.0002/length);a=a+d;
        }
        return a;
    }
    V predict(const Player&f,int ticks)const{
        auto&cache=forecasts[f.id];if(cache.empty())cache.push_back(f.p);
        V v=f.v;V dir=v.unit();
        for(int t=(int)cache.size();t<=ticks;++t){
            V a=cache.back();
            V d=v;
            if(f.stagger>t)d={};
            else if(f.pull>=t&&f.puller>=0&&!p[f.puller].out)d=(p[f.puller].p-a).unit()*.42;
            else if(f.mw>=t&&f.melee=="lance")d=f.aim*.7;
            else if(f.dash>t)d=dir*n(*f.bp,"speed");
            else if(f.dash>0)d=dir*f.speed;
            a=move(a,d,f.r,f.id,false);
            cache.push_back(a);
        }
        return cache[ticks];
    }
    bool inField(V q,int t)const{for(auto&a:areas)if(a.enemy&&t>=a.start&&t<a.end&&dist(q,a.p)<a.radius)return true;return false;}
    bool blockedShield(const Player&f,V from,int after=0)const{return f.shield>after&&(from-f.p).unit().dot(f.aim)>.40;}
    double outside(V a,int after=0)const{
        double x=zw,y=zh;
        if(tick+after>750){double progress=std::clamp((tick+after-750)/1050.,0.,1.);x=hx+(4-hx)*progress;y=hy+(3-hy)*progress;}
        return std::max(0.,std::abs(a.x)-x+.35)+std::max(0.,std::abs(a.y)-y+.35);
    }
};

struct Navigator{
    const World&w;std::vector<V>nodes;std::vector<double>d;std::vector<int>first;
    Navigator(const World&world):w(world){
        auto&me=w.p[w.seat];nodes.push_back(me.p);double pad=me.r+.12;
        for(auto&r:w.cover)for(int sx:{-1,1})for(int sy:{-1,1}){
            V c={r.p.x+sx*(r.h.x+pad),r.p.y+sy*(r.h.y+pad)};
            if(w.valid(c,me.r+.03))nodes.push_back(c);
        }
        int count=nodes.size();d.assign(count,1e9);first.assign(count,-1);std::vector<bool>done(count);d[0]=0;
        for(int k=0;k<count;++k){
            int at=-1;for(int i=0;i<count;++i)if(!done[i]&&(at<0||d[i]<d[at]))at=i;
            if(at<0||d[at]>1e8)break;done[at]=true;
            // A real collision leaves only 0.0001 clearance. The source may be
            // inside the extra planning margin, so do not trap it in that margin.
            for(int j=1;j<count;++j)if(!done[j]&&w.line(nodes[at],nodes[j],me.r+(at==0?.00001:.035))){
                double cost=dist(nodes[at],nodes[j])*(1+2*w.outside((nodes[at]+nodes[j])*.5,30));
                if(d[at]+cost<d[j]){d[j]=d[at]+cost;first[j]=(at==0||(dist(nodes[at],me.p)<.22&&w.line(me.p,nodes[j],me.r+.00001)))?j:first[at];}
            }
        }
    }
    std::pair<double,V> path(V target)const{
        const auto&me=w.p[w.seat];double best=1e9;V step=me.p;
        for(size_t i=0;i<nodes.size();++i)if(d[i]<1e8&&w.line(nodes[i],target,me.r+(i==0?.00001:.035))){
            double v=d[i]+dist(nodes[i],target)*(1+2*w.outside((nodes[i]+target)*.5,30));
            if(v<best){best=v;step=i==0?target:nodes[first[i]];}
        }
        return {best,step};
    }
};

double desiredRange(const World&w){
    auto&me=w.p[w.seat];double ideal=me.weapon=="shotgun"?3.4:me.weapon=="cannon"?14.5:me.weapon=="laser"?11.5:12.;
    if(front(me))ideal=2.25;
    return std::min(ideal,std::max(3.0,w.zw*1.35));
}
V strategicGoal(World&w){
    auto&me=w.p[w.seat];auto&target=w.p[w.focus];Navigator nav(w);std::vector<V>candidates{me.p};double ideal=desiredRange(w);
    for(double radius:{ideal,std::max(3.,ideal-4),ideal+3})for(int k=0;k<20;++k){double a=2*PI*k/20;candidates.push_back(target.p+V{std::cos(a),std::sin(a)}*radius);}
    for(V x:nav.nodes)candidates.push_back(x);
    for(int x=-1;x<=1;++x)for(int y=-1;y<=1;++y)candidates.push_back({x*std::max(.1,w.zw-1.1),y*std::max(.1,w.zh-1.1)});
    double best=1e9;V chosen=me.p;
    auto score=[&](V q,double path){
        double range=dist(q,target.p);double cost=std::abs(range-ideal)*.8+std::max(0.,range-22.)*3+.32*path;
        if(!w.line(q,target.p,.12))cost+=7;
        cost+=w.outside(q,90)*18;
        double clearance=std::min(w.hx-me.r-std::abs(q.x),w.hy-me.r-std::abs(q.y));
        cost+=sq(std::max(0.,2.2-clearance))*1.1;
        for(auto&e:w.p)if(!e.out&&e.team!=w.team){
            double dd=dist(q,e.p);double danger=e.melee=="lance"?7.3:5.3;
            if(e.weapon=="shotgun")danger=7.5;
            cost+=sq(std::max(0.,(front(me)?2.0:danger)-dd))*(front(me)?.08:.8);
            if(e.weapon=="shotgun"&&!front(me))cost+=sq(std::max(0.,6.-dd))*.25;
        }
        for(const auto&a:w.areas)if(a.enemy&&a.start<25&&a.end>20&&dist(q,a.p)<a.radius+.2)cost+=front(me)?7:12;
        if(!w.p[w.ally].out)cost+=std::max(0.,dist(q,w.p[w.ally].p)-11)*.6;
        return cost;
    };
    for(V q:candidates){
        q.x=std::clamp(q.x,-w.zw+.8,w.zw-.8);q.y=std::clamp(q.y,-w.zh+.8,w.zh-.8);
        if(!w.valid(q,me.r+.04))continue;
        auto path=nav.path(q);double cost=score(q,path.first);
        if(cost<best){best=cost;chosen=path.second;}
    }
    for(const auto&j:w.obs.at("pickups").as_array()){
        V q=pos(j);bool ready=j.at("ready").as_bool();double until=j.contains("next_tick")&&!j.at("next_tick").is_null()?n(j,"next_tick")-w.tick:1e6;
        auto path=nav.path(q);if(path.first>30||(!ready&&until>path.first/me.speed+12))continue;
        double gain=j.at("kind").as_string()=="repair"?std::min(90.,me.maxhp-me.hp):std::max(0.,70.-me.barrier);
        if(gain<22||w.outside(q,70)>.1)continue;
        if(!w.p[w.ally].out){auto&a=w.p[w.ally];double allyGain=j.at("kind").as_string()=="repair"?a.maxhp-a.hp:70-a.barrier;if(dist(a.p,q)+1<dist(me.p,q)&&allyGain>gain*.8)continue;}
        double cost=score(q,path.first)-gain*.11;
        if(cost<best){best=cost;chosen=path.second;}
    }
    return chosen;
}

struct Movement{V dir;bool boost=false;double cost=1e9;V at;std::vector<V>path;};
double trajectoryDanger(const World&w,const std::vector<V>&path,V facing,bool shielding){
    const auto&me=w.p[w.seat];double cost=0;
    auto shielded=[&](V origin,int t){return (shielding||me.shield>t)&&((origin-path[std::min((int)path.size()-1,t)]).unit().dot(facing)>.48);};
    for(const auto&shot:w.shots){
        V a=shot.p;bool hit=false;
        for(int t=1;t<(int)path.size()&&t<=shot.ttl;++t){
            V b=a+shot.v;
            if(!w.line(a,b,shot.radius))break;
            V delta=(b-path[t])-(a-path[t-1]);
            if(circleEntry(a-path[t-1],delta,{},me.r+shot.radius+.05)<=1){
                if(!shielded(a,t))cost+=shot.damage*(t<=3?1.9:1.1);hit=true;break;
            }
            a=b;
        }
        (void)hit;
    }
    for(const auto&e:w.p)if(!e.out&&e.team!=w.team){
        if(e.w>0){
            int fire=e.w;int t=std::min((int)path.size()-1,fire);V from=w.predict(e,fire);V ray=e.aim;
            if(e.weapon=="laser"){
                V rel=path[t]-from;double along=rel.dot(ray),side=std::abs(rel.x*ray.y-rel.y*ray.x);
                if(along>0&&along<24.5&&w.line(from,path[t],.05)&&side<me.r+.24&&!shielded(from,t))cost+=35*(1-side/(me.r+.3));
            }else if(e.weapon=="cannon"){
                V a=from;for(int k=fire;k<(int)path.size();++k){
                    V b=a+ray*3;if(!w.line(a,b,.24))break;
                    if(circleEntry(a-path[std::max(0,k-1)],(b-path[k])-(a-path[std::max(0,k-1)]),{},me.r+.30)<=1){if(!shielded(a,k))cost+=85;break;}a=b;
                }
            }
        }
        for(int t=1;t<(int)path.size();++t){
            V ep=w.predict(e,t);double dd=dist(path[t],ep);
            if(e.mw>0&&t==e.mw&&dd<n(*e.mp,"range")+.12&&(path[t]-ep).unit().dot(e.aim)>n(*e.mp,"arc_cos")-.05&&w.line(path[t],ep)){
                if(e.melee=="pulseblade"||!shielded(ep,t))cost+=n(*e.mp,"damage")*2+25;
            }
            double danger=e.melee=="lance"&&e.mc<=7?6.4:3.5;
            if(e.weapon=="shotgun")danger=6.8;
            if(front(me))danger=1.8;
            cost+=sq(std::max(0.,danger-dd))*(front(me)?.04:(t<=3?.5:.12));
        }
    }
    for(const auto&a:w.areas)if(a.enemy){
        for(int t=std::max(1,a.start);t<(int)path.size()&&t<a.end;++t){
            double depth=a.radius+.15-dist(path[t],a.p);
            if(depth>0)cost+=2.7+depth*.7;
        }
    }
    return cost;
}

Movement chooseMove(const World&w,V goal,V facing,bool shielding,int attackTarget){
    const auto&me=w.p[w.seat];const auto&enemy=w.p[attackTarget];
    V toward=(goal-me.p);V radial=(enemy.p-me.p).unit();V tangent={-radial.y,radial.x};
    int orbit=((w.tick/57+w.seat)%2)?1:-1;
    V wish=toward.norm()>.7?toward.unit():(tangent*(double)orbit);
    std::vector<V>dirs{{},wish,tangent*(double)orbit,(wish+tangent*.6).unit(),(wish-tangent*.6).unit()};
    if(toward.norm()>1e-6)dirs.push_back(toward*(std::min(1.,toward.norm()/(me.speed*3))/toward.norm()));
    for(int k=0;k<24;++k)dirs.push_back({std::cos(2*PI*k/24),std::sin(2*PI*k/24)});
    Movement best;int horizon=16;
    double reserve=(me.w==0&&me.mw==0&&me.wc<=1?n(*me.wp,"energy"):0)+(shielding?n(*me.mod,"energy"):0);
    for(bool boost:{false,true}){
        if(boost&&(me.bc>1||me.energy<n(*me.bp,"energy")+reserve+2||me.dash>1||me.stagger>1||me.pull>1||(me.mw>0&&me.melee=="lance")))continue;
        for(V dir:dirs){
            if(boost&&dir.norm()<.95)continue;
            V a=me.p;std::vector<V>path{a};double cost=0;int slowed=me.slow;
            for(int t=1;t<=horizon;++t){
                if(w.inField(a,t))slowed=30;
                double speed=me.speed;if(slowed>0)speed*=.55;
                if(slowed>0)--slowed;
                if(me.w>=t)speed*=n(*me.cp,"charge_move",.5);
                if(me.stagger>t)speed=0;
                if(me.dash>t||(boost&&t<=6))speed=n(*me.bp,"speed");
                V delta=dir*speed;
                if(me.mw>=t&&me.melee=="lance")delta=me.aim*.7;
                if(me.pull>=t&&me.puller>=0)delta=(w.p[me.puller].p-a).unit()*.42;
                V before=a;a=w.move(a,delta,me.r,w.seat,t<=3);path.push_back(a);
                cost+=w.outside(a,t)*(t<=3?12.:4.);
                if(t<=3&&delta.norm()>.03&&dist(before,a)<delta.norm()*.2)cost+=1.1;
            }
            cost+=trajectoryDanger(w,path,facing,shielding);
            double progress=dist(path[3],goal)-dist(me.p,goal);cost+=progress*6.;
            if(toward.norm()<.9)cost+=std::abs(dist(a,enemy.p)-desiredRange(w))*.8-dir.dot(wish)*.35;
            if(!w.p[w.ally].out&&dist(a,w.p[w.ally].p)<me.r+w.p[w.ally].r+.5)cost+=1.5;
            if(me.w>0){
                int t=std::min(horizon,me.w);V enemyPoint=w.predict(enemy,t);V rel=enemyPoint-path[t];
                if(me.weapon=="cannon")enemyPoint=w.predict(enemy,std::min(20,t+(int)(rel.norm()/3))),rel=enemyPoint-path[t];
                double side=std::abs(rel.x*me.aim.y-rel.y*me.aim.x);
                cost+=sq(std::max(0.,side-.1))*9.;
            }
            if(boost){cost+=3.5+(n(w.obs.at("players").at(w.seat),"capacity",64)-me.energy)/15.;if(me.module=="slowfield")cost+=1.;if(progress>-.8)cost+=2;}
            cost+=(1.-dir.dot(wish))*.12;
            if(cost<best.cost)best={dir,boost,cost,path[std::min(4,horizon)],path};
        }
    }
    return best;
}

std::pair<V,double> chooseField(const World&w){
    auto&me=w.p[w.seat];std::vector<V>candidates;
    for(auto&e:w.p)if(!e.out&&e.team!=w.team){
        candidates.push_back(e.p);candidates.push_back(w.predict(e,3));candidates.push_back(w.predict(e,8));candidates.push_back(w.predict(e,12));
    }
    if(candidates.size()>=8)candidates.push_back((candidates[2]+candidates[6])*.5);
    double best=0;V chosen=me.p;
    for(V q:candidates){
        if(dist(me.p,q)>13.9||std::abs(q.x)>w.hx||std::abs(q.y)>w.hy)continue;
        double value=0;
        for(auto&e:w.p)if(!e.out&&e.team!=w.team){
            double reach=std::max(0.,2.6-dist(q,w.predict(e,12)))*.28;
            if(e.stagger>=13)reach=std::max(0.,2.6-dist(q,w.predict(e,12)));
            else if(e.dash<=1&&(e.bc>13||e.energy<n(*e.bp,"energy")))reach=std::max(0.,2.6-9*e.speed-dist(q,w.predict(e,3)));
            double weight=e.id==w.focus?1.25:1.;
            if(e.bc>12||e.energy<n(*e.bp,"energy"))weight*=1.3;
            if(e.stagger>=12)weight*=1.5;
            if(!w.p[w.ally].out&&dist(e.p,w.p[w.ally].p)<4.5)weight*=1.25;
            value+=reach*7*weight;
        }
        for(auto&a:w.areas)if(!a.enemy&&a.end>35&&dist(q,a.p)<3.)value*=.15;
        if(value>best){best=value;chosen=q;}
    }
    return {chosen,best};
}

std::pair<J,J> step(const J&obs,J&memory){
    World w(obs);auto&me=w.p[w.seat];if(me.out)return {J::object{},memory};
    double best=1e9;
    for(auto&e:w.p)if(!e.out&&e.team!=w.team){
        double d=dist(me.p,e.p)+(w.p[w.ally].out?0:dist(w.p[w.ally].p,e.p));
        double value=d+40*(e.hp+e.barrier)/e.maxhp;
        if(value<best-1e-7){best=value;w.focus=e.id;}
    }
    if(w.focus<0)return {J::object{},memory};
    int target=w.focus;double fireScore=1e9;
    for(auto&e:w.p)if(!e.out&&e.team!=w.team){
        double d=dist(me.p,e.p);double value=e.id==w.focus?0:7;
        value+=w.line(me.p,e.p,.12)?0:35;value+=w.blockedShield(e,me.p,4)?18:0;
        if(e.module=="shield"&&e.modc<=4&&e.energy>=19&&(me.p-e.p).unit().dot(e.aim)>.5)value+=5;
        if(me.weapon=="shotgun")value+=std::max(0.,d-5)*3;
        else value+=std::max(0.,d-23)*4;
        if(value<fireScore){fireScore=value;target=e.id;}
    }
    for(auto&e:w.p)if(!e.out&&e.team!=w.team&&e.id!=w.focus&&dist(me.p,e.p)<5.5&&dist(me.p,w.p[w.focus].p)>7&&w.line(me.p,e.p,.1)){
        if(e.weapon=="shotgun"||e.mc<=7)target=e.id;
    }
    if((me.w>0||me.mw>0)&&memory.is_object()&&memory.contains("target")){
        int old=ni(memory,"target",target);if(old>=0&&old<4&&!w.p[old].out&&w.p[old].team!=w.team)target=old;
    }
    auto&enemy=w.p[target];
    w.goal=strategicGoal(w);
    V facing=(enemy.p-me.p).unit();if(me.w>0||me.mw>0)facing=me.aim;
    bool activate=false;
    if(me.module=="shield"&&me.modc<=1&&me.energy>=n(*me.mod,"energy")){
        for(auto&e:w.p)if(!e.out&&e.team!=w.team&&w.line(me.p,e.p,.05)){
            V rel=me.p-e.p;double side=std::abs(rel.x*e.aim.y-rel.y*e.aim.x);
            bool threat=e.w>0&&rel.dot(e.aim)>0&&side<me.r+1.0;
            threat=threat||(e.mw>0&&dist(me.p,e.p)<7&&e.melee!="pulseblade");
            threat=threat||(e.weapon=="shotgun"&&e.wc<=4&&dist(me.p,e.p)<6.5&&rel.unit().dot(e.aim)>.45);
            if(threat&&(e.p-me.p).unit().dot(facing)>.5)activate=true;
        }
        for(auto&s:w.shots){V q=me.p-s.p;double time=q.dot(s.v)/(s.v.dot(s.v)+1e-9);if(time>0&&time<5&&dist(s.p+s.v*time,me.p)<me.r+s.radius+.5&&(s.p-me.p).unit().dot(facing)>.5)activate=true;}
    }
    Movement mv=chooseMove(w,w.goal,facing,activate,target);
    int wind=ni(*me.wp,"windup");int lead=wind+1;
    if(me.weapon!="laser")lead+=(int)std::round(std::max(0.,dist(me.p,enemy.p)-enemy.r)/n(*me.wp,"speed",1.3));
    lead=std::clamp(lead,1,24);
    V future=w.predict(enemy,lead);V origin=me.p;
    if(wind>0){double speed=me.speed*(wind*n(*me.cp,"charge_move",.5)+1);if(mv.boost||me.dash>1)speed=n(*me.bp,"speed")*(wind+1);origin=w.move(me.p,mv.dir*speed,me.r,w.seat,false);}
    V aim=(future-origin).unit();bool melee=false;
    if(me.mc<=1&&me.w==0&&me.mw==0&&me.energy>=n(*me.mp,"energy")){
        int mt=ni(*me.mp,"windup")+1;V victim=w.predict(enemy,mt);V maim=(victim-me.p).unit();
        V attackPos=me.p;
        if(me.melee=="lance")for(int i=0;i<mt-1;++i)attackPos=w.move(attackPos,maim*.7,me.r,w.seat,true);
        else attackPos=mv.path[std::min(mt,(int)mv.path.size()-1)];
        V rel=victim-attackPos;
        bool sensible=me.melee!="lance"||dist(me.p,enemy.p)<3.6||enemy.stagger>=mt+1||enemy.hp<65;
        if(sensible&&rel.norm()<n(*me.mp,"range")-.12&&rel.unit().dot(maim)>n(*me.mp,"arc_cos")+.02&&w.line(attackPos,victim)){
            if(me.melee=="pulseblade"||!w.blockedShield(enemy,attackPos,mt)){
                melee=true;aim=maim;if(me.melee=="lance")mv.boost=false;
            }
        }
    }
    double range=me.weapon=="laser"?24:n(*me.wp,"speed")*n(*me.wp,"ttl");
    bool fire=!melee&&me.w==0&&me.mw==0&&me.wc<=1&&me.energy>=n(*me.wp,"energy")&&dist(origin,future)<range+enemy.r&&w.line(origin,future,me.weapon=="laser"?.1:n(*me.wp,"radius"));
    if(me.module=="shield"&&activate&&me.energy<n(*me.mod,"energy")+(melee?n(*me.mp,"energy"):n(*me.wp,"energy"))){fire=false;melee=false;}
    if(w.blockedShield(enemy,origin,lead)&&me.weapon!="repeater"&&me.weapon!="shotgun")fire=false;
    if(me.module=="missile"&&me.modc<=1&&me.energy>=n(*me.mod,"energy")+15&&dist(me.p,enemy.p)<22&&w.line(me.p,enemy.p,.2))activate=true;
    if(me.module=="hook"&&me.modc<=1&&me.energy>=30&&dist(me.p,enemy.p)<13&&w.line(me.p,enemy.p,.2)){
        activate=true;if(!fire&&!melee)aim=(w.predict(enemy,(int)(dist(me.p,enemy.p)/.75))-me.p).unit();
    }
    auto field=chooseField(w);V slowTarget=field.first;
    if(me.module=="slowfield"&&me.modc<=1&&field.second>10){
        double spent=(fire?n(*me.wp,"energy"):0)+(melee?n(*me.mp,"energy"):0)+(mv.boost?n(*me.bp,"energy"):0);
        if(me.energy>=n(*me.mod,"energy")+spent+9)activate=true;
    }
    if(me.module=="shield"&&activate&&!fire&&!melee&&me.w==0&&me.mw==0){
        for(auto&e:w.p)if(!e.out&&e.team!=w.team&&e.w>0&&dist(e.p,me.p)<26){aim=(e.p-me.p).unit();break;}
    }
    J order{{"move",vec(mv.dir)},{"aim",vec(aim)},{"fire",fire},{"melee",melee},{"boost",mv.boost},{"activate",activate},{"target",vec(slowTarget)}};
    J mem{{"target",target},{"focus",w.focus}};return {order,mem};
}
int main(){return me_step_worker::run(step);}
