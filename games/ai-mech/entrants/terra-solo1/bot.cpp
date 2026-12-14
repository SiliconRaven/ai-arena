#include "include/step_worker.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

using J = mini_json::Json;
struct V {
  double x=0,y=0;
  V operator+(V b)const{return{x+b.x,y+b.y};}
  V operator-(V b)const{return{x-b.x,y-b.y};}
  V operator*(double s)const{return{x*s,y*s};}
  V operator/(double s)const{return{x/s,y/s};}
};
double dot(V a,V b){return a.x*b.x+a.y*b.y;}
double cross(V a,V b){return a.x*b.y-a.y*b.x;}
double len(V a){return std::sqrt(dot(a,a));}
V unit(V a){double d=len(a);return d>1e-9?a/d:V{};}
V perp(V a){return {-a.y,a.x};}
V pos(const J& j){return {j.at("x").as_double(),j.at("y").as_double()};}
double val(const J& j,const char* k,double def=0){return j.contains(k)&&!j.at(k).is_null()?j.at(k).as_double():def;}
int iv(const J& j,const char* k,int def=0){return int(val(j,k,def));}
struct Box {V p,h;};
struct P {
 int seat=0,team=0; bool out=false; V p,v,aim; double hp=0,maxhp=1,energy=0,barrier=0,rad=.62,speed=.19;
 int wc=0,mc=0,uc=0,bc=0,wind=0,mwind=0,dash=0,stagger=0,shield=0,slow=0;
 std::string weapon,melee,module,booster,chassis;
};
P player(const J& j,const J& parts){
 P p; p.seat=iv(j,"seat"); p.team=iv(j,"team"); p.out=j.at("out").as_bool();p.p=pos(j);
 p.v={val(j,"vx"),val(j,"vy")};p.aim=unit({val(j,"dx"),val(j,"dy")});p.hp=val(j,"hp");p.maxhp=val(j,"max_hp",1);
 p.energy=val(j,"energy");p.barrier=val(j,"barrier");p.wc=iv(j,"weapon_cd");p.mc=iv(j,"melee_cd");p.uc=iv(j,"module_cd");p.bc=iv(j,"boost_cd");
 p.wind=iv(j,"windup");p.mwind=iv(j,"melee_windup");p.dash=iv(j,"dash");p.stagger=iv(j,"stagger");p.shield=iv(j,"shield");p.slow=iv(j,"slow");
 const J& l=j.at("loadout");p.weapon=l.at("weapon").as_string();p.melee=l.at("melee").as_string();p.module=l.at("module").as_string();
 p.booster=l.at("booster").as_string();p.chassis=l.at("chassis").as_string();
 const J& c=parts.at("chassis").at(p.chassis);p.rad=val(c,"radius",.62);
 double mass=0;for(const char* slot:{"chassis","weapon","melee","module","booster","generator"})mass+=val(parts.at(slot).at(l.at(slot).as_string()),"mass");
 p.speed=val(c,"speed")*(1-.18*mass/val(c,"load_limit",42)); if(p.slow>0)p.speed*=.55;
 return p;
}
// Closed segment against an expanded rectangle.
bool intersects(V a,V b,const Box& box,double pad){
 double lo=0,hi=1;V d=b-a;
 for(int k=0;k<2;k++){
  double v=k?d.y:d.x, off=k?a.y-box.p.y:a.x-box.p.x, h=(k?box.h.y:box.h.x)+pad;
  if(std::abs(v)<1e-10){if(std::abs(off)>=h)return false;continue;}
  double t1=(-h-off)/v,t2=(h-off)/v;if(t1>t2)std::swap(t1,t2);
  lo=std::max(lo,t1);hi=std::min(hi,t2);if(lo>=hi)return false;
 }
 return lo<1 && hi>0;
}
bool clear(V a,V b,const std::vector<Box>& boxes,double pad=0){for(const auto& r:boxes)if(intersects(a,b,r,pad))return false;return true;}
V clamp_arena(V p,double x,double y){return {std::clamp(p.x,-x,x),std::clamp(p.y,-y,y)};}
// Shortest path in the visibility graph of inflated cover corners.
V waypoint(V start,V goal,const std::vector<Box>& boxes,double radius,double ax,double ay){
 if(clear(start,goal,boxes,std::max(0.0,radius-.035)))return goal;
 std::vector<V> n{start,goal};double cornerpad=radius+.23;
 for(const auto& b:boxes)for(int sx:{-1,1})for(int sy:{-1,1}){
  V q{b.p.x+sx*(b.h.x+cornerpad),b.p.y+sy*(b.h.y+cornerpad)};
  if(std::abs(q.x)>ax||std::abs(q.y)>ay)continue;
  bool inside=false;for(const auto& o:boxes)if(std::abs(q.x-o.p.x)<o.h.x+radius+.01&&std::abs(q.y-o.p.y)<o.h.y+radius+.01){inside=true;break;}
  if(!inside)n.push_back(q);
 }
 int N=n.size();std::vector<double>d(N,1e100);std::vector<int>prev(N,-1);std::vector<char>done(N);d[0]=0;
 for(int it=0;it<N;it++){
  int u=-1;for(int i=0;i<N;i++)if(!done[i]&&(u<0||d[i]<d[u]))u=i;
  if(u<0||d[u]>1e90||u==1)break;done[u]=1;
  for(int v=1;v<N;v++)if(!done[v]&&v!=u){double w=len(n[v]-n[u]);if(d[u]+w<d[v]&&clear(n[u],n[v],boxes,std::max(0.0,radius-.035))){d[v]=d[u]+w;prev[v]=u;}}
 }
 if(prev[1]<0)return goal;int v=1;while(prev[v]>0)v=prev[v];return n[v];
}
// The physical collider has a radius. A small clearance prevents a route
// grazing a corner that is mathematically clear but impossible to traverse.
bool nav_clear(V a,V b,const std::vector<Box>& boxes,double radius){
 double pad=radius+.08; V d=b-a;
 for(const auto& box:boxes){
  double x=a.x-box.p.x,y=a.y-box.p.y,hx=box.h.x+pad,hy=box.h.y+pad;
  if(std::abs(x)<hx&&std::abs(y)<hy){
   double gapx=hx-std::abs(x),gapy=hy-std::abs(y);
   double dx=(x>=0?d.x:-d.x),dy=(y>=0?d.y:-d.y);
   bool outx=gapx<.2 && (std::abs(x)>=box.h.x+radius+.003?dx>=-1e-8:dx>1e-5);
   bool outy=gapy<.2 && (std::abs(y)>=box.h.y+radius+.003?dy>=-1e-8:dy>1e-5);
   if(outx||outy)continue;
   return false;
  }
  if(intersects(a,b,box,pad))return false;
 }
 return true;
}
V free_goal(V goal,V start,const std::vector<Box>& boxes,double radius,double ax,double ay){
 double pad=radius+.10;
 for(int pass=0;pass<3;pass++)for(const auto& b:boxes){
  double x=goal.x-b.p.x,y=goal.y-b.p.y,hx=b.h.x+pad,hy=b.h.y+pad;
  if(std::abs(x)<hx&&std::abs(y)<hy){
   if(hx-std::abs(x)<hy-std::abs(y))goal.x=b.p.x+(x==0?(start.x>=b.p.x?1:-1):(x>0?1:-1))*(hx+.03);
   else goal.y=b.p.y+(y==0?(start.y>=b.p.y?1:-1):(y>0?1:-1))*(hy+.03);
   goal=clamp_arena(goal,ax,ay);
  }
 }
 return goal;
}

