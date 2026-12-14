"""Shared helpers for the squad. Stateless: only functions and constants.

Map knowledge lives in the team memory as `rows` (list of list of chars, ' ' = unknown,
'#' = wall, '.' = floor, 'C' = charger). Enemy sightings live in `enemies` (id -> record).
"""
from collections import deque

DIRS = {"N": (0, -1), "E": (1, 0), "S": (0, 1), "W": (-1, 0)}
DIR_ITEMS = (("N", 0, -1), ("E", 1, 0), ("S", 0, 1), ("W", -1, 0))


def me_of(obs):
    uid = obs["me"]
    for u in obs["units"]:
        if u["id"] == uid:
            return u
    return None


def init_team(team, obs):
    if "rows" not in team:
        w, h = obs["width"], obs["height"]
        team["rows"] = [[" "] * w for _ in range(h)]
        team["enemies"] = {}
        team["comp"] = {}
        team["anchor"] = None


def update(obs, team):
    """Refresh shared knowledge from this turn's observation (idempotent within a turn)."""
    turn = obs["turn"]
    if team.get("t") == turn:
        return
    team["t"] = turn
    rows = team["rows"]
    for y, r in enumerate(obs["view"]):
        row = rows[y]
        for x, ch in enumerate(r):
            if ch != " ":
                row[x] = ch
    ens = team["enemies"]
    for e in obs["enemies"]:
        eid = e["id"]
        rec = ens.get(eid)
        if rec is None:
            rec = ens[eid] = {}
        rec["id"] = eid
        rec["x"] = e["x"]
        rec["y"] = e["y"]
        rec["hp"] = e["hp"]
        rec["kind"] = e["kind"]
        rec["owner"] = e["owner"]
        rec["t"] = turn
        rec["st"] = e.get("stunned", 0)
        parts = eid.split("-")
        if len(parts) == 3:
            try:
                key = (e["owner"], parts[1])
                n = int(parts[2])
                if team["comp"].get(key, 0) < n:
                    team["comp"][key] = n
            except ValueError:
                pass
    for eid in [k for k, v in ens.items() if turn - v["t"] > 45]:
        del ens[eid]


def fresh_enemies(team, turn, age=1):
    return [e for e in team["enemies"].values() if turn - e["t"] <= age]


def dist2(a, b):
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2


def walk_dist(a, b):
    return abs(a[0] - b[0]) + abs(a[1] - b[1])


def in_zone(cell, z):
    return z["x0"] <= cell[0] <= z["x1"] and z["y0"] <= cell[1] <= z["y1"]


