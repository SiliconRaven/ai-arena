// AI Chain Arena / chain-0.3 -- receding-horizon chain-ball controller.
// Only public, already-rotated observation geometry is used for navigation.
// No threads, filesystem access, random sampling, or non-protocol stdout.
#include <iostream>
#include <queue>
#include <array>
#include <ctime>
#include "engine.hpp"
using namespace chain;
using namespace std;
constexpr double PI=3.14159265358979323846;
Vec2 limitv(Vec2 v,double m=1){double l=length(v); return l>m?v*(m/l):v;}
Vec2 rotv(Vec2 p,double a){return {p.x*cos(a)-p.y*sin(a),p.x*sin(a)+p.y*cos(a)};}
// Rebuild a referee state from the public observation. Hidden timers are
// estimated separately, never carried over as if a predicted hit really happened.
Engine parse_engine(const chain_json::Value&o,const Rules&r){
 Engine e;e.rules=r;e.tick=o.get_int("tick");e.arena_radius=o.get_number("arena_radius",14);
 auto shapes=[&](const char*key,vector<Platform>&out){if(auto a=o.find(key);a&&a->is_array())for(auto&p:a->arr_val)out.push_back({p.get_string("kind","circle"),p.get_string("role","pit"),p.get_number("x"),p.get_number("y"),p.get_number("r"),p.get_number("hx"),p.get_number("hy"),p.get_number("ux",1),p.get_number("uy")});};
 shapes("platforms",e.platforms);shapes("pits",e.pits);
 if(auto a=o.find("pillars");a&&a->is_array())for(auto&p:a->arr_val)e.pillars.push_back({p.get_number("x"),p.get_number("y"),p.get_number("r")});
 if(auto a=o.find("walls");a&&a->is_array())for(auto&p:a->arr_val)e.walls.push_back({p.get_number("x1"),p.get_number("y1"),p.get_number("x2"),p.get_number("y2"),p.get_number("r")});
 if(auto a=o.find("players");a&&a->is_array())for(auto&p:a->arr_val){PlayerState s;s.seat=p.get_int("seat");s.team=p.get_int("team");s.alive=p.get_bool("alive");s.pos={p.get_number("x"),p.get_number("y")};s.vel={p.get_number("vx"),p.get_number("vy")};s.hp=p.get_number("hp",100);s.stamina=p.get_number("stamina",100);s.stance=p.get_number("stance",.5);s.slipping=p.get_bool("slipping");s.slip_timer=s.slipping?6:0;e.players.push_back(s);}
 if(auto a=o.find("balls");a&&a->is_array())for(auto&b:a->arr_val){int i=b.get_int("owner_seat");if(i<0||i>=int(e.players.size()))continue;auto&s=e.players[i];s.ball_pos={b.get_number("x"),b.get_number("y")};s.ball_vel={b.get_number("vx"),b.get_number("vy")};s.ball_z=b.get_number("z",.65);s.ball_vz=b.get_number("vz");s.embed_state=b.get_string("embed","air");s.extract_progress=b.get_number("extract");
 if(auto w=b.find("wrap");w&&w->is_array())for(auto&p:w->arr_val)if(p.is_array()&&p.arr_val.size()>1)s.chain_wrap.push_back({p.arr_val[0].num_val,p.arr_val[1].num_val});
 }
 e.hit_cooldowns.assign(e.players.size(),vector<int>(e.players.size()));return e;
}
double clearance(const Engine&e,Vec2 p){double d=30;for(auto&o:e.pillars)d=min(d,length(p-Vec2{o.x,o.y})-o.r-.82);for(auto&o:e.walls)d=min(d,length(p-closest_on_segment(p,{o.x1,o.y1},{o.x2,o.y2}))-o.r-.82);return d;}
// Clearance-aware grid routing, refreshed on shrink/collapse. Bridges are
// handled by Engine::ground_margin, so pits under bridges remain traversable.
template<int N>struct NavigationGrid{
 static constexpr double H=32.0/(N-1);array<float,N*N>margin{},clear{},dist{},center{};array<int,N*N>parent{};vector<int>valid;Vec2 goal{};int last=-999,obcount=-1;
 Vec2 pos(int i)const{return {(i%N-N/2)*H,(i/N-N/2)*H};}
 int index(Vec2 p)const{int x=clamp(int(round(p.x/H))+N/2,0,N-1),y=clamp(int(round(p.y/H))+N/2,0,N-1);return y*N+x;}
 bool good(int i)const{return margin[i]>(N==81?.23:.05)&&clear[i]>(N==81?.07:.015);}
 int nearest(Vec2 p)const{int idx=index(p);if(good(idx))return idx;double best=1e9;for(int i:valid){double d=len2(pos(i)-p);if(d<best){best=d;idx=i;}}return idx;}
 void dijkstra(int source,array<float,N*N>&d,bool save=false){d.fill(1e8);priority_queue<pair<float,int>,vector<pair<float,int>>,greater<pair<float,int>>>q;d[source]=0;q.push({0,source});if(save)parent.fill(-1);
 while(!q.empty()){auto [cost,i]=q.top();q.pop();if(cost>d[i]+.0001)continue;int x=i%N,y=i/N;for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++){if(!dx&&!dy)continue;int xx=x+dx,yy=y+dy,j=yy*N+xx;if(xx<0||xx>=N||yy<0||yy>=N||!good(j))continue;if(N==81&&dx&&dy&&(!good(y*N+xx)||!good(yy*N+x)))continue;float step=H*(dx&&dy?1.41421356:1)*(1+.16/(margin[j]+.15)+.07/(clear[j]+.15));float nd=cost+step;if(nd<d[j]){d[j]=nd;if(save)parent[j]=i;q.push({nd,j});}}}
 }
 void update(const Engine&e,int seat){if(e.tick-last<5&&obcount==int(e.pillars.size()+e.walls.size()))return;last=e.tick;obcount=e.pillars.size()+e.walls.size();valid.clear();for(int i=0;i<N*N;i++){Vec2 p=pos(i);margin[i]=e.ground_margin(p);clear[i]=clearance(e,p);if(good(i))valid.push_back(i);}if(valid.empty())return;
 dijkstra(nearest({0,0}),center);dijkstra(nearest(e.players[seat].pos),dist);
 double bs=-1e30;int bi=nearest({0,0});for(int i:valid){if(dist[i]>1e6||center[i]>1e6)continue;Vec2 p=pos(i);double nf=30;for(auto&f:e.players)if(f.alive&&f.team!=e.players[seat].team)nf=min(nf,length(f.pos-p));double sc=-.10*dist[i]-.75*center[i]-1.1*max(0.,length(p)-2.5)+1.0*min(2.f,margin[i])-.6*max(0.,.8-clear[i]);if(length(e.players[seat].pos)<6)sc-=.7*abs(nf-4.0);if(sc>bs){bs=sc;bi=i;}}
 goal=pos(bi);dijkstra(bi,dist,true);
 }
 double potential(Vec2 p)const{
 double xx=p.x/H+N/2,yy=p.y/H+N/2;int x=int(floor(xx)),y=int(floor(yy));
 if(x>=0&&x<N-1&&y>=0&&y<N-1){int i=y*N+x;if(good(i)&&good(i+1)&&good(i+N)&&good(i+N+1)&&dist[i]<1e5&&dist[i+1]<1e5&&dist[i+N]<1e5&&dist[i+N+1]<1e5){double fx=xx-x,fy=yy-y;return (1-fy)*((1-fx)*dist[i]+fx*dist[i+1])+fy*((1-fx)*dist[i+N]+fx*dist[i+N+1]);}}
 int i=nearest(p);return min(100.,double(dist[i]))+length(pos(i)-p)*2;
 }
 Vec2 waypoint(const Engine&e,Vec2 p)const{
 int i=nearest(p);array<Vec2,10>path;int count=1;path[0]=pos(i);double d=0;
 for(int k=0;k<9&&parent[i]>=0;k++){int j=parent[i];d+=length(pos(i)-pos(j));i=j;path[count++]=pos(i);if(d>1.5)break;}
 if(N==81)return path[count-1];
 for(int k=count-1;k>=0;k--){Vec2 delta=path[k]-p;int samples=max(1,int(ceil(length(delta)/.10)));bool visible=true;for(int j=1;j<=samples;j++){Vec2 q=p+delta*(double(j)/samples);if(!e.is_on_ground(q)||clearance(e,q)<-.005){visible=false;break;}}if(visible)return path[k];}
 return p;
 }
};
struct Navigator{
 NavigationGrid<81>coarse;NavigationGrid<161>fine;bool refined=false;double corridor=1;Vec2 goal{};
 void update(const Engine&e,int seat){coarse.update(e,seat);auto&m=e.players[seat];bool disconnected=coarse.center[coarse.nearest(m.pos)]>1e6;refined=disconnected&&(refined||(e.tick>240&&length(m.pos)<7.0&&e.arena_radius-length(m.pos)<2.0));corridor=1;if(refined){fine.update(e,seat);int i=fine.nearest(m.pos);for(int k=0;k<15;k++){corridor=min(corridor,double(fine.margin[i]));if(fine.parent[i]<0)break;i=fine.parent[i];}}goal=refined?fine.goal:coarse.goal;}
 double potential(Vec2 p)const{return refined?fine.potential(p):coarse.potential(p);}
 Vec2 waypoint(const Engine&e,Vec2 p)const{return refined?fine.waypoint(e,p):coarse.waypoint(e,p);}
}nav;
// A small policy library is searched, not just one fixed impulse:
// 0 coast, 1 lead/velocity-corrected attack, 2 reel, 3 orbit,
// 4 recoil brake, 5 final-circle inward recoil.
struct Weapon{int type=0,target=-1;double power=0,lead=.2,brake=.2,angle=0,stance=1;};
Action weapon_action(const Engine&e,int seat,const Weapon&w){Action a;a.stance=w.stance;const auto&m=e.players[seat];if(m.embed_state!="air"){a.stance=1;a.reel_power=w.type==6?0:1;return a;}if(w.type==2){a.reel_power=w.power;return a;}if(w.type==4||w.type==5){Vec2 d=normalize(w.type==5?m.pos:m.vel);a.whip_x=d.x;a.whip_y=d.y;a.whip_power=w.power;return a;}if(w.type==1&&w.target>=0&&e.players[w.target].alive){auto&f=e.players[w.target];Vec2 delta=f.pos+f.vel*w.lead-m.ball_pos-m.ball_vel*w.brake;Vec2 dir=rotv(normalize(delta),w.angle);a.whip_x=dir.x;a.whip_y=dir.y;a.whip_power=w.power;}else if(w.type==3){Vec2 rel=m.ball_pos-m.pos;Vec2 dir=normalize(Vec2{-rel.y,rel.x}*(w.angle<0?-1.:1.)-m.ball_vel*.08);a.whip_x=dir.x;a.whip_y=dir.y;a.whip_power=w.power;}
 return a;}
