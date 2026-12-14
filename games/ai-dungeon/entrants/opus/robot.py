from collections import deque

DIRS = (("N", 0, -1), ("E", 1, 0), ("S", 0, 1), ("W", -1, 0))
WALL, UNK = 35, 32


def update_team(obs, team):
    """Called by the first unit that runs each turn: map memory and enemy memory."""
    t = obs["turn"]
    if team.get("t") == t:
        return
    W, H = obs["width"], obs["height"]
    g = team.get("g")
    if g is None or len(g) != H:
        g = [bytearray(b" " * W) for _ in range(H)]
        team["g"] = g
        team["ch"] = set()
        team["seen"] = {}
    ch = team["ch"]
    for y, row in enumerate(obs["view"]):
        if not row.strip():
            continue
        r = g[y]
        for x, c in enumerate(row):
            if c != " ":
                o = ord(c)
                if r[x] != o:
                    r[x] = o
                    if c == "C":
                        ch.add((x, y))
    seen = team["seen"]
    for e in obs["enemies"]:
        seen[e["id"]] = (e["x"], e["y"], t, e["kind"], e["hp"], e["owner"], e.get("stopped", False))
    for k in [k for k, v in seen.items() if t - v[2] > 25 or not obs["in"][v[5]]]:
        del seen[k]
    team["t"] = t
    team["claim"] = set()


def passable(g, x, y):
    return 0 <= y < len(g) and 0 <= x < len(g[0]) and g[y][x] != WALL


def bfs(g, start, blocked=None, limit=10 ** 9, goals=None):
    """Distances from start over non-wall cells (unknown counts as floor). Returns dict cell->dist and parent dict."""
    H, W = len(g), len(g[0])
    dist = {start: 0}
    par = {start: None}
    q = deque([start])
    while q:
        c = q.popleft()
        d = dist[c]
        if d >= limit:
            continue
        if goals is not None and c in goals and c != start:
            break
        x, y = c
        for _, dx, dy in DIRS:
            nx, ny = x + dx, y + dy
            if 0 <= nx < W and 0 <= ny < H and g[ny][nx] != WALL:
                n = (nx, ny)
                if n in dist:
                    continue
                if blocked and n in blocked and (goals is None or n not in goals):
                    continue
                dist[n] = d + 1
                par[n] = c
                q.append(n)
    return dist, par


def first_dirs(par, start, goal, steps):
    path = []
    c = goal
    if c not in par:
        return []
    while par[c] is not None:
        path.append(c)
        c = par[c]
    path.reverse()
    out = []
    at = start
    for n in path[:steps]:
        for name, dx, dy in DIRS:
            if (at[0] + dx, at[1] + dy) == n:
                out.append(name)
                break
        at = n
    return out


def los(g, origin, target):
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    if dx == 0 and dy == 0:
        return True
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    adx, ady = abs(dx), abs(dy)
    # integer version of the fraction stepping: next_x = (2k+1)/(2adx)
    nx_num, ny_num = 1, 1  # next_x = nx_num/(2*adx), next_y = ny_num/(2*ady)
    while (x, y) != (tx, ty):
        if ady == 0 or (adx != 0 and nx_num * ady < ny_num * adx):
            x += sx
            nx_num += 2
        elif adx == 0 or ny_num * adx < nx_num * ady:
            y += sy
            ny_num += 2
        else:
            if g[y][x + sx] == WALL or g[y + sy][x] == WALL:
                return False
            x, y = x + sx, y + sy
            nx_num += 2
            ny_num += 2
        if (x, y) != (tx, ty) and g[y][x] == WALL:
            return False
    return True


def line_cells(origin, target):
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    adx, ady = abs(dx), abs(dy)
    nx_num, ny_num = 1, 1
    cells = []
    while (x, y) != (tx, ty):
        if ady == 0 or (adx != 0 and nx_num * ady < ny_num * adx):
            x += sx
            nx_num += 2
        elif adx == 0 or ny_num * adx < nx_num * ady:
            y += sy
            ny_num += 2
        else:
            x, y = x + sx, y + sy
            nx_num += 2
            ny_num += 2
        cells.append((x, y))
    return cells


