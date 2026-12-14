from collections import deque
import math
import heapq

DIRS=((0,-1,'N'),(1,0,'E'),(0,1,'S'),(-1,0,'W'))

def d2(a,b): return (a[0]-b[0])**2+(a[1]-b[1])**2

def md(a,b): return abs(a[0]-b[0])+abs(a[1]-b[1])

def pos(u): return u['x'],u['y']

def inside(p,z): return z['x0']<=p[0]<=z['x1'] and z['y0']<=p[1]<=z['y1']

def line(a,b,g,w,h,path=False):
    x,y=a; tx,ty=b; dx=tx-x; dy=ty-y
    ax,ay=abs(dx),abs(dy); sx=1 if dx>0 else -1; sy=1 if dy>0 else -1
    ix=iy=1; cells=[]
    while (x,y)!=(tx,ty):
        v=ix*ay if ax else 10**8; q=iy*ax if ay else 10**8
        if v<q: x+=sx;ix+=2
        elif q<v: y+=sy;iy+=2
        else:
            if g[y*w+x+sx]==1 or g[(y+sy)*w+x]==1: return None if path else False
            x+=sx;y+=sy;ix+=2;iy+=2
        if x<0 or y<0 or x>=w or y>=h or g[y*w+x]==1: return None if path else False
        cells.append((x,y))
    return cells if path else True

