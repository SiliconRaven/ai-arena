"""Avatar: survive. Keeps a safety margin from every known enemy, stays in the zone, repairs hurt robots."""
import time
from collections import deque

VAL = {"avatar": 1000, "ranged": 130, "melee": 110, "scout": 45}
_TVAL = bytearray(256)
_TVAL[46] = 1
_TVAL[35] = 2
_TVAL[67] = 3
_TVAL = bytes(_TVAL)
_TMARK = bytearray(b"." * 256)
_TMARK[46] = _TMARK[35] = _TMARK[67] = 88
_TMARK = bytes(_TMARK)


def sync(team, obs):
    w = obs["width"]
    h = obs["height"]
    n = w * h
    turn = obs["turn"]
    g = team.get("g")
    if g is None or len(g) != n:
        g = team["g"] = bytearray(n)
        team["unk"] = set(range(0, n, w * 4 + 4))
        team["ch"] = []
        team["mt"] = -1
    if team.get("mt") != turn:
        data = ("\n".join(obs["view"])).encode()
        rv = data.translate(_TVAL)
        mk = data.translate(_TMARK)
        stride = w + 1
        unk = team["unk"]
        ch = team["ch"]
        for y in range(h):
            s = y * stride
            lo = mk.find(88, s, s + w)
            if lo < 0:
                continue
            hi = mk.rfind(88, s, s + w)
            base = y * w
            for k in range(lo - s, hi - s + 1):
                v = rv[s + k]
                if v:
                    gi = base + k
                    if not g[gi]:
                        g[gi] = v
                        if v == 3:
                            ch.append(gi)
                        if (k & 3) == 0 and (y & 3) == 0:
                            unk.discard(gi)
        team["mt"] = turn
    if team.get("st") != turn:
        team["st"] = turn
        seen = team.setdefault("seen", {})
        for e in obs["enemies"]:
            seen[e["id"]] = (e["x"], e["y"], turn)
        team["claim"] = {}
        team["cc"] = {}
        team["hold"] = {}
        team["ex"] = {}
    return g, team["seen"]


def bfs(g, blk, w, h, srcs, end=0.0):
    """srcs: list of (index, initial distance)."""
    n = w * h
    dist = [-1] * n
    dq = deque()
    for i, d0 in srcs:
        if 0 <= i < n and dist[i] < 0 and g[i] != 2:
            dist[i] = d0
            dq.append(i)
    pop = dq.popleft
    ap = dq.append
    cnt = 0
    while dq:
        i = pop()
        d = dist[i] + 1
        x = i % w
        if x:
            j = i - 1
            if dist[j] < 0 and g[j] != 2 and not blk[j]:
                dist[j] = d
                ap(j)
        if x != w - 1:
            j = i + 1
            if dist[j] < 0 and g[j] != 2 and not blk[j]:
                dist[j] = d
                ap(j)
        if i >= w:
            j = i - w
            if dist[j] < 0 and g[j] != 2 and not blk[j]:
                dist[j] = d
                ap(j)
        if i < n - w:
            j = i + w
            if dist[j] < 0 and g[j] != 2 and not blk[j]:
                dist[j] = d
                ap(j)
        cnt += 1
        if end and (cnt & 63) == 0 and time.monotonic() > end:
            break
    return dist


def los(g, w, h, o, t):
    x, y = o
    tx, ty = t
    dx = tx - x
    dy = ty - y
    if dx == 0 and dy == 0:
        return True
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    ax = abs(dx)
    ay = abs(dy)
    nx = ay if dx else None
    ny = ax if dy else None
    stx = 2 * ay if dx else None
    sty = 2 * ax if dy else None
    while (x, y) != (tx, ty):
        if ny is None or (nx is not None and nx < ny):
            x += sx
            nx += stx
        elif nx is None or ny < nx:
            y += sy
            ny += sty
        else:
            if g[y * w + x + sx] == 2 or g[(y + sy) * w + x] == 2:
                return False
            x += sx
            y += sy
            nx += stx
            ny += sty
        if (x, y) != (tx, ty) and g[y * w + x] == 2:
            return False
    return True


def inzone(i, w, z):
    x = i % w
    y = i // w
    return z["x0"] <= x <= z["x1"] and z["y0"] <= y <= z["y1"]


def zone_goal(g, blk, w, h, z, end):
    srcs = []
    x0 = max(0, z["x0"])
    x1 = min(w - 1, z["x1"])
    y0 = max(0, z["y0"])
    y1 = min(h - 1, z["y1"])
    for y in range(y0, y1 + 1):
        base = y * w
        for x in range(x0, x1 + 1):
            i = base + x
            if g[i] != 2:
                srcs.append((i, 0))
    if not srcs:
        return None
    return bfs(g, blk, w, h, srcs, end)