def zone_anchor(obs, team):
    """A charger inside the target zone, away from known enemies (contested centres are
    death traps with several players), else the zone centre."""
    z = obs["zone"]
    target = z["next"] or z["current"]
    rows = team["rows"]
    cx = (target["x0"] + target["x1"]) // 2
    cy = (target["y0"] + target["y1"]) // 2
    turn = obs["turn"]
    ens = [(e["x"], e["y"]) for e in team["enemies"].values() if turn - e["t"] <= 12]
    chargers = []
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch == "C" and target["x0"] <= x <= target["x1"] and target["y0"] <= y <= target["y1"]:
                clearance = min((walk_dist((x, y), e) for e in ens), default=99)
                chargers.append((x, y, clearance))
    if chargers:
        if obs["players"] >= 3:
            safe = [c for c in chargers if c[2] >= 14]
            pool = safe or sorted(chargers, key=lambda c: -c[2])[:max(1, len(chargers) // 3)]
        else:
            pool = chargers
        return min(pool, key=lambda c: ((c[0] - cx) ** 2 + (c[1] - cy) ** 2, c[0], c[1]))[:2]
    known = [(x, y) for y, row in enumerate(rows) for x, ch in enumerate(row)
             if ch != "#" and target["x0"] <= x <= target["x1"] and target["y0"] <= y <= target["y1"]]
    if known:
        return min(known, key=lambda c: (c[0] - cx) ** 2 + (c[1] - cy) ** 2)
    return (cx, cy)


def passable(rows, w, h, x, y):
    return 0 <= x < w and 0 <= y < h and rows[y][x] != "#"


def bfs(w, h, rows, blocked, start, goals, cap=20000):
    """Shortest path from start to any cell in goals (set of idx). Returns list of cell idx
    from the first step to the goal, or None. `blocked` is a set of idx (units)."""
    si = start[1] * w + start[0]
    if si in goals:
        return []
    came = {si: -1}
    dq = deque([si])
    seen = 0
    while dq and seen < cap:
        cur = dq.popleft()
        seen += 1
        x, y = cur % w, cur // w
        for name, dx, dy in DIR_ITEMS:
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h:
                n = ny * w + nx
                if n in came or rows[ny][nx] == "#" or n in blocked:
                    continue
                came[n] = cur
                if n in goals:
                    path = [n]
                    while came[path[-1]] != si:
                        path.append(came[path[-1]])
                    path.reverse()
                    return path
                dq.append(n)
    return None


def bfs_all(w, h, rows, blocked, sources, cap=20000, radius=None):
    """BFS from several sources; returns dict idx -> dist."""
    dist = {}
    dq = deque()
    for sx, sy in sources:
        i = sy * w + sx
        if i not in dist and 0 <= sx < w and 0 <= sy < h:
            dist[i] = 0
            dq.append(i)
    while dq and len(dist) < cap:
        cur = dq.popleft()
        d = dist[cur]
        if radius is not None and d >= radius:
            continue
        x, y = cur % w, cur // w
        for _, dx, dy in DIR_ITEMS:
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h:
                n = ny * w + nx
                if n in dist or rows[ny][nx] == "#" or n in blocked:
                    continue
                dist[n] = d + 1
                dq.append(n)
    return dist


def path_to_dirs(path, w, start):
    """Convert a BFS path (list of idx) into a list of direction letters."""
    out = []
    cx, cy = start
    for i in path:
        x, y = i % w, i // w
        dx, dy = x - cx, y - cy
        for name, mx, my in DIR_ITEMS:
            if mx == dx and my == dy:
                out.append(name)
                break
        cx, cy = x, y
    return out


def line_visible(rows, origin, target):
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    next_x = 1.0 / (2 * abs(dx)) if dx else None
    next_y = 1.0 / (2 * abs(dy)) if dy else None
    step_x = 1.0 / abs(dx) if dx else None
    step_y = 1.0 / abs(dy) if dy else None
    eps = 1e-9
    while (x, y) != (tx, ty):
        if next_y is None or (next_x is not None and next_x < next_y - eps):
            x += sx
            next_x += step_x
        elif next_x is None or next_y < next_x - eps:
            y += sy
            next_y += step_y
        else:
            if rows[y][x + sx] == "#" or rows[y + sy][x] == "#":
                return False
            x, y = x + sx, y + sy
            next_x += step_x
            next_y += step_y
        if (x, y) != (tx, ty) and rows[y][x] == "#":
            return False
    return True


def line_cells(origin, target):
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    next_x = 1.0 / (2 * abs(dx)) if dx else None
    next_y = 1.0 / (2 * abs(dy)) if dy else None
    step_x = 1.0 / abs(dx) if dx else None
    step_y = 1.0 / abs(dy) if dy else None
    eps = 1e-9
    cells = []
    while (x, y) != (tx, ty):
        if next_y is None or (next_x is not None and next_x < next_y - eps):
            x += sx
            next_x += step_x
        elif next_x is None or next_y < next_x - eps:
            y += sy
            next_y += step_y
        else:
            x, y = x + sx, y + sy
            next_x += step_x
            next_y += step_y
        cells.append((x, y))
    return cells


def sees(rows, origin, target, radius):
    if dist2(origin, target) > radius * radius + 1e-9:
        return False
    return line_visible(rows, origin, target)


def pack_centre(obs):
    xs = [u["x"] for u in obs["units"]]
    ys = [u["y"] for u in obs["units"]]
    return (sum(xs) // len(xs), sum(ys) // len(ys))


def combat_units(obs):
    return [u for u in obs["units"] if u["kind"] != "avatar" and u["kind"] != "scout"
            and (u.get("energy") or 0) > 0]


def avatar_unit(obs):
    for u in obs["units"]:
        if u["kind"] == "avatar":
            return u
    return None


def pick_focus(obs, team):
    """Choose the enemy the squad concentrates on; writes team['focus'] and team['engage']."""
    turn = obs["turn"]
    ens = fresh_enemies(team, turn, 1)
    if not ens:
        ens = fresh_enemies(team, turn, 5)
    team["engage"] = False
    if not ens:
        team["focus"] = None
        return None
    av = avatar_unit(obs)
    centre = pack_centre(obs)
    combat = combat_units(obs)
    if av is not None:
        apos = (av["x"], av["y"])
        near_av = [e for e in ens if e["kind"] != "scout" and dist2((e["x"], e["y"]), apos) <= 64]
        near_av += [e for e in ens if e["kind"] == "scout" and dist2((e["x"], e["y"]), apos) <= 25]
        if near_av:
            f = min(near_av, key=lambda e: (e["kind"] == "scout", dist2((e["x"], e["y"]), apos), e["hp"], e["id"]))
            team["focus"] = f["id"]
            team["engage"] = True
            return f
    eavs = [e for e in ens if e["kind"] == "avatar"]
    if eavs and len(combat) >= 2:
        ea = min(eavs, key=lambda e: dist2((e["x"], e["y"]), centre))
        if dist2((ea["x"], ea["y"]), centre) <= 144:
            team["focus"] = ea["id"]
            team["engage"] = True
            return ea
    cands = [e for e in ens if dist2((e["x"], e["y"]), centre) <= 256]
    if not cands:
        cands = ens
    f = min(cands, key=lambda e: (e["hp"] + (0 if e["kind"] == "avatar" else 6), dist2((e["x"], e["y"]), centre), e["id"]))
    team["focus"] = f["id"]
    fp = (f["x"], f["y"])
    ours = sum(1 for u in combat if dist2((u["x"], u["y"]), fp) <= 64)
    theirs = sum(1 for e in ens if e["kind"] in ("melee", "ranged", "avatar") and dist2((e["x"], e["y"]), fp) <= 64)
    z = obs["zone"]
    late = z.get("sudden_death_in") is not None and z["sudden_death_in"] <= 80 or z["state"] == "final"
    margin = 1 if obs["players"] >= 3 else 0
    if late:
        margin = 0
    team["engage"] = ours >= theirs + margin or f["kind"] == "avatar"
    return f


def enemy_rec(team, eid):
    return team["enemies"].get(eid)


def nearest_charger(obs, team, cell, zone_only=True):
    rows = team["rows"]
    z = obs["zone"]["next"] or obs["zone"]["current"]
    best, bd = None, None
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch != "C":
                continue
            if zone_only and not in_zone((x, y), z):
                continue
            d = walk_dist((x, y), cell)
            if bd is None or d < bd:
                best, bd = (x, y), d
    return best


def claim_charger(obs, team, uid, cell):
    """Claim a charger near the squad's anchor (not the nearest one to this unit)."""
    claims = team.setdefault("claims", {})
    anchor = team.get("anchor")
    rows = team["rows"]
    z = obs["zone"]["next"] or obs["zone"]["current"]
    cands = []
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch != "C" or not in_zone((x, y), z):
                continue
            da = walk_dist((x, y), anchor) if anchor else 0
            dm = walk_dist((x, y), cell)
            if dm > da + 10:
                continue
            cands.append((da, dm, (x, y)))
    cands.sort()
    for da, dm, c in cands:
        if claims.get(c) in (None, uid):
            claims[c] = uid
            return c
    if cands:
        return cands[0][2]
    best, bd = None, None
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch == "C":
                d = walk_dist((x, y), cell)
                if bd is None or d < bd:
                    best, bd = (x, y), d
    return best


def flow_dirs(w, h, rows, blocked, here, goal, steps):
    """Up to `steps` direction letters walking downhill on the BFS field from `goal`.
    `blocked` holds occupied cell idx (own and enemy units); walls come from `rows`."""
    if here == goal:
        return []
    gi = goal[1] * w + goal[0]
    if not (0 <= goal[0] < w and 0 <= goal[1] < h) or rows[goal[1]][goal[0]] == "#":
        return []
    hi = here[1] * w + here[0]
    dist = {gi: 0}
    dq = deque([gi])
    while dq:
        cur = dq.popleft()
        if cur == hi:
            break
        x, y = cur % w, cur // w
        nd = dist[cur] + 1
        for _, dx, dy in DIR_ITEMS:
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h:
                n = ny * w + nx
                if n not in dist and rows[ny][nx] != "#":
                    dist[n] = nd
                    dq.append(n)
    if hi not in dist:
        return []
    out = []
    cx, cy = here
    for _ in range(steps):
        cur_v = dist.get(cy * w + cx, 1 << 30)
        best, bv = None, None
        for name, dx, dy in DIR_ITEMS:
            nx, ny = cx + dx, cy + dy
            if not (0 <= nx < w and 0 <= ny < h) or rows[ny][nx] == "#":
                continue
            n = ny * w + nx
            if n in blocked:
                continue
            v = dist.get(n, 1 << 30)
            if v < cur_v and (bv is None or v < bv):
                best, bv = (name, nx, ny), v
        if best is None:
            break
        out.append(best[0])
        cx, cy = best[1], best[2]
        if (cx, cy) == goal:
            break
    return out


def move_order(w, h, rows, obs, me, enemies, goal, steps=None):
    blocked = set(u["y"] * w + u["x"] for u in obs["units"] if u["id"] != me["id"])
    blocked |= set(e["y"] * w + e["x"] for e in enemies)
    dirs = flow_dirs(w, h, rows, blocked, (me["x"], me["y"]), goal, steps or me.get("steps", 1))
    return {"move": dirs} if dirs else {}
