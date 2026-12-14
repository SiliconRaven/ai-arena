"""Coordinated Dungeon squad. All communication is through the supplied team dictionary."""
from collections import deque
import heapq
import math

DIRS = ((0,-1,'N'),(1,0,'E'),(0,1,'S'),(-1,0,'W'))
INF = 100000

def xy(u): return (u['x'],u['y'])
def md(a,b): return abs(a[0]-b[0])+abs(a[1]-b[1])
def d2(a,b): return (a[0]-b[0])**2+(a[1]-b[1])**2
def inside(p,r): return r['x0'] <= p[0] <= r['x1'] and r['y0'] <= p[1] <= r['y1']
def outside(p,r): return max(r['x0']-p[0],0,p[0]-r['x1'])+max(r['y0']-p[1],0,p[1]-r['y1'])

def ray(a,b):
    x,y=a; tx,ty=b; dx=abs(tx-x); dy=abs(ty-y)
    sx=1 if tx>x else -1; sy=1 if ty>y else -1
    ix=iy=0; out=[]; corners=[]
    while (x,y)!=(tx,ty):
        cx=(2*ix+1)*dy; cy=(2*iy+1)*dx
        if dy==0 or (dx and cx<cy): x+=sx; ix+=1
        elif dx==0 or cy<cx: y+=sy; iy+=1
        else:
            corners.append((x+sx,y)); corners.append((x,y+sy))
            x+=sx; y+=sy; ix+=1; iy+=1
        out.append((x,y))
    return out,corners

def los(t,a,b):
    if a==b: return True
    key=(a,b)
    cache=t['los']
    if key in cache: return cache[key]
    cells,corners=ray(a,b); w=t['w']; grid=t['grid']
    ok=all(grid[y*w+x]!=2 for x,y in cells[:-1]+corners)
    cache[key]=ok
    return ok

def floor(t,p,unknown=False):
    x,y=p
    return 0<x<t['w']-1 and 0<y<t['h']-1 and t['grid'][y*t['w']+x] != 2 and (unknown or t['grid'][y*t['w']+x]!=0)

def field(t,goals,strategic=False):
    goals=tuple(sorted(set(goals)))
    key=(goals,strategic)
    if key in t['fields']: return t['fields'][key]
    w,h=t['w'],t['h']; g=t['grid']; ds=[INF]*(w*h)
    if strategic:
        cachekey=(t['map_version'],goals,tuple(t['zone']['current'].values()))
        if t.get('strategy_cache_key')==cachekey:
            ds=t['strategy_cache']; t['fields'][key]=ds; return ds
        q=[]; costs=t['costs']
        for x,y in goals:
            if floor(t,(x,y),True): ds[y*w+x]=0; heapq.heappush(q,(0,y*w+x))
        while q:
            dv,p=heapq.heappop(q)
            if ds[p]!=dv: continue
            for n in (p-w,p+1,p+w,p-1):
                if n<0 or n>=w*h or g[n]==2: continue
                nd=dv+costs[n]
                if nd<ds[n]: ds[n]=nd; heapq.heappush(q,(nd,n))
        ds=[v/2 if v<INF else INF for v in ds]
    else:
        q=deque()
        for x,y in goals:
            if floor(t,(x,y),True): ds[y*w+x]=0; q.append(y*w+x)
        while q:
            p=q.popleft(); nd=ds[p]+1
            for n in (p-w,p+1,p+w,p-1):
                if n<0 or n>=w*h or g[n]==2 or ds[n]<=nd: continue
                nx=n%w; ny=n//w
                if not(0<nx<w-1 and 0<ny<h-1): continue
                ds[n]=nd; q.append(n)
    if strategic: t['strategy_cache_key']=cachekey; t['strategy_cache']=ds
    t['fields'][key]=ds
    return ds

def dist(t,ds,p): return ds[p[1]*t['w']+p[0]]