V waypoint_safe(V start,V goal,const std::vector<Box>& boxes,double radius,double ax,double ay){
 goal=free_goal(goal,start,boxes,radius,ax,ay);
 if(nav_clear(start,goal,boxes,radius))return goal;
 std::vector<V> n{start,goal};double cornerpad=radius+.23;
 for(const auto& b:boxes)for(int sx:{-1,1})for(int sy:{-1,1}){
  V q{b.p.x+sx*(b.h.x+cornerpad),b.p.y+sy*(b.h.y+cornerpad)};
  if(std::abs(q.x)>ax||std::abs(q.y)>ay)continue;
  bool inside=false;for(const auto& o:boxes)if(std::abs(q.x-o.p.x)<o.h.x+radius+.01&&std::abs(q.y-o.p.y)<o.h.y+radius+.01){inside=true;break;}
  if(!inside)n.push_back(q);
 }
 int N=n.size();std::vector<double>d(N,1e100);std::vector<int>prev(N,-1);std::vector<char>done(N);d[0]=0;
 for(int it=0;it<N;it++){
  int u=-1;for(int i=0;i<N;i++)if(!done[i]&&(u<0||d[i]<d[u]))u=i;
  if(u<0||d[u]>1e90||u==1)break;done[u]=1;
  for(int v=1;v<N;v++)if(!done[v]&&v!=u){double w=len(n[v]-n[u]);if(d[u]+w<d[v]&&nav_clear(n[u],n[v],boxes,radius)){d[v]=d[u]+w;prev[v]=u;}}
 }
 if(prev[1]<0)return goal;int v=1;while(prev[v]>0)v=prev[v];return n[v];
}

