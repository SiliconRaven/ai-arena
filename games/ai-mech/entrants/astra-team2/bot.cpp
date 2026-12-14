#include "include/step_worker.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <queue>
#include <string>
#include <vector>

using J = mini_json::Json;
constexpr double PI=3.14159265358979323846;
struct V {
  double x=0,y=0;
  V operator+(V b)const{return {x+b.x,y+b.y};}
  V operator-(V b)const{return {x-b.x,y-b.y};}
  V operator*(double s)const{return {x*s,y*s};}
  V operator/(double s)const{return {x/s,y/s};}
  double dot(V b)const{return x*b.x+y*b.y;}
  double norm2()const{return dot(*this);}
  double len()const{return std::sqrt(norm2());}
  V unit()const{double n=len();return n>1e-8?*this/n:V{};}
};
double dist(V a,V b){return (a-b).len();}
double clamp(double x,double a,double b){return std::max(a,std::min(b,x));}
double sq(double x){return x*x;}
double num(const J& j,const char* k,double d=0){return j.contains(k)&&j.at(k).is_number()?j.at(k).as_double():d;}
V pos(const J& j){return {num(j,"x"),num(j,"y")};}
J vec(V p){return J::array{p.x,p.y};}
struct Rect{V p,h;};
double entry(V a,V d,const Rect& r,double pad=0){
  double lo=0,hi=1;
  for(int k=0;k<2;k++){
    double v=k?d.y:d.x, q=k?a.y-r.p.y:a.x-r.p.x, h=(k?r.h.y:r.h.x)+pad;
    if(std::abs(v)<1e-10){if(std::abs(q)>=h)return 2;continue;}
    double u=(-h-q)/v,w=(h-q)/v;if(u>w)std::swap(u,w);
    lo=std::max(lo,u);hi=std::min(hi,w);if(lo>=hi)return 2;
  }return lo;
}
double circle(V a,V d,V p,double r){
  V q=a-p;double c=q.norm2()-r*r;if(c<0)return 0;
  double aa=d.norm2(),b=q.dot(d),dd=b*b-aa*c;
  if(aa<1e-12||b>=0||dd<0)return 2;
  double t=(-b-std::sqrt(dd))/aa;return t<=1?t:2;
}
double segdist(V p,V a,V b){V d=b-a;double t=d.norm2()>1e-12?clamp((p-a).dot(d)/d.norm2(),0,1):0;return dist(p,a+d*t);}
struct F {
  V p,v,aim;double hp=0,maxhp=0,barrier=0,energy=0,capacity=0,speed=0,r=0,charge=.5,strain=0,stability=45;
  int seat=0,team=0,wcd=0,mcd=0,bcd=0,ucd=0,wind=0,mwind=0,dash=0,shield=0,stagger=0,immune=0,slow=0,pull=0,puller=-1;
  bool out=false;std::string weapon,melee,module,booster;
  const J *ws=nullptr,*ms=nullptr,*us=nullptr,*bs=nullptr;
};
struct Projectile{V p,v;double r,damage;int owner,ttl;std::string kind;};
struct Field{V p;double r;int ttl;};
struct Pack{V p;bool ready;int next;std::string kind;};

