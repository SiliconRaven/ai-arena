"""Combat robot: melee (dash + move&attack), ranged (kite & snipe), scout (vision + pulse)."""
import time
from collections import deque

DN = ("N", "E", "S", "W")
DD = ((0, -1), (1, 0), (0, 1), (-1, 0))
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
    """Merge this turn's view into the shared map; refresh shared per-turn state once."""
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
    n = w * h
    dist = [-1] * n
    dq = deque()
    for i in srcs:
        if 0 <= i < n and dist[i] < 0 and g[i] != 2:
            dist[i] = 0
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


def walk(dist, blk, w, h, i, steps):
    """Follow the distance field downhill; returns (directions, final index)."""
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


def line_cells(o, t):
    x, y = o
    tx, ty = t
    dx = tx - x
    dy = ty - y
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    ax = abs(dx)
    ay = abs(dy)
    nx = ay if dx else None
    ny = ax if dy else None
    stx = 2 * ay if dx else None
    sty = 2 * ax if dy else None
    out = []
    while (x, y) != (tx, ty):
        if ny is None or (nx is not None and nx < ny):
            x += sx
            nx += stx
        elif nx is None or ny < nx:
            y += sy
            ny += sty
        else:
            x += sx
            y += sy
            nx += stx
            ny += sty
        out.append((x, y))
    return out


def inzone(i, w, z):
    x = i % w
    y = i // w
    return z["x0"] <= x <= z["x1"] and z["y0"] <= y <= z["y1"]