Vec2 movement(const Engine&e,int seat,const Action&a){auto&m=e.players[seat];Vec2 wp=nav.waypoint(e,m.pos);bool finalCenter=e.arena_radius<3&&clearance(e,{0,0})>.05;if(finalCenter)wp={0,0};double maxspeed=lerp(5.6,2.0,a.stance);Vec2 desired=limitv((wp-m.pos)*3.,maxspeed);if(finalCenter)desired=limitv(-m.pos*3.,maxspeed);else if(length(nav.goal-m.pos)<1.5)desired=limitv((nav.goal-m.pos)*2.,maxspeed);
 double stance=m.stance+clamp_val(a.stance-m.stance,-.2,.2),drag=lerp(4.2,10.5,stance),accel=lerp(30.,24.,stance);if(m.slipping){drag=.65;accel=15.6;}
 Vec2 force={-a.whip_x*a.whip_power*72,-a.whip_y*a.whip_power*72};if(a.reel_power>0&&m.embed_state=="air")force+=normalize(m.ball_pos-m.pos)*a.reel_power*85;
 Vec2 mv=(desired*drag+(desired-m.vel)*5.-force/1.225)/accel;return limitv(mv);}
Action enemy_action(const Engine&e,int i){Action a;a.stance=max(.85,e.players[i].stance);auto&m=e.players[i];if(!m.alive)return a;if(m.embed_state!="air"){a.reel_power=1;return a;}int target=-1;double bd=1e9;for(int j=0;j<int(e.players.size());j++)if(e.players[j].alive&&e.players[j].team!=m.team){double d=len2(e.players[j].pos-m.pos);if(d<bd){bd=d;target=j;}}
 Vec2 mv=normalize(-m.pos,{0,0});if(target>=0){auto&f=e.players[target];if(bd<90&&m.stamina>10){Vec2 d=normalize(f.pos+f.vel*.15-m.ball_pos-m.ball_vel*.2);a.whip_x=d.x;a.whip_y=d.y;a.whip_power=.78;}if(e.ground_margin(m.pos)>1.3){if(bd>20)mv=normalize(f.pos-m.pos);else mv={0,0};}}a.move_x=mv.x;a.move_y=mv.y;if(m.ball_z<-.2){a.whip_power=0;a.reel_power=.5;a.stance=1;}return a;}