struct Shot{V p,v;std::string kind;int owner,ttl;};
struct Field{V p;double radius;int team,ttl;};
// Penalize trajectories that will intersect visible shots, fields or a locked attack.
double danger(V dir,double speed,const P& me,const std::vector<P>& ps,const std::vector<Shot>& shots,const std::vector<Field>& fields,const std::vector<Box>& boxes){
 V vel=dir*speed;double total=0;
 for(const auto& f:fields)if(f.team!=me.team&&f.ttl>0){
  double mind=std::min(len(me.p-f.p),len(me.p+vel*6-f.p));
  if(mind<f.radius+.8)total+=std::max(0.0,f.radius+.8-len(me.p+vel*5-f.p))*1.7;
 }
 for(const auto&s:shots){
  if(s.owner<0||s.owner>=(int)ps.size()||ps[s.owner].team==me.team)continue;
  if(s.kind=="slowfield"){
   if(s.ttl<=9){double sep=len(me.p+vel*std::max(1,s.ttl)-s.p);if(sep<3.15)total+=(3.15-sep)*2.2;}
   continue;
  }
  V r=s.p-me.p,rv=s.v-vel;double vv=dot(rv,rv);if(vv<1e-9)continue;
  double t=std::clamp(-dot(r,rv)/vv,0.0,double(std::min(9,s.ttl)));
  if(t<.05)continue;double near=len(r+rv*t),margin=me.rad+(s.kind=="cannon"?.32:s.kind=="hook"?.28:.22)+.35;
  if(near<margin && clear(s.p,me.p+vel*t,boxes,.04)){
   double weight=s.kind=="cannon"?9:s.kind=="hook"?7:s.kind=="missile"?5:3.5;
   total+=weight*(margin-near)/margin*(1.2-.04*t);
  }
 }
 for(const P&e:ps){if(e.out||e.team==me.team)continue;
  if(e.wind>0&&(e.weapon=="laser"||e.weapon=="cannon")){
   double d=len(e.p-me.p),t=e.wind+(e.weapon=="cannon"?d/3.:0.0);t=std::clamp(t,1.0,12.0);
   V origin=e.p+e.v*std::min(e.wind,4); V rel=me.p+vel*t-origin;
   double lateral=std::abs(cross(e.aim,rel));
   if(dot(rel,e.aim)>0 && lateral<me.rad+.25 && clear(origin,me.p+vel*t,boxes,.03)){
    total+=(e.weapon=="cannon"?8.0:5.0)*(me.rad+.25-lateral)/(me.rad+.25);
   }
  }
  if(e.mwind>0){
   double t=std::min(7,e.mwind);V ep=e.p+e.v*t;
   if(e.melee=="lance")ep=e.p+e.aim*(.7*t);
   V rel=me.p+vel*t-ep;double reach=e.melee=="pulseblade"?2.6:e.melee=="lance"?2.4:2.0;
   if(len(rel)<reach+.4&&dot(unit(rel),e.aim)>.6&&clear(ep,me.p+vel*t,boxes,0))total+=5*(reach+.4-len(rel));
  }
 }
 return total;
}
J step(const J& obs){
 const J& rules=obs.at("rules"),&parts=rules.at("parts"),&stage=rules.at("stage");
 const auto& pp=obs.at("players").as_array();std::vector<P> ps;for(const J& p:pp)ps.push_back(player(p,parts));
 int seat=iv(obs,"seat"),tick=iv(obs,"tick");const P& me=ps.at(seat);const P& ally=ps.at(seat^1);
 std::vector<Box> boxes;for(const J& c:stage.at("cover").as_array())boxes.push_back({pos(c),{val(c,"width")/2,val(c,"height")/2}});
 std::vector<Shot> shots;for(const J& s:obs.at("shots").as_array())shots.push_back({pos(s),{val(s,"vx"),val(s,"vy")},s.at("kind").as_string(),iv(s,"owner",-1),iv(s,"ttl")});
 std::vector<Field> fields;for(const J& f:obs.at("fields").as_array())fields.push_back({pos(f),val(f,"radius",2.6),iv(f,"team",-1),iv(f,"ttl")});
 int focus=-1,nearest=-1;double best=1e9,nearDist=1e9;
 for(const P& p:ps)if(!p.out&&p.team!=me.team){double h=p.hp/std::max(1.0,p.maxhp),d=len(p.p-me.p);
  if(h<best-1e-8||(std::abs(h-best)<1e-8&&(focus<0||p.seat<focus))){best=h;focus=p.seat;}
  if(d<nearDist){nearDist=d;nearest=p.seat;}
 }
 if(focus<0)return J::object{};
 int attack=focus;
 if(!clear(me.p,ps[focus].p,boxes,.12))for(const P& p:ps)if(!p.out&&p.team!=me.team&&clear(me.p,p.p,boxes,.12)){attack=p.seat;break;}
 const P& target=ps[attack];const P& primary=ps[focus];const P& close=ps[nearest];
 double dist=len(target.p-me.p),fd=len(primary.p-me.p);
 bool blocked=!clear(me.p,primary.p,boxes,.08);
 V delta=unit(primary.p-me.p);int sign=((tick/150+seat)%2)?1:-1;V tangent=perp(delta)*double(sign);
 V goal;
 if(blocked)goal=primary.p;
 else if(fd>15)goal=me.p+delta*(fd-12.5);
 else if(fd<9)goal=me.p-delta*(11-fd)+tangent*1.2;
 else goal=me.p+delta*((fd-12)*.35)+tangent*3;
 if(me.chassis=="heavy")goal=fd>2.3?primary.p:me.p;
 else if(nearDist<7.5){V away=unit(me.p-close.p);V home=ally.out?V{}:unit(ally.p-me.p);goal=me.p+unit(away+home*.28)*5;}
 double ax=val(stage,"width",36)/2-me.rad-.05,ay=val(stage,"height",24)/2-me.rad-.05;
 bool pickup_goal=false;double pickupScore=0;
 if(obs.contains("pickups"))for(const J& b:obs.at("pickups").as_array()){
  V q=pos(b);double d=len(q-me.p);std::string k=b.at("kind").as_string();
  double value=k=="repair"?std::min(90.0,me.maxhp-me.hp):std::max(0.0,70-me.barrier);
  if(value<25||d>11)continue;
  bool ready=b.at("ready").as_bool();double nt=val(b,"next_tick",1e9);
  if(!ready&&(nt>tick+d/std::max(.1,me.speed)+5||nt>750))continue;
  double ad=ally.out?1e9:len(q-ally.p);double allyNeed=k=="repair"?ally.maxhp-ally.hp:70-ally.barrier;
  if(k=="repair"&&!ally.out&&allyNeed>25){
   bool myUrgent=me.maxhp-me.hp>=60,allyUrgent=ally.maxhp-ally.hp>=60;
   if(allyUrgent&&!myUrgent&&!(ad>14&&d<5))continue;
   if(myUrgent==allyUrgent&&(ad<d-.05||(std::abs(ad-d)<=.05&&ally.seat<me.seat)))continue;
  }else if(ad+1.4<d&&allyNeed>25)continue;
  if(nearDist<4&&len(q-close.p)<nearDist)continue;
  double score=value/(d+3);if(score>pickupScore&&score>4.2){pickupScore=score;goal=q;pickup_goal=true;}
 }
 double zoneX=val(stage,"width",36)/2,zoneY=val(stage,"height",24)/2;bool urgentZone=false;
 if(obs.contains("zone")){
  const J& z=obs.at("zone");double hx=std::max(1.0,val(z,"half_width",18)-(tick>650?1.4:.65));
  double hy=std::max(1.0,val(z,"half_height",12)-(tick>650?1.2:.65));
  zoneX=val(z,"half_width",18);zoneY=val(z,"half_height",12);
  goal=clamp_arena(goal,hx,hy);
  if(tick>=700&&(std::abs(me.p.x)>zoneX-1.55||std::abs(me.p.y)>zoneY-1.55)){
   urgentZone=true;pickup_goal=false;
   goal=clamp_arena(me.p,std::max(1.0,zoneX-2.3),std::max(1.0,zoneY-2.1));
  }
 }
 goal=clamp_arena(goal,ax,ay);
 V wp=urgentZone?waypoint_safe(me.p,goal,boxes,me.rad,ax,ay):waypoint(me.p,goal,boxes,me.rad,ax,ay);V desired=unit(wp-me.p);
 if(len(wp-me.p)<.12)desired={0,0};
 std::vector<V> dirs{desired,V{0,0}};const double pi=3.14159265358979323846;
 for(int i=0;i<24;i++){double a=2*pi*i/24;dirs.push_back({std::cos(a),std::sin(a)});}
 V move=desired;bool boost=false;double bestScore=-1e100;
 double baseSpeed=me.dash>0?val(parts.at("booster").at(me.booster),"speed",.56):me.speed;
 if(me.wind>1&&me.dash<=0)baseSpeed*=val(parts.at("chassis").at(me.chassis),"charge_move",.5);
 bool canBoost=me.bc<=1&&me.dash==0&&me.energy>=31&&me.mwind==0;
 for(int doBoost=0;doBoost<=int(canBoost);doBoost++)for(V dir:dirs){
  if(doBoost&&len(dir)<.1)continue;
  double speed=doBoost?val(parts.at("booster").at(me.booster),"speed",.56):baseSpeed;
  double align=dot(dir,desired);double score=2.2*align;
  if(len(desired)<.1)score-=1.0*len(dir);
  V end=me.p+dir*speed*4;
  if(urgentZone?!nav_clear(me.p,end,boxes,me.rad):!clear(me.p,end,boxes,std::max(0.0,me.rad-.025)))score-=5;
  if(std::abs(end.x)>ax||std::abs(end.y)>ay)score-=4;
  if(urgentZone){
   double excess=std::max(0.0,std::abs(end.x)-(zoneX-1.0))+std::max(0.0,std::abs(end.y)-(zoneY-.9));
   score-=12*excess;
  }
  if(!ally.out&&len(end-ally.p)<me.rad+ally.rad+.08)score-=2;
  score-=danger(dir,speed,me,ps,shots,fields,boxes);
  if(doBoost)score-=2.0;
  if(me.wind>0&&me.weapon=="laser"){
   V future=target.p+target.v*std::min(3,me.wind)-me.p-dir*speed*std::min(3,me.wind);
   score-=.65*std::abs(cross(me.aim,future));
  }
  if(score>bestScore){bestScore=score;move=dir;boost=doBoost;}
 }
 // Spend dash to race an available pack or cross open ground, while retaining a combat reserve.
 if(!boost&&canBoost&&pickup_goal&&len(goal-me.p)>5&&nearDist>8&&me.energy>45&&clear(me.p,me.p+move*3,boxes,me.rad))boost=true;
 V attackVector=target.p-me.p;double aimtime=0,ownMove=0;const J& gun=parts.at("weapon").at(me.weapon);
 if(me.weapon=="laser"){aimtime=4;ownMove=me.speed*2.5;}
 else if(me.weapon=="cannon"){aimtime=4+dist/val(gun,"speed",3);ownMove=me.speed*2;}
 else {aimtime=dist/std::max(.1,val(gun,"speed",1.3));ownMove=0;}
 if(me.weapon=="laser"||me.weapon=="cannon"){
  int dashTicks=boost?4:std::min(4,std::max(0,me.dash-1));
  double ds=val(parts.at("booster").at(me.booster),"speed",.56);
  double charge=val(parts.at("chassis").at(me.chassis),"charge_move",.5);
  if(me.weapon=="laser")ownMove=ds*dashTicks+me.speed*(std::max(0,3-dashTicks)*charge+(dashTicks<4?1:0));
  else ownMove=ds*dashTicks+me.speed*std::max(0,4-dashTicks)*charge;
 }
 V enemyv=target.stagger>aimtime?V{}:target.v;aimtime=std::clamp(aimtime,0.0,15.0);
 V predicted=target.p+enemyv*aimtime;V firingOrigin=me.p+move*ownMove;V aim=predicted-firingOrigin;
 bool shielded=target.shield>aimtime&&dot(unit(me.p-target.p),target.aim)>.45;
 double range=me.weapon=="laser"?val(gun,"range",24):val(gun,"speed",1.3)*val(gun,"ttl",20);
 if(me.weapon=="shotgun")range=5.6;
 bool fire=dist<range-.3&&!shielded&&clear(firingOrigin,predicted,boxes,me.weapon=="cannon"?.24:.1);
 bool melee=false;
 if(me.mc<=1&&me.energy>14&&me.wind==0&&me.mwind==0&&clear(me.p,target.p,boxes,0)){
  V future=target.p+target.v*6-me.p;
  bool targetShield=target.shield>7&&dot(unit(me.p-target.p),target.aim)>.45;
  if(me.melee=="lance"&&!targetShield&&len(future)<5.7&&dist<5.9){
   melee=true;aim=future;boost=false;
  }else if(me.melee=="pilebunker"&&!targetShield&&target.stagger>=8&&dist<3.0){
   melee=true;aim=target.p-me.p;move=unit(aim);boost=false;
  }else if(me.melee=="pulseblade"&&dist<2.8){
   melee=true;aim=future;move=unit(future);boost=false;
  }else if(me.melee=="baton"&&!targetShield&&dist<2.2){
   melee=true;aim=future;move=unit(future);boost=false;
  }
 }
 bool activate=false;V fieldTarget=target.p;
 if(me.uc<=1&&me.energy>=30&&me.module=="slowfield"&&dist<13.7){
  double t=std::min(10.0,double(std::max(0,12-target.stagger)));
  V drift=target.v*t;if(len(drift)>2.5)drift=unit(drift)*2.5;
  fieldTarget=clamp_arena(target.p+drift,val(stage,"width",36)/2-.01,val(stage,"height",24)/2-.01);
  V to=fieldTarget-me.p;if(len(to)>13.9)fieldTarget=me.p+unit(to)*13.9;
  bool covered=false;for(const auto&f:fields)if(f.team==me.team&&len(fieldTarget-f.p)<2.4)covered=true;
  for(const auto& s:shots)if(s.kind=="slowfield"&&s.owner>=0&&s.owner<(int)ps.size()&&ps[s.owner].team==me.team&&len(fieldTarget-s.p)<3.2)covered=true;
  if(!ally.out&&ally.module=="slowfield"&&ally.uc<=1&&ally.energy>=30&&len(target.p-ally.p)<13.2&&(seat&1))covered=true;
  activate=!covered;
 }else if(me.module=="shield"){
  // Face the actual incoming shot or the shooter about to discharge.
  double worst=0;V shieldAim;
  for(const Shot& s:shots){
   if(s.owner<0||s.owner>=(int)ps.size()||ps[s.owner].team==me.team||s.kind=="slowfield")continue;
   V r=s.p-me.p,rv=s.v-move*baseSpeed;double vv=dot(rv,rv);if(vv<1e-9)continue;
   double t=-dot(r,rv)/vv;if(t<0||t>8||t>s.ttl)continue;
   double margin=me.rad+.45,sep=len(r+rv*t);if(sep>margin||!clear(s.p,me.p,boxes,.04))continue;
   double w=s.kind=="cannon"?8:s.kind=="hook"?6:s.kind=="missile"?4:3;
   double score=w*(1-sep/margin)/(1+.05*t);
   if(score>worst){worst=score;shieldAim=s.p-me.p;}
  }
  for(const P& e:ps)if(!e.out&&e.team!=me.team&&e.wind>0&&(e.weapon=="laser"||e.weapon=="cannon")){
   V r=me.p+move*baseSpeed*e.wind-(e.p+e.v*e.wind);double distance=len(r);
   double side=std::abs(cross(e.aim,r)),margin=me.rad+.3;
   if(dot(r,e.aim)>0&&side<margin&&clear(e.p,me.p,boxes,.04)){
    double score=(e.weapon=="cannon"?8:5)*(1-side/margin)/(1+.03*distance);
    if(score>worst){worst=score;shieldAim=e.p-me.p;}
   }
  }
  if(worst>1.2&&(me.uc<=1||me.shield>1)){
   bool canFace=me.wind==0&&me.mwind==0;
   bool alreadyFacing=dot(me.aim,unit(shieldAim))>.50;
   if(canFace||alreadyFacing){
    if(me.uc<=1&&me.energy>=19){activate=true;boost=false;}
    if(activate||me.shield>1){aim=shieldAim;fire=false;melee=false;}
   }
  }
 }else if(me.uc<=1&&(me.module=="missile"||me.module=="hook")&&dist<(me.module=="hook"?12:20)&&clear(me.p,target.p,boxes,.2)&&!shielded)activate=true;
 if(len(aim)<1e-6)aim=target.p-me.p;
 // When bodies are already almost touching, slide or back away a little.
 // A tiny overlap from numerical rounding otherwise prevents both mechs moving.
 for(const P& other:ps){
  if(other.seat==seat||other.out)continue;
  V offset=me.p-other.p;double d=len(offset),limit=me.rad+other.rad+.15;
  if(d<limit&&d>1e-6){
   V away=offset/d;double radial=dot(move,away);
   if(radial<0)move=move-away*radial;
   if(d<me.rad+other.rad+.08)move=move+away*.15;
  }
 }
 return J{{"move",J::array{move.x,move.y}},{"aim",J::array{aim.x,aim.y}},{"target",J::array{fieldTarget.x,fieldTarget.y}},
          {"fire",fire&&!melee},{"melee",melee},{"activate",activate},{"boost",boost}};
}
int main(){return me_step_worker::run_policy(step);}