def zone_goal(g, blk, w, h, me_i, z, end):
    """Distance field toward the nearest floor cell inside rect z."""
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
                srcs.append(i)
    if not srcs:
        return None
    return bfs(g, blk, w, h, srcs, end)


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
    av = None
    for u in units:
        if u["id"] == mid:
            me = u
        elif u["kind"] == "avatar":
            av = u
    if me is None:
        return {}, memory
    memory = memory or {}
    kind = me["kind"]
    st = obs["rules"]["kinds"][kind]
    mx = me["x"]
    my = me["y"]
    here = my * w + mx
    atk = st["attack"]
    rng = st["range"]
    r2 = rng * rng
    maxe = me["max_energy"]
    energy = me["energy"]
    steps = int(me.get("steps", st["speed"]))
    enemies = obs["enemies"]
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
    held = team.get("hold", {}).get(mid) == turn
    avp = (av["x"], av["y"]) if av is not None else None

    # ---- shared per-turn target scoring -------------------------------------
    claim = team.setdefault("claim", {})
    focus = team.get("focus")
    adan = team.get("adan", 99)
    threat = None
    if avp is not None and enemies:
        near = [e for e in enemies if abs(e["x"] - avp[0]) + abs(e["y"] - avp[1]) <= 8]
        if near:
            threat = min(near, key=lambda e: (abs(e["x"] - avp[0]) + abs(e["y"] - avp[1]), e["id"]))

    def score(e):
        s = VAL.get(e["kind"], 50)
        s -= 2.5 * (abs(e["x"] - mx) + abs(e["y"] - my))
        hp = e["hp"]
        if atk and hp <= atk:
            s += 250
        if e.get("stopped"):
            s += 150
        if e.get("stunned"):
            s += 60
        if focus is not None and e["id"] == focus:
            s += 400
        if threat is not None and e["id"] == threat["id"]:
            s += 220
        if avp is not None and abs(e["x"] - avp[0]) + abs(e["y"] - avp[1]) <= 2:
            s += 130
        s -= 45 * claim.get(e["id"], 0)
        return s

    def hit_from(x, y, e):
        return (e["x"] - x) ** 2 + (e["y"] - y) ** 2 <= r2 and los(g, w, h, (x, y), (e["x"], e["y"]))

    # ---- zone compliance ----------------------------------------------------
    out_cur = not inzone(here, w, cur)
    out_next = nxt is not None and not inzone(here, w, nxt)
    ss = z.get("shrink_starts_in")
    hurry = out_cur or (out_next and (z.get("state") == "shrinking" or (ss is not None and ss <= 8)))

    # ---- energy -------------------------------------------------------------
    drain = st["drain"] + st["action_drain"]
    ch = memory.get("ch", 0)
    if energy <= max(26, 0.22 * maxe):
        ch = 1
    elif energy >= 0.85 * maxe or (ch and energy >= 0.5 * maxe and enemies):
        ch = 0
    memory["ch"] = ch
    if adan <= 3 and energy > 14:
        ch = 0
    if energy <= 8:
        ch = 1
        memory["ch"] = 1
    chargers = team.get("ch") or []
    cc = team.setdefault("cc", {})

    # ---- choose an action ---------------------------------------------------
    order = None
    pulse = st.get("pulse")
    blink = st.get("blink")
    tgt = None
    if enemies:
        tgt = max(enemies, key=score)

    # 1. held for repair: attack or charge in place, never move
    if held:
        if enemies and atk:
            cands = [e for e in enemies if hit_from(mx, my, e)]
            if cands:
                return {"attack": max(cands, key=score)["id"]}, memory
        if ch and chargers:
            return {"charge": True}, memory
        return {}, memory

    # 2. must get back inside the safe zone
    if hurry:
        d = zone_goal(g, blk, w, h, here, cur if out_cur else nxt, end)
        if d is not None and d[here] > 0:
            path, dest = walk(d, blk, w, h, here, steps)
            if path:
                order = {"move": path}
                if atk and st.get("move_and_attack"):
                    cands = [e for e in enemies if hit_from(dest % w, dest // w, e)]
                    if cands:
                        order["attack"] = max(cands, key=score)["id"]
                return order, memory

    if pulse and kind == "scout":
        pr = me.get("pulse_ready_in", 1)
        if pr == 0 and energy >= pulse["energy"] + 20 and enemies:
            rad = pulse["radius"]
            hits = [e for e in enemies
                    if not e.get("stunned") and (e["x"] - mx) ** 2 + (e["y"] - my) ** 2 <= rad * rad
                    and los(g, w, h, (mx, my), (e["x"], e["y"]))]
            good = any(e["kind"] == "avatar" for e in hits) or len(hits) >= 2
            if avp is not None:
                good = good or any(abs(e["x"] - avp[0]) + abs(e["y"] - avp[1]) <= 4 for e in hits)
            if good:
                return {"pulse": True}, memory

    if ch and chargers:
        goal = pick_charger(chargers, g, w, safe, here, mx, my, cc, mid, energy, maxe)
        if goal is not None:
            spots = [s for s in ([goal] if g[goal] != 2 else []) + neighbours(goal, w, h, g)]
            if here in spots:
                return {"charge": True}, memory
            srcs = [s for s in spots if not blk[s]]
            if srcs:
                d = bfs(g, blk, w, h, srcs, end)
                path, dest = walk(d, blk, w, h, here, steps)
                if path:
                    order = {"move": path}
                    if atk and st.get("move_and_attack"):
                        cands = [e for e in enemies if hit_from(dest % w, dest // w, e)]
                        if cands:
                            order["attack"] = max(cands, key=score)["id"]
                    return order, memory

    if enemies and atk:
        cands = [e for e in enemies if hit_from(mx, my, e)]
        if cands and kind != "melee":
            return {"attack": max(cands, key=score)["id"]}, memory

    # dash: strike a valuable enemy we cannot reach by walking this turn
    if blink and atk and enemies and me.get("blink_ready_in", 1) == 0 and energy >= blink["energy"] + 6:
        best = None
        bs = -1e9
        for e in sorted(enemies, key=score, reverse=True)[:4]:
            ddx = e["x"] - mx
            ddy = e["y"] - my
            if ddx * ddx + ddy * ddy > blink["range"] ** 2 or ddx * ddx + ddy * ddy <= r2:
                continue
            if not los(g, w, h, (mx, my), (e["x"], e["y"])):
                continue
            cells = line_cells((mx, my), (e["x"], e["y"]))
            ec = {(q["x"], q["y"]) for q in enemies}
            first = None
            for c in cells:
                if c in ec:
                    first = c
                    break
            if first != (e["x"], e["y"]):
                continue
            if any(g[c[1] * w + c[0]] == 2 for c in cells[:-1]):
                continue
            s = score(e)
            if e.get("stopped") or e.get("stunned"):
                s -= 100
            if s > bs:
                bs = s
                best = e
        if best is not None and bs > 60:
            return {"blink": [best["x"], best["y"]]}, memory

    if enemies and atk and kind == "melee":
        cands = [e for e in enemies if hit_from(mx, my, e)]
        d = field_to_enemy(g, blk, w, h, tgt, here, end)
        if d is not None:
            path, dest = walk(d, blk, w, h, here, steps)
            dx2 = dest % w
            dy2 = dest // w
            c2 = [e for e in enemies if hit_from(dx2, dy2, e)]
            if c2:
                o = {"attack": max(c2, key=score)["id"]}
                if path:
                    o["move"] = path
                return o, memory
            if cands:
                return {"attack": max(cands, key=score)["id"]}, memory
            if path:
                claim[tgt["id"]] = claim.get(tgt["id"], 0) + 1
                return {"move": path}, memory

    # scout: shadow the enemy from a safe distance
    if kind == "scout" and enemies:
        d = field_away(g, blk, w, h, enemies, here, end)
        if d is not None:
            path, dest = pick_band(d, blk, w, h, here, steps, safe, 8)
            if path:
                return {"move": path}, memory

    # ranged: close to firing distance, no further
    if kind == "ranged" and tgt is not None:
        d = bfs(g, blk, w, h, [tgt["y"] * w + tgt["x"]], end)
        path = []
        cur = here
        for _ in range(steps):
            if d[cur] < 0 or d[cur] <= 4:
                break
            nj = -1
            bn = None
            best = d[cur]
            x = cur % w
            for name, j in (("W", cur - 1), ("E", cur + 1), ("N", cur - w), ("S", cur + w)):
                if (name == "W" and not x) or (name == "E" and x == w - 1) or not (0 <= j < n):
                    continue
                if blk[j] or d[j] < 0 or d[j] >= best:
                    continue
                best = d[j]
                nj = j
                bn = name
            if nj < 0:
                break
            path.append(bn)
            blk[nj] = 1
            blk[cur] = 0
            cur = nj
        if path:
            claim[tgt["id"]] = claim.get(tgt["id"], 0) + 1
            return {"move": path}, memory

    if tgt is not None:
        claim[tgt["id"]] = claim.get(tgt["id"], 0) + 1
        d = field_to_enemy(g, blk, w, h, tgt, here, end)
        if d is not None:
            path, dest = walk(d, blk, w, h, here, steps)
            if path:
                o = {"move": path}
                if atk and st.get("move_and_attack"):
                    dx2 = dest % w
                    dy2 = dest // w
                    c2 = [e for e in enemies if hit_from(dx2, dy2, e)]
                    if c2:
                        o["attack"] = max(c2, key=score)["id"]
                return o, memory

    # hunt last seen / explore (combat robots stay together on the rally point)
    goal = None
    if kind != "scout":
        goal = team.get("rally")
        if goal is not None and abs(goal[0] - mx) + abs(goal[1] - my) <= 1:
            goal = None
    if goal is None:
        goal = hunt_goal(seen, turn, mx, my, w, h, team, safe, end, mid)
    if goal is not None:
        d = bfs(g, blk, w, h, [goal[1] * w + goal[0]] if g[goal[1] * w + goal[0]] != 2
                else neighbours(goal[1] * w + goal[0], w, h, g), end)
        path, dest = walk(d, blk, w, h, here, steps)
        if path:
            return {"move": path}, memory
    if not inzone(here, w, safe):
        d = zone_goal(g, blk, w, h, here, safe, end)
        if d is not None:
            path, dest = walk(d, blk, w, h, here, steps)
            if path:
                return {"move": path}, memory
    return ({} if order is None else order), memory


def path_ok(order):
    return bool(order) and bool(order.get("move"))


def neighbours(i, w, h, g):
    out = []
    x = i % w
    y = i // w
    if x > 0 and g[i - 1] != 2:
        out.append(i - 1)
    if x < w - 1 and g[i + 1] != 2:
        out.append(i + 1)
    if y > 0 and g[i - w] != 2:
        out.append(i - w)
    if y < h - 1 and g[i + w] != 2:
        out.append(i + w)
    return out


def dist_adj(a, b, w):
    dx = abs(a % w - b % w)
    dy = abs(a // w - b // w)
    return dx + dy


def field_to_enemy(g, blk, w, h, e, here, end):
    """Distance field to the free cells around an enemy (or to a remembered cell)."""
    i = e["y"] * w + e["x"]
    srcs = [j for j in neighbours(i, w, h, g) if not blk[j] or j == here]
    if not srcs:
        srcs = neighbours(i, w, h, g)
    if not srcs:
        return None
    return bfs(g, blk, w, h, srcs, end)


def field_away(g, blk, w, h, enemies, here, end):
    srcs = [e["y"] * w + e["x"] for e in enemies]
    return bfs(g, bytearray(len(g)), w, h, srcs, end)


def pick_band(d, blk, w, h, here, steps, safe, band):
    """Move so as to sit about `band` cells away from the enemies, inside the zone."""
    n = len(d)

    def val(i):
        v = d[i]
        if v < 0:
            v = band
        return (inzone(i, w, safe), min(v, band))

    path = []
    cur = here
    bv = val(cur)
    for _ in range(steps):
        nj = -1
        bn = None
        best = bv
        x = cur % w
        for name, j in (("W", cur - 1), ("E", cur + 1), ("N", cur - w), ("S", cur + w)):
            if (name == "W" and not x) or (name == "E" and x == w - 1) or not (0 <= j < n):
                continue
            if blk[j] or d[j] < 0:
                continue
            v = val(j)
            if v > best:
                best = v
                nj = j
                bn = name
        if nj < 0:
            break
        path.append(bn)
        blk[nj] = 1
        blk[cur] = 0
        cur = nj
        bv = best
    return path, cur


def name_for(a, b, w):
    if b == a - 1:
        return "W"
    if b == a + 1:
        return "E"
    if b == a - w:
        return "N"
    return "S"


def pick_charger(chargers, g, w, safe, here, mx, my, cc, mid, energy, maxe):
    best = None
    bd = 1e9
    for c in chargers:
        if cc.get(c) not in (None, mid):
            continue
        if not inzone(c, w, safe):
            off = 100
        else:
            off = 0
        d = abs(c % w - mx) + abs(c // w - my) + off
        if d < bd:
            bd = d
            best = c
    if best is not None:
        cc[best] = mid
    return best


def hunt_goal(seen, turn, mx, my, w, h, team, safe, end, mid):
    """Head for the most promising remembered enemy, else explore unknown space."""
    best = None
    bs = -1e9
    for eid, (x, y, t) in seen.items():
        age = turn - t
        if age > 40:
            continue
        kind = eid.split("-", 1)[1]
        v = VAL.get(kind.rstrip("0123456789"), 50)
        s = v - age * 6 - 2.0 * (abs(x - mx) + abs(y - my))
        if s > bs:
            bs = s
            best = (x, y)
    if best is not None:
        return best
    unk = team.get("unk") or set()
    ex = team.setdefault("ex", {})
    cands = []
    for i in list(unk):
        if inzone(i, w, safe) or not unk:
            pen = 60 * ex.get(i, 0)
            d = abs(i % w - mx) + abs(i // w - my) + pen
            cands.append((d, i))
    if not cands:
        return None
    cands.sort()
    d, i = cands[0]
    ex[i] = ex.get(i, 0) + 1
    return (i % w, i // w)