struct Planner{
 Engine prev,predicted;bool have=false;Action lastAction;int seat=0;clock_t started;int sims=0;vector<Action> observed;int escapeUsed=0;
 bool extract_threat(const Engine&e)const{auto&m=e.players[seat];for(auto&b:e.players)if(b.alive&&b.team!=m.team&&b.embed_state=="air"&&(b.ball_z>=-.65||b.ball_z+b.ball_vz*.25>=-.65)){Vec2 r=b.ball_pos-m.pos,v=b.ball_vel-m.vel;double d=length(r);if(d>7||d<.01)continue;double closing=-dot(r,v)/d,t=clamp_val(-dot(r,v)/max(1.,len2(v)),0.,.4);if(closing>4&&length(r+v*t)<2.4)return true;}return false;}
 // Fit observed opponent expenditure and acceleration with one-tick referee
 // simulations. A second, aggressive tracking model guards against surprises.
 void infer(const Engine&e){
 observed.assign(e.players.size(),Action{});if(!have)return;
 vector<Action> base(e.players.size());for(int i=0;i<int(base.size());i++)base[i]=i==seat?lastAction:enemy_action(prev,i);
 for(int i=0;i<int(e.players.size());i++)if(i!=seat&&e.players[i].alive){auto&p=prev.players[i];auto&c=e.players[i];if(!p.alive)continue;double cost=p.stamina-c.stamina;double stance=c.stance;double drag=c.slipping?.65:lerp(4.2,10.5,stance),accel=c.slipping?15.6:lerp(30.,24.,stance);double q=1-drag*.0125,D=pow(q,4),C=accel*.0125*q*(1-D)/(1-q);Vec2 rel=normalize(p.ball_pos-p.pos);vector<Action>opts;
  for(double reel:{0.,.4,.8,1.}){double wp=clamp_val((cost-1.1*reel)/3.,0.,1.);if(cost<.01&&reel>.01)continue;if(p.embed_state!="air"){wp=0;if(cost>0)reel=clamp_val(cost/1.1,0.,1.);}Vec2 force=(c.ball_vel/(p.ball_z<.04?.72:.9876)-p.ball_vel)*1.175+rel*(4.25*reel);Action a;a.stance=stance;a.whip_power=wp;a.reel_power=reel;Vec2 wd=normalize(force);a.whip_x=wd.x;a.whip_y=wd.y;opts.push_back(a);}
  Action heuristic=enemy_action(prev,i);heuristic.stance=stance;opts.push_back(heuristic);Action idle;idle.stance=stance;opts.push_back(idle);
  double best=1e30;Action bestA;
  for(auto a:opts){Vec2 impulse=(rel*(4.25*a.reel_power)-Vec2{a.whip_x,a.whip_y}*(3.6*a.whip_power))/1.225;Vec2 mv=limitv((c.vel-(p.vel+impulse)*D)/max(.01,C));a.move_x=mv.x;a.move_y=mv.y;auto acts=base;acts[i]=a;Engine test=prev;test.step(acts);auto&t=test.players[i];double loss=len2(t.pos-c.pos)*30+len2(t.vel-c.vel)+len2(t.ball_pos-c.ball_pos)*8+len2(t.ball_vel-c.ball_vel)*.6+pow(t.ball_z-c.ball_z,2)*5+pow(t.stamina-c.stamina,2);if(loss<best){best=loss;bestA=a;}}
  observed[i]=bestA;
 }
 }
 Action predict_enemy(const Engine&e,int i,int model,int step)const{
 if(model==0||!have)return enemy_action(e,i);
 auto&m=e.players[i];Action a=observed[i];if(!m.alive)return a;if(m.embed_state!="air"){a.whip_power=0;a.reel_power=1;a.stance=1;return a;}
 if(model==2){a.whip_power=0;a.reel_power=0;}
 if(step>4&&a.whip_power>.01){int target=-1;double best=1e9;Vec2 dir={a.whip_x,a.whip_y};for(int j=0;j<int(e.players.size());j++)if(e.players[j].alive&&e.players[j].team!=m.team){Vec2 delta=e.players[j].pos-m.ball_pos;double loss=length(delta)*(1.1-dot(normalize(delta),dir));if(loss<best){best=loss;target=j;}}if(target>=0&&best<3){Vec2 aim=normalize(e.players[target].pos+e.players[target].vel*.15-m.ball_pos-m.ball_vel*.16);a.whip_x=aim.x;a.whip_y=aim.y;}}
 if(e.ground_margin(m.pos+m.vel*.2)<.5){Vec2 mv=normalize(-m.pos-m.vel*.4);a.move_x=mv.x;a.move_y=mv.y;a.stance=1;}
 return a;
 }
 // Advance actual estimated cooldowns only once; create new ones only when
 // public HP really decreased. False predicted invulnerability is dangerous.
 void history(Engine&e){if(!have)return;
 e.hit_cooldowns=prev.hit_cooldowns;for(auto&row:e.hit_cooldowns)for(auto&v:row)v=max(0,v-1);
 for(int i=0;i<int(e.players.size());i++){auto&m=e.players[i];auto&p=prev.players[i];auto&pred=predicted.players[i];m.last_attacker=p.last_attacker;m.last_hit_tick=p.last_hit_tick;m.last_toucher=p.last_toucher;m.last_touch_tick=p.last_touch_tick;m.kills=p.kills;
 if(m.slipping)m.slip_timer=pred.slipping?pred.slip_timer:(p.slipping?max(1,p.slip_timer-1):6);else m.slip_timer=0;
 if(p.hp>m.hp+.001){int who=-1;double best=3.2;for(int j=0;j<int(e.players.size());j++)if(j!=i&&prev.players[j].alive&&prev.players[j].team!=p.team){auto&b=prev.players[j];double d=min(length(p.pos-closest_on_segment(p.pos,b.ball_pos,e.players[j].ball_pos)),length(m.pos-closest_on_segment(m.pos,b.ball_pos,e.players[j].ball_pos)));if(d<best){best=d;who=j;}}
 if(who>=0){e.hit_cooldowns[who][i]=e.rules.hit_cooldown_ticks;m.last_attacker=who;m.last_hit_tick=e.tick;if(m.slipping)m.slip_timer=8;}}
 if(pred.last_touch_tick==e.tick&&pred.last_toucher>=0){int j=pred.last_toucher;if(length(e.players[j].ball_pos-m.pos)<2.5||length(e.players[j].pos-m.pos)<2.1){m.last_toucher=j;m.last_touch_tick=e.tick;}}
 }
 }
 // Survival, stopping room, health preservation, control, energy reserve,
 // and confirmed simulated attacks. Energy has rising marginal value near zero.
 double value(const Engine&e,const Engine&start,int step)const{const auto&m=e.players[seat];const auto&m0=start.players[seat];if(!m.alive)return -10000+step*3;
 int living=0;for(auto&p:start.players)if(p.alive)living++;
 double score=(m.hp-m0.hp)*(living>2?4.8:3.2)+.12*(m.stamina-m0.stamina)+10.*log((m.stamina+10.)/(m0.stamina+10.));score-=4.0*(e.arena_radius<3&&clearance(e,{0,0})>.05?length(m.pos)*2.:nav.potential(m.pos));double margin=e.ground_margin(m.pos);double nf=30;for(auto&f:e.players)if(f.alive&&f.team!=m.team)nf=min(nf,length(f.pos-m.pos));double safeMargin=nf>7?.65:nf>5?1.0:1.5;if(nav.refined)safeMargin=min(safeMargin,max(.3,nav.corridor+.1));score-=10*pow(max(0.,safeMargin-margin),2);score+=min(margin,2.)*.7;double clr=clearance(e,m.pos);score-=(nf<6?14.:3.)*pow(max(0.,(nf<6?1.0:.5)-clr),2);
 Vec2 future=m.pos+m.vel*(m.slipping?min(.65,length(m.vel)/32.):.15);double fm=e.ground_margin(future);double targetMargin=nav.refined&&!m.slipping?max(.25,min(1.,nav.corridor+.1)):1.;score-=65*pow(max(0.,targetMargin-fm),2);if(m.slipping)score-=8+max(0.,2-margin)*14+max(0.,length(m.vel)-5.)*2;
 if(m.embed_state!="air")score-=1.0*(1-m.extract_progress);
 if(m.ball_z<-.1)score-=8+min(4.,-m.ball_z)*4;
 score-=max(0.,length(m.vel)-5.)*3;
 for(int i=0;i<int(e.players.size());i++)if(i!=seat&&start.players[i].alive&&start.players[i].team!=m.team){auto&f=e.players[i];auto&f0=start.players[i];if(!f.alive){score+=90;if(f.last_attacker==seat||f.last_toucher==seat)score+=90;continue;}score+=(f0.hp-f.hp)*(living>2?1.35:1.7);double d=length(f.pos-m.pos);if(d<2.3)score-=max(0.,2.3-d)*4;
 if(f.embed_state=="air"&&f.ball_z>=-.65){Vec2 r=f.ball_pos-m.pos,v=f.ball_vel-m.vel;double vv=len2(v),rd=length(r);if(vv>16&&rd<8){double closing=-dot(r,v)/max(.1,rd),t=clamp_val(-dot(r,v)/vv,0.,.35),miss=length(r+v*t);if(closing>4&&miss<2.5){double risk=8*pow(2.5-miss,2)*min(1.,closing/12)*(1-t/.5);Vec2 behind=m.pos+normalize(v)*1.5;if(!e.is_on_ground(behind)||clearance(e,behind)<0)risk*=1.8;score-=risk;}}}
 }
 if(m.embed_state=="air"&&m.ball_z>-.5){double potential=0;for(auto&f:e.players)if(f.alive&&f.team!=m.team){Vec2 rel=f.pos-m.ball_pos,vel=m.ball_vel-f.vel;double t=clamp_val(dot(rel,vel)/max(1.,len2(vel)),0.,.4);double miss=length(rel-vel*t);double v=length(vel);potential=max(potential,max(0.,3.-miss)*min(18.,v)*.10);}score+=potential;}
 return score;
 }
 // Twelve referee ticks (0.6 s), replanned every 0.05 s.
 double rollout(const Engine&root,const Weapon&w,Vec2 overrideMove,int overrideTicks,int horizon,Action*out=nullptr,int model=1){Engine e=root;double worst=1e9,acc=0;for(int k=0;k<horizon;k++){if(double(clock()-started)/CLOCKS_PER_SEC>.032)return -1e12;vector<Action>a(e.players.size());for(int j=0;j<int(a.size());j++)if(j!=seat)a[j]=predict_enemy(e,j,model,k);Weapon active=w;if(w.type==6&&k>=max(0,4-escapeUsed)){active.type=2;active.power=1;active.stance=1;}a[seat]=weapon_action(e,seat,active);Vec2 mv=k<overrideTicks?overrideMove:movement(e,seat,a[seat]);a[seat].move_x=mv.x;a[seat].move_y=mv.y;if(k==0&&out)*out=a[seat];e.step(a);sims++;if(!e.players[seat].alive)return -10000+k*3;double v=value(e,root,k);worst=min(worst,v);acc+=v;if(e.finished)break;}return value(e,root,horizon)*.75+worst*.1+acc/horizon*.15;}
 Action decide(Engine e){started=clock();sims=0;history(e);infer(e);nav.update(e,seat);auto&m=e.players[seat];if(!m.alive)return {};
 if(m.embed_state=="air"||(have&&prev.players[seat].embed_state=="air"))escapeUsed=0;
 vector<Weapon> ws={{0,-1,0},{2,-1,.4},{2,-1,.8},{0,-1,0,.2,.2,0,.45},{0,-1,0,.2,.2,0,.7},{2,-1,.4,.2,.2,0,.7}};
 if(length(m.vel)>4)ws.push_back({4,-1,1});
 if(e.arena_radius<3&&length(m.pos)>.35){ws.push_back({5,-1,.7});ws.push_back({5,-1,1});}
 vector<pair<double,int>>foes;for(int i=0;i<int(e.players.size());i++)if(e.players[i].alive&&e.players[i].team!=m.team)foes.push_back({length(e.players[i].pos-m.pos),i});sort(foes.begin(),foes.end());
 for(int z=0;z<min(2,int(foes.size()));z++){int i=foes[z].second;if(foes[z].first>8.3)continue;ws.push_back({1,i,1,.15,.12,0});ws.push_back({1,i,1,.3,.25,0});ws.push_back({1,i,.65,.2,.2,0});ws.push_back({1,i,.65,.2,.2,0,.75});ws.push_back({1,i,1,.1,.10,.45});ws.push_back({1,i,1,.1,.10,-.45});}
 if(m.ball_z<.5&&m.stamina>40){ws.push_back({3,-1,.65,.2,.2,1});ws.push_back({3,-1,.65,.2,.2,-1});}
 if(m.embed_state!="air"){ws={{2,-1,1}};if(escapeUsed<4&&extract_threat(e))ws.push_back({6,-1,0});}
 struct Candidate{double score;Weapon weapon;Vec2 move;int ticks;};vector<Candidate> candidates;
 vector<pair<double,int>> ranked;double best=-1e30;Action ba=weapon_action(e,seat,ws.front());Vec2 fallback=movement(e,seat,ba);ba.move_x=fallback.x;ba.move_y=fallback.y;Weapon bw;for(int i=0;i<int(ws.size());i++){if(i>0&&double(clock()-started)/CLOCKS_PER_SEC>.025)break;Action a;double sc=rollout(e,ws[i],{},0,12,&a);if(sc<-1e11)break;ranked.push_back({sc,i});candidates.push_back({sc,ws[i],{},0});if(sc>best){best=sc;ba=a;bw=ws[i];}}
 sort(ranked.rbegin(),ranked.rend());
 for(int wi=0;wi<min(2,int(ranked.size()));wi++){auto w=ws[ranked[wi].second];Action wa=weapon_action(e,seat,w);Vec2 basic=movement(e,seat,wa);vector<Vec2> moves={basic,{0,0},normalize(-m.vel,{0,0})};for(int j=0;j<12;j++){double an=j*2*PI/12;moves.push_back({cos(an),sin(an)});}for(auto mv:moves){if(double(clock()-started)/CLOCKS_PER_SEC>.024)break;Action a;double sc=rollout(e,w,mv,6,12,&a);
 if(sc<-1e11)break;
 candidates.push_back({sc,w,mv,6});if(sc>best){best=sc;ba=a;bw=w;}}}
 // Recheck the most promising joint move/weapon plans against a different
 // opponent response. CPU guards leave margin for parsing and protocol output.
 sort(candidates.begin(),candidates.end(),[](auto&a,auto&b){return a.score>b.score;});
 double robustBest=-1e30;for(int k=0;k<min(8,int(candidates.size()));k++){if(k>0&&double(clock()-started)/CLOCKS_PER_SEC>.030)break;auto&c=candidates[k];Action a;double sc1=rollout(e,c.weapon,c.move,c.ticks,12,&a,0);if(sc1<-1e11)break;double sc=.65*min(c.score,sc1)+.35*(c.score+sc1)*.5;if(sc>robustBest){robustBest=sc;ba=a;bw=c.weapon;}}
 // Predict slip transitions. Next observation validates damage/cooldowns.
 if(m.embed_state!="air"&&ba.reel_power<.01)escapeUsed++;
 prev=e;predicted=e;vector<Action> acts(e.players.size());for(int i=0;i<int(acts.size());i++)acts[i]=i==seat?ba:enemy_action(e,i);predicted.step(acts);have=true;lastAction=ba;
#ifdef PROFILE
 cerr<<e.tick<<" cpu="<<1000.*(clock()-started)/CLOCKS_PER_SEC<<" sims="<<sims<<" value="<<best<<" type="<<bw.type<<" goal="<<nav.goal.x<<","<<nav.goal.y<<" pot="<<nav.potential(m.pos)<<"\n";
#endif
 return ba;
 }
} planner;
int main(){ios::sync_with_stdio(false);cin.tie(nullptr);Rules rules;string line;while(getline(cin,line)){if(line.empty())continue;auto msg=chain_json::parse(line);string t=msg.get_string("t");if(t=="init"){if(auto r=msg.find("rules"))rules=Rules::from_json(*r);cout<<"{\"t\":\"ready\",\"proto\":\"aae-step-1\"}\n"<<flush;}else if(t=="obs"){auto o=msg.find("obs");Action a;if(o){planner.seat=o->get_int("seat");a=planner.decide(parse_engine(*o,rules));}cout<<"{\"t\":\"act\",\"proto\":\"aae-step-1\",\"turn\":"<<msg.get_int("turn")<<",\"act\":"<<chain_json::dump(a.to_json())<<"}\n"<<flush;}else if(t=="end")break;}}