def d2(a, b):
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2


def zone_target(obs):
    z = obs["zone"]
    return z["next"] or z["current"]


def in_rect(c, r, margin=0):
    return r["x0"] + margin <= c[0] <= r["x1"] - margin and r["y0"] + margin <= c[1] <= r["y1"] - margin


def bfs_targets(g, start, targets, limit=300):
    """Distances from start to each of `targets` (stops once all are reached)."""
    H, W = len(g), len(g[0])
    left = set(targets)
    dist = {start: 0}
    out = {}
    if start in left:
        out[start] = 0
        left.discard(start)
    q = deque([start])
    while q and left:
        c = q.popleft()
        d = dist[c]
        if d >= limit:
            continue
        x, y = c
        for _, dx, dy in DIRS:
            nx, ny = x + dx, y + dy
            if 0 <= nx < W and 0 <= ny < H and g[ny][nx] != WALL:
                n = (nx, ny)
                if n in dist:
                    continue
                dist[n] = d + 1
                if n in left:
                    out[n] = d + 1
                    left.discard(n)
                q.append(n)
    return out


def dist_field(g, start, limit=400, budget=0.02):
    """BFS distance field from start as an array of unsigned shorts (65535 = unreached); stops after `budget` s."""
    from array import array
    import time
    t0 = time.perf_counter()
    cnt = 0
    H, W = len(g), len(g[0])
    INF = 65535
    dist = array("H", [INF]) * (W * H)
    sx, sy = start
    if not (0 <= sx < W and 0 <= sy < H):
        return dist
    dist[sy * W + sx] = 0
    q = deque([sy * W + sx])
    flat = b"".join(bytes(r) for r in g)
    while q:
        i = q.popleft()
        cnt += 1
        if cnt & 511 == 0 and time.perf_counter() - t0 > budget:
            break
        d = dist[i] + 1
        if d > limit:
            continue
        x = i % W
        for j in ((i - W) if i >= W else -1, (i + W) if i + W < W * H else -1, (i - 1) if x > 0 else -1, (i + 1) if x + 1 < W else -1):
            if j >= 0 and dist[j] == INF and flat[j] != 35:
                dist[j] = d
                q.append(j)
    return dist


def reach_ok(g, a, b, r):
    return d2(a, b) <= r * r and los(g, a, b)


def pick_attack(g, pos, enemies, r):
    cands = [e for e in enemies if reach_ok(g, pos, (e["x"], e["y"]), r)]
    if not cands:
        return None
    return min(cands, key=lambda e: (e["kind"] != "avatar", e["hp"], e["kind"] == "scout", e["id"]))["id"]


def near_charger(team, pos):
    for c in team["ch"]:
        if abs(c[0] - pos[0]) + abs(c[1] - pos[1]) <= 1:
            return True
    return False