def prepare(obs,t):
    w,h=obs['width'],obs['height']; turn=obs['turn']
    if 'grid' not in t:
        t['w']=w; t['h']=h; t['grid']=[0]*(w*h); t['chargers']=set(); t['seen']={}; t['enemy_blinks']={}; t['immune']={}; t['motion']={}
    g=t['grid']; chargers=t['chargers']; changed=False
    for y,row in enumerate(obs['view']):
        for x,ch in enumerate(row):
            if ch!=' ':
                v=2 if ch=='#' else 3 if ch=='C' else 1
                if g[y*w+x]!=v: g[y*w+x]=v; changed=True
                if ch=='C': chargers.add((x,y))
    for x in range(w): g[x]=2; g[(h-1)*w+x]=2
    for y in range(h): g[y*w]=2; g[y*w+w-1]=2
    t['map_version']=t.get('map_version',0)+changed
    t['turn']=turn; t['zone']=obs['zone']; t['rect']=obs['zone']['next'] or obs['zone']['current']
    t['harm_rect']=dict(obs['zone']['current'])
    z=obs['zone']; period=obs['rules']['zone']['edge_period']
    if z.get('next') and z.get('shrink_starts_in')==0 and z.get('shrink_ends_in',0)%period==1:
        for key in ('x0','y0','x1','y1'):
            delta=z['next'][key]-t['harm_rect'][key]
            t['harm_rect'][key]+=(1 if delta>0 else -1 if delta<0 else 0)
    t['los']={}; t['fields']={}; t['danger']={}; t['reserved']={}; t['orders']={}; t['assigned']={}; t['charge_used']=set(); t['repair_target']=None; t['must_vacate']=t.pop('yield_next',{}); t['yield_next']={}
    t['own']={u['id']:u for u in obs['units']}; t['occ']={xy(u):u['id'] for u in obs['units']}
    t['must_vacate']={uid:rq for uid,rq in t['must_vacate'].items() if uid in t['own'] and rq in t['own'] and md(xy(t['own'][uid]),xy(t['own'][rq]))<=2}
    t['enemy_at']={xy(e):e for e in obs['enemies']}
    t['enemies']=obs['enemies']; t['avatar']=obs['units'][0]
    t['robots']=[u for u in obs['units'] if u['kind']!='avatar' and u['energy']>0]
    for b in obs.get('blinks',[]): t['enemy_blinks'][b['unit']]=turn+7
    for p in obs.get('pulses',[]):
        for uid in p['hit']: t['immune'][uid]=turn+4
    previous=t['seen']; predictions={}
    for e in obs['enemies']:
        p=xy(e); old=previous.get(e['id']); preds={p:.65}
        if not e.get('stunned') and not e.get('stopped'):
            if old and old[2]==turn-1:
                vx=p[0]-old[0]; vy=p[1]-old[1]
                pp=(p[0]+vx,p[1]+vy)
                if 0<abs(vx)+abs(vy)<=2 and floor(t,pp):
                    prior=t['motion'].get(e['id'],(0,0,0)); streak=prior[2]+1 if prior[:2]==(vx,vy) else 1
                    t['motion'][e['id']]=(vx,vy,streak)
                    weight=.75 if e['kind']=='avatar' and streak>=2 else .55 if e['kind'] in ('avatar','scout') else .35
                    preds={p:1-weight,pp:weight}
                else: t['motion'][e['id']]=(0,0,0)
            if len(preds)==1 and e['kind']=='melee':
                nearby=min(obs['units'],key=lambda u:d2(p,xy(u)))
                if d2(p,xy(nearby))>2.25:
                    opts=[(p[0]+dx,p[1]+dy) for dx,dy,_ in DIRS]
                    opts=[q for q in opts if floor(t,q) and q not in t['enemy_at']]
                    if opts:
                        pp=min(opts,key=lambda q:d2(q,xy(nearby)))
                        preds[pp]=preds.get(pp,0)+.35
        total=sum(preds.values()); predictions[e['id']]=[(q,v/total) for q,v in preds.items()]
        previous[e['id']]=(p[0],p[1],turn,e.copy())
    t['pred']=predictions
    # Retain short-lived contacts for safe navigation, without pretending they are currently visible.
    ghosts=[]
    for uid,(x,y,when,e) in list(previous.items()):
        if not obs['in'][e['owner']] or turn-when>12:
            del previous[uid]; continue
        if when<turn and obs['view'][y][x]==' ':
            ghosts.append(e)
    t['ghosts']=ghosts
    rect=t['rect']; av=xy(t['avatar']); center=((rect['x0']+rect['x1'])//2,(rect['y0']+rect['y1'])//2)
    safechargers=[c for c in chargers if any(inside(p,rect) and floor(t,p) for p in [c]+[(c[0]+dx,c[1]+dy) for dx,dy,_ in DIRS])]
    oldbase=t.get('base')
    if safechargers:
        def basecost(c):
            cost=md(av,c)+.24*md(c,center)
            if c==oldbase: cost-=5
            for e in obs['enemies']:
                if e['kind']!='scout' and not e.get('stopped'):
                    cost+=max(0,9-math.sqrt(d2(c,xy(e))))*1.4
            return cost
        base=min(safechargers,key=basecost)
        goals=[p for p in [base]+[(base[0]+dx,base[1]+dy) for dx,dy,_ in DIRS] if floor(t,p) and inside(p,rect)]
    else:
        base=center
        if not floor(t,base,True):
            options=[(x,y) for y in range(rect['y0'],rect['y1']+1) for x in range(rect['x0'],rect['x1']+1) if floor(t,(x,y),True)]
            if options: base=min(options,key=lambda p:md(p,center)+.1*md(p,av))
        goals=[base]
    cur=t['zone']['current']
    t['costs']=[(4 if g[y*w+x]==0 else 2)+(16 if not inside((x,y),cur) else 0) for y in range(h) for x in range(w)]
    t['base']=base
    if safechargers:
        camp=[(base[0]+dx,base[1]+dy) for dx in range(-3,4) for dy in range(-3,4)
              if 2<=abs(dx)+abs(dy)<=3 and floor(t,(base[0]+dx,base[1]+dy)) and inside((base[0]+dx,base[1]+dy),rect)]
        if camp: goals=camp
    t['goals']=goals; t['basefield']=field(t,goals,True)
    skey=(t['map_version'],tuple(rect.values()))
    if t.get('safe_key')!=skey:
        edge=set([(x,rect['y0']) for x in range(rect['x0'],rect['x1']+1)]+[(x,rect['y1']) for x in range(rect['x0'],rect['x1']+1)]+[(rect['x0'],y) for y in range(rect['y0'],rect['y1']+1)]+[(rect['x1'],y) for y in range(rect['y0'],rect['y1']+1)])
        edge=[p for p in edge if floor(t,p,True)]
        t['safe_distance']=field(t,edge); t['safe_key']=skey
    # Charging is allocated to the most depleted robot at each port.
    alloc={}
    for u in sorted(t['robots'],key=lambda u:u['energy']):
        if u.get('stunned'): continue
        available=[c for c in chargers if md(xy(u),c)<=1 and c not in alloc]
        if available and u['energy']<u['max_energy']-20:
            alloc[min(available)]=u['id']
    t['charge_alloc']=alloc

def danger(t,p,kind='melee'):
    key=(p,kind)
    if key in t['danger']: return t['danger'][key]
    value=0.; future=0.
    for e in t['enemies']:
        if e.get('stopped'): continue
        q=xy(e); dd=d2(p,q); ek=e['kind']
        if dd>144: continue
        visible=los(t,p,q)
        if ek=='melee':
            if visible:
                if dd<=2.25: now=5
                elif dd<=5: now=4.4
                elif dd<=16 and t['enemy_blinks'].get(e['id'],0)<=t['turn']: now=3.6
                else: now=0
                later=max(0,6.5-math.sqrt(dd))*.7
            else: now=0; later=max(0,4-md(p,q))*.3
        elif ek=='ranged':
            now=4 if dd<=25 and visible else 0
            later=max(0,7-math.sqrt(dd))*.5 if visible else 0
        elif ek=='avatar':
            now=2 if dd<=1 else .6 if dd<=4 else 0
            later=max(0,2.5-math.sqrt(dd))*.2
        else:
            now=.6 if dd<=9 and visible else 0
            later=.2 if dd<=16 else 0
        if ek=='melee' and kind!='avatar' and dd>2.25 and now>0:
            screened=any(r['kind']=='melee' and xy(r)!=p and d2(xy(r),q)<=2.25 for r in t['robots'])
            if screened: now*=.45 if kind=='scout' else .6
        if e.get('stunned'): now=0; later*=.5
        value+=now; future+=later
    if kind=='avatar':
        for e in t['ghosts']:
            dd=d2(p,xy(e))
            if dd<64 and e['kind'] in ('melee','ranged'):
                future+=max(0,8-math.sqrt(dd))*.65
        value=value*3.8+future*2.1
    elif kind=='scout': value=value*1.25+future*.5
    elif kind=='ranged': value=value*.95+future*.25
    else: value=value*.35+future*.1
    z=t['zone']; cur=t['harm_rect']; rect=t['rect']
    if not z.get('sudden_death') and not inside(p,cur): value+=z['damage']*(8 if kind=='avatar' else 2.4)
    if not inside(p,rect):
        start=z.get('shrink_starts_in')
        if start is not None and start<10: value+=outside(p,rect)*(.8 if kind=='avatar' else .4)
        elif z['state']=='shrinking': value+=outside(p,rect)*(.8 if kind=='avatar' else .4)
    t['danger'][key]=value
    return value

def available(t,u,p):
    if not floor(t,p): return False
    if p in t['enemy_at']:
        e=t['enemy_at'][p]
        moving=sum(prob for q,prob in t['pred'].get(e['id'],[]) if q!=p)>.5
        if u['kind']!='melee' or e['kind']=='melee' or not moving: return False
    uid=u['id']; here=xy(u)
    if p in t['reserved'] and t['reserved'][p]!=uid: return False
    occ=t['occ'].get(p)
    if occ and occ!=uid:
        order=t['orders'].get(occ)
        if order and order.get('end')!=p and order.get('end')!=here: return True
        other=t['own'][occ]
        if order is None and other['energy']!=0 and not other.get('stunned'):
            for dx,dy,_ in DIRS:
                q=(p[0]+dx,p[1]+dy)
                if q!=here and floor(t,q) and q not in t['occ'] and q not in t['enemy_at'] and q not in t['reserved']:
                    return True
        return False
    return True

def moves(t,u,steps=None):
    here=xy(u); out=[(here,[])]; seen={here}
    for _ in range(u.get('steps',1) if steps is None else steps):
        new=[]
        for p,path in out:
            if len(path)!=_: continue
            for dx,dy,d in DIRS:
                q=(p[0]+dx,p[1]+dy)
                if q in seen or not available(t,u,q): continue
                seen.add(q); new.append((q,path+[d]))
        out.extend(new)
    return out

def nav_hint(t,u,ds,ask=False):
    here=xy(u); sd=dist(t,ds,here)
    if sd<.5 or sd>=INF: return None
    if ask:
        for dx,dy,_ in DIRS:
            p=(here[0]+dx,here[1]+dy)
            uid=t['occ'].get(p)
            if uid and uid!=u['id'] and dist(t,ds,p)<sd and t['own'][uid]['energy']!=0:
                t['yield_next'][uid]=u['id']
    queue=[(sd,0,here,None)]; seen={here}; count=0
    while queue and count<180:
        _,cost,p,first=heapq.heappop(queue); count+=1
        if p!=here and dist(t,ds,p)<=max(0,sd-3): return first
        for dx,dy,d in DIRS:
            q=(p[0]+dx,p[1]+dy)
            if q in seen or not floor(t,q): continue
            if p==here:
                if not available(t,u,q): continue
            elif q in t['enemy_at'] or q in t['reserved'] or q in t['occ']:
                continue
            seen.add(q); nd=cost+1
            heapq.heappush(queue,(nd+dist(t,ds,q),nd,q,first or d))
    return None

def record(t,u,order,end=None,target=None,damage=0):
    p=end if end is not None else xy(u)
    if p!=xy(u) and p in t['occ'] and t['occ'][p]!=u['id'] and t['occ'][p] not in t['orders']:
        t['must_vacate'][t['occ'][p]]=u['id']
    t['reserved'][p]=u['id']; t['orders'][u['id']]={'order':order,'end':p}
    if target: t['assigned'][target]=t['assigned'].get(target,0)+damage
    return order

def attack_value(t,u,p,e,reach,damage,guaranteed=False):
    assigned=t['assigned'].get(e['id'],0); remain=e['hp']-assigned
    if remain<=-.5: return -.1,0
    if guaranteed: probability=1.
    else:
        probability=sum(prob for q,prob in t['pred'][e['id']] if d2(p,q)<=reach*reach and los(t,p,q))
    if probability<=0: return -.1,0
    value=1.
    if e['kind']=='avatar': value=1.8
    elif e['kind']=='ranged': value=1.13
    elif e['kind']=='scout': value=.72
    if e.get('stopped') and e['kind']!='avatar': value*=.8
    useful=min(damage,max(0,remain))
    result=useful*value*probability
    if remain<=damage+.1: result+= (2.2 if e['kind']!='avatar' else 7)*probability
    else: result+= 1.2*(1-remain/max(e['hp'],1))*probability
    return result,damage*probability

def best_attack(t,u,p,reach,damage):
    best=None; bv=0.; bd=0
    for e in t['enemies']:
        if d2(p,xy(e))>(reach+2)**2: continue
        v,d=attack_value(t,u,p,e,reach,damage)
        if v>bv: best=e; bv=v; bd=d
    return best,bv,bd

def combat_goal(t,u):
    p=xy(u); av=xy(t['avatar'])
    from_here=field(t,[p]) if t['enemies'] else None
    options=[]
    for e in t['enemies']:
        q=xy(e); d=dist(t,from_here,q)
        if d>24: continue
        if t['zone']['state']=='shrinking' and not inside(q,t['rect']) and d>5: continue
        # A nearby avatar is worth pursuing; do not abandon the formation for a distant scout.
        bias=-2.5 if e['kind']=='avatar' else 1.8 if e['kind']=='scout' else 0
        if e.get('stopped'): bias+=1.2
        ownclose=min((md(xy(v),q) for v in t['robots'] if v['kind']!='scout'),default=d)
        cost=d+bias+.12*max(0,md(av,q)-12)-min(2,(e.get('hp',44)-t['assigned'].get(e['id'],0)<12)*2)
        options.append((cost,e))
    if options:
        e=min(options,key=lambda a:a[0])[1]
        return e,field(t,[xy(e)])
    recent=[v for v in t['seen'].values() if t['turn']-v[2]<=7 and v[3]['kind']!='scout']
    if recent:
        old=min(recent,key=lambda v:md(p,(v[0],v[1])))
        if md(p,old[:2])<15 and inside(old[:2],t['rect']): return None,field(t,[old[:2]])
    return None,t['basefield']

def zone_urgent(t,u):
    if inside(xy(u),t['rect']): return False
    if not t['zone'].get('next'): return not inside(xy(u),t['zone']['current'])
    starts=t['zone'].get('shrink_starts_in')
    walk=dist(t,t['safe_distance'],xy(u))
    return t['zone']['state']=='shrinking' or starts is not None and starts<=walk/max(1,u.get('steps',1))+22

def charger_goal(t,u):
    p=xy(u); chargers=list(t['chargers']); urgent=zone_urgent(t,u) or t['zone']['state']=='shrinking'
    if not chargers: return None,None,INF
    from_here=field(t,[p]); opts=[]
    for c in chargers:
        goals=[q for q in [c]+[(c[0]+dx,c[1]+dy) for dx,dy,_ in DIRS] if floor(t,q) and inside(q,t['zone']['current']) and (not urgent or inside(q,t['rect']))]
        if not goals: continue
        walk=min((dist(t,from_here,q) for q in goals),default=INF)
        cost=walk+outside(c,t['rect'])*2
        opts.append((cost,c,goals,walk))
    if not opts: return None,None,INF
    cost,c,goals,walk=min(opts,key=lambda a:(a[0],a[1]))
    return c,field(t,goals),walk

def avatar_step(obs,u,t,m):
    here=xy(u); candidates=moves(t,u); enemies=t['enemies']
    near=min((md(here,xy(e)) for e in enemies if not e.get('stopped') and e['kind']!='scout'),default=100)
    # Safe repairs are planned before robots, so the patient knows to stay put.
    adj=[r for r in obs['units'][1:] if md(here,xy(r))==1 and (r['max_hp']-r['hp']>=5 or r['energy']<55)]
    if adj and not t['zone'].get('sudden_death') and danger(t,here,'avatar')<1 and near>=7:
        existing=u.get('repair')
        r=min(adj,key=lambda r:(0 if existing and existing['robot']==r['id'] else 1, r['energy']!=0, -(r['max_hp']-r['hp'])))
        if danger(t,xy(r),'melee')<.5:
            t['repair_target']=r['id']; return record(t,u,{'repair':r['id']})
    # Move to nearby patients between fights.
    goal=t['basefield']
    patients=[r for r in obs['units'][1:] if (r['energy']<45 or r['max_hp']-r['hp']>=8) and md(here,xy(r))<=7 and inside(xy(r),t['rect'])]
    if patients and not t['zone'].get('sudden_death') and near>=10:
        r=min(patients,key=lambda r:md(here,xy(r))-(5 if r['energy']==0 else 0))
        around=[(r['x']+dx,r['y']+dy) for dx,dy,_ in DIRS if floor(t,(r['x']+dx,r['y']+dy))]
        goal=field(t,around)
    hint=nav_hint(t,u,goal,not inside(here,t['rect']))
    ds0=dist(t,goal,here); best=None; bv=-1e9
    fighters=[r for r in t['robots'] if r['kind']!='scout']
    for p,path in candidates:
        cost=danger(t,p,'avatar')
        progress=max(-10,min(10,ds0-dist(t,goal,p)))*.55
        score=progress-cost
        if path and path[0]==hint: score+=1.6
        if not path: score+=.12
        if near<12:
            # Keep the fighting robots between the avatar and opponents.
            for e in enemies:
                if e.get('stopped') or e['kind']=='scout': continue
                dd=math.sqrt(d2(p,xy(e)))
                score-=max(0,8-dd)*1.25
            if fighters:
                support=min(md(p,xy(r)) for r in fighters)
                score-=max(0,support-6)*.4
        if not inside(p,t['rect']) and t['zone']['state']=='shrinking': score-=outside(p,t['rect'])*.5
        if score>bv: bv=score; best=(p,path)
    p,path=best
    target,val,dmg=best_attack(t,u,here,1,2)
    if target:
        if t['zone'].get('sudden_death') and u['hp']<=t['zone']['damage']:
            return record(t,u,{'attack':target['id']},target=target['id'],damage=dmg)
        stationary=-danger(t,here,'avatar')+.12
        # Attack only when not giving away health to a stronger enemy, or when the kill is immediate.
        if (target['hp']<=2 and val+stationary>bv-1) or (not path and danger(t,here,'avatar')<1.5):
            return record(t,u,{'attack':target['id']},target=target['id'],damage=dmg)
    return record(t,u,{'move':path} if path else {},p)

def robot_step(obs,u,t,m):
    here=xy(u); kind=u['kind']; hp=u['hp']; energy=u['energy']; maxhp=u['max_hp']
    if energy<=0 or u.get('stunned'): return record(t,u,{})
    vacate=u['id'] in t['must_vacate']
    near=min((md(here,xy(e)) for e in t['enemies'] if not e.get('stopped') and e['kind']!='scout'),default=100)
    if t['repair_target']==u['id'] and not vacate:
        if any(md(here,c)<=1 for c in t['chargers']) and energy<u['max_energy']-20: return record(t,u,{'charge':True})
        target,val,damage=best_attack(t,u,here,5 if kind=='ranged' else 1.5,4 if kind=='ranged' else 5)
        if target and kind!='scout': return record(t,u,{'attack':target['id']},target=target['id'],damage=damage)
        return record(t,u,{})
    target,goal=combat_goal(t,u)
    zone_rush=zone_urgent(t,u)
    combat=target is not None and near<=11
    c,cd,walk=charger_goal(t,u)
    drain=1 if kind=='scout' else 3 if kind=='ranged' else 2
    if energy>=u['max_energy']-8: m['charging']=False
    if c and (energy<drain*(walk+13)+12 or (not combat and energy<u['max_energy']*.6)):
        m['charging']=True
    charging=m.get('charging',False) and c is not None and (not combat or energy<drain*walk+13)
    atports=[c for c in t['chargers'] if md(here,c)<=1]
    safe_to_charge=inside(here,t['harm_rect']) or t['zone'].get('sudden_death') or (energy<=drain*3 and hp>t['zone']['damage']*2)
    if safe_to_charge and not vacate and (not t['zone'].get('sudden_death') or energy<6) and atports and energy<u['max_energy']-25 and (near>6 or energy<15):
        owned=any(t['charge_alloc'].get(c)==u['id'] for c in atports)
        if owned: return record(t,u,{'charge':True})
    # Rest and repair damaged robots before the next engagement.
    av=xy(t['avatar'])
    if hp>=maxhp-3: m['retreat']=False
    if hp<=maxhp*.36 and md(here,av)<12 and near>3: m['retreat']=True
    retreat=m.get('retreat',False) and (near>4 or hp<8)
    need_help=energy<70 and energy<drain*(walk+3)+12 and md(here,av)<min(walk+3,12) and near>4
    if need_help: retreat=True; charging=False
    if not combat and maxhp-hp>=8 and md(here,av)<6: retreat=True
    if t['zone'].get('sudden_death'):
        retreat=False
        if energy>=6: charging=False
    if charging: goal=cd; combat=False
    elif retreat:
        adj=[(av[0]+dx,av[1]+dy) for dx,dy,_ in DIRS if floor(t,(av[0]+dx,av[1]+dy))]
        goal=field(t,adj); combat=False
        if not vacate and md(here,av)==1 and near>6: return record(t,u,{})
    elif not combat:
        # Stay within support distance of the avatar. Scouts expose the route ahead.
        if not t['enemies'] and md(here,av)>12 and inside(av,t['rect']):
            goal=field(t,[av])
    if zone_rush:
        combat=False
        if not charging or c is None or not any(inside(p,t['rect']) for p in [c]+[(c[0]+dx,c[1]+dy) for dx,dy,_ in DIRS]): goal=t['basefield']
    moveset=moves(t,u)
    if vacate and len(moveset)>1:
        requester=t['own'].get(t['must_vacate'][u['id']])
        opts=[(p,path) for p,path in moveset if p!=here and (not requester or p!=xy(requester))]
        if opts: moveset=opts
    hint=nav_hint(t,u,goal,charging or retreat) if not combat else None
    ds0=dist(t,goal,here)
    best_order={}; best_end=here; best_target=None; best_dmg=0.; best_score=-1e9
    if kind=='scout':
        pulse=u.get('pulse_ready_in',1)==0 and energy>=21
        for p,path in moveset:
            score=(ds0-dist(t,goal,p))*(5.2 if zone_rush else .65)-danger(t,p,'scout')
            if path and path[0]==hint: score+=1.6
            if combat:
                ds=dist(t,goal,p)
                desired=3 if pulse else 6
                score-=abs(ds-desired)*.5
                if not pulse: score-=max(0,6-ds)*.7
                if md(p,av)>11: score-=.4*(md(p,av)-11)
            else:
                # The scout can explore ahead, but does not leave its army far behind.
                fighters=[r for r in t['robots'] if r['kind']!='scout']
                if fighters:
                    gap=min(md(p,xy(r)) for r in fighters)
                    score-=max(0,gap-5)*.7
            if not path: score+=.05
            if score>best_score: best_score=score; best_order={'move':path} if path else {}; best_end=p
        if pulse and not vacate:
            value=0
            for e in t['enemies']:
                prob=sum(v for p,v in t['pred'][e['id']] if d2(here,p)<=9 and los(t,here,p))
                if not prob: continue
                imm=t['immune'].get(e['id'],0)>t['turn'] or e.get('stunned')
                support=any(r['kind']!='scout' and d2(xy(r),xy(e))<49 for r in t['robots'])
                value+=prob*(.5 if imm else (6.0 if support and not e.get('stopped') and e['kind'] in ('melee','ranged','avatar') else 1.2))
            ps=value-danger(t,here,'scout')-.15
            if value>1.3 and ps>best_score:
                return record(t,u,{'pulse':True})
        return record(t,u,best_order,best_end)
    # Combatants evaluate movement and attacks together; focus fire is reserved in team memory.
    reach=5 if kind=='ranged' else 1.5; damage=4 if kind=='ranged' else 5
    factor=1.0+(1-hp/maxhp)*(.8 if kind=='ranged' else .3)
    for p,path in moveset:
        ds=dist(t,goal,p)
        progress=max(-8,min(8,ds0-ds))*(5.2 if zone_rush else .70 if combat else .9)
        score=progress-danger(t,p,kind)*factor
        if path and path[0]==hint: score+=1.6
        if not path: score+=.08
        if combat and kind=='ranged':
            score-=max(0,3-ds)*.9
            if target and d2(p,xy(target))<=25 and los(t,p,xy(target)): score+=.55
        if not combat and not charging and not retreat and dist(t,t['basefield'],p)<2: score+=.1
        e,val,expected=best_attack(t,u,p,reach,damage) if not path or kind=='melee' else (None,0,0)
        score+=val
        if score>best_score:
            best_score=score; best_order={'move':path} if path else {}; best_end=p; best_target=e['id'] if e else None; best_dmg=expected
            if e: best_order['attack']=e['id']
    # Dash uses the observed pre-walk positions, so its strike is reliable against fleeing avatars.
    if kind=='melee' and u.get('blink_ready_in',1)==0 and energy>=15 and (combat or zone_rush or ds0>4 and energy>70):
        occupied=set(t['occ'])|set(t['enemy_at'])|set(t['reserved'])
        for dy in range(-4,5):
            for dx in range(-4,5):
                if dx*dx+dy*dy>16 or dx==dy==0: continue
                dest=(here[0]+dx,here[1]+dy)
                if not floor(t,dest) or not los(t,here,dest): continue
                cells,_=ray(here,dest)
                land=next((p for p in reversed(cells) if p not in occupied),None)
                if land is None or not available(t,u,land): continue
                e=next((t['enemy_at'][p] for p in cells if p in t['enemy_at']),None)
                val,expected=attack_value(t,u,land,e,1.5,5,True) if e else (0,0)
                ds=dist(t,goal,land)
                progress=max(-8,min(8,ds0-ds))*(5.2 if zone_rush else .70 if combat else .9)
                score=progress-danger(t,land,kind)*factor+val-.75
                if not combat: score-=.5
                if score>best_score:
                    best_score=score; best_order={'blink':[dest[0],dest[1]]}; best_end=land; best_target=e['id'] if e else None; best_dmg=expected
    return record(t,u,best_order,best_end,best_target,best_dmg)

def step(obs,memory,team):
    memory=memory or {}
    if team.get('turn')!=obs['turn']: prepare(obs,team)
    u=next(u for u in obs['units'] if u['id']==obs['me'])
    if u['kind']=='avatar': order=record(team,u,{}) if u.get('stunned') else avatar_step(obs,u,team,memory)
    else: order=robot_step(obs,u,team,memory)
    return order,memory
