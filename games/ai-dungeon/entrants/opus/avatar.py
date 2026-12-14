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


THREAT = {"melee": (5.0, 3.0), "ranged": (6.0, 2.5), "avatar": (2.0, 0.6), "scout": (3.5, 0.4)}


def danger_at(c, threats):
    s = 0.0
    for (p, kind) in threats:
        r, w = THREAT.get(kind, (4.0, 1.0))
        dd = d2(c, p) ** 0.5
        if dd <= r:
            s += w * (r + 1 - dd)
    return s


def usable_chargers(team, rect):
    g = team["g"]
    out = []
    for c in team["ch"]:
        ok = False
        for dx, dy in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)):
            n = (c[0] + dx, c[1] + dy)
            if in_rect(n, rect, 1) and passable(g, n[0], n[1]) and g[n[1]][n[0]] != UNK:
                ok = True
                break
        if ok:
            out.append(c)
    return out


def step(obs, memory, team):
    update_team(obs, team)
    memory = memory or {}
    g = team["g"]
    t = obs["turn"]
    me = next(u for u in obs["units"] if u["id"] == obs["me"])
    here = (me["x"], me["y"])
    robots = [u for u in obs["units"] if u["kind"] != "avatar"]
    zt = zone_target(obs)
    zc = obs["zone"]["current"]
    threats = [((e["x"], e["y"]), e["kind"]) for e in obs["enemies"] if not e.get("stopped")]
    vis = {e["id"] for e in obs["enemies"]}
    for k, v in team["seen"].items():
        if k not in vis and t - v[2] <= 2 and not v[6]:
            threats.append(((v[0], v[1]), v[3]))
    # ---- home selection
    home = memory.get("home")
    zkey = (zt["x0"], zt["y0"], zt["x1"], zt["y1"])
    need = home is None or memory.get("zkey") != zkey or (t - memory.get("ht", -99) > 15 and home not in team["ch"])
    if home is not None and not in_rect(home, zt, 1):
        need = True
    if need:
        dist, _ = bfs(g, here, limit=110)
        cands = usable_chargers(team, zt)
        best, bs = None, None
        for c in cands:
            dd = dist.get(c)
            if dd is None:
                dd = 200 + abs(c[0] - here[0]) + abs(c[1] - here[1])
            pen = 0
            for k, v in team["seen"].items():
                if v[3] != "scout" and t - v[2] <= 20:
                    pen += max(0, 12 - (abs(v[0] - c[0]) + abs(v[1] - c[1]))) * 3
            cx, cy = (zt["x0"] + zt["x1"]) / 2, (zt["y0"] + zt["y1"]) / 2
            cen = (abs(c[0] - cx) + abs(c[1] - cy)) * 0.5
            s = dd + pen + cen
            if bs is None or s < bs:
                best, bs = c, s
        if best is None:
            cx, cy = (zt["x0"] + zt["x1"]) // 2, (zt["y0"] + zt["y1"]) // 2
            floor = [c for c in dist if g[c[1]][c[0]] != UNK and in_rect(c, zt, 1)]
            if floor:
                best = min(floor, key=lambda c: (abs(c[0] - cx) + abs(c[1] - cy), dist[c]))
            else:
                best = (cx, cy)
        if obs["turn"] < 3 and not cands:
            best = here
        home = best
        memory["home"] = home
        memory["zkey"] = zkey
        memory["ht"] = t
    team["home"] = home
    team["av"] = here
    team["av_next"] = here
    # ---- repair when safe
    near_threat = min((d2(here, p) for p, k in threats), default=999)
    occupied = {(e["x"], e["y"]) for e in obs["enemies"]}
    stopped_own = {(u["x"], u["y"]) for u in robots if u["energy"] == 0}
    occupied |= stopped_own
    rep = me.get("repair")
    if near_threat > 49 and in_rect(here, zc):
        adj = [r for r in robots if abs(r["x"] - here[0]) + abs(r["y"] - here[1]) == 1
               and (r["energy"] == 0 or r["hp"] <= r["max_hp"] - 8 or r["energy"] < 40)]
        if adj:
            if rep and any(r["id"] == rep["robot"] for r in adj):
                return {"repair": rep["robot"]}, memory
            pick = min(adj, key=lambda r: (r["energy"] != 0, r["hp"] / r["max_hp"], r["id"]))
            return {"repair": pick["id"]}, memory
    # ---- walk to a stopped robot nearby when safe
    if near_threat > 64:
        stopped = [r for r in robots if r["energy"] == 0 and in_rect((r["x"], r["y"]), zc)
                   and abs(r["x"] - here[0]) + abs(r["y"] - here[1]) <= 14]
        if stopped:
            tgt = min(stopped, key=lambda r: abs(r["x"] - here[0]) + abs(r["y"] - here[1]))
            goals = set()
            for _, dx, dy in DIRS:
                n = (tgt["x"] + dx, tgt["y"] + dy)
                if passable(g, n[0], n[1]):
                    goals.add(n)
            if here not in goals:
                dist, par = bfs(g, here, blocked=occupied | {(u["x"], u["y"]) for u in robots}, limit=30, goals=goals)
                reach = [c for c in goals if c in dist]
                if reach:
                    c = min(reach, key=lambda c: dist[c])
                    mv = first_dirs(par, here, c, 1)
                    if mv:
                        dx, dy = {a: (b, cc) for a, b, cc in DIRS}[mv[0]]
                        team["av_next"] = (here[0] + dx, here[1] + dy)
                        return {"move": mv}, memory
    # ---- movement
    opts = [(None, here)]
    for name, dx, dy in DIRS:
        n = (here[0] + dx, here[1] + dy)
        if passable(g, n[0], n[1]) and n not in occupied:
            opts.append((name, n))
    W = len(g[0])
    if memory.get("dfh") != home or t - memory.get("dft", -99) >= 8 or "df" not in memory:
        memory["df"] = dist_field(g, home, limit=abs(home[0] - here[0]) + abs(home[1] - here[1]) + 40)
        memory["dfh"] = home
        memory["dft"] = t
    df = memory["df"]
    if df[here[1] * W + here[0]] == 65535:
        memory["dft"] = -99
    dgoal = {}
    for _, c in opts:
        v = df[c[1] * W + c[0]]
        if v != 65535:
            dgoal[c] = v
    shrinking = obs["zone"]["state"] == "shrinking"
    best, bs = None, None
    for name, c in opts:
        dg = dgoal.get(c)
        if dg is None:
            dg = 100 + abs(c[0] - home[0]) + abs(c[1] - home[1])
        if dg <= 2:
            dg = 0
        s = danger_at(c, threats) * 10 + dg
        if not in_rect(c, zc):
            s += 400
        elif shrinking and obs["zone"]["next"] and not in_rect(c, obs["zone"]["next"]):
            zn = obs["zone"]["next"]
            edge = ((zc["x0"] != zn["x0"] and c[0] <= zc["x0"] + 1) or (zc["x1"] != zn["x1"] and c[0] >= zc["x1"] - 1)
                    or (zc["y0"] != zn["y0"] and c[1] <= zc["y0"] + 1) or (zc["y1"] != zn["y1"] and c[1] >= zc["y1"] - 1))
            s += 150 if edge else 15
        # stay near own robots when threatened
        if threats and near_threat <= 64:
            close = sum(1 for r in robots if r["energy"] and abs(r["x"] - c[0]) + abs(r["y"] - c[1]) <= 3)
            s -= close * 2
        if name is None:
            s -= 0.5
        if bs is None or s < bs:
            best, bs = name, s
    # attack if an enemy stands in reach and we are not running anyway
    reach = [e for e in obs["enemies"] if d2(here, (e["x"], e["y"])) <= 1]
    if reach and best is None:
        tgt = min(reach, key=lambda e: (e["kind"] != "avatar", e["hp"], e["id"]))
        return {"attack": tgt["id"]}, memory
    if best is None:
        team["av_next"] = here
        return {}, memory
    for name, dx, dy in DIRS:
        if name == best:
            team["av_next"] = (here[0] + dx, here[1] + dy)
    return {"move": [best]}, memory