def bfs(g,w,h,starts,unknown=False):
    ds=[9999]*(w*h); q=deque()
    for p in starts:
        x,y=p
        if 0<=x<w and 0<=y<h and g[y*w+x]!=1:
            ds[y*w+x]=0;q.append(y*w+x)
    while q:
        i=q.popleft(); nd=ds[i]+1; x=i%w;y=i//w
        for j in (i-w,i+1,i+w,i-1):
            if j<0 or j>=w*h or (j//w!=y and j not in (i-w,i+w)):continue
            if ds[j]==9999 and (g[j]>=2 or (unknown and g[j]==0)):
                ds[j]=nd;q.append(j)
    return ds

def zone_route(g,w,h,z,current,damage,goal,obs,t):
    n=w*h;cost=[0]*n;ds=[1.e9]*n;heap=[]
    danger={}
    for e in obs['enemies']:
        if e.get('stopped'):continue
        ex,ey=pos(e)
        for y in range(max(0,ey-6),min(h,ey+7)):
            for x in range(max(0,ex-6),min(w,ex+7)):
                if g[y*w+x]>=2 and d2((x,y),(ex,ey))<=36:danger[(x,y)]=0
    for p in danger:danger[p]=threat(p,obs,t)*4
    for i,v in enumerate(g):
        p=(i%w,i//w)
        if v==1 or (v==0 and not inside(p,current)):continue
        cost[i]=(1.0 if v>=2 else 3.0)+(damage*10+8 if not inside(p,current) else 0)+danger.get(p,0)
        if p==goal or (not inside(goal,z) and inside(p,z)):ds[i]=0.;heap.append((0.,i))
    heapq.heapify(heap)
    while heap:
        d,i=heapq.heappop(heap)
        if d!=ds[i]:continue
        x=i%w;y=i//w;nd=d+cost[i]
        for j in (i-w,i+1,i+w,i-1):
            if j<0 or j>=n or (j//w!=y and j not in (i-w,i+w)) or cost[j]==0:continue
            if nd<ds[j]:ds[j]=nd;heapq.heappush(heap,(nd,j))
    return ds,cost

def nearby(p,g,w,h):
    x,y=p
    return [(x+dx,y+dy) for dx,dy,_ in DIRS if 0<=x+dx<w and 0<=y+dy<h and g[(y+dy)*w+x+dx]>=2]

def initialize(obs,t):
    w,h=obs['width'],obs['height']; turn=obs['turn']
    if 'g' not in t:t['g']=[0]*(w*h);t['seen']={};t['visits']={};t['last']={};t['immune']={};t['dash']={}
    g=t['g'];change=False
    for y,row in enumerate(obs['view']):
        for x,c in enumerate(row):
            if c!=' ':
                i=y*w+x;v=1 if c=='#' else 3 if c=='C' else 2
                if g[i]!=v:change=True;g[i]=v
    units=obs['units']; enemies=obs['enemies'];a=units[0];ap=pos(a)
    for b in obs.get('blinks',[]):t['dash'][b['unit']]=turn+7
    for p in obs.get('pulses',[]):
        for uid in p['hit']:t['immune'][uid]=turn+3
    previous={uid:(pos(e),last) for uid,(e,last) in t['seen'].items()}
    for e in enemies:t['seen'][e['id']]=(e.copy(),turn)
    for uid,(e,last) in list(t['seen'].items()):
        p=pos(e)
        if not obs['in'][e['owner']] or turn-last>18 or (obs['view'][p[1]][p[0]]!=' ' and not any(k['id']==uid for k in enemies)):
            del t['seen'][uid]
    t['pred']={}
    for e in enemies:
        ep=pos(e);old,last=previous.get(e['id'],(ep,turn-1));velocity=(ep[0]-old[0],ep[1]-old[1]) if last==turn-1 else (0,0)
        dist={ep:1.0}
        if not e.get('stopped') and not e.get('stunned'):
            if e['kind']=='melee':
                victim=min(units,key=lambda r:d2(ep,pos(r))-(2 if r['kind']=='avatar' else 0));vp=pos(victim)
                choices=[q for q in nearby(ep,g,w,h) if d2(q,vp)<d2(ep,vp)]
                if d2(ep,vp)>2.25 and choices:
                    bestdist=min(d2(q,vp) for q in choices);choices=[q for q in choices if d2(q,vp)<=bestdist+1]
                    approaching=last==turn-1 and velocity!=(0,0) and d2(ep,vp)<d2(old,vp)
                    advance=.85 if approaching else .25
                    dist={ep:1-advance}
                    for q in choices:dist[q]=advance/len(choices)
            elif e['kind'] in ('avatar','scout','ranged'):
                q=(ep[0]+velocity[0],ep[1]+velocity[1]);moving=velocity!=(0,0)
                fighting=e['kind']=='ranged' and any(d2(ep,pos(r))<=25 and line(ep,pos(r),g,w,h) for r in units)
                if moving and not fighting and 0<=q[0]<w and 0<=q[1]<h and g[q[1]*w+q[0]]>=2:
                    dist={ep:.25,q:.75}
        t['pred'][e['id']]=list(dist.items())
    t['avpos']=ap;t['coverage']={}
    for e in enemies:
        total=0
        for r in units:
            if r['kind']=='ranged' and r['energy']>0:
                total+=4*hit_probability(pos(r),e,obs,t,5)
            elif r['kind']=='melee' and r['energy']>0 and d2(pos(r),pos(e))<=6.25 and line(pos(r),pos(e),g,w,h):total+=5
        t['coverage'][e['id']]=total
    t['haz_cache']={}
    t['enemies']=enemies;t['reserved']={};t['focus']={};t['orders']={};t['charge_used']=[];t['patient']=None;t['yield']=None;t['forced']={}
    t['z']=obs['zone']['next'] or obs['zone']['current'];z=t['z']
    t['chargers']=[(i%w,i//w) for i,v in enumerate(g) if v==3]
    t['ad']=bfs(g,w,h,[ap]);ad=t['ad']
    safech=[c for c in t['chargers'] if ad[c[1]*w+c[0]]<9999 and any(inside(p,z) for p in [c]+nearby(c,g,w,h))]
    # Pick a forward supply station, without abandoning the army or crossing hostile lines.
    def supply_score(c):
        dd=ad[c[1]*w+c[0]]
        if dd==9999:dd=md(ap,c)*2+20
        center=((z['x0']+z['x1'])/2,(z['y0']+z['y1'])/2)
        threat=sum(max(0,12-math.sqrt(d2(c,pos(e)))) for e in enemies if e['kind']!='scout' and not e['stopped'])
        return dd+0.4*md(c,center)+threat*4
    supply=min(safech,key=supply_score) if safech else None
    t['supply']=supply
    # Known safe squares nearest the safe zone centre are the fallback destination.
    center=((z['x0']+z['x1'])/2,(z['y0']+z['y1'])/2)
    safe=[(i%w,i//w) for i,v in enumerate(g) if v>=2 and inside((i%w,i//w),z) and ad[i]<9999]
    if supply is not None: goal=supply
    elif safe:goal=min(safe,key=lambda p:md(p,center)+0.1*ad[p[1]*w+p[0]])
    else:
        floors=[(i%w,i//w) for i,v in enumerate(g) if v>=2 and ad[i]<9999]
        goal=min(floors,key=lambda p:md(p,center)+0.1*ad[p[1]*w+p[0]]) if floors else ap
    # If a route is unexplored, move to its frontier. Stay as a compact, supplied group.
    if supply is None:
        front=[(i%w,i//w) for i,v in enumerate(g) if v>=2 and ad[i]<9999 and any(g[q[1]*w+q[0]]==0 for q in [(i%w+dx,i//w+dy) for dx,dy,_ in DIRS] if 0<=q[0]<w and 0<=q[1]<h)]
        if front:goal=min(front,key=lambda p:md(p,center)*0.8+0.4*ad[p[1]*w+p[0]]+t['visits'].get(p,0)*3)
    t['zd']=bfs(g,w,h,safe) if safe else [9999]*(w*h)
    if inside(ap,z) and not enemies:
        stranded=[r for r in units if r['kind']!='avatar' and r['energy']==0 and inside(pos(r),z) and ad[r['y']*w+r['x']]<=6]
        if stranded:goal=pos(min(stranded,key=lambda r:ad[r['y']*w+r['x']]))
    t['goal']=goal;t['gd']=bfs(g,w,h,[goal]);t['nav']=None
    progress=[q for q in nearby(ap,g,w,h) if t['gd'][q[1]*w+q[0]]<t['gd'][ap[1]*w+ap[0]]]
    outside_route=progress and all(not inside(q,obs['zone']['current']) for q in progress)
    t['escape_mode']=not inside(ap,z) and (t.get('escape_mode',False) or outside_route or not inside(ap,obs['zone']['current']))
    if t['escape_mode']:
        nav=zone_route(g,w,h,z,obs['zone']['current'],obs['zone']['damage'],goal,obs,t)
        if nav[0][ap[1]*w+ap[0]]<1.e9:t['nav']=nav
    t['sd']=bfs(g,w,h,[p for c in safech for p in [c]+nearby(c,g,w,h)])
    t['visits'][ap]=t['visits'].get(ap,0)+0.1
    t['turn']=turn

def legal(p,u,obs,t,force=False):
    w,h=obs['width'],obs['height'];x,y=p
    if not (0<=x<w and 0<=y<h) or t['g'][y*w+x]<2:return False
    if any(pos(e)==p for e in obs['enemies']):return False
    for v in obs['units']:
        if v['id']==u['id']:continue
        if pos(v)==p:
            r=t['reserved'].get(v['id'])
            if (r is None or r==p) and not (force and v['energy']!=0 and not v.get('stunned')):return False
            if r==pos(u):return False
    return p not in t['reserved'].values()

def threat(p,obs,t,avatar=False):
    cache=t.setdefault('haz_cache',{})
    if p in cache:return cache[p]
    val=0.;w,h=obs['width'],obs['height'];g=t['g']
    for e in obs['enemies']:
        if e.get('stopped'):continue
        q=pos(e);dd=d2(p,q);k=e['kind']
        if dd>100:continue
        if k=='scout':
            if dd<=9 and line(p,q,g,w,h):val+=1.2
            continue
        if not line(p,q,g,w,h):continue
        factor=.15 if e.get('stunned') else 1.
        if k=='melee':
            ready=t['dash'].get(e['id'],-1)<=obs['turn']
            val+=factor*(5.5 if dd<=2.25 else 3.8 if dd<=6.25 else (2.1 if ready else .3) if dd<=16 else .25 if dd<=25 else 0)
        elif k=='ranged':val+=factor*(4.0 if dd<=25 else 2.2 if dd<=36 else .5 if dd<=49 else 0)
        elif k=='avatar' and dd<=2:val+=factor*2
    cache[p]=val
    return val

def storm(p,obs,t):
    z=obs['zone'];cur=z['current']
    if not inside(p,cur):return z['damage']*6+8
    if not inside(p,t['z']):
        eta=z['shrink_starts_in']
        return 1.0 if eta is not None and eta>25 else 4.0
    return 0.

def target_value(e,u,t,damage=4):
    assigned=t['focus'].get(e['id'],0); hp=e['hp']-assigned
    if hp<=0:return -15
    val=8.0
    if e['kind']=='avatar':val+=6+min(10,30/e['hp']*3)
    elif e['kind']=='ranged':val+=4
    elif e['kind']=='scout':val+=1.5
    if e.get('stopped'):val-=4
    val+=min(8,damage/max(1,hp)*8)
    val+=assigned*.3
    val+=min(8,t.get('coverage',{}).get(e['id'],0)*.45)
    avdist=d2(t['avpos'],pos(e))
    if not e.get('stopped'):
        if e['kind']=='melee':val+=18 if avdist<=6.25 else 8 if avdist<=16 else 0
        elif e['kind']=='ranged' and avdist<=25:val+=8
    if hp<=damage:val+=5
    return val

def hit_probability(p,e,obs,t,reach):
    w,h=obs['width'],obs['height'];g=t['g']
    return sum(pr for q,pr in t['pred'].get(e['id'],[(pos(e),1)]) if d2(p,q)<=reach**2 and line(p,q,g,w,h))

def attack_at(p,u,obs,t,reach):
    w,h=obs['width'],obs['height'];g=t['g'];es=[]
    for e in obs['enemies']:
        if u['kind']=='ranged':
            prob=hit_probability(p,e,obs,t,reach)
            if prob>=.45:es.append((target_value(e,u,t)*prob,e))
        elif d2(p,pos(e))<=reach**2 and line(p,pos(e),g,w,h):
            es.append((target_value(e,u,t),e))
    return max(es,key=lambda v:v[0],default=(None,None))[1]

def charge(u,obs,t):
    if u['energy'] is None:return None
    p=pos(u)
    cs=[c for c in t['chargers'] if md(p,c)<=1 and c not in t['charge_used']]
    if cs and u['energy']<u['max_energy']-30:
        return {'charge':True}
    return None

def finish(order,p,u,t):
    if order.get('charge'):
        cs=[c for c in t['chargers'] if md(p,c)<=1 and c not in t['charge_used']]
        if cs:t['charge_used'].append(cs[0])
    t['reserved'][u['id']]=p;t['orders'][u['id']]=order
    if 'attack' in order:
        amount=5 if u['kind']=='melee' else 4 if u['kind']=='ranged' else 2
        t['focus'][order['attack']]=t['focus'].get(order['attack'],0)+amount
    return order

def push_plan(q,origin,obs,t):
    w,h=obs['width'],obs['height'];g=t['g'];own={pos(v):v for v in obs['units'] if pos(v)!=origin}
    forbidden={pos(e) for e in obs['enemies']}
    if q not in own:return {}
    if own[q]['energy']==0 or own[q].get('stunned'):return None
    queue=deque([q]);prev={q:None};end=None
    while queue:
        p=queue.popleft()
        if p not in own:end=p;break
        for n in nearby(p,g,w,h):
            if n==origin or n in prev or n in forbidden:continue
            if n in own and (own[n]['energy']==0 or own[n].get('stunned')):continue
            prev[n]=p;queue.append(n)
    if end is None:return None
    out={}
    while prev[end] is not None:
        start=prev[end];v=own[start];out[v['id']]=end;end=start
    return out

def zone_deadline(p,obs):
    z=obs['zone'];c=z['current'];n=z['next']
    if not inside(p,c):return 0
    if n is None or inside(p,n):return 999
    lead=z.get('shrink_starts_in') or 0;times=[]
    if p[0]<n['x0']:times.append(lead+2*(p[0]-c['x0']+1))
    if p[0]>n['x1']:times.append(lead+2*(c['x1']-p[0]+1))
    if p[1]<n['y0']:times.append(lead+2*(p[1]-c['y0']+1))
    if p[1]>n['y1']:times.append(lead+2*(c['y1']-p[1]+1))
    return min(times,default=999)


def avatar(u,obs,t):
    p=pos(u);w,h=obs['width'],obs['height'];g=t['g'];es=obs['enemies'];gd=t['gd'];curth=threat(p,obs,t)
    pushes={q:push_plan(q,p,obs,t) for q in nearby(p,g,w,h) if legal(q,u,obs,t,True)}
    opts=[p]+[q for q,v in pushes.items() if v is not None]
    deadline=zone_deadline(p,obs);zd=t['zd'][p[1]*w+p[0]]
    if zd==9999:zd=min(50,gd[p[1]*w+p[0]])
    urgency=0 if inside(p,t['z']) else max(0,min(6,(zd+18-deadline)/4))
    robots=[v for v in obs['units'] if v['kind']!='avatar']
    healthy=[v for v in robots if v['energy']>0 and v['kind']!='scout']
    def score(q):
        risk=threat(q,obs,t,True);v=-risk*(10/(1+urgency))
        if t['nav'] is not None:
            field,cost=t['nav'];i=q[1]*w+q[0]
            distance=field[i]+(0.9 if q==p else cost[i])
            v-=min(distance,1000000)*(.8+urgency*2)
        else:
            v-=storm(q,obs,t)*8
            dd=gd[q[1]*w+q[0]];v-=min(dd,100)*(.55+urgency*3)
        if es:
            # Stay behind the fighting robots and keep out of dash and firing range.
            danger=min((math.sqrt(d2(q,pos(e))) for e in es if e['kind']!='scout' and not e['stopped']),default=20)
            v+=min(10,danger)*1.2/(1+urgency)
            if healthy:v-=max(0,min(md(q,pos(r)) for r in healthy)-4)*1.8
        if q==p:v+=.15
        return v
    best=max(opts,key=score)
    # Safe repairs take priority over travel; reserve the patient so it holds still.
    patients=[r for r in robots if md(p,pos(r))==1 and (r['hp']<=r['max_hp']-5 or r['energy']<60)]
    if patients and curth<.8 and (inside(p,obs['zone']['current']) or u['hp']>obs['zone']['damage']*4) and (best==p or score(best)-score(p)<2):
        old=u.get('repair');r=min(patients,key=lambda r:(0 if old and old['robot']==r['id'] else 1,r['energy']!=0,r['hp']/r['max_hp']))
        if threat(pos(r),obs,t)<1:
            t['patient']=r['id'];return finish({'repair':r['id']},p,u,t)
    e=attack_at(p,u,obs,t,1)
    if e and (e['hp']<=2 or best==p):return finish({'attack':e['id']},p,u,t)
    if best!=p:
        if pushes.get(best):
            t['yield']=best;t['forced']=pushes[best];t['reserved'].update(pushes[best])
        dx,dy=best[0]-p[0],best[1]-p[1]
        return finish({'move':next(s for x,y,s in DIRS if (x,y)==(dx,dy))},best,u,t)
    return finish({},p,u,t)

def dynamic_field(starts,u,obs,t):
    w,h=obs['width'],obs['height'];g=t['g'][:]
    occupied=set(t['reserved'].values())
    for v in obs['units']:
        if v['id']!=u['id'] and (v['id'] not in t['reserved'] or t['reserved'][v['id']]==pos(v)):
            occupied.add(pos(v))
    occupied.update(pos(e) for e in obs['enemies'])
    starts=[p for p in starts if p not in occupied or p==pos(u)]
    for q in occupied:
        if q!=pos(u):g[q[1]*w+q[0]]=1
    return bfs(g,w,h,starts)


def robot(u,obs,t,m):
    p=pos(u);w,h=obs['width'],obs['height'];g=t['g'];kind=u['kind'];es=obs['enemies'];ap=pos(obs['units'][0]);stats=obs['rules']['kinds'][kind]
    if u['energy']==0:return finish({},p,u,t)
    if u['id'] in t['forced']:
        q=t['forced'][u['id']];order={'move':next(s for x,y,s in DIRS if (q[0]-p[0],q[1]-p[1])==(x,y))}
        if kind=='melee':
            e=attack_at(q,u,obs,t,1.5)
            if e:order['attack']=e['id']
        return finish(order,q,u,t)
    opts=[p]+[q for q in nearby(p,g,w,h) if legal(q,u,obs,t)]
    # Fast scout can make a second safe movement.
    if kind=='scout':
        routes={p:[]}
        for q in opts[1:]:routes[q]=[next(s for x,y,s in DIRS if (q[0]-p[0],q[1]-p[1])==(x,y))]
        for q,rr in list(routes.items()):
            if not rr:continue
            for q2 in nearby(q,g,w,h):
                if q2!=p and legal(q2,u,obs,t) and q2 not in routes:routes[q2]=rr+[next(s for x,y,s in DIRS if (q2[0]-q[0],q2[1]-q[1])==(x,y))]
        opts=list(routes)
    else:routes={q:([next(s for x,y,s in DIRS if (q[0]-p[0],q[1]-p[1])==(x,y))] if q!=p else []) for q in opts}
    sd=t['sd'][p[1]*w+p[0]];near=min((math.sqrt(d2(p,pos(e))) for e in es if not e['stopped']),default=99)
    move_cost=3 if kind=='ranged' else 2 if kind=='melee' else .5
    avdist=t['ad'][p[1]*w+p[0]]
    m['refuel']=(u['energy']<min(60,(avdist+4)*move_cost+15) and avdist<=10 and sd>avdist+3) or (m.get('refuel') and u['energy']<60)
    m['charging']=u['energy']<min(u['max_energy']-25,sd*move_cost+38) or (m.get('charging') and u['energy']<u['max_energy']-35)
    m['retreat']=u['hp']<u['max_hp']*.45 or (m.get('retreat') and u['hp']<=u['max_hp']-5)
    # Cover a repair without breaking it. Charging and firing are both allowed.
    atk=attack_at(p,u,obs,t,stats['range']) if stats['attack'] else None
    if u['id']==t.get('patient') and p!=t.get('yield'):
        if atk:return finish({'attack':atk['id']},p,u,t)
        return finish(charge(u,obs,t) or {},p,u,t)
    if kind=='scout' and u.get('pulse_ready_in',1)==0 and u['energy']>=22:
        targets=[e for e in es if d2(p,pos(e))<=9 and line(p,pos(e),g,w,h)]
        worth=sum((3 if e['kind']=='melee' else 2 if e['kind']=='ranged' else 1) for e in targets if not e.get('stunned') and t['immune'].get(e['id'],-1)<=obs['turn'])
        if worth>=2 or any(e['hp']==1 for e in targets):return finish({'pulse':True},p,u,t)
    ch=charge(u,obs,t)
    if ch and p!=t.get('yield') and ((not atk and threat(p,obs,t)<5) or u['energy']<25 and u['hp']>threat(p,obs,t)+1):return finish(ch,p,u,t)
    # Choose the strategic walking goal: supply, repair rendezvous, battle line, or safe station.
    goal=t['goal'];field=t['gd']
    if m['refuel']:
        field=dynamic_field(nearby(ap,g,w,h),u,obs,t)
        if md(p,ap)==1:return finish({'attack':atk['id']} if atk else (ch or {}),p,u,t)
    elif m['charging'] and sd<9999:
        starts=[p2 for c in t['chargers'] for p2 in [c]+nearby(c,g,w,h) if inside(p2,t['z'])]
        if sd*move_cost>u['energy']-10:
            starts=[p2 for c in t['chargers'] for p2 in [c]+nearby(c,g,w,h) if inside(p2,obs['zone']['current'])]
        df=dynamic_field(starts,u,obs,t)
        field=df if df[p[1]*w+p[0]]<9999 else t['sd']
    elif m['retreat'] and near>5:
        field=dynamic_field(nearby(ap,g,w,h),u,obs,t)
        if md(p,ap)==1:return finish(ch or {},p,u,t)
    elif es and kind!='scout':
        candidates=[e for e in es if not e['stopped'] or e['kind']=='avatar'] or es
        e=min(candidates,key=lambda e:md(p,pos(e))-(3 if e['kind']=='avatar' else 0))
        support=sum(1 for r in obs['units'] if r['kind']=='ranged' and r['energy']>0 and d2(pos(r),pos(e))<=42.25 and line(pos(r),pos(e),g,w,h))
        if md(p,pos(e))<16 and (md(p,ap)<13 or kind=='melee') and (kind!='melee' or support>=2 or md(ap,pos(e))<6 or sum(r['kind']=='melee' for r in obs['units'])>=3):
            goal=pos(e);field=bfs(g,w,h,[goal])
    elif kind=='scout':
        if es:
            e=min(es,key=lambda e:md(p,pos(e)));goal=pos(e);field=bfs(g,w,h,[goal])
        else:
            z=t['z'];center=((z['x0']+z['x1'])/2,(z['y0']+z['y1'])/2)
            frontier=[(i%w,i//w) for i,v in enumerate(g) if v>=2 and t['ad'][i]<=18 and inside((i%w,i//w),z) and any(g[q[1]*w+q[0]]==0 for q in [(i%w+dx,i//w+dy) for dx,dy,_ in DIRS] if 0<=q[0]<w and 0<=q[1]<h)]
            if frontier:
                goal=min(frontier,key=lambda q:md(q,center)+.25*md(p,q));field=bfs(g,w,h,[goal])
    if not es and kind!='scout' and not m['charging'] and not m['retreat'] and not m['refuel']:
        staging=[(i%w,i//w) for i,v in enumerate(g) if v>=2 and md((i%w,i//w),t['goal'])<=4 and not any(md((i%w,i//w),c)<=1 for c in t['chargers'])]
        if staging:
            df=dynamic_field(staging,u,obs,t)
            if df[p[1]*w+p[0]]<9999:field=df
    must_yield=p==t.get('yield')
    route_nav=t['nav'] is not None and not inside(p,t['z'])
    deadline=zone_deadline(p,obs);zd=t['zd'][p[1]*w+p[0]]
    if zd==9999:zd=min(50,t['gd'][p[1]*w+p[0]])
    nav_urgency=max(0,min(6,(zd+16-deadline)/4))
    def evalpos(q):
        if route_nav:
            nf,nc=t['nav'];ii=q[1]*w+q[0];distance=nf[ii]+(1.5 if q==p else nc[ii])
            val=-min(distance,1000000)*(.7+nav_urgency*1.6)
        else:
            dd=field[q[1]*w+q[0]];val=-min(dd,100)*.7-storm(q,obs,t)*5
        risk=threat(q,obs,t);cohesion=t['ad'][q[1]*w+q[0]]
        val-=max(0,cohesion-(12 if kind=='scout' and not es else 7))*1.5
        if kind=='ranged':
            future=attack_at(q,u,obs,t,5)
            if future:val+=min(8,target_value(future,u,t)*.45)
            val-=risk*(1.2 if u['hp']>15 else 2.2)
            for e in es:
                if e['kind']=='melee' and not e['stopped']:
                    d=math.sqrt(d2(q,pos(e)))
                    if d<4:val-=(4-d)*2.4
            if atk and q!=p:val-=3
        elif kind=='melee':
            val-=risk*(.28 if u['hp']>15 else 1.2)
            e=attack_at(q,u,obs,t,1.5)
            if e:val+=target_value(e,u,t)*.65
        else:
            support=sum(1 for r in obs['units'] if r['kind'] in ('ranged','melee') and r['energy']>0 and d2(q,pos(r))<=25)
            val-=risk*(1.2 if support>=2 and u.get('pulse_ready_in',1)==0 else 2.3)
            if support>=2 and u.get('pulse_ready_in',1)==0:
                val+=sum(2.0 for e in es if e['kind']=='melee' and d2(q,pos(e))<=16 and not e['stopped'])
            if es and u.get('pulse_ready_in',1)==0:val-=abs(min(math.sqrt(d2(q,pos(e))) for e in es)-3.0)*.6
        if q==p:val+=.18
        if must_yield and q==p:val-=100
        if m['retreat'] and md(q,ap)==1:val+=2
        return val
    best=max(opts,key=evalpos);bv=evalpos(best)
    if kind=='ranged' and atk:
        # Fire while safe; flee if that avoids imminent destruction.
        fire=evalpos(p)+target_value(atk,u,t)*.65*hit_probability(p,atk,obs,t,5)
        if m['charging'] and sd<9999 and field[best[1]*w+best[0]]<field[p[1]*w+p[0]]:
            fire-=max(0,30-u['energy'])*.65
        if fire>=bv and not must_yield:return finish({'attack':atk['id']},p,u,t)
    if kind=='melee' and u.get('blink_ready_in',1)==0 and u['energy']>20:
        # Dash is resolved before enemy movement, so it can reliably catch a fleeing target.
        occupied={pos(v) for v in obs['units']+es};enemy_at={pos(e):e for e in es}
        for y in range(max(1,p[1]-4),min(h-1,p[1]+5)):
            for x in range(max(1,p[0]-4),min(w-1,p[0]+5)):
                q=(x,y)
                if d2(p,q)>16 or q==p or g[y*w+x]<2:continue
                cells=line(p,q,g,w,h,True)
                if not cells:continue
                hit=next((enemy_at[c] for c in cells if c in enemy_at),None)
                land=next((c for c in reversed(cells) if c not in occupied),None)
                if land is None or land in t['reserved'].values():continue
                value=evalpos(land)-1.0+(target_value(hit,u,t)*.65 if hit else 0)
                if value>bv+1:
                    best=land;bv=value;blink=q
        if 'blink' in locals():
            cells=line(p,blink,g,w,h,True) or []
            hit=next((enemy_at[c] for c in cells if c in enemy_at),None)
            if hit:t['focus'][hit['id']]=t['focus'].get(hit['id'],0)+5
            return finish({'blink':list(blink)},best,u,t)
    if best!=p:
        order={'move':routes[best]}
        if kind=='melee':
            e=attack_at(best,u,obs,t,1.5)
            if e:order['attack']=e['id']
        return finish(order,best,u,t)
    if atk and not must_yield:return finish({'attack':atk['id']},p,u,t)
    return finish(ch or {},p,u,t)

def step(obs,memory,team):
    memory=memory or {}
    if team.get('turn')!=obs['turn']:initialize(obs,team)
    u=next(v for v in obs['units'] if v['id']==obs['me'])
    if u.get('stunned'):order=finish({},pos(u),u,team)
    elif u['kind']=='avatar':order=avatar(u,obs,team)
    else:order=robot(u,obs,team,memory)
    return order,memory