def walk(dist, blk, w, h, i, steps):
    path = []
    for _ in range(steps):
        best = dist[i]
        if best < 0:
            break
        bj = -1
        bn = None
        x = i % w
        if x:
            j = i - 1
            v = dist[j]
            if 0 <= v < best and not blk[j]:
                best = v
                bj = j
                bn = "W"
        if x != w - 1:
            j = i + 1
            v = dist[j]
            if 0 <= v < best and not blk[j]:
                best = v
                bj = j
                bn = "E"
        if i >= w:
            j = i - w
            v = dist[j]
            if 0 <= v < best and not blk[j]:
                best = v
                bj = j
                bn = "N"
        j = i + w
        v = dist[j] if j < len(dist) else -1
        if 0 <= v < best and not blk[j]:
            best = v
            bj = j
            bn = "S"
        if bj < 0:
            break
        path.append(bn)
        blk[bj] = 1
        blk[i] = 0
        i = bj
    return path, i


REACH = {"melee": 4, "ranged": 5, "scout": 3, "avatar": 1}


def step(obs, memory, team):
    t0 = time.monotonic()
    units = obs["units"]
    share = 0.8 * obs["turn_limit"] / max(1, len(units))
    end = t0 + share * 0.38
    g, seen = sync(team, obs)
    w = obs["width"]
    h = obs["height"]
    n = w * h
    turn = obs["turn"]
    mid = obs["me"]
    me = None
    for u in units:
        if u["id"] == mid:
            me = u
    if me is None:
        return {}, memory
    memory = memory or {}
    av = obs["rules"]["avatar"]
    mx = me["x"]
    my = me["y"]
    here = my * w + mx
    steps = int(me.get("steps", av["speed"]))
    enemies = obs["enemies"]
    robots = [u for u in units if u["kind"] != "avatar"]
    blk = bytearray(n)
    for u in units:
        blk[u["y"] * w + u["x"]] = 1
    for e in enemies:
        blk[e["y"] * w + e["x"]] = 1
    blk[here] = 0
    z = obs["zone"]
    cur = z["current"]
    nxt = z["next"]
    safe = nxt or cur

    # ---- danger field: distance from every enemy minus its reach -------------
    srcs = []
    for e in enemies:
        srcs.append((e["y"] * w + e["x"], -REACH.get(e["kind"], 1)))
    for eid, (x, y, t) in seen.items():
        age = turn - t
        if 0 < age <= 12 and eid not in {e["id"] for e in enemies}:
            k = eid.split("-", 1)[1].rstrip("0123456789")
            srcs.append((y * w + x, -REACH.get(k, 1) + age))
    danger = bfs(g, blk, w, h, srcs, end) if srcs else None

    def marg(i):
        if danger is None:
            return 40
        v = danger[i]
        if v < 0:
            return 5
        return min(v, 40)

    out_cur = not inzone(here, w, cur)
    out_next = nxt is not None and not inzone(here, w, nxt)
    ss = z.get("shrink_starts_in")
    hurry = out_cur or (out_next and (z.get("state") == "shrinking" or (ss is not None and ss <= 8)))

    # ---- shared orders for the squad (the avatar is the first unit to run) ----
    kinds = obs["rules"]["kinds"]
    combat = [u for u in robots if kinds[u["kind"]]["attack"] > 0]
    bs = -1e18
    focus = None
    for e in enemies:
        v = VAL.get(e["kind"], 50)
        dmin = min([abs(e["x"] - r["x"]) + abs(e["y"] - r["y"]) for r in combat] or [99])
        s = v - 2.0 * dmin - 4.0 * (abs(e["x"] - mx) + abs(e["y"] - my))
        if e["hp"] <= 5:
            s += 250
        if e.get("stopped"):
            s += 200
        if e.get("stunned"):
            s += 50
        if s > bs:
            bs = s
            focus = e["id"]
    team["focus"] = focus
    team["adan"] = marg(here)
    rally = None
    if not enemies:
        bb = -1e18
        for eid, (x, y, t) in seen.items():
            age = turn - t
            if age > 30:
                continue
            v = VAL.get(eid.split("-", 1)[1].rstrip("0123456789"), 50) - age * 5
            v -= 0.5 * min([abs(x - r["x"]) + abs(y - r["y"]) for r in combat] or [0])
            if v > bb:
                bb = v
                rally = (x, y)
        if rally is None:
            unk = team.get("unk") or ()
            if unk:
                cx = mx
                cy = my
                if combat:
                    cx = sum(r["x"] for r in combat) // len(combat)
                    cy = sum(r["y"] for r in combat) // len(combat)
                cands = [i for i in unk if inzone(i, w, safe)] or list(unk)
                if cands:
                    i = min(cands, key=lambda i: abs(i % w - cx) + abs(i // w - cy))
                    rally = (i % w, i // w)
        if rally is None:
            rally = ((safe["x0"] + safe["x1"]) // 2, (safe["y0"] + safe["y1"]) // 2)
    team["rally"] = rally

    # ---- repair bookkeeping -------------------------------------------------
    rep = me.get("repair")

    def need_rep(r):
        return r["energy"] == 0 or r["max_hp"] - r["hp"] >= 14

    def hurt(r):
        return r["energy"] == 0 or r["max_hp"] - r["hp"] >= 5

    adj = [r for r in robots if abs(r["x"] - mx) + abs(r["y"] - my) == 1]
    margin = marg(here)
    safe_now = margin >= 3
    patient = None
    cands = [r for r in adj if hurt(r)]
    if cands:
        patient = min(cands, key=lambda r: (r["energy"] != 0, r["hp"] / max(1, r["max_hp"]), r["id"]))
    if patient is not None and safe_now and not hurry:
        team.setdefault("hold", {})[patient["id"]] = turn
        return {"repair": patient["id"]}, memory

    # ---- go repair a robot that is badly hurt, when it is safe to walk to it --
    if safe_now and margin >= 4 and not hurry:
        needy = [r for r in robots if need_rep(r)]
        if needy:
            target = min(needy, key=lambda r: (r["energy"] != 0, abs(r["x"] - mx) + abs(r["y"] - my)))
            d = bfs(g, blk, w, h, [(target["y"] * w + target["x"], 0)], end)
            path, dest = walk(d, blk, w, h, here, steps)
            if path and d[here] >= 0 and d[here] <= 14:
                return {"move": path}, memory

    # ---- zone compliance ----------------------------------------------------
    edge = min(mx - cur["x0"], cur["x1"] - mx, my - cur["y0"], cur["y1"] - my)
    if z.get("state") == "shrinking" and edge <= 3:
        hurry = True
    if hurry:
        if out_cur:
            tz = cur
        elif out_next:
            tz = nxt
        else:
            cx = (cur["x0"] + cur["x1"]) // 2
            cy = (cur["y0"] + cur["y1"]) // 2
            tz = {"x0": cx - 2, "y0": cy - 2, "x1": cx + 2, "y1": cy + 2}
        d = zone_goal(g, blk, w, h, tz, end)
        if d is not None and d[here] > 0:
            path, dest = walk(d, blk, w, h, here, steps)
            if path:
                memory["prev"] = here
                return {"move": path}, memory

    # ---- local safety step --------------------------------------------------
    prev = memory.get("prev")
    best = here
    bs = score_cell(here, w, n, g, blk, danger, robots, mx, my, safe, nxt, cur, margin)
    x = mx
    y = my
    for name, (dx, dy) in zip(("N", "E", "S", "W"), ((0, -1), (1, 0), (0, 1), (-1, 0))):
        nx2 = x + dx
        ny2 = y + dy
        if not (0 <= nx2 < w and 0 <= ny2 < h):
            continue
        j = ny2 * w + nx2
        if blk[j] or g[j] == 2:
            continue
        s = score_cell(j, w, n, g, blk, danger, robots, mx, my, safe, nxt, cur, marg(j))
        if j == prev:
            s -= 60
        if s > bs:
            bs = s
            best = j
    memory["prev"] = here
    if best != here:
        name = "N" if best == here - w else "S" if best == here + w else "W" if best == here - 1 else "E"
        return {"move": [name]}, memory

    # ---- nothing better: chip an adjacent enemy ------------------------------
    r1 = av["range"]
    cands = [e for e in enemies if (e["x"] - mx) ** 2 + (e["y"] - my) ** 2 <= r1 * r1
             and los(g, w, h, (mx, my), (e["x"], e["y"]))]
    if cands:
        return {"attack": max(cands, key=lambda e: (VAL.get(e["kind"], 50) - e["hp"], e["id"]))["id"]}, memory
    return {}, memory


def score_cell(i, w, n, g, blk, danger, robots, mx, my, safe, nxt, cur, margin):
    s = margin * 100.0
    x = i % w
    y = i // w
    if not (cur["x0"] <= x <= cur["x1"] and cur["y0"] <= y <= cur["y1"]):
        s -= 20000
    if nxt is not None and not (nxt["x0"] <= x <= nxt["x1"] and nxt["y0"] <= y <= nxt["y1"]):
        s -= 4000
    elif nxt is not None:
        s += 500
    # stay close to our own robots (they shield, and repairs stay possible)
    sup = 0
    for r in robots:
        d = abs(r["x"] - x) + abs(r["y"] - y)
        if d <= 7:
            sup += 24 - 3 * d
    s += sup
    cx = (safe["x0"] + safe["x1"]) * 0.5
    cy = (safe["y0"] + safe["y1"]) * 0.5
    s -= 5.0 * (abs(x - cx) + abs(y - cy))
    # prefer cells with an escape route, dislike corners
    open_n = 0
    if x > 0 and g[i - 1] != 2 and not blk[i - 1]:
        open_n += 1
    if x < w - 1 and g[i + 1] != 2 and not blk[i + 1]:
        open_n += 1
    if y > 0 and g[i - w] != 2 and not blk[i - w]:
        open_n += 1
    if y < n // w - 1 and g[i + w] != 2 and not blk[i + w]:
        open_n += 1
    s += open_n * 12
    if i == mx + my * w:
        s += 5
    return s