def step(obs, memory, team):
    update_team(obs, team)
    memory = memory or {}
    g = team["g"]
    t = obs["turn"]
    me = next(u for u in obs["units"] if u["id"] == obs["me"])
    if me["energy"] == 0:
        return {}, memory
    kind = me["kind"]
    st = obs["rules"]["kinds"][kind]
    here = (me["x"], me["y"])
    av = next((u for u in obs["units"] if u["kind"] == "avatar"), None)
    avp = (av["x"], av["y"]) if av else here
    home = team.get("home", avp)
    enemies = [e for e in obs["enemies"]]
    live = [e for e in enemies if not e.get("stopped")]
    nplayers = sum(1 for x in obs["in"] if x)
    zstate = obs["zone"]["state"]
    own_cells = {(u["x"], u["y"]) for u in obs["units"]} - {here}
    en_cells = {(e["x"], e["y"]) for e in enemies}
    steps = me.get("steps", 1)
    # ---- engagement radius around the avatar
    eng_av = 6.5
    if zstate == "final" or nplayers == 2:
        eng_av = 9.0
    eng_me = 3.0
    zc = obs["zone"]["current"]
    if not in_rect(here, zc) and av:
        a = pick_attack(g, here, enemies, st["range"]) if st["attack"] else None
        if a:
            return {"attack": a}, memory
        dist, par = bfs(g, here, blocked=own_cells | en_cells, limit=120, goals={avp})
        if avp not in dist:
            dist, par = bfs(g, here, limit=120, goals={avp})
        mv = first_dirs(par, here, avp, steps)
        if mv:
            return {"move": mv[:1]}, memory
    if kind == "scout":
        return scout_step(obs, memory, team, me, st, here, avp, home, enemies, live, own_cells, en_cells)
    targets = []
    for e in enemies:
        p = (e["x"], e["y"])
        if (d2(p, avp) <= eng_av * eng_av or d2(p, here) <= eng_me * eng_me) and d2(p, avp) <= (eng_av + 2) ** 2:
            targets.append(e)
        elif e["kind"] == "ranged" and d2(p, here) <= 36 and d2(p, avp) <= 144:
            targets.append(e)
        elif e["kind"] == "avatar" and ((d2(p, here) <= 36 and d2(p, avp) <= 256) or d2(p, avp) <= 144):
            targets.append(e)
    rng = st["range"]
    if targets:
        # attack in place if something is in reach
        now = pick_attack(g, here, targets, rng) or pick_attack(g, here, enemies, rng)
        if now is not None:
            return {"attack": now}, memory
        goals = {(e["x"], e["y"]) for e in targets}
        dist, par = bfs(g, here, blocked=own_cells | en_cells, limit=40, goals=None)
        best, bs = None, None
        for e in targets:
            p = (e["x"], e["y"])
            # distance to any cell next to p
            dd = None
            for _, dx, dy in DIRS:
                n = (p[0] + dx, p[1] + dy)
                if n in dist and (dd is None or dist[n] < dd):
                    dd = dist[n]
            if dd is None:
                dd = 60 + abs(p[0] - here[0]) + abs(p[1] - here[1])
            s = dd * 2 + e["hp"] / 6.0 - (14 if e["kind"] == "avatar" else 0) + (4 if e["kind"] == "scout" else 0)
            s += (d2(p, avp) ** 0.5) * 0.3
            if bs is None or s < bs:
                best, bs = (e, dd), s
        e, dd = best
        p = (e["x"], e["y"])
        # blink when walking won't reach this turn
        bl = st.get("blink")
        if bl and me.get("blink_ready_in", 1) == 0 and me["energy"] >= bl["energy"] + 15 and dd >= 1:
            for cand in sorted(targets, key=lambda x: (x["kind"] != "avatar", x["hp"])):
                cp = (cand["x"], cand["y"])
                if d2(here, cp) > bl["range"] ** 2 or d2(here, cp) <= 2:
                    continue
                if not los(g, here, cp) or g[cp[1]][cp[0]] == WALL:
                    continue
                path = line_cells(here, cp)
                first = next((c for c in path if c in en_cells), None)
                if first != cp:
                    continue
                if not any(c not in own_cells and c not in en_cells and g[c[1]][c[0]] != WALL for c in path[:-1]):
                    continue
                return {"blink": [cp[0], cp[1]]}, memory
        # walk toward best target
        goal = None
        gd = None
        for _, dx, dy in DIRS:
            n = (p[0] + dx, p[1] + dy)
            if n in dist and (gd is None or dist[n] < gd):
                goal, gd = n, dist[n]
        mv = first_dirs(par, here, goal, steps) if goal else []
        if not mv:
            dist2, par2 = bfs(g, here, limit=60, goals={p})
            mv = first_dirs(par2, here, p, steps)
            mv = mv[:1]
            if mv:
                n = (here[0] + dict((a, (b, c)) for a, b, c in DIRS)[mv[0]][0], here[1] + dict((a, (b, c)) for a, b, c in DIRS)[mv[0]][1])
                if n in own_cells or n in en_cells:
                    mv = []
        if mv:
            at = here
            for m in mv:
                for name, dx, dy in DIRS:
                    if name == m:
                        at = (at[0] + dx, at[1] + dy)
            order = {"move": mv}
            if st.get("move_and_attack"):
                a = pick_attack(g, at, enemies, rng)
                if a:
                    order["attack"] = a
            return order, memory
        return {}, memory
    # ---- no fight: energy, repair, guard
    near_en = min((d2(here, (e["x"], e["y"])) for e in live), default=999)
    if near_charger(team, here) and me["energy"] <= me["max_energy"] - 35 and near_en > 25:
        return {"charge": True}, memory
    zt = zone_target(obs)
    chs_all = [c for c in team["ch"] if in_rect(c, zt, -1) and in_rect(c, zc, -1)]
    chs = [c for c in chs_all if abs(c[0] - avp[0]) + abs(c[1] - avp[1]) <= 12]
    if not chs:
        chs = [c for c in chs_all if abs(c[0] - here[0]) + abs(c[1] - here[1]) <= 20]
    nearest = min((abs(c[0] - here[0]) + abs(c[1] - here[1]) for c in chs), default=None)
    low = nearest is not None and me["energy"] < max(70, nearest * 2.2 + 30)
    memory["chg"] = (memory.get("chg") or low) and me["energy"] < me["max_energy"] - 35 and nearest is not None
    if memory["chg"]:
        tgt = min(chs, key=lambda c: (abs(c[0] - here[0]) + abs(c[1] - here[1]), c))
        cells = set()
        for dx, dy in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)):
            n = (tgt[0] + dx, tgt[1] + dy)
            if passable(g, n[0], n[1]) and g[n[1]][n[0]] != UNK and in_rect(n, zc):
                cells.add(n)
        free = cells - own_cells - en_cells
        if free:
            dist, par = bfs(g, here, blocked=own_cells | en_cells, limit=60, goals=free)
            reach = [c for c in free if c in dist]
            if reach:
                c = min(reach, key=lambda c: dist[c])
                mv = first_dirs(par, here, c, steps)
                if mv:
                    return {"move": mv}, memory
        # wait near the charger for a free spot
        if abs(tgt[0] - here[0]) + abs(tgt[1] - here[1]) > 3:
            dist, par = bfs(g, here, blocked=en_cells, limit=60, goals={tgt})
            mv = first_dirs(par, here, tgt, steps)
            DD = {a: (b, cc) for a, b, cc in DIRS}
            if mv:
                n = (here[0] + DD[mv[0]][0], here[1] + DD[mv[0]][1])
                if n not in own_cells and n not in en_cells:
                    return {"move": mv[:1]}, memory
        return {}, memory
    hurt = me["hp"] <= me["max_hp"] * 0.6 or (me["energy"] < 60 and not chs)
    if hurt and av and near_en > 36:
        if abs(avp[0] - here[0]) + abs(avp[1] - here[1]) == 1:
            return {}, memory
        dist, par = bfs(g, here, blocked=own_cells | en_cells, limit=80)
        best = None
        for _, dx, dy in DIRS:
            n = (avp[0] + dx, avp[1] + dy)
            if n in dist and (best is None or dist[n] < best[0]):
                best = (dist[n], n)
        if best:
            mv = first_dirs(par, here, best[1], steps)
            if mv:
                return {"move": mv}, memory
    # guard: stay within 3 of the avatar (not adjacent unless needed)
    da = abs(avp[0] - here[0]) + abs(avp[1] - here[1])
    avn = team.get("av_next", avp)
    if here == avn or da <= 1 or abs(avn[0] - here[0]) + abs(avn[1] - here[1]) <= 1:
        best, bs = None, None
        for name, dx, dy in DIRS:
            n = (here[0] + dx, here[1] + dy)
            if not passable(g, n[0], n[1]) or n in own_cells or n in en_cells or n == avn or n == avp:
                continue
            dn = abs(avn[0] - n[0]) + abs(avn[1] - n[1])
            s = abs(dn - 2.5) + (5 if n in team.get("claim", ()) else 0)
            if bs is None or s < bs:
                best, bs = name, s
        if best:
            dx, dy = {a: (b, c) for a, b, c in DIRS}[best]
            team.setdefault("claim", set()).add((here[0] + dx, here[1] + dy))
            return {"move": [best]}, memory
    if da > 3:
        dist, par = bfs(g, here, blocked=own_cells | en_cells, limit=80, goals={avp})
        if avp not in dist:
            dist, par = bfs(g, here, limit=80, goals={avp})
        mv = first_dirs(par, here, avp, steps)
        if mv:
            at = here
            DD = {a: (b, c) for a, b, c in DIRS}
            out = []
            for m in mv:
                n = (at[0] + DD[m][0], at[1] + DD[m][1])
                if n in own_cells or n == avp:
                    break
                out.append(m)
                at = n
            if out:
                return {"move": out}, memory
    return {}, memory