class Pilot {
  const J &obs,&rules;J &memory;
  std::array<F,4> f;
  std::vector<Rect> walls;
  std::vector<Projectile> shots;
  std::vector<Field> fields;
  std::vector<Pack> packs;
  std::array<std::array<V,25>,4> future;
  std::vector<int> enemies;
  int me,ally,tick,target;
  double ax,ay,zx,zy;
  V goal,waypoint;
  double goalpath=0;
  F& self(){return f[me];}
  bool los(V a,V b,double pad=0)const{for(auto&r:walls)if(entry(a,b-a,r,pad)<1)return false;return true;}
  bool valid(V p,double r)const{
    if(std::abs(p.x)>ax-r-.01||std::abs(p.y)>ay-r-.01)return false;
    for(auto& w:walls)if(std::abs(p.x-w.p.x)<w.h.x+r+.005&&std::abs(p.y-w.p.y)<w.h.y+r+.005)return false;
    return true;
  }
  V collision_move(V p,V delta,double r,int seat,int time,bool bodies=true)const{
    for(int k=0;k<2;k++){
      V d=k?V{0,delta.y}:V{delta.x,0};
      V to=p+d;to.x=clamp(to.x,-ax+r,ax-r);to.y=clamp(to.y,-ay+r,ay-r);d=to-p;
      double travel=std::max(std::abs(d.x),std::abs(d.y));if(travel<1e-9)continue;
      double t=2;for(auto&w:walls)t=std::min(t,entry(p,d,w,r));
      if(bodies)for(int i=0;i<4;i++)if(i!=seat&&!f[i].out){V q=time>=0?future[i][std::min(time,24)]:f[i].p;t=std::min(t,circle(p,d,q,r+f[i].r));}
      p=p+d*(t<=1?std::max(0.0,t-.00015/travel):1.0);
    }return p;
  }
  void predict(){
    for(int i=0;i<4;i++){
      const F &a=f[i];future[i][0]=a.p;V p=a.p;
      V move=a.v.unit();double speed=a.speed*(a.slow>0?.55:1.0);
      double observed=a.v.len(),expected=speed;
      if(a.wind>0)expected*=a.charge;
      if(a.dash>0)expected=num(*a.bs,"speed");
      if(a.mwind>0&&a.melee=="lance")expected=.7;
      speed*=clamp(observed/std::max(.01,expected),0,1);
      if(observed<.004)move={};
      for(int t=1;t<=24;t++){
        V delta=move*speed;
        if(t<a.dash)delta=move*num(*a.bs,"speed");
        else if(t<a.wind)delta=delta*a.charge;
        if(t<a.mwind&&a.melee=="lance")delta=a.aim*num(*a.ms,"lunge_speed");
        if(t<a.stagger)delta={};
        if(t<=a.pull&&a.puller>=0&&!f[a.puller].out)delta=(f[a.puller].p-p).unit()*.42;
        p=collision_move(p,delta,a.r,i,-1,false);future[i][t]=p;
      }
    }
  }
  V pred(int i,double t)const{t=clamp(t,0,24);int k=(int)t;return k==24?future[i][k]:future[i][k]*(1-(t-k))+future[i][k+1]*(t-k);}
  double zonecost(V p,int dt=65)const{
    double a=clamp((tick+dt-750.0)/1050,0,1),hx=ax+(4-ax)*a,hy=ay+(3-ay)*a;
    double x=std::max(0.0,std::abs(p.x)-hx+.65),y=std::max(0.0,std::abs(p.y)-hy+.65);
    return 18*(x*x+y*y);
  }
  bool shielded(int i,V from,int t=0)const{
    return f[i].shield>t&&((from-pred(i,t)).unit().dot(f[i].aim)>.4);
  }
  double desired_range()const{
    const F&a=f[me];if(a.weapon=="shotgun")return 2.4;
    if(a.weapon=="repeater"&&a.melee=="pulseblade")return a.mcd<=8&&a.energy>=20?2.5:4.6;
    if(a.weapon=="repeater")return 6.0;
    return a.weapon=="laser"?7:9;
  }
  double position_score(V p)const{
    double d=dist(p,f[target].p),ideal=desired_range();
    if(f[ally].out)ideal+=2;
    double score=.7*std::max(0.0,d-ideal)+.38*std::max(0.0,ideal-d);
    const F&a=f[me];
    bool ready=a.wind>0||a.mwind>0||(a.wcd<=4&&a.energy>=num(*a.ws,"energy")&&!shielded(target,p,4));
    double sight=(a.weapon=="laser"&&!ready)?1.5:8.0;
    if(!los(p,pred(target,4),.12))score+=sight;
    if(shielded(target,p,6))score+=2.8;
    for(int e:enemies){
      double de=dist(p,f[e].p);
      double safe=f[e].melee=="lance"?6.7:4.2;
      if(a.weapon=="repeater"&&a.melee=="pulseblade"){
        safe=f[e].melee=="baton"?2.05:2.5;
        if(f[e].mwind>0)safe=4.3;
      }
      if(f[e].module=="hook"&&f[e].ucd<10)safe=6;
      if(f[e].stagger>5)safe-=2;
      double gap=std::max(0.0,safe-de);
      score+=.9*gap*gap;
      if(f[e].weapon=="shotgun")score+=.35*sq(std::max(0.0,5.0-de));
      if(a.weapon=="laser"&&de<24&&los(p,f[e].p,.08)){
        double exposure=f[e].weapon=="laser"?3.2:f[e].weapon=="cannon"?1.6:.65;
        if(f[e].weapon=="laser"&&f[e].wcd<=5)exposure+=1.2;
        if(e!=target)exposure*=1.35;
        if(a.shield>6)exposure*=.25;
        score+=exposure;
      }
    }
    if(!f[ally].out){
      double da=dist(p,f[ally].p);
      score+=.5*std::max(0.0,da-8.0);
      if(da<2.1)score+=1.5*(2.1-da);
    }
    for(auto&z:fields)if(dist(p,z.p)<z.r+.4)score+=5*(1-dist(p,z.p)/(z.r+.4));
    score+=zonecost(p);
    return score;
  }
  double pickup_value(const Pack&p,double path)const{
    if(!p.ready&&(p.next<0||p.next-tick>std::max(35.0,path/self_const().speed+12)))return 0;
    const F&a=f[me];double v=0;
    if(p.kind=="repair")v=std::min(90.0,a.maxhp-a.hp)/11;
    else v=std::max(0.0,70-a.barrier)/9;
    if(p.kind=="repair"&&a.maxhp-a.hp<25)v=0;
    if(!f[ally].out&&dist(f[ally].p,p.p)+1<path){
      if(p.kind=="shield"&&f[ally].barrier<20)v*=.3;
      if(p.kind=="repair"&&f[ally].hp/f[ally].maxhp<a.hp/a.maxhp)v*=.25;
    }
    if(!p.ready){double wait=std::max(0.0,p.next-tick-path/a.speed);v*=1/(1+wait/25);}
    return v;
  }
  const F& self_const()const{return f[me];}
  void navigate(){
    F&a=self();std::vector<V> nodes{a.p};
    double pad=a.r+.09;
    for(auto&w:walls)for(int x:{-1,1})for(int y:{-1,1}){
      V p=w.p+V{x*(w.h.x+pad),y*(w.h.y+pad)};if(valid(p,a.r))nodes.push_back(p);
    }
    int n=(int)nodes.size();std::vector<double> dd(n,1e9);std::vector<int> prev(n,-1),used(n);
    std::vector<std::vector<double>> edge(n,std::vector<double>(n,1e9));
    for(int i=0;i<n;i++)for(int j=0;j<i;j++)if(los(nodes[i],nodes[j],a.r)){
      double d=dist(nodes[i],nodes[j]);double z=zonecost((nodes[i]+nodes[j])*.5,25);
      edge[i][j]=edge[j][i]=d+std::min(80.0,z*.15);
    }
    dd[0]=0;
    for(int k=0;k<n;k++){
      int u=-1;for(int i=0;i<n;i++)if(!used[i]&&(u<0||dd[i]<dd[u]))u=i;
      if(u<0||dd[u]>1e8)break;
      used[u]=1;
      for(int v=0;v<n;v++)if(dd[u]+edge[u][v]<dd[v]){dd[v]=dd[u]+edge[u][v];prev[v]=u;}
    }
    std::vector<V> goals=nodes;
    for(double r:{2.35,5.0,9.0,13.0})for(int k=0;k<20;k++){
      double ang=k*PI/10;goals.push_back(f[target].p+V{std::cos(ang),std::sin(ang)}*r);
    }
    for(int k=0;k<16;k++){
      V d{std::cos(k*PI/8),std::sin(k*PI/8)};goals.push_back(a.p+d*2);goals.push_back(a.p+d*4);
    }
    if(memory.contains("goal")){const J&g=memory.at("goal");goals.push_back({g.at(0).as_double(),g.at(1).as_double()});}
    goals.push_back({0,0});goals.push_back({clamp(a.p.x,-zx+.8,zx-.8),clamp(a.p.y,-zy+.8,zy-.8)});
    for(auto&p:packs)goals.push_back(p.p);
    double best=1e9;goal=a.p;waypoint=a.p;
    for(V g:goals){
      if(!valid(g,a.r))continue;
      double path=1e9;int via=-1;
      for(int i=0;i<n;i++)if(dd[i]+dist(nodes[i],g)<path&&los(nodes[i],g,a.r)){
        path=dd[i]+dist(nodes[i],g);via=i;
      }
      if(via<0)continue;
      double score=position_score(g)+.38*path;
      for(auto&p:packs)if(dist(g,p.p)<a.r+.45)score-=pickup_value(p,path);
      if(memory.contains("goal")){
        const J&v=memory.at("goal");V old{v.at(0).as_double(),v.at(1).as_double()};score+=.06*std::min(10.0,dist(g,old));
      }
      if(score<best){
        best=score;goal=g;goalpath=path;
        if(via==0)waypoint=g;
        else {int v=via;while(prev[v]>0)v=prev[v];waypoint=nodes[v];}
      }
    }
  }
  std::array<V,13> trajectory(V move,bool boost,int horizon=12,bool firing=false)const{
    const F&a=f[me];std::array<V,13> path{};path[0]=a.p;
    for(int t=1;t<=horizon;t++){
      double s=a.speed*(a.slow>=t?.55:1);
      if(a.wind>t||(firing&&t<=num(*a.ws,"windup")))s*=a.charge;
      bool dashing=a.dash>t||(boost&&t<=6);
      if(dashing)s=num(*a.bs,"speed");
      V d=move*s;
      if(dashing)d=(move.norm2()>1e-9?move.unit():a.aim)*s;
      if(a.mwind>t&&a.melee=="lance")d=a.aim*.7;
      if(a.stagger>t)d={};
      if(a.pull>=t&&a.puller>=0&&!f[a.puller].out)d=(pred(a.puller,t)-path[t-1]).unit()*.42;
      path[t]=collision_move(path[t-1],d,a.r,me,t);
    }return path;
  }
  double damage_risk(const std::array<V,13>&path,V aim,bool shield)const{
    const F&a=f[me];double risk=0;
    auto blocked=[&](V source,int t,bool pierce=false){return !pierce&&(a.shield>t||shield)&&(source-path[t]).unit().dot(aim)>.45;};
    for(auto&s:shots){
      V p=s.p,v=s.v;
      for(int t=1;t<=std::min(12,s.ttl);t++){
        if(s.kind=="missile"){
          V tar=path[t];if(!f[ally].out&&dist(pred(ally,t),p)<dist(tar,p)&&(pred(ally,t)-p).dot(v)>0)tar=pred(ally,t);
          if((tar-p).dot(v)>0&&dist(tar,p)<17)v=(v.unit()*.88+(tar-p).unit()*.12).unit()*.6;
        }
        double wall=2;for(const auto&w:walls)wall=std::min(wall,entry(p,v,w,s.r));
        double hit=circle(p,v,path[t],a.r+s.r+.06);
        if(hit<=1&&hit<wall){if(!blocked(p,t))risk+=s.damage*(1-.025*t);break;}
        if(wall<=1)break;
        p=p+v;
      }
    }
    for(int e:enemies){const F&b=f[e];
      if(b.wind>0&&b.wind<=12){
        int w=b.wind;V p=pred(e,w-1);
        if(b.weapon=="laser"){
          V end=p+b.aim*num(*b.ws,"range");
          if(segdist(path[w],p,end)<a.r+.12&&los(p,path[w],.1)&&!blocked(p,w))risk+=num(*b.ws,"damage");
        }else{
          V v=b.aim*num(*b.ws,"speed");double r=num(*b.ws,"radius");
          for(int t=w;t<=12;t++){
            double wall=2;for(const auto&box:walls)wall=std::min(wall,entry(p,v,box,r));
            double hit=circle(p,v,path[t],a.r+r+.05);
            if(hit<=1&&hit<wall){if(!blocked(p,t))risk+=num(*b.ws,"damage")*(1-.02*t);break;}
            if(wall<=1)break;
            p=p+v;
          }
        }
      }
      if(b.mwind>0&&b.mwind<=12){int t=b.mwind;V p=pred(e,t);V d=path[t]-p;
        if(d.len()<num(*b.ms,"range")+.08&&d.unit().dot(b.aim)>num(*b.ms,"arc_cos")&&los(p,path[t])&&!blocked(p,t,b.melee=="pulseblade"))
          risk+=num(*b.ms,"damage")+(b.melee=="baton"?18:12);
      }
    }
    for(int t=1;t<=12;t++){
      for(auto&z:fields)if(z.ttl>=t&&dist(path[t],z.p)<z.r)risk+=1.2;
      double a1=clamp((tick+t-750.0)/1050,0,1),hx=ax+(4-ax)*a1,hy=ay+(3-ay)*a1;
      if(std::abs(path[t].x)>hx||std::abs(path[t].y)>hy)risk+=2.5;
    }
    return risk;
  }
  struct Move{V dir;bool boost=false;double risk=0;};
  Move movement(){
    const F&a=f[me];V toward=(waypoint-a.p).unit();
    std::vector<V> dirs{toward,toward*clamp(dist(a.p,waypoint)/(3*a.speed),0,1),{},(goal-a.p).unit()};
    for(int k=0;k<24;k++)dirs.push_back({std::cos(k*PI/12),std::sin(k*PI/12)});
    Move best;double val=1e9;
    for(int dash=0;dash<2;dash++){
      if(dash&&(a.bcd>1||a.energy<num(*a.bs,"energy")+14||a.dash>0||a.mwind>0||a.stagger>1))continue;
      for(V d:dirs){
        if(dash&&d.norm2()<.1)continue;
        auto path=trajectory(d,dash);double risk=damage_risk(path,(f[target].p-a.p).unit(),false);
        double startdist=dist(a.p,waypoint),enddist=dist(path[6],waypoint);
        if(startdist<1.5)for(int t=1;t<=6;t++)enddist=std::min(enddist,dist(path[t],waypoint));
        double progress=startdist-enddist;
        double score=-1.5*progress+.07*(position_score(path[6])-position_score(a.p))+.18*risk;
        if(a.mwind>0&&a.mwind<=12){
          int mt=memory.contains("melee_target")?(int)num(memory,"melee_target",target):target;
          if(mt<0||mt>=4||f[mt].out||f[mt].team==a.team)mt=target;
          V delta=pred(mt,a.mwind)-path[a.mwind];
          bool arc=delta.unit().dot(a.aim)>=num(*a.ms,"arc_cos");
          double reach=num(*a.ms,"range");
          if(arc&&los(path[a.mwind],pred(mt,a.mwind))){
            score+=1.2*std::max(0.0,delta.len()-reach);
            if(delta.len()<reach-.03&&!shielded(mt,path[a.mwind],a.mwind))score-=3.8;
            else if(delta.len()<reach-.03&&a.melee=="pulseblade")score-=3.8;
          }
        }
        score+=.3*std::max(0.0,dist(path[6],waypoint)-dist(path[3],waypoint));
        if(dash)score+=2.7+(a.energy<45?2.0:0);
        if(memory.contains("move")){const J&m=memory.at("move");V last{m.at(0).as_double(),m.at(1).as_double()};score+=.08*(d-last).len();}
        if(score<val){val=score;best={d,dash!=0,risk};}
      }
    }return best;
  }
  struct Attack{V aim;bool fire=false,melee=false;int target=-1;double value=-1;};
  Attack attack(const Move&mv){
    F&a=self();Attack best;best.aim=(f[target].p-a.p).unit();best.target=target;
    if(a.wind>0||a.mwind>0){best.aim=a.aim;return best;}
    double energy=a.energy;
    if(a.mcd<=1&&energy>=num(*a.ms,"energy")){
      int t=(int)num(*a.ms,"windup")+1;auto path=trajectory(mv.dir,mv.boost);
      for(int e:enemies){
        V p=path[t],q=pred(e,t);double reach=num(*a.ms,"range");
        V aim=(q-p).unit();
        if(a.melee=="lance"){aim=(q-a.p).unit();p=collision_move(a.p,aim*(.7*(t-1)),a.r,me,t);}
        double d=dist(p,q);
        if(d>reach-.12||!los(p,q)||(shielded(e,p,t)&&a.melee!="pulseblade"))continue;
        double value=num(*a.ms,"damage")+(a.melee=="baton"?std::min(24.0,f[e].energy*.55):8);
        if(f[e].stagger>=t+1)value*=a.melee=="pilebunker"?2:1.25;
        if(e==target)value+=8;
        if(value>best.value){best={aim,false,true,e,value};}
      }
    }
    if(best.melee)return best;
    if(a.wcd>1||energy<num(*a.ws,"energy"))return best;
    double wind=num(*a.ws,"windup"),speed=num(*a.ws,"speed",1000);
    double range=a.weapon=="laser"?num(*a.ws,"range"):speed*num(*a.ws,"ttl");
    V origin=a.p;
    for(int t=1;t<=wind;t++){
      double s=a.speed*a.charge;
      if(mv.boost||a.dash>t)s=num(*a.bs,"speed");
      origin=collision_move(origin,mv.dir*s,a.r,me,t);
    }
    if(a.weapon=="laser")origin=collision_move(origin,mv.dir*a.speed,a.r,me,(int)wind+1);
    for(int e:enemies){
      double time=wind+1;V q=pred(e,time);
      for(int k=0;k<3;k++){time=wind+1+(a.weapon=="laser"?0:std::max(0.0,dist(origin,q)-f[e].r)/speed);q=pred(e,time);}
      if(a.weapon=="cannon"&&f[e].dash==0&&f[e].pull==0&&!(f[e].mwind>0&&f[e].melee=="lance"))
        q=f[e].p+(q-f[e].p)*.8;
      if(dist(origin,q)>range+f[e].r-.2||!los(origin,q,a.weapon=="laser"?.1:num(*a.ws,"radius")))continue;
      if(shielded(e,origin,(int)time))continue;
      double value=30+(e==target?18:0)+std::max(0.0,150-f[e].hp)*.08;
      if(f[e].stagger>time)value+=20;
      if(a.weapon=="shotgun")value*=clamp((7-dist(origin,q))/4,0,1);
      if(value>best.value)best={(q-origin).unit(),true,false,e,value};
    }
    return best;
  }
 public:
  Pilot(const J&o,J&m):obs(o),rules(o.at("rules")),memory(m){
    me=(int)num(o,"seat");ally=me^1;tick=(int)num(o,"tick");target=-1;
    auto&stage=rules.at("stage");ax=num(stage,"width")/2;ay=num(stage,"height")/2;
    zx=num(obs.at("zone"),"half_width");zy=num(obs.at("zone"),"half_height");
    for(auto&w:stage.at("cover").as_array())walls.push_back({pos(w),{num(w,"width")/2,num(w,"height")/2}});
    for(int i=0;i<4;i++){
      const J&p=obs.at("players").at(i);F&a=f[i];auto&l=p.at("loadout");auto&parts=rules.at("parts");
      a.p=pos(p);a.v={num(p,"vx"),num(p,"vy")};a.aim={num(p,"dx"),num(p,"dy")};a.hp=num(p,"hp");a.maxhp=num(p,"max_hp");
      a.barrier=num(p,"barrier");a.energy=num(p,"energy");a.capacity=num(p,"capacity");a.seat=i;a.team=(int)num(p,"team");a.out=p.at("out").as_bool();
      a.weapon=l.at("weapon").as_string();a.melee=l.at("melee").as_string();a.module=l.at("module").as_string();a.booster=l.at("booster").as_string();
      a.ws=&parts.at("weapon").at(a.weapon);a.ms=&parts.at("melee").at(a.melee);a.us=&parts.at("module").at(a.module);a.bs=&parts.at("booster").at(a.booster);
      const J&c=parts.at("chassis").at(l.at("chassis").as_string());double mass=0;
      for(auto&kv:l.as_object())mass+=num(parts.at(kv.first).at(kv.second.as_string()),"mass");
      a.r=num(c,"radius");a.speed=num(c,"speed")*(1-.18*mass/num(c,"load_limit"));a.charge=num(c,"charge_move");
      a.wcd=num(p,"weapon_cd");a.mcd=num(p,"melee_cd");a.ucd=num(p,"module_cd");a.bcd=num(p,"boost_cd");
      a.wind=num(p,"windup");a.mwind=num(p,"melee_windup");a.dash=num(p,"dash");a.shield=num(p,"shield");a.stagger=num(p,"stagger");a.immune=num(p,"stagger_immune");
      a.slow=num(p,"slow");a.pull=num(p,"pull_ticks");a.puller=num(p,"pulled_by",-1);a.strain=num(p,"strain");a.stability=num(p,"stability");
    }
    for(int i=0;i<4;i++)if(!f[i].out&&f[i].team!=f[me].team){
      enemies.push_back(i);if(target<0||f[i].hp+f[i].barrier<f[target].hp+f[target].barrier-.01)target=i;
    }
    for(auto&s:obs.at("shots").as_array()){
      int owner=(int)num(s,"owner");if(f[owner].team==f[me].team)continue;std::string kind=s.at("kind").as_string();
      if(kind=="slowfield"){
        if(num(s,"ttl")<18)fields.push_back({pos(s),2.6,75});
        continue;
      }
      const J&sp=rules.at("parts").at(kind=="hook"||kind=="missile"?"module":"weapon").at(kind);
      shots.push_back({pos(s),{num(s,"vx"),num(s,"vy")},num(sp,"radius"),num(sp,"damage",35),owner,(int)num(s,"ttl"),kind});
    }
    for(auto&z:obs.at("fields").as_array())if((int)num(z,"team")!=f[me].team)fields.push_back({pos(z),num(z,"radius"),(int)num(z,"ttl")});
    for(auto&p:obs.at("pickups").as_array())packs.push_back({pos(p),p.at("ready").as_bool(),(int)num(p,"next_tick",-1),p.at("kind").as_string()});
    predict();
  }
  J run(){
    if(target<0||self().out)return J::object{};
    navigate();Move mv=movement();Attack atk=attack(mv);F&a=self();
    if(atk.melee&&a.melee=="lance")mv.boost=false;
    bool activate=false;V drop=f[target].p;
    double spend=atk.melee?num(*a.ms,"energy"):atk.fire?num(*a.ws,"energy"):0;
    if(mv.boost)spend+=num(*a.bs,"energy");
    if(a.module=="shield"&&(a.shield>1||(a.ucd<=1&&a.energy>=num(*a.us,"energy")))){
      bool can_raise=a.ucd<=1&&a.shield<=1&&a.energy>=num(*a.us,"energy");
      auto path=trajectory(mv.dir,mv.boost,12,atk.fire);
      double risk=damage_risk(path,atk.aim,false),covered=damage_risk(path,atk.aim,can_raise);
      V defense=atk.aim;
      if(a.wind==0&&a.mwind==0){
        std::vector<V> faces;
        for(int e:enemies)faces.push_back((f[e].p-a.p).unit());
        for(const auto&s:shots)faces.push_back((s.p-a.p).unit());
        for(V face:faces){double r=damage_risk(path,face,can_raise);if(r+4<covered){covered=r;defense=face;}}
      }
      double shield_threshold=9;
      for(int e:enemies)if(f[e].module=="hook"&&f[e].ucd<35&&dist(a.p,f[e].p)<17&&a.hp>70)shield_threshold=22;
      if(risk-covered>shield_threshold){
        activate=can_raise;
        if(defense.dot(atk.aim)<.999){atk.aim=defense;atk.fire=false;atk.melee=false;spend=mv.boost?num(*a.bs,"energy"):0;}
        if(activate&&a.energy-spend<num(*a.us,"energy")&&mv.boost){mv.boost=false;spend-=num(*a.bs,"energy");}
        if(activate&&a.energy-spend<num(*a.us,"energy")){atk.fire=false;atk.melee=false;}
      }
    }else if(a.ucd<=1&&a.energy-spend>=num(*a.us,"energy",1e6)){
      if(a.module=="hook"||a.module=="missile")activate=dist(a.p,f[target].p)<(a.module=="hook"?12:18)&&los(a.p,f[target].p,.2)&&!shielded(target,a.p,5);
      if(a.module=="slowfield"){
        double best=-1;V choice=drop;
        for(int e:enemies)for(int t:{12,18}){
          V q=pred(e,t);V d=q-a.p;if(d.len()>13.9)q=a.p+d.unit()*13.9;
          q.x=clamp(q.x,-ax+.05,ax-.05);q.y=clamp(q.y,-ay+.05,ay-.05);
          double value=0;
          for(int j:enemies){
            for(int u:{12,18,24})value+=std::max(0.0,2.6-dist(q,pred(j,u)));
            if(dist(q,pred(j,12))<2.3&&f[j].energy<20)value+=2;
          }
          for(const J&z:obs.at("fields").as_array())if((int)num(z,"team")==a.team&&num(z,"ttl")>25&&dist(q,pos(z))<3)value*=.2;
          if(value>best){best=value;choice=q;}
        }
        drop=choice;activate=best>2.3;
      }
    }
    int mt=atk.melee?atk.target:(a.mwind>0?(int)num(memory,"melee_target",target):-1);
    memory=J{{"goal",vec(goal)},{"move",vec(mv.dir)},{"target",target},{"melee_target",mt}};
    return J{{"move",vec(mv.dir)},{"aim",vec(atk.aim)},{"target",vec(drop)},{"fire",atk.fire},{"melee",atk.melee},{"boost",mv.boost},{"activate",activate}};
  }
};
int main(){return me_step_worker::run([](const J&obs,J&memory){Pilot p(obs,memory);J action=p.run();return std::make_pair(action,memory);});}