def scout_step(obs, memory, team, me, st, here, avp, home, enemies, live, own_cells, en_cells):
    g = team["g"]
    t = obs["turn"]
    pulse = st.get("pulse")
    steps = me.get("steps", 1)
    # pulse enemies near us when they threaten our units
    if pulse and me.get("pulse_ready_in", 1) == 0 and me["energy"] >= pulse["energy"] + 20:
        hit = [e for e in live if not e.get("stunned") and d2(here, (e["x"], e["y"])) <= pulse["radius"] ** 2
               and los(g, here, (e["x"], e["y"])) and e["kind"] != "scout"]
        if hit:
            return {"pulse": True}, memory
    DD = {a: (b, c) for a, b, c in DIRS}
    near = [(d2(here, (e["x"], e["y"])), e) for e in live if e["kind"] in ("melee", "ranged")]
    # flee if a fighter is close and our pulse is not ready
    danger = [e for dd, e in near if dd <= 16]
    if danger:
        best, bs = None, None
        for name, dx, dy in [(None, 0, 0)] + list(DIRS):
            n = (here[0] + dx, here[1] + dy)
            if name and (not passable(g, n[0], n[1]) or n in own_cells or n in en_cells):
                continue
            s = -min(d2(n, (e["x"], e["y"])) for e in danger) + 0.3 * (abs(n[0] - avp[0]) + abs(n[1] - avp[1]))
            if bs is None or s < bs:
                best, bs = name, s
        if best:
            return {"move": [best]}, memory
        return {}, memory
    near_en = min((dd for dd, e in near), default=999)
    if any(abs(c[0] - here[0]) + abs(c[1] - here[1]) <= 1 for c in team["ch"]) and me["energy"] <= me["max_energy"] - 35 and near_en > 49:
        return {"charge": True}, memory
    memory["chg"] = (memory.get("chg") or me["energy"] < 80) and me["energy"] < me["max_energy"] - 35
    goal = None
    if memory["chg"] and team["ch"]:
        goal = min(team["ch"], key=lambda c: abs(c[0] - here[0]) + abs(c[1] - here[1]))
    elif t < 60 or (t % 40 < 25 and not [1 for c in team["ch"] if in_rect(c, zone_target(obs), 1)]) or t % 50 < 15:
        # explore: nearest unknown cell, preferring the coming zone, not too far from the avatar
        zt = zone_target(obs)
        dist, par = bfs(g, here, blocked=own_cells, limit=30)
        best = None
        for c, dd in dist.items():
            if g[c[1]][c[0]] == UNK and abs(c[0] - avp[0]) + abs(c[1] - avp[1]) <= 22:
                sc = dd + (0 if in_rect(c, zt) else 12)
                if best is None or sc < best[0]:
                    best = (sc, c)
        if best:
            mv = first_dirs(par, here, best[1], steps)
            if mv:
                return {"move": mv}, memory
        goal = avp
    else:
        goal = avp
    if goal is not None:
        da = abs(goal[0] - here[0]) + abs(goal[1] - here[1])
        if goal == avp and da <= 3:
            return {}, memory
        dist, par = bfs(g, here, blocked=own_cells | en_cells, limit=100, goals={goal})
        mv = first_dirs(par, here, goal, steps)
        out, at = [], here
        for m in mv:
            n = (at[0] + DD[m][0], at[1] + DD[m][1])
            if n in own_cells or n == avp:
                break
            out.append(m)
            at = n
        if out:
            return {"move": out}, memory
    return {}, memory
